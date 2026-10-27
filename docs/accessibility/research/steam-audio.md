# Steam Audio 4.8.1 C API: implementer's digest for optional binaural HRTF in the ACGC PC port

Scope: everything needed to call `phonon.dll` (32-bit, windows-x86) from the 32-bit MinGW GCC build via
`LoadLibrary`/`GetProcAddress`. The goal is to binaurally render (a) many jaudio_NES voices and (b) synthesized
accessibility cue tones. The feature stays **optional and off by default**: the user's request was "as an option,
to be clear, so people don't need to use it".

Sources read:
- `C:/Users/<user>/deps-download/steamaudio/steamaudio/include/phonon.h` (4335 lines), `phonon_version.h`,
  `phonon_interfaces.h` (C++ internals, not needed)
- HTML docs in `.../steamaudio/doc/`: getting-started, guide (Programmer's Guide), context, hrtf, binaural-effect,
  direct-effect, panning-effect, virtual-surround-effect, audio-buffers, types, integration, reference
- `.../lib/windows-x86/phonon.dll`, read statically only: objdump headers, imports and exports, disassembly of
  the API wrappers and core paths, and the embedded HRTF data table
- `.../lib/windows-x86/phonon.lib` (MSVC import library)
- Repo context, read only: `pc/src/pc_audio.c`, `src/static/jaudio_NES/internal/rate.c`, `aictrl.c`,
  `pc/src/pc_access_speech.c`, `pc/CMakeLists.txt`

Every runtime claim below comes from the header, the docs, or static disassembly. **phonon.dll was never
executed**: it is an unsigned download (`Get-AuthenticodeSignature` reports `NotSigned`). I wrote and compiled a
smoke test and benchmark, but did not run it:
`C:/Users/<user>/AppData/Local/Temp/claude/C--Users-user-ACGC-PC-Port/e1f6ca80-166f-496b-bfbd-191e0ec1d952/scratchpad/abitest/phonon_smoke.c`.
See section 15.

---

## 0. TL;DR: the things that will bite you

1. **The default HRTF does not support 32000 Hz.** The built-in HRTF data embedded in phonon.dll contains HRIR sets
   for only **44100 Hz (200 taps), 48000 Hz (218 taps) and 24000 Hz (109 taps)**. At any other rate,
   `iplHRTFCreate(IPL_HRTFTYPE_DEFAULT)` throws internally and returns **`IPL_STATUS_INITIALIZATION` (3)**.
   32 kHz works only with a SOFA HRTF (`IPL_HRTFTYPE_SOFA`), because libmysofa resamples to any rate. The
   alternative is to process at 48 kHz (or 24 kHz) and resample. See sections 6 and 16.
2. **IPLCALL is `__stdcall` on Windows** (`phonon.h:24-28`). Every function pointer typedef *and every callback*
   you pass in (log, allocate, free, distance and air-absorption callbacks) must be `__stdcall`. The DLL calls
   callbacks callee-pops: it does not clean the stack after `call eax`.
3. **x86 export names are stdcall-decorated**, for example `_iplContextCreate@8`, not `iplContextCreate`. A plain
   `GetProcAddress(h, "iplContextCreate")` **returns NULL**. All 362 exports are decorated. The full list is in
   section 4.
4. **`IPLHRTFSettings.volume` must be set to 1.0f.** Volume is converted to dB as `20*log10(volume)`, and anything
   at or below 3.2e-5 (including a zero-initialized 0.0f) is clamped to **-90 dB**, which is effectively silent.
5. **`IPLBinauralEffectParams.hrtf` and `IPLBinauralEffectSettings.hrtf` must be non-NULL.** Both are dereferenced
   without a check and crash on NULL. By contrast, a NULL *effect* handle passed to Apply returns 1
   (TAILCOMPLETE) silently.
6. **Struct-by-value args and the struct return of `iplCalculateRelativeDirection` are ABI-compatible with MinGW
   GCC**, as long as the pointer type is declared `__stdcall`. The DLL does `ret 0x38` (52 bytes of args + 4-byte
   hidden return pointer). GCC 16.2 (`C:/msys64/mingw32/bin/gcc`) generates a caller that expects exactly that.
   Verified by disassembling both sides.
7. **phonon.dll imports only `KERNEL32.dll` and `ADVAPI32.dll`.** The MSVC CRT is statically linked, so no
   vcruntime DLL is needed. It is **46 MB** (Embree, IPP and libmysofa are bundled), so load it only when the
   option is enabled.
8. **One context per process.** `iplContextCreate` stores the API version and the allocator callbacks in
   process-global variables. The version you pass also controls which struct fields the DLL reads (section 5).
9. **Every effect has a fixed frame size.** HRTF and effects must be created with the *same* `IPLAudioSettings`,
   and each Apply should get exactly `frameSize` samples. The API accepts any `frameSize > 0`.
10. **Threading:** each effect instance can be used by one thread at a time. Effects that share one `IPLHRTF` can
    run concurrently. Refcounts are atomic. `iplHRTFCreate` is not thread-safe and is expensive. Parameters are
    plain structs read during the Apply call, so synchronizing source and listener positions with the game thread
    is your job.

---

## 1. Version macro

`phonon_version.h:20-25` (verbatim):
```c
#define STEAMAUDIO_VERSION_MAJOR 4
#define STEAMAUDIO_VERSION_MINOR 8
#define STEAMAUDIO_VERSION_PATCH 1
#define STEAMAUDIO_VERSION       (((IPLuint32)(STEAMAUDIO_VERSION_MAJOR) << 16) | \
                                  ((IPLuint32)(STEAMAUDIO_VERSION_MINOR) << 8) |  \
                                  ((IPLuint32)(STEAMAUDIO_VERSION_PATCH)))
```
This gives `0x00040801`, which was printed by a compiled layout test. DLL VersionInfo: FileVersion 4.8.1,
CompanyName "Valve Corporation", ProductName "Steam Audio", FileDescription "Steam Audio Core".

**Version check inside the DLL** (disassembly of the internal create function at VA `0x121a6910`, reached from
the `_iplContextCreate@8` wrapper at `0x121b3b10`):
```
mov edx,[settings]           ; version
and eax(=edx),0xff0000 ; cmp eax,0x40000 ; jne fail   -> major must be exactly 4
and eax(=edx),0xff00   ; cmp eax,0x800   ; ja  fail   -> minor must be <= 8
...
fail: mov eax,1                                       -> IPL_STATUS_FAILURE
```
Any 4.0.x through 4.8.x caller version is accepted, and the patch number is ignored. A header from 4.9 or later
would be rejected with `IPL_STATUS_FAILURE` (1).

---

## 2. phonon.dll binary facts (windows-x86)

| Property | Value | How obtained |
|---|---|---|
| Format | PE32 (`Magic 010b`), i386, ImageBase `0x10000000`, Subsystem CUI 6.0, DllCharacteristics `0x0140` (DYNAMIC_BASE, NX_COMPAT) | `objdump -p` |
| Size | 46,167,040 bytes; `.text` 0x2203e3a, an `IPPCODE` section (Intel IPP dispatcher code), `.rdata` 0x34b90a, `.data` 0x53a200 | `objdump -h` |
| **Imports** | **`KERNEL32.dll`, `ADVAPI32.dll` only** | `objdump -p ... \| grep 'DLL Name'` |
| CRT | statically linked (no msvcrt or vcruntime import) | as above |
| Signature | NotSigned | `Get-AuthenticodeSignature` |
| Exports | 362 names, **all stdcall-decorated** (`_name@N`) | `objdump -p` export table (saved in `scratchpad/research/phonon_exports.txt`) |
| Header coverage | All 216 functions declared in phonon.h are exported. 146 extra undocumented exports exist (`iplContextSetVariable*`, `iplHybridReverb*`, `iplReflectionsEffect2*`, ...); ignore them | `comm` of the two lists |
| Bundled 3rd party | Intel IPP, FFTS, PFFFT, MySOFA (libmysofa), Intel Embree, RadeonRays, TrueAudio Next, CIPIC HRTF DB, Google SH lib | `steamaudio/THIRDPARTY.md` headings |
| Default HRTF data | embedded blob at VA `0x125b1a58`: magic `"HRTF"` (`0x46545248`), format version 3, **1250 directions**, rate table `{44100: 200 taps, 48000: 218 taps, 24000: 109 taps}` | parsed with a script (section 6) |
| `phonon.lib` | MSVC import lib with `_iplContextCreate@8` / `__imp__iplContextCreate@8`. MinGW ld could link it, but that makes phonon.dll a hard load-time dependency, which is wrong for an optional feature | `nm phonon.lib` |

**Platform requirement:** the docs say Windows 7 or later, 32- and 64-bit (`doc/getting-started.html`,
Requirements). The listed compiler is "Microsoft Visual Studio 2015 or later", so MinGW is not officially
supported. Because the API is pure C with plain structs, MinGW works if the calling convention is respected
(section 3).

**Baseline CPU:** the MSVC x86 build is SSE2. Faster paths are dispatched at runtime: SSE4 `pmulld` paths are
guarded by `cmp ds:__isa_available,2`, and IPP has its own dispatcher. The DLL contains an "Unsupported CPU"
string (from Embree), which is irrelevant for effects-only use.

---

## 3. Calling convention, decoration and ABI (MinGW vs MSVC)

### 3.1 Macros (verbatim, `phonon.h:24-50`)
```c
#if defined(_WIN32)
#define IPLCALL __stdcall
#else
#define IPLCALL
#endif

#if defined(STEAMAUDIO_BUILDING_CORE)
#if (defined(_WIN32) || defined(_WIN64))
#define IPLAPI __declspec(dllexport)
#else
#define IPLAPI __attribute__((visibility("default")))
#endif
#else
#define IPLAPI
#endif
...
#if defined(IPL_ENABLE_OCTAVE_BANDS)
#define IPL_NUM_BANDS   11
#else
#define IPL_NUM_BANDS   3
#endif

#define DECLARE_OPAQUE_HANDLE(x)    typedef struct _##x##_t* x
```
- MinGW defines `_WIN32`, so `IPLCALL` is `__stdcall`. GCC accepts `__stdcall` as `__attribute__((stdcall))`.
- **Never define `IPL_ENABLE_OCTAVE_BANDS`.** The shipped DLL uses 3 bands: the air-absorption loop in the DLL
  compares against 3. Defining it changes the layout of `IPLDirectEffectParams` and the models.
- `IPLAPI` is empty for consumers (no `dllimport`), so including phonon.h only provides prototypes. With
  `LoadLibrary` you use only the types plus your own `PFN_` typedefs.

### 3.2 phonon.h compiles cleanly under MinGW C
`gcc -std=c99 -Wall -Wextra -pedantic -I<sdk>/include` produced zero warnings (test file
`scratchpad/abitest/layout.c`). The project uses `CMAKE_C_STANDARD 11` (`pc/CMakeLists.txt:4`) with
`-O2 -fno-strict-aliasing -fwrapv` (`pc/CMakeLists.txt:48-52`). Nothing there affects struct layout.

### 3.3 Struct layouts under MinGW GCC (i686)
These match the offsets the DLL dereferences: `flags` at +0x14 of the context settings, `volume` at +0x10 and
`normType` at +0x14 of the HRTF settings, `hrtf` at +0x14 and `peakDelays` at +0x18 of the binaural params.
```
IPLContextSettings  size=24 : version@0 logCallback@4 allocateCallback@8 freeCallback@12 simdLevel@16 flags@20
IPLVector3          size=12      IPLCoordinateSpace3 size=48
IPLAudioSettings    size=8  : samplingRate@0 frameSize@4
IPLAudioBuffer      size=12 : numChannels@0 numSamples@4 data@8
IPLHRTFSettings     size=24 : type@0 sofaFileName@4 sofaData@8 sofaDataSize@12 volume@16 normType@20
IPLBinauralEffectSettings size=4
IPLBinauralEffectParams   size=28 : direction@0 interpolation@12 spatialBlend@16 hrtf@20 peakDelays@24
IPLDirectEffectSettings   size=4
IPLDirectEffectParams     size=44 : flags@0 transmissionType@4 distanceAttenuation@8 airAbsorption@12[3]
                                    directivity@24 occlusion@28 transmission@32[3]
IPLDistanceAttenuationModel size=20 : type@0 minDistance@4 callback@8 userData@12 dirty@16
IPLAirAbsorptionModel       size=28 : type@0 coefficients@4[3] callback@16 userData@20 dirty@24
IPLDirectivity size=16  IPLSpeakerLayout size=12  IPLPanningEffectSettings size=12  IPLPanningEffectParams size=12
IPLVirtualSurroundEffectSettings size=16    all enums: 4 bytes
```
None of these structs contains a 64-bit member, so the MSVC and GCC i386 alignment differences for
`long long`/`double` do not apply.

### 3.4 Decorated export names
Every export is named `_<function>@<bytes of declared args>`. Pass that exact string to `GetProcAddress`,
including the leading underscore. Recommended helper: try the decorated name first, then the plain name, so a
future build with a .def file still works.
```c
typedef void (*GenericFn)(void);            /* cast via void(*)(void): no -Wcast-function-type warning */
static GenericFn phonon_sym(HMODULE h, const char* name, int argBytes) {
    char dec[128];
    GenericFn p;
    snprintf(dec, sizeof dec, "_%s@%d", name, argBytes);
    p = (GenericFn)GetProcAddress(h, dec);
    if (!p) p = (GenericFn)GetProcAddress(h, name);
    return p;
}
```
The existing repo pattern in `pc/src/pc_access_speech.c:51-53` (`return (void*)GetProcAddress(s_prism.dll, name);`)
and `:74-90` would fail as-is for phonon because of the decoration.

### 3.5 Struct-by-value parameters (IPLVector3 and IPLCoordinateSpace3) on x86
MSVC and GCC i386 both pass structs by value on the stack, copied in place and padded to 4 bytes (12 bytes for
`IPLVector3`, 48 for `IPLCoordinateSpace3`). The `@N` decoration confirms this:
- `_iplCalculateRelativeDirection@52` = 4 (context) + 4 x 12
- `_iplDistanceAttenuationCalculate@32` = 4 + 12 + 12 + 4
- `_iplAirAbsorptionCalculate@36` = 4 + 12 + 12 + 4 + 4
- `_iplDirectivityCalculate@68` = 4 + 48 + 12 + 4

The DLL code reads the vectors with `movq xmm,[ebp+0x10]` etc. (wrapper at VA `0x121b5b00`), which matches the
GCC layout.

### 3.6 Struct return (`IPLVector3 iplCalculateRelativeDirection(...)`), the subtle one
A 12-byte struct is returned through a hidden pointer, which is passed as the first stack argument, and the
callee returns it in EAX. The DLL wrapper (VA `0x121b5b00`, verbatim excerpt):
```
121b5b10: mov ecx,DWORD PTR [ebp+0xc]     ; context  (so [ebp+0x8] is the hidden return pointer)
121b5b16: movq xmm0,QWORD PTR [ebp+0x10]  ; sourcePosition.xy
...
121b5b3d: mov eax,DWORD PTR [ebp+0x8]     ; NULL-context path: writes {0,0,0} to *hidden
121b5b5a: ret 0x38                        ; pops 56 = 52 declared + 4 hidden pointer
```
I compiled a test caller with MinGW GCC 16.2 at -O2 and -O0 (`scratchpad/abitest/abi.c`, output in `abi_O2.s`
and `abi_O0.s`). For a `__stdcall` function pointer returning `IPLVector3`, GCC:
- stores the hidden pointer at `[esp]` and the context at `[esp+4]`, the same layout as the DLL;
- emits `sub esp, 56` right after the `call`, i.e. it assumes the callee popped 56 bytes. That matches
  `ret 0x38`.
- A GCC-compiled `__stdcall` definition of the same signature does `ret 56` and is decorated `@52`. GCC agrees
  with MSVC on both the pop count and the decoration.
- `float` returns (`iplDistanceAttenuationCalculate`) come back in x87 `ST(0)` on both compilers. The DLL uses
  `fld1` / `fld DWORD PTR [esp]`, and GCC consumes ST(0) with `fadd st, st(0)`.

**Conclusion: calling phonon.dll from MinGW via GetProcAddress is fine** if every PFN typedef carries `IPLCALL`
(`__stdcall`). A typedef without it would be cdecl: the caller would also pop the arguments, which corrupts the
stack after the first call.

### 3.7 Callbacks we would hand to the DLL
The header (`phonon.h:95,140,150,157,3749,3762,3774,3786`) declares every callback type as `IPLCALL`. The
doc pages (`context.html`, `types.html`) print them *without* IPLCALL, which is a doc omission. The DLL calls
them as stdcall. Evidence: `allocateCallback` is invoked as `push 0x40; push 0x18; call eax` with no
`add esp,8` afterwards (internal create function at `0x121a6b72`, compare the default path
`call 0x12167ffe; add esp,8`). The distance-attenuation callback is invoked the same way (`0x121a6fcc-0x121a6fd6`).

Recommendations:
- Mark any callback with `IPLCALL` and `__attribute__((force_align_arg_pointer))`. MSVC code guarantees only
  4-byte stack alignment, and GCC -O2 on i686 may vectorize with `movaps` on stack slots.
- Better: **pass no allocator callbacks** (the default is `_aligned_malloc`, `guide.html:167`) and, in release
  builds, no log callback.
- If you do pass `logCallback`, route it to `printf`. It can be called on whatever thread is inside the API.

### 3.8 FPU and SSE state
The DLL does its float math in SSE2, so the x87 precision control word that the MinGW CRT sets has no effect
except on the ST(0) float returns. Setting FTZ/DAZ on the audio producer thread (`_mm_setcsr(_mm_getcsr() | 0x8040)`)
is the usual guard against denormal slowdowns in the IIR/EQ stages. This is general advice, not something the
DLL demands.

---

## 4. Every function to GetProcAddress (exact signatures and export names)

Signatures are verbatim from phonon.h, with the `IPLAPI` prefix dropped. The "pop" column is the byte count the
callee removes, which the decoration also encodes.

### 4.1 Required for per-source binaural plus distance and air EQ
| phonon.h line | Export name | Signature |
|---|---|---|
| 195 | `_iplContextCreate@8` | `IPLerror IPLCALL iplContextCreate(IPLContextSettings* settings, IPLContext* context);` |
| 204 | `_iplContextRetain@4` (optional) | `IPLContext IPLCALL iplContextRetain(IPLContext context);` |
| 210 | `_iplContextRelease@4` | `void IPLCALL iplContextRelease(IPLContext* context);` |
| 1441 | `_iplHRTFCreate@16` | `IPLerror IPLCALL iplHRTFCreate(IPLContext context, IPLAudioSettings* audioSettings, IPLHRTFSettings* hrtfSettings, IPLHRTF* hrtf);` |
| 1449 | `_iplHRTFRetain@4` (optional) | `IPLHRTF IPLCALL iplHRTFRetain(IPLHRTF hrtf);` |
| 1455 | `_iplHRTFRelease@4` | `void IPLCALL iplHRTFRelease(IPLHRTF* hrtf);` |
| 1616 | `_iplBinauralEffectCreate@16` | `IPLerror IPLCALL iplBinauralEffectCreate(IPLContext context, IPLAudioSettings* audioSettings, IPLBinauralEffectSettings* effectSettings, IPLBinauralEffect* effect);` |
| 1624 | `_iplBinauralEffectRetain@4` (optional) | `IPLBinauralEffect IPLCALL iplBinauralEffectRetain(IPLBinauralEffect effect);` |
| 1630 | `_iplBinauralEffectRelease@4` | `void IPLCALL iplBinauralEffectRelease(IPLBinauralEffect* effect);` |
| 1636 | `_iplBinauralEffectReset@4` | `void IPLCALL iplBinauralEffectReset(IPLBinauralEffect effect);` |
| 1650 | `_iplBinauralEffectApply@16` | `IPLAudioEffectState IPLCALL iplBinauralEffectApply(IPLBinauralEffect effect, IPLBinauralEffectParams* params, IPLAudioBuffer* in, IPLAudioBuffer* out);` |
| 1661 | `_iplBinauralEffectGetTailSize@4` | `IPLint32 IPLCALL iplBinauralEffectGetTailSize(IPLBinauralEffect effect);` |
| 1674 | `_iplBinauralEffectGetTail@8` | `IPLAudioEffectState IPLCALL iplBinauralEffectGetTail(IPLBinauralEffect effect, IPLAudioBuffer* out);` |
| 2378 | `_iplDirectEffectCreate@16` | `IPLerror IPLCALL iplDirectEffectCreate(IPLContext context, IPLAudioSettings* audioSettings, IPLDirectEffectSettings* effectSettings, IPLDirectEffect* effect);` |
| 2386 | `_iplDirectEffectRetain@4` (optional) | `IPLDirectEffect IPLCALL iplDirectEffectRetain(IPLDirectEffect effect);` |
| 2392 | `_iplDirectEffectRelease@4` | `void IPLCALL iplDirectEffectRelease(IPLDirectEffect* effect);` |
| 2398 | `_iplDirectEffectReset@4` | `void IPLCALL iplDirectEffectReset(IPLDirectEffect effect);` |
| 2412 | `_iplDirectEffectApply@16` | `IPLAudioEffectState IPLCALL iplDirectEffectApply(IPLDirectEffect effect, IPLDirectEffectParams* params, IPLAudioBuffer* in, IPLAudioBuffer* out);` |
| 2423 | `_iplDirectEffectGetTailSize@4` | `IPLint32 IPLCALL iplDirectEffectGetTailSize(IPLDirectEffect effect);` |
| 2436 | `_iplDirectEffectGetTail@8` | `IPLAudioEffectState IPLCALL iplDirectEffectGetTail(IPLDirectEffect effect, IPLAudioBuffer* out);` |
| 287 | `_iplCalculateRelativeDirection@52` (pop 56) | `IPLVector3 IPLCALL iplCalculateRelativeDirection(IPLContext context, IPLVector3 sourcePosition, IPLVector3 listenerPosition, IPLVector3 listenerAhead, IPLVector3 listenerUp);` |
| 4306 | `_iplDistanceAttenuationCalculate@32` | `IPLfloat32 IPLCALL iplDistanceAttenuationCalculate(IPLContext context, IPLVector3 source, IPLVector3 listener, IPLDistanceAttenuationModel* model);` |
| 4316 | `_iplAirAbsorptionCalculate@36` | `void IPLCALL iplAirAbsorptionCalculate(IPLContext context, IPLVector3 source, IPLVector3 listener, IPLAirAbsorptionModel* model, IPLfloat32* airAbsorption);` |
| 1303 | `_iplAudioBufferAllocate@16` | `IPLerror IPLCALL iplAudioBufferAllocate(IPLContext context, IPLint32 numChannels, IPLint32 numSamples, IPLAudioBuffer* audioBuffer);` |
| 1310 | `_iplAudioBufferFree@8` | `void IPLCALL iplAudioBufferFree(IPLContext context, IPLAudioBuffer* audioBuffer);` |
| 1318 | `_iplAudioBufferInterleave@12` | `void IPLCALL iplAudioBufferInterleave(IPLContext context, IPLAudioBuffer* src, IPLfloat32* dst);` |
| 1326 | `_iplAudioBufferDeinterleave@12` | `void IPLCALL iplAudioBufferDeinterleave(IPLContext context, IPLfloat32* src, IPLAudioBuffer* dst);` |
| 1336 | `_iplAudioBufferMix@12` | `void IPLCALL iplAudioBufferMix(IPLContext context, IPLAudioBuffer* in, IPLAudioBuffer* mix);` |
| 1350 | `_iplAudioBufferDownmix@12` | `void IPLCALL iplAudioBufferDownmix(IPLContext context, IPLAudioBuffer* in, IPLAudioBuffer* out);` |

Several of these are optional: the relative-direction, distance and air helpers are trivial to compute yourself
(section 10), and you can skip the audio-buffer helpers by passing your own float arrays (section 7).

### 4.2 Optional (cheaper approximations, directivity)
| line | Export | Signature |
|---|---|---|
| 4327 | `_iplDirectivityCalculate@68` | `IPLfloat32 IPLCALL iplDirectivityCalculate(IPLContext context, IPLCoordinateSpace3 source, IPLVector3 listener, IPLDirectivity* model);` |
| 1491/1526/1505/1511 | `_iplPanningEffectCreate@16`, `_iplPanningEffectApply@16`, `_iplPanningEffectRelease@4`, `_iplPanningEffectReset@4` (+ `GetTailSize@4`, `GetTail@8`, `Retain@4`) | `IPLerror IPLCALL iplPanningEffectCreate(IPLContext, IPLAudioSettings*, IPLPanningEffectSettings*, IPLPanningEffect*);` / `IPLAudioEffectState IPLCALL iplPanningEffectApply(IPLPanningEffect, IPLPanningEffectParams*, IPLAudioBuffer* in /*1ch*/, IPLAudioBuffer* out /*layout ch*/);` |
| 1718/1753/1732/1738 | `_iplVirtualSurroundEffectCreate@16`, `_iplVirtualSurroundEffectApply@16`, `_iplVirtualSurroundEffectRelease@4`, `_iplVirtualSurroundEffectReset@4` (+ `GetTailSize@4`, `GetTail@8`, `Retain@4`) | `IPLerror IPLCALL iplVirtualSurroundEffectCreate(IPLContext, IPLAudioSettings*, IPLVirtualSurroundEffectSettings*, IPLVirtualSurroundEffect*);` / `IPLAudioEffectState IPLCALL iplVirtualSurroundEffectApply(IPLVirtualSurroundEffect, IPLVirtualSurroundEffectParams*, IPLAudioBuffer* in, IPLAudioBuffer* out /*2ch*/);` |
| 1819/1853/1833/1839 | `_iplAmbisonicsEncodeEffectCreate@16`, `...Apply@16`, `...Release@4`, `...Reset@4` | `IPLerror IPLCALL iplAmbisonicsEncodeEffectCreate(IPLContext, IPLAudioSettings*, IPLAmbisonicsEncodeEffectSettings*, IPLAmbisonicsEncodeEffect*);` / `IPLAudioEffectState IPLCALL iplAmbisonicsEncodeEffectApply(IPLAmbisonicsEncodeEffect, IPLAmbisonicsEncodeEffectParams*, IPLAudioBuffer* in /*1ch*/, IPLAudioBuffer* out /*(N+1)^2 ch*/);` |
| 2234/2271/2248/2254 | `_iplAmbisonicsDecodeEffectCreate@16`, `...Apply@16`, `...Release@4`, `...Reset@4` | `IPLerror IPLCALL iplAmbisonicsDecodeEffectCreate(IPLContext, IPLAudioSettings*, IPLAmbisonicsDecodeEffectSettings*, IPLAmbisonicsDecodeEffect*);` / `IPLAudioEffectState IPLCALL iplAmbisonicsDecodeEffectApply(IPLAmbisonicsDecodeEffect, IPLAmbisonicsDecodeEffectParams*, IPLAudioBuffer* in, IPLAudioBuffer* out);` |
| 1368 | `_iplAudioBufferConvertAmbisonics@20` | `void IPLCALL iplAudioBufferConvertAmbisonics(IPLContext, IPLAmbisonicsType inType, IPLAmbisonicsType outType, IPLAudioBuffer* in, IPLAudioBuffer* out);` |

### 4.3 Drop-in loader table (C, MinGW)
```c
#include <windows.h>
#include <phonon.h>   /* types only; add SDK include dir, do NOT link phonon.lib */

typedef IPLerror (IPLCALL *PFN_iplContextCreate)(IPLContextSettings*, IPLContext*);
typedef void     (IPLCALL *PFN_iplContextRelease)(IPLContext*);
typedef IPLerror (IPLCALL *PFN_iplHRTFCreate)(IPLContext, IPLAudioSettings*, IPLHRTFSettings*, IPLHRTF*);
typedef void     (IPLCALL *PFN_iplHRTFRelease)(IPLHRTF*);
typedef IPLerror (IPLCALL *PFN_iplBinauralEffectCreate)(IPLContext, IPLAudioSettings*, IPLBinauralEffectSettings*, IPLBinauralEffect*);
typedef void     (IPLCALL *PFN_iplBinauralEffectRelease)(IPLBinauralEffect*);
typedef void     (IPLCALL *PFN_iplBinauralEffectReset)(IPLBinauralEffect);
typedef IPLAudioEffectState (IPLCALL *PFN_iplBinauralEffectApply)(IPLBinauralEffect, IPLBinauralEffectParams*, IPLAudioBuffer*, IPLAudioBuffer*);
typedef IPLint32 (IPLCALL *PFN_iplBinauralEffectGetTailSize)(IPLBinauralEffect);
typedef IPLAudioEffectState (IPLCALL *PFN_iplBinauralEffectGetTail)(IPLBinauralEffect, IPLAudioBuffer*);
typedef IPLerror (IPLCALL *PFN_iplDirectEffectCreate)(IPLContext, IPLAudioSettings*, IPLDirectEffectSettings*, IPLDirectEffect*);
typedef void     (IPLCALL *PFN_iplDirectEffectRelease)(IPLDirectEffect*);
typedef void     (IPLCALL *PFN_iplDirectEffectReset)(IPLDirectEffect);
typedef IPLAudioEffectState (IPLCALL *PFN_iplDirectEffectApply)(IPLDirectEffect, IPLDirectEffectParams*, IPLAudioBuffer*, IPLAudioBuffer*);
typedef IPLVector3 (IPLCALL *PFN_iplCalculateRelativeDirection)(IPLContext, IPLVector3, IPLVector3, IPLVector3, IPLVector3);
typedef IPLfloat32 (IPLCALL *PFN_iplDistanceAttenuationCalculate)(IPLContext, IPLVector3, IPLVector3, IPLDistanceAttenuationModel*);
typedef void     (IPLCALL *PFN_iplAirAbsorptionCalculate)(IPLContext, IPLVector3, IPLVector3, IPLAirAbsorptionModel*, IPLfloat32*);

/* X-macro: name, declared-arg-bytes (the @N suffix) */
#define PHONON_FUNCS(X) \
    X(iplContextCreate, 8) X(iplContextRelease, 4) \
    X(iplHRTFCreate, 16) X(iplHRTFRelease, 4) \
    X(iplBinauralEffectCreate, 16) X(iplBinauralEffectRelease, 4) X(iplBinauralEffectReset, 4) \
    X(iplBinauralEffectApply, 16) X(iplBinauralEffectGetTailSize, 4) X(iplBinauralEffectGetTail, 8) \
    X(iplDirectEffectCreate, 16) X(iplDirectEffectRelease, 4) X(iplDirectEffectReset, 4) X(iplDirectEffectApply, 16) \
    X(iplCalculateRelativeDirection, 52) X(iplDistanceAttenuationCalculate, 32) X(iplAirAbsorptionCalculate, 36)

#define X_DECL(n, b) static PFN_##n p_##n;
PHONON_FUNCS(X_DECL)
#define X_LOAD(n, b) if (!(p_##n = (PFN_##n)phonon_sym(dll, #n, b))) ok = 0;
/* ... HMODULE dll = LoadLibraryA("phonon.dll"); int ok = 1; PHONON_FUNCS(X_LOAD) ... */
```
This is compiled and verified in `scratchpad/abitest/phonon_smoke.c`: zero warnings with
`-std=c99 -Wall -Wextra`, and the resulting exe imports only KERNEL32 and msvcrt.

---

## 5. Context

### 5.1 Types (verbatim, `phonon.h:118-186`)
```c
typedef enum {
    IPL_SIMDLEVEL_SSE2,                         /**< Intel Streaming SIMD Extensions 2. Up to 4 simultaneous floating-point operations. */
    IPL_SIMDLEVEL_SSE4,                         /**< Intel Streaming SIMD Extensions 4.2 or older. Up to 4 simultaneous floating-point operations. */
    IPL_SIMDLEVEL_AVX,                          /**< Intel Advanced Vector Extensions or older. Up to 8 simultaneous floating-point operations. */
    IPL_SIMDLEVEL_AVX2,                         /**< Intel Advanced Vector Extensions 2 or older. Up to 8 simultaneous floating-point operations. */
    IPL_SIMDLEVEL_AVX512,                       /**< Intel Advanced Vector Extensions 512 or older. Up to 16 simultaneous floating-point operations. */
    IPL_SIMDLEVEL_NEON = IPL_SIMDLEVEL_SSE2,    /**< ARM NEON. Up to 4 simultaneous floating-point operations. */
} IPLSIMDLevel;

typedef enum {
    IPL_CONTEXTFLAGS_VALIDATION = 1 << 0,       /**< All API functions perform extra validation checks. NOTE: This imposes a significant performance penalty. */
    IPL_CONTEXTFLAGS_FORCE_32BIT = 0x7fffffff,  /**< Force this enum to be 32 bits in size. */
} IPLContextFlags;

typedef void (IPLCALL *IPLLogFunction)(IPLLogLevel level, const char* message);
typedef void* (IPLCALL *IPLAllocateFunction)(IPLsize size, IPLsize alignment);
typedef void (IPLCALL *IPLFreeFunction)(void* memoryBlock);

typedef struct {
    IPLuint32 version;
    IPLLogFunction logCallback;
    IPLAllocateFunction allocateCallback;
    IPLFreeFunction freeCallback;
    IPLSIMDLevel simdLevel;
    IPLContextFlags flags;
} IPLContextSettings;
```
(Field comments omitted; see `phonon.h:160-186`. `version` is "Typically, this should be set to
`STEAMAUDIO_VERSION`".)

### 5.2 Recommended init
```c
IPLContextSettings cs;
memset(&cs, 0, sizeof cs);
cs.version   = STEAMAUDIO_VERSION;      /* 0x00040801 */
cs.simdLevel = IPL_SIMDLEVEL_AVX2;      /* docs: cap below AVX512 to avoid clock throttling (context.html:235, guide.html:195) */
cs.flags     = 0;                       /* IPL_CONTEXTFLAGS_VALIDATION only in debug: "significant performance penalty" (context.html:341) */
/* logCallback/allocateCallback/freeCallback = NULL (defaults: stdout logging, _aligned_malloc) */
IPLerror e = p_iplContextCreate(&cs, &ctx);
```

### 5.3 What the DLL actually does (disassembly of `0x121a6910`)
- `settings == NULL || context == NULL` → returns 1 (`IPL_STATUS_FAILURE`).
- Version check as in section 1.
- **Stores `version`, `allocateCallback` and `freeCallback` in process globals** (`ds:0x12b0d1f8`, `0x12b0d1f0`,
  `0x12b0d1f4`). These are used by every later allocation, so create only one context, from one thread, before
  anything else.
- The `flags` field is read only when the caller version is 4.5 or later. With `VALIDATION` set, a validated
  context is created. It checks `simdLevel` in 0..4 and allocator/free pairing and logs
  `"%s: invalid %s: %s = %s"` messages.
- The context object is 0x18 bytes. I did not see a thread being created on the context/HRTF/effect paths I
  traced. The `ThreadPool` class exists for simulation and baking, which effects-only use never touches.

### 5.4 API-version gating of struct fields
The DLL reads newer fields only if the `version` you passed is new enough:
- `IPLHRTFSettings.sofaData`, `sofaDataSize`, `volume`: read only if version >= 4.2. `normType`: >= 4.3. This is
  in the CHRTF constructor at `0x121b2300`: `cmp major,4 / cmp minor,2 / cmp minor,3`.
- `IPLBinauralEffectParams.peakDelays`: read only if version >= 4.1 (CBinauralEffect::apply wrapper `0x121b2dca`).
- `IPLContextSettings.flags`: >= 4.5.

With `STEAMAUDIO_VERSION` (4.8.1) all fields are read, so **zero-initialize every settings and params struct**
(`memset` or `= {0}`) and then set the fields.

---

## 6. HRTF

### 6.1 Types (verbatim, `phonon.h:1384-1455`)
```c
typedef enum {
    /** The built-in HRTF. */
    IPL_HRTFTYPE_DEFAULT,
    /** An HRTF loaded from a SOFA file. */
    IPL_HRTFTYPE_SOFA
} IPLHRTFType;

typedef enum {
    /** No normalization. */
    IPL_HRTFNORMTYPE_NONE,
    /** Root-mean squared normalization. ... */
    IPL_HRTFNORMTYPE_RMS
} IPLHRTFNormType;

typedef struct {
    IPLHRTFType type;
    const char* sofaFileName;
    const IPLuint8* sofaData;
    int sofaDataSize;
    float volume;
    IPLHRTFNormType normType;
} IPLHRTFSettings;

/** Creates an HRTF.
    Calling this function is somewhat expensive; avoid creating HRTF objects in your audio thread at all
    if possible.
    This function is not thread-safe. Do not simultaneously call it from multiple threads. */
IPLAPI IPLerror IPLCALL iplHRTFCreate(IPLContext context, IPLAudioSettings* audioSettings, IPLHRTFSettings* hrtfSettings, IPLHRTF* hrtf);
IPLAPI IPLHRTF IPLCALL iplHRTFRetain(IPLHRTF hrtf);
IPLAPI void IPLCALL iplHRTFRelease(IPLHRTF* hrtf);
```
The thread-safety and cost statements also appear in `doc/hrtf.html:149-150`.

### 6.2 Sampling rate: **32000 Hz is NOT allowed with the default HRTF**
Call chain, reconstructed from disassembly:
1. `_iplHRTFCreate@16` (`0x121b5360`): NULL context returns 1. Otherwise it calls `context->createHRTF` through
   vtable slot +0x48.
2. `CContext::createHRTF` (`0x121afea0`) validates the arguments. It returns `IPL_STATUS_FAILURE` (1) if
   `audioSettings`, `hrtfSettings` or `hrtf` is NULL, if `samplingRate <= 0`, or if `frameSize <= 0`. For `SOFA`
   it also fails when neither `sofaFileName` nor `sofaData` is set, or when `sofaData` is set with
   `sofaDataSize == 0`. **There is no whitelist of sampling rates at this level.** C++ exceptions are caught and
   their status is returned.
3. `CHRTF` constructor (`0x121b2300`): applies the version gating above and converts volume:
   `volume <= 3.2e-5f ? -90.0f : 20*log10f(volume)` (constants `0x1255b660 = 3.2e-5`, `0x1255b8ec = -90.0`,
   `0x1255b870 = 20.0`). It then builds an `HRTFDatabase(settings, samplingRate, frameSize)` (`0x121e29f0`).
4. HRTF map factory (`0x121b6ee0`): `DEFAULT` goes to `HRTFMap(samplingRate, hrtfData)` (`0x121e1d20`), `SOFA`
   goes to `SOFAHRTFMap(settings, samplingRate)` (`0x121e1fe0`).
5. `HRTFMap` (default) checks that the embedded data format version is 2 or 3. Otherwise it logs
   `"%s: Unsupported HRTF data format version: %d."` and throws. It then loads the HRIRs with
   `0x121e0910(&ptr, samplingRate)`. That function reads a count N and N `(rate, numSamples)` pairs, searches
   for `rate == samplingRate`, and **if not found throws `Exception(3)`**: `121e0c7d: push 0x3; ... call
   0x1215f14a`. `iplHRTFCreate` therefore returns **3 = `IPL_STATUS_INITIALIZATION`**. A second lookup for the
   Ambisonics HRIRs also searches for the same rate.
6. Embedded table, parsed from the file with a Python script (`scratchpad/tools/hrtfhdr.py`):
   ```
   hdr words: ['0x46545248' ("HRTF"), '0x3' (format v3), '0x4e2' (1250 HRIRs), ...]
   num rate entries 3
   rate/len pairs: [(44100, 200), (48000, 218), (24000, 109)]
   ```

So the **valid `samplingRate` values for `IPL_HRTFTYPE_DEFAULT` are 24000, 44100 and 48000.**

**SOFA path:** `SOFAHRTFMap` calls libmysofa's `mysofa_open(filename, (float)samplingRate, &filterLen, &err)` or
`mysofa_open_data(data, size, (float)samplingRate, ...)` (`0x121e20d5-0x121e2125`, `cvtdq2ps` of the rate).
libmysofa resamples to the requested rate, so **a SOFA HRTF works at 32000 Hz**. The guide says "Steam Audio
will automatically resample the HRTF data to the user's output sampling rate at run-time" (`guide.html:298`).
SOFA restrictions (`guide.html:297-306`): SimpleFreeFieldHRIR convention only, a single Data.SamplingRate,
EmitterPosition [0 0 0], ListenerPosition [0 0 0] once, two receivers, and Data.Delay must be 0. The DLL string
"contains non-zero values for Data.Delay; this is not currently supported" confirms the last point. The SDK
ships no SOFA file; the libmysofa `default.sofa` path in the DLL is a leftover build path.

### 6.3 Frame size
- API constraint: only `frameSize > 0` (`0x121afef8: cmp [edi+4],0 ; jle fail`). Non-power-of-two sizes such as
  560, 840 or 120 are accepted by the API. Internally the FFT block is padded, so the cost per sample is lower
  for frame sizes near (power of two minus HRIR length). Measure with the benchmark.
- The `IPLHRTF` precomputes HRTF spectra for the `frameSize` it was created with. **Create the HRTF and every
  effect that uses it with identical `IPLAudioSettings`.** If you need two frame sizes, for example 840 for game
  voices and 120 for low-latency cues, create two HRTFs.
- Docs cite 512 or 1024 as typical values (`getting-started.html:237`).

### 6.4 Recommended create (48 kHz path)
```c
IPLAudioSettings as = { 48000, 840 };  /* 840 = one 560-sample jaudio frame at 32k, upsampled 3:2 */
IPLHRTFSettings hs;
memset(&hs, 0, sizeof hs);
hs.type = IPL_HRTFTYPE_DEFAULT;
hs.volume = 1.0f;                      /* MUST: 0 -> -90 dB */
hs.normType = IPL_HRTFNORMTYPE_NONE;   /* or RMS for equal loudness from all directions */
IPLHRTF hrtf = NULL;
IPLerror e = p_iplHRTFCreate(ctx, &as, &hs, &hrtf);  /* do this on an init thread, not the audio thread */
```

---

## 7. IPLAudioSettings and audio buffers

### 7.1 Types (verbatim, `phonon.h:1245-1285`)
```c
typedef enum {
    /** One or more samples of tail remain in the effect's internal buffers. */
    IPL_AUDIOEFFECTSTATE_TAILREMAINING,
    /** No tail remains in the effect's internal buffers. */
    IPL_AUDIOEFFECTSTATE_TAILCOMPLETE,
} IPLAudioEffectState;

/** Global settings for audio signal processing. */
typedef struct {
    /** Sampling rate, in Hz. */
    IPLint32 samplingRate;
    /** Frame size, in samples. Independent of number of channels. */
    IPLint32 frameSize;
} IPLAudioSettings;

/** Describes an audio buffer. All audio buffers passed to Steam Audio must be deinterleaved. */
typedef struct {
    /** Number of channels. */
    IPLint32 numChannels;
    /** Number of samples per channel. */
    IPLint32 numSamples;
    /** Array of pointers to sample data for each channel. Allocation of sample data is up to the user. */
    IPLfloat32** data;
} IPLAudioBuffer;
```
- Samples are always 32-bit float PCM and **deinterleaved** (`audio-buffers.html:143`). Your own arrays can be
  passed directly. This avoids allocation and is the recommended approach on the audio thread:
  ```c
  float mono[840], L[840], R[840];
  float* inCh[1] = { mono }; float* outCh[2] = { L, R };
  IPLAudioBuffer in = { 1, 840, inCh }, out = { 2, 840, outCh };
  ```
- `iplAudioBufferAllocate` (`CContext` vtable slot 11, `0x121b0510`) returns `IPL_STATUS_FAILURE` when
  `numChannels <= 0`, `numSamples <= 0` or `audioBuffer == NULL`. It makes **one allocation** of
  `numChannels*(4 + numSamples*4)` bytes: the pointer table first, then contiguous channel data, with
  `data[c] = base + 4*numChannels + c*numSamples*4`. Free it with `iplAudioBufferFree` on the same context.
- `iplAudioBufferInterleave` / `Deinterleave` work on floats only. The game produces s16, so convert s16 to float
  (`/32768.0f`) and back (clamped) yourself. The deinterleave helper does not save anything here.
- `iplAudioBufferMix(ctx, in, mix)`: `mix += in`. Both buffers need the same channel and sample counts. Summing
  many binaural outputs into one stereo bus is one call per source, or a hand-written loop.
- `iplAudioBufferDownmix`: averages the channels down to mono. Docs: "summing up the source channels and
  dividing the result by the number of source channels" (`phonon.h:1342-1344`).

---

## 8. Binaural effect

### 8.1 Types (verbatim, `phonon.h:1563-1605`)
```c
/** Spatializes a point source using an HRTF, based on the 3D position of the source relative to the listener. The
    source audio can be 1- or 2-channel; in either case all input channels are spatialized from the same position. */
DECLARE_OPAQUE_HANDLE(IPLBinauralEffect);

typedef enum {
    /** Nearest-neighbor filtering, i.e., no interpolation. Selects the measurement location that is closest to
        the source's actual location. */
    IPL_HRTFINTERPOLATION_NEAREST,

    /** Bilinear filtering. Incurs a relatively high CPU overhead as compared to nearest-neighbor filtering, so use
        this for sounds where it has a significant benefit. Typically, bilinear filtering is most useful for wide-band
        noise-like sounds, such as radio static, mechanical noise, fire, etc. */
    IPL_HRTFINTERPOLATION_BILINEAR
} IPLHRTFInterpolation;

typedef struct {
    /** The HRTF to use. */
    IPLHRTF hrtf;
} IPLBinauralEffectSettings;

typedef struct {
    /** Unit vector pointing from the listener towards the source. */
    IPLVector3 direction;
    /** The interpolation technique to use. */
    IPLHRTFInterpolation interpolation;
    /** Amount to blend input audio with spatialized audio. When set to 0, output audio is not spatialized at all
        and is close to input audio. If set to 1, output audio is fully spatialized. */
    IPLfloat32 spatialBlend;
    /** The HRTF to use. */
    IPLHRTF hrtf;
    /** Base address of an array into which to write the left- and right-ear peak delays for the HRTF used
        to spatialize the input audio. Memory for this array must be allocated and managed by the caller.
        Can be NULL, in which case peak delays will not be written. */
    IPLfloat32* peakDelays;
} IPLBinauralEffectParams;
```
Functions are listed in section 4.1 (`phonon.h:1616-1674`). Apply docs (`phonon.h:1638-1649`, verbatim):
"This effect CANNOT be applied in-place. ... `in` The input audio buffer. Must be 1- or 2-channel. `out` The
output audio buffer. Must be 2-channel. \return IPL_AUDIOEFFECTSTATE_TAILREMAINING if any tail samples remain
... or IPL_AUDIOEFFECTSTATE_TAILCOMPLETE otherwise."

### 8.2 Semantics and gotchas
- **Input mono (or stereo), output stereo, separate buffers.** In-place is not allowed (`binaural-effect.html:208-215`).
- `direction` is a unit vector in **listener space** (`guide.html:336`): +x right, +y up, -z ahead (section 10).
- `hrtf` in the params is the HRTF actually used for rendering. You can switch HRTFs per call, which is why the
  HRTF appears in both the settings and the params (`guide.html:337`, `getting-started.html` text). When the
  params HRTF differs from the one the effect last used, the core re-initializes internal state
  (`0x121e2523: cmp [esi+8],eax ; je ; call 0x121dc260`). Expect a CPU spike and allocation on that frame.
- **NULL checks:**
  - `iplBinauralEffectCreate` (`CContext::createBinauralEffect` `0x121afcc0`) returns 1 if `audioSettings`,
    `effectSettings` or `effect` is NULL, or if `samplingRate <= 0` or `frameSize <= 0`.
  - `effectSettings->hrtf == NULL` is **dereferenced and crashes** (`0x121b2a9d-0x121b2aa2`).
  - In Apply, `params->hrtf` is **dereferenced unconditionally** (`0x121b2ce8: mov eax,[params+0x14]; mov edi,[eax+8]`).
  - A NULL effect handle returns 1 (TAILCOMPLETE) without doing anything (`0x121b5130`).
- `interpolation`:
  - Nearest is fastest. Moving wide-band sources can produce audible transitions when the filter snaps between
    measured directions.
  - Bilinear blends the 4 nearest measured directions. It is smoother and costs more (`guide.html:341-342`,
    `binaural-effect.html:336`).
  - The default HRTF has 1250 directions.
- `spatialBlend`: 0 means essentially the input (unspatialized), 1 means fully spatialized; the guide example is
  0.25f for 25% spatialized (`guide.html:347-351`). The core takes a separate blend path when
  `spatialBlend < 1.0f` (`0x121e258d-0x121e259e`). **For head-locked UI or accessibility cues that should not be
  localized, use spatialBlend = 0.**
- `peakDelays`: optional `float[2]`, left and right ear peak delay of the HRIR used. Not needed here; pass NULL.
- **Tails:** the effect keeps FFT and overlap history. When a voice ends, either call `iplBinauralEffectGetTail`
  until TAILCOMPLETE (`GetTailSize` gives the remaining length), or drop the tail and call
  `iplBinauralEffectReset` before reusing the effect for another voice. **Always Reset a pooled effect when it is
  reassigned to a new voice**, so the previous voice's history does not smear into the new one.
- **Frame size:** the Apply wrapper forwards `in->numSamples` unchanged (`0x121b2d18-0x121b2d8b`). Always pass
  exactly `frameSize` samples. A mismatch is undefined, and only the validation context catches it.

### 8.3 Per-frame call pattern (audio thread)
```c
IPLBinauralEffectParams bp;
memset(&bp, 0, sizeof bp);
bp.direction     = dir_listener_space;          /* unit vector */
bp.interpolation = IPL_HRTFINTERPOLATION_NEAREST;  /* BILINEAR for noisy/moving or accessibility-critical cues */
bp.spatialBlend  = 1.0f;
bp.hrtf          = g_hrtf;                      /* never NULL */
bp.peakDelays    = NULL;
p_iplBinauralEffectApply(voice->bin, &bp, &monoBuf, &stereoBuf);
/* then accumulate stereoBuf into the bus */
```

---

## 9. Direct effect (distance attenuation, air absorption)

### 9.1 Types (verbatim, `phonon.h:2312-2367`)
```c
typedef enum {
    /** Apply frequency-independent distance attenuation. */
    IPL_DIRECTEFFECTFLAGS_APPLYDISTANCEATTENUATION  = 1 << 0,
    /** Apply frequency-dependent air absorption as a function of distance. */
    IPL_DIRECTEFFECTFLAGS_APPLYAIRABSORPTION        = 1 << 1,
    /** Apply attenuation due to source directivity pattern. */
    IPL_DIRECTEFFECTFLAGS_APPLYDIRECTIVITY          = 1 << 2,
    /** Apply occlusion. */
    IPL_DIRECTEFFECTFLAGS_APPLYOCCLUSION            = 1 << 3,
    /** Apply transmission along with occlusion. */
    IPL_DIRECTEFFECTFLAGS_APPLYTRANSMISSION         = 1 << 4
} IPLDirectEffectFlags;

typedef enum {
    IPL_TRANSMISSIONTYPE_FREQINDEPENDENT,
    IPL_TRANSMISSIONTYPE_FREQDEPENDENT
} IPLTransmissionType;

typedef struct {
    /** Number of channels that will be used by input and output buffers. */
    IPLint32 numChannels;
} IPLDirectEffectSettings;

typedef struct {
    IPLDirectEffectFlags flags;
    IPLTransmissionType transmissionType;
    /** Value of distance attenuation, between 0 and 1. */
    IPLfloat32 distanceAttenuation;
    /** 3-band EQ coefficients for air absorption, each between 0 and 1. */
    IPLfloat32 airAbsorption[IPL_NUM_BANDS];
    /** Value of directivity term, between 0 and 1. */
    IPLfloat32 directivity;
    /** Value of occlusion factor, between 0 and 1. */
    IPLfloat32 occlusion;
    /** 3-band EQ coefficients for transmission, each between 0 and 1. */
    IPLfloat32 transmission[IPL_NUM_BANDS];
} IPLDirectEffectParams;
```
Apply (`phonon.h:2400-2412`): "This effect **CAN** be applied in-place. `in`/`out` must have as many channels as
specified when creating the effect." Also `direct-effect.html:208`.

Use it on the **mono** voice before the binaural effect (`numChannels = 1`, in-place). It is cheap: a gain plus a
3-band EQ. Note that the C enum names carry the `APPLY` prefix. The guide's `IPL_DIRECTEFFECTFLAGS_DISTANCEATTENUATION`
does not exist (section 17).

### 9.2 Distance-attenuation model (verbatim, `phonon.h:3689-3701, 3749, 3788-3811`)
```c
typedef enum {
    /** The default distance attenuation model. This is an inverse distance falloff, with all sounds within 1 meter
        of the listener rendered without distance attenuation. */
    IPL_DISTANCEATTENUATIONTYPE_DEFAULT,
    /** An inverse distance falloff. You can configure the minimum distance, within which distance attenuation is not
        applied. */
    IPL_DISTANCEATTENUATIONTYPE_INVERSEDISTANCE,
    /** An arbitrary distance falloff function, defined by a callback function. */
    IPL_DISTANCEATTENUATIONTYPE_CALLBACK
} IPLDistanceAttenuationModelType;

typedef float (IPLCALL *IPLDistanceAttenuationCallback)(IPLfloat32 distance, void* userData);

typedef struct {
    IPLDistanceAttenuationModelType type;
    IPLfloat32 minDistance;
    IPLDistanceAttenuationCallback callback;
    void* userData;
    IPLbool dirty;
} IPLDistanceAttenuationModel;
```
`iplDistanceAttenuationCalculate(ctx, source, listener, &model)` (`phonon.h:4306`). Behavior from disassembly
(`CContext` vtable slot 39, `0x121a6ec0`):
- `d = |source - listener|`
- DEFAULT: `att = 1 / max(d, 1.0f)`.
- INVERSEDISTANCE: `att = 1 / max(d, model->minDistance)`. With `minDistance = 5`, `att` is capped at 0.2, not
  1.0. "Not applied within minDistance" means the value stays flat inside that radius, not that it equals 1.
  Normalize yourself if you want 1.0 up close: `att = minDistance / max(d, minDistance)`.
- CALLBACK: `att = callback(d, userData)`, invoked stdcall.
- NULL model: returns 1.0f (`fld1`). The `_iplDistanceAttenuationCalculate@32` wrapper also returns 1.0f for a
  NULL context.

Units are meters. Scale game units to meters, or use your own curve. Note that jaudio already applies its own
distance volume to game SFX, so applying attenuation again would double it (section 16.3).

### 9.3 Air-absorption model (verbatim, `phonon.h:3703-3714, 3762, 3813-3835`)
```c
typedef enum {
    /** The default air absorption model. This is an exponential falloff, with decay rates derived from physical
        properties of air. */
    IPL_AIRABSORPTIONTYPE_DEFAULT,
    /** An exponential falloff. You can configure the decay rates for each frequency band. */
    IPL_AIRABSORPTIONTYPE_EXPONENTIAL,
    /** An arbitrary air absorption model, defined by a callback function. */
    IPL_AIRABSORPTIONTYPE_CALLBACK
} IPLAirAbsorptionModelType;

typedef float (IPLCALL *IPLAirAbsorptionCallback)(IPLfloat32 distance, IPLint32 band, void* userData);

typedef struct {
    IPLAirAbsorptionModelType type;
    IPLfloat32 coefficients[IPL_NUM_BANDS];
    IPLAirAbsorptionCallback callback;
    void* userData;
    IPLbool dirty;
} IPLAirAbsorptionModel;
```
`iplAirAbsorptionCalculate(ctx, source, listener, &model, float out[3])` (`phonon.h:4316`). From disassembly
(`0x121a6d20`): per band, `out[b] = exp(-coef[b] * d)`, a sign flip followed by a call to exp, looped over
3 bands. The default coefficients are almost certainly **{0.0002, 0.0017, 0.0182} per meter**: that float triple
sits in `.rdata` at file offset 0x2555e80. Air absorption is negligible below roughly 50 m (high band at 50 m:
`exp(-0.91) = 0.40`). At village scale it only matters if exaggerated on purpose, for example by scaling the
distance.

### 9.4 Directivity (optional; verbatim struct `phonon.h:3844-3860`)
```c
typedef struct {
    IPLfloat32 dipoleWeight;   /* 0 = omni, 1 = dipole, 0.5 = cardioid */
    IPLfloat32 dipolePower;
    IPLDirectivityCallback callback;
    void* userData;
} IPLDirectivity;
```
Not useful for this game.

---

## 10. Coordinates and `iplCalculateRelativeDirection`

`phonon.h:221-225` (verbatim): "Steam Audio uses a **right-handed coordinate system**, with the positive x-axis
pointing right, the positive y-axis pointing up, and the negative z-axis pointing ahead. Position and direction
data obtained from a game engine or audio engine must be properly transformed before being passed to any Steam
Audio API function."

`IPLCoordinateSpace3` (`phonon.h:261-274`): `right` (+x), `up` (+y), `ahead` (-z), `origin`.

`iplCalculateRelativeDirection` (`phonon.h:276-287`) returns "A unit-length vector in the listener's coordinate
space, pointing from the listener to the source." Exact math, decoded from `CContext` vtable slot 3 (`0x121b6180`):
```
right = normalize(cross(listenerAhead, listenerUp))     // fallback constant if |cross| <= 1e-5
d     = sourcePosition - listenerPosition
if |d| <= 1e-5:  return (0, 1, 0)   // constant at VA 0x12acb564 = {0.0, 1.0, 0.0}: "straight up"
d     = d / |d|
return ( dot(d, right), dot(d, listenerUp), -dot(d, listenerAhead) )
```
Consequences:
- Pass an orthonormal `ahead` and `up`. `up` is used as given and is not re-orthogonalized.
- A source exactly at the listener comes back as **"above the head"**. For accessibility cues at the player
  position, use spatialBlend 0 or an explicit direction instead.
- The math is three dot products. Computing it inline on the audio thread is simpler and avoids the
  hidden-pointer stdcall call. Using the DLL's version is ABI-safe (section 3.6).

Mapping from ACGC: GameCube GX and the Dolphin SDK `C_MTXLookAt` use a right-handed, Y-up convention, and AC's
world is x = east, y = up, +z = south, toward the default camera. That is the same handedness as Steam Audio, so
positions can be passed **unchanged, only scaled to meters**. The listener `ahead` vector is the camera forward
`normalize(center - eye)` (or the player facing), and `up` is the camera up vector or (0,1,0) orthogonalized.
Confirm the left/right sign with the smoke test's `relDir` lines, then with a known in-game source.

---

## 11. Cheaper alternatives for many sources (optional)

- **Panning plus virtual surround:**
  - Pan each mono voice to 7.1 with `iplPanningEffect` (gain-only and cheap; `IPLPanningEffectParams { IPLVector3 direction; }`,
    `phonon.h:1476-1480`). Panning has no tail.
  - Sum the voices, then run **one** `iplVirtualSurroundEffect` over the 8-channel mix to get binaural stereo.
  - The doc block at `phonon.h:1685-1691` describes this as "a fast way to get approximate binaural rendering ...
    This can reduce CPU usage, at the cost of spatialization accuracy." Cost is roughly 8 convolutions in total,
    independent of the source count.
- **Ambisonics:**
  - Encode each voice with `iplAmbisonicsEncodeEffect` (`maxOrder` 1 to 3, giving 4 to 16 channels; gains
    only). `IPLAmbisonicsEncodeEffectParams { IPLVector3 direction; IPLint32 order; }` (`phonon.h:1799-1808`);
    "Need not be normalized", and a zero vector gives order 0.
  - Sum the encoded voices and decode once with `iplAmbisonicsDecodeEffect` (`binaural = IPL_TRUE`; params
    `{order, hrtf, orientation (IPLCoordinateSpace3), binaural}`, `phonon.h:2209-2223`).
  - Cost is fixed. Spatial precision is lower than per-source HRTF.
- **Recommendation:** use per-source `iplBinauralEffect` for the accessibility cue tones, where localization
  accuracy matters. For game voices, per-source binaural is affordable at this game's voice counts (section 14).
  Keep virtual surround or Ambisonics as a fallback if profiling says otherwise.

---

## 12. Threading rules

| Operation | Rule | Source |
|---|---|---|
| `iplContextCreate` | once per process, before anything else. It writes process globals (version, allocator) | disassembly `0x121a6986-0x121a699b` |
| `iplHRTFCreate` | **not thread-safe**, expensive, keep it off the audio thread | `phonon.h:1429-1432`, `hrtf.html:149-150` |
| `*EffectCreate` / `Release` | allocate and free; do it outside the real-time loop, or from a dedicated control path. Never Release an effect while another thread may be inside its Apply | refcount semantics |
| `*EffectApply` / `Reset` / `GetTail` on **one** effect | one thread at a time. They mutate the effect's internal history | effect is a stateful object (`getting-started.html`: "contains all the state that must persist from one audio frame to the next, for a single audio source") |
| Apply on **different** effects sharing one `IPLHRTF` | OK concurrently. The HRTF is read-only during Apply, and the wrapper takes a temporary shared_ptr reference (`lock inc [ctrl+4]` at `0x121b2cf5`), so there is only atomic contention | disassembly |
| Retain / Release | atomic (`lock inc` / `lock xadd`) | disassembly `0x121b236e`, `0x121b2510` |
| Params structs | plain memory read synchronously inside Apply. There is no "set parameter" API. Hand source and listener state from the game thread to the audio thread yourself, e.g. a double-buffered snapshot or seqlock read once per audio frame | `integration.html:122` ("you will need to implement a way of sending simulation results from the game engine's update thread ... to the audio mixer thread") |
| `iplCalculateRelativeDirection` / `DistanceAttenuationCalculate` / `AirAbsorptionCalculate` | pure functions of their arguments plus the context. Safe from any thread | disassembly (no writes to shared state) |
| Log callback | called synchronously on whatever thread is inside the API | n/a |

The guide's only general statement is "Steam Audio objects may be used from multiple threads. For this reason,
they are reference counted." (`guide.html:199`). Nothing in the docs promises that a *single* effect is safe to
use concurrently, and it is not.

**ACGC mapping:**
- Create context, HRTF and the effect pool on the thread that enables the option (game or main thread),
  *before* the producer thread starts using them, or under a flag the producer checks.
- Apply everything on the `AudioProducer` thread (`pc/src/pc_audio.c:34-60`), inside `pc_audio_process_frame()`.
- Game-side positions reach that thread through a lock-free snapshot.

---

## 13. Reference counting and lifetime

- Create returns an object with refcount 1. `iplXxxRetain(h)` returns `h` with +1. `iplXxxRelease(&h)`
  decrements and **sets `h = NULL`**: the Release wrappers take `IPLXxx*` and store 0, e.g.
  `_iplContextRelease@4` at `0x121b5bc0` and `_iplBinauralEffectRelease@4` at `0x121b5180` both do
  `if (p && *p) { (*p)->release(); *p = 0; }`, so a NULL pointer or NULL handle is a safe no-op. Objects are destroyed at zero
  (`guide.html:199`).
- Effects hold a reference to the HRTF given at creation. The HRTF holds the context, through
  `shared_ptr<Context>` copies seen in the CHRTF and CBinauralEffect constructors. Release order does not matter
  for correctness: effects first, then HRTF, then context.
- **Unloading:** release all objects first. Keeping the DLL mapped until process exit is the safest choice;
  `FreeLibrary` is optional. The DLL has static CRT state and IPP dispatch state.
- `iplAudioBufferFree(ctx, &buf)` only for buffers from `iplAudioBufferAllocate`.

---

## 14. Error codes and return values

`phonon.h:79-85` (verbatim):
```c
typedef enum {
    IPL_STATUS_SUCCESS,         /**< The operation completed successfully. */
    IPL_STATUS_FAILURE,         /**< An unspecified error occurred. */
    IPL_STATUS_OUTOFMEMORY,     /**< The system ran out of memory. */
    IPL_STATUS_INITIALIZATION   /**< An error occurred while initializing an external dependency. */
} IPLerror;
```
Observed mappings:

| Situation | Result |
|---|---|
| NULL context or NULL out-pointer passed to any Create | 1 FAILURE (the output handle is not written) |
| `samplingRate <= 0` or `frameSize <= 0` | 1 FAILURE |
| `iplContextCreate` version major != 4 or minor > 8 | 1 FAILURE |
| SOFA type with no file and no data, or with data but size 0 | 1 FAILURE |
| **Default HRTF at an unsupported rate (e.g. 32000)** | **3 INITIALIZATION** |
| SOFA load failure (`"Unable to load SOFA file: %s. [%d]"`) | 3 INITIALIZATION |
| allocation failure | 2 OUTOFMEMORY (`push 0x2; call` exception) |

Apply functions return `IPLAudioEffectState` (0 = TAILREMAINING, 1 = TAILCOMPLETE). A NULL effect returns 1.
The panning and Ambisonics encode effects always return TAILCOMPLETE (`phonon.h:1524, 1851`).

---

## 15. CPU cost per source

No runtime measurement was taken (the DLL was not executed). Estimate from the algorithm:
- Per frame and per source, nearest interpolation costs one forward real FFT of the input block, a
  complex multiply per ear with the HRTF spectrum, inverse FFT(s) and overlap-add, using Intel IPP (the
  `IPPCODE` section has a CPU dispatcher).
- The 48 kHz HRIR is 218 taps. At frameSize 840 or 1024 the FFT block is about 2048 points.
- That is roughly 10 to 25 µs per source per frame on a modern x86 core, about 0.05 to 0.12% of one core per
  source at a 17.5 ms frame.
- Bilinear and frames where the direction changes can cost 2 to 3 times that. The direct effect adds a small
  amount (gain plus 3 biquads).
- Even 32 to 64 simultaneous voices should stay in the low single-digit percent of one core.

jaudio has `AUDIO_NOTE_MAX 128` (`include/jaudio_NES/audiocommon.h:22`), but far fewer voices sound at once.

**Measure it:** `scratchpad/abitest/phonon_smoke.c` (compiled, warning-free, **not run**) does the following:
1. Loads phonon.dll with decorated names.
2. Creates a context and tries `iplHRTFCreate` at 32000, 24000, 44100 and 48000 Hz (expected: 32000 gives 3,
   the others 0).
3. Prints `iplCalculateRelativeDirection` for +x, ahead, up and coincident sources (expected (1,0,0), (0,0,-1),
   (0,1,0), (0,1,0)).
4. Prints distance and air values at several distances.
5. Benchmarks N sources (default 32) of direct plus binaural at 48k/840 nearest, 48k/840 bilinear, 48k/1024,
   48k/120 and 24k/420, printing µs per source per frame and % of a core.

Build and run:
```
export PATH=/c/msys64/mingw32/bin:$PATH
cd <scratchpad>/abitest
gcc -O2 -std=c99 -Wall -I/c/Users/<user>/deps-download/steamaudio/steamaudio/include -o phonon_smoke.exe phonon_smoke.c
cp /c/Users/<user>/deps-download/steamaudio/steamaudio/lib/windows-x86/phonon.dll . && ./phonon_smoke.exe 32 500
```

---

## 16. Integration notes specific to ACGC

### 16.1 Current audio facts (repo, read only)
- Output is 32000 Hz s16 stereo. `#define PC_AUDIO_SAMPLE_RATE 32000` (`pc/src/pc_audio.c:15`). The SDL device
  is opened at 32000 with `allowed_changes = 0` (`pc/src/pc_audio.c:100-108`), so SDL converts to the device
  rate internally.
- An SPSC ring of s16 is filled by `AIInitDMA(addr, size)` on the producer thread
  (`pc/src/pc_audio.c:117-145`), with master volume applied there.
- Per jaudio vframe: `JAC_FRAMESAMPLES = 560`, `DAC_SIZE = 1120` (`src/static/jaudio_NES/internal/rate.c:3-7`,
  `JAC_DAC_RATE 32028.5f`, `JAC_SUBFRAMES 7`). `MixDsp(DAC_SIZE / 2)` produces 560 interleaved stereo frames
  (`src/static/jaudio_NES/internal/aictrl.c:235`), pushed by `AIInitDMA((u32)use_rsp_madep, DAC_SIZE * 2)`
  (`aictrl.c:285`). So one audio frame is 560 samples, about 17.5 ms; the 7 subframes are 80 samples each.
- `pc/CMakeLists.txt:470-490` already copies `lib/steamaudio/phonon.dll` and `THIRDPARTY-STEAMAUDIO.md` to `bin/`
  when present (working-tree state), next to the prism.dll handling. This matches the LoadLibrary-on-demand
  design.

### 16.2 Choosing the processing rate (the 32 kHz problem)

| Option | How | Pros | Cons |
|---|---|---|---|
| **A. 48 kHz (recommended)** | Upsample each spatialized voice's mono 560@32k to 840@48k (exact 3:2). Steam Audio at `{48000, 840}`. Downsample the stereo binaural bus 840@48k back to 560@32k (2:3) and sum it into the existing 32k output, or move the whole output to 48k. Synthesize cue tones directly at 48k. | Built-in HRTF with full 218-tap 48k HRIRs, no extra files, best quality | Per-voice resampler (cheap linear or polyphase); voice content is band-limited to <16 kHz anyway |
| B. 24 kHz | Downsample voices 4:3 (560@32k -> 420@24k), Steam Audio at `{24000, 420}`, upsample the stereo bus 3:4 back to 560@32k | Cheapest convolution (109 taps) | HRTF band-limited to 12 kHz: weaker elevation and front/back cues, which hurts accessibility localization |
| C. 32 kHz native with SOFA | `IPL_HRTFTYPE_SOFA` plus a user-supplied or bundled `.sofa`; libmysofa resamples to 32000. Steam Audio at `{32000, 560}` | No resampling in our code, frame equals the jaudio frame | Need a redistributable SOFA (license), SOFA restrictions (section 6.2), load time |
| D. Render voices at 48k in rspsim | Change the per-voice resample ratio for spatialized voices so rspsim outputs 48k directly | No extra resampler stage | Invasive DSP change |

Whichever option is chosen, the HRTF and all effects share one `IPLAudioSettings`.

Frame size: 840 at 48k (one vframe) is the natural choice. 120 at 48k (one subframe) cuts latency at higher
per-sample overhead. The ring buffer already holds about 70 ms (`pc/src/pc_audio.c:21-23`), so 17.5 ms frames
are fine.

### 16.3 Signal-flow requirements
Binaural rendering needs per-voice **mono, pre-pan** audio plus a per-voice direction. Today rspsim pans and mixes
every voice into one stereo buffer. The HRTF mode has to:
1. tap each voice that should be spatialized before its L/R pan and mix;
2. apply the optional direct effect, then binaural;
3. sum the results into a separate stereo bus;
4. add that bus to the non-spatialized mix (music, UI).

Avoid double attenuation: if the voice volume already includes jaudio's distance falloff, use the direct effect
only for air EQ (or not at all), and set `distanceAttenuation` = 1 or leave the flag clear. Avoid double panning:
feed the binaural input from the voice *before* jaudio's stereo pan gains. Give each voice slot one
`IPLBinauralEffect` (and `IPLDirectEffect`) from a pool sized to the maximum concurrent spatial voices, and call
`Reset` when a slot gets a new note.

### 16.4 Accessibility cue tones
- One `IPLBinauralEffect` per concurrently audible cue. Synthesize directly at the processing rate (48k).
- Use `IPL_HRTFINTERPOLATION_BILINEAR` for cues that move or need precise direction.
- HRTF localization of pure sine tones is poor (general psychoacoustics, not a Steam Audio property). Use
  harmonically rich or noise-modulated cues with energy above 4 to 5 kHz for elevation and front/back cues.
- For cues that should be centered or head-locked, use `spatialBlend = 0` rather than a zero direction (section 10).

### 16.5 Optional-feature lifecycle (off by default)
1. If the settings.ini toggle is on: `LoadLibraryA("phonon.dll")`. If missing, log and fall back to the normal
   stereo path, following the `pc_access_speech.c` style.
2. Resolve all `_name@N` symbols. If any is missing, fall back.
3. `iplContextCreate`. On non-zero, fall back.
4. `iplHRTFCreate({48000, 840}, DEFAULT, volume = 1)`. On non-zero, fall back.
5. Create the effect pool, then publish a "ready" flag (atomic) to the producer thread.
6. Disabling at runtime: clear the flag, wait one producer frame (or join), then release the effects, the HRTF
   and the context. Keep the DLL loaded.

---

## 17. Doc errata and pitfalls found

1. `getting-started.html:326`: the walkthrough calls `iplBinauralEffectApply(effect, &effectParams, inBuffer, outBuffer)`,
   passing buffers by value. The API takes `IPLAudioBuffer*`; the full listing at `:439` correctly uses `&inBuffer, &outBuffer`.
2. `guide.html:463/487` use `IPL_DIRECTEFFECTFLAGS_DISTANCEATTENUATION` / `IPL_DIRECTEFFECTFLAGS_AIRABSORPTION`,
   which do not exist. The real names are `IPL_DIRECTEFFECTFLAGS_APPLYDISTANCEATTENUATION` /
   `IPL_DIRECTEFFECTFLAGS_APPLYAIRABSORPTION` (`phonon.h:2315,2318`). The guide's `iplBinauralEffectApply(effect, &params, inBuffer, outBuffer)`
   (`guide.html:333`) has the same by-value problem.
3. `guide.html:478/504`: `iplDistanceAttenuationCalculate(..., distanceAttenuationModel)` and
   `iplAirAbsorptionCalculate(..., airAbsorptionModel, ...)` pass the model by value. The real signatures take
   `IPLDistanceAttenuationModel*` / `IPLAirAbsorptionModel*` (`phonon.h:4306,4316`). The same applies to
   `iplDirectivityCalculate`.
4. Doc callback typedefs (`context.html`, `types.html`) omit `IPLCALL`. The real ones are `__stdcall` (section 3.7).
5. The docs never mention that the default HRTF only supports 24/44.1/48 kHz. Section 6.2 has the evidence.
6. The `IPL_HRTFTYPE_DEFAULT` sample in the guide (`guide.html:276`, "Loading an HRTF") never sets `volume`.
   With `IPLHRTFSettings hrtfSettings{}` zero-init and API version 4.8, volume 0 becomes -90 dB. The
   getting-started walkthrough (`getting-started.html:227`) zero-inits and sets `volume = 1.0f`; copy that one.
   The getting-started *full listing* (`getting-started.html:406`) declares `IPLHRTFSettings hrtfSettings;`
   **uninitialized** and sets only `type` and `volume`, which leaves `normType` as stack garbage (read for
   version >= 4.3). Always `memset` the struct to 0 first.

---

## 18. Not verified (needs one run of the smoke test)

- Actual µs per source (section 15 is an estimate).
- That `iplHRTFCreate` at 32000 returns exactly 3, and at 48000 returns 0 (strongly implied by the disassembly
  and the embedded table).
- The zero-distance direction (0,1,0) from `iplCalculateRelativeDirection`, taken from the static `.data`
  initializer. A static constructor could theoretically change it.
- Internal FFT sizing for non-power-of-two frame sizes (840, 120). The API accepts them; quality and cost are
  unmeasured.
- Whether the steady-state Apply path allocates. No allocation was seen in the API wrapper's normal path, but an
  HRTF switch does re-initialize.
