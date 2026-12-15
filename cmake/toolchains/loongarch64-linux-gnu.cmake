# Cross-compilation toolchain for LoongArch64 Linux (Loongson 2K0300/2K0301
# competition target). Override compilers/emulator through environment:
#   LOONGARCH_CC, LOONGARCH_CXX, LOONGARCH_SYSROOT, LOONGARCH_CROSS_EMULATOR
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR loongarch64)

if(DEFINED ENV{LOONGARCH_CC} AND NOT "$ENV{LOONGARCH_CC}" STREQUAL "")
    set(CMAKE_C_COMPILER "$ENV{LOONGARCH_CC}")
else()
    set(CMAKE_C_COMPILER "loongarch64-linux-gnu-gcc-13")
endif()
if(DEFINED ENV{LOONGARCH_CXX} AND NOT "$ENV{LOONGARCH_CXX}" STREQUAL "")
    set(CMAKE_CXX_COMPILER "$ENV{LOONGARCH_CXX}")
else()
    set(CMAKE_CXX_COMPILER "loongarch64-linux-gnu-g++-13")
endif()

if(DEFINED ENV{LOONGARCH_SYSROOT} AND NOT "$ENV{LOONGARCH_SYSROOT}" STREQUAL "")
    set(CMAKE_FIND_ROOT_PATH "$ENV{LOONGARCH_SYSROOT}")
elseif(EXISTS "/usr/loongarch64-linux-gnu")
    set(CMAKE_FIND_ROOT_PATH "/usr/loongarch64-linux-gnu")
endif()
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

if(DEFINED ENV{LOONGARCH_CROSS_EMULATOR} AND NOT "$ENV{LOONGARCH_CROSS_EMULATOR}" STREQUAL "")
    set(CMAKE_CROSSCOMPILING_EMULATOR "$ENV{LOONGARCH_CROSS_EMULATOR}" CACHE STRING
        "Emulator prefix for LoongArch64 test binaries" FORCE)
else()
    set(CMAKE_CROSSCOMPILING_EMULATOR qemu-loongarch64-static -L /usr/loongarch64-linux-gnu
        CACHE STRING "Emulator prefix for LoongArch64 test binaries" FORCE)
endif()
