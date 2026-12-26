# mosh on Windows (native port)

Native Win32 builds of `mosh.exe`, `mosh-client.exe` and `mosh-server.exe`, with no Cygwin.
Each `.exe` is statically linked and needs only Windows system DLLs. Requires Windows 10 1809 or later, because the server uses ConPTY. On 1809, the server cannot handle non-ASCII profile folders or commands; that needs 1903.

## Build

Install [MSYS2](https://www.msys2.org/), then in an **MSYS2 UCRT64** shell:

```sh
pacman -S --needed mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,protobuf,openssl,zlib,pkgconf} perl
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
cd build && ctest      # unit tests, a launcher test and a local client/server end-to-end test
```

Copy `build/mosh.exe`, `build/mosh-client.exe` and `build/mosh-server.exe` anywhere. Keep `mosh.exe` and `mosh-client.exe` in the same folder.

## Use

```powershell
mosh user@host                  # any mosh server: Linux, macOS, or Windows (below)
mosh --ssh="ssh -p 2222" host
mosh host -- powershell
```

`mosh.exe` runs the first `ssh.exe` on your `PATH` (Windows' own OpenSSH client or Git's), never one in the current folder. Like the original `mosh` script, it runs ssh with its own `ProxyCommand` to learn which address ssh connected to, so a `ProxyCommand` or `ProxyJump` from your ssh config is not used. It supports `--ssh`, `--server`, `--client`, `-p/--port`, `--predict`/`-a`/`-n`, `--predict-overwrite`, `-4/-6` and `--no-ssh-pty`.

**Windows as the server:** enable the OpenSSH Server feature, put `mosh-server.exe` on the `PATH`, and allow inbound UDP 60000–61000 in the firewall. The default shell is `%COMSPEC%` (cmd.exe). To run another shell, use `mosh host -- powershell`. The command after `--` is quoted for a POSIX shell, so against a Windows server keep it to simple words without spaces or quotes. Set `MOSH_SERVER_LOG=C:\path\file.log` to keep the detached server's diagnostics.

## How the port works

| POSIX in upstream | Windows replacement (`src/win32/`) |
|---|---|
| `forkpty`, `TIOCSWINSZ` | ConPTY (`pty.cc`) |
| `fork` to detach from ssh | re-launch detached, outside the ssh job object (`pty.cc`) |
| termios raw mode, `SIGWINCH` | console modes + VT input, a console-reader thread (`console.cc`) |
| `pselect` + signals | Winsock `select`; console and ConPTY are bridged through loopback sockets |
| terminfo | built-in xterm-256color answers (`posix.cc`) |
| `/dev/urandom`, `recvmsg` | `BCryptGenRandom`, `recvfrom` |
| 32-bit `wchar_t` | code points are `char32_t`; UTF-8 through `mbrtoc32`/`c32rtomb`; `wcwidth` from [widecharwidth](https://github.com/ridiculousfish/widecharwidth) (public domain, Unicode 17), corrected to match glibc |

Missing POSIX headers have small shims in `src/win32/include/`, and `src/win32/compat.h` is force-included. Changes to upstream code are limited to `#ifdef _WIN32` blocks and the switch from `wchar_t` to `char32_t`. The autotools build for other platforms is unchanged.

**Not supported on Windows:** ECN congestion signals, suspend (`Ctrl-^ Ctrl-Z`), utmp and the "detached session" warning, motd, and the launcher options `--local`, `--bind-server` and `--experimental-remote-ip`.
