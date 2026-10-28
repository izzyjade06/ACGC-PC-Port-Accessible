#!/bin/bash
# docker_run.sh - Boot the Linux build headless in Docker (automated tests).
#
# Runs pc/build-linux32/bin/AnimalCrossing (mounted read-only at /game) in the
# "smoke" image under Xvfb with Mesa's software OpenGL, always with --hidden
# --mute. Sound goes to a PulseAudio null sink started in the container (no
# audio device, nothing reaches the host's speakers); speech goes to Speech
# Dispatcher + espeak-ng, which the game starts on its own and which plays
# into the same null sink.
#
# Do not use SDL_AUDIODRIVER=dummy: SDL's dummy driver opens only one output
# device, the accessibility cues take it first and the game's own audio then
# fails to open, which stalls the boot before the Nintendo logo.
#
# Usage: pc/tools/linux/docker_run.sh <test-dir> [game options...]
#   <test-dir> is the working directory (mounted at /test): it must contain
#   rom/ with a disc image; shaders/ is copied there from the build when
#   missing, and save/, settings.ini and access_log.txt are written there.
#   Example:
#     pc/tools/linux/docker_run.sh /tmp/actest --verbose --access-script t1_boot_title.txt
# Overrides: ACGC_LINUX_SMOKE_IMAGE (image tag), ACGC_RUN_SECONDS (stop the
# game with SIGINT after this many seconds).
#
# The image is x86-64 (--platform linux/amd64). With rootful Docker on a Linux
# host the game runs as root in the container; the files it leaves in
# <test-dir> (save/, settings.ini, access_log.txt, shaders/) are given back to
# the calling user (under sudo, to the user who ran sudo) when it stops, also
# after ACGC_RUN_SECONDS.

set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"
IMAGE="${ACGC_LINUX_SMOKE_IMAGE:-acgc-linux32-smoke}"

if [ $# -lt 1 ] || [ ! -d "$1" ]; then
    echo "Usage: $0 <test-dir> [game options...]"
    exit 1
fi
TEST_DIR="$(cd "$1" && pwd)"
shift

host_path() {
    if command -v cygpath > /dev/null 2>&1; then cygpath -m "$1"; else echo "$1"; fi
}
export MSYS_NO_PATHCONV=1

if ! docker image inspect "$IMAGE" > /dev/null 2>&1; then
    docker build --platform linux/amd64 --target smoke -t "$IMAGE" "$(host_path "$SCRIPT_DIR")"
fi

# Owner for the files the container writes, needed only with a rootful engine
# on a Linux host. Not on Windows, not with Docker Desktop (on macOS and Linux
# too: its file sharing already gives them to the user) and not with rootless
# Docker or Podman (container root is the user there; a chown would hand the
# files to a subordinate ID).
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

TIMEOUT=""
if [ -n "$ACGC_RUN_SECONDS" ]; then
    TIMEOUT="timeout --signal=INT --kill-after=15 $ACGC_RUN_SECONDS"
fi

docker run --rm --platform linux/amd64 \
    -v "$(host_path "$REPO_ROOT/pc/build-linux32/bin"):/game:ro" \
    -v "$(host_path "$TEST_DIR"):/test" \
    -w /test \
    -e SDL_AUDIODRIVER=pulseaudio \
    "${OWNER_ENV[@]}" \
    "$IMAGE" bash -c '
[ -d shaders ] || cp -r /game/shaders .
pulseaudio -D --exit-idle-time=-1 2> /dev/null
for i in 1 2 3 4 5 6 7 8 9 10; do pactl info > /dev/null 2>&1 && break; sleep 0.5; done
"$@"
rc=$?
if [ -n "$HOST_UID" ]; then
    find /test -xdev -user 0 -exec chown -h "$HOST_UID:$HOST_GID" {} + 2> /dev/null
fi
exit $rc' bash \
    $TIMEOUT xvfb-run -a -s "-screen 0 1280x720x24" \
    /game/AnimalCrossing --hidden --mute "$@"
