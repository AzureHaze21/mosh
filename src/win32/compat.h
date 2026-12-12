/* Windows compatibility layer for mosh.  Force-included (-include) into every
   translation unit of the Windows build; empty elsewhere. */
#ifndef MOSH_WIN32_COMPAT_H
#define MOSH_WIN32_COMPAT_H

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <errno.h>
#include <signal.h>
#include <stddef.h>
#include <sys/types.h>

/* Signals mosh references that the Windows CRT lacks.  They are only ever
   raised by our own console/ctrl handlers through Select::post_signal(). */
#ifndef SIGHUP
#define SIGHUP 1
#endif
#ifndef SIGPIPE
#define SIGPIPE 13
#endif
#ifndef SIGUSR1
#define SIGUSR1 10
#endif
#ifndef SIGCONT
#define SIGCONT 18
#endif
#ifndef SIGSTOP
#define SIGSTOP 19
#endif
#ifndef SIGWINCH
#define SIGWINCH 28
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Start Winsock once; safe to call repeatedly. */
void win32_init_sockets( void );

/* Connected TCP loopback pair; used to turn console input and ConPTY pipes
   into sockets the select() loop can wait on.  Returns 0 on success. */
int win32_socketpair( SOCKET sv[2] );

/* POSIX-style errno for the last Winsock error (EWOULDBLOCK, EMSGSIZE, ...). */
int win32_sock_errno( void );

/* BCryptGenRandom; returns 0 on success like getentropy(3). */
int getentropy( void* buf, size_t len );

int setenv( const char* name, const char* value, int overwrite );
int unsetenv( const char* name );

/* Read from a mosh "fd": console/ConPTY bridges are sockets on Windows. */
ssize_t win32_read( int fd, void* buf, size_t len );

/* Spawn cmdline (UTF-8) inside a new ConPTY of the given size.  Returns a
   socket fd carrying the pseudo console's output (read) and input (write);
   EOF once the child exits.  -1 on error. */
int win32_pty_spawn( const char* cmdline, int cols, int rows );

/* Detach mosh-server from the ssh session: re-run ourselves as a detached
   process, relay its first output, and exit.  Returns only in the child. */
void win32_daemonize( void );
/* Called by the detached child once MOSH CONNECT has been printed. */
void win32_daemon_ready( void );

/* Console helpers for the client. */
int win32_console_input_fd( void );

#ifdef __cplusplus
}
#endif

#endif /* _WIN32 */
#endif /* MOSH_WIN32_COMPAT_H */

#if defined( _WIN32 ) && defined( __cplusplus )
#include "src/win32/wcwidth.h"
#endif
