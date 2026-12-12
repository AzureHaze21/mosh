/* Windows shim for the terminfo calls mosh makes.  Windows Terminal and
   conhost speak xterm-256color, so answer from a built-in table. */
#pragma once
#ifndef OK
#define OK 0
#endif
#ifdef __cplusplus
extern "C" {
#endif
int setupterm( const char* term, int fd, int* errret );
int tigetflag( const char* capname );
int tigetnum( const char* capname );
char* tigetstr( const char* capname );
#ifdef __cplusplus
}
#endif
