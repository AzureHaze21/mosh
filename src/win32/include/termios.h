/* Windows shim for <termios.h>: saves/restores console modes and code pages. */
#pragma once
struct termios
{
  unsigned long in_mode, out_mode;
  unsigned int in_cp, out_cp;
  int raw;
};
#define TCSANOW 0
#define TCSADRAIN 1
#define TCSAFLUSH 2
#ifdef __cplusplus
extern "C" {
#endif
int tcgetattr( int fd, struct termios* t );
int tcsetattr( int fd, int action, const struct termios* t );
void cfmakeraw( struct termios* t );
int tcdrain( int fd );
#ifdef __cplusplus
}
#endif
