/* pc_access.h - Screen reader accessibility layer (speech, audio cues, navigation). */
#ifndef PC_ACCESS_H
#define PC_ACCESS_H

#ifdef __cplusplus
extern "C" {
#endif

#define PC_ACCESS_SPEECH_MAX 1024

union SDL_Event;
struct game_s;

/* --- lifecycle, called from the PC platform layer (pc_access_core.c) --- */
void pc_access_parse_args(int argc, char** argv); /* --access-log, --access-script FILE */
void pc_access_init(void);                         /* after settings + SDL init */
void pc_access_shutdown(void);
void pc_access_frame(struct game_s* game);         /* once per frame after game_main (graph.c) */
int  pc_access_handle_event(const union SDL_Event* e); /* 1 = consumed */
int  pc_access_keyboard_layer_active(void);        /* PADRead skips keyboard mapping when 1 */
void pc_access_filter_pad(void* pad_status);       /* PADStatus*: end of PADRead, idempotent per frame */
void pc_access_on_rumble(int on);                  /* PADControlMotor */

/* --- speech (pc_access_speech.c) --- */
void pc_access_speech_init(void);
void pc_access_speech_shutdown(void);
void pc_access_speech_redetect(void);
int  pc_access_speech_available(void);
/* Raw backend output (no logging/dedup); history=1 records it for repeat. */
void pc_access_speech_output(const char* utf8, int interrupt, int history);
/* interrupt=1 cuts off current speech (navigation, menus); 0 queues (dialogue).
 * Routed through the core (logging, settings, dedup). */
void pc_access_speak(const char* utf8, int interrupt);
void pc_access_speakf(int interrupt, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void pc_access_speak_queued(const char* utf8);
void pc_access_silence(void);
void pc_access_speech_repeat(int step_older);
#ifndef _WIN32
/* Linux: speaks why the game cannot start (before pc_access_init); 1 = sent. */
int  pc_access_speak_startup_error(const char* utf8);
#endif

/* --- audio cues (pc_access_audio.c) --- */
typedef enum {
    PC_ACCESS_WAVE_SINE,
    PC_ACCESS_WAVE_SQUARE,
    PC_ACCESS_WAVE_TRIANGLE,
    PC_ACCESS_WAVE_SAW,
    PC_ACCESS_WAVE_NOISE,
} PCAccessWave;

typedef struct {
    int wave;        /* PCAccessWave */
    float freq;      /* Hz */
    float freq_end;  /* Hz at the end of the tone (0 = no sweep) */
    int ms;
    float volume;    /* 0..1 */
    float pan;       /* -1 left .. +1 right */
    float muffle;    /* 0..1 low-pass amount */
    int delay_ms;
} PCAccessTone;

typedef enum {
    PC_ACCESS_CUE_WALL,
    PC_ACCESS_CUE_STEP,
    PC_ACCESS_CUE_WATER,
    PC_ACCESS_CUE_EDGE,
    PC_ACCESS_CUE_MENU_WRAP,
    PC_ACCESS_CUE_ARRIVED,
    PC_ACCESS_CUE_FAIL,
    PC_ACCESS_CUE_BITE,
    PC_ACCESS_CUE_NIBBLE,
    PC_ACCESS_CUE_ALERT,
    PC_ACCESS_CUE_PICKUP,
    PC_ACCESS_CUE_TOGGLE_ON,
    PC_ACCESS_CUE_TOGGLE_OFF,
} PCAccessCue;

void pc_access_audio_init(void);
void pc_access_audio_shutdown(void);
void pc_access_audio_set_volume(int percent);
void pc_access_audio_play(const PCAccessTone* tone);
void pc_access_audio_tone(float freq, int ms, float volume, float pan);
void pc_access_cue(PCAccessCue cue, float pan);
void pc_access_beacon(float dx, float dz, float base_freq, int wave);

#ifdef __cplusplus
}
#endif

#endif /* PC_ACCESS_H */
