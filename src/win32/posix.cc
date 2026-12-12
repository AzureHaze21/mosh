/* Small POSIX pieces mosh needs on Windows: sockets glue, entropy,
   environment, err(3), getpwuid(3) and a built-in terminfo table. */
#include <bcrypt.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <curses.h>
#include <err.h>
#include <pwd.h>

extern "C" {

void win32_init_sockets( void )
{
  static bool done = false;
  if ( !done ) {
    WSADATA wsa;
    if ( WSAStartup( MAKEWORD( 2, 2 ), &wsa ) != 0 ) {
      fputs( "WSAStartup failed\n", stderr );
      exit( 1 );
    }
    done = true;
  }
}

int win32_sock_errno( void )
{
  switch ( WSAGetLastError() ) {
    case WSAEWOULDBLOCK:
      return EWOULDBLOCK;
    case WSAEINTR:
      return EINTR;
    case WSAEMSGSIZE:
      return EMSGSIZE;
    case WSAEADDRINUSE:
      return EADDRINUSE;
    case WSAEADDRNOTAVAIL:
      return EADDRNOTAVAIL;
    case WSAENETUNREACH:
      return ENETUNREACH;
    case WSAEHOSTUNREACH:
      return EHOSTUNREACH;
    case WSAECONNRESET:
      return ECONNRESET;
    case WSAEAFNOSUPPORT:
      return EAFNOSUPPORT;
    default:
      return EIO;
  }
}

int win32_socketpair( SOCKET sv[2] )
{
  win32_init_sockets();
  SOCKET listener = socket( AF_INET, SOCK_STREAM, IPPROTO_TCP );
  if ( listener == INVALID_SOCKET ) {
    return -1;
  }
  sockaddr_in addr;
  memset( &addr, 0, sizeof addr );
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
  int len = sizeof addr;
  SOCKET a = INVALID_SOCKET, b = INVALID_SOCKET;
  if ( bind( listener, (sockaddr*)&addr, sizeof addr ) == 0 && getsockname( listener, (sockaddr*)&addr, &len ) == 0
       && listen( listener, 1 ) == 0 ) {
    a = socket( AF_INET, SOCK_STREAM, IPPROTO_TCP );
    if ( a != INVALID_SOCKET && connect( a, (sockaddr*)&addr, sizeof addr ) == 0 ) {
      /* Only accept the connection we just made: compare the peer with a's local address. */
      sockaddr_in mine, peer;
      int mlen = sizeof mine, plen = sizeof peer;
      getsockname( a, (sockaddr*)&mine, &mlen );
      b = accept( listener, (sockaddr*)&peer, &plen );
      if ( b != INVALID_SOCKET && ( peer.sin_port != mine.sin_port || peer.sin_addr.s_addr != mine.sin_addr.s_addr ) ) {
        closesocket( b );
        b = INVALID_SOCKET;
      }
    }
  }
  closesocket( listener );
  if ( b == INVALID_SOCKET ) {
    if ( a != INVALID_SOCKET ) {
      closesocket( a );
    }
    return -1;
  }
  BOOL one = TRUE;
  setsockopt( a, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof one );
  setsockopt( b, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof one );
  sv[0] = a;
  sv[1] = b;
  return 0;
}

ssize_t win32_read( int fd, void* buf, size_t len )
{
  int n = recv( (SOCKET)fd, (char*)buf, (int)len, 0 );
  if ( n == SOCKET_ERROR ) {
    errno = win32_sock_errno();
    return -1;
  }
  return n;
}

int getentropy( void* buf, size_t len )
{
  if ( BCryptGenRandom( NULL, (PUCHAR)buf, (ULONG)len, BCRYPT_USE_SYSTEM_PREFERRED_RNG ) != 0 ) {
    errno = EIO;
    return -1;
  }
  return 0;
}

int setenv( const char* name, const char* value, int overwrite )
{
  if ( !overwrite && getenv( name ) ) {
    return 0;
  }
  return _putenv_s( name, value ) == 0 ? 0 : -1;
}

int unsetenv( const char* name )
{
  return _putenv_s( name, "" ) == 0 ? 0 : -1;
}

static void vwarn_impl( bool with_errno, const char* fmt, va_list ap )
{
  int saved = errno;
  fputs( "mosh: ", stderr );
  if ( fmt ) {
    vfprintf( stderr, fmt, ap );
  }
  if ( with_errno ) {
    fprintf( stderr, "%s%s", fmt ? ": " : "", strerror( saved ) );
  }
  fputc( '\n', stderr );
}

void err( int eval, const char* fmt, ... )
{
  va_list ap;
  va_start( ap, fmt );
  vwarn_impl( true, fmt, ap );
  va_end( ap );
  exit( eval );
}

void errx( int eval, const char* fmt, ... )
{
  va_list ap;
  va_start( ap, fmt );
  vwarn_impl( false, fmt, ap );
  va_end( ap );
  exit( eval );
}

void warn( const char* fmt, ... )
{
  va_list ap;
  va_start( ap, fmt );
  vwarn_impl( true, fmt, ap );
  va_end( ap );
}

void warnx( const char* fmt, ... )
{
  va_list ap;
  va_start( ap, fmt );
  vwarn_impl( false, fmt, ap );
  va_end( ap );
}

int getuid( void )
{
  return 0;
}

struct passwd* getpwuid( int )
{
  static std::string name, dir, shell;
  static struct passwd pw;
  const char* v;
  name = ( v = getenv( "USERNAME" ) ) ? v : "user";
  dir = ( v = getenv( "USERPROFILE" ) ) ? v : "C:\\";
  shell = ( v = getenv( "COMSPEC" ) ) ? v : "C:\\Windows\\System32\\cmd.exe";
  pw.pw_name = &name[0];
  pw.pw_dir = &dir[0];
  pw.pw_shell = &shell[0];
  return &pw;
}

/* xterm-256color entries mosh asks for (see terminaldisplayinit.cc). */
int setupterm( const char*, int, int* errret )
{
  if ( errret ) {
    *errret = 1;
  }
  return OK;
}

int tigetflag( const char* capname )
{
  if ( strcmp( capname, "bce" ) == 0 ) {
    return 1;
  }
  return -1;
}

int tigetnum( const char* capname )
{
  if ( strcmp( capname, "colors" ) == 0 ) {
    return 256;
  }
  return -2;
}

char* tigetstr( const char* capname )
{
  static char ech[] = "\033[%p1%dX";
  static char smcup[] = "\033[?1049h\033[22;0;0t";
  static char rmcup[] = "\033[?1049l\033[23;0;0t";
  if ( strcmp( capname, "ech" ) == 0 ) {
    return ech;
  }
  if ( strcmp( capname, "smcup" ) == 0 ) {
    return smcup;
  }
  if ( strcmp( capname, "rmcup" ) == 0 ) {
    return rmcup;
  }
  return (char*)-1;
}

} /* extern "C" */

/* Winsock must be up before the first getaddrinfo(). posix.cc is always linked. */
static struct WinsockInit
{
  WinsockInit() { win32_init_sockets(); }
} winsock_init;
