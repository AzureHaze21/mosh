/* Client side console handling on Windows: termios-style raw mode, and a
   thread that turns console input into a socket for the select() loop. */
#include <cstdio>
#include <string>

#include <termios.h>

#include "src/util/select.h"

static BOOL WINAPI ctrl_handler( DWORD type )
{
  switch ( type ) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
      Select::post_signal( SIGINT );
      return TRUE;
    case CTRL_CLOSE_EVENT:
    case CTRL_LOGOFF_EVENT:
    case CTRL_SHUTDOWN_EVENT:
      Select::post_signal( SIGHUP );
      Sleep( 2000 ); /* the process is killed once we return: give the main loop time to say goodbye */
      return TRUE;
    default:
      return FALSE;
  }
}

extern "C" int tcgetattr( int fd, struct termios* t )
{
  DWORD in_mode, out_mode;
  if ( fd < 0 || fd > 2 || !GetConsoleMode( GetStdHandle( STD_INPUT_HANDLE ), &in_mode )
       || !GetConsoleMode( GetStdHandle( STD_OUTPUT_HANDLE ), &out_mode ) ) {
    errno = ENOTTY;
    return -1;
  }
  t->in_mode = in_mode;
  t->out_mode = out_mode;
  t->in_cp = GetConsoleCP();
  t->out_cp = GetConsoleOutputCP();
  t->raw = 0;
  return 0;
}

extern "C" void cfmakeraw( struct termios* t )
{
  t->raw = 1;
}

extern "C" int tcsetattr( int, int, const struct termios* t )
{
  static bool handler_installed = false;
  if ( !handler_installed ) {
    SetConsoleCtrlHandler( ctrl_handler, TRUE );
    handler_installed = true;
  }

  DWORD in_mode = t->in_mode, out_mode = t->out_mode;
  UINT in_cp = t->in_cp, out_cp = t->out_cp;
  if ( t->raw ) {
    /* No line editing, echo or Ctrl-C processing; keys arrive as VT sequences. */
    in_mode = ENABLE_VIRTUAL_TERMINAL_INPUT | ENABLE_WINDOW_INPUT | ( t->in_mode & ENABLE_EXTENDED_FLAGS )
              | ( t->in_mode & ENABLE_QUICK_EDIT_MODE );
    out_mode
      = t->out_mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING | DISABLE_NEWLINE_AUTO_RETURN;
    in_cp = out_cp = CP_UTF8;
  }
  if ( !SetConsoleMode( GetStdHandle( STD_INPUT_HANDLE ), in_mode )
       || !SetConsoleMode( GetStdHandle( STD_OUTPUT_HANDLE ), out_mode ) ) {
    errno = ENOTTY;
    return -1;
  }
  SetConsoleCP( in_cp );
  SetConsoleOutputCP( out_cp );
  return 0;
}

extern "C" int tcdrain( int )
{
  return 0;
}

static void append_utf8( std::string& out, uint32_t c )
{
  if ( c < 0x80 ) {
    out += (char)c;
  } else if ( c < 0x800 ) {
    out += (char)( 0xC0 | ( c >> 6 ) );
    out += (char)( 0x80 | ( c & 0x3F ) );
  } else if ( c < 0x10000 ) {
    out += (char)( 0xE0 | ( c >> 12 ) );
    out += (char)( 0x80 | ( ( c >> 6 ) & 0x3F ) );
    out += (char)( 0x80 | ( c & 0x3F ) );
  } else {
    out += (char)( 0xF0 | ( c >> 18 ) );
    out += (char)( 0x80 | ( ( c >> 12 ) & 0x3F ) );
    out += (char)( 0x80 | ( ( c >> 6 ) & 0x3F ) );
    out += (char)( 0x80 | ( c & 0x3F ) );
  }
}

static bool send_all( SOCKET s, const char* p, size_t n )
{
  while ( n ) {
    int w = send( s, p, (int)n, 0 );
    if ( w <= 0 ) {
      return false;
    }
    p += w;
    n -= w;
  }
  return true;
}

static DWORD WINAPI input_thread( LPVOID arg )
{
  SOCKET out = (SOCKET)arg;
  HANDLE in = GetStdHandle( STD_INPUT_HANDLE );
  DWORD mode;

  if ( !GetConsoleMode( in, &mode ) ) { /* redirected stdin: pass bytes through */
    char buf[4096];
    DWORD n;
    while ( ReadFile( in, buf, sizeof buf, &n, NULL ) && n > 0 && send_all( out, buf, n ) ) {
    }
  } else {
    INPUT_RECORD recs[128];
    DWORD n;
    WCHAR high = 0;
    while ( ReadConsoleInputW( in, recs, 128, &n ) ) {
      std::string bytes;
      for ( DWORD i = 0; i < n; i++ ) {
        if ( recs[i].EventType == WINDOW_BUFFER_SIZE_EVENT ) {
          Select::post_signal( SIGWINCH );
          continue;
        }
        if ( recs[i].EventType != KEY_EVENT ) {
          continue;
        }
        const KEY_EVENT_RECORD& key = recs[i].Event.KeyEvent;
        WCHAR c = key.uChar.UnicodeChar;
        if ( !key.bKeyDown ) {
          /* Alt+numpad codes and some IME input arrive on the release of Alt. */
          if ( key.wVirtualKeyCode != VK_MENU || c == 0 ) {
            continue;
          }
        } else if ( c == 0 ) {
          /* Ctrl+Space and Ctrl+@ are NUL; any other key without a character is a modifier or the like. */
          bool ctrl = key.dwControlKeyState & ( LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED );
          if ( ctrl && ( key.wVirtualKeyCode == VK_SPACE || key.wVirtualKeyCode == '2' ) ) {
            bytes += '\0';
          }
          continue;
        }
        uint32_t cp;
        if ( c >= 0xD800 && c <= 0xDBFF ) {
          high = c;
          continue;
        } else if ( c >= 0xDC00 && c <= 0xDFFF ) {
          if ( !high ) {
            continue;
          }
          cp = 0x10000 + ( ( high - 0xD800 ) << 10 ) + ( c - 0xDC00 );
          high = 0;
        } else {
          cp = c;
        }
        for ( WORD r = 0; r < std::max<WORD>( 1, recs[i].Event.KeyEvent.wRepeatCount ); r++ ) {
          append_utf8( bytes, cp );
        }
      }
      if ( !bytes.empty() && !send_all( out, bytes.data(), bytes.size() ) ) {
        break;
      }
    }
  }
  closesocket( out ); /* EOF for the main loop */
  return 0;
}

extern "C" int win32_console_input_fd( void )
{
  static int fd = -1;
  if ( fd < 0 ) {
    SOCKET sv[2];
    if ( win32_socketpair( sv ) != 0 ) {
      return -1;
    }
    HANDLE th = CreateThread( NULL, 0, input_thread, (LPVOID)sv[1], 0, NULL );
    if ( !th ) {
      return -1;
    }
    CloseHandle( th );
    fd = (int)sv[0];
  }
  return fd;
}
