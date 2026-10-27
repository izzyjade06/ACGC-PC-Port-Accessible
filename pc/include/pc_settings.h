#ifndef PC_SETTINGS_H
#define PC_SETTINGS_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int window_width;
    int window_height;
    int fullscreen;       /* 0=windowed, 1=fullscreen, 2=borderless */
    int vsync;            /* 0=off, 1=on */
    int max_fps;          /* 0=uncapped, otherwise frame limiter target */
    int msaa;             /* 0=off, 2/4/8=samples */
    int texture_filtering; /* 0=force nearest-neighbor, 1=use the game's texture filtering */
    int preload_textures; /* 0=off (load on demand), 1=on (load all at startup), 2=on + cache file */
    int disable_resetti;  /* 0=normal (Resetti appears on reset), 1=disable reset penalty */
    int disable_shop_visitor_req; /* 0=normal (Nookington's needs a foreign-town shopper), 1=skip requirement */
    int borderless_acres; /* 0=original acre transitions (faster, draws less), 1=continuous camera/movement */
    int nes_aspect;       /* NES emulator aspect: 0=fullscreen stretch, 1=4:3 pillarbox (default) */
    int master_volume;    /* Applied at the PC audio output, 0-100 (default 100) */
    int stick_deadzone;   /* Gamepad main stick deadzone, percent 0-40 (default 12) */
    int cstick_deadzone;  /* Gamepad C-stick deadzone, percent 0-40 (default 12) */

    /* Accessibility (screen reader layer, pc_access_*.c) */
    int access_speech;          /* 1=speak through the screen reader / TTS (Prism), 0=off */
    int access_cue_volume;      /* accessibility sound cue volume 0-100 (default 80) */
    int access_facing_read;     /* 1=announce the tile in front of the player automatically */
    int access_beacons;         /* 1=periodic radar pings for nearby objects */
    int access_step_mode;       /* 1=movement keys step one tile at a time */
    int access_verbosity;       /* 0=terse, 1=normal, 2=verbose */
    int access_interrupt_dialog;/* 1=a new dialogue page interrupts speech, 0=queue */
    int access_fishing_assist;  /* 0=cue only, 1=longer bite window, 2=auto-hook */
    int access_spoilers;        /* 1=reveal hidden info (buried item types, tree contents) */
    int access_log;             /* 1=write access_log.txt with everything spoken */

    /* Optional HRTF spatial audio for the whole game (Steam Audio, phonon.dll) */
    int hrtf;                   /* 0=normal stereo (default), 1=HRTF binaural */
    int hrtf_virtual_speakers;  /* 1=music/UI through virtual front speakers when hrtf=1 */
    int hrtf_volume;            /* HRTF source gain percent 0-200 (default 100) */
    int hrtf_elevation;         /* percent of real elevation applied 0-100 (default 30) */
    int hrtf_interpolation;     /* 0=nearest, 1=bilinear (default) */
} PCSettings;

extern PCSettings g_pc_settings;

void pc_settings_load(void);
void pc_settings_save(void);
void pc_settings_apply(void);
void pc_settings_cycle_resolution(int* width, int* height, int dir);

#ifdef __cplusplus
}
#endif

#endif /* PC_SETTINGS_H */
