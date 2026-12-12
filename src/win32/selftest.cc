/* Checks for the Windows-specific pieces: UTF-8 decode/encode with 32-bit
   code points (Windows wchar_t is 16 bits) and the wcwidth table. */
#include <cstdio>
#include <string>

#include "src/terminal/parser.h"
#include "src/terminal/terminalframebuffer.h"

static int failures = 0;

static void check( bool ok, const char* what )
{
  if ( !ok ) {
    fprintf( stderr, "FAIL: %s\n", what );
    failures++;
  }
}

static std::u32string decode( const std::string& bytes )
{
  Parser::UTF8Parser parser;
  Parser::Actions actions;
  for ( char c : bytes ) {
    parser.input( c, actions );
  }
  std::u32string out;
  for ( const auto& a : actions ) {
    if ( a->char_present ) {
      out += a->ch;
    }
  }
  return out;
}

int main()
{
  /* "é", "€", "😀" (outside the BMP), then an invalid byte. */
  std::u32string got = decode( "\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\xFF" );
  check( got == U"é€\U0001F600�", "UTF-8 decode to 32-bit code points" );

  std::string enc;
  Terminal::Cell::append_to_str( enc, U'\U0001F600' );
  check( enc == "\xF0\x9F\x98\x80", "UTF-8 encode of a non-BMP code point" );

  check( wcwidth( U'a' ) == 1, "wcwidth(a) == 1" );
  check( wcwidth( U'́' ) == 0, "wcwidth(combining acute) == 0" );
  check( wcwidth( U'中' ) == 2, "wcwidth(CJK) == 2" );
  check( wcwidth( U'\U0001F600' ) == 2, "wcwidth(emoji) == 2" );
  check( wcwidth( U'\x07' ) == -1, "wcwidth(BEL) == -1" );

  if ( failures == 0 ) {
    puts( "win32 selftest: all passed" );
  }
  return failures != 0;
}
