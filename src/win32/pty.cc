/* Server side on Windows: ConPTY in place of forkpty(3), window size ioctls,
   and detaching from the ssh session in place of fork(2). */
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

#include <fcntl.h>
#include <io.h>
#include <sys/ioctl.h>

static std::wstring widen( const char* s )
{
  int n = MultiByteToWideChar( CP_UTF8, 0, s, -1, NULL, 0 );
  std::wstring w( n > 0 ? n : 1, L'\0' );
  MultiByteToWideChar( CP_UTF8, 0, s, -1, &w[0], n );
  w.resize( wcslen( w.c_str() ) );
  return w;
}

/* The one pseudo console of this mosh-server. */
static int pty_fd = -1;
static HPCON pty_hpc = NULL; /* NULL once closed; guarded by pty_mutex */
static std::mutex pty_mutex;
static struct winsize pty_size;

struct PtyThreadArgs
{
  HANDLE pipe;
  SOCKET sock;
  HANDLE process;
};

static DWORD WINAPI pty_output_thread( LPVOID arg ) /* ConPTY -> socket */
{
  PtyThreadArgs* a = (PtyThreadArgs*)arg;
  char buf[16384];
  DWORD n;
  while ( ReadFile( a->pipe, buf, sizeof buf, &n, NULL ) && n > 0 ) {
    const char* p = buf;
    while ( n ) {
      int w = send( a->sock, p, (int)n, 0 );
      if ( w <= 0 ) {
        goto done;
      }
      p += w;
      n -= w;
    }
  }
done:
  shutdown( a->sock, SD_SEND ); /* EOF: the shell is gone */
  CloseHandle( a->pipe );
  return 0;
}

static DWORD WINAPI pty_input_thread( LPVOID arg ) /* socket -> ConPTY */
{
  PtyThreadArgs* a = (PtyThreadArgs*)arg;
  char buf[16384];
  int n;
  while ( ( n = recv( a->sock, buf, sizeof buf, 0 ) ) > 0 ) {
    DWORD w;
    if ( !WriteFile( a->pipe, buf, n, &w, NULL ) ) {
      break;
    }
  }
  CloseHandle( a->pipe );
  return 0;
}

static DWORD WINAPI pty_wait_thread( LPVOID arg )
{
  PtyThreadArgs* a = (PtyThreadArgs*)arg;
  WaitForSingleObject( a->process, INFINITE );
  /* Closing the pseudo console ends the output pipe once it is drained.
     Detach it first, so the main thread cannot resize a closed console. */
  HPCON hpc;
  {
    std::lock_guard<std::mutex> lock( pty_mutex );
    hpc = pty_hpc;
    pty_hpc = NULL;
  }
  ClosePseudoConsole( hpc );
  return 0;
}

static bool start_thread( LPTHREAD_START_ROUTINE fn, PtyThreadArgs* a )
{
  HANDLE th = CreateThread( NULL, 0, fn, a, 0, NULL );
  if ( !th ) {
    return false;
  }
  CloseHandle( th );
  return true;
}

extern "C" int win32_pty_spawn( const char* cmdline, int cols, int rows )
{
  HANDLE in_r, in_w, out_r, out_w;
  if ( !CreatePipe( &in_r, &in_w, NULL, 0 ) || !CreatePipe( &out_r, &out_w, NULL, 0 ) ) {
    fprintf( stderr, "CreatePipe failed: %lu\n", GetLastError() );
    return -1;
  }

  COORD size = { (SHORT)cols, (SHORT)rows };
  HRESULT hr = CreatePseudoConsole( size, in_r, out_w, 0, &pty_hpc );
  CloseHandle( in_r );
  CloseHandle( out_w );
  if ( FAILED( hr ) ) {
    fprintf( stderr, "CreatePseudoConsole failed: 0x%08lx (needs Windows 10 1809 or later)\n", (unsigned long)hr );
    return -1;
  }

  SIZE_T attr_size = 0;
  InitializeProcThreadAttributeList( NULL, 1, 0, &attr_size );
  std::vector<char> attr_buf( attr_size );
  STARTUPINFOEXW si;
  ZeroMemory( &si, sizeof si );
  si.StartupInfo.cb = sizeof si;
  /* Null std handles: otherwise the shell inherits our redirected stdio
     instead of attaching to the pseudo console. */
  si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)attr_buf.data();
  if ( !InitializeProcThreadAttributeList( si.lpAttributeList, 1, 0, &attr_size )
       || !UpdateProcThreadAttribute(
         si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, pty_hpc, sizeof pty_hpc, NULL, NULL ) ) {
    fprintf( stderr, "ProcThreadAttribute failed: %lu\n", GetLastError() );
    return -1;
  }

  /* The shell inherits our "ignore Ctrl-C" flag, which whoever started us may have set. */
  SetConsoleCtrlHandler( NULL, FALSE );

  std::wstring wcmd = widen( cmdline );
  PROCESS_INFORMATION pi;
  if ( !CreateProcessW(
         NULL, &wcmd[0], NULL, NULL, FALSE, EXTENDED_STARTUPINFO_PRESENT, NULL, NULL, &si.StartupInfo, &pi ) ) {
    fprintf( stderr, "CreateProcess(%s) failed: %lu\n", cmdline, GetLastError() );
    DeleteProcThreadAttributeList( si.lpAttributeList );
    ClosePseudoConsole( pty_hpc );
    return -1;
  }
  DeleteProcThreadAttributeList( si.lpAttributeList );
  CloseHandle( pi.hThread );

  SOCKET sv[2];
  if ( win32_socketpair( sv ) != 0 ) {
    fputs( "socketpair failed\n", stderr );
    TerminateProcess( pi.hProcess, 1 );
    return -1;
  }

  /* Leaked on purpose: they live as long as the session. */
  PtyThreadArgs* out = new PtyThreadArgs { out_r, sv[1], pi.hProcess };
  PtyThreadArgs* in = new PtyThreadArgs { in_w, sv[1], pi.hProcess };
  if ( !start_thread( pty_output_thread, out ) || !start_thread( pty_input_thread, in )
       || !start_thread( pty_wait_thread, out ) ) {
    fputs( "CreateThread failed\n", stderr );
    TerminateProcess( pi.hProcess, 1 );
    return -1;
  }

  pty_fd = (int)sv[0];
  pty_size.ws_col = cols;
  pty_size.ws_row = rows;
  return pty_fd;
}

extern "C" int ioctl( int fd, unsigned long request, ... )
{
  va_list ap;
  va_start( ap, request );
  struct winsize* ws = va_arg( ap, struct winsize* );
  va_end( ap );

  if ( request != TIOCGWINSZ && request != TIOCSWINSZ ) {
    errno = EINVAL;
    return -1;
  }

  if ( fd == pty_fd && pty_fd >= 0 ) {
    if ( request == TIOCGWINSZ ) {
      *ws = pty_size;
      return 0;
    }
    COORD size = { (SHORT)ws->ws_col, (SHORT)ws->ws_row };
    std::lock_guard<std::mutex> lock( pty_mutex );
    if ( !pty_hpc ) { /* the shell has exited */
      errno = EIO;
      return -1;
    }
    if ( FAILED( ResizePseudoConsole( pty_hpc, size ) ) ) {
      errno = EIO;
      return -1;
    }
    pty_size = *ws;
    return 0;
  }

  if ( fd >= 0 && fd <= 2 && request == TIOCGWINSZ ) {
    CONSOLE_SCREEN_BUFFER_INFO info;
    if ( GetConsoleScreenBufferInfo( GetStdHandle( STD_OUTPUT_HANDLE ), &info ) ) {
      ws->ws_col = info.srWindow.Right - info.srWindow.Left + 1;
      ws->ws_row = info.srWindow.Bottom - info.srWindow.Top + 1;
      ws->ws_xpixel = ws->ws_ypixel = 0;
      return 0;
    }
  }

  errno = ENOTTY;
  return -1;
}

static const char DETACHED_ENV[] = "MOSH_WIN_DETACHED";

extern "C" void win32_daemonize( void )
{
  if ( getenv( DETACHED_ENV ) ) { /* we are the detached child */
    _putenv_s( DETACHED_ENV, "" );
    return;
  }

  SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
  HANDLE rd, wr;
  if ( !CreatePipe( &rd, &wr, &sa, 0 ) ) {
    fprintf( stderr, "CreatePipe failed: %lu\n", GetLastError() );
    exit( 1 );
  }
  SetHandleInformation( rd, HANDLE_FLAG_INHERIT, 0 );
  HANDLE wr2; /* separate handle for stderr, so the child can close each once */
  if ( !DuplicateHandle( GetCurrentProcess(), wr, GetCurrentProcess(), &wr2, 0, TRUE, DUPLICATE_SAME_ACCESS ) ) {
    fprintf( stderr, "DuplicateHandle failed: %lu\n", GetLastError() );
    exit( 1 );
  }
  HANDLE nul = CreateFileW( L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL );

  /* Inherit only these three handles: any other inheritable handle (e.g. the
     ssh channel) would keep the session open as long as the server runs. */
  HANDLE inherit[3] = { nul, wr, wr2 };
  SIZE_T attr_size = 0;
  InitializeProcThreadAttributeList( NULL, 1, 0, &attr_size );
  std::vector<char> attr_buf( attr_size );
  STARTUPINFOEXW si;
  ZeroMemory( &si, sizeof si );
  si.StartupInfo.cb = sizeof si;
  si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  si.StartupInfo.hStdInput = nul;
  si.StartupInfo.hStdOutput = wr;
  si.StartupInfo.hStdError = wr2;
  si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)attr_buf.data();
  if ( !InitializeProcThreadAttributeList( si.lpAttributeList, 1, 0, &attr_size )
       || !UpdateProcThreadAttribute(
         si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof inherit, NULL, NULL ) ) {
    fprintf( stderr, "ProcThreadAttribute failed: %lu\n", GetLastError() );
    exit( 1 );
  }

  _putenv_s( DETACHED_ENV, "1" );
  std::wstring cmd = GetCommandLineW();
  PROCESS_INFORMATION pi;
  DWORD flags = DETACHED_PROCESS | EXTENDED_STARTUPINFO_PRESENT;
  /* Leave the ssh session's job object, so closing the session does not kill us. */
  BOOL ok = CreateProcessW(
    NULL, &cmd[0], NULL, NULL, TRUE, flags | CREATE_BREAKAWAY_FROM_JOB, NULL, NULL, &si.StartupInfo, &pi );
  if ( !ok && GetLastError() == ERROR_ACCESS_DENIED ) {
    ok = CreateProcessW( NULL, &cmd[0], NULL, NULL, TRUE, flags, NULL, NULL, &si.StartupInfo, &pi );
    if ( ok ) {
      fputs( "Warning: mosh-server could not leave the ssh session's job object;\n"
             "it may be stopped when the ssh session ends.\n",
             stderr );
    }
  }
  DeleteProcThreadAttributeList( si.lpAttributeList );
  if ( !ok ) {
    fprintf( stderr, "CreateProcess failed: %lu\n", GetLastError() );
    exit( 1 );
  }
  CloseHandle( wr );
  CloseHandle( wr2 );
  CloseHandle( nul );
  CloseHandle( pi.hThread );

  /* Relay the child's output (MOSH CONNECT ...) until it closes its end. */
  char buf[4096];
  DWORD n;
  while ( ReadFile( rd, buf, sizeof buf, &n, NULL ) && n > 0 ) {
    fwrite( buf, 1, n, stdout );
    fflush( stdout );
  }
  DWORD code = 0;
  if ( WaitForSingleObject( pi.hProcess, 500 ) == WAIT_OBJECT_0 ) {
    GetExitCodeProcess( pi.hProcess, &code ); /* child failed before detaching */
  }
  exit( (int)code );
}

extern "C" void win32_daemon_ready( void )
{
  fflush( NULL );
  /* Close the relay pipe: the parent exits and ssh returns. */
  /* MOSH_SERVER_LOG=<file> keeps the detached server's diagnostics. */
  const char* log = getenv( "MOSH_SERVER_LOG" );
  int nul = log ? _open( log, _O_WRONLY | _O_CREAT | _O_APPEND, 0644 ) : -1;
  if ( nul < 0 ) {
    nul = _open( "NUL", _O_RDWR );
  }
  _dup2( nul, 1 );
  _dup2( nul, 2 );
  _close( nul );
  setvbuf( stderr, NULL, _IONBF, 0 );
  HANDLE h = (HANDLE)_get_osfhandle( 1 );
  SetStdHandle( STD_OUTPUT_HANDLE, h );
  SetStdHandle( STD_ERROR_HANDLE, (HANDLE)_get_osfhandle( 2 ) );
}
