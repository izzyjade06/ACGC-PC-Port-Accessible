/* pc_hrtf.c - Optional Steam Audio HRTF for game audio and accessibility cues.
 *
 * phonon.dll / libphonon.so (32-bit Steam Audio 4.8.1) is loaded with
 * SDL_LoadObject only when the option is enabled. The Windows x86 exports are
 * __stdcall and decorated ("_iplContextCreate@8"), so every function pointer
 * is IPLCALL and looked up by its decorated name first (Linux exports plain
 * cdecl names). The built-in HRTF only supports 24/44.1/48 kHz
 * (verified: 32 kHz fails with IPL_STATUS_INITIALIZATION).
 *
 * Game path: the jaudio_NES mixer runs 4 updates of 200 samples per audio
 * frame at a nominal 48 kHz (resampled to 32 kHz by the final INTERLEAVE).
 * For voices whose (group, subtrack) has a positional direction, driver.c
 * emits a PC-only TAP Acmd that copies the mono pre-pan signal (with the
 * voice's gain ramp) and routes the dry L/R to a scratch sink while keeping
 * the reverb send. A MIX Acmd before INTERLEAVE renders the taps with one
 * binaural effect per voice (48000 Hz, 200-sample frames) and adds them into
 * the dry mix; the non-positional dry mix can go through two virtual front
 * speakers at +-30 degrees. Records are double-buffered like pc_task_buf
 * because Acmds execute one Neos_Update after they were built.
 *
 * Directions come from the game thread as a port command per subtrack
 * (listener = player, facing the camera direction: north = ahead).
 *
 * Cue path: pc_access_audio.c renders its voices in 256-sample blocks at
 * 44.1 kHz through a separate IPLHRTF and one effect per cue voice.
 *
 * With hrtf=0 nothing here runs: no library load, no extra Acmds, no port
 * commands. Builds without phonon.h compile a stub that always reports 3D
 * audio as unavailable.
 */
#include "pc_platform.h"
#include "pc_settings.h"
#include "pc_access_internal.h"
#include "pc_hrtf.h"

#include <stdarg.h>

#if defined(__has_include)
#if __has_include("phonon.h")
#include "phonon.h"
#define PC_HRTF_PHONON 1
#endif
#endif
#ifndef PC_HRTF_PHONON
#define PC_HRTF_PHONON 0
#endif

#define HRTF_GAME_RATE     48000   /* jaudio internal rate (nominal; effective 45714) */
#define HRTF_GAME_FRAME    200     /* AG.audio_params.num_samples_per_update */
#define HRTF_MAX_CH        24      /* AG.num_channels */
#define HRTF_MAX_UPD       8       /* updates_per_frame is 4; headroom */
#define HRTF_GROUPS        5       /* AUDIO_GROUP_MAX */
#define HRTF_SUBTRACKS     16      /* AUDIO_SUBTRACK_NUM */
#define HRTF_STALE_FRAMES  30u     /* audio frames (~0.5 s) a direction stays valid without refresh */
#define HRTF_PORT_OPCODE   0x30    /* AUDIOCMD_OP_SUB_PC_SET_HRTF (audiocommon.h) */

/* Level matching, measured with phonon.dll 4.8.1 (default HRTF, RMS
 * normalization, unit-RMS noise): per-ear gain 0.75/0.95 ahead, 1.45/0.20 at
 * 90 degrees, 0.65/0.59 behind, 1.27/0.42 at 30 degrees (48 kHz; 44.1 kHz is
 * ~5% lower); spatialBlend 0 copies the input to both ears (1.0). The game's
 * centre pan is 0.70 per ear, so voices and the virtual speakers get 0.75:
 * a centred voice then stays within ~1 dB of the plain stereo level (checked
 * end to end through pc_hrtf_rsp_tap/rsp_mix). */
#define HRTF_TAP_GAIN      0.75f
#define HRTF_VSPK_GAIN     0.75f
#define HRTF_VSPK_AZ_DEG   30.0f
#define HRTF_CUE_GAIN      0.8f    /* cue stereo pan centre is 0.707 per ear */

/* Listener model (game units; one tile = 40). */
#define HRTF_EAR_HEIGHT    30.0f   /* listener above the player's feet */
#define HRTF_NEAR          6.0f    /* closer than this: not localized (own footsteps, tools) */
#define HRTF_NEAR_RAMP     30.0f   /* fully spatialized beyond HRTF_NEAR + this */

/* Port command sender (sub_sys.c); NA_MAKE_COMMAND packs op/arg0/arg1/arg2. */
extern void Nap_SetS32(u32 cmd, s32 param);

/* ------------------------------------------------------------------------- */
/* Shared state                                                              */
/* ------------------------------------------------------------------------- */

static int s_ready = 0;                      /* every Steam Audio object created (written before s_req) */
static SDL_atomic_t s_req;                   /* HRTF requested on (latched by the audio threads) */
static SDL_atomic_t s_cue_busy;              /* cue thread inside a render block */
static char s_status[160] = "3D audio is off";

enum { FX_GAME = 0, FX_VSPK, FX_CUE };       /* binaural effect banks */

static void set_status(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void set_status(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_status, sizeof(s_status), fmt, ap);
    va_end(ap);
}

/* Keep denormals cheap inside Steam Audio without touching the engine's own
 * FPU state: FTZ/DAZ only around a batch of Steam Audio calls. */
static unsigned int mxcsr_enter(void) {
#if defined(__i386__) || defined(__x86_64__)
    unsigned int old = 0, csr;
    __asm__ __volatile__("stmxcsr %0" : "=m"(old));
    csr = old | 0x8040u;
    __asm__ __volatile__("ldmxcsr %0" : : "m"(csr));
    return old;
#else
    return 0;
#endif
}

static void mxcsr_leave(unsigned int old) {
#if defined(__i386__) || defined(__x86_64__)
    __asm__ __volatile__("ldmxcsr %0" : : "m"(old));
#else
    (void)old;
#endif
}

#if PC_HRTF_PHONON
#ifndef _WIN32
#include <setjmp.h>
#include <signal.h>
#include <sys/stat.h>
#endif

/* ------------------------------------------------------------------------- */
/* Steam Audio runtime (phonon.dll / libphonon.so)                           */
/* ------------------------------------------------------------------------- */

typedef IPLerror (IPLCALL* PFN_iplContextCreate)(IPLContextSettings*, IPLContext*);
typedef void (IPLCALL* PFN_iplContextRelease)(IPLContext*);
typedef IPLerror (IPLCALL* PFN_iplHRTFCreate)(IPLContext, IPLAudioSettings*, IPLHRTFSettings*, IPLHRTF*);
typedef void (IPLCALL* PFN_iplHRTFRelease)(IPLHRTF*);
typedef IPLerror (IPLCALL* PFN_iplBinauralEffectCreate)(IPLContext, IPLAudioSettings*, IPLBinauralEffectSettings*,
                                                        IPLBinauralEffect*);
typedef void (IPLCALL* PFN_iplBinauralEffectRelease)(IPLBinauralEffect*);
typedef void (IPLCALL* PFN_iplBinauralEffectReset)(IPLBinauralEffect);
typedef IPLAudioEffectState (IPLCALL* PFN_iplBinauralEffectApply)(IPLBinauralEffect, IPLBinauralEffectParams*,
                                                                  IPLAudioBuffer*, IPLAudioBuffer*);

/* name, bytes of declared arguments (the @N of the stdcall decoration) */
#define PHONON_FUNCS(X)                                                        \
    X(iplContextCreate, 8) X(iplContextRelease, 4) X(iplHRTFCreate, 16)        \
    X(iplHRTFRelease, 4) X(iplBinauralEffectCreate, 16)                        \
    X(iplBinauralEffectRelease, 4) X(iplBinauralEffectReset, 4)                \
    X(iplBinauralEffectApply, 16)

#define X_DECL(n, b) static PFN_##n p_##n;
PHONON_FUNCS(X_DECL)
#undef X_DECL

static void* s_lib = NULL;
static int s_syms_ok = 0;
static int s_broken = 0;                    /* Steam Audio crashed once: never call it again */
static IPLContext s_ctx = NULL;
static IPLHRTF s_hrtf_game = NULL;          /* 48000 Hz / 200 */
static IPLHRTF s_hrtf_cue = NULL;           /* 44100 Hz / 256 */
static IPLBinauralEffect s_fx_game[HRTF_MAX_CH];
static IPLBinauralEffect s_fx_vspk[2];
static IPLBinauralEffect s_fx_cue[PC_HRTF_CUE_VOICES];

typedef void (*GenericFn)(void);

/* Windows x86 exports are "_name@N"; fall back to the plain name (Linux, or a
 * .def build). */
static GenericFn phonon_sym(const char* name, int arg_bytes) {
    char dec[96];
    GenericFn p;

    snprintf(dec, sizeof(dec), "_%s@%d", name, arg_bytes);
    p = (GenericFn)SDL_LoadFunction(s_lib, dec);
    if (!p) {
        p = (GenericFn)SDL_LoadFunction(s_lib, name);
    }
    return p;
}

/* Releases effects and HRTFs (not the context). Release(NULL handle) is a no-op. */
static void release_objects(void) {
    int i;

    if (!s_syms_ok) {
        return;
    }
    for (i = 0; i < HRTF_MAX_CH; i++) {
        p_iplBinauralEffectRelease(&s_fx_game[i]);
    }
    for (i = 0; i < 2; i++) {
        p_iplBinauralEffectRelease(&s_fx_vspk[i]);
    }
    for (i = 0; i < PC_HRTF_CUE_VOICES; i++) {
        p_iplBinauralEffectRelease(&s_fx_cue[i]);
    }
    p_iplHRTFRelease(&s_hrtf_game);
    p_iplHRTFRelease(&s_hrtf_cue);
}

static int create_hrtf(int rate, int frame, IPLHRTF* out) {
    IPLAudioSettings as;
    IPLHRTFSettings hs;
    IPLerror e;

    memset(&as, 0, sizeof(as));
    as.samplingRate = rate;
    as.frameSize = frame;
    memset(&hs, 0, sizeof(hs));
    hs.type = IPL_HRTFTYPE_DEFAULT;
    hs.volume = 1.0f; /* 0 would be -90 dB */
    hs.normType = IPL_HRTFNORMTYPE_RMS;
    e = p_iplHRTFCreate(s_ctx, &as, &hs, out);
    if (e != IPL_STATUS_SUCCESS || !*out) {
        *out = NULL;
        set_status("Steam Audio could not create the HRTF at %d Hz, error %d", rate, (int)e);
        return 0;
    }
    return 1;
}

static int create_effects(int rate, int frame, IPLHRTF hrtf, IPLBinauralEffect* fx, int count) {
    IPLAudioSettings as;
    IPLBinauralEffectSettings bs;
    IPLerror e;
    int i;

    memset(&as, 0, sizeof(as));
    as.samplingRate = rate;
    as.frameSize = frame;
    for (i = 0; i < count; i++) {
        memset(&bs, 0, sizeof(bs));
        bs.hrtf = hrtf; /* must be non-NULL: Steam Audio dereferences it */
        e = p_iplBinauralEffectCreate(s_ctx, &as, &bs, &fx[i]);
        if (e != IPL_STATUS_SUCCESS || !fx[i]) {
            fx[i] = NULL;
            set_status("Steam Audio could not create a binaural effect, error %d", (int)e);
            return 0;
        }
    }
    return 1;
}

/* Context, HRTFs and effects; releases what it made on failure. */
static int create_objects(void) {
    IPLContextSettings cs;
    IPLerror e;

    if (!s_ctx) {
        memset(&cs, 0, sizeof(cs));
        cs.version = STEAMAUDIO_VERSION;
        cs.simdLevel = IPL_SIMDLEVEL_AVX2; /* AVX-512 can throttle clocks */
        cs.flags = (IPLContextFlags)0;
        e = p_iplContextCreate(&cs, &s_ctx);
        if (e != IPL_STATUS_SUCCESS || !s_ctx) {
            s_ctx = NULL;
            set_status("Steam Audio failed to start, error %d", (int)e);
            return 0;
        }
    }
    if (!create_hrtf(HRTF_GAME_RATE, HRTF_GAME_FRAME, &s_hrtf_game) ||
        !create_hrtf(PC_HRTF_CUE_RATE, PC_HRTF_CUE_FRAME, &s_hrtf_cue) ||
        !create_effects(HRTF_GAME_RATE, HRTF_GAME_FRAME, s_hrtf_game, s_fx_game, HRTF_MAX_CH) ||
        !create_effects(HRTF_GAME_RATE, HRTF_GAME_FRAME, s_hrtf_game, s_fx_vspk, 2) ||
        !create_effects(PC_HRTF_CUE_RATE, PC_HRTF_CUE_FRAME, s_hrtf_cue, s_fx_cue, PC_HRTF_CUE_VOICES)) {
        release_objects();
        return 0;
    }
    return 1;
}

#ifndef _WIN32
/* Valve's prebuilt 32-bit Linux Steam Audio (4.6.1 to 4.8.1 checked) runs
 * AVX-512 code while creating the HRTF even on processors without AVX-512,
 * and the game would die with SIGILL (pc/tools/fetch_steamaudio.sh builds one
 * for any SSE2 processor instead). Creation and one silent render per effect bank
 * run under a SIGILL guard on this thread; once it fires, Steam Audio is
 * never called again (its half-built objects are leaked). */
static sigjmp_buf s_ill_jmp;
static SDL_threadID s_ill_thread;

static void warm_up(void);

static void on_sigill(int sig) {
    if (SDL_ThreadID() == s_ill_thread) {
        siglongjmp(s_ill_jmp, 1);
    }
    signal(sig, SIG_DFL); /* another thread: crash as before */
}

static int create_objects_guarded(void) {
    struct sigaction sa, old_sa;
    int ok;

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sigill;
    sigemptyset(&sa.sa_mask);
    s_ill_thread = SDL_ThreadID();
    sigaction(SIGILL, &sa, &old_sa);
    if (sigsetjmp(s_ill_jmp, 1) == 0) {
        ok = create_objects();
        if (ok) {
            warm_up();
        }
    } else {
        ok = 0;
        s_broken = 1;
        set_status("Steam Audio's Linux library does not run on this processor");
    }
    sigaction(SIGILL, &old_sa, NULL);
    return ok;
}

/* 1 when the file is in the executable's folder (pca_load_library tries it
 * there first). */
static int lib_next_to_game(const char* file) {
    char path[1024];
    struct stat st;
    char* base = SDL_GetBasePath();

    if (!base) {
        return 0;
    }
    snprintf(path, sizeof(path), "%s%s", base, file);
    SDL_free(base);
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}
#endif

/* Loads Steam Audio and creates every object, once. Calling thread only. */
static int create_resources(void) {
    Uint32 t0;

    if (s_ready) {
        return 1;
    }
    if (s_broken) {
        return 0; /* s_status still says why */
    }
    t0 = SDL_GetTicks();
    if (!s_lib) {
        s_lib = pca_load_library(PC_HRTF_LIB_NAME);
        if (!s_lib) {
            printf("[HRTF] %s\n", SDL_GetError());
#ifndef _WIN32
            if (lib_next_to_game(PC_HRTF_LIB_NAME)) {
                /* the dynamic loader rejected it: say so, not "not found" */
                set_status(PC_HRTF_LIB_NAME " is next to the game but could not be loaded%s",
                           strstr(SDL_GetError(), "ELFCLASS64")
                               ? ": it is the 64-bit version, the game needs the 32-bit one"
                               : "");
                return 0;
            }
#endif
            set_status(PC_HRTF_LIB_NAME " was not found next to the game");
            return 0;
        }
    }
    if (!s_syms_ok) {
        const char* missing = NULL;
#define X_LOAD(n, b)                                    \
        if (!(p_##n = (PFN_##n)phonon_sym(#n, b))) {    \
            if (!missing) missing = #n;                 \
        }
        PHONON_FUNCS(X_LOAD)
#undef X_LOAD
        if (missing) {
            set_status(PC_HRTF_LIB_NAME " does not export %s", missing);
            return 0;
        }
        s_syms_ok = 1;
    }
#ifdef _WIN32
    if (!create_objects()) {
#else
    if (!create_objects_guarded()) {
#endif
        return 0;
    }
    s_ready = 1;
    s_status[0] = '\0';
    printf("[HRTF] Steam Audio ready (%u ms)\n", (unsigned)(SDL_GetTicks() - t0));
    return 1;
}

static void destroy_resources(void) {
    if (s_broken) {
        return; /* never call into Steam Audio again */
    }
    release_objects();
    if (s_syms_ok && s_ctx) {
        p_iplContextRelease(&s_ctx);
    }
    /* Steam Audio stays mapped until exit (static CRT / IPP dispatch state). */
}

static IPLBinauralEffect fx_get(int bank, int index) {
    switch (bank) {
        case FX_GAME:
            return (index >= 0 && index < HRTF_MAX_CH) ? s_fx_game[index] : NULL;
        case FX_VSPK:
            return (index >= 0 && index < 2) ? s_fx_vspk[index] : NULL;
        case FX_CUE:
            return (index >= 0 && index < PC_HRTF_CUE_VOICES) ? s_fx_cue[index] : NULL;
        default:
            return NULL;
    }
}

static void fx_reset(int bank, int index) {
    IPLBinauralEffect fx = fx_get(bank, index);
    if (fx) {
        p_iplBinauralEffectReset(fx);
    }
}

/* Renders one block of mono `in` binaurally into out_l/out_r (overwritten).
 * frames must be the bank's frame size; dir is a unit vector in listener
 * space (+x right, +y up, -z ahead). */
static void fx_apply(int bank, int index, float* in, float* out_l, float* out_r, int frames, const float dir[3],
                     float blend, int bilinear) {
    IPLBinauralEffect fx = fx_get(bank, index);
    IPLHRTF hrtf = bank == FX_CUE ? s_hrtf_cue : s_hrtf_game;
    int want = bank == FX_CUE ? PC_HRTF_CUE_FRAME : HRTF_GAME_FRAME;
    float* in_ch[1];
    float* out_ch[2];
    IPLAudioBuffer ib, ob;
    IPLBinauralEffectParams bp;

    if (!fx || !hrtf || frames != want) {
        memset(out_l, 0, sizeof(float) * (size_t)frames);
        memset(out_r, 0, sizeof(float) * (size_t)frames);
        return;
    }
    in_ch[0] = in;
    out_ch[0] = out_l;
    out_ch[1] = out_r;
    ib.numChannels = 1;
    ib.numSamples = frames;
    ib.data = in_ch;
    ob.numChannels = 2;
    ob.numSamples = frames;
    ob.data = out_ch;
    memset(&bp, 0, sizeof(bp));
    bp.direction.x = dir[0];
    bp.direction.y = dir[1];
    bp.direction.z = dir[2];
    bp.interpolation = bilinear ? IPL_HRTFINTERPOLATION_BILINEAR : IPL_HRTFINTERPOLATION_NEAREST;
    bp.spatialBlend = blend;
    bp.hrtf = hrtf; /* never NULL: Apply dereferences it */
    bp.peakDelays = NULL;
    p_iplBinauralEffectApply(fx, &bp, &ib, &ob);
}

#ifndef _WIN32
/* One silent block through each effect bank, so a processor problem in the
 * render kernels shows up under the guard instead of on an audio thread. */
static void warm_up(void) {
    static const float ahead[3] = { 0.0f, 0.0f, -1.0f };
    float in[PC_HRTF_CUE_FRAME], out_l[PC_HRTF_CUE_FRAME], out_r[PC_HRTF_CUE_FRAME];

    memset(in, 0, sizeof(in));
    fx_apply(FX_GAME, 0, in, out_l, out_r, HRTF_GAME_FRAME, ahead, 1.0f, 1);
    fx_apply(FX_GAME, 0, in, out_l, out_r, HRTF_GAME_FRAME, ahead, 1.0f, 0);
    fx_apply(FX_VSPK, 0, in, out_l, out_r, HRTF_GAME_FRAME, ahead, 1.0f, 1);
    fx_apply(FX_CUE, 0, in, out_l, out_r, PC_HRTF_CUE_FRAME, ahead, 1.0f, 1);
    fx_reset(FX_GAME, 0);
    fx_reset(FX_VSPK, 0);
    fx_reset(FX_CUE, 0);
}
#endif

#else /* !PC_HRTF_PHONON */

static int create_resources(void) {
    set_status("this build has no Steam Audio support");
    return 0;
}

static void destroy_resources(void) {
}

static void fx_reset(int bank, int index) {
    (void)bank;
    (void)index;
}

static void fx_apply(int bank, int index, float* in, float* out_l, float* out_r, int frames, const float dir[3],
                     float blend, int bilinear) {
    (void)bank;
    (void)index;
    (void)in;
    (void)dir;
    (void)blend;
    (void)bilinear;
    memset(out_l, 0, sizeof(float) * (size_t)frames);
    memset(out_r, 0, sizeof(float) * (size_t)frames);
}

#endif /* PC_HRTF_PHONON */

/* ------------------------------------------------------------------------- */
/* Lifetime and toggle (game thread)                                         */
/* ------------------------------------------------------------------------- */

void pc_hrtf_init(void) {
    /* s_cue_busy is not reset here: the cue device (pc_access_init) may
     * already be inside pc_hrtf_cue_lock, and a reset would unbalance it. */
    SDL_AtomicSet(&s_req, 0);
    if (!g_pc_settings.hrtf) {
        return;
    }
    if (pc_hrtf_set_enabled(1)) {
        printf("[HRTF] Steam Audio binaural audio enabled\n");
    } else {
        printf("[HRTF] unavailable: %s\n", s_status);
        pc_access_speakf(0, "3D audio unavailable: %s", s_status);
        /* stay in stereo but keep the saved preference (hrtf=1), so a
         * temporarily missing Steam Audio doesn't overwrite settings.ini; F8 or
         * the settings menu retry and report the reason */
    }
}

void pc_hrtf_shutdown(void) {
    int i;

    SDL_AtomicSet(&s_req, 0);
    /* the cue thread checks s_req after marking itself busy */
    for (i = 0; i < 500 && SDL_AtomicGet(&s_cue_busy) > 0; i++) {
        SDL_Delay(1);
    }
    s_ready = 0;
    destroy_resources();
}

/* Objects are created once on the calling thread and kept until shutdown;
 * the audio threads pick up s_req at their next block (Neos_Update latch). */
int pc_hrtf_set_enabled(int on) {
    if (!on) {
        SDL_AtomicSet(&s_req, 0);
        pca_log("HRTF off");
        return 0;
    }
    if (!create_resources()) {
        SDL_AtomicSet(&s_req, 0);
        pca_log("HRTF unavailable: %s", s_status);
        return 0;
    }
    SDL_AtomicSet(&s_req, 1);
    pca_log("HRTF on");
    return 1;
}

int pc_hrtf_active(void) {
    return SDL_AtomicGet(&s_req) && s_ready;
}

int pc_hrtf_available(void) {
    return s_ready;
}

const char* pc_hrtf_status_text(void) {
    if (s_status[0]) {
        return s_status;
    }
    return pc_hrtf_active() ? "3D audio is on" : "3D audio is off";
}

/* ------------------------------------------------------------------------- */
/* Game thread: listener, positional sources, port commands                  */
/* ------------------------------------------------------------------------- */

static struct {
    int valid;
    float pos[3];     /* listener (player's head, or the mic) */
    float right[3];   /* camera right, horizontal */
    float ahead[3];   /* camera forward, horizontal (north by default) */
} s_lis;

static struct {
    int valid;
    unsigned short angle;
    float pos[3];
} s_arm;

static PcHrtfSrc s_cur;

int pc_hrtf_game_enabled(void) {
    return SDL_AtomicGet(&s_req) && s_ready;
}

void pc_hrtf_game_listener(const float mic[3], const float* player, short cam_yaw) {
    float yaw = (float)cam_yaw * (2.0f * PC_PIf / 65536.0f);

    if (!mic) {
        return;
    }
    /* AC yaw: 0 = +z (south), 0x4000 = +x (east), 0x8000 = -z (north) */
    s_lis.ahead[0] = sinf(yaw);
    s_lis.ahead[1] = 0.0f;
    s_lis.ahead[2] = cosf(yaw);
    s_lis.right[0] = -s_lis.ahead[2];
    s_lis.right[1] = 0.0f;
    s_lis.right[2] = s_lis.ahead[0];
    if (player) {
        s_lis.pos[0] = player[0];
        s_lis.pos[1] = player[1] + HRTF_EAR_HEIGHT;
        s_lis.pos[2] = player[2];
    } else {
        s_lis.pos[0] = mic[0];
        s_lis.pos[1] = mic[1];
        s_lis.pos[2] = mic[2];
    }
    s_lis.valid = 1;
}

void pc_hrtf_game_arm(const float pos[3], unsigned short angle) {
    if (!pos) {
        return;
    }
    s_arm.valid = 1;
    s_arm.angle = angle;
    s_arm.pos[0] = pos[0];
    s_arm.pos[1] = pos[1];
    s_arm.pos[2] = pos[2];
}

void pc_hrtf_game_note_angle(unsigned short angle) {
    memset(&s_cur, 0, sizeof(s_cur));
    if (!pc_hrtf_game_enabled()) {
        return;
    }
    s_cur.valid = 1;
    s_cur.angle = angle;
    /* same angle as the last sAdo_* mic calculation: that call's world position */
    if (s_arm.valid && s_arm.angle == angle) {
        s_cur.has_pos = 1;
        s_cur.pos[0] = s_arm.pos[0];
        s_cur.pos[1] = s_arm.pos[1];
        s_cur.pos[2] = s_arm.pos[2];
    }
}

void pc_hrtf_game_take(PcHrtfSrc* out) {
    if (out) {
        *out = s_cur;
    }
    memset(&s_cur, 0, sizeof(s_cur));
}

void pc_hrtf_game_frame(void) {
    s_arm.valid = 0;
    memset(&s_cur, 0, sizeof(s_cur));
}

/* Listener-relative direction of a source, packed for the port command. */
static unsigned int pack_direction(const PcHrtfSrc* src, float blend_scale) {
    static const float def_right[3] = { 1.0f, 0.0f, 0.0f };
    static const float def_ahead[3] = { 0.0f, 0.0f, -1.0f };
    const float* right = s_lis.valid ? s_lis.right : def_right;
    const float* ahead = s_lis.valid ? s_lis.ahead : def_ahead;
    float rel[3], lx, ly, lz, len, blend, az, el;
    int azi, eli, bi;

    if (src->has_pos && s_lis.valid) {
        float hd;
        rel[0] = src->pos[0] - s_lis.pos[0];
        rel[1] = src->pos[1] - s_lis.pos[1];
        rel[2] = src->pos[2] - s_lis.pos[2];
        hd = sqrtf(rel[0] * rel[0] + rel[2] * rel[2]);
        blend = (hd - HRTF_NEAR) / HRTF_NEAR_RAMP;
    } else {
        /* world azimuth around the mic (no position known, e.g. the train) */
        float a = (float)src->angle * (2.0f * PC_PIf / 65536.0f);
        rel[0] = sinf(a);
        rel[1] = 0.0f;
        rel[2] = cosf(a);
        blend = 1.0f;
    }
    lx = rel[0] * right[0] + rel[2] * right[2];
    lz = -(rel[0] * ahead[0] + rel[2] * ahead[2]);
    ly = rel[1] * ((float)g_pc_settings.hrtf_elevation / 100.0f);
    len = sqrtf(lx * lx + ly * ly + lz * lz);
    if (len < 0.001f) {
        lx = 0.0f;
        ly = 0.0f;
        lz = -1.0f;
        len = 1.0f;
        blend = 0.0f;
    }
    az = atan2f(lx, -lz);        /* 0 ahead, +pi/2 right */
    el = asinf(ly / len) * (180.0f / PC_PIf);
    blend *= blend_scale;
    if (blend < 0.0f) blend = 0.0f;
    if (blend > 1.0f) blend = 1.0f;

    azi = (int)lrintf(az * (65536.0f / (2.0f * PC_PIf))) & 0xFFFF;
    eli = (int)lrintf(el);
    if (eli < -90) eli = -90;
    if (eli > 90) eli = 90;
    bi = (int)(blend * 255.0f + 0.5f);
    return ((unsigned int)azi << 16) | ((unsigned int)(eli & 0xFF) << 8) | (unsigned int)bi;
}

void pc_hrtf_game_send(int group, int subtrack, const PcHrtfSrc* src, float blend_scale) {
    unsigned int flags = 0, packed = 0;
    u32 cmd;

    if (!pc_hrtf_game_enabled() || group < 0 || group >= HRTF_GROUPS) {
        return;
    }
    if (subtrack != 0xFF && (subtrack < 0 || subtrack >= HRTF_SUBTRACKS)) {
        return;
    }
    if (src && src->valid) {
        packed = pack_direction(src, blend_scale);
        flags = 1;
    }
    cmd = ((u32)HRTF_PORT_OPCODE << 24) | ((u32)(group & 0xFF) << 16) | ((u32)(subtrack & 0xFF) << 8) |
          (u32)(flags & 0xFF);
    Nap_SetS32(cmd, (s32)packed);
}

/* ------------------------------------------------------------------------- */
/* Audio producer thread: per-subtrack directions and per-voice taps         */
/* ------------------------------------------------------------------------- */

typedef struct {
    unsigned char flags;   /* bit0 positional */
    float dir[3];          /* Steam listener space */
    float blend;
    unsigned int stamp;    /* s_audio_frame when last set */
} HrtfSub;

typedef struct {
    unsigned char chan;
    unsigned char src;     /* 1 + group*16 + subtrack */
    unsigned char init;    /* voice (re)started in this update */
    unsigned char filled;  /* TAP executed */
    int count;
    float gain;
    float dir[3];
    float blend;
    float pcm[HRTF_GAME_FRAME];
} HrtfTap;

typedef struct {
    int n;
    int count;
    int vspk;
    unsigned int serial;   /* frame * HRTF_MAX_UPD + update */
    HrtfTap* tap[HRTF_MAX_CH];
} HrtfUpdate;

static HrtfSub s_sub[HRTF_GROUPS][HRTF_SUBTRACKS];
static HrtfTap s_taps[2][HRTF_MAX_UPD][HRTF_MAX_CH];
static HrtfUpdate s_upd[2][HRTF_MAX_UPD];
static unsigned int s_audio_frame = 0;
static int s_build_slot = 0;
static int s_build_active = 0;

/* exec-side effect bookkeeping */
static unsigned int s_fx_last[HRTF_MAX_CH];
static unsigned char s_fx_src[HRTF_MAX_CH];
static unsigned int s_vspk_last;
static float s_in[HRTF_GAME_FRAME];
static float s_out_l[HRTF_GAME_FRAME], s_out_r[HRTF_GAME_FRAME];
static float s_acc_l[HRTF_GAME_FRAME], s_acc_r[HRTF_GAME_FRAME];

static void sub_set(HrtfSub* e, int flags, unsigned int packed) {
    e->flags = (unsigned char)flags;
    e->stamp = s_audio_frame;
    if (flags & 1) {
        float az = (float)((packed >> 16) & 0xFFFF) * (2.0f * PC_PIf / 65536.0f);
        float el = (float)(signed char)((packed >> 8) & 0xFF) * (PC_PIf / 180.0f);
        float ce = cosf(el);
        e->dir[0] = sinf(az) * ce;
        e->dir[1] = sinf(el);
        e->dir[2] = -cosf(az) * ce;
        e->blend = (float)(packed & 0xFF) / 255.0f;
    }
}

void pc_hrtf_port_cmd(int group, int subtrack, int flags, unsigned int packed) {
    int i;

    if (group < 0 || group >= HRTF_GROUPS) {
        return;
    }
    if (subtrack == 0xFF) {
        for (i = 0; i < HRTF_SUBTRACKS; i++) {
            sub_set(&s_sub[group][i], flags, packed);
        }
    } else if (subtrack >= 0 && subtrack < HRTF_SUBTRACKS) {
        sub_set(&s_sub[group][subtrack], flags, packed);
    }
}

void pc_hrtf_neos_begin(int slot) {
    int u, active;

    slot &= 1;
    s_audio_frame++;
    s_build_slot = slot;
    active = SDL_AtomicGet(&s_req) && s_ready;
    if (active && !s_build_active) {
        /* (re)enabled: forget directions left over from an earlier session */
        memset(s_sub, 0, sizeof(s_sub));
    }
    s_build_active = active;
    for (u = 0; u < HRTF_MAX_UPD; u++) {
        s_upd[slot][u].n = 0;
        s_upd[slot][u].vspk = 0;
        s_upd[slot][u].serial = s_audio_frame * HRTF_MAX_UPD + (unsigned int)u;
    }
}

void* pc_hrtf_tap_alloc(int chan, int src_id, int needs_init, int update, int samples) {
    const HrtfSub* e;
    HrtfUpdate* u;
    HrtfTap* t;
    int g, s;

    if (!s_build_active || src_id <= 0 || chan < 0 || chan >= HRTF_MAX_CH || update < 0 ||
        update >= HRTF_MAX_UPD || samples != HRTF_GAME_FRAME) {
        return NULL;
    }
    g = (src_id - 1) >> 4;
    s = (src_id - 1) & 15;
    if (g >= HRTF_GROUPS) {
        return NULL;
    }
    e = &s_sub[g][s];
    if (!(e->flags & 1) || s_audio_frame - e->stamp > HRTF_STALE_FRAMES) {
        return NULL;
    }
    u = &s_upd[s_build_slot][update];
    if (u->n >= HRTF_MAX_CH) {
        return NULL;
    }
    t = &s_taps[s_build_slot][update][chan];
    t->chan = (unsigned char)chan;
    t->src = (unsigned char)src_id;
    t->init = needs_init ? 1 : 0;
    t->filled = 0;
    t->count = samples;
    t->gain = HRTF_TAP_GAIN * ((float)g_pc_settings.hrtf_volume / 100.0f);
    t->dir[0] = e->dir[0];
    t->dir[1] = e->dir[1];
    t->dir[2] = e->dir[2];
    t->blend = e->blend;
    u->tap[u->n++] = t;
    return t;
}

void* pc_hrtf_mix_record(int update, int samples) {
    HrtfUpdate* u;

    if (!s_build_active || update < 0 || update >= HRTF_MAX_UPD || samples != HRTF_GAME_FRAME) {
        return NULL;
    }
    u = &s_upd[s_build_slot][update];
    u->vspk = g_pc_settings.hrtf_virtual_speakers != 0;
    if (u->n == 0 && !u->vspk) {
        return NULL;
    }
    u->count = samples;
    return u;
}

void pc_hrtf_rsp_tap(void* tap, const short* dmem, unsigned short vol_l, unsigned short vol_r, short ramp_l,
                     short ramp_r) {
    HrtfTap* t = (HrtfTap*)tap;
    unsigned short vl = vol_l, vr = vol_r;
    float scale;
    int i, k, end;

    if (!t || !dmem) {
        return;
    }
    /* ENVMIXER: dry = (s * vol) >> 16, vol ramps every 8 samples (u16 wrap).
     * The mono level is the L/R power sum, exact for the equal-power pan law. */
    scale = t->gain * (1.0f / (65536.0f * 32768.0f));
    for (i = 0; i < t->count; i += 8) {
        float g = sqrtf((float)vl * (float)vl + (float)vr * (float)vr) * scale;
        end = i + 8 < t->count ? i + 8 : t->count;
        for (k = i; k < end; k++) {
            t->pcm[k] = (float)dmem[k] * g;
        }
        vl = (unsigned short)(vl + ramp_l);
        vr = (unsigned short)(vr + ramp_r);
    }
    t->filled = 1;
}

static short sat16(float v) {
    int s = (int)lrintf(v * 32768.0f);
    if (s > 32767) s = 32767;
    if (s < -32768) s = -32768;
    return (short)s;
}

void pc_hrtf_rsp_mix(void* rec, short* left, short* right) {
    HrtfUpdate* u = (HrtfUpdate*)rec;
    unsigned int csr;
    int i, j, n, bilinear;

    if (!u || !left || !right || !s_ready || u->count != HRTF_GAME_FRAME) {
        return;
    }
    n = HRTF_GAME_FRAME;
    bilinear = g_pc_settings.hrtf_interpolation != 0;
    csr = mxcsr_enter();

    if (u->vspk) {
        /* virtual front speakers for the non-positional dry mix (fixed
         * directions: nearest-neighbour HRIRs are enough) */
        float sa = sinf(HRTF_VSPK_AZ_DEG * (PC_PIf / 180.0f));
        float ca = cosf(HRTF_VSPK_AZ_DEG * (PC_PIf / 180.0f));
        const float dir_l[3] = { -sa, 0.0f, -ca };
        const float dir_r[3] = { sa, 0.0f, -ca };
        if (u->serial - s_vspk_last > HRTF_MAX_UPD) {
            fx_reset(FX_VSPK, 0);
            fx_reset(FX_VSPK, 1);
        }
        s_vspk_last = u->serial;
        for (i = 0; i < n; i++) {
            s_in[i] = (float)left[i] * (HRTF_VSPK_GAIN / 32768.0f);
        }
        fx_apply(FX_VSPK, 0, s_in, s_out_l, s_out_r, n, dir_l, 1.0f, 0);
        for (i = 0; i < n; i++) {
            s_acc_l[i] = s_out_l[i];
            s_acc_r[i] = s_out_r[i];
            s_in[i] = (float)right[i] * (HRTF_VSPK_GAIN / 32768.0f);
        }
        fx_apply(FX_VSPK, 1, s_in, s_out_l, s_out_r, n, dir_r, 1.0f, 0);
        for (i = 0; i < n; i++) {
            s_acc_l[i] += s_out_l[i];
            s_acc_r[i] += s_out_r[i];
        }
    } else {
        for (i = 0; i < n; i++) {
            s_acc_l[i] = (float)left[i] * (1.0f / 32768.0f);
            s_acc_r[i] = (float)right[i] * (1.0f / 32768.0f);
        }
    }

    for (j = 0; j < u->n; j++) {
        HrtfTap* t = u->tap[j];
        int ch;
        if (!t || !t->filled || t->count != n) {
            continue;
        }
        ch = t->chan;
        /* new note, other source, or a gap: drop the previous voice's history */
        if (t->init || s_fx_src[ch] != t->src || u->serial - s_fx_last[ch] > HRTF_MAX_UPD) {
            fx_reset(FX_GAME, ch);
        }
        s_fx_src[ch] = t->src;
        s_fx_last[ch] = u->serial;
        memcpy(s_in, t->pcm, sizeof(float) * (size_t)n);
        fx_apply(FX_GAME, ch, s_in, s_out_l, s_out_r, n, t->dir, t->blend, bilinear);
        for (i = 0; i < n; i++) {
            s_acc_l[i] += s_out_l[i];
            s_acc_r[i] += s_out_r[i];
        }
        t->filled = 0;
    }

    for (i = 0; i < n; i++) {
        left[i] = sat16(s_acc_l[i]);
        right[i] = sat16(s_acc_r[i]);
    }
    mxcsr_leave(csr);
}

/* ------------------------------------------------------------------------- */
/* Cue path (pc_access_audio.c device thread)                                */
/* ------------------------------------------------------------------------- */

static volatile unsigned char s_cue_reset[PC_HRTF_CUE_VOICES];
static float s_cue_in[PC_HRTF_CUE_FRAME];
static float s_cue_l[PC_HRTF_CUE_FRAME], s_cue_r[PC_HRTF_CUE_FRAME];

int pc_hrtf_cue_lock(void) {
    SDL_AtomicAdd(&s_cue_busy, 1);
    if (SDL_AtomicGet(&s_req) && s_ready) {
        return 1;
    }
    SDL_AtomicAdd(&s_cue_busy, -1);
    return 0;
}

void pc_hrtf_cue_unlock(void) {
    SDL_AtomicAdd(&s_cue_busy, -1);
}

/* Game thread, under the cue device lock: the voice slot got a new tone. */
int pc_hrtf_cue_begin(int voice) {
    if (voice < 0 || voice >= PC_HRTF_CUE_VOICES || !pc_hrtf_active()) {
        return 0;
    }
    s_cue_reset[voice] = 1;
    return 1;
}

void pc_hrtf_cue_render(int voice, const float* mono, float* stereo_out, int frames, float dir_x, float dir_y,
                        float dir_z, float blend) {
    float dir[3];
    unsigned int csr;
    float len;
    int i;

    if (voice < 0 || voice >= PC_HRTF_CUE_VOICES || frames != PC_HRTF_CUE_FRAME || !mono || !stereo_out ||
        !s_ready) {
        return;
    }
    csr = mxcsr_enter();
    if (s_cue_reset[voice]) {
        fx_reset(FX_CUE, voice);
        s_cue_reset[voice] = 0;
    }
    len = sqrtf(dir_x * dir_x + dir_y * dir_y + dir_z * dir_z);
    if (len < 1e-5f) {
        dir[0] = 0.0f;
        dir[1] = 0.0f;
        dir[2] = -1.0f;
        blend = 0.0f;
    } else {
        dir[0] = dir_x / len;
        dir[1] = dir_y / len;
        dir[2] = dir_z / len;
    }
    if (blend < 0.0f) blend = 0.0f;
    if (blend > 1.0f) blend = 1.0f;
    memcpy(s_cue_in, mono, sizeof(float) * PC_HRTF_CUE_FRAME);
    /* cues must localize precisely: always bilinear */
    fx_apply(FX_CUE, voice, s_cue_in, s_cue_l, s_cue_r, PC_HRTF_CUE_FRAME, dir, blend, 1);
    for (i = 0; i < PC_HRTF_CUE_FRAME; i++) {
        stereo_out[i * 2 + 0] += s_cue_l[i] * HRTF_CUE_GAIN;
        stereo_out[i * 2 + 1] += s_cue_r[i] * HRTF_CUE_GAIN;
    }
    mxcsr_leave(csr);
}
