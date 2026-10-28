# Prism for Linux (linux-x86/)

`linux-x86/` holds the 32-bit Linux build of Prism v0.18.3, the same tag as
`prism.dll`, plus the Speech Dispatcher client it uses. The game build copies
every file in that folder next to the executable, and the game loads
`libprism.so` from there by full path. Rebuild the folder with
`pc/tools/build_prism_linux_x86.sh` (Docker).

| File | What it is | License |
|---|---|---|
| `libprism.so` | Prism, Speech Dispatcher backend only, with one patch (see below); C++ runtime linked in statically; RUNPATH `$ORIGIN` | MPL-2.0 (`../LICENSE-PRISM.txt`, `../NOTICE-PRISM.txt`, `../LICENSE-PRISM-THIRDPARTY.txt`) |
| `libspeechd.so.2` | Speech Dispatcher client library (Ubuntu 22.04 i386 `libspeechd2` 0.11.1-1ubuntu3) | LGPL-2.1+ (`COPYING-libspeechd.txt`) |
| `libglib-2.0.so.0` | GLib, needed by the client (Ubuntu 22.04 i386 `libglib2.0-0` 2.72.4-0ubuntu2.10) | LGPL-2.1+ (`COPYING-glib.txt`) |
| `libpcre.so.3` | PCRE, needed by GLib (Ubuntu 22.04 i386 `libpcre3` 2:8.39-13ubuntu0.22.04.1) | BSD (`COPYING-pcre.txt`) |
| `LICENSE-LGPL-2.1.txt` | Full LGPL 2.1 text the two copyright files refer to | |
| `SOURCES.txt` | Written by the build script: the exact versions above, where the source of each library is, what was changed, and the Prism patch | |

`LICENSE-PRISM-THIRDPARTY.txt` (in this folder, shipped on Windows and Linux)
holds the licenses of the code Prism compiles in (concurrentqueue, simdutf,
Highway, {fmt}, dr_wav, NVGT, Moderncom), copied from the `LICENSES`
directory of Prism's source that `NOTICE-PRISM.txt` refers to.

## Why the client is bundled

Prism opens `libspeechd.so.2` at runtime. A 64-bit desktop usually has only
the 64-bit copy, which a 32-bit game cannot load, so speech would silently be
unavailable. The bundled 32-bit client talks to the system's own (64-bit)
`speech-dispatcher` daemon over its Unix socket (SSIP), so the game speaks
with Speech Dispatcher's default voice, rate and synthesizer (set them with
`spd-conf` or `~/.config/speech-dispatcher/speechd.conf`; Orca's own voice
settings do not apply). `libprism.so` searches its own folder first (RUNPATH
`$ORIGIN`), and so do the bundled libraries, so a system copy is never mixed
in by accident. Checked in Docker on 64-bit Debian 13 with only `libc6:i386`
installed: the bundled client speaks through the system's 64-bit
speech-dispatcher 0.12, and starts it when it is not running.

The Orca and Spiel backends are not built: they link glibmm, giomm and gio
directly, and if any of those 32-bit libraries were missing, `libprism.so`
itself would fail to load and take speech down entirely.

## Requirements on the player's machine

- glibc 2.35 or newer (Ubuntu 22.04+, Debian 12+, Fedora 36+, current Arch).
- The distribution's `speech-dispatcher` package (any recent version; it uses
  `$XDG_RUNTIME_DIR/speech-dispatcher/speechd.sock`) with a synthesizer such
  as espeak-ng. Desktops with Orca already have it. If the daemon is not
  running, the bundled client starts `/usr/bin/speech-dispatcher --spawn`
  itself, the same way `spd-say` does.

## Modification to Prism

`libprism.so` is built from Prism v0.18.3 (https://github.com/ethindp/prism,
commit 94329ebeccbaee7f70b3494a290c9dfaac0184ee) with one modified file,
`source/backends/speech_dispatcher.cpp`. The change is
`pc/tools/prism-speechd-cancel.patch`, which the build script applies before
building; it is also reproduced at the end of `SOURCES.txt`. Upstream
interrupts (`speak` with interrupt) and stops speech with `spd_stop`, which in
Speech Dispatcher only ends the message being spoken: everything already
queued still plays, before the interrupting line, and the silence key leaves
the queue playing. The patch uses `spd_cancel` instead, which also empties the
queue, matching what Prism's NVDA and SAPI backends do on Windows. Under the
MPL-2.0 the source of the modified file is the upstream tag plus that patch,
both covered by the same license. `prism.dll` (Windows) is unmodified.

## Modifications to the bundled libraries

None to their code. The binaries are the unmodified Ubuntu packages above,
except that `patchelf` set RUNPATH `$ORIGIN` on `libspeechd.so.2` and
`libglib-2.0.so.0`. Their source is available from Ubuntu at exactly those
versions (`SOURCES.txt` lists them; on 22.04 with deb-src enabled, for example
`apt-get source speech-dispatcher=0.11.1-1ubuntu3 glib2.0=2.72.4-0ubuntu2.10
pcre3=2:8.39-13ubuntu0.22.04.1`, or
https://launchpad.net/ubuntu/+source/speech-dispatcher/0.11.1-1ubuntu3,
https://launchpad.net/ubuntu/+source/glib2.0/2.72.4-0ubuntu2.10,
https://launchpad.net/ubuntu/+source/pcre3/2:8.39-13ubuntu0.22.04.1), and any
compatible build of the same libraries can be dropped in their place.

The versions are pinned (`LIBS_PRISM_BUNDLED` in
`pc/tools/linux_x86_libs_image.sh`): the build script refuses to bundle any
other version, so this table and `SOURCES.txt` cannot silently go stale. When
Ubuntu replaces one of the packages, check the new version and update the pin,
this table and the `apt-get source` line above.
