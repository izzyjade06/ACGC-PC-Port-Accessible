#!/bin/bash
# docker_build.sh - Build the 32-bit Linux version of the PC port in Docker.
#
# Builds the image from pc/tools/linux/Dockerfile (target "build", tag
# acgc-linux32-build) and runs build_pc_linux.sh in it. The program lands in
# pc/build-linux32/bin/. What the player keeps there is left alone: rom/,
# save/ and texture_pack/ (also as symlinks), settings and any other file the
# build does not make. With rootful Docker on a Linux host, the files the
# build copied (only those) are given to the calling user (under sudo, to the
# user who ran sudo).
#
# The sources are copied into a Docker volume and compiled there: bind mounts
# of Windows folders are slow, and the volume keeps rebuilds incremental.
#
# Usage: pc/tools/linux/docker_build.sh [--clean]
#   --clean   start from an empty build directory
# Runs from Linux, macOS, or Git Bash / MSYS2 on Windows (Docker Desktop), on
# an x86-64 machine: the image is linux/amd64 (gcc-multilib exists only there).
# Overrides: ACGC_LINUX_IMAGE (image tag), ACGC_LINUX_VOLUME (build volume).

set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"
IMAGE="${ACGC_LINUX_IMAGE:-acgc-linux32-build}"
VOLUME="${ACGC_LINUX_VOLUME:-acgc-linux32-work}"

CLEAN=0
for arg in "$@"; do
    case "$arg" in
        --clean) CLEAN=1 ;;
        *) echo "Usage: $0 [--clean]"; exit 1 ;;
    esac
done

# Git Bash / MSYS2: Docker wants Windows paths, and MSYS must not rewrite the
# container-side paths.
host_path() {
    if command -v cygpath > /dev/null 2>&1; then cygpath -m "$1"; else echo "$1"; fi
}
export MSYS_NO_PATHCONV=1

mkdir -p "$REPO_ROOT/pc/build-linux32/bin"

echo "=== Building Docker image $IMAGE ==="
docker build --platform linux/amd64 --target build -t "$IMAGE" "$(host_path "$SCRIPT_DIR")"

if [ "$CLEAN" = 1 ]; then
    docker volume rm -f "$VOLUME" > /dev/null
fi

# Owner for the files copied out, needed only with a rootful engine on a Linux
# host. Not on Windows, not with Docker Desktop (on macOS and Linux too: its
# file sharing already gives them to the user) and not with rootless Docker or
# Podman (container root is the user there; a chown would hand the files to a
# subordinate ID).
OWNER_ENV=()
OWNER_UID="${SUDO_UID:-$(id -u)}"
OWNER_GID="${SUDO_GID:-$(id -g)}"
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) ;;
    *)
        ENGINE="$(docker info --format '{{.OperatingSystem}} {{.SecurityOptions}}' 2> /dev/null || true)"
        if [ "$OWNER_UID" != 0 ] \
            && ! echo "$ENGINE" | grep -qiE 'rootless|Docker Desktop' \
            && ! docker --version 2> /dev/null | grep -qi podman; then
            OWNER_ENV=(-e HOST_UID="$OWNER_UID" -e HOST_GID="$OWNER_GID")
        fi
        ;;
esac

echo "=== Building the game (Linux i686) ==="
docker run --rm --platform linux/amd64 \
    -v "$(host_path "$REPO_ROOT"):/src:ro" \
    -v "$(host_path "$REPO_ROOT/pc/build-linux32/bin"):/out" \
    -v "$VOLUME:/work" \
    "${OWNER_ENV[@]}" \
    "$IMAGE" bash -c '
set -e
rsync -a --delete \
    --exclude=/.git --exclude=/build/ --exclude=/orig/ \
    --exclude=/pc/build32/ --exclude=/pc/build-linux32/ \
    --exclude="*.iso" --exclude="*.ciso" --exclude="*.gcm" \
    --exclude=/pc/lib/steamaudio/phonon.dll \
    /src/ /work/
bash /work/build_pc_linux.sh
# Copy the program out with symlinks resolved; files only in /out stay. The
# player folders are not copied (a symlink there would become a folder), only
# made when missing.
cd /work/pc/build-linux32/bin
rsync -rLt --exclude=/rom/ --exclude=/save/ --exclude=/texture_pack/ ./ /out/
for d in rom save texture_pack; do
    if [ ! -e "/out/$d" ] && [ ! -L "/out/$d" ]; then
        mkdir "/out/$d"
        if [ -n "$HOST_UID" ]; then chown "$HOST_UID:$HOST_GID" "/out/$d"; fi
    fi
done
# Give back only what was copied, not the player files in /out.
if [ -n "$HOST_UID" ]; then
    find . -mindepth 1 \( -path ./rom -o -path ./save -o -path ./texture_pack \) -prune \
        -o -printf "%P\0" | (cd /out && xargs -0 -r chown -h "$HOST_UID:$HOST_GID") 2> /dev/null || true
fi
'
