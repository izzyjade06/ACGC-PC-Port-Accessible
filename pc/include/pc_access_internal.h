/* pc_access_internal.h - Shared contract between the accessibility modules.
 *
 * Every module polls game state once per frame from pca_*_update(f) and may
 * claim hotkey actions in pca_*_action(). Nothing here runs off the game
 * thread except the audio cue / HRTF rendering in pc_access_audio.c and
 * pc_hrtf.c.
 *
 * Module ownership (one file set per module):
 *   core     pc_access_core.c, pc_access_script.c      frame snapshot, keys, speech channels, log, test scripts
 *   text     pc_access_text.c                          game charset -> UTF-8, names, number/time formatting
 *   info     pc_access_info.c                          status hotkeys, automatic announcements, warnings
 *   dialog   pc_access_dialog.c                        message window, choice menu
 *   menu     pc_access_menu.c                          submenu dispatch, inventory/tag/hand/warning/clock/
 *                                                      mailbox/gyroid/catalog/music/needlework lists
 *   editor   pc_access_editor.c                        text editor, name entry, letters, address book, codes
 *   menu2    pc_access_menu_other.c                    map, bank, loan, board, tune, calendar, diary, patterns...
 *   world    pc_access_world.c                         tile classification, walkability, locations, facing reader
 *   nav      pc_access_nav.c                           pathfinding, auto-walk, step mode, look cursor
 *   tracker  pc_access_tracker.c                       object tracker, target beacon, radar
 *   mech     pc_access_mech.c                          fishing, bugs, bees, digging, trees, rocks, balloons...
 *   scenes   pc_access_scenes.c, pc_access_pcmenu.c    title, intro, save screens, NES, PC pause/settings menus
 *   hrtf     pc_hrtf.c (+ pc_access_audio.c cue path)  optional Steam Audio HRTF for game audio and cues
 */
#ifndef PC_ACCESS_INTERNAL_H
#define PC_ACCESS_INTERNAL_H

#include "pc_access.h"
#include "pc_platform.h"

#ifdef __cplusplus
extern "C" {
#endif

struct game_s;
struct game_play_s;
struct actor_s;
struct player_actor_s;

/* ------------------------------------------------------------------------- */
/* Per-frame snapshot (filled by core before any module update runs)         */
/* ------------------------------------------------------------------------- */

typedef enum {
    PCA_GAME_NONE = 0,
    PCA_GAME_FIRST,      /* first_game  */
    PCA_GAME_SECOND,     /* second_game (save load) */
    PCA_GAME_TRADEMARK,  /* Nintendo logo */
    PCA_GAME_PLAY,       /* every real screen: title, player select, train, town, rooms */
    PCA_GAME_FAMICOM,    /* NES emulator */
    PCA_GAME_PRENMI,     /* reset */
    PCA_GAME_OTHER,
} PCAGameClass;

typedef struct {
    u32 frame;                    /* access-layer frame counter (monotonic) */
    Uint32 ticks;                 /* SDL_GetTicks() at snapshot time */
    struct game_s* game;          /* gamePT */
    int game_class;               /* PCAGameClass */
    int game_changed;             /* 1 on the first frame of a new GAME instance (new scene) */

    /* valid only when game_class == PCA_GAME_PLAY */
    struct game_play_s* play;     /* (GAME_PLAY*)gamePT, else NULL */
    int scene;                    /* play->scene_id, -1 outside play */
    int prev_scene;               /* scene of the previous play instance (-1 if none) */
    int title_demo;               /* mEv_CheckTitleDemo() > NONE (attract-mode demo) */
    int paused;                   /* PC pause menu open (g_pc_paused) */
    int nes_active;               /* g_pc_nes_active */
    int fading;                   /* play->fb_fade_type != 0 (scene wipe in progress) */

    /* submenu */
    int menu_open;                /* submenu stack active (process_status == PLAY && overlay) */
    int menu_type;                /* sm->current_menu_type (mSM_OVL_*), -1 when closed */
    int menu_changed;             /* menu_type differs from last frame */

    /* message window */
    int msg_state;                /* mMsg window main_index (0 hidden .. 7), -1 outside play */
    int msg_open;                 /* msg_state != 0 */
    int choice_open;              /* choice window not hidden */

    /* player */
    struct player_actor_s* player;/* NULL when there is no controllable player */
    float px, py, pz;             /* world position */
    int ux, uz;                   /* global unit (tile) coordinates: (int)(x/40), (int)(z/40) */
    int bx, bz;                   /* block (acre) coordinates: ux>>4, uz>>4 */
    s16 yaw;                      /* shape_info.rotation.y; 0 = south, 0x4000 = east, 0x8000 = north */
    int dir4;                     /* PCA_DIR_* from yaw */
    int main_index;               /* player now_main_index (mPlayer_INDEX_*), -1 */
    int indoors;                  /* not the outdoor field */
    int player_free;              /* in play, player exists, no menu/message/fade/pause, not a cutscene action */
} PCAFrame;

enum { PCA_DIR_S = 0, PCA_DIR_E = 1, PCA_DIR_N = 2, PCA_DIR_W = 3 };

extern PCAFrame g_pca;            /* the current snapshot (same pointer passed to updates) */

/* ------------------------------------------------------------------------- */
/* Hotkey actions. core maps keys to actions and offers each action to the   */
/* modules in this order: scenes(pcmenu), editor, menu, menu2, dialog, nav,  */
/* tracker, mech, world, info. The first module returning 1 consumes it.     */
/* ------------------------------------------------------------------------- */

typedef enum {
    PCA_ACT_NONE = 0,
    /* global speech */
    PCA_ACT_REPEAT,              /* R            repeat last (tap again within 500 ms: older) */
    PCA_ACT_READ_CONTEXT,        /* C / Alt+C    re-read the current dialogue page / menu item with details */
    PCA_ACT_HELP,                /* F1           keys for the current context */
    PCA_ACT_SILENCE,             /* F2           stop speech */
    /* status (info) */
    PCA_ACT_TIME,                /* T            time, date, season, weather */
    PCA_ACT_MONEY,               /* B            wallet, savings, loan */
    PCA_ACT_LOCATION,            /* G            scene / acre / room */
    PCA_ACT_COORDS,              /* LAlt+G       tile coordinates */
    PCA_ACT_HELD,                /* H            equipped tool, clothes, held item */
    PCA_ACT_POCKETS,             /* P            pockets summary */
    PCA_ACT_VILLAGERS,           /* V            residents and where they are */
    PCA_ACT_EVENTS,              /* N            today's events and visitors */
    PCA_ACT_MAIL,                /* U            mailbox */
    PCA_ACT_MUSEUM,              /* M            museum progress */
    PCA_ACT_QUESTS,              /* O            active favours / errands */
    /* world */
    PCA_ACT_READ_FACING,         /* F            facing tile */
    PCA_ACT_READ_STANDING,       /* LAlt+F       tile under the player */
    PCA_ACT_SCAN_NEARBY,         /* LAlt+N       summary of things within a few tiles */
    /* tracker */
    PCA_ACT_TRACK_CAT_PREV,      /* LCtrl+PageUp */
    PCA_ACT_TRACK_CAT_NEXT,      /* LCtrl+PageDown */
    PCA_ACT_TRACK_PREV,          /* PageUp */
    PCA_ACT_TRACK_NEXT,          /* PageDown */
    PCA_ACT_TRACK_READ,          /* Home         name, distance, direction */
    PCA_ACT_TRACK_GO,            /* End          auto-walk to the selected object */
    PCA_ACT_TRACK_SORT,          /* Grave (`)    proximity / alphabetical */
    PCA_ACT_MARK_1, PCA_ACT_MARK_2, PCA_ACT_MARK_3, PCA_ACT_MARK_4, PCA_ACT_MARK_5,
    PCA_ACT_MARK_6, PCA_ACT_MARK_7, PCA_ACT_MARK_8, PCA_ACT_MARK_9, PCA_ACT_MARK_10, /* LAlt+1..0 */
    /* nav */
    PCA_ACT_NAV_CANCEL,          /* Backspace    stop auto-walk */
    PCA_ACT_CURSOR_UP,           /* LCtrl+Up     look cursor */
    PCA_ACT_CURSOR_DOWN,
    PCA_ACT_CURSOR_LEFT,
    PCA_ACT_CURSOR_RIGHT,
    PCA_ACT_CURSOR_GO,           /* LCtrl+Return walk to the look cursor */
    PCA_ACT_CURSOR_RESET,        /* LCtrl+Backspace cursor back to the player */
    PCA_ACT_STEP_TOGGLE,         /* F7           step (grid) movement */
    /* toggles / settings */
    PCA_ACT_TOGGLE_FACING,       /* F5           facing-tile auto read */
    PCA_ACT_TOGGLE_BEACONS,      /* F6           radar beacons */
    PCA_ACT_TOGGLE_HRTF,         /* F8           HRTF on/off */
    PCA_ACT_RESTART_SPEECH,      /* F9 */
    PCA_ACT_CUE_VOL_DOWN,        /* F10 */
    PCA_ACT_CUE_VOL_UP,          /* F11 */
    PCA_ACT_VERBOSITY,           /* F12          cycle terse / normal / verbose */
    PCA_ACT_COUNT
} PCAAction;

const char* pca_action_key_name(int action);   /* "LCtrl+PageUp" etc., for help text */
int pca_tap_count(void);                       /* 1..3: taps of the action being dispatched within 500 ms */

/* F1 help providers: modules register from their init; on F1 core asks each
 * (in registration order) and the first returning 1 (having spoken) wins,
 * before the generic help. tap = 1..3 presses of F1. */
typedef int (*PCAHelpFn)(const PCAFrame* f, int tap);
void pca_register_help(PCAHelpFn fn);

/* ------------------------------------------------------------------------- */
/* Speech with channels (dedup by state, Stardew Access style)               */
/* ------------------------------------------------------------------------- */

typedef enum {
    PCA_CH_GENERAL = 0,
    PCA_CH_MENU,
    PCA_CH_DIALOG,
    PCA_CH_TILE,
    PCA_CH_NOTIFY,
    PCA_CH_COUNT
} PCAChannel;

enum {
    PCA_F_INTERRUPT  = 1,   /* cut off current speech */
    PCA_F_NO_HISTORY = 2,   /* do not add to repeat history */
    PCA_F_FORCE      = 4,   /* bypass channel dedup */
    PCA_F_AMBIENT    = 8,   /* automatic narration: never interrupts user-requested speech < 1.5 s old */
    PCA_F_USER       = 16,  /* answer to a hotkey: marks user speech time */
};

void pca_say(const char* utf8, int flags);
void pca_sayf(int flags, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
/* Speaks only if `query` (or the text when query is NULL) differs from the
 * channel's last query. Returns 1 when spoken. */
int  pca_say_checked(PCAChannel ch, const char* utf8, const char* query, int flags);
void pca_channel_reset(PCAChannel ch);
void pca_ambient_pause_ms(Uint32 ms);   /* suppress PCA_F_AMBIENT speech for a while */
int  pca_ambient_paused(void);

/* Context re-read support: modules register what C (READ_CONTEXT) should say. */
void pca_set_context_text(const char* utf8);   /* last menu/dialogue text with details */

/* Opens a runtime library shipped next to the executable (Prism, Steam Audio);
 * SDL_LoadObject handle or NULL (pc_access_speech.c). */
void* pca_load_library(const char* file);

/* ------------------------------------------------------------------------- */
/* Logging (access_log.txt when enabled with --access-log or access_log=1)   */
/* ------------------------------------------------------------------------- */

void pca_log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
extern int g_pca_log_enabled;

/* ------------------------------------------------------------------------- */
/* Settings view (backed by g_pc_settings access_* / hrtf* fields)           */
/* ------------------------------------------------------------------------- */

int pca_verbosity(void);               /* 0 terse, 1 normal, 2 verbose */

/* ------------------------------------------------------------------------- */
/* text: game charset and names (pc_access_text.c)                            */
/* ------------------------------------------------------------------------- */

enum {
    PCA_TXT_TRIM       = 1,  /* drop leading/trailing spaces */
    PCA_TXT_SKIP_CODES = 2,  /* drop 0x7F control codes instead of stopping */
    PCA_TXT_NEWLINE_SP = 4,  /* speech mode: newline (0xCD) -> space, symbol glyphs -> words, spaces collapsed */
};
/* Converts `len` bytes of game text to UTF-8. Stops at a control code unless
 * PCA_TXT_SKIP_CODES. Returns the number of bytes written (excluding NUL). */
int  pca_text_from_game(char* out, int out_size, const u8* src, int len, int flags);
const char* pca_text_char_utf8(u8 c);   /* single glyph as UTF-8 ("" for blank) */
const char* pca_text_char_name(u8 c);   /* spoken name for spelling: "space", "heart", "capital A" */
void pca_text_item_name(char* out, int size, u16 item);          /* "apple", "" for empty */
void pca_text_item_name_article(char* out, int size, u16 item);  /* "an apple" */
/* Own-design wallpaper (wall=1) or carpet in the current room, from its
 * wall_num / floor_num: "your design Rose" ("the design Rose" in another
 * player's room), "your own design" when there is no name. */
void pca_text_room_design_name(char* out, int size, int wall, int num);
void pca_text_npc_name(char* out, int size, struct actor_s* npc);/* villager / special NPC name */
void pca_text_npc_name_id(char* out, int size, u16 npc_id);
void pca_text_player_name(char* out, int size);
void pca_text_town_name(char* out, int size);
void pca_fmt_bells(char* out, int size, u32 bells);              /* "12,345 Bells" */
void pca_fmt_time(char* out, int size, int hour, int min);       /* "3:05 PM" */
void pca_fmt_date(char* out, int size, int weekday, int month, int day, int year);

/* ------------------------------------------------------------------------- */
/* world: tiles, walkability, locations (pc_access_world.c)                  */
/* ------------------------------------------------------------------------- */

typedef enum {
    PCA_CAT_NONE = 0,
    PCA_CAT_VILLAGER,
    PCA_CAT_SPECIAL_NPC,
    PCA_CAT_BUILDING,
    PCA_CAT_DOOR,
    PCA_CAT_ITEM,          /* item lying on the ground */
    PCA_CAT_TREE,
    PCA_CAT_FLOWER,
    PCA_CAT_WEED,
    PCA_CAT_ROCK,
    PCA_CAT_BURIED,        /* crack / dig spot */
    PCA_CAT_SIGN,          /* signs, boards, mailboxes, gyroids, props */
    PCA_CAT_FURNITURE,
    PCA_CAT_BUG,
    PCA_CAT_FISH,
    PCA_CAT_WATER,
    PCA_CAT_TERRAIN,       /* cliff, slope, bridge, beach, tracks */
    PCA_CAT_DANGER,        /* bees, pitfalls when revealed */
    PCA_CAT_POI,           /* landmarks: station, wishing well, dump, dock ... */
    PCA_CAT_MARK,          /* user markers */
    PCA_CAT_COUNT
} PCACategory;

const char* pca_category_name(int cat);

/* Name what occupies a unit (global unit coords in the current field). Writes
 * "" and returns PCA_CAT_NONE for plain walkable ground. */
int  pca_world_describe_unit(int ux, int uz, char* out, int size);
/* Terrain under a unit even when an object is there ("grass", "sand", "river"). */
void pca_world_terrain_name(int ux, int uz, char* out, int size);
int  pca_world_unit_walkable(int ux, int uz);                 /* unit can be stood on */
int  pca_world_can_step(int ux, int uz, int dir4);            /* move from unit to neighbour in dir */
int  pca_world_field_bounds(int* ux0, int* uz0, int* ux1, int* uz1); /* inclusive unit bounds of current field */
void pca_world_acre_label(int bx, int bz, char* out, int size);      /* "C-3" (outdoors) */
void pca_world_location_name(char* out, int size);            /* "Town, acre C-3" / "Tom Nook's store" */
const char* pca_scene_name(int scene);
/* 0 when WARP unit item `it` leads nowhere real (the basement door every
 * house's door data lists, where no stairs were built); 1 otherwise. */
int  pca_world_warp_present(u16 it);
/* Indoors: a unit counted from the room interior's north-west corner, "Row 3
 * of 4, column 2 of 4" (sizes=1) or "Row 3, column 2", "Entrance, 1 south of
 * row 4, ..." in the doorway. 0 outdoors or when the room has no clear
 * interior (callers fall back to the 16 by 16 grid). */
int  pca_world_room_pos_text(int ux, int uz, int sizes, char* out, int size);
/* Step from a unit the player stands on although it can't be stood on (the
 * low corner of a slanted unit) to its neighbour in dir4: one corner of the
 * shared edge at the player's height y on both sides (nav's start unit). */
int  pca_world_can_leave(int ux, int uz, int dir4, float y);

/* ------------------------------------------------------------------------- */
/* nav: pathfinding / movement (pc_access_nav.c)                             */
/* ------------------------------------------------------------------------- */

/* Diagonal step along a diagonal wooden bridge deck (world): 1 when moving
 * from (ux,uz) by (sx,sz) (each -1/+1) is legal although the L-shaped detour
 * is not, because the step passes bridge corner units on their deck half. */
int  pca_world_bridge_diag(int ux, int uz, int sx, int sz);
/* Name the last "Arrived[ near], X" spoke (nav), "" when none; the facing
 * reader uses it to avoid naming the same thing twice. */
const char* pca_nav_arrival_name(void);

/* Start walking to a unit. adjacent=1 stops on the nearest walkable neighbour
 * and faces the target. Returns 0 (and speaks why) if no path. */
int  pca_nav_walk_to(int ux, int uz, int adjacent, const char* label);
/* Walk onto a unit (adjacent=0), then turn to face yaw (0 = south, 0x4000 =
 * east) before "Arrived": a fishing spot, where the cast lands ahead. */
int  pca_nav_walk_to_facing(int ux, int uz, s16 yaw, const char* label);
/* As pca_nav_walk_to, but a route of at most quiet_len steps starts without
 * "Walking to X" (a short re-plan after the target moved: only "Arrived"). */
int  pca_nav_walk_to_quiet(int ux, int uz, int adjacent, const char* label, int quiet_len);
/* The next walk started keeps out of world radius r around (x, z) where a
 * detour allows (a tree bug's trunk, whose stress grows with every step taken
 * near it, ac_insect_move.c_inc). Only that walk; r <= 0 clears it. */
void pca_nav_avoid_next(float x, float z, float r);
void pca_nav_cancel(const char* reason);   /* NULL = silent */
int  pca_nav_active(void);
/* Walking distance in tiles from the player (-1 unreachable); uses a cached flood fill. */
int  pca_nav_path_distance(int ux, int uz);
/* "3 north, 2 east" style offset text (player-relative, camera fixed north). */
void pca_describe_offset(int dx, int dz, char* out, int size);
int  pca_nav_step_mode(void);

/* ------------------------------------------------------------------------- */
/* Virtual pad (core). Requests are made from module updates; core applies    */
/* them identically to both PADRead calls of the next frame.                  */
/* Buttons are GC PAD_BUTTON_* / PAD_TRIGGER_* bits (dolphin/pad.h).          */
/* ------------------------------------------------------------------------- */

void pca_pad_press(u16 buttons, int frames);    /* queued; a released frame precedes each press */
void pca_pad_set_stick(int active, s8 x, s8 y); /* main stick override until cleared (active=0) */
void pca_pad_clear(void);                       /* drop queued presses and stick override */
int  pca_pad_user_stick(void);                  /* real stick/movement keys held this frame */
void pca_pad_user_stick_xy(int* x, int* y);     /* raw main stick of the player (before overrides) */
u16  pca_pad_user_buttons(void);                /* real buttons held this frame */
u16  pca_pad_user_pressed(void);                /* real buttons newly pressed this frame */

/* ------------------------------------------------------------------------- */
/* tracker (pc_access_tracker.c)                                             */
/* ------------------------------------------------------------------------- */

void pca_tracker_invalidate(void);          /* rescan next frame (scene change, FG change) */
/* 1 while the tracker lines the player up after an End walk (its push or
 * turn ends with how to use the target); the facing reader waits. */
int  pca_tracker_lining_up(void);
/* 1 when the tracker said a "Press Space ..." line at or after ticks t. */
int  pca_tracker_hinted_since(Uint32 t);
/* nav asks this right before "Arrived[, X]": 1 when the tracker says what
 * happened instead this same frame (the bug flew off, the character moved
 * or is walked to again), so nav stays quiet. */
int  pca_tracker_arrival_quiet(void);

/* ------------------------------------------------------------------------- */
/* mech (pc_access_mech.c)                                                   */
/* ------------------------------------------------------------------------- */

/* What a fishing cast from world (x, y, z) facing yaw would do, with the game's own
 * water test and fish notice test. Writes a short phrase ("Cast lands in the river.
 * Medium shadow, 1 north of where it lands, facing it, in range") when out != NULL. */
enum {
    PCA_CAST_NONE = 0,  /* not in a play scene / indoors */
    PCA_CAST_DRY,       /* the cast fails: no water 100 units ahead */
    PCA_CAST_WATER,     /* lands in water, no shadow within 4 tiles of it */
    PCA_CAST_SCARE,     /* the splash would scare the nearest shadow */
    PCA_CAST_SEEN,      /* the nearest shadow would notice the bobber */
    PCA_CAST_UNSEEN,    /* the nearest shadow would not notice it (too far / not in front) */
};
int  pca_mech_cast_predict(float x, float y, float z, s16 yaw, char* out, int size);
/* The unit a shovel press would act on (the game's pick of the 8 neighbours by angle,
 * so it can be diagonal). 0 when no shovel is in hand or not outdoors. */
int  pca_mech_scoop_unit(int* ux, int* uz);
/* 1 for 3 s after mech itself named what is now on unit (ux, uz) (field units
 * outdoors, room units indoors): "Buried a fossil", "Planted a cherry sapling",
 * "Placed classic chair 1 north" (every unit of the piece), "Put college rule on
 * the classic table", "Axe landed 1 west". The facing reader should skip its own
 * automatic read of that unit then ("Buried spot", "Classic chair"), keeping the
 * key as said so it does not come later. */
int  pca_mech_unit_named(int ux, int uz);

/* ------------------------------------------------------------------------- */
/* hooks called from game / PC code                                          */
/* ------------------------------------------------------------------------- */

void pca_on_sys_se(u16 se_id);              /* src/audio.c sAdo_SysTrgStart tap (menu module) */
void pca_on_rumble(int on);                 /* pc_pad.c PADControlMotor (mech module) */
void pca_on_fg_changed(int ux, int uz);     /* FG write hook in m_field_info.c (world; forwards to tracker) */
void pca_dialog_on_load(int msg_no);        /* m_msg_main.c_inc mMsg_LoadMsgData hook (dialog) */

/* script/test harness (pc_access_script.c) */
void pca_script_load(const char* path);
void pca_script_update(const PCAFrame* f);
void pca_script_on_speech(const char* text);
int  pca_script_active(void);
void pca_dispatch_action(int action);           /* run a hotkey action as if pressed */

/* ------------------------------------------------------------------------- */
/* Module entry points (each module implements its own trio)                 */
/* ------------------------------------------------------------------------- */

#define PCA_MODULE(name)                                   \
    void pca_##name##_init(void);                          \
    void pca_##name##_update(const PCAFrame* f);           \
    int  pca_##name##_action(int action, const PCAFrame* f)

PCA_MODULE(pcmenu);   /* PC pause + settings menus (pc_access_pcmenu.c) */
PCA_MODULE(scenes);   /* title/intro/save/NES (pc_access_scenes.c) */
PCA_MODULE(editor);
PCA_MODULE(menu);
PCA_MODULE(menu2);
PCA_MODULE(dialog);
PCA_MODULE(nav);
PCA_MODULE(tracker);
PCA_MODULE(mech);
PCA_MODULE(world);
PCA_MODULE(info);

/* Submenu routing: menu module owns dispatch; these report whether another
 * module narrates a given mSM_OVL_* type. */
int  pca_editor_handles(int menu_type);
int  pca_menu2_handles(int menu_type);

/* Part-time job: the single description of the current step (scenes owns the
 * wording; info's O key and any F1 text use it so they never disagree).
 * Writes "" and returns 0 when no job is active. */
int  pca_scenes_job_text(char* out, int size);

/* Dialogue state for other modules (e.g. scenes, mech). */
int  pca_dialog_active(void);
const char* pca_dialog_last_text(void);     /* last spoken page text, UTF-8 */

#ifdef __cplusplus
}
#endif

#endif /* PC_ACCESS_INTERNAL_H */
