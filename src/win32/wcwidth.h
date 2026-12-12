/* wcwidth(3) for Windows (Unicode 17, table from widecharwidth, public domain).
   mosh code points are char32_t; Windows wchar_t is only 16 bits. */
#ifndef MOSH_WIN32_WCWIDTH_H
#define MOSH_WIN32_WCWIDTH_H

#include "src/win32/widechar_width.h"

static inline int wcwidth( char32_t c )
{
  int w = widechar_wcwidth( c );
  switch ( w ) {
    case widechar_combining:
      return 0;
    case widechar_ambiguous:
    case widechar_private_use:
      return 1;
    case widechar_widened_in_9:
      return 2;
    case widechar_nonprint:
    case widechar_unassigned:
    case widechar_non_character:
      return -1;
    default:
      return w;
  }
}

#endif
