/* pc_hrtf.h - Optional HRTF (binaural 3D) audio for the whole game via Steam Audio.
 *
 * Off by default (settings.ini hrtf=0). Steam Audio (PC_HRTF_LIB_NAME next to
 * the executable) is loaded only when the option is enabled; if it is missing
 * or fails, the game keeps normal stereo. Builds without
 * pc/lib/steamaudio/phonon.h get a stub that always reports 3D audio as
 * unavailable.
 *
 * Two render paths share one Steam Audio context:
 *   - game audio: per-voice binaural rendering inside the jaudio_NES mixer
 *     (rspsim), 48 kHz nominal, 200-sample updates; non-positional sound can
 *     go through virtual front speakers (hrtf_virtual_speakers).
 *   - accessibility cues: pc_access_audio.c voices rendered binaurally at
 *     44.1 kHz.
 *
 * Threads: pc_hrtf_init/set_enabled and the pc_hrtf_game_* functions run on
 * the game thread; the engine taps (port command, tap/mix records, rsp_*) run
 * on the audio producer thread; the cue functions run on the cue device
 * thread. Steam Audio objects are created on the thread that enables the
 * option and released only by pc_hrtf_shutdown (after the producer joined).
 */
#ifndef PC_HRTF_H
#define PC_HRTF_H

#ifdef __cplusplus
extern "C" {
#endif

/* Steam Audio runtime file name (also used in messages and settings.ini). */
#ifdef _WIN32
#define PC_HRTF_LIB_NAME "phonon.dll"
#else
#define PC_HRTF_LIB_NAME "libphonon.so"
#endif

void pc_hrtf_init(void);          /* startup: loads Steam Audio only if g_pc_settings.hrtf */
void pc_hrtf_shutdown(void);      /* after the audio producer thread has stopped */
int  pc_hrtf_set_enabled(int on); /* runtime toggle; returns the resulting state (0 if unavailable) */
int  pc_hrtf_active(void);        /* game-audio HRTF currently rendering */
int  pc_hrtf_available(void);     /* Steam Audio loaded and HRTF created */
const char* pc_hrtf_status_text(void); /* human readable reason when unavailable */

/* Cue path (pc_access_audio.c). Direction in listener space: +x right,
 * +y up, -z ahead (camera faces north, so north = ahead). */
int  pc_hrtf_cue_begin(int voice);                 /* reset voice effect; 0 if HRTF off */
void pc_hrtf_cue_render(int voice, const float* mono, float* stereo_out, int frames,
                        float dir_x, float dir_y, float dir_z, float blend);

/* ------------------------------------------------------------------------- */
/* Cue path details                                                          */
/* ------------------------------------------------------------------------- */

#define PC_HRTF_CUE_RATE   44100   /* cue device rate (default HRTF supports 24k/44.1k/48k only) */
#define PC_HRTF_CUE_FRAME  256     /* pc_hrtf_cue_render always takes exactly this many frames */
#define PC_HRTF_CUE_VOICES 24      /* one binaural effect per cue voice slot */

/* Bracket one cue render block (cue device thread). Returns 1 when binaural
 * rendering may be used until pc_hrtf_cue_unlock(); 0 = plain stereo (no
 * unlock needed). pc_hrtf_cue_render adds into interleaved L/R stereo_out. */
int  pc_hrtf_cue_lock(void);
void pc_hrtf_cue_unlock(void);

/* ------------------------------------------------------------------------- */
/* Game thread: positional source capture (src/audio.c, game64.c_inc)        */
/* ------------------------------------------------------------------------- */

typedef struct {
    unsigned char valid;    /* positional source */
    unsigned char has_pos;  /* world position known (else mic-relative angle only) */
    unsigned short angle;   /* AC azimuth around the mic: 0 = +z south, 0x4000 = +x east */
    float pos[3];           /* world position (game units) */
} PcHrtfSrc;

int  pc_hrtf_game_enabled(void);   /* send HRTF port commands this frame */
/* Listener: the mic, the player (NULL if none) and the camera yaw
 * (camera.direction.y, 0x8000 = looking north). */
void pc_hrtf_game_listener(const float mic[3], const float* player, short cam_yaw);
/* The next positional Na_* call is for this world position (angle = mic angle). */
void pc_hrtf_game_arm(const float pos[3], unsigned short angle);
void pc_hrtf_game_note_angle(unsigned short angle); /* angle2pan: a positional pan is being computed */
void pc_hrtf_game_take(PcHrtfSrc* out);             /* consume the noted source (out may be NULL) */
/* Sends listener-relative direction for (group, subtrack 0..15 or 0xFF = all)
 * as a port command; src NULL or !valid = non-positional. */
void pc_hrtf_game_send(int group, int subtrack, const PcHrtfSrc* src, float blend_scale);
void pc_hrtf_game_frame(void);     /* once per game frame (sAdo_GameFrame) */

/* ------------------------------------------------------------------------- */
/* Audio producer thread: jaudio_NES engine taps                             */
/* ------------------------------------------------------------------------- */

/* Port opcode AUDIOCMD_OP_SUB_PC_SET_HRTF (sub_sys.c). packed = az16<<16 |
 * (u8)el_deg<<8 | blend8; az 0 = ahead, 0x4000 = right; flags bit0 = positional. */
void  pc_hrtf_port_cmd(int group, int subtrack, int flags, unsigned int packed);
void  pc_hrtf_neos_begin(int slot);  /* Neos_Update, before building task `slot` */
/* Nas_SynthMain: returns a tap record (Acmd payload) when this voice is
 * rendered binaurally in this update, else NULL (normal stereo path). */
void* pc_hrtf_tap_alloc(int chan, int src_id, int needs_init, int update, int samples);
/* Nas_DriveRsp: mix record for this update (Acmd payload) or NULL. */
void* pc_hrtf_mix_record(int update, int samples);
/* rspsim: TAP copies the voice's mono DMEM with the ENVMIXER gain ramp; MIX
 * renders the update's taps (and virtual speakers) into the dry L/R. */
void  pc_hrtf_rsp_tap(void* tap, const short* dmem, unsigned short vol_l, unsigned short vol_r,
                      short ramp_l, short ramp_r);
void  pc_hrtf_rsp_mix(void* rec, short* left, short* right);

#ifdef __cplusplus
}
#endif

#endif /* PC_HRTF_H */
