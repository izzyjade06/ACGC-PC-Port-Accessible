# CMake toolchain file for Linux i686 (32-bit).
# Uses the i686-linux-gnu cross compiler when it is installed, otherwise the
# host GCC in multilib mode (Debian/Ubuntu: gcc-multilib g++-multilib;
# Fedora: glibc-devel.i686 libstdc++-devel.i686).
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR i686)

find_program(PC_I686_GCC i686-linux-gnu-gcc)
find_program(PC_I686_GXX i686-linux-gnu-g++)
if(PC_I686_GCC AND PC_I686_GXX)
    set(CMAKE_C_COMPILER ${PC_I686_GCC})
    set(CMAKE_CXX_COMPILER ${PC_I686_GXX})
else()
    set(CMAKE_C_COMPILER gcc)
    set(CMAKE_CXX_COMPILER g++)
endif()
set(CMAKE_C_FLAGS_INIT "-m32")
set(CMAKE_CXX_FLAGS_INIT "-m32")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-m32")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-m32")

# pkg-config fallback (SDL2 is normally found through its CMake package):
# point it at the 32-bit .pc files on multiarch distributions.
if(NOT DEFINED ENV{PKG_CONFIG_LIBDIR} AND EXISTS "/usr/lib/i386-linux-gnu/pkgconfig")
    set(ENV{PKG_CONFIG_LIBDIR} "/usr/lib/i386-linux-gnu/pkgconfig:/usr/share/pkgconfig")
endif()
