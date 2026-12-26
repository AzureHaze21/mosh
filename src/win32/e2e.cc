/* Local end-to-end check: mosh-server.exe (running cmd.exe) <-> mosh-client.exe
   over UDP on 127.0.0.1, with the client driven through a ConPTY as a user would.
   Usage: test-e2e <directory containing mosh-server.exe and mosh-client.exe> */
#include <cstdio>
#include <cstdlib>
#include <string>

static int sock = -1;
static std::string screen;

/* Read client output until `needle` shows up after `from`, or timeout. */
static bool wait_for( const std::string& needle, size_t from, int timeout_ms )
{
  DWORD deadline = GetTickCount() + timeout_ms;
  while ( screen.find( needle, from ) == std::string::npos ) {
    int left = (int)( deadline - GetTickCount() );
    if ( left <= 0 ) {
      return false;
    }
    fd_set fds;
    FD_ZERO( &fds );
    FD_SET( (SOCKET)sock, &fds );
    timeval tv = { left / 1000, ( left % 1000 ) * 1000 };
    if ( select( 0, &fds, NULL, NULL, &tv ) <= 0 ) {
      continue;
    }
    char buf[4096];
    int n = recv( sock, buf, sizeof buf, 0 );
    if ( n <= 0 ) {
      return false;
    }
    screen.append( buf, n );
  }
  return true;
}

static bool wait_eof( int timeout_ms )
{
  DWORD deadline = GetTickCount() + timeout_ms;
  while ( (int)( deadline - GetTickCount() ) > 0 ) {
    char buf[4096];
    fd_set fds;
    FD_ZERO( &fds );
    FD_SET( (SOCKET)sock, &fds );
    timeval tv = { 0, 200000 };
    if ( select( 0, &fds, NULL, NULL, &tv ) > 0 && recv( sock, buf, sizeof buf, 0 ) <= 0 ) {
      return true;
    }
  }
  return false;
}

static void type( const char* s )
{
  send( sock, s, (int)strlen( s ), 0 );
}

static int fail( const char* what )
{
  fprintf( stderr, "FAIL: %s\n--- client output ---\n%s\n", what, screen.c_str() );
  return 1;
}

int main( int argc, char** argv )
{
  if ( argc != 2 ) {
    fputs( "usage: test-e2e BUILD_DIR\n", stderr );
    return 2;
  }
  std::string dir = argv[1];

  /* Characters outside the ANSI code page, in the profile path and in the command. */
  std::string home = dir + "\\Zo\xC3\xA9\xE4\xB8\xAD";
  CreateDirectoryA( home.c_str(), NULL );
  setenv( "USERPROFILE", home.c_str(), 1 );

  std::string server
    = "\"" + dir + "\\mosh-server.exe\" new -i 127.0.0.1 -- cmd.exe /q /k echo [\xC3\xA9\xE4\xB8\xAD]";
  FILE* p = _popen( server.c_str(), "r" );
  if ( !p ) {
    return fail( "start mosh-server" );
  }
  char line[256], port[16] = "", key[64] = "";
  while ( fgets( line, sizeof line, p ) ) {
    sscanf( line, "MOSH CONNECT %15s %63s", port, key );
  }
  _pclose( p );
  if ( !*key ) {
    return fail( "no MOSH CONNECT line from mosh-server" );
  }

  setenv( "MOSH_KEY", key, 1 );
  std::string client = "\"" + dir + "\\mosh-client.exe\" 127.0.0.1 " + port;
  sock = win32_pty_spawn( client.c_str(), 100, 30 );
  if ( sock < 0 ) {
    return fail( "start mosh-client in a pseudo console" );
  }

  if ( !wait_for( ">", 0, 15000 ) ) {
    return fail( "no cmd.exe prompt through mosh" );
  }
  if ( !wait_for( "[\xC3\xA9\xE4\xB8\xAD]", 0, 5000 ) ) {
    return fail( "non-ASCII command argument was garbled" );
  }
  size_t mark = screen.size();
  type( "for %I in (.) do @echo [%~nxI]\r" );
  if ( !wait_for( "[Zo\xC3\xA9\xE4\xB8\xAD]", mark, 10000 ) ) {
    return fail( "shell did not start in a non-ASCII profile folder" );
  }
  mark = screen.size();
  type( "set /a 6*7+1000\r" );
  if ( !wait_for( "1042", mark, 10000 ) ) {
    return fail( "typed command did not run" );
  }
  mark = screen.size();
  type( "echo caf\xC3\xA9 \xE2\x82\xAC\r" ); /* UTF-8 round trip */
  if ( !wait_for( "caf\xC3\xA9 \xE2\x82\xAC", mark, 10000 ) ) {
    return fail( "UTF-8 text did not round-trip" );
  }
  mark = screen.size();
  type( "ping -n 30 127.0.0.1\r" );
  if ( !wait_for( "TTL=", mark, 10000 ) ) {
    return fail( "ping did not start" );
  }
  mark = screen.size();
  type( "\x03" );
  if ( !wait_for( ">", mark, 10000 ) ) {
    return fail( "Ctrl-C did not stop the running program" );
  }
  type( "exit\r" );
  if ( !wait_eof( 15000 ) ) {
    return fail( "client did not exit after the remote shell exited" );
  }
  puts( "e2e: prompt, command, UTF-8, Ctrl-C and clean exit all passed" );
  return 0;
}
