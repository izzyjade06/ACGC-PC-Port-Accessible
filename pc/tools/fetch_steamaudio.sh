#!/usr/bin/env bash
# fetch_steamaudio.sh - Get the 32-bit Linux Steam Audio runtime used by the optional HRTF mode.
#
# The Linux counterpart of fetch_steamaudio.ps1. libphonon.so (Valve Steam
# Audio, Apache-2.0) is not committed; it goes to pc/lib/steamaudio/linux-x86/
# (gitignored). The game loads it only when "hrtf=1" is set in settings.ini (or
# toggled in the Accessibility options); without it the game uses normal
# stereo audio.
#
# By default libphonon.so is built from the Steam Audio source of the same
# version, inside Docker (linux_x86_libs_image.sh; needs Docker and git),
# because Valve's prebuilt linux-x86 library is compiled with -march=native on
# an AVX-512 machine: it dies with SIGILL in iplHRTFCreate on CPUs without
# AVX-512 (every AMD processor before Zen 4, most Intel consumer ones). The
# source build runs on any x86 processor with SSE2:
#   - targets plain SSE2 (-msse2 instead of -march=native; PFFFT built for
#     SSE2 instead of Sandy Bridge AVX), checked below: no AVX/AVX-512 code,
#   - leaves out Intel IPP (closed source; PFFFT does the FFTs), Embree ray
#     tracing and the AVX reverb kernels, none of which the game uses,
#   - links libstdc++/libgcc statically, so it needs only glibc (the prebuilt
#     one also needs the 32-bit libstdc++.so.6 and libgcc_s.so.1).
# The headers in pc/lib/steamaudio/ must already be for the same version.
#
# --prebuilt instead downloads the release zip and installs Valve's binary,
# headers and notices exactly like fetch_steamaudio.ps1 (needs curl, unzip),
# plus Steam Audio's LICENSE.md, which the zip does not contain.
#
# Pinned inputs (below): the commit tag v<version> must resolve to, and the
# sha256 of the release zip, so a moved tag or a replaced download cannot
# silently change what is installed.
#
# Usage: pc/tools/fetch_steamaudio.sh [--prebuilt] [version]   (default: 4.8.1)
#   STEAMAUDIO_SRC=/path           existing checkout of tag v<version> (default: sparse clone)
#   STEAMAUDIO_WORKDIR=/path       where to clone (default: $TMPDIR/steamaudio-src-<version>)
#   STEAMAUDIO_DOWNLOAD_DIR=/path  --prebuilt: keep the release zip there and reuse it
set -euo pipefail

PREBUILT=0
if [ "${1:-}" = "--prebuilt" ]; then
    PREBUILT=1
    shift
fi
VERSION="${1:-4.8.1}"
# Another version needs its own commit and zip checksum here.
case "$VERSION" in
    4.8.1)
        COMMIT=0da18255cca520771f363ee01f100572b39a308e
        ZIP_SHA256=4a0aa5ec1176f38f0b0993a37c2259d9e86f27e22d5e24f83ec4c3cb9a1d5449 ;;
    *) echo "error: no pinned commit or checksum for Steam Audio $VERSION; add them to $0" >&2; exit 1 ;;
esac
here="$(cd "$(dirname "$0")" && pwd)"
dest="$(cd "$here/../lib/steamaudio" && pwd)"
mkdir -p "$dest/linux-x86"

# sha256 <file>: its SHA-256 (sha256sum on Linux and Git Bash, shasum on macOS).
sha256() {
    if command -v sha256sum > /dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi | cut -d' ' -f1
}

if [ "$PREBUILT" = 1 ]; then
    url="https://github.com/ValveSoftware/steam-audio/releases/download/v$VERSION/steamaudio_$VERSION.zip"
    tmp="$(mktemp -d)"
    trap 'rm -rf "$tmp"' EXIT
    dl="${STEAMAUDIO_DOWNLOAD_DIR:-$tmp}"
    mkdir -p "$dl"
    zip="$dl/steamaudio_$VERSION.zip"
    if [ ! -f "$zip" ]; then
        echo "Downloading $url"
        curl -fL --retry 3 -o "$zip.part" "$url"
        mv "$zip.part" "$zip"
    fi
    have_sha="$(sha256 "$zip")"
    if [ "$have_sha" != "$ZIP_SHA256" ]; then
        echo "error: $zip has sha256 $have_sha, expected $ZIP_SHA256 (delete it to download again)" >&2
        exit 1
    fi
    # The license itself, from the commit of the tag (as the source build installs it).
    curl -fsSL --retry 3 -o "$tmp/LICENSE.md" \
        "https://raw.githubusercontent.com/ValveSoftware/steam-audio/$COMMIT/LICENSE.md"
    # Only the files the game needs; the zip holds every platform's SDK.
    unzip -q -o "$zip" -d "$tmp/x" \
        steamaudio/lib/linux-x86/libphonon.so \
        steamaudio/include/phonon.h \
        steamaudio/include/phonon_interfaces.h \
        steamaudio/include/phonon_version.h \
        steamaudio/THIRDPARTY.md
    sa="$tmp/x/steamaudio"
    cp "$sa/lib/linux-x86/libphonon.so" "$dest/linux-x86/libphonon.so"
    cp "$sa/include/phonon.h" "$sa/include/phonon_interfaces.h" "$sa/include/phonon_version.h" "$dest/"
    cp "$sa/THIRDPARTY.md" "$dest/THIRDPARTY-STEAMAUDIO.md"
    cp "$tmp/LICENSE.md" "$dest/linux-x86/LICENSE-STEAMAUDIO.md"
    echo "Steam Audio $VERSION (linux-x86, Valve prebuilt: needs an AVX-512 CPU) installed to $dest/linux-x86"
    echo "Re-run the build so libphonon.so is copied next to the game executable."
    exit 0
fi

# The library must match the header the game is compiled against, since the
# game passes STEAMAUDIO_VERSION to iplContextCreate.
# (sed -E: BSD sed on macOS has no \| in basic regular expressions.)
have="$(sed -nE 's/^#define STEAMAUDIO_VERSION_(MAJOR|MINOR|PATCH) *([0-9]*).*/\2/p' "$dest/phonon_version.h" | paste -sd. -)"
if [ "$have" != "$VERSION" ]; then
    echo "error: pc/lib/steamaudio/phonon_version.h is $have, not $VERSION; update the headers first" >&2
    exit 1
fi

. "$here/linux_x86_libs_image.sh"
src="${STEAMAUDIO_SRC:-}"
if [ -z "$src" ]; then
    src="${STEAMAUDIO_WORKDIR:-${TMPDIR:-/tmp}/steamaudio-src-$VERSION}"
    if [ ! -d "$src/.git" ]; then
        # Only core/ is needed; the plugins in the repository are large.
        git clone --depth 1 --branch "v$VERSION" --filter=blob:none --sparse \
            https://github.com/ValveSoftware/steam-audio.git "$src"
        git -C "$src" sparse-checkout set core
    fi
fi
have_tag="$(git -C "$src" describe --tags --exact-match 2>/dev/null || true)"
if [ "$have_tag" != "v$VERSION" ]; then
    echo "error: $src is at '${have_tag:-untagged}', expected v$VERSION" >&2
    exit 1
fi
have_commit="$(git -C "$src" rev-parse HEAD)"
if [ "$have_commit" != "$COMMIT" ]; then
    echo "error: v$VERSION in $src is commit $have_commit, expected $COMMIT" >&2
    exit 1
fi

build_libs_image
# shellcheck disable=SC2016 # the container script below is single-quoted on purpose
libs_docker run --rm "${LIBS_RUN_ARGS[@]}" -e MAX_GLIBC="$LIBS_MAX_GLIBC" \
    -v "$(docker_path "$src"):/sa-src:ro" -v "$(docker_path "$dest/linux-x86"):/out" \
    "$LIBS_IMAGE" bash -euo pipefail -c "$LIBS_CHECK_GLIBC"'
rm -rf /tmp/core /tmp/sabuild && cp -r /sa-src/core /tmp/core
cd /tmp/core

# Portable baseline instead of the build machine CPU.
grep -q -- "-m32 -mfpmath=sse -march=native" CMakeLists.txt \
    || { echo "error: Steam Audio CMakeLists.txt changed; update the -march patch" >&2; exit 1; }
sed -i "s/-m32 -mfpmath=sse -march=native/-m32 -msse2 -mfpmath=sse/" CMakeLists.txt
# Dependencies: PFFFT for SSE2 (not Sandy Bridge), and name libm for MySOFA,
# whose find_library() cannot see the multilib 32-bit one.
python3 - <<EOF
import json
p = "build/dependencies.json"
d = json.load(open(p))
for e in d["pffft"]["configure"]["cmake"]:
    if "linux-x86" in e.get("platforms", []):
        e["flags"] = [f.replace("sandybridge", "pentium4") for f in e["flags"]]
for e in d["mysofa"]["configure"]["cmake"]:
    if e.get("platforms") == ["linux-x86"]:
        e["flags"].append("-DMATH=m")
json.dump(d, open(p, "w"), indent=4)
EOF
export CC=gcc-14 CXX=g++-14
cd build
for dep in flatbuffers pffft zlib mysofa; do
    python3 get_dependencies.py --platform linux --architecture x86 --dependency $dep > /tmp/dep_$dep.log 2>&1 \
        || { tail -40 /tmp/dep_$dep.log; exit 1; }
done
cd ..

cmake -S . -B /tmp/sabuild -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER=gcc-14 -DCMAKE_CXX_COMPILER=g++-14 \
    -DCMAKE_C_FLAGS=-m32 -DCMAKE_CXX_FLAGS=-m32 -DCMAKE_EXE_LINKER_FLAGS=-m32 \
    "-DCMAKE_SHARED_LINKER_FLAGS=-m32 -static-libstdc++ -static-libgcc" \
    -DBUILD_SHARED_LIBS=ON -DSTEAMAUDIO_BUILD_TESTS=OFF -DSTEAMAUDIO_BUILD_BENCHMARKS=OFF \
    -DSTEAMAUDIO_BUILD_SAMPLES=OFF -DSTEAMAUDIO_ENABLE_IPP=OFF -DSTEAMAUDIO_ENABLE_MKL=OFF \
    -DSTEAMAUDIO_ENABLE_EMBREE=OFF -DSTEAMAUDIO_ENABLE_AVX=OFF
cmake --build /tmp/sabuild --target phonon --parallel
so=/tmp/sabuild/src/core/libphonon.so

check_glibc $so
# VEX/EVEX mnemonics (v..., but not verr/verw), ymm/zmm or AVX-512 mask registers.
avx=$(objdump -d --no-show-raw-insn $so | grep -cP "\tv(?!er[rw] )[a-z0-9]+ |%[yz]mm|%k[0-7]" || true)
echo "  AVX/AVX-512 instructions: $avx"
[ "$avx" = 0 ] || { echo "error: libphonon.so uses AVX" >&2; exit 1; }
for fn in iplContextCreate iplContextRelease iplHRTFCreate iplHRTFRelease \
          iplBinauralEffectCreate iplBinauralEffectRelease iplBinauralEffectReset iplBinauralEffectApply; do
    objdump -T $so | grep -q " $fn\$" || { echo "error: $fn not exported" >&2; exit 1; }
done

rm -f /out/libphonon.so /out/LICENSE-STEAMAUDIO.md
cp $so /out/libphonon.so
# LF like the --prebuilt copy (a checkout made on Windows may have CRLF).
tr -d "\r" < /sa-src/LICENSE.md > /out/LICENSE-STEAMAUDIO.md
'
echo "Steam Audio $VERSION (linux-x86, built from source for SSE2) installed to $dest/linux-x86"
echo "Re-run the build so libphonon.so is copied next to the game executable."
