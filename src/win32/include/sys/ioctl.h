/* Windows shim for <sys/ioctl.h>: window size of the console or a ConPTY. */
#pragma once
struct winsize
{
  unsigned short ws_row, ws_col, ws_xpixel, ws_ypixel;
};
#define TIOCGWINSZ 0x5413
#define TIOCSWINSZ 0x5414
#ifdef __cplusplus
extern "C" {
#endif
int ioctl( int fd, unsigned long request, ... );
#ifdef __cplusplus
}
#endif
