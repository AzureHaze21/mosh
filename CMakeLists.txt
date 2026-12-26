# Native Windows build of mosh (MSYS2 UCRT64 / MinGW-w64).
# Other platforms keep using autotools: ./autogen.sh && ./configure && make
cmake_minimum_required(VERSION 3.20)
project(mosh VERSION 1.4.0 LANGUAGES CXX RC)

if(NOT WIN32)
  message(FATAL_ERROR "CMakeLists.txt is the Windows build only; use autotools elsewhere.")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(PROTOBUF REQUIRED protobuf-lite)
pkg_check_modules(CRYPTO REQUIRED libcrypto)
pkg_check_modules(ZLIB REQUIRED zlib)
find_program(PROTOC protoc REQUIRED)

# Generated headers: src/include/config.h, src/include/version.h, src/protobufs/*.pb.h
set(GEN ${CMAKE_BINARY_DIR}/gen)
file(MAKE_DIRECTORY ${GEN}/src/include ${GEN}/src/protobufs)
file(WRITE ${GEN}/src/include/config.h [=[
/* Windows build configuration (stands in for autoconf's config.h). */
#define PACKAGE_STRING "mosh 1.4.0"
#define PACKAGE_VERSION "1.4.0"
#define HAVE_CURSES_H 1
#define HAVE_CLOCK_GETTIME 1
#define HAVE_GETTIMEOFDAY 1
#define HAVE_GETENTROPY 1
#define HAVE_FORKPTY 1
#define HAVE_CFMAKERAW 1
#define HAVE_STRINGS_H 1
#define HAVE_DECL___BUILTIN_CTZ 1
#define HAVE_DECL___BUILTIN_BSWAP64 1
#define HAVE_DECL_BE64TOH 0
#define HAVE_DECL_BETOH64 0
#define USE_OPENSSL_AES 1
#define USE_AES_OCB_FROM_OPENSSL 1
]=])
file(WRITE ${GEN}/src/include/version.h "#define BUILD_VERSION \"mosh-1.4.0-windows\"\n")

set(PROTOS hostinput userinput transportinstruction)
set(PROTO_SRCS)
foreach(p ${PROTOS})
  set(out ${GEN}/src/protobufs/${p}.pb.cc ${GEN}/src/protobufs/${p}.pb.h)
  add_custom_command(OUTPUT ${out}
    COMMAND ${PROTOC} --proto_path=${CMAKE_SOURCE_DIR}/src/protobufs --cpp_out=${GEN}/src/protobufs ${p}.proto
    DEPENDS ${CMAKE_SOURCE_DIR}/src/protobufs/${p}.proto)
  list(APPEND PROTO_SRCS ${out})
endforeach()

add_compile_definitions(_WIN32_WINNT=0x0A00 __USE_MINGW_ANSI_STDIO=1)
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${CMAKE_SOURCE_DIR}/src/win32/compat.h>")
include_directories(${CMAKE_SOURCE_DIR} ${GEN} ${GEN}/src/include ${CMAKE_SOURCE_DIR}/src/win32/include ${PROTOBUF_INCLUDE_DIRS})
# Self-contained .exe files: no MinGW, protobuf or OpenSSL DLLs to ship.
add_link_options(-static -static-libgcc -static-libstdc++)

add_library(moshprotos STATIC ${PROTO_SRCS})
target_link_libraries(moshprotos PUBLIC ${PROTOBUF_STATIC_LDFLAGS})

add_library(moshutil STATIC
  src/util/locale_utils.cc src/util/swrite.cc src/util/select.cc src/util/timestamp.cc
  src/win32/posix.cc src/win32/console.cc src/win32/pty.cc)
target_link_libraries(moshutil PUBLIC ws2_32 bcrypt)

add_library(moshcrypto STATIC src/crypto/base64.cc src/crypto/crypto.cc src/crypto/ocb_openssl.cc)
target_link_libraries(moshcrypto PUBLIC moshutil ${CRYPTO_STATIC_LDFLAGS})

add_library(moshnetwork STATIC
  src/network/network.cc src/network/transportfragment.cc src/network/compressor.cc)
target_link_libraries(moshnetwork PUBLIC moshcrypto moshprotos ${ZLIB_STATIC_LDFLAGS})

add_library(moshterminal STATIC
  src/terminal/parseraction.cc src/terminal/parser.cc src/terminal/parserstate.cc
  src/terminal/terminal.cc src/terminal/terminaldispatcher.cc src/terminal/terminaldisplay.cc
  src/terminal/terminaldisplayinit.cc src/terminal/terminalframebuffer.cc
  src/terminal/terminalfunctions.cc src/terminal/terminaluserinput.cc)
target_link_libraries(moshterminal PUBLIC moshutil)

add_library(moshstatesync STATIC src/statesync/completeterminal.cc src/statesync/user.cc)
target_link_libraries(moshstatesync PUBLIC moshterminal moshprotos)

add_executable(mosh-client
  src/frontend/mosh-client.cc src/frontend/stmclient.cc src/frontend/terminaloverlay.cc)
target_link_libraries(mosh-client moshstatesync moshnetwork)

add_executable(mosh-server src/frontend/mosh-server.cc src/win32/utf8.rc)
target_link_libraries(mosh-server moshstatesync moshnetwork)

add_executable(mosh src/frontend/mosh-launcher.cc)
target_link_libraries(mosh moshutil)

# Unit tests (the shell-based end-to-end tests need tmux and are not ported).
enable_testing()
foreach(t ocb-aes encrypt-decrypt base64 nonce-incr)
  set(srcs src/tests/${t}.cc)
  if(t STREQUAL ocb-aes OR t STREQUAL encrypt-decrypt)
    list(APPEND srcs src/tests/test_utils.cc)
  endif()
  if(t STREQUAL base64)
    find_program(PERL perl REQUIRED)
    file(WRITE ${GEN}/base64_vector.cc "#include \"src/tests/base64_vector.h\"\n#include \"base64_vector.inc\"\n")
    add_custom_command(OUTPUT ${GEN}/base64_vector.inc
      COMMAND ${PERL} ${CMAKE_SOURCE_DIR}/src/tests/genbase64.pl > ${GEN}/base64_vector.inc
      DEPENDS ${CMAKE_SOURCE_DIR}/src/tests/genbase64.pl)
    set_source_files_properties(${GEN}/base64_vector.cc PROPERTIES OBJECT_DEPENDS ${GEN}/base64_vector.inc)
    list(APPEND srcs ${GEN}/base64_vector.cc)
  endif()
  add_executable(test-${t} ${srcs})
  target_link_libraries(test-${t} moshnetwork)
  add_test(NAME ${t} COMMAND test-${t})
endforeach()
add_executable(test-win32 src/win32/selftest.cc)
target_link_libraries(test-win32 moshterminal)
add_test(NAME win32 COMMAND test-win32)
add_executable(test-e2e src/win32/e2e.cc src/win32/utf8.rc)
target_link_libraries(test-e2e moshutil)
add_test(NAME e2e-local COMMAND test-e2e $<SHELL_PATH:$<TARGET_FILE_DIR:mosh-server>>)
add_executable(test-launcher src/win32/launchertest.cc)
target_link_libraries(test-launcher moshutil)
add_test(NAME launcher COMMAND test-launcher $<SHELL_PATH:$<TARGET_FILE_DIR:mosh>>)
