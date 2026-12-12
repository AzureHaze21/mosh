/* Windows shim for BSD <err.h>. */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
__attribute__( ( noreturn ) ) void err( int eval, const char* fmt, ... );
__attribute__( ( noreturn ) ) void errx( int eval, const char* fmt, ... );
void warn( const char* fmt, ... );
void warnx( const char* fmt, ... );
#ifdef __cplusplus
}
#endif
