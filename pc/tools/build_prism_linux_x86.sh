#!/usr/bin/env bash
# build_prism_linux_x86.sh - Rebuild the vendored 32-bit Linux libprism.so (screen reader / TTS library).
#
# The Linux counterpart of build_prism_x86.ps1. Prism has no 32-bit Linux
# binaries upstream, so it is built from source inside Docker (see
# linux_x86_libs_image.sh: Ubuntu 22.04, GCC 14, glibc 2.35 at most).
#
# Only the Speech Dispatcher backend is built. It dlopens libspeechd.so.2 at
# runtime, so libprism.so itself needs nothing beyond glibc. The Orca and Spiel
# backends are left out because they link glibmm/giomm/gio directly: on a
# 64-bit distro without those 32-bit packages, libprism.so would fail to load
# and take every backend down with it. Orca also uses Speech Dispatcher, so the
# same daemon and synthesizers are available (the game's own connection gets
# Speech Dispatcher's default voice and rate, not Orca's settings).
#
# One source change is applied first, prism-speechd-cancel.patch: upstream
# interrupts and stops speech with spd_stop, which leaves queued lines playing;
# the patch uses spd_cancel, which also empties the queue.
#
# The 32-bit Speech Dispatcher client (libspeechd.so.2, plus the GLib and PCRE
# it needs) is bundled from Ubuntu 22.04 i386 next to libprism.so, so players
# need no 32-bit speech packages; it talks to the system's (64-bit) daemon over
# its socket. libprism.so has RUNPATH $ORIGIN so its dlopen finds the bundled
# copy first, and the bundled libraries get RUNPATH $ORIGIN (patchelf) so their
# own dependencies resolve from the same folder. See pc/lib/prism/README-linux.md.
#
# Pinned inputs: the Prism commit of each tag (below), and the versions of the
# bundled packages (LIBS_PRISM_BUNDLED in linux_x86_libs_image.sh). The build
# writes SOURCES.txt next to the libraries: exact versions, where their source
# is, and the patch.
#
# Output: pc/lib/prism/linux-x86/ (every file there is copied next to the game).
# Requires Docker. Works from a Linux shell or from Git Bash on Windows.
#
# Usage: pc/tools/build_prism_linux_x86.sh [tag]        (default tag: v0.18.3)
#   PRISM_SRC=/path/to/prism  use an existing clean checkout of that tag instead of cloning
#   PRISM_WORKDIR=/path       where to clone (default: $TMPDIR/prism-build-linux)
set -euo pipefail

TAG="${1:-v0.18.3}"
# The commit each tag must resolve to, so a moved tag cannot silently change
# what is vendored. Another tag needs its commit here, and the patch checked.
case "$TAG" in
    v0.18.3) COMMIT=94329ebeccbaee7f70b3494a290c9dfaac0184ee ;;
    *) echo "error: no pinned commit for Prism $TAG; add it to $0" >&2; exit 1 ;;
esac
here="$(cd "$(dirname "$0")" && pwd)"
. "$here/linux_x86_libs_image.sh"
dest="$here/../lib/prism/linux-x86"
src="${PRISM_SRC:-}"

if [ -z "$src" ]; then
    src="${PRISM_WORKDIR:-${TMPDIR:-/tmp}/prism-build-linux}"
    if [ ! -d "$src/.git" ]; then
        git clone --depth 1 --branch "$TAG" https://github.com/ethindp/prism.git "$src"
    fi
fi
have_tag="$(git -C "$src" describe --tags --exact-match 2>/dev/null || true)"
if [ "$have_tag" != "$TAG" ]; then
    echo "error: $src is at '${have_tag:-untagged}', expected $TAG" >&2
    exit 1
fi
have_commit="$(git -C "$src" rev-parse HEAD)"
if [ "$have_commit" != "$COMMIT" ]; then
    echo "error: $TAG in $src is commit $have_commit, expected $COMMIT" >&2
    exit 1
fi
if [ -n "$(git -C "$src" status --porcelain --untracked-files=no)" ]; then
    echo "error: $src has local changes; SOURCES.txt would not describe the build" >&2
    exit 1
fi
mkdir -p "$dest"

build_libs_image
# shellcheck disable=SC2016 # the container script below is single-quoted on purpose
libs_docker run --rm "${LIBS_RUN_ARGS[@]}" -e MAX_GLIBC="$LIBS_MAX_GLIBC" \
    -e PRISM_TAG="$TAG" -e PRISM_COMMIT="$COMMIT" -e PRISM_BUNDLED="$LIBS_PRISM_BUNDLED" \
    -v "$(docker_path "$src"):/prism-src:ro" -v "$(docker_path "$here"):/tools:ro" \
    -v "$(docker_path "$dest"):/out" \
    "$LIBS_IMAGE" bash -euo pipefail -c "$LIBS_CHECK_GLIBC"'
# Bundle only the package versions SOURCES.txt is written for.
for p in $PRISM_BUNDLED; do
    have=$(dpkg-query -W -f "\${Version}" "${p%%=*}")
    [ "$have" = "${p#*=}" ] || { echo "error: the image has ${p%%=*} $have, pinned ${p#*=}." \
        "Check the new version, then update LIBS_PRISM_BUNDLED in linux_x86_libs_image.sh" >&2; exit 1; }
done

# Build from a container-local copy: bind mounts from Windows are slow.
rm -rf /tmp/prism /tmp/build && cp -r /prism-src /tmp/prism
# The patch is LF; a checkout made on Windows may have CRLF line endings.
tr -d "\r" < /tools/prism-speechd-cancel.patch > /tmp/prism.patch
for f in $(sed -n "s|^+++ b/||p" /tmp/prism.patch); do
    sed -i "s/\r\$//" "/tmp/prism/$f"
done
git -C /tmp/prism apply --verbose /tmp/prism.patch
! grep -n "spd_stop" /tmp/prism/source/backends/speech_dispatcher.cpp \
    || { echo "error: spd_stop is still used after the patch" >&2; exit 1; }

echo "{ global: prism_*; local: *; };" > /tmp/prism.map
cat > /tmp/i686.cmake <<EOF
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR i686)
set(CMAKE_C_COMPILER gcc-14)
set(CMAKE_CXX_COMPILER g++-14)
set(CMAKE_C_FLAGS_INIT "-m32 -msse2 -mfpmath=sse")
set(CMAKE_CXX_FLAGS_INIT "-m32 -msse2 -mfpmath=sse")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-m32")
# Static C++ runtime, kept private so it cannot clash with a libstdc++.so
# that something else (e.g. a Mesa driver) loads into the game. Only the
# prism_* C API is exported.
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-m32 -static-libstdc++ -static-libgcc -Wl,--exclude-libs,ALL -Wl,--version-script=/tmp/prism.map -Wl,--as-needed -Wl,--enable-new-dtags -Wl,-z,relro,-z,now")
EOF
cmake -S /tmp/prism -B /tmp/build -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=/tmp/i686.cmake -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON -DCMAKE_INSTALL_RPATH="\$ORIGIN" \
    -DPRISM_ENABLE_DEMOS=OFF -DPRISM_ENABLE_TESTS=OFF -DPRISM_ENABLE_SHIMS=OFF -DPRISM_ENABLE_LINTING=OFF \
    -DPRISM_ENABLE_POWER_MANAGEMENT=OFF \
    -DPRISM_BACKEND_DEFAULT=OFF -DPRISM_ENABLE_SPEECH_DISPATCHER_BACKEND=ON
cmake --build /tmp/build --parallel

stage=/tmp/stage && rm -rf $stage && mkdir $stage
strip --strip-unneeded -o $stage/libprism.so /tmp/build/libprism.so
strings $stage/libprism.so | grep -x spd_cancel > /dev/null \
    || { echo "error: libprism.so does not use spd_cancel" >&2; exit 1; }
echo "  libprism.so exports $(nm -D --defined-only $stage/libprism.so | grep -c " T prism_") prism_* functions"

lib=/usr/lib/i386-linux-gnu
for so in libspeechd.so.2 libglib-2.0.so.0 libpcre.so.3; do
    cp -L $lib/$so $stage/$so
done
# libprism.so is found by full path; these find each other through $ORIGIN.
patchelf --set-rpath "\$ORIGIN" $stage/libspeechd.so.2 $stage/libglib-2.0.so.0

cp /usr/share/doc/libspeechd2/copyright   $stage/COPYING-libspeechd.txt
cp /usr/share/doc/libglib2.0-0/copyright  $stage/COPYING-glib.txt
cp /usr/share/doc/libpcre3/copyright      $stage/COPYING-pcre.txt
cp /usr/share/common-licenses/LGPL-2.1    $stage/LICENSE-LGPL-2.1.txt

dpkg-query -W -f "\${Package} \${Version}\n" libspeechd2:i386 libglib2.0-0:i386 libpcre3:i386 \
    | sed "s/^/  bundled: /"
for f in $stage/*.so*; do
    check_glibc $f
done
# Exactly $ORIGIN: an empty entry (e.g. CMake padding "$ORIGIN:") would also
# search the current directory.
for f in libprism.so libspeechd.so.2 libglib-2.0.so.0; do
    rp=$(readelf -d $stage/$f | sed -n "s/.*(RUNPATH).*\[\(.*\)\]/\1/p")
    echo "  $f RUNPATH: $rp"
    [ "$rp" = "\$ORIGIN" ] || { echo "error: unexpected RUNPATH on $f" >&2; exit 1; }
done

# Where the source of everything above is (LGPL-2.1 section 4, MPL-2.0 3.2).
describe() { # <file> <package> <license> <changes>
    local ver srcpkg srcver
    ver=$(dpkg-query -W -f "\${Version}" "$2")
    srcpkg=$(dpkg-query -W -f "\${source:Package}" "$2")
    srcver=$(dpkg-query -W -f "\${source:Version}" "$2")
    cat <<EOF

$1
  From the Ubuntu 22.04 i386 package ${2%:i386} $ver
  (source package $srcpkg $srcver). $3
  Source: https://launchpad.net/ubuntu/+source/$srcpkg/$srcver
    or, on Ubuntu 22.04 with deb-src enabled: apt-get source $srcpkg=$srcver
  $4
EOF
}
patched="Changed after packaging: patchelf $(dpkg-query -W -f "\${Version}" patchelf) set its RUNPATH to \$ORIGIN (no code changes)."
{
    cat <<EOF
Sources of the speech libraries in this folder
==============================================

Built and collected by pc/tools/build_prism_linux_x86.sh in the game
repository, in Ubuntu 22.04 with $(gcc-14 --version | head -1).

libprism.so
  Prism $PRISM_TAG, MPL-2.0 (LICENSE-PRISM.txt, NOTICE-PRISM.txt,
  LICENSE-PRISM-THIRDPARTY.txt). Speech Dispatcher backend only.
  Source: https://github.com/ethindp/prism/tree/$PRISM_TAG
    (commit $PRISM_COMMIT)
  Modified: source/backends/speech_dispatcher.cpp, by the patch at the end
  of this file (pc/tools/prism-speechd-cancel.patch in the game repository).
  Nothing else in Prism is changed.
EOF
    describe libspeechd.so.2 libspeechd2:i386 \
        "LGPL-2.1+ (COPYING-libspeechd.txt, LICENSE-LGPL-2.1.txt)." "$patched"
    describe libglib-2.0.so.0 libglib2.0-0:i386 \
        "LGPL-2.1+ (COPYING-glib.txt, LICENSE-LGPL-2.1.txt)." "$patched"
    describe libpcre.so.3 libpcre3:i386 \
        "BSD (COPYING-pcre.txt)." "Unchanged."
    cat <<EOF

These three are ordinary shared libraries: any compatible build of the same
libraries (for example the distribution 32-bit packages) can replace them.


The patch applied to Prism
==========================

EOF
    cat /tmp/prism.patch
} > $stage/SOURCES.txt

# Replace the folder contents only once everything above succeeded.
find /out -mindepth 1 -maxdepth 1 -exec rm -rf {} +
cp $stage/* /out/
'

echo "libprism.so ($TAG, linux-x86) and bundled Speech Dispatcher client copied to $dest"
