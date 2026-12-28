/*
    mosh.exe: Windows replacement for the Perl `mosh` wrapper (scripts/mosh.pl).

    Starts mosh-server on the remote host over ssh, reads its
    "MOSH CONNECT <port> <key>" line, then runs mosh-client.exe beside us.
    Supports the common subset of mosh.pl's options.

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.
*/

#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static const char USAGE[] =
  "Usage: mosh [options] [--] [user@]host [command...]\n"
  "        --client=PATH        mosh client on local machine (default: mosh-client.exe beside mosh.exe)\n"
  "        --server=COMMAND     mosh server on remote machine (default: \"mosh-server\")\n"
  "        --predict=adaptive|always|never|experimental\n"
  "                             local echo for slower links [default: adaptive]\n"
  "-a      --predict=always     use local echo even on fast links\n"
  "-n      --predict=never      never use local echo\n"
  "        --predict-overwrite  prediction overwrites instead of inserting\n"
  "-4      --family=inet        use IPv4 only\n"
  "-6      --family=inet6       use IPv6 only\n"
  "-p PORT[:PORT2]\n"
  "        --port=PORT[:PORT2]  server-side UDP port or range\n"
  "        --ssh=COMMAND        ssh command to run when setting up session\n"
  "                                (example: \"ssh -p 2222\") (default: \"ssh\")\n"
  "        --no-ssh-pty         do not allocate a pseudo tty on ssh connection\n"
  "        --help               this message\n"
  "        --version            version and copyright information\n";

static void die( const char* msg, const std::string& arg = "" )
{
  fprintf( stderr, "mosh: %s%s\n", msg, arg.c_str() );
  exit( 255 );
}

static std::wstring widen( const std::string& s )
{
  int n = MultiByteToWideChar( CP_UTF8, 0, s.c_str(), -1, NULL, 0 );
  std::wstring w( n, L'\0' );
  MultiByteToWideChar( CP_UTF8, 0, s.c_str(), -1, &w[0], n );
  w.resize( n ? n - 1 : 0 );
  return w;
}

static std::string narrow( const wchar_t* w )
{
  int n = WideCharToMultiByte( CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL );
  std::string s( n, '\0' );
  WideCharToMultiByte( CP_UTF8, 0, w, -1, &s[0], n, NULL, NULL );
  s.resize( n ? n - 1 : 0 );
  return s;
}

/* Quote for a Windows command line (CommandLineToArgvW / CRT rules). */
static std::string win_quote( const std::string& arg )
{
  if ( !arg.empty() && arg.find_first_of( " \t\"" ) == std::string::npos ) {
    return arg;
  }
  std::string out = "\"";
  size_t backslashes = 0;
  for ( char c : arg ) {
    if ( c == '\\' ) {
      backslashes++;
      continue;
    }
    out.append( c == '"' ? backslashes * 2 + 1 : backslashes, '\\' );
    backslashes = 0;
    out += c;
  }
  out.append( backslashes * 2, '\\' );
  return out + '"';
}

/* Quote for the remote POSIX shell, like mosh.pl's shell_quote. */
static std::string sh_quote( const std::string& arg )
{
  if ( !arg.empty()
       && arg.find_first_not_of( "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789@%_-+=:,./" )
            == std::string::npos ) {
    return arg;
  }
  std::string out = "'";
  for ( char c : arg ) {
    out += c == '\'' ? std::string( "'\\''" ) : std::string( 1, c );
  }
  return out + "'";
}

/* Split --ssh="ssh -p 2222" the way a shell would (quotes, no expansion). */
static std::vector<std::string> split_words( const std::string& s )
{
  std::vector<std::string> words;
  std::string cur;
  bool in_word = false;
  char quote = 0;
  for ( char c : s ) {
    if ( quote ) {
      if ( c == quote ) {
        quote = 0;
      } else {
        cur += c;
      }
    } else if ( c == '"' || c == '\'' ) {
      quote = c;
      in_word = true;
    } else if ( c == ' ' || c == '\t' ) {
      if ( in_word ) {
        words.push_back( cur );
        cur.clear();
        in_word = false;
      }
    } else {
      cur += c;
      in_word = true;
    }
  }
  if ( in_word ) {
    words.push_back( cur );
  }
  return words;
}

static std::string join_win( const std::vector<std::string>& argv )
{
  std::string line;
  for ( const std::string& a : argv ) {
    line += ( line.empty() ? "" : " " ) + win_quote( a );
  }
  return line;
}

/* The text without its terminal escape codes (CSI and OSC), even one that is still incomplete.
   A Windows sshd can put one anywhere, also in the middle of a word. */
static std::string strip_escapes( const std::string& s )
{
  std::string out;
  for ( size_t i = 0; i < s.size(); i++ ) {
    if ( s[i] != '\033' ) {
      out += s[i];
    } else if ( ++i < s.size() && s[i] == '[' ) { /* CSI: ends with a character from @ to ~ */
      while ( ++i < s.size() && ( s[i] < '@' || s[i] > '~' ) ) {
      }
    } else if ( i < s.size() && s[i] == ']' ) { /* OSC: ends with BEL or ESC \ */
      while ( ++i < s.size() && s[i] != '\007' && s[i - 1] != '\033' ) {
      }
    }
  }
  return out;
}

/* True if a partial line could still turn out to hold a "MOSH ..." message. */
static bool may_hold_mosh_line( const std::string& partial )
{
  static const std::string tag = "MOSH";
  if ( partial.find( tag ) != std::string::npos ) {
    return true;
  }
  for ( size_t k = std::min( partial.size(), tag.size() - 1 ); k > 0; k-- ) {
    if ( partial.compare( partial.size() - k, k, tag, 0, k ) == 0 ) {
      return true;
    }
  }
  return false;
}

/* Run argv and wait; -1 if it cannot start.  With `on_line`, its stdout and
   stderr are read here: complete lines containing "MOSH " go to on_line
   (a Windows sshd puts terminal escape codes in front of the text),
   everything else is passed through to our stdout as it arrives (so prompts
   without a newline still show).  stdin stays on the console. */
static int run( const std::vector<std::string>& argv, void ( *on_line )( const std::string& ) )
{
  SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
  HANDLE rd = NULL, wr = NULL;
  STARTUPINFOW si;
  ZeroMemory( &si, sizeof si );
  si.cb = sizeof si;
  if ( on_line ) {
    if ( !CreatePipe( &rd, &wr, &sa, 0 ) ) {
      return -1;
    }
    SetHandleInformation( rd, HANDLE_FLAG_INHERIT, 0 );
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle( STD_INPUT_HANDLE );
    si.hStdOutput = wr;
    si.hStdError = wr;
  }
  std::wstring cmd = widen( join_win( argv ) );
  PROCESS_INFORMATION pi;
  if ( !CreateProcessW( NULL, &cmd[0], NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi ) ) {
    if ( on_line ) {
      CloseHandle( rd );
      CloseHandle( wr );
    }
    return -1;
  }
  CloseHandle( pi.hThread );
  if ( on_line ) {
    CloseHandle( wr );
    std::string pending;
    char buf[4096];
    DWORD n;
    while ( ReadFile( rd, buf, sizeof buf, &n, NULL ) && n > 0 ) {
      pending.append( buf, n );
      size_t nl;
      while ( ( nl = pending.find( '\n' ) ) != std::string::npos ) {
        std::string line = pending.substr( 0, nl + 1 );
        pending.erase( 0, nl + 1 );
        if ( strip_escapes( line ).find( "MOSH " ) != std::string::npos ) {
          on_line( line );
        } else {
          fwrite( line.data(), 1, line.size(), stdout );
        }
      }
      /* A partial line that can no longer be a MOSH line is shown at once. */
      if ( !pending.empty() && !may_hold_mosh_line( strip_escapes( pending ) ) ) {
        fwrite( pending.data(), 1, pending.size(), stdout );
        pending.clear();
      }
      fflush( stdout );
    }
    fwrite( pending.data(), 1, pending.size(), stdout );
    fflush( stdout );
    CloseHandle( rd );
  }
  WaitForSingleObject( pi.hProcess, INFINITE );
  DWORD code = 0;
  GetExitCodeProcess( pi.hProcess, &code );
  CloseHandle( pi.hProcess );
  return (int)code;
}

/* `mosh --fake-proxy FAMILY HOST PORT`, run by ssh as its ProxyCommand (as in
   mosh.pl): connect to the host, report the address actually reached on
   stderr as "MOSH IP <addr>", then relay stdin/stdout to the connection.
   This is how the launcher learns which address ssh used. */
static DWORD WINAPI proxy_stdin_thread( LPVOID arg )
{
  SOCKET sock = (SOCKET)arg;
  HANDLE in = GetStdHandle( STD_INPUT_HANDLE );
  char buf[16384];
  DWORD n;
  while ( ReadFile( in, buf, sizeof buf, &n, NULL ) && n > 0 ) {
    for ( DWORD off = 0; off < n; ) {
      int w = send( sock, buf + off, (int)( n - off ), 0 );
      if ( w <= 0 ) {
        ExitProcess( 0 );
      }
      off += w;
    }
  }
  shutdown( sock, SD_SEND );
  return 0;
}

static int fake_proxy( const std::string& family, const std::string& host, const std::string& port )
{
  win32_init_sockets();
  addrinfo hints;
  memset( &hints, 0, sizeof hints );
  hints.ai_family = family == "inet" ? AF_INET : family == "inet6" ? AF_INET6 : AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* res;
  if ( getaddrinfo( host.c_str(), port.c_str(), &hints, &res ) != 0 ) {
    die( "could not resolve hostname ", host );
  }
  SOCKET sock = INVALID_SOCKET;
  char ip[NI_MAXHOST] = "";
  for ( addrinfo* ai = res; ai; ai = ai->ai_next ) {
    sock = socket( ai->ai_family, ai->ai_socktype, ai->ai_protocol );
    if ( sock == INVALID_SOCKET ) {
      continue;
    }
    if ( connect( sock, ai->ai_addr, (int)ai->ai_addrlen ) == 0
         && getnameinfo( ai->ai_addr, (int)ai->ai_addrlen, ip, sizeof ip, NULL, 0, NI_NUMERICHOST ) == 0 ) {
      break;
    }
    closesocket( sock );
    sock = INVALID_SOCKET;
  }
  freeaddrinfo( res );
  if ( sock == INVALID_SOCKET ) {
    die( "could not connect to ", host + " port " + port );
  }
  fprintf( stderr, "MOSH IP %s\n", ip );
  fflush( stderr );

  HANDLE th = CreateThread( NULL, 0, proxy_stdin_thread, (LPVOID)sock, 0, NULL );
  if ( !th ) {
    die( "CreateThread failed" );
  }
  HANDLE out = GetStdHandle( STD_OUTPUT_HANDLE );
  char buf[16384];
  int n;
  while ( ( n = recv( sock, buf, sizeof buf, 0 ) ) > 0 ) {
    for ( int off = 0; off < n; ) {
      DWORD w;
      if ( !WriteFile( out, buf + off, n - off, &w, NULL ) ) {
        return 0;
      }
      off += w;
    }
  }
  return 0;
}

/* What ssh told us. */
static std::string remote_ip, remote_port, remote_key;

static void on_mosh_line( const std::string& line )
{
  /* MOSH CONNECT may be mixed with terminal escape codes: find it without them, and
     take only the characters a port or key can contain.  MOSH IP comes from our own
     proxy, at the start of a line and before any remote output; as in mosh.pl, a
     second one is the remote side trying to send us elsewhere. */
  char a[NI_MAXHOST], b[64];
  const std::string text = strip_escapes( line );
  size_t connect = text.find( "MOSH CONNECT " );
  if ( sscanf( line.c_str(), "MOSH IP %1024[0-9A-Fa-f:.%]", a ) == 1 ) {
    if ( !remote_ip.empty() ) {
      die( "error: detected attempt to redefine MOSH IP." );
    }
    remote_ip = a;
  } else if ( connect != std::string::npos
              && sscanf( text.c_str() + connect, "MOSH CONNECT %15[0-9] %22[A-Za-z0-9+/]", a, b ) == 2 ) {
    remote_port = a;
    remote_key = b;
  } else {
    fwrite( line.data(), 1, line.size(), stdout );
  }
}

/* Value of an `--opt=value` or `--opt value` option. */
static bool opt_value( const std::string& a, const char* name, int& i, int argc, char** argv, std::string& val )
{
  std::string n( name );
  if ( a.compare( 0, n.size() + 1, n + "=" ) == 0 ) {
    val = a.substr( n.size() + 1 );
    return true;
  }
  if ( a == n ) {
    if ( ++i >= argc ) {
      die( "option requires an argument: ", n );
    }
    val = argv[i];
    return true;
  }
  return false;
}

int main( int, char** )
{
  /* UTF-8 argv: the CRT's argv is in the ANSI code page. */
  int argc;
  LPWSTR* wargv = CommandLineToArgvW( GetCommandLineW(), &argc );
  std::vector<std::string> args_utf8;
  for ( int i = 0; i < argc; i++ ) {
    args_utf8.push_back( narrow( wargv[i] ) );
  }
  std::vector<char*> args_ptr;
  for ( std::string& s : args_utf8 ) {
    args_ptr.push_back( &s[0] );
  }
  char** argv = args_ptr.data();

  if ( argc == 5 && args_utf8[1] == "--fake-proxy" ) {
    return fake_proxy( args_utf8[2], args_utf8[3], args_utf8[4] );
  }

  std::vector<std::string> ssh = { "ssh" };
  std::string server = "mosh-server", client, predict, port, family;
  bool predict_overwrite = false, ssh_pty = true;
  int i = 1;
  for ( ; i < argc; i++ ) {
    std::string a = argv[i], v;
    if ( a == "--" ) {
      i++;
      break;
    } else if ( a == "--help" ) {
      fputs( USAGE, stdout );
      return 0;
    } else if ( a == "--version" ) {
      puts( "mosh (Windows launcher) 1.4.0\nLicense GPLv3+: GNU GPL version 3 or later "
            "<http://gnu.org/licenses/gpl.html>." );
      return 0;
    } else if ( opt_value( a, "--ssh", i, argc, argv, v ) ) {
      ssh = split_words( v );
      if ( ssh.empty() ) {
        die( "empty --ssh" );
      }
    } else if ( opt_value( a, "--server", i, argc, argv, server ) || opt_value( a, "--client", i, argc, argv, client )
                || opt_value( a, "--predict", i, argc, argv, predict ) || opt_value( a, "--port", i, argc, argv, port )
                || opt_value( a, "-p", i, argc, argv, port ) || opt_value( a, "--family", i, argc, argv, family ) ) {
    } else if ( a == "-a" ) {
      predict = "always";
    } else if ( a == "-n" ) {
      predict = "never";
    } else if ( a == "-4" ) {
      family = "inet";
    } else if ( a == "-6" ) {
      family = "inet6";
    } else if ( a == "--predict-overwrite" ) {
      predict_overwrite = true;
    } else if ( a == "--no-ssh-pty" ) {
      ssh_pty = false;
    } else if ( !a.empty() && a[0] == '-' ) {
      fputs( USAGE, stderr );
      die( "unknown option: ", a );
    } else {
      break;
    }
  }
  if ( i >= argc ) {
    fputs( USAGE, stderr );
    return 255;
  }
  std::string userhost = argv[i++];
  std::vector<std::string> command( argv + i, argv + argc );
  if ( !command.empty() && command[0] == "--" ) { /* mosh host -- command */
    command.erase( command.begin() );
  }
  if ( family != "" && family != "inet" && family != "inet6" ) {
    die( "unsupported --family: ", family );
  }

  wchar_t self_w[MAX_PATH];
  GetModuleFileNameW( NULL, self_w, MAX_PATH );
  std::string self = narrow( self_w );

  /* Start mosh-server over ssh. */
  std::string remote = server + " new -s -c 256 -l LANG=en_US.UTF-8";
  if ( !port.empty() ) {
    remote += " -p " + sh_quote( port );
  }
  if ( !command.empty() ) {
    remote += " --";
    for ( const std::string& c : command ) {
      remote += " " + sh_quote( c );
    }
  }
  std::vector<std::string> s = ssh;
  /* Our own proxy tells us the address ssh really connects to (see fake_proxy).
     Always quoted: Git's ssh runs it through a POSIX shell, which eats bare backslashes. */
  s.push_back( "-S" );
  s.push_back( "none" );
  s.push_back( "-o" );
  s.push_back( "ProxyCommand=\"" + self + "\" --fake-proxy " + ( family.empty() ? "any" : family ) + " %h %p" );
  s.push_back( "-n" );
  if ( ssh_pty ) {
    s.push_back( "-tt" );
  }
  if ( family == "inet" ) {
    s.push_back( "-4" );
  } else if ( family == "inet6" ) {
    s.push_back( "-6" );
  }
  s.push_back( userhost );
  s.push_back( "--" );
  s.push_back( remote );

  /* CreateProcess must not pick up an ssh.exe lying in the current directory. */
  SetEnvironmentVariableW( L"NoDefaultCurrentDirectoryInExePath", L"1" );
  if ( run( s, on_mosh_line ) < 0 ) {
    die( "could not run ssh: ", ssh[0] );
  }
  if ( remote_ip.empty() ) {
    die( "did not find remote IP address (is SSH ProxyCommand disabled?)" );
  }
  if ( remote_key.size() != 22 ) {
    die( "did not find mosh server startup message. (Have you installed mosh on your server?)" );
  }
  const std::string &ip = remote_ip, &mport = remote_port, &key = remote_key;

  /* Run mosh-client.exe from our own directory. */
  if ( client.empty() ) {
    const std::string& dir = self;
    client = dir.substr( 0, dir.find_last_of( "\\/" ) + 1 ) + "mosh-client.exe";
  }
  SetEnvironmentVariableW( L"MOSH_KEY", widen( key ).c_str() );
  if ( !predict.empty() ) {
    SetEnvironmentVariableW( L"MOSH_PREDICTION_DISPLAY", widen( predict ).c_str() );
  }
  if ( predict_overwrite ) {
    SetEnvironmentVariableW( L"MOSH_PREDICTION_OVERWRITE", L"yes" );
  }
  int code = run( { client, ip, mport }, NULL );
  if ( code < 0 ) {
    die( "could not run ", client );
  }
  return code;
}
