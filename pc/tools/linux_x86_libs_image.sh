# linux_x86_libs_image.sh - Docker build environment shared by
# build_prism_linux_x86.sh and fetch_steamaudio.sh. Sourced, not run.
#
# Ubuntu 22.04 with GCC 14 (ubuntu-toolchain-r PPA) in -m32 multilib mode.
# Building on 22.04 keeps the glibc requirement of the runtime libraries at
# 2.35 or lower, so they load on Ubuntu 22.04+, Debian 12+, Fedora 36+ and
# current Arch.

# shellcheck shell=bash disable=SC2034,SC2016  # sourced; the snippet is for bash -c
LIBS_IMAGE="acgc-linux-x86-libs:jammy-gcc14"
# Highest glibc symbol version a library built here may need.
LIBS_MAX_GLIBC="2.35"
# The Ubuntu 22.04 i386 packages build_prism_linux_x86.sh bundles next to
# libprism.so, at the versions last vendored (pc/lib/prism/linux-x86/SOURCES.txt).
# build_prism_linux_x86.sh refuses to bundle any other version: when Ubuntu
# replaces one, check the new version and update it here.
LIBS_PRISM_BUNDLED="libspeechd2:i386=0.11.1-1ubuntu3 libglib2.0-0:i386=2.72.4-0ubuntu2.10 libpcre3:i386=2:8.39-13ubuntu0.22.04.1"

# The image is x86-64 (gcc-14-multilib and the i386 packages exist only
# there); on an arm64 host (Apple Silicon, arm64 Linux) Docker emulates it.
LIBS_PLATFORM="linux/amd64"
# Extra docker run arguments: on Linux, write output files as the caller.
LIBS_RUN_ARGS=(--platform "$LIBS_PLATFORM")
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) ;;
    *) LIBS_RUN_ARGS+=(--user "$(id -u):$(id -g)" -e HOME=/tmp) ;;
esac

# Docker Desktop on Windows wants Windows paths (see docker_path); stop Git
# Bash rewriting the /container paths. Only for docker: git needs the rewriting.
libs_docker() {
    MSYS_NO_PATHCONV=1 docker "$@"
}

# docker_path <existing dir>: the directory as docker run -v expects it.
docker_path() {
    local p
    p="$(cd "$1" && pwd)"
    case "$(uname -s)" in
        MINGW*|MSYS*|CYGWIN*) cygpath -w "$p" ;;
        *) echo "$p" ;;
    esac
}

build_libs_image() {
    # linux-libc-dev:i386 supplies the 32-bit <asm/*.h> headers -m32 needs.
    # libspeechd-dev (amd64) only supplies libspeechd.h, which has no
    # architecture-specific content; the i386 runtime packages
    # (LIBS_PRISM_BUNDLED) are what build_prism_linux_x86.sh bundles.
    libs_docker build --platform "$LIBS_PLATFORM" --build-arg PRISM_BUNDLED="$LIBS_PRISM_BUNDLED" \
        -t "$LIBS_IMAGE" - <<'DOCKERFILE'
FROM ubuntu:22.04
ENV DEBIAN_FRONTEND=noninteractive
RUN dpkg --add-architecture i386 \
 && apt-get update \
 && apt-get install -y --no-install-recommends software-properties-common gpg-agent ca-certificates \
 && add-apt-repository -y ppa:ubuntu-toolchain-r/test \
 && apt-get update \
 && apt-get install -y --no-install-recommends \
        gcc-14 g++-14 gcc-14-multilib g++-14-multilib linux-libc-dev:i386 \
        git make ninja-build pkg-config python3 python3-pip patchelf binutils file \
        libspeechd-dev \
 && pip3 install --no-cache-dir cmake==3.31.6 \
 && rm -rf /var/lib/apt/lists/*
# The pinned versions. Once Ubuntu has replaced one, the current version is
# installed instead, so fetch_steamaudio.sh (which does not use them) keeps
# working and only build_prism_linux_x86.sh stops.
ARG PRISM_BUNDLED
RUN apt-get update \
 && { apt-get install -y --no-install-recommends $PRISM_BUNDLED \
      || apt-get install -y --no-install-recommends $(echo "$PRISM_BUNDLED" | sed "s/=[^ ]*//g"); } \
 && rm -rf /var/lib/apt/lists/*
DOCKERFILE
}

# check_glibc <library> : fail if it needs a newer glibc than LIBS_MAX_GLIBC.
# Runs inside the image (objdump), so it is defined as a snippet for bash -c.
LIBS_CHECK_GLIBC='
check_glibc() {
    local max
    max=$(objdump -T "$1" | grep -o "GLIBC_[0-9.]*" | sed s/GLIBC_// | sort -Vu | tail -1)
    printf "  %-18s %9d bytes  needs GLIBC_%s  NEEDED: %s\n" "$(basename "$1")" "$(stat -c %s "$1")" "$max" \
        "$(readelf -d "$1" | sed -n "s/.*(NEEDED).*\[\(.*\)\]/\1/p" | tr "\n" " ")"
    if [ "$(printf "%s\n%s\n" "$max" "$MAX_GLIBC" | sort -V | tail -1)" != "$MAX_GLIBC" ]; then
        echo "error: $(basename "$1") needs GLIBC_$max (limit $MAX_GLIBC)" >&2
        return 1
    fi
}
'
