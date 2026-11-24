/* pc_access_scenes.c - Narration for the non-gameplay flow: Nintendo logo,
 * title screen and its PC menu, first-time setup / player select / save
 * screens, the train ride with Rover, arrival in town (Tom Nook, choosing a
 * house), part-time job steps, NES games and returning to the title.
 *
 * Everything is polled once per frame from game state (actor fields, demo
 * clip, quest data); nothing here writes game state.
 */
#include "pc_access_internal.h"
#include "pc_settings.h"
#include "pc_settings_menu.h"
#include "pc_pause_menu.h"
#include "pc_keybindings.h"

#include <ctype.h>

#include "game.h"
#include "m_play.h"
#include "m_actor.h"
#include "m_common_data.h"
#include "m_event.h"
#include "m_scene_table.h"
#include "m_trademark.h"
#include "m_demo.h"
#include "m_quest.h"
#include "m_private.h"
#include "m_player.h"
#include "m_name_table.h"
#include "m_msg.h"
#include "m_npc.h"
#include "m_soncho.h"
#include "m_house.h"
#include "m_field_info.h"
#include "m_field_make.h"
#include "m_collision_bg.h"
#include "ac_my_room.h"
#include "ac_animal_logo.h"
#include "ac_intro_demo.h"
#include "ac_structure.h"
#include "ac_npc_p_sel.h"
#include "ac_npc_p_sel2.h"
#include "ac_npc_rtc.h"
#include "ac_npc_restart.h"
#include "ac_npc_guide.h"
#include "ac_npc_guide2.h"

/* File-local enums copied from the decomp (values must match). */

/* src/actor/npc/ac_npc_p_sel.c:16 */
enum { NPS_TALK_CHK_SETUP_SOUND, NPS_TALK_SETUP_SOUND, NPS_TALK_SETUP_VOICE, NPS_TALK_CONFIRM_INPUT_DATA,
       NPS_TALK_CONFIRM_INPUT_DATA2, NPS_TALK_SETUP_YURE, NPS_TALK_WAIT };

/* src/actor/npc/ac_npc_restart.c:12,22 */
enum { NRST_THINK_START, NRST_THINK_TITLE, NRST_THINK_DOOR, NRST_THINK_WAIT };
enum { NRST_TALK_SELECT, NRST_TALK_BEFORE_SAVE, NRST_TALK_SAVE, NRST_TALK_SELECT2, NRST_TALK_SELECT3,
       NRST_TALK_BEFORE_INIT, NRST_TALK_INIT, NRST_TALK_WAIT_END };

/* src/actor/ac_intro_demo.c:12 */
enum { ID_ACT_FIRST_SET, ID_ACT_TRAIN_BIRTH_WAIT, ID_ACT_RIDE_TRAIN, ID_ACT_RIDE_OFF_PLAYER, ID_ACT_WALK_ONE_UNIT,
       ID_ACT_GO_OUT_OF_STATION, ID_ACT_BIRTH_RCN_GUIDE, ID_ACT_FIRST_TALK_END_WAIT, ID_ACT_WALK_AFTER_RCN_GUIDE,
       ID_ACT_IN_HOUSE, ID_ACT_DECIDE_HOUSE, ID_ACT_RETIRE_RCN_GUIDE_WAIT, ID_ACT_FIRST_JOB };

/* ------------------------------------------------------------------------- */
/* State                                                                     */
/* ------------------------------------------------------------------------- */

static int s_prev_class = PCA_GAME_NONE;
static int s_last_play_scene = -1;   /* last play scene seen; survives trademark / NES */
static int s_scene_from = -1;        /* play scene before the current one */
static u32 s_scene_frames = 0;       /* frames in this play instance */
static Uint32 s_scene_ticks = 0;     /* SDL ticks when this play instance started */
static int s_prev_fade = 0;

/* trademark */
static int s_tm_stage = -1;

/* title */
static int s_title_fresh = 0;        /* this title visit is not a demo loop */
static int s_title_intro_said = 0;
static int s_title_menu_said = 0;    /* menu announced for this logo instance */
static int s_title_action = -1;
static int s_title_sel = -1;
static int s_title_opts = 0;
static int s_title_refused = 0;
static int s_title_user_active = 0;  /* a button was pressed during this title visit */
static int s_title_last_sel = 0;     /* last announced selection (across demo loops) */
static int s_title_hint_given = 0;   /* once per run */

/* scene NPCs (player select / save / train) */
static int s_scene_intro_said = 0;
static int s_npc_talk = -1;
static int s_npc_think = -1;
static int s_npc_flag = -1;
static int s_guide_action = -1;

/* arrival in town */
static int s_intro_action = -1;
static int s_house_near = -1;
static int s_house_ready = 0;        /* in the door's A window (distance + facing) */
static int s_house_explained = 0;    /* full house-choice explanation given (this intro) */
static int s_house_explain_pending = 0;
static Uint32 s_house_quiet_ms = 0;  /* time the player has stayed free with no message */

/* The game runs one update per rendered frame (Max FPS up to 360), so waits
 * are measured in milliseconds, not frames. */
static Uint32 s_prev_ticks = 0;
static Uint32 s_frame_ms = 0;        /* this frame's length, capped */

/* misc per scene */
static int s_nes_closed_pending = 0; /* "NES game closed" after the location announcement */
static int s_reset_demo_said = 0;    /* Mr. Resetti cutscene announced */

/* Frames to wait after a scene starts before queuing cutscene beats, so the
 * world module's interrupting location announcement does not cut them off. */
#define SCENE_SETTLE_FRAMES 3

/* part-time job */
static int s_job_active = 0;
static int s_job_kind = -1;
static int s_job_fin = -1;
static int s_job_unmet = -1;         /* introductions: people still to meet when last told */
static int s_job_who_kind = -1;      /* step whose recipient name is cached below */
static char s_job_who[64];           /* recipient, kept after the game clears it */

/* Gyroid messages (ac_haniwa_move.c_inc): 2350 refuses to save during the
 * part-time job until a villager has been met (aHNW_MSG_NEED_FRIEND, no
 * choice follows); 2349 "Please enter the house" waits for a press, then the
 * game walks the player in (aHNW_pl_approach_door) and scene 34 starts. */
#define GYROID_MSG_ENTER_HOUSE 2349
#define GYROID_MSG_NEED_FRIEND 2350
static int s_gyroid_msg = 0;         /* one of the above, seen in the open window */
static int s_gyroid_refused = 0;     /* the refusal was explained; say when saving works */

/* A cue that belongs after a dialogue page (a choice was just confirmed and
 * the next page is spoken in the same frame, interrupting when the player
 * pressed a button). Spoken queued once that page has been read out. */
static char s_cue[320];
static char s_cue_after[160];        /* pca_dialog_last_text() when the cue was made */
static Uint32 s_cue_ticks = 0;

/* nav's F1 help (look cursor, step mode) is asked after this module's, so
 * mirror when it applies: right after those keys were used */
#define NAV_CURSOR_HELP_MS 20000     /* pc_access_nav.c CURSOR_HELP_MS */
#define NAV_STEP_HELP_MS   8000      /* pc_access_nav.c STEP_HELP_MS */
static Uint32 s_cur_used_ticks = 0;
static int s_cur_ux, s_cur_uz, s_cur_dir, s_cur_scene;
static Uint32 s_step_used_ticks = 0;

/* station exit (intro step GO_OUT_OF_STATION) */
static Uint32 s_station_idle_ms = 0;   /* free, not moving, no stick */
static Uint32 s_station_push_ms = 0;   /* stick held without getting anywhere */
static float s_station_ax = 0.0f, s_station_az = 0.0f; /* where the player was last seen moving */
static int s_station_reminders = 0;    /* reminders given since the player last moved */
static int s_station_blocked_said = 0; /* "blocked" hint given at this spot */

/* ------------------------------------------------------------------------- */
/* Helpers                                                                   */
/* ------------------------------------------------------------------------- */

/* Spoken name of a keyboard binding; SDL calls Enter "Return". */
static const char* key_name(PCInputCode code) {
    const char* n = pc_input_code_name(code);
    if (!n || !n[0]) {
        return "unbound";
    }
    if (strcmp(n, "Return") == 0) {
        return "Enter";
    }
    return n;
}

static ACTOR* find_actor(const PCAFrame* f, s16 profile, int part) {
    if (f->play == NULL) {
        return NULL;
    }
    return Actor_info_name_search(&f->play->actor_info, profile, part);
}

static void npc_name(ACTOR* a, char* out, int size) {
    out[0] = '\0';
    if (a != NULL) {
        pca_text_npc_name(out, size, (struct actor_s*)a);
    }
    if (!out[0]) {
        snprintf(out, size, "a villager");
    }
}

/* The screen's name as the location key (G) says it, so the entry line, F1
 * and G agree (pc_access_world.c scene names). */
static const char* screen_name(int scene, const char* fallback) {
    const char* n = pca_scene_name(scene);
    return (n == NULL || !n[0] || strcmp(n, "Unknown place") == 0) ? fallback : n;
}

/* Queues a cue to be spoken after the dialogue page that comes with it (see
 * s_cue). Several cues in a row are joined. */
static void cue_say(const char* text) {
    int n = (int)strlen(s_cue);

    if (text == NULL || !text[0]) {
        return;
    }
    if (n == 0) {
        snprintf(s_cue_after, sizeof(s_cue_after), "%s", pca_dialog_last_text());
        s_cue_ticks = g_pca.ticks;
        snprintf(s_cue, sizeof(s_cue), "%s", text);
    } else if (n < (int)sizeof(s_cue) - 2) {
        snprintf(s_cue + n, sizeof(s_cue) - n, " %s", text);
    }
}

/* Speaks the pending cue once the page that came with it has been read out
 * (the dialogue module, which updates after this one, spoke a new page), or
 * when no page comes. Queued, so it never cuts the page off. */
static void cue_flush(const PCAFrame* f) {
    Uint32 age;
    int page_said;

    if (!s_cue[0]) {
        return;
    }
    age = f->ticks - s_cue_ticks;
    page_said = strncmp(pca_dialog_last_text(), s_cue_after, sizeof(s_cue_after) - 1) != 0;
    if (page_said || (!f->msg_open && age >= 300) || age >= 2000) {
        pca_say(s_cue, 0);
        pca_log("scenes: cue after page (%s): %s", page_said ? "page read" : "timeout", s_cue);
        s_cue[0] = '\0';
    }
}

static void reset_scene_trackers(void) {
    s_gyroid_msg = 0;
    s_scene_intro_said = 0;
    s_npc_talk = -1;
    s_npc_think = -1;
    s_npc_flag = -1;
    s_guide_action = -1;
    s_intro_action = -1;
    s_house_near = -1;
    s_house_ready = 0;
    s_house_explain_pending = 0;
    s_house_quiet_ms = 0;
    s_nes_closed_pending = 0;
    s_reset_demo_said = 0;
    s_title_intro_said = 0;
    s_title_menu_said = 0;
    s_title_action = -1;
    s_title_sel = -1;
    s_title_opts = 0;
    s_title_user_active = 0;
}

/* ------------------------------------------------------------------------- */
/* NES (famicom_emu game class)                                              */
/* ------------------------------------------------------------------------- */

/* English titles by Common_Get(current_famicom_rom) - 1. Ids 1-19 follow the
 * NES furniture order (src/furniture/ac_famicom_common.c fFC_game_table and
 * its texture names: cl bf dk sa pb t g po bb cl d3 d2 so eb wm ic mb sm zl);
 * 20 is the disk-system Zelda (ac_hayakawa_famicom.c). Card games are <= 0. */
static const char* const s_nes_names[] = {
    "Clu Clu Land", "Balloon Fight", "Donkey Kong", "Donkey Kong Jr. Math", "Pinball", "Tennis", "Golf",
    "Punch-Out!!", "Baseball", "Clu Clu Land D", "Donkey Kong 3", "Donkey Kong Jr.", "Soccer", "Excitebike",
    "Wario's Woods", "Ice Climber", "Mario Bros.", "Super Mario Bros.", "The Legend of Zelda",
    "The Legend of Zelda",
};

/* Title of the running NES game, NULL for memory-card games or unknown ids. */
static const char* nes_name(void) {
    int rom = Common_Get(current_famicom_rom);

    if (rom >= 1 && rom <= (int)(sizeof(s_nes_names) / sizeof(s_nes_names[0]))) {
        return s_nes_names[rom - 1];
    }
    return NULL;
}

static void announce_nes_start(void) {
    int rom = Common_Get(current_famicom_rom);
    const char* name = nes_name();

    /* the exit combo is an exact match (famicom_emu.c:96-103): no other key may be held */
    pca_sayf(PCA_F_INTERRUPT, "NES game%s%s. The game itself is not narrated. To quit, press %s, %s and %s together, "
             "with no other keys held.", name ? ": " : "", name ? name : "", key_name(g_pc_keybindings.l),
             key_name(g_pc_keybindings.r), key_name(g_pc_keybindings.z));
    pca_log("scenes: NES start rom=%d", rom);
}

/* ------------------------------------------------------------------------- */
/* Trademark (Nintendo logo)                                                  */
/* ------------------------------------------------------------------------- */

static void update_trademark(const PCAFrame* f) {
    GAME_TRADEMARK* tm = (GAME_TRADEMARK*)f->game;
    int stage;

    if (tm == NULL) {
        return;
    }
    stage = tm->stage;
    if (stage != s_tm_stage) {
        /* stage 2 = logo fading in. Stay quiet between title-demo loops. */
        if (stage == 2 && s_last_play_scene != SCENE_TITLE_DEMO) {
            pca_say("Nintendo.", 0);
        }
        pca_log("scenes: trademark stage %d", stage);
        s_tm_stage = stage;
    }
}

/* ------------------------------------------------------------------------- */
/* Title screen (SCENE_TITLE_DEMO + ANIMAL_LOGO actor)                        */
/* ------------------------------------------------------------------------- */

#ifdef PC_ENHANCEMENTS
static const char* const s_title_labels[3] = { "Start Game", "Options", "Quit Game" };

static void title_item(int sel, char* buf, int size) {
    if (sel < 0 || sel > 2) {
        sel = 0;
    }
    snprintf(buf, size, "%s, %d of 3", s_title_labels[sel], sel + 1);
}

static void title_context(int sel, char* buf, int size) {
    char item[64];
    title_item(sel, item, sizeof(item));
    snprintf(buf, size, "Title menu: %s. %s and %s choose, %s or %s selects.", item,
             key_name(g_pc_keybindings.stick_up), key_name(g_pc_keybindings.stick_down),
             key_name(g_pc_keybindings.start), key_name(g_pc_keybindings.a));
}
#endif

static void update_title(const PCAFrame* f) {
    ANIMAL_LOGO_ACTOR* logo = (ANIMAL_LOGO_ACTOR*)find_actor(f, mAc_PROFILE_ANIMAL_LOGO, ACTOR_PART_BG);
    u16 pressed = f->game ? f->game->pads[0].on.button : 0;
    int action;

    if (logo == NULL) {
        return;
    }
    action = logo->action;
    if (pressed) {
        s_title_user_active = 1;
    }

    /* intro once per title visit (not on every 60 s demo loop) */
    if (s_title_fresh && !s_title_intro_said && action <= aAL_ACTION_START_KEY_CHK_START) {
        pca_sayf(0, "Title screen. Press %s.", key_name(g_pc_keybindings.start));
        s_title_intro_said = 1;
        pca_log("scenes: title intro");
    }

#ifdef PC_ENHANCEMENTS
    {
        char item[64], ctx[256];
        int sel = logo->pc_menu_sel;
        int opts = logo->pc_options_open;
        int menu = (action == aAL_ACTION_GAME_START) && !opts;

        if (s_title_action < 0) {
            s_title_refused = logo->pc_unused[0]; /* baseline for this logo instance */
        }

        if (menu) {
            title_item(sel, item, sizeof(item));
            if (!s_title_menu_said) {
                /* announce on a fresh visit, after user input, or when a demo
                 * loop reset a selection the user had moved */
                if (s_title_fresh || s_title_user_active || s_title_last_sel != sel) {
                    if (!s_title_hint_given || pca_verbosity() >= 2) {
                        pca_sayf(s_title_intro_said ? 0 : PCA_F_INTERRUPT, "Title menu. %s. %s and %s choose, %s selects.",
                                 item, key_name(g_pc_keybindings.stick_up), key_name(g_pc_keybindings.stick_down),
                                 key_name(g_pc_keybindings.start));
                        s_title_hint_given = 1;
                    } else {
                        pca_sayf(s_title_intro_said ? 0 : PCA_F_INTERRUPT, "Title menu. %s", item);
                    }
                    s_title_last_sel = sel;
                }
                s_title_menu_said = 1;
                pca_log("scenes: title menu visible sel=%d", sel);
            } else if (s_title_opts && !opts) {
                /* back from Options: queue after the settings result */
                pca_say(item, 0);
                s_title_last_sel = sel;
            } else if (sel != s_title_sel) {
                pca_say(item, PCA_F_INTERRUPT);
                s_title_last_sel = sel;
            }
            title_context(sel, ctx, sizeof(ctx));
            pca_set_context_text(ctx);
        }

        if (logo->pc_unused[0] != s_title_refused) {
            pc_access_cue(PC_ACCESS_CUE_FAIL, 0.0f);
            if (logo->pc_unused[1] == 2) {
                pca_say("Not ready yet. The demo is ending; try again in a moment.", PCA_F_INTERRUPT);
            } else {
                pca_say("Not ready yet", PCA_F_INTERRUPT);
            }
            pca_log("scenes: title start refused (%d)", logo->pc_unused[1]);
            s_title_refused = logo->pc_unused[0];
        }

        s_title_sel = sel;
        s_title_opts = opts;
    }
#else
    if (action == aAL_ACTION_GAME_START && !s_title_menu_said) {
        pca_sayf(0, "Press %s to start.", key_name(g_pc_keybindings.start));
        s_title_menu_said = 1;
    }
#endif

    if (action != s_title_action) {
        if (action == aAL_ACTION_FADE_OUT_START) {
            pca_say("Starting game.", PCA_F_INTERRUPT);
        }
        pca_log("scenes: title logo action %d -> %d", s_title_action, action);
        s_title_action = action;
    }
}

/* ------------------------------------------------------------------------- */
/* Setup / player select / save screens                                      */
/* ------------------------------------------------------------------------- */

/* Scene 19: K.K. Slider, first-time setup (no save). */
static void update_psel(const PCAFrame* f) {
    NPC_P_SEL_ACTOR* a = (NPC_P_SEL_ACTOR*)find_actor(f, mAc_PROFILE_NPC_P_SEL, ACTOR_PART_NPC);
    const char* cue = NULL;

    if (a == NULL) {
        return;
    }
    if (s_npc_talk >= 0 && a->talk_idx != s_npc_talk) {
        switch (a->talk_idx) {
            case NPS_TALK_SETUP_SOUND:         cue = "Sound setting"; break;
            case NPS_TALK_SETUP_VOICE:         cue = "Voice setting"; break;
            case NPS_TALK_CONFIRM_INPUT_DATA:  cue = "Confirm settings"; break;
            case NPS_TALK_SETUP_YURE:          cue = "Rumble setting"; break;
            default: break;
        }
        if (cue) {
            cue_say(cue);
        }
        pca_log("scenes: p_sel talk %d -> %d", s_npc_talk, a->talk_idx);
    }
    s_npc_talk = a->talk_idx;

    if (s_npc_flag == 0 && a->talk_end_flag) {
        cue_say("Setup done. Starting a new town.");
        pca_log("scenes: p_sel talk ended");
    }
    s_npc_flag = a->talk_end_flag ? 1 : 0;
}

/* Scene 27: a villager asks who is playing (save exists). */
static void update_psel2(const PCAFrame* f) {
    NPC_P_SEL2_ACTOR* a = (NPC_P_SEL2_ACTOR*)find_actor(f, mAc_PROFILE_NPC_P_SEL2, ACTOR_PART_NPC);
    const char* cue = NULL;
    char name[64];

    if (!s_scene_intro_said) {
        const char* screen = screen_name(SCENE_PLAYERSELECT_2, "Start menu");
        if (a != NULL) {
            npc_name((ACTOR*)a, name, sizeof(name));
            pca_sayf(0, "%s. %s is here.", screen, name);
            s_scene_intro_said = 1;
        } else if (f->ticks - s_scene_ticks > 2000) {
            pca_sayf(0, "%s.", screen);
            s_scene_intro_said = 1;
        }
    }
    if (a == NULL) {
        return;
    }
    if (s_npc_talk >= 0 && a->talk_idx != s_npc_talk) {
        /* talk_idx values: src/actor/npc/ac_npc_p_sel2.c:16. Only the first
         * step of each multi-step branch gets a cue. */
        switch (a->talk_idx) {
            case 0:  cue = "Rumble setting"; break;
            case 1:  cue = "Sound setting"; break;
            case 2:  cue = "Voice setting"; break;
            case 5:  cue = "Options"; break;
            case 6:  cue = "More options"; break;
            case 7:  cue = "Erase town"; break;
            case 9:  cue = "Erase a resident"; break;
            case 13: cue = "Erase travel data"; break;
            case 16: cue = "Set the clock"; break;
            case 19: cue = "Who's playing?"; break;
            case 23: cue = "Loading your game"; break;
            case 24:
            case 25: cue = "Arriving as a visitor"; break;
            case 26: cue = "Moving in as a new resident"; break;
            default: break;
        }
        if (cue) {
            cue_say(cue);
        }
        pca_log("scenes: p_sel2 talk %d -> %d", s_npc_talk, a->talk_idx);
    }
    s_npc_talk = a->talk_idx;
}

/* Scene 28: save data or clock problem (K.K. Slider). */
static void update_rtc(const PCAFrame* f) {
    NPC_RTC_ACTOR* a = (NPC_RTC_ACTOR*)find_actor(f, mAc_PROFILE_NPC_RTC, ACTOR_PART_NPC);

    if (!s_scene_intro_said) {
        pca_say("There is a problem with the save data or the clock. K.K. Slider will help you.", 0);
        s_scene_intro_said = 1;
    }
    if (a != NULL && a->talk_idx != s_npc_talk) {
        pca_log("scenes: rtc talk %d -> %d (think %d)", s_npc_talk, a->talk_idx, a->think_idx);
        s_npc_talk = a->talk_idx;
    }
}

/* Scene 34: save and quit / continue (a villager). */
static void update_restart(const PCAFrame* f) {
    NPC_RESTART_ACTOR* a = (NPC_RESTART_ACTOR*)find_actor(f, mAc_PROFILE_NPC_RESTART, ACTOR_PART_NPC);
    char name[64];
    int talk, think;

    if (!s_scene_intro_said) {
        const char* screen = screen_name(SCENE_PLAYERSELECT_SAVE, "Save menu");
        if (a != NULL) {
            npc_name((ACTOR*)a, name, sizeof(name));
            pca_sayf(0, "%s. %s is here.", screen, name);
            s_scene_intro_said = 1;
        } else if (f->ticks - s_scene_ticks > 2000) {
            pca_sayf(0, "%s.", screen);
            s_scene_intro_said = 1;
        }
    }
    if (a == NULL) {
        return;
    }
    talk = a->talk_idx;
    think = a->think_idx;
    if (s_npc_talk >= 0 && talk != s_npc_talk) {
        /* these come with the villager's next page: queue them after it */
        if (talk == NRST_TALK_BEFORE_SAVE) {
            cue_say(think == NRST_THINK_TITLE ? "Saving, then returning to the title screen."
                                              : "Saving, then continuing to play.");
        } else if (s_npc_talk == NRST_TALK_SAVE && talk == NRST_TALK_WAIT_END) {
            /* The save result has no page of its own: the next page waits
             * for a press (LockContinue, ac_npc_restart_talk.c_inc aNRST_save).
             * Say it now, cutting off the obsolete "don't turn the power off"
             * page, so a press cannot cut it off later. After Save & Continue
             * the save is marked as in play again (loading does the same):
             * closing the game without another Save & Quit brings Resetti. */
            if (think != NRST_THINK_TITLE && pca_verbosity() >= 1 && !g_pc_settings.disable_resetti) {
                pca_say("Game saved. Before you close the game later, save again and choose Save and Quit, or "
                        "Mr. Resetti comes.", PCA_F_INTERRUPT);
            } else {
                pca_say("Game saved.", PCA_F_INTERRUPT);
            }
            s_cue[0] = '\0'; /* "Saving, then ..." is out of date now */
        } else if (s_npc_talk == NRST_TALK_SAVE && (talk == NRST_TALK_SELECT2 || talk == NRST_TALK_SELECT3)) {
            pc_access_cue(PC_ACCESS_CUE_FAIL, 0.0f);
            pca_say("Save failed.", PCA_F_INTERRUPT);
            s_cue[0] = '\0';
        } else if (talk == NRST_TALK_WAIT_END && think == NRST_THINK_TITLE) {
            cue_say("Quitting without saving.");
        }
        pca_log("scenes: restart talk %d -> %d (think %d)", s_npc_talk, talk, think);
    }
    if (s_npc_think >= 0 && think != s_npc_think && think == NRST_THINK_DOOR && talk == NRST_TALK_SELECT2) {
        cue_say("Continuing without saving.");
    }
    s_npc_talk = talk;
    s_npc_think = think;
}

/* ------------------------------------------------------------------------- */
/* Train ride with Rover (scenes 15 and 16)                                  */
/* ------------------------------------------------------------------------- */

/* Wordless cutscene beats, keyed on the guide's action (ac_npc_guide.c:15). */
static const char* guide_beat(int action) {
    switch (action) {
        case 0:  return "The train door opens. A cat walks in.";
        case 10: return "Rover sits down across from you. The train leaves the tunnel.";
        case 19: return "Rover stands up and walks to the door.";
        case 24: return "Rover takes a phone call.";
        case 28: return "Rover comes back.";
        case 33: return "The train arrives at your new town.";
        default: return NULL;
    }
}

/* Same for the new-resident ride (ac_npc_guide2.c:15). */
static const char* guide2_beat(int action) {
    switch (action) {
        case 0:  return "The train door opens. A cat walks in.";
        case 4:  return "Rover sits down across from you.";
        case 14: return "Rover stands up and walks to the door.";
        case 19: return "Rover takes a phone call.";
        case 23: return "Rover comes back.";
        case 28: return "The train arrives in town.";
        default: return NULL;
    }
}

static void update_guide(const PCAFrame* f, int which) {
    int action;
    const char* beat;

    /* The world module names the place ("On the train", interrupting) on the
     * first frame; queue the beats after it. */
    if (s_scene_frames < SCENE_SETTLE_FRAMES) {
        return;
    }
    if (which == 1) {
        NPC_GUIDE_ACTOR* g = (NPC_GUIDE_ACTOR*)find_actor(f, mAc_PROFILE_NPC_GUIDE, ACTOR_PART_NPC);
        if (g == NULL) {
            return;
        }
        action = g->action;
        beat = guide_beat(action);
    } else {
        NPC_GUIDE2_ACTOR* g = (NPC_GUIDE2_ACTOR*)find_actor(f, mAc_PROFILE_NPC_GUIDE2, ACTOR_PART_NPC);
        if (g == NULL) {
            return;
        }
        action = g->action;
        beat = guide2_beat(action);
    }
    if (action != s_guide_action) {
        if (beat) {
            pca_say(beat, 0);
        }
        pca_log("scenes: guide%d action %d -> %d", which, s_guide_action, action);
        s_guide_action = action;
    }
}

/* ------------------------------------------------------------------------- */
/* Arrival in town: INTRO_DEMO (station, Tom Nook, choosing a house)         */
/* ------------------------------------------------------------------------- */

static const char* const s_house_dir[4] = { "north-west", "north-east", "south-west", "south-east" };
/* Facing needed to enter: west houses face south-east, east ones south-west (ac_my_house_move.c_inc:158). */
static const char* const s_house_face[4] = { "north-west", "north-east", "north-west", "north-east" };

static int house_free(int i) {
    return mPr_NullCheckPersonalID(&Save_Get(homes[i]).ownerID) ? 1 : 0;
}

static void house_owner(int i, char* out, int size) {
    pca_text_from_game(out, size, Save_Get(homes[i]).ownerID.player_name, PLAYER_NAME_LEN, PCA_TXT_TRIM);
    if (!out[0]) {
        snprintf(out, size, "someone");
    }
}

/* Door point of house i (where A works), from the MY_HOUSE structure actor
 * when loaded (returns 1), else the door-front table shared by
 * p_sel2/restart/haniwa (returns 0; close, but not the exact A point). */
static int house_door(const PCAFrame* f, int i, float* x, float* z) {
    static const float hx[4] = { 2128.0f, 2352.0f, 2128.0f, 2352.0f };
    static const float hz[4] = { 1488.0f, 1488.0f, 1768.0f, 1768.0f };
    ACTOR* a = NULL;

    if (f->play != NULL) {
        a = Actor_info_fgName_search(&f->play->actor_info, (mActor_name_t)(HOUSE0 + i), ACTOR_PART_ITEM);
    }
    if (a != NULL && a->id == mAc_PROFILE_MYHOUSE) {
        STRUCTURE_ACTOR* s = (STRUCTURE_ACTOR*)a;
        *x = s->arg0_f;
        *z = s->arg1_f;
        return 1;
    }
    *x = hx[i];
    *z = hz[i];
    return 0;
}

/* The game's own door test minus the A press (aMHS_check_player_sub,
 * ac_my_house_move.c_inc:161-190): within 40 units of the door point, on the
 * house side of a diagonal, facing between north and west (west houses, even
 * index) or between north and east (east houses). Pure arithmetic. */
static int house_door_ready(const PCAFrame* f, int i, float x, float z) {
    float sign = (i & 1) ? -1.0f : 1.0f;
    float dx = f->px - x;
    float dz = f->pz - z;
    u16 yaw = (u16)f->yaw;

    if (dx * dx + dz * dz >= 40.0f * 40.0f || dz + dx * sign >= 40.0f) {
        return 0;
    }
    if (i & 1) {
        return yaw > 0x4000 && yaw < 0x8000; /* east house: face north-east */
    }
    return yaw > 0x8000 && yaw < 0xC000;     /* west house: face north-west */
}

/* "W and A" for north-west, "W and D" for north-east. */
static void house_face_keys(int i, char* out, int size) {
    snprintf(out, size, "%s and %s", key_name(g_pc_keybindings.stick_up),
             key_name((i & 1) ? g_pc_keybindings.stick_right : g_pc_keybindings.stick_left));
}

/* tail: optional sentence appended after the free-house list (NULL for none). */
static void explain_houses(int full, int flags, const char* tail) {
    char buf[PC_ACCESS_SPEECH_MAX];
    int n = 0, free_n = 0;

    if (full) {
        n += snprintf(buf + n, sizeof(buf) - n,
                      "Choose a house. Four houses stand around you: north-west, north-east, south-west and "
                      "south-east; their doors face the path between them. Walk up to a front door: a chime "
                      "plays when you stand at the door facing it, then press %s to look inside. "
                      "You can't leave this area yet.", key_name(g_pc_keybindings.a));
    } else {
        n += snprintf(buf + n, sizeof(buf) - n, "Choose a house.");
    }
    for (int i = 0; i < 4 && n < (int)sizeof(buf) - 32; i++) {
        if (house_free(i)) {
            n += snprintf(buf + n, sizeof(buf) - n, "%s%s", free_n ? ", " : " Free: ", s_house_dir[i]);
            free_n++;
        }
    }
    if (free_n == 0 && n < (int)sizeof(buf) - 32) {
        n += snprintf(buf + n, sizeof(buf) - n, " No house is free.");
    } else if (n < (int)sizeof(buf) - 2) {
        n += snprintf(buf + n, sizeof(buf) - n, ".");
    }
    if (tail && tail[0] && n < (int)sizeof(buf) - 2) {
        snprintf(buf + n, sizeof(buf) - n, " %s", tail);
    }
    pca_say(buf, flags);
    pca_set_context_text(buf);
}

/* Which house door the player is near, spoken when it changes, plus a chime
 * when the player stands where A opens the door. */
#define HOUSE_NEAR_DIST  72.0f
#define HOUSE_LEAVE_DIST 96.0f  /* hysteresis: no repeats when pacing at the edge */

static void update_house_choice(const PCAFrame* f) {
    char owner[64], keys[64], buf[320];
    float dist2[4], door_x[4], door_z[4];
    int exact[4];
    int near = -1;
    float best = HOUSE_NEAR_DIST * HOUSE_NEAR_DIST;
    int ready;

    if (f->player == NULL || f->indoors) {
        s_house_near = -1;
        s_house_ready = 0;
        return;
    }
    for (int i = 0; i < 4; i++) {
        float x, z;
        exact[i] = house_door(f, i, &x, &z);
        door_x[i] = x;
        door_z[i] = z;
        dist2[i] = (f->px - x) * (f->px - x) + (f->pz - z) * (f->pz - z);
        if (dist2[i] < best) {
            best = dist2[i];
            near = i;
        }
    }
    /* keep the current house until the player is clearly away from it */
    if (near < 0 && s_house_near >= 0 && dist2[s_house_near] < HOUSE_LEAVE_DIST * HOUSE_LEAVE_DIST) {
        near = s_house_near;
    }

    /* chime when A would work at this door (only while the player can act) */
    ready = (near >= 0 && exact[near] && f->player_free) ? house_door_ready(f, near, door_x[near], door_z[near])
                                                         : 0;
    if (ready && !s_house_ready && near == s_house_near) {
        pc_access_cue(PC_ACCESS_CUE_ARRIVED, 0.0f);
        pca_log("scenes: at house %d door, facing it", near);
    }
    s_house_ready = ready && near == s_house_near;

    /* hold the announcement while Tom Nook talks or a menu is up */
    if (near == s_house_near || f->msg_open || f->menu_open || f->fading) {
        return;
    }
    s_house_near = near;
    s_house_ready = 0; /* re-chime after the announcement if already in place */
    if (near < 0) {
        return;
    }
    house_face_keys(near, keys, sizeof(keys));
    if (house_free(near)) {
        snprintf(buf, sizeof(buf), "%s house, free. Face %s (%s) at the door, wait for the chime and press %s to "
                 "look inside.", s_house_dir[near], s_house_face[near], keys, key_name(g_pc_keybindings.a));
    } else {
        house_owner(near, owner, sizeof(owner));
        snprintf(buf, sizeof(buf), "%s house, %s's. Face %s (%s) at the door and press %s to look inside.",
                 s_house_dir[near], owner, s_house_face[near], keys, key_name(g_pc_keybindings.a));
    }
    buf[0] = (char)toupper((unsigned char)buf[0]); /* capitalise the direction */
    pca_say(buf, PCA_F_AMBIENT | PCA_F_INTERRUPT);
    pca_set_context_text(buf);
    pca_log("scenes: near house %d (free=%d)", near, house_free(near));
}

/* ------------------------------------------------------------------------- */
/* Station exit route                                                        */
/* ------------------------------------------------------------------------- */
/* The player is handed control at A-3 unit (7.5, 5) and the step ends once
 * they are south of the gate line (aID_go_out_of_station). Straight south is
 * often blocked by trees or the slope, so plan the real way with the same
 * step test auto-walk uses: shortest, then fewest turns. */

#define ST_W 32
#define ST_H 16
#define ST_STATES (ST_W * ST_H * 4)

static const char* const s_dir_word[4] = { "south", "east", "north", "west" }; /* PCA_DIR_* */
static const int s_st_dx[4] = { 0, 1, 0, -1 };
static const int s_st_dz[4] = { 1, 0, -1, 0 };

static const char* dir_key(int d) {
    switch (d) {
        case PCA_DIR_S: return key_name(g_pc_keybindings.stick_down);
        case PCA_DIR_E: return key_name(g_pc_keybindings.stick_right);
        case PCA_DIR_N: return key_name(g_pc_keybindings.stick_up);
        default:        return key_name(g_pc_keybindings.stick_left);
    }
}

/* Plans from the player's unit to the nearest unit whose centre is past the
 * gate line. Writes "2 steps east with D, then 4 steps south with S" and the
 * goal unit; returns the number of steps, 0 when already there, -1 when no
 * way was found (out unchanged then). */
static int station_route(const PCAFrame* f, char* out, int size, int* gx, int* gz) {
    static s16 dist[ST_STATES];
    static s16 turns[ST_STATES];
    static s16 prev[ST_STATES];
    static s16 queue[ST_STATES];
    int fx0, fz0, fx1, fz1, x0, z0, gate_uz;
    int head = 0, tail = 0, best = -1;
    int legs_dir[16], legs_len[16], nlegs = 0, steps = 0, n = 0;
    int path[ST_W * ST_H];
    int plen = 0;

    if (f->player == NULL || !pca_world_field_bounds(&fx0, &fz0, &fx1, &fz1)) {
        return -1;
    }
    /* first unit whose centre is at or past aID_OUT_OF_STATION_Z_POS */
    gate_uz = (int)((aID_OUT_OF_STATION_Z_POS - 20.0f) / 40.0f + 0.999f);
    if (f->uz >= gate_uz) {
        return 0;
    }
    x0 = f->ux - ST_W / 2;
    z0 = f->uz - 4;
    if (x0 < fx0) x0 = fx0;
    if (z0 < fz0) z0 = fz0;
    if (gate_uz > z0 + ST_H - 1 || f->ux < x0 || f->ux >= x0 + ST_W) {
        return -1;
    }
    for (int i = 0; i < ST_STATES; i++) {
        dist[i] = -1;
    }
    /* state = (cell * 4 + direction moved into the cell); the start cell gets
     * all four so the first leg costs no turn */
    for (int d = 0; d < 4; d++) {
        int s = (((f->uz - z0) * ST_W + (f->ux - x0)) << 2) | d;
        dist[s] = 0;
        turns[s] = 0;
        prev[s] = -1;
        queue[tail++] = (s16)s;
    }
    while (head < tail) {
        int s = queue[head++];
        int cell = s >> 2, d0 = s & 3;
        int cx = x0 + cell % ST_W, cz = z0 + cell / ST_W;

        if (cz >= gate_uz) {
            if (best < 0 || dist[s] < dist[best] || (dist[s] == dist[best] && turns[s] < turns[best])) {
                best = s;
            }
            continue;
        }
        if (best >= 0 && dist[s] >= dist[best]) {
            continue;
        }
        for (int d = 0; d < 4; d++) {
            int nx = cx + s_st_dx[d], nz = cz + s_st_dz[d];
            int ns, nt;

            if (nx < x0 || nx >= x0 + ST_W || nz < z0 || nz >= z0 + ST_H || nx > fx1 || nz > fz1) {
                continue;
            }
            if (!pca_world_can_step(cx, cz, d)) {
                continue;
            }
            ns = ((((nz - z0) * ST_W) + (nx - x0)) << 2) | d;
            nt = turns[s] + ((dist[s] > 0 && d != d0) ? 1 : 0);
            if (dist[ns] < 0) {
                dist[ns] = (s16)(dist[s] + 1);
                turns[ns] = (s16)nt;
                prev[ns] = (s16)s;
                queue[tail++] = (s16)ns;
            } else if (dist[ns] == dist[s] + 1 && nt < turns[ns]) {
                turns[ns] = (s16)nt;
                prev[ns] = (s16)s;
            }
        }
    }
    if (best < 0) {
        return -1;
    }
    for (int s = best; s >= 0 && prev[s] >= 0 && plen < (int)(sizeof(path) / sizeof(path[0])); s = prev[s]) {
        path[plen++] = s & 3; /* direction moved into this cell, goal first */
    }
    for (int i = plen - 1; i >= 0; i--) {
        if (nlegs > 0 && legs_dir[nlegs - 1] == path[i]) {
            legs_len[nlegs - 1]++;
        } else if (nlegs < (int)(sizeof(legs_dir) / sizeof(legs_dir[0]))) {
            legs_dir[nlegs] = path[i];
            legs_len[nlegs] = 1;
            nlegs++;
        }
        steps++;
    }
    out[0] = '\0';
    for (int i = 0; i < nlegs && i < 4 && n < size - 1; i++) {
        n += snprintf(out + n, size - n, "%s%d step%s %s with %s", i ? ", then " : "", legs_len[i],
                      legs_len[i] == 1 ? "" : "s", s_dir_word[legs_dir[i]], dir_key(legs_dir[i]));
    }
    if (nlegs > 4 && n < size - 1) {
        snprintf(out + n, size - n, ", then keep going south");
    }
    *gx = x0 + (best >> 2) % ST_W;
    *gz = z0 + (best >> 2) / ST_W;
    return steps;
}

/* The intro is at the station-exit step (the player can walk). */
static int station_step(void) {
    mDemo_Clip_c* clip = Common_Get(clip).demo_clip;

    return clip != NULL && clip->type == mDemo_CLIP_TYPE_INTRO_DEMO && clip->demo_class != NULL &&
           ((INTRO_DEMO_ACTOR*)clip->demo_class)->action == ID_ACT_GO_OUT_OF_STATION;
}

/* "To leave the station: 2 steps east with D, then 4 steps south with S, or
 * press End to walk out." */
static void station_directions(const PCAFrame* f, const char* lead, char* out, int size) {
    char route[200];
    int gx, gz;
    int steps = station_route(f, route, sizeof(route), &gx, &gz);

    pca_log("scenes: station route from %d,%d: %d steps%s%s", f->ux, f->uz, steps, steps > 0 ? ", " : "",
            steps > 0 ? route : "");
    if (steps > 0) {
        snprintf(out, size, "%s%s, or press End to walk out.", lead, route);
    } else {
        /* no plan (End then stays the tracker's) */
        snprintf(out, size, "%swalk south with %s.", lead, key_name(g_pc_keybindings.stick_down));
    }
}

/* Reminders while the player has control at the station: after 20 s
 * standing still (at most 3 times until they move), and once at a spot
 * where they push against something for 1.5 s; never while walking. */
static void update_station(const PCAFrame* f) {
    char buf[320];
    float dx, dz;

    if (!f->player_free || f->player == NULL) {
        return;
    }
    dx = f->px - s_station_ax;
    dz = f->pz - s_station_az;
    if (pca_nav_active() || dx * dx + dz * dz > 20.0f * 20.0f) {
        /* walking (or auto-walking): not stuck, nothing to remind */
        s_station_ax = f->px;
        s_station_az = f->pz;
        s_station_idle_ms = 0;
        s_station_push_ms = 0;
        s_station_reminders = 0;
        s_station_blocked_said = 0;
        return;
    }
    if (pca_pad_user_stick()) {
        s_station_idle_ms = 0;
        s_station_push_ms += s_frame_ms;
        if (s_station_push_ms >= 1500 && !s_station_blocked_said) {
            station_directions(f, "Blocked here. From here: ", buf, sizeof(buf));
            pca_say(buf, PCA_F_AMBIENT | PCA_F_INTERRUPT);
            pca_set_context_text(buf);
            pca_log("scenes: station exit blocked at %d,%d", f->ux, f->uz);
            s_station_blocked_said = 1;
        }
        return;
    }
    s_station_push_ms = 0;
    s_station_idle_ms += s_frame_ms;
    if (s_station_idle_ms >= 20000 && s_station_reminders < 3) {
        s_station_idle_ms = 0;
        s_station_reminders++;
        station_directions(f, "To leave the station: ", buf, sizeof(buf));
        pca_say(buf, PCA_F_AMBIENT);
        pca_set_context_text(buf);
    }
}

static void update_intro(const PCAFrame* f) {
    mDemo_Clip_c* clip = Common_Get(clip).demo_clip;
    INTRO_DEMO_ACTOR* intro;
    int action;

    if (clip == NULL || clip->type != mDemo_CLIP_TYPE_INTRO_DEMO || clip->demo_class == NULL) {
        s_intro_action = -1;
        s_house_near = -1;
        if (!mEv_CheckFirstIntro()) {
            s_house_explained = 0;
        }
        return;
    }
    intro = (INTRO_DEMO_ACTOR*)clip->demo_class;
    action = intro->action;

    /* let the world module's location announcement go first (it interrupts) */
    if (s_scene_frames < SCENE_SETTLE_FRAMES) {
        return;
    }

    if (action != s_intro_action) {
        switch (action) {
            case ID_ACT_RIDE_TRAIN:
                pca_say("The train pulls into the station.", 0);
                break;
            case ID_ACT_RIDE_OFF_PLAYER:
                pca_say("You step off the train.", 0);
                break;
            case ID_ACT_GO_OUT_OF_STATION: {
                /* control is handed over here; Tom Nook only appears once the
                 * player is past the station gate */
                char buf[320];
                station_directions(f, "You can move now. To leave the station: ", buf, sizeof(buf));
                if (strlen(buf) + 32 < sizeof(buf)) {
                    strcat(buf, " Tom Nook is waiting outside.");
                }
                pca_say(buf, 0);
                pca_set_context_text(buf);
                s_station_ax = f->px;
                s_station_az = f->pz;
                s_station_idle_ms = 0;
                s_station_push_ms = 0;
                s_station_reminders = 0;
                s_station_blocked_said = 0;
                break;
            }
            case ID_ACT_BIRTH_RCN_GUIDE:
                if (s_intro_action == ID_ACT_GO_OUT_OF_STATION) {
                    pca_say("You walk out of the station.", 0);
                }
                break;
            case ID_ACT_FIRST_TALK_END_WAIT:
                pca_say("Tom Nook comes over to you.", 0);
                break;
            case ID_ACT_WALK_AFTER_RCN_GUIDE:
                pca_say("Tom Nook leads you to the houses.", 0);
                break;
            case ID_ACT_DECIDE_HOUSE:
                s_house_explain_pending = mEv_CheckFirstIntro() ? 1 : 0;
                s_house_near = -1;
                s_house_ready = 0;
                s_house_quiet_ms = 0;
                break;
            case ID_ACT_RETIRE_RCN_GUIDE_WAIT:
                pca_say("The house is yours. Tom Nook heads back to his store.", 0);
                break;
            default:
                break;
        }
        pca_log("scenes: intro action %d -> %d (house %d state %d)", s_intro_action, action, intro->house_idx,
                intro->player_intro_demo_state);
        s_intro_action = action;
    }

    if (action == ID_ACT_GO_OUT_OF_STATION) {
        update_station(f);
    }

    if (action == ID_ACT_DECIDE_HOUSE && mEv_CheckFirstIntro()) {
        /* Explain once Tom Nook has finished talking. His explanation is a
         * forced talk that opens a few frames after this action starts, so
         * wait for the player to stay free with no message for 0.75 s. */
        if (f->player_free && !f->msg_open && !f->menu_open && !f->fading) {
            s_house_quiet_ms += s_frame_ms;
        } else {
            s_house_quiet_ms = 0;
        }
        if (s_house_explain_pending && s_house_quiet_ms >= 750) {
            explain_houses(!s_house_explained, 0, NULL);
            s_house_explained = 1;
            s_house_explain_pending = 0;
        }
        if (!s_house_explain_pending) {
            update_house_choice(f);
        }
    }
}

/* Mr. Resetti's cutscene after a session ended without saving (RESET_DEMO
 * clip, queued from the player-select villager). His lines are dialogue; this
 * is the wordless entrance. */
static void update_reset_demo(const PCAFrame* f) {
    mDemo_Clip_c* clip = Common_Get(clip).demo_clip;

    if (s_reset_demo_said || s_scene_frames < SCENE_SETTLE_FRAMES) {
        return;
    }
    if (clip != NULL && clip->type == mDemo_CLIP_TYPE_RESET_DEMO && clip->demo_class != NULL) {
        pca_say("Mr. Resetti pops up in front of you.", 0);
        pca_log("scenes: reset demo");
        s_reset_demo_said = 1;
    }
}

/* ------------------------------------------------------------------------- */
/* Part-time job steps                                                       */
/* ------------------------------------------------------------------------- */

static int scene_is_menu_like(int scene) {
    switch (scene) {
        case SCENE_TITLE_DEMO:
        case SCENE_PLAYERSELECT:
        case SCENE_PLAYERSELECT_2:
        case SCENE_PLAYERSELECT_3:
        case SCENE_PLAYERSELECT_SAVE:
        case SCENE_START_DEMO:
        case SCENE_START_DEMO2:
        case SCENE_EVENT_ANNOUNCEMENT:
            return 1;
        default:
            return 0;
    }
}

static mQst_errand_c* first_job_errand(void) {
    Private_c* pr = Common_Get(now_private);

    if (pr == NULL) {
        return NULL;
    }
    for (int i = 0; i < mPr_ERRAND_QUEST_NUM; i++) {
        if (pr->errands[i].base.quest_type == mQst_QUEST_TYPE_ERRAND &&
            pr->errands[i].errand_type == mQst_ERRAND_TYPE_FIRST_JOB) {
            return &pr->errands[i];
        }
    }
    return NULL;
}

static int scene_is_store(int scene);
static int pocket_plants(void);

/* The step's recipient. The name is cached per step, so a finished delivery
 * still says "to Otis" if the game has cleared the recipient. */
static void job_recipient(mQst_errand_c* e, char* who, int size, const char* fallback) {
    who[0] = '\0';
    if (ITEM_NAME_GET_TYPE(e->recipient.npc_id) == NAME_TYPE_NPC) {
        pca_text_npc_name_id(who, size, e->recipient.npc_id);
    }
    if (who[0]) {
        snprintf(s_job_who, sizeof(s_job_who), "%s", who);
        s_job_who_kind = e->base.quest_kind;
    } else if (s_job_who_kind == e->base.quest_kind && s_job_who[0]) {
        snprintf(who, size, "%s", s_job_who);
    } else {
        snprintf(who, size, "%s", fallback);
    }
}

/* Has the player talked to this villager (the villager remembers them)? */
static int villager_met(Private_c* pr, Animal_c* a) {
    return mNpc_GetAnimalMemoryIdx(&pr->player_ID, a->memories, ANIMAL_MEMORY_NUM) != -1;
}

/* People the introductions step still needs: every villager must remember
 * the player and Tortimer must have been met (aQMgr_move_own_errand_hello:
 * mNpc_CheckFriendAllAnimal and mSC_check_ArbeitPlayer). Writes "Huggy, Otis
 * and Tortimer" and returns how many; out == NULL only counts (cheap enough
 * to poll every frame). Plain reads. */
static int unmet_people(char* out, int size) {
    Private_c* pr = Common_Get(now_private);
    Animal_c* a = Save_Get(animals);
    const char* names[ANIMAL_NUM_MAX + 1];
    char buf[ANIMAL_NUM_MAX][48];
    int count = 0, n = 0;

    if (out != NULL && size > 0) {
        out[0] = '\0';
    }
    if (pr == NULL) {
        return 0;
    }
    for (int i = 0; i < ANIMAL_NUM_MAX; i++, a++) {
        if (mNpc_CheckFreeAnimalPersonalID(&a->id) || ITEM_NAME_GET_TYPE(a->id.npc_id) != NAME_TYPE_NPC ||
            villager_met(pr, a)) {
            continue;
        }
        if (out == NULL) {
            count++;
            continue;
        }
        pca_text_npc_name_id(buf[count], sizeof(buf[count]), a->id.npc_id);
        if (!buf[count][0]) {
            snprintf(buf[count], sizeof(buf[count]), "a villager");
        }
        names[count] = buf[count];
        count++;
    }
    if (!mSC_check_ArbeitPlayer()) {
        if (out == NULL) {
            return count + 1;
        }
        names[count++] = "Tortimer";
    }
    if (out == NULL) {
        return count;
    }
    for (int i = 0; i < count && n < size - 1; i++) {
        n += snprintf(out + n, size - n, "%s%s", i == 0 ? "" : (i == count - 1 ? " and " : ", "), names[i]);
    }
    return count;
}

/* The gyroid refuses to save while the player's house has never been saved,
 * the part-time job is on and no villager has been met yet
 * (aHNW_decide_msg_idx_dance, ac_haniwa_move.c_inc:169). Plain reads. */
static int gyroid_save_blocked(void) {
    Private_c* pr = Common_Get(now_private);
    int pl = Common_Get(player_no);

    if (pr == NULL || pl < 0 || pl >= mPr_FOREIGNER || !mEv_CheckFirstJob()) {
        return 0;
    }
    return !Save_Get(homes[mHS_get_arrange_idx(pl)]).flags.has_saved &&
           mNpc_GetFriendAnimalNum(&pr->player_ID) == 0;
}

#define GYROID_RULE "The gyroid can't save yet: during your part-time job, talk to at least one villager first."

static void job_step_text(mQst_errand_c* e, char* out, int size) {
    char who[64], item[64];

    job_recipient(e, who, sizeof(who), "a villager");
    switch (e->base.quest_kind) {
        case mQst_ERRAND_FIRSTJOB_CHANGE_CLOTH:
            snprintf(out, size, "change into your work uniform");
            break;
        case mQst_ERRAND_FIRSTJOB_PLANT_FLOWER:
            /* done once no flower bag or sapling is left in the pockets
             * (aQMgr_move_own_errand_seed), wherever they were planted */
            snprintf(out, size, "plant the flower bags and saplings");
            break;
        case mQst_ERRAND_FIRSTJOB_DELIVER_FTR:
        case mQst_ERRAND_FIRSTJOB_DELIVER_CARPET:
        case mQst_ERRAND_FIRSTJOB_DELIVER_AXE:
        case mQst_ERRAND_FIRSTJOB_DELIVER_AXE2:
            item[0] = '\0';
            if (e->item != EMPTY_NO) {
                pca_text_item_name(item, sizeof(item), e->item);
            }
            snprintf(out, size, "deliver the %s to %s", item[0] ? item : "package", who);
            break;
        case mQst_ERRAND_FIRSTJOB_SEND_LETTER:
        case mQst_ERRAND_FIRSTJOB_SEND_LETTER2:
            snprintf(out, size, "write a letter to %s and post it", who);
            break;
        case mQst_ERRAND_FIRSTJOB_POST_NOTICE:
            snprintf(out, size, "post a message on the bulletin board");
            break;
        case mQst_ERRAND_FIRSTJOB_INTRODUCTIONS:
            snprintf(out, size, "introduce yourself to every villager");
            break;
        case mQst_ERRAND_FIRSTJOB_OPEN:
            snprintf(out, size, "ask a villager if they need help");
            break;
        case mQst_ERRAND_FIRSTJOB_START:
        default:
            snprintf(out, size, "go and see Tom Nook at his store");
            break;
    }
}

/* The one description of the current part-time job step, shared with info's
 * O key and every F1 / automatic text here: a clause starting lower case,
 * without a "Part-time job" prefix or a final period, for example
 *   "plant the flower bags and saplings anywhere outdoors in town, 10 left;
 *    Tom Nook asked for them around his store"
 *   "deliver the saw horse to Otis, done; report back to Tom Nook"
 *   "introduce yourself to every villager and to Tortimer, the mayor; still
 *    to meet: Huggy, Otis and Tortimer"
 * Writes "" and returns 0 when no job is active. */
int pca_scenes_job_text(char* out, int size) {
    mQst_errand_c* e;
    char step[128], who[64], unmet[256];
    int kind, progress, left;

    if (out == NULL || size <= 0) {
        return 0;
    }
    out[0] = '\0';
    /* the attract-mode demo plays a demo town's save data */
    if (g_pca.title_demo || Common_Get(now_private) == NULL || !mEv_CheckFirstJob()) {
        return 0;
    }
    e = first_job_errand();
    if (e == NULL && mEv_CheckFirstIntro()) {
        return 0; /* still arriving / choosing a house: the job has not been given yet */
    }
    if (e == NULL || e->base.quest_kind == mQst_ERRAND_FIRSTJOB_START) {
        snprintf(out, size, "%s", scene_is_store(g_pca.scene) ? "talk to Tom Nook"
                                                               : "go to Tom Nook's store and talk to him");
        return 1;
    }
    kind = e->base.quest_kind;
    progress = e->base.progress;
    job_step_text(e, step, sizeof(step));

    if (progress == 0) {
        snprintf(out, size, "%s, done; report back to Tom Nook", step);
        return 1;
    }
    if (progress == 1) {
        /* assigned but not handed over (pockets were full) */
        snprintf(out, size, "next task: %s; talk to Tom Nook in his store to start it", step);
        return 1;
    }
    switch (kind) {
        case mQst_ERRAND_FIRSTJOB_PLANT_FLOWER:
            /* done once none are left in the pockets, wherever they went
             * (aQMgr_move_own_errand_seed) */
            left = pocket_plants();
            snprintf(out, size, "plant the flower bags and saplings anywhere outdoors in town, %d left; Tom Nook "
                     "asked for them around his store", left);
            break;
        case mQst_ERRAND_FIRSTJOB_SEND_LETTER:
        case mQst_ERRAND_FIRSTJOB_SEND_LETTER2:
            job_recipient(e, who, sizeof(who), "the villager");
            if (progress == 3) {
                /* the post office delivered it (m_npc.c); the quest manager
                 * marks the step done next */
                snprintf(out, size, "your letter to %s has been delivered; report back to Tom Nook", who);
            } else {
                snprintf(out, size, "write a letter to %s and mail it at the post office", who);
            }
            break;
        case mQst_ERRAND_FIRSTJOB_INTRODUCTIONS:
            if (unmet_people(unmet, sizeof(unmet)) > 0) {
                snprintf(out, size, "introduce yourself to every villager and to Tortimer, the mayor; still to "
                         "meet: %s", unmet);
            } else {
                snprintf(out, size, "introduce yourself to every villager and to Tortimer, the mayor; everyone "
                         "is met, report back to Tom Nook");
            }
            break;
        default:
            snprintf(out, size, "%s", step);
            break;
    }
    return 1;
}

static void update_first_job(const PCAFrame* f) {
    mQst_errand_c* e;
    char step[384];
    int kind, fin;

    if (f->title_demo || scene_is_menu_like(f->scene)) {
        return;
    }
    if (!mEv_CheckFirstJob()) {
        if (s_job_active && f->player_free) {
            pca_say("Part-time job finished.", PCA_F_AMBIENT);
            pca_log("scenes: first job finished");
        }
        if (f->player_free || !s_job_active) {
            s_job_active = 0;
            s_job_kind = -1;
            s_job_fin = -1;
        }
        return;
    }
    e = first_job_errand();
    if (e == NULL) {
        return;
    }
    kind = e->base.quest_kind;
    fin = (kind != mQst_ERRAND_FIRSTJOB_START && mQst_CheckFirstJobFin(e)) ? 1 : 0;
    if (kind == s_job_kind && fin == s_job_fin) {
        /* introductions: after each new acquaintance, who is left */
        if (kind == mQst_ERRAND_FIRSTJOB_INTRODUCTIONS && !fin && e->base.progress >= 2 && f->player_free &&
            !pca_ambient_paused()) {
            int n = unmet_people(NULL, 0);
            if (s_job_unmet >= 0 && n < s_job_unmet && n > 0) {
                char unmet[256];
                unmet_people(unmet, sizeof(unmet));
                pca_sayf(PCA_F_AMBIENT, "Still to meet: %s.", unmet);
            }
            s_job_unmet = n;
        }
        return;
    }
    /* wait until conversations / scene changes are over */
    if (!f->player_free || pca_ambient_paused()) {
        return;
    }
    if (fin) {
        pca_say("Job step done. Report back to Tom Nook.", PCA_F_AMBIENT);
    } else {
        int n = 0;
        pca_scenes_job_text(step, sizeof(step));
        if (gyroid_save_blocked()) {
            n = (int)strlen(step);
            snprintf(step + n, sizeof(step) - n, ". %s", GYROID_RULE);
            pca_sayf(PCA_F_AMBIENT, "Part-time job: %s", step);
        } else {
            pca_sayf(PCA_F_AMBIENT, "Part-time job: %s.", step);
        }
    }
    s_job_unmet = (kind == mQst_ERRAND_FIRSTJOB_INTRODUCTIONS) ? unmet_people(NULL, 0) : -1;
    pca_log("scenes: first job kind %d fin %d (was %d/%d)", kind, fin, s_job_kind, s_job_fin);
    s_job_active = 1;
    s_job_kind = kind;
    s_job_fin = fin;
}

/* ------------------------------------------------------------------------- */
/* Gyroid talks in town                                                      */
/* ------------------------------------------------------------------------- */
/* Explains the silent save refusal (message 2350 has no choice, so it
 * sounds like a save) and what happens after "Please enter the house". */
static void update_gyroid(const PCAFrame* f) {
    mMsg_Window_c* w;
    int no = -1;

    if (f->title_demo || scene_is_menu_like(f->scene)) {
        return;
    }
    /* after a refusal: once the first villager is met, saving works */
    if (s_gyroid_refused && f->player_free && !pca_ambient_paused() && !gyroid_save_blocked()) {
        pca_say("You can save at the gyroid now.", PCA_F_AMBIENT);
        pca_log("scenes: gyroid save allowed now");
        s_gyroid_refused = 0;
    }
    w = mMsg_Get_base_window_p();
    if (f->msg_open) {
        if (w == NULL || !w->data_loaded || w->msg_data == NULL || !w->msg_data->data_loaded) {
            return; /* between pages / loading: decide once it shows or closes */
        }
        no = w->msg_data->msg_no;
    }
    if (no == GYROID_MSG_NEED_FRIEND || no == GYROID_MSG_ENTER_HOUSE) {
        if (no != s_gyroid_msg) {
            if (no == GYROID_MSG_ENTER_HOUSE) {
                char cue[96];
                snprintf(cue, sizeof(cue), "Press %s, and the game walks you into your house.",
                         key_name(g_pc_keybindings.a));
                cue_say(cue);
            }
            pca_log("scenes: gyroid message %d", no);
            s_gyroid_msg = no;
        }
        return;
    }
    if (no >= 0 || s_gyroid_msg == 0) {
        return; /* another message, or nothing pending */
    }
    /* the gyroid's message just closed */
    if (s_gyroid_msg == GYROID_MSG_NEED_FRIEND) {
        char buf[320];
        snprintf(buf, sizeof(buf), "Not saved. %s V says where villagers are; the tracker's %s category walks you "
                 "to them. Then come back to the gyroid.", GYROID_RULE, pca_category_name(PCA_CAT_VILLAGER));
        pca_say(buf, PCA_F_USER);
        pca_set_context_text(buf);
        pca_ambient_pause_ms(4000);
        pca_log("scenes: gyroid refused to save (no villager met yet)");
        s_gyroid_refused = 1;
    } else if (s_gyroid_msg == GYROID_MSG_ENTER_HOUSE) {
        pca_say("Walking into your house to save.", 0);
    }
    s_gyroid_msg = 0;
}

/* ------------------------------------------------------------------------- */
/* Play scenes                                                               */
/* ------------------------------------------------------------------------- */

static void on_scene_enter(const PCAFrame* f) {
    int from = s_last_play_scene;

    s_scene_from = from;
    s_last_play_scene = f->scene;
    s_scene_frames = 0;
    s_scene_ticks = f->ticks;
    s_prev_fade = f->play ? f->play->fb_fade_type : 0;
    reset_scene_trackers();
    pca_log("scenes: enter scene %d from %d (class before %d)", f->scene, from, s_prev_class);

    if (s_prev_class == PCA_GAME_FAMICOM) {
        /* spoken after the world module's location announcement (update_play) */
        s_nes_closed_pending = 1;
    }

    switch (f->scene) {
        case SCENE_TITLE_DEMO:
            /* demo loops come back through the Nintendo logo from the title itself */
            s_title_fresh = (from != SCENE_TITLE_DEMO);
            s_job_active = 0;
            s_job_kind = -1;
            s_job_fin = -1;
            s_gyroid_refused = 0;
            break;
        case SCENE_PLAYERSELECT:
            pca_say("New game. K.K. Slider is playing guitar. He will help you set up.", 0);
            s_scene_intro_said = 1;
            break;
        case SCENE_EVENT_ANNOUNCEMENT:
            pca_say("Event announcement.", 0);
            s_scene_intro_said = 1;
            break;
        default:
            break;
    }
}

static void update_play(const PCAFrame* f) {
    int fade;

    if (f->play == NULL) {
        return;
    }
    if (f->game_changed || s_prev_class != PCA_GAME_PLAY) {
        on_scene_enter(f);
    }
    s_scene_frames++;

    fade = f->play->fb_fade_type;
    if (fade != s_prev_fade) {
        if (fade == FADE_TYPE_OUT_RETURN_TITLE) {
            pca_say("Returning to the title screen.", 0);
        } else if (fade == FADE_TYPE_OUT_GAME_END_TRAIN) {
            pca_say("You leave on the train. Returning to the title screen.", 0);
        }
        s_prev_fade = fade;
    }

    if (f->paused) {
        return; /* world frozen; the pause menu narrates */
    }

    if (s_nes_closed_pending && s_scene_frames >= SCENE_SETTLE_FRAMES) {
        pca_say("NES game closed.", 0);
        s_nes_closed_pending = 0;
    }

    switch (f->scene) {
        case SCENE_TITLE_DEMO:
            update_title(f);
            break;
        case SCENE_PLAYERSELECT:
            update_psel(f);
            break;
        case SCENE_PLAYERSELECT_2:
            update_psel2(f);
            break;
        case SCENE_PLAYERSELECT_3:
            update_rtc(f);
            break;
        case SCENE_PLAYERSELECT_SAVE:
            update_restart(f);
            break;
        case SCENE_START_DEMO:
            update_guide(f, 1);
            break;
        case SCENE_START_DEMO2:
            update_guide(f, 2);
            break;
        default:
            update_intro(f);
            update_reset_demo(f);
            update_first_job(f);
            update_gyroid(f);
            break;
    }

    /* mirror of nav's step-mode help window (see nav_help_due): nav marks
     * it on every step, turn or bump, all of which come from the movement
     * keys while step mode is on and the player is free; an auto-walk clears
     * both windows. Unit changes alone (scene entry, a conversation turning
     * the player) do not count, as in nav. */
    if (pca_nav_active()) {
        s_step_used_ticks = 0;
        s_cur_used_ticks = 0;
    } else if (g_pc_settings.access_step_mode && f->player != NULL && f->player_free && pca_pad_user_stick()) {
        s_step_used_ticks = f->ticks ? f->ticks : 1;
    }
}

/* ------------------------------------------------------------------------- */
/* F1 help (registered with core)                                            */
/* ------------------------------------------------------------------------- */
/* Full-screen contexts (title, setup and save screens, NES) answer every tap,
 * tap 2 with more detail. Contexts in the open world (arrival in town,
 * choosing a house, the part-time job) answer tap 1 only, so tap 2 still
 * reaches the tracker's intro-house help and core's tracker and toggle keys.
 * Conversations, submenus, walks and tool / furniture / pitfall states are
 * left to the dialogue fallback and the menu, nav and mech providers. */

#define HELP_FLAGS (PCA_F_INTERRUPT | PCA_F_USER)

/* "Space continues, W and S choose an answer, C reads the text again" */
static void talk_keys(char* out, int size) {
    snprintf(out, size, "%s continues, %s and %s choose an answer, C reads the text again",
             key_name(g_pc_keybindings.a), key_name(g_pc_keybindings.stick_up),
             key_name(g_pc_keybindings.stick_down));
}

/* The store's name as the tracker lists it (pc_access_tracker.c SHOP0-3). */
static const char* store_name(void) {
    static const char* const names[4] = { "Nook's Cranny", "Nook 'n' Go", "Nookway", "Nookington's" };
    int lv = mSP_GetShopLevel(); /* plain read of the saved shop level */

    return (lv >= 0 && lv < 4) ? names[lv] : "the store";
}

static int scene_is_store(int scene) {
    return scene == SCENE_SHOP0 || scene == SCENE_CONVENI || scene == SCENE_SUPER || scene == SCENE_DEPART ||
           scene == SCENE_DEPART_2;
}

/* How to reach Tom Nook's store with the tracker. */
static void store_route(char* out, int size) {
    if (scene_is_store(g_pca.scene)) {
        snprintf(out, size, "Tom Nook is here in the store; the tracker's %s category finds him. Face him and press "
                 "%s", pca_category_name(PCA_CAT_SPECIAL_NPC), key_name(g_pc_keybindings.a));
        return;
    }
    snprintf(out, size, "To get to his store, press Ctrl+Page Down until %s, Page Down until %s, then End walks you "
             "in. Inside, face Tom Nook and press %s", pca_category_name(PCA_CAT_BUILDING), store_name(),
             key_name(g_pc_keybindings.a));
}

/* Plants (flower bags, saplings) still in the pockets. */
static int pocket_plants(void) {
    Private_c* pr = Common_Get(now_private);
    int n = 0;

    if (pr == NULL) {
        return 0;
    }
    for (int i = 0; i < mPr_POCKETS_SLOT_COUNT; i++) {
        mActor_name_t it = pr->inventory.pockets[i];
        if (ITEM_NAME_GET_TYPE(it) == NAME_TYPE_ITEM1 && ITEM_NAME_GET_CAT(it) == ITEM1_CAT_PLANT) {
            n++;
        }
    }
    return n;
}

/* Facing furniture where mech's F1 explains it (pc_access_mech.c ftr_help):
 * player free, layer-0 furniture on the unit in front, in a room that is not
 * a shop (room_info.shop_flag) or the museum. */
static int ftr_help_context(const PCAFrame* f) {
    aMR_Clip_c* clip = aMR_CLIP;
    MY_ROOM_ACTOR* mr;
    mActor_name_t it = RSV_NO;
    int id = 0;
    int fux = f->ux + s_st_dx[f->dir4 & 3];
    int fuz = f->uz + s_st_dz[f->dir4 & 3];

    if (!f->player_free || mSc_IS_SCENE_MUSEUM_ROOM(f->scene) || clip == NULL ||
        clip->unitNum2ftrItemNoftrId_proc == NULL || clip->my_room_actor_p == NULL ||
        clip->my_room_actor_p != find_actor(f, mAc_PROFILE_MY_ROOM, ACTOR_PART_BG)) {
        return 0;
    }
    mr = (MY_ROOM_ACTOR*)clip->my_room_actor_p;
    /* the clip proc masks with & 15, so out-of-room units would wrap */
    if (mr->room_info.shop_flag || fux < 0 || fuz < 0 || fux >= UT_X_NUM || fuz >= UT_Z_NUM ||
        mFI_BkNum2UtFGTop_layer(0, 0, mCoBG_LAYER0) == NULL) {
        return 0;
    }
    return clip->unitNum2ftrItemNoftrId_proc(&it, &id, fux, fuz, mCoBG_LAYER0) && ITEM_IS_FTR(it);
}

/* States the mech module explains on F1 (pc_access_mech.c mech_help): tool
 * actions, pitfalls, snowballs, holding / sitting on / lying in furniture,
 * facing usable furniture, and outdoors any equipped rod, net, shovel or
 * axe. Those answers are more specific than the scene's goal, which O
 * (favours) still reads. */
static int mech_context(const PCAFrame* f) {
    Private_c* pr = Common_Get(now_private);
    int idx = f->main_index;
    int e = pr != NULL ? pr->equipment : EMPTY_NO;

    if ((idx >= mPlayer_INDEX_HOLD && idx <= mPlayer_INDEX_ROTATE_FURNITURE) ||
        (idx >= mPlayer_INDEX_LIE_BED && idx <= mPlayer_INDEX_STANDUP_BED) || idx == mPlayer_INDEX_SITDOWN ||
        idx == mPlayer_INDEX_SITDOWN_WAIT || (idx >= mPlayer_INDEX_SWING_AXE && idx <= mPlayer_INDEX_PUTIN_SCOOP) ||
        (idx >= mPlayer_INDEX_READY_PITFALL && idx <= mPlayer_INDEX_CLIMBUP_PITFALL) ||
        idx == mPlayer_INDEX_PUSH_SNOWBALL || idx == mPlayer_INDEX_WADE_SNOWBALL) {
        return 1;
    }
    if (f->indoors) {
        return ftr_help_context(f); /* mech gives tool help outdoors only */
    }
    return e == ITM_ROD || e == ITM_GOLDEN_ROD || e == ITM_NET || e == ITM_GOLDEN_NET || e == ITM_SHOVEL ||
           e == ITM_GOLDEN_SHOVEL || e == ITM_AXE || (e >= ITM_AXE_USE_1 && e <= ITM_AXE_USE_7) ||
           e == ITM_GOLDEN_AXE;
}

/* nav's look-cursor or step-mode help would answer F1 (pc_access_nav.c
 * cursor_help_due / step_help_due): the cursor was moved in the last 20 s and
 * the player has not moved or turned since, or step mode is on and was used
 * (a step, a turn or the F7 toggle) in the last 8 s. */
static int nav_help_due(const PCAFrame* f) {
    if (f->player == NULL || !f->player_free) {
        return 0;
    }
    if (s_cur_used_ticks != 0 && (Uint32)(f->ticks - s_cur_used_ticks) < NAV_CURSOR_HELP_MS &&
        f->scene == s_cur_scene && f->ux == s_cur_ux && f->uz == s_cur_uz && f->dir4 == s_cur_dir) {
        return 1;
    }
    return g_pc_settings.access_step_mode && s_step_used_ticks != 0 &&
           (Uint32)(f->ticks - s_step_used_ticks) < NAV_STEP_HELP_MS;
}

/* The current part-time job step: what to do (pca_scenes_job_text, the same
 * words as O) and how, with the player's keys. */
static void job_help_text(mQst_errand_c* e, char* buf, int size) {
    char text[384], how[512], who[64], route[256], room[128];
    const char* a = key_name(g_pc_keybindings.a);
    const char* b = key_name(g_pc_keybindings.b);
    const char* start = key_name(g_pc_keybindings.start);
    const char* villagers = pca_category_name(PCA_CAT_VILLAGER);
    int kind = e->base.quest_kind;
    int progress = e->base.progress;
    int n;

    pca_scenes_job_text(text, sizeof(text));
    store_route(route, sizeof(route));
    job_recipient(e, who, sizeof(who), "the villager");
    how[0] = '\0';
    room[0] = '\0';

    if (kind == mQst_ERRAND_FIRSTJOB_START || progress == 0) {
        snprintf(how, sizeof(how), "%s.", route);
    } else if (progress == 1) {
        /* assigned but not handed over: Tom Nook refused because the pockets
         * are full (aNRG2_check_job_start: 10 free spaces for planting, 1 for
         * the other item tasks, none for notice / introductions / help) */
        int need = 0;
        int free_n = (int)mPr_GetPossessionItemSum(Common_Get(now_private), EMPTY_NO); /* plain count */

        if (kind == mQst_ERRAND_FIRSTJOB_PLANT_FLOWER) {
            need = 10;
        } else if (kind != mQst_ERRAND_FIRSTJOB_POST_NOTICE && kind != mQst_ERRAND_FIRSTJOB_INTRODUCTIONS &&
                   kind != mQst_ERRAND_FIRSTJOB_OPEN) {
            need = 1;
        }
        if (free_n < need) {
            snprintf(room, sizeof(room), "Make room first: this task needs %d free space%s in your pockets; you "
                     "have %d. ", need, need == 1 ? "" : "s", free_n);
        }
        snprintf(how, sizeof(how), "%s%s.", room, route);
    } else {
        switch (kind) {
            case mQst_ERRAND_FIRSTJOB_CHANGE_CLOTH:
                snprintf(how, sizeof(how), "Press %s for your pockets, select the uniform, press %s and choose Grab, "
                         "move to You at the top left and press %s to wear it. Close the pockets with %s, then talk "
                         "to Tom Nook again.", start, a, a, b);
                break;
            case mQst_ERRAND_FIRSTJOB_PLANT_FLOWER:
                snprintf(how, sizeof(how), "Stand on open grass, press %s, select one, press %s and choose Plant. "
                         "When none are left, talk to Tom Nook.", start, a);
                break;
            case mQst_ERRAND_FIRSTJOB_DELIVER_FTR:
            case mQst_ERRAND_FIRSTJOB_DELIVER_CARPET:
            case mQst_ERRAND_FIRSTJOB_DELIVER_AXE:
            case mQst_ERRAND_FIRSTJOB_DELIVER_AXE2:
                snprintf(how, sizeof(how), "V says where villagers are, and End walks to the one picked in the "
                         "tracker's %s category. If %s is at home, go in through the front door. Face %s, press %s, "
                         "and pick the first answer to hand it over.", villagers, who, who, a);
                break;
            case mQst_ERRAND_FIRSTJOB_SEND_LETTER:
            case mQst_ERRAND_FIRSTJOB_SEND_LETTER2:
                if (progress == 3) {
                    snprintf(how, sizeof(how), "%s.", route);
                } else {
                    snprintf(how, sizeof(how), "Press %s, select the stationery, press %s and choose Write Letter, "
                             "with %s as the recipient. Then take the letter to the post office and talk to the "
                             "clerk at the counter to send it.", start, a, who);
                }
                break;
            case mQst_ERRAND_FIRSTJOB_POST_NOTICE:
                snprintf(how, sizeof(how), "Find it in the tracker's %s category and press End, or stand south of "
                         "it facing north. Then press %s to open the board and write a post.",
                         pca_category_name(PCA_CAT_SIGN), a);
                break;
            case mQst_ERRAND_FIRSTJOB_INTRODUCTIONS:
                snprintf(how, sizeof(how), "V says where villagers are; the tracker's %s category and End walk you "
                         "to them. Tortimer stands near the wishing well: find it under %s, then him under %s. Face "
                         "each one and press %s.", villagers, pca_category_name(PCA_CAT_POI),
                         pca_category_name(PCA_CAT_SPECIAL_NPC), a);
                break;
            case mQst_ERRAND_FIRSTJOB_OPEN:
                snprintf(how, sizeof(how), "Talk to villagers with %s; when one gives you a choice, pick the first "
                         "answer to offer help.", a);
                break;
            default:
                break;
        }
    }

    n = snprintf(buf, size, "Part-time job: %s. %s", text, how);
    if (n < 0 || n >= size) {
        return;
    }
    if (scene_is_store(g_pca.scene) && n < size - 2) {
        /* the shop refuses to sell to staff ("Raccoon policy") */
        n += snprintf(buf + n, size - n, " While you work for him, Tom Nook won't sell you anything.");
    }
    if (gyroid_save_blocked() && n < size - 2) {
        n += snprintf(buf + n, size - n, " %s", GYROID_RULE);
    }
}

/* Help while the arrival cutscene / house choice runs. Returns 1 if spoken.
 * Tap 2 is left to the tracker (intro houses) and core (all keys). */
static int intro_help(const PCAFrame* f, int tap) {
    mDemo_Clip_c* clip = Common_Get(clip).demo_clip;
    char buf[PC_ACCESS_SPEECH_MAX];
    int action;

    if (tap >= 2 || !mEv_CheckFirstIntro() || f->msg_open || pca_nav_active() ||
        (mech_context(f) && !ftr_help_context(f))) {
        return 0; /* tracker / core keys, conversation help, nav's walking or mech's tool / holding help */
    }
    if (f->indoors && f->player != NULL) {
        /* Looking inside one of the four houses (the intro actor, if any,
         * sits in IN_HOUSE here). Leaving it: Tom Nook talks; for a free
         * house he asks for the down payment through the pockets in quest
         * mode, which opens with Give already offered on the bag of Bells
         * (ac_npc_rcn_guide_talk.c_inc, mSM_IV_OPEN_QUEST). */
        snprintf(buf, sizeof(buf), "You are inside a house. Walk south out through the door to go back outside; Tom "
                 "Nook talks to you there. If you take a free house, he asks for your 1,000 Bells: your pockets "
                 "open with Give offered for the bag of Bells, press %s to give it.", key_name(g_pc_keybindings.a));
        pca_say(buf, HELP_FLAGS);
        return 1;
    }
    if (clip == NULL || clip->type != mDemo_CLIP_TYPE_INTRO_DEMO || clip->demo_class == NULL) {
        return 0;
    }
    action = ((INTRO_DEMO_ACTOR*)clip->demo_class)->action;

    switch (action) {
        case ID_ACT_FIRST_SET:
        case ID_ACT_TRAIN_BIRTH_WAIT:
        case ID_ACT_RIDE_TRAIN:
        case ID_ACT_RIDE_OFF_PLAYER:
        case ID_ACT_WALK_ONE_UNIT:
            snprintf(buf, sizeof(buf), "Arriving at your new town's station. This part plays by itself; wait a "
                     "moment.");
            break;
        case ID_ACT_GO_OUT_OF_STATION: {
            /* the step ends once the player is south of the gate line
             * (aID_go_out_of_station); give the planned way from here */
            char way[320];
            station_directions(f, "Leave the station: ", way, sizeof(way));
            snprintf(buf, sizeof(buf), "%s Tom Nook comes to you once you are out. Press F1 twice for more keys.", way);
            break;
        }
        case ID_ACT_BIRTH_RCN_GUIDE:
        case ID_ACT_FIRST_TALK_END_WAIT:
        case ID_ACT_WALK_AFTER_RCN_GUIDE:
            snprintf(buf, sizeof(buf), "Tom Nook is meeting you and will lead you to the houses. Wait, and press %s "
                     "when he talks.", key_name(g_pc_keybindings.a));
            break;
        case ID_ACT_DECIDE_HOUSE:
            if (s_house_near >= 0 && s_house_near < 4) {
                /* at or near one door: about that door, not the whole choice */
                char owner[64], keys[64];
                int i = s_house_near;

                if (house_free(i)) {
                    snprintf(owner, sizeof(owner), "free");
                } else {
                    char who[48];
                    house_owner(i, who, sizeof(who));
                    snprintf(owner, sizeof(owner), "%s's", who);
                }
                if (s_house_ready) {
                    snprintf(buf, sizeof(buf), "You are at the %s house door, %s, facing it. Press %s to look inside. "
                             "Press F1 twice to find the other doors.", s_house_dir[i], owner,
                             key_name(g_pc_keybindings.a));
                } else {
                    house_face_keys(i, keys, sizeof(keys));
                    snprintf(buf, sizeof(buf), "Near the %s house door, %s. Step up to the door and face %s (%s); "
                             "a chime plays when you are in place, then press %s to look inside. Press F1 twice to "
                             "find the other doors.", s_house_dir[i], owner, s_house_face[i], keys,
                             key_name(g_pc_keybindings.a));
                }
                break;
            }
            /* tap 2 goes to the tracker: how to walk to the houses */
            explain_houses(1, HELP_FLAGS, "Press F1 twice to find the doors with the object tracker.");
            return 1;
        case ID_ACT_RETIRE_RCN_GUIDE_WAIT:
            snprintf(buf, sizeof(buf), "The house is yours. Tom Nook is heading back to his store; your part-time "
                     "job there starts next. Wait a moment.");
            break;
        default:
            return 0;
    }
    pca_say(buf, HELP_FLAGS);
    return 1;
}

static int scenes_help(const PCAFrame* f, int tap) {
    char buf[PC_ACCESS_SPEECH_MAX], talk[160], name[64];

    if (f->game_class == PCA_GAME_FAMICOM) {
        if (tap >= 2) {
            snprintf(buf, sizeof(buf), "NES buttons: %s %s %s %s or %s %s %s %s are the d-pad, %s is A, %s is B, %s "
                     "is Start, %s is Select. To quit, press %s, %s and %s together, with no other keys held.",
                     key_name(g_pc_keybindings.stick_up), key_name(g_pc_keybindings.stick_left),
                     key_name(g_pc_keybindings.stick_down), key_name(g_pc_keybindings.stick_right),
                     key_name(g_pc_keybindings.dpad_up), key_name(g_pc_keybindings.dpad_left),
                     key_name(g_pc_keybindings.dpad_down), key_name(g_pc_keybindings.dpad_right),
                     key_name(g_pc_keybindings.a), key_name(g_pc_keybindings.b), key_name(g_pc_keybindings.start),
                     key_name(g_pc_keybindings.z), key_name(g_pc_keybindings.l), key_name(g_pc_keybindings.r),
                     key_name(g_pc_keybindings.z));
        } else {
            const char* game = nes_name();
            snprintf(buf, sizeof(buf), "NES game%s%s. The game itself is not narrated. To quit, press %s, %s and %s "
                     "together, with no other keys held. Press F1 twice for the NES buttons.", game ? ": " : "",
                     game ? game : "", key_name(g_pc_keybindings.l), key_name(g_pc_keybindings.r),
                     key_name(g_pc_keybindings.z));
        }
        pca_say(buf, HELP_FLAGS);
        return 1;
    }
    if (f->game_class == PCA_GAME_TRADEMARK) {
        pca_say("Nintendo logo. The title screen follows in a moment.", HELP_FLAGS);
        return 1;
    }
    if (f->game_class != PCA_GAME_PLAY || f->play == NULL || f->paused || pc_settings_menu_active() ||
        f->menu_open) {
        return 0; /* pause / settings / submenu help lives elsewhere */
    }
    talk_keys(talk, sizeof(talk));

    switch (f->scene) {
        case SCENE_TITLE_DEMO: {
            ANIMAL_LOGO_ACTOR* logo = (ANIMAL_LOGO_ACTOR*)find_actor(f, mAc_PROFILE_ANIMAL_LOGO, ACTOR_PART_BG);
            int action = logo ? logo->action : aAL_ACTION_IN;
#ifdef PC_ENHANCEMENTS
            if (action == aAL_ACTION_GAME_START && tap >= 2) {
                snprintf(buf, sizeof(buf), "Start Game goes to your save, or to first-time setup if there is none. "
                         "Options has the game settings; its Access tab has speech, verbosity, radar, fishing assist "
                         "and 3D audio. Quit Game closes the game. Anywhere, F1 helps with the current screen, R "
                         "repeats, F2 stops speech, F9 restarts speech, F12 changes verbosity.");
            } else if (action == aAL_ACTION_GAME_START) {
                snprintf(buf, sizeof(buf), "Title menu: Start Game, Options, Quit Game. %s and %s choose, %s or %s "
                         "selects. C reads the selected item. Press F1 twice for more.",
                         key_name(g_pc_keybindings.stick_up), key_name(g_pc_keybindings.stick_down),
                         key_name(g_pc_keybindings.start), key_name(g_pc_keybindings.a));
            } else
#endif
            if (action < aAL_ACTION_GAME_START) {
                snprintf(buf, sizeof(buf), "Title screen. The menu appears in a moment; %s skips the animation.",
                         key_name(g_pc_keybindings.start));
            } else if (action == aAL_ACTION_GAME_START) {
                snprintf(buf, sizeof(buf), "Title screen. Press %s to start.", key_name(g_pc_keybindings.start));
            } else if (action == aAL_ACTION_6) {
                /* the 60 second title demo ran out; the logo comes back */
                snprintf(buf, sizeof(buf), "The title demo is restarting. The title menu comes back in a moment.");
            } else {
                snprintf(buf, sizeof(buf), "Starting the game. Please wait.");
            }
            pca_say(buf, HELP_FLAGS);
            return 1;
        }

        case SCENE_PLAYERSELECT:
            if (tap >= 2) {
                snprintf(buf, sizeof(buf), "Sound can be stereo, mono or headphones; voices can be Animalese, clicks "
                         "or silent. You can change them later from the options on the %s.",
                         screen_name(SCENE_PLAYERSELECT_2, "Start menu"));
            } else {
                snprintf(buf, sizeof(buf), "First-time setup. K.K. Slider asks whether to change the rumble, sound "
                         "and voice settings, then a new town is created. %s. Press F1 twice for more.", talk);
            }
            pca_say(buf, HELP_FLAGS);
            return 1;

        case SCENE_PLAYERSELECT_2:
            if (tap >= 2) {
                snprintf(buf, sizeof(buf), "Options cover sound and voices, rumble, and more: erasing a resident, "
                         "erasing the town, or setting the clock. Erasing cannot be undone.");
            } else {
                npc_name(find_actor(f, mAc_PROFILE_NPC_P_SEL2, ACTOR_PART_NPC), name, sizeof(name));
                name[0] = (char)toupper((unsigned char)name[0]);
                snprintf(buf, sizeof(buf), "%s. %s asks what you want to do: start playing, or options. Then "
                         "choose who is playing: your name, or I'm new to move in a new resident. %s. Press F1 twice "
                         "for more.", screen_name(SCENE_PLAYERSELECT_2, "Start menu"), name, talk);
            }
            pca_say(buf, HELP_FLAGS);
            return 1;

        case SCENE_PLAYERSELECT_3:
            snprintf(buf, sizeof(buf), "Save data or clock problem. K.K. Slider explains what happened and asks what "
                     "to do; if the clock is wrong, he lets you set it. %s.", talk);
            pca_say(buf, HELP_FLAGS);
            return 1;

        case SCENE_PLAYERSELECT_SAVE:
            if (tap >= 2) {
                snprintf(buf, sizeof(buf), "If saving fails you can try again, or quit or continue without saving. "
                         "Closing the game any way other than Save and Quit, even right after Save and Continue, "
                         "brings Mr. Resetti next time, unless he is disabled in Settings, Gameplay tab.");
            } else {
                npc_name(find_actor(f, mAc_PROFILE_NPC_RESTART, ACTOR_PART_NPC), name, sizeof(name));
                name[0] = (char)toupper((unsigned char)name[0]);
                snprintf(buf, sizeof(buf), "%s. %s asks how to go on. Save and Quit saves and returns to the title "
                         "screen. Save and Continue saves and puts you back at your house, but before you close the "
                         "game you must still save again with Save and Quit%s. %s. Press F1 twice for more.",
                         screen_name(SCENE_PLAYERSELECT_SAVE, "Save menu"), name,
                         g_pc_settings.disable_resetti ? "" : ", or Mr. Resetti comes", talk);
            }
            pca_say(buf, HELP_FLAGS);
            return 1;

        case SCENE_START_DEMO:
        case SCENE_START_DEMO2:
            if (f->msg_open) {
                return 0; /* Rover is talking: conversation help */
            }
            snprintf(buf, sizeof(buf), "Train ride with Rover, a cat. He sits with you and asks %s. %s continues his "
                     "lines; when a name keyboard opens, Tab lets you type it.",
                     f->scene == SCENE_START_DEMO ? "whether the clock is right, your name and your town's name"
                                                  : "your name",
                     key_name(g_pc_keybindings.a));
            pca_say(buf, HELP_FLAGS);
            return 1;

        default:
            break;
    }

    if (f->title_demo || scene_is_menu_like(f->scene)) {
        return 0;
    }
    /* the look cursor or step mode was just used: nav explains it (asked
     * after this module) */
    if (tap == 1 && nav_help_due(f)) {
        return 0;
    }
    if (intro_help(f, tap)) {
        return 1;
    }

    /* the museum: how donating and the exhibits work (the job, if any, is
     * still named so O is not the only way to hear it) */
    if (tap == 1 && mSc_IS_SCENE_MUSEUM_ROOM(f->scene) && !f->msg_open && f->player != NULL && !mech_context(f) &&
        !pca_nav_active()) {
        const char* a = key_name(g_pc_keybindings.a);
        int n;

        if (f->scene == SCENE_MUSEUM_ENTRANCE) {
            n = snprintf(buf, sizeof(buf), "Museum entrance hall. Blathers stands at the counter: the tracker's %s "
                         "category finds him. Face him and press %s to donate fish, bugs, fossils and paintings, or "
                         "to have a fossil identified. The four exhibit rooms are under %s. M says museum progress.",
                         pca_category_name(PCA_CAT_SPECIAL_NPC), a, pca_category_name(PCA_CAT_BUILDING));
        } else {
            n = snprintf(buf, sizeof(buf), "%s. The tracker's %s category lists the exhibits and empty spots; End "
                         "walks to one, then press %s to read it. Donations go through Blathers in the entrance "
                         "hall. M says museum progress.", pca_scene_name(f->scene),
                         pca_category_name(PCA_CAT_SIGN), a);
        }
        if (n > 0 && n < (int)sizeof(buf) && mEv_CheckFirstJob() && !mEv_CheckFirstIntro()) {
            n += snprintf(buf + n, sizeof(buf) - n, " Your part-time job goes on outside; O says the current step.");
        }
        if (n > 0 && n < (int)sizeof(buf) - 32) {
            strcat(buf, " Press F1 twice for more keys.");
        }
        pca_say(buf, HELP_FLAGS);
        return 1;
    }

    /* part-time job (after the house is chosen); nav and mech help come
     * first while walking, using or holding a tool, or on furniture */
    if (tap == 1 && !f->msg_open && f->player != NULL && !mech_context(f) && !pca_nav_active() &&
        mEv_CheckFirstJob() && !mEv_CheckFirstIntro()) {
        mQst_errand_c* e = first_job_errand();
        if (e != NULL) {
            job_help_text(e, buf, sizeof(buf));
            if (strlen(buf) + 32 < sizeof(buf)) {
                strcat(buf, " Press F1 twice for more keys.");
            }
            pca_say(buf, HELP_FLAGS);
            return 1;
        }
    }

    /* Tom Nook's store once the job is over: how buying and selling work */
    if (tap == 1 && scene_is_store(f->scene) && !f->msg_open && f->player != NULL && !mech_context(f) &&
        !pca_nav_active() && !mEv_CheckFirstJob()) {
        snprintf(buf, sizeof(buf), "%s. To buy, face something on display and press %s; the tracker's %s category "
                 "lists the goods with their prices, and End walks to one. To sell, talk to Tom Nook and choose I'd "
                 "like to sell, then pick items; %s marks several. B says your Bells. Press F1 twice for more keys.",
                 store_name(), key_name(g_pc_keybindings.a), pca_category_name(PCA_CAT_ITEM),
                 key_name(g_pc_keybindings.x));
        pca_say(buf, HELP_FLAGS);
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Module entry points                                                       */
/* ------------------------------------------------------------------------- */

void pca_scenes_init(void) {
    s_prev_class = PCA_GAME_NONE;
    s_last_play_scene = -1;
    s_scene_from = -1;
    s_scene_frames = 0;
    s_scene_ticks = 0;
    s_prev_ticks = 0;
    s_frame_ms = 0;
    s_station_idle_ms = 0;
    s_station_push_ms = 0;
    s_station_reminders = 0;
    s_station_blocked_said = 0;
    s_prev_fade = 0;
    s_tm_stage = -1;
    s_title_fresh = 0;
    s_title_refused = 0;
    s_title_last_sel = 0;
    s_title_hint_given = 0;
    s_house_explained = 0;
    s_job_active = 0;
    s_job_kind = -1;
    s_job_fin = -1;
    s_job_unmet = -1;
    s_job_who_kind = -1;
    s_job_who[0] = '\0';
    s_cue[0] = '\0';
    s_cue_after[0] = '\0';
    s_cur_used_ticks = 0;
    s_step_used_ticks = 0;
    s_gyroid_refused = 0;
    reset_scene_trackers();
    pca_register_help(scenes_help);
}

void pca_scenes_update(const PCAFrame* f) {
    int cls = f->game_class;

    /* frame length for the timed waits; capped so a hitch, the pause menu or
     * a scene load does not count as time the player spent waiting */
    s_frame_ms = s_prev_ticks ? f->ticks - s_prev_ticks : 0;
    if (s_frame_ms > 100) {
        s_frame_ms = 100;
    }
    s_prev_ticks = f->ticks;

    if (!f->paused) {
        cue_flush(f);
    }

    if (cls != s_prev_class) {
        pca_log("scenes: game class %d -> %d", s_prev_class, cls);
        if (cls == PCA_GAME_FAMICOM) {
            announce_nes_start();
        } else if (cls == PCA_GAME_TRADEMARK) {
            s_tm_stage = -1;
        }
    }

    switch (cls) {
        case PCA_GAME_TRADEMARK:
            update_trademark(f);
            break;
        case PCA_GAME_PLAY:
            update_play(f);
            break;
        default:
            break;
    }
    s_prev_class = cls;
}

/* Offered every action first (after pcmenu): notes look-cursor and step-mode
 * keys for F1 (nav_help_due), and takes End at the station exit to walk the
 * player out along the planned way. */
static int scenes_world_action(int action, const PCAFrame* f) {
    switch (action) {
        case PCA_ACT_CURSOR_UP:
        case PCA_ACT_CURSOR_DOWN:
        case PCA_ACT_CURSOR_LEFT:
        case PCA_ACT_CURSOR_RIGHT:
        case PCA_ACT_CURSOR_RESET:
            s_cur_used_ticks = f->ticks ? f->ticks : 1;
            s_cur_ux = f->ux;
            s_cur_uz = f->uz;
            s_cur_dir = f->dir4;
            s_cur_scene = f->scene;
            return 0;
        case PCA_ACT_CURSOR_GO:
            s_cur_used_ticks = 0;
            return 0;
        case PCA_ACT_STEP_TOGGLE:
            s_step_used_ticks = f->ticks ? f->ticks : 1;
            return 0;
        case PCA_ACT_COORDS:
            /* the title's demo town and its actor are not the player's: answer
             * like G does there instead of reading the demo's position */
            if (f->game_class == PCA_GAME_PLAY && (f->scene == SCENE_TITLE_DEMO || f->title_demo)) {
                pca_say("Title screen. No position here", PCA_F_INTERRUPT | PCA_F_USER);
                return 1;
            }
            return 0;
        case PCA_ACT_TRACK_GO: {
            char route[200];
            int gx, gz, steps;

            if (f->game_class != PCA_GAME_PLAY || f->play == NULL || f->paused || !f->player_free ||
                f->player == NULL || !mEv_CheckFirstIntro() || !station_step()) {
                return 0;
            }
            steps = station_route(f, route, sizeof(route), &gx, &gz);
            if (steps <= 0) {
                return 0; /* nothing planned: the tracker's own End */
            }
            s_cur_used_ticks = 0;
            pca_log("scenes: End walks out of the station %d,%d -> %d,%d (%d steps)", f->ux, f->uz, gx, gz, steps);
            pca_nav_walk_to(gx, gz, 0, "station exit"); /* speaks the walk or why not */
            return 1;
        }
        default:
            return 0;
    }
}

/* While an NES game runs the town is not loaded: status and reading keys
 * get one plain answer instead of silence or "Not available yet". */
static int nes_action(int action, const PCAFrame* f) {
    const char* game;

    if (f->game_class != PCA_GAME_FAMICOM && !f->nes_active) {
        return 0;
    }
    switch (action) {
        case PCA_ACT_READ_CONTEXT:
        case PCA_ACT_TIME:
        case PCA_ACT_MONEY:
        case PCA_ACT_LOCATION:
        case PCA_ACT_COORDS:
        case PCA_ACT_HELD:
        case PCA_ACT_POCKETS:
        case PCA_ACT_VILLAGERS:
        case PCA_ACT_EVENTS:
        case PCA_ACT_MAIL:
        case PCA_ACT_MUSEUM:
        case PCA_ACT_QUESTS:
        case PCA_ACT_READ_FACING:
        case PCA_ACT_READ_STANDING:
        case PCA_ACT_SCAN_NEARBY:
            break;
        default:
            return 0;
    }
    game = nes_name();
    pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "Playing %s on the NES; town keys work again once you quit. To quit, "
             "press %s, %s and %s together, with no other keys held.", game ? game : "an NES game",
             key_name(g_pc_keybindings.l), key_name(g_pc_keybindings.r), key_name(g_pc_keybindings.z));
    return 1;
}

int pca_scenes_action(int action, const PCAFrame* f) {
#ifdef PC_ENHANCEMENTS
    ANIMAL_LOGO_ACTOR* logo;
    char ctx[256];
#endif

    if (scenes_world_action(action, f)) {
        return 1;
    }
    if (nes_action(action, f)) {
        return 1;
    }
#ifdef PC_ENHANCEMENTS
    if (action != PCA_ACT_READ_CONTEXT || f->game_class != PCA_GAME_PLAY || f->scene != SCENE_TITLE_DEMO ||
        pc_settings_menu_active()) {
        return 0;
    }
    logo = (ANIMAL_LOGO_ACTOR*)find_actor(f, mAc_PROFILE_ANIMAL_LOGO, ACTOR_PART_BG);
    if (logo == NULL) {
        return 0;
    }
    if (logo->action == aAL_ACTION_GAME_START && !logo->pc_options_open) {
        title_context(logo->pc_menu_sel, ctx, sizeof(ctx));
    } else if (logo->action < aAL_ACTION_GAME_START) {
        snprintf(ctx, sizeof(ctx), "Title screen. Press %s.", key_name(g_pc_keybindings.start));
    } else {
        return 0;
    }
    pca_set_context_text(ctx);
    pca_say(ctx, PCA_F_INTERRUPT | PCA_F_USER | PCA_F_NO_HISTORY);
    return 1;
#else
    (void)action;
    (void)f;
    return 0;
#endif
}
