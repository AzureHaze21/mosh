/* Checks mosh.exe without a network.  This program stands in for ssh and for
   mosh-client: mosh.exe runs it with their arguments, and it plays the part.
   Usage: test-launcher <directory containing mosh.exe> */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static int fake_ssh( int argc, char** argv )
{
  for ( int i = 1; i < argc; i++ ) {
    if ( strncmp( argv[i], "ProxyCommand=", 13 ) == 0 && argv[i][13] != '"' ) {
      puts( "UNQUOTED PROXY" );
    }
  }
  puts( "MOSH IP 127.0.0.1" );
  puts( "Welcome! MOSH IP 10.9.8.7" );
  if ( getenv( "FAKE_SSH_REDIRECT" ) ) {
    puts( "MOSH IP 10.9.8.7" );
  }
  /* As a Windows sshd sends it: after escape codes, and sometimes with one in the middle. */
  std::string line = "\033[2J\033[HMOSH CONNECT 60001 ABCDEFGHIJKLMNOPQRSTUV\n";
  if ( const char* at = getenv( "FAKE_SSH_SPLIT" ) ) {
    size_t cut = line.find( "MOSH" ) + atoi( at );
    fputs( ( line.substr( 0, cut ) + "\033[?2" ).c_str(), stdout );
    fflush( stdout );
    Sleep( 200 ); /* so that mosh reads the line in two pieces */
    line = "5h" + line.substr( cut );
  }
  fputs( line.c_str(), stdout );
  return 0;
}

static std::string self, mosh;

/* Everything `mosh <options> host` prints, with ourselves as mosh-client. */
static std::string run_mosh( const std::string& options )
{
  std::string out, cmd = "\"\"" + mosh + "\" " + options + " \"--client=" + self + "\" host 2>&1\"";
  FILE* p = _popen( cmd.c_str(), "r" );
  char buf[1024];
  while ( p && fgets( buf, sizeof buf, p ) ) {
    out += buf;
  }
  if ( p ) {
    _pclose( p );
  }
  return out;
}

static int failures = 0;

static void check( bool ok, const char* what, const std::string& out )
{
  if ( !ok ) {
    fprintf( stderr, "FAIL: %s\n--- mosh output ---\n%s\n", what, out.c_str() );
    failures++;
  }
}

static bool has( const std::string& s, const char* needle )
{
  return s.find( needle ) != std::string::npos;
}

int main( int argc, char** argv )
{
  if ( argc > 1 && strcmp( argv[1], "-S" ) == 0 ) {
    return fake_ssh( argc, argv );
  }
  if ( argc == 3 ) { /* mosh-client IP PORT */
    const char* key = getenv( "MOSH_KEY" );
    printf( "CLIENT %s %s %s\n", argv[1], argv[2], key ? key : "no key" );
    return 0;
  }
  if ( argc != 2 ) {
    fputs( "usage: test-launcher BUILD_DIR\n", stderr );
    return 2;
  }

  char path[MAX_PATH], system_dir[MAX_PATH];
  GetSystemDirectoryA( system_dir, sizeof system_dir );
  GetModuleFileNameA( NULL, path, sizeof path );
  self = path;
  mosh = std::string( argv[1] ) + "\\mosh.exe";
  const std::string ssh = "\"--ssh='" + self + "'\"";
  const char* const connected = "CLIENT 127.0.0.1 60001 ABCDEFGHIJKLMNOPQRSTUV";

  std::string out = run_mosh( ssh );
  check( has( out, connected ), "client gets the address from our proxy, the port and the key", out );
  check( !has( out, "UNQUOTED PROXY" ), "path in ProxyCommand is quoted", out );

  for ( const char* at : { "2", "8", "14", "25" } ) { /* inside MOSH, CONNECT, the port, the key */
    setenv( "FAKE_SSH_SPLIT", at, 1 );
    out = run_mosh( ssh );
    check( has( out, connected ), "an escape code in the middle of MOSH CONNECT is ignored", out );
  }
  unsetenv( "FAKE_SSH_SPLIT" );

  setenv( "FAKE_SSH_REDIRECT", "1", 1 );
  out = run_mosh( ssh );
  check( has( out, "redefine MOSH IP" ) && !has( out, "CLIENT" ), "a second MOSH IP line is refused", out );
  unsetenv( "FAKE_SSH_REDIRECT" );

  /* An ssh.exe in the current directory, and none on the PATH. */
  const std::string planted = std::string( argv[1] ) + "\\planted";
  CreateDirectoryA( planted.c_str(), NULL );
  if ( !CopyFileA( self.c_str(), ( planted + "\\ssh.exe" ).c_str(), FALSE )
       || !SetCurrentDirectoryA( planted.c_str() ) ) {
    fprintf( stderr, "FAIL: could not set up %s\n", planted.c_str() );
    return 1;
  }
  setenv( "PATH", system_dir, 1 ); /* _popen needs cmd.exe */
  unsetenv( "NoDefaultCurrentDirectoryInExePath" );
  out = run_mosh( "" );
  check( has( out, "could not run ssh" ), "ssh.exe in the current directory is not run", out );

  if ( failures == 0 ) {
    puts( "launcher: all passed" );
  }
  return failures != 0;
}
