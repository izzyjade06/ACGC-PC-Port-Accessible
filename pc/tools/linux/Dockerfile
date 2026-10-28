# Dockerfile - 32-bit (i686) Linux build environment for the Animal Crossing PC port.
#
# amd64 Debian 12 with the i386 multiarch libraries; the game is compiled with
# the host GCC in -m32 mode (pc/cmake/Toolchain-linux32.cmake), exactly like a
# native build on a 64-bit Debian/Ubuntu machine with gcc-multilib.
#
# Stages:
#   build  - compiler, CMake, Ninja, 32-bit GL headers and SDL2 built from
#            source (used by CI and pc/tools/linux/docker_build.sh)
#   smoke  - a player's machine: plain Debian 12 with only the 32-bit runtime
#            libraries README.md asks players to install (no SDL2), plus Xvfb,
#            a PulseAudio server (null sink) and Speech Dispatcher with
#            espeak-ng, to boot the game headless (pc/tools/linux/docker_run.sh)
#
#   docker build --platform linux/amd64 --target build -t acgc-linux32-build pc/tools/linux
#   docker build --platform linux/amd64 --target smoke -t acgc-linux32-smoke pc/tools/linux
#
# Both stages are x86-64 only (gcc-multilib and the i386 packages exist only
# for amd64), so the scripts always pass --platform linux/amd64.

FROM debian:bookworm-slim AS build

ENV DEBIAN_FRONTEND=noninteractive
# The -dev:i386 packages after the tools are what SDL2's video/audio backends
# need at build time (headers; the libraries themselves are loaded at runtime).
RUN dpkg --add-architecture i386 \
 && apt-get update \
 && apt-get install -y --no-install-recommends \
        ca-certificates cmake curl file gcc-multilib g++-multilib make ninja-build \
        pkgconf rsync \
        libgl-dev:i386 libegl-dev:i386 libgles-dev:i386 libdrm-dev:i386 libgbm-dev:i386 \
        libx11-dev:i386 libxext-dev:i386 libxcursor-dev:i386 libxfixes-dev:i386 \
        libxi-dev:i386 libxinerama-dev:i386 libxrandr-dev:i386 libxss-dev:i386 \
        libxxf86vm-dev:i386 libxkbcommon-dev:i386 libwayland-dev:i386 libdecor-0-dev:i386 \
        libasound2-dev:i386 libpulse-dev:i386 libpipewire-0.3-dev:i386 libsndio-dev:i386 \
        libsamplerate0-dev:i386 libdbus-1-dev:i386 libibus-1.0-dev:i386 libudev-dev:i386 \
 && rm -rf /var/lib/apt/lists/*

# SDL2 (the same version as the Windows build), built with SDL's default of
# loading X11, Wayland, PulseAudio, PipeWire, ALSA, ... at runtime. The copy
# bundled next to the game then needs only libc, where Debian's libSDL2 links
# all of them directly and would fail to start without each 32-bit library.
ARG SDL2_VERSION=2.32.10
ARG SDL2_SHA256=5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165
RUN curl -fsSL -o /tmp/sdl2.tar.gz \
        "https://github.com/libsdl-org/SDL/releases/download/release-${SDL2_VERSION}/SDL2-${SDL2_VERSION}.tar.gz" \
 && echo "${SDL2_SHA256}  /tmp/sdl2.tar.gz" | sha256sum -c - \
 && tar -xzf /tmp/sdl2.tar.gz -C /tmp \
 && PKG_CONFIG_LIBDIR=/usr/lib/i386-linux-gnu/pkgconfig:/usr/share/pkgconfig \
    cmake -S "/tmp/SDL2-${SDL2_VERSION}" -B /tmp/sdl2-build -G Ninja \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS=-m32 -DCMAKE_CXX_FLAGS=-m32 \
        -DCMAKE_INSTALL_PREFIX=/opt/sdl2 -DSDL_STATIC=OFF -DSDL_TEST=OFF \
 && cmake --build /tmp/sdl2-build \
 && cmake --install /tmp/sdl2-build \
 && rm -rf /tmp/sdl2.tar.gz /tmp/sdl2-build "/tmp/SDL2-${SDL2_VERSION}"
ENV CMAKE_PREFIX_PATH=/opt/sdl2

WORKDIR /work

FROM debian:bookworm-slim AS smoke

ENV DEBIAN_FRONTEND=noninteractive
RUN dpkg --add-architecture i386 \
 && apt-get update \
 && apt-get install -y --no-install-recommends \
        libgl1:i386 libgl1-mesa-dri:i386 libpulse0:i386 \
        xauth xvfb pulseaudio \
        espeak-ng speech-dispatcher speech-dispatcher-espeak-ng \
 && rm -rf /var/lib/apt/lists/*
