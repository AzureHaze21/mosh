/* Windows shim for <pwd.h>: the current user only, from the environment. */
#pragma once
struct passwd
{
  char* pw_name;
  char* pw_dir;
  char* pw_shell;
};
#ifdef __cplusplus
extern "C" {
#endif
int getuid( void );
struct passwd* getpwuid( int uid );
#ifdef __cplusplus
}
#endif
