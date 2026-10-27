/* pc_access_audio.c - Synthesized audio cues for the accessibility layer.
 *
 * Runs on its own SDL audio device (the OS mixes it with the game's output)
 * so cues keep working while the game pauses or reconfigures its own stream.
 * The game thread queues voices under SDL_LockAudioDevice; the device
 * callback renders them in 256-sample blocks. Everything is generated, no
 * sample assets.
 *
 * With the optional HRTF on (pc_hrtf.c), voices that have a direction
 * (beacons, panned cues) are rendered binaurally at 44.1 kHz with one
 * Steam Audio effect per voice slot; centred cues stay plain stereo.
 */
#include "pc_access.h"
#include "pc_platform.h"
#include "pc_hrtf.h"

#define CUE_RATE   PC_HRTF_CUE_RATE   /* 44100 */
#define CUE_BLOCK  PC_HRTF_CUE_FRAME  /* internal render block (frames) */
#define MAX_VOICES 24

#if MAX_VOICES > PC_HRTF_CUE_VOICES
#error "pc_hrtf.c needs one binaural cue effect per voice slot"
#endif

typedef struct {
    int active;
    int wave;          /* PCAccessWave */
    float phase;
    float freq0, freq1; /* linear sweep over the voice lifetime */
    float vol;
    float pan;         /* -1 left .. +1 right */
    float muffle;      /* 0 = bright, 1 = heavily low-passed (target behind) */
    float lp_state;
    int length;        /* samples */
    int pos;
    int delay;         /* samples before the voice starts */
    unsigned noise;
    int spatial;       /* has a listener-space direction */
    float dir[3];      /* +x right (east), +y up, -z ahead (north) */
    float blend;       /* HRTF spatial blend: 0 = not localized, 1 = fully */
    int hrtf;          /* rendered through its binaural effect */
    int tail;          /* silent blocks left to flush the binaural tail */
} CueVoice;

static SDL_AudioDeviceID s_dev = 0;
static CueVoice s_voices[MAX_VOICES];
static float s_master = 0.8f;
static float s_block[CUE_BLOCK * 2];   /* rendered block, interleaved L/R */
static int s_block_pos = CUE_BLOCK;    /* frames of s_block already played */
static float s_mono[CUE_BLOCK];

static float render_wave(CueVoice* v) {
    float p = v->phase;
    switch (v->wave) {
        case PC_ACCESS_WAVE_SQUARE:
            return p < 0.5f ? 0.6f : -0.6f;
        case PC_ACCESS_WAVE_TRIANGLE:
            return p < 0.5f ? (4.0f * p - 1.0f) : (3.0f - 4.0f * p);
        case PC_ACCESS_WAVE_SAW:
            return (2.0f * p - 1.0f) * 0.7f;
        case PC_ACCESS_WAVE_NOISE:
            v->noise = v->noise * 1664525u + 1013904223u;
            return ((float)(v->noise >> 9) / 4194304.0f - 1.0f) * 0.7f;
        case PC_ACCESS_WAVE_SINE:
        default:
            return sinf(p * 2.0f * PC_PIf);
    }
}

/* One block of a voice's mono signal (silence while delayed or finished). */
static void render_voice(CueVoice* v, float* out, int n) {
    /* short attack/release ramps avoid clicks */
    int attack = v->length / 10;
    int release = v->length / 4;

    if (attack > CUE_RATE / 200) attack = CUE_RATE / 200;
    if (release > CUE_RATE / 25) release = CUE_RATE / 25;
    for (int i = 0; i < n; i++) {
        float t, freq, env, s, a;
        if (v->delay > 0) {
            v->delay--;
            out[i] = 0.0f;
            continue;
        }
        if (v->pos >= v->length) {
            out[i] = 0.0f;
            continue;
        }
        t = (float)v->pos / (float)v->length;
        freq = v->freq0 + (v->freq1 - v->freq0) * t;
        env = 1.0f;
        if (attack > 0 && v->pos < attack) env = (float)v->pos / attack;
        if (release > 0 && v->length - v->pos < release) env = (float)(v->length - v->pos) / release;
        s = render_wave(v) * env * v->vol;
        /* one-pole low-pass for "behind you" muffling */
        a = 1.0f - v->muffle * 0.92f;
        v->lp_state += a * (s - v->lp_state);
        out[i] = v->lp_state;
        v->phase += freq / CUE_RATE;
        if (v->phase >= 1.0f) v->phase -= 1.0f;
        v->pos++;
    }
}

/* Mixes every active voice into s_block: binaural when the voice started
 * with HRTF on, otherwise equal-power stereo pan. */
static void render_block(void) {
    int hrtf = pc_hrtf_cue_lock();

    memset(s_block, 0, sizeof(s_block));
    for (int vi = 0; vi < MAX_VOICES; vi++) {
        CueVoice* v = &s_voices[vi];
        int done;
        if (!v->active) {
            continue;
        }
        render_voice(v, s_mono, CUE_BLOCK);
        done = v->delay <= 0 && v->pos >= v->length;
        if (v->hrtf && hrtf) {
            pc_hrtf_cue_render(vi, s_mono, s_block, CUE_BLOCK, v->dir[0], v->dir[1], v->dir[2], v->blend);
            if (done) {
                if (v->tail > 0) {
                    v->tail--; /* one more (silent) block flushes the HRIR tail */
                } else {
                    v->active = 0;
                }
            }
        } else {
            float gl = cosf((v->pan + 1.0f) * 0.25f * PC_PIf);
            float gr = sinf((v->pan + 1.0f) * 0.25f * PC_PIf);
            v->hrtf = 0; /* HRTF switched off mid-voice: finish in stereo */
            for (int i = 0; i < CUE_BLOCK; i++) {
                s_block[i * 2 + 0] += s_mono[i] * gl;
                s_block[i * 2 + 1] += s_mono[i] * gr;
            }
            if (done) {
                v->active = 0;
            }
        }
    }
    if (hrtf) {
        pc_hrtf_cue_unlock();
    }
}

static void cue_callback(void* userdata, Uint8* stream, int len) {
    float* out = (float*)stream;
    int frames = len / (int)(sizeof(float) * 2);
    int done = 0;
    (void)userdata;

    while (done < frames) {
        int n;
        if (s_block_pos >= CUE_BLOCK) {
            render_block();
            s_block_pos = 0;
        }
        n = CUE_BLOCK - s_block_pos;
        if (n > frames - done) {
            n = frames - done;
        }
        for (int i = 0; i < n; i++) {
            float l = s_block[(s_block_pos + i) * 2 + 0] * s_master;
            float r = s_block[(s_block_pos + i) * 2 + 1] * s_master;
            if (l > 1.0f) l = 1.0f;
            if (l < -1.0f) l = -1.0f;
            if (r > 1.0f) r = 1.0f;
            if (r < -1.0f) r = -1.0f;
            out[(done + i) * 2 + 0] = l;
            out[(done + i) * 2 + 1] = r;
        }
        s_block_pos += n;
        done += n;
    }
}

void pc_access_audio_init(void) {
    SDL_AudioSpec want, have;

    if (s_dev != 0) {
        return;
    }
    if (!SDL_WasInit(SDL_INIT_AUDIO)) {
        SDL_InitSubSystem(SDL_INIT_AUDIO);
    }
    memset(&want, 0, sizeof(want));
    want.freq = CUE_RATE;
    want.format = AUDIO_F32SYS;
    want.channels = 2;
    want.samples = CUE_BLOCK;
    want.callback = cue_callback;
    s_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (s_dev == 0) {
        printf("[access] cue audio device failed: %s\n", SDL_GetError());
        return;
    }
    SDL_PauseAudioDevice(s_dev, 0);
}

void pc_access_audio_shutdown(void) {
    if (s_dev != 0) {
        SDL_CloseAudioDevice(s_dev);
        s_dev = 0;
    }
}

void pc_access_audio_set_volume(int percent) {
    if (g_pc_audio_muted) {
        percent = 0;
    }
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    s_master = percent / 100.0f;
}

/* Queues a voice. dir (listener space, NULL = none) makes it a 3D source
 * when HRTF is on; otherwise a non-centre pan maps to the front half. */
static void play_tone(const PCAccessTone* tone, const float* dir, float blend) {
    CueVoice* slot = NULL;
    int index = -1;
    int oldest = -1;

    if (s_dev == 0 || !tone || tone->ms <= 0) {
        return;
    }
    SDL_LockAudioDevice(s_dev);
    for (int i = 0; i < MAX_VOICES; i++) {
        if (!s_voices[i].active) {
            index = i;
            break;
        }
        if (oldest < 0 || s_voices[i].pos > s_voices[oldest].pos) {
            oldest = i;
        }
    }
    if (index < 0) {
        index = oldest;
    }
    slot = &s_voices[index];
    memset(slot, 0, sizeof(*slot));
    slot->wave = tone->wave;
    slot->freq0 = tone->freq;
    slot->freq1 = tone->freq_end > 0.0f ? tone->freq_end : tone->freq;
    slot->vol = tone->volume;
    slot->pan = tone->pan < -1.0f ? -1.0f : (tone->pan > 1.0f ? 1.0f : tone->pan);
    slot->muffle = tone->muffle < 0.0f ? 0.0f : (tone->muffle > 1.0f ? 1.0f : tone->muffle);
    slot->length = tone->ms * CUE_RATE / 1000;
    slot->delay = tone->delay_ms * CUE_RATE / 1000;
    slot->noise = 0x12345u + (unsigned)index;
    if (dir) {
        slot->spatial = 1;
        slot->dir[0] = dir[0];
        slot->dir[1] = dir[1];
        slot->dir[2] = dir[2];
        slot->blend = blend < 0.0f ? 0.0f : (blend > 1.0f ? 1.0f : blend);
    } else if (slot->pan != 0.0f) {
        /* panned earcon: left/right in front of the listener */
        slot->spatial = 1;
        slot->dir[0] = slot->pan;
        slot->dir[1] = 0.0f;
        slot->dir[2] = -sqrtf(1.0f - slot->pan * slot->pan);
        slot->blend = 1.0f;
    }
    slot->hrtf = slot->spatial && pc_hrtf_cue_begin(index);
    slot->tail = 1;
    slot->active = 1;
    SDL_UnlockAudioDevice(s_dev);
}

void pc_access_audio_play(const PCAccessTone* tone) {
    play_tone(tone, NULL, 1.0f);
}

void pc_access_audio_tone(float freq, int ms, float volume, float pan) {
    PCAccessTone t = { PC_ACCESS_WAVE_SINE, freq, 0.0f, ms, volume, pan, 0.0f, 0 };
    pc_access_audio_play(&t);
}

/* Named earcons. Kept short so they never mask speech. */
void pc_access_cue(PCAccessCue cue, float pan) {
    PCAccessTone t;
    memset(&t, 0, sizeof(t));
    t.pan = pan;
    switch (cue) {
        case PC_ACCESS_CUE_WALL:
            t.wave = PC_ACCESS_WAVE_NOISE; t.freq = 120.0f; t.ms = 70; t.volume = 0.35f; t.muffle = 0.7f;
            pc_access_audio_play(&t);
            t.wave = PC_ACCESS_WAVE_SINE; t.freq = 90.0f; t.ms = 90; t.volume = 0.5f; t.muffle = 0.0f;
            pc_access_audio_play(&t);
            break;
        case PC_ACCESS_CUE_STEP:
            t.wave = PC_ACCESS_WAVE_NOISE; t.freq = 1.0f; t.ms = 35; t.volume = 0.18f; t.muffle = 0.85f;
            pc_access_audio_play(&t);
            break;
        case PC_ACCESS_CUE_WATER:
            t.wave = PC_ACCESS_WAVE_SINE; t.freq = 500.0f; t.freq_end = 300.0f; t.ms = 140; t.volume = 0.3f;
            pc_access_audio_play(&t);
            break;
        case PC_ACCESS_CUE_EDGE:
            t.wave = PC_ACCESS_WAVE_TRIANGLE; t.freq = 220.0f; t.ms = 60; t.volume = 0.3f;
            pc_access_audio_play(&t);
            break;
        case PC_ACCESS_CUE_MENU_WRAP:
            t.wave = PC_ACCESS_WAVE_TRIANGLE; t.freq = 660.0f; t.freq_end = 440.0f; t.ms = 70; t.volume = 0.25f;
            pc_access_audio_play(&t);
            break;
        case PC_ACCESS_CUE_ARRIVED:
            t.wave = PC_ACCESS_WAVE_SINE; t.freq = 660.0f; t.ms = 90; t.volume = 0.35f;
            pc_access_audio_play(&t);
            t.freq = 990.0f; t.delay_ms = 90;
            pc_access_audio_play(&t);
            break;
        case PC_ACCESS_CUE_FAIL:
            t.wave = PC_ACCESS_WAVE_SQUARE; t.freq = 200.0f; t.freq_end = 140.0f; t.ms = 180; t.volume = 0.25f;
            pc_access_audio_play(&t);
            break;
        case PC_ACCESS_CUE_BITE:
            /* loud, unmistakable: press A now */
            t.wave = PC_ACCESS_WAVE_SQUARE; t.freq = 1200.0f; t.ms = 60; t.volume = 0.55f;
            pc_access_audio_play(&t);
            t.delay_ms = 80;
            pc_access_audio_play(&t);
            t.delay_ms = 160; t.freq = 1600.0f;
            pc_access_audio_play(&t);
            break;
        case PC_ACCESS_CUE_NIBBLE:
            t.wave = PC_ACCESS_WAVE_SINE; t.freq = 700.0f; t.ms = 40; t.volume = 0.25f;
            pc_access_audio_play(&t);
            break;
        case PC_ACCESS_CUE_ALERT:
            t.wave = PC_ACCESS_WAVE_SAW; t.freq = 880.0f; t.freq_end = 1320.0f; t.ms = 160; t.volume = 0.3f;
            pc_access_audio_play(&t);
            break;
        case PC_ACCESS_CUE_PICKUP:
            t.wave = PC_ACCESS_WAVE_SINE; t.freq = 880.0f; t.freq_end = 1320.0f; t.ms = 90; t.volume = 0.3f;
            pc_access_audio_play(&t);
            break;
        case PC_ACCESS_CUE_TOGGLE_ON:
            t.wave = PC_ACCESS_WAVE_SINE; t.freq = 520.0f; t.ms = 60; t.volume = 0.3f;
            pc_access_audio_play(&t);
            t.freq = 780.0f; t.delay_ms = 60;
            pc_access_audio_play(&t);
            break;
        case PC_ACCESS_CUE_TOGGLE_OFF:
            t.wave = PC_ACCESS_WAVE_SINE; t.freq = 780.0f; t.ms = 60; t.volume = 0.3f;
            pc_access_audio_play(&t);
            t.freq = 520.0f; t.delay_ms = 60;
            pc_access_audio_play(&t);
            break;
        default:
            break;
    }
}

/* Positional beacon. dx/dz are tile offsets from the listener in the
 * player's screen frame (+x = right/east, +z = down/south). Pan follows
 * the horizontal offset, pitch rises for targets above (north) and the
 * tone is muffled for targets below (south), volume falls with distance.
 * With HRTF on the tone also comes from its real direction: the camera faces
 * north, so north is ahead (-z), east is right (+x), south is behind (+z). */
void pc_access_beacon(float dx, float dz, float base_freq, int wave) {
    PCAccessTone t;
    float dist = sqrtf(dx * dx + dz * dz);
    float pan, vol, pitch;

    pan = dist > 0.01f ? dx / (dist < 3.0f ? 3.0f : dist) : 0.0f;
    if (pan > 1.0f) pan = 1.0f;
    if (pan < -1.0f) pan = -1.0f;
    vol = 0.55f / (1.0f + dist * 0.08f);
    if (vol < 0.06f) vol = 0.06f;
    pitch = 1.0f;
    if (dist > 0.01f) {
        pitch = 1.0f + (-dz / dist) * 0.25f; /* north = higher */
    }
    memset(&t, 0, sizeof(t));
    t.wave = wave;
    t.freq = base_freq * pitch;
    t.ms = 90;
    t.volume = vol;
    t.pan = pan;
    t.muffle = (dz > 0.5f) ? 0.6f : 0.0f;
    if (dist > 0.01f) {
        float dir[3];
        dir[0] = dx / dist;
        dir[1] = 0.0f;
        dir[2] = dz / dist;
        /* within a tile the direction fades out (target is right here) */
        play_tone(&t, dir, dist >= 1.0f ? 1.0f : dist);
    } else {
        play_tone(&t, NULL, 0.0f);
    }
}
