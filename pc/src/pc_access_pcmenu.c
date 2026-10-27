/* pc_access_pcmenu.c - Narration for the PC pause menu (Resume / Settings /
 * Quit Game, quit confirmation) and the shared settings menu, which is hosted
 * both by the pause menu and by the title screen's Options entry.
 *
 * Everything is polled once per frame through the read-only getters in
 * pc_pause_menu.c and pc_settings_menu.c; nothing here changes menu state.
 */
#include "pc_access_internal.h"
#include "pc_settings.h"
#include "pc_settings_menu.h"
#include "pc_pause_menu.h"
#include "pc_keybindings.h"

#include <stdarg.h>

#include "m_common_data.h"
#include "m_private.h"
#include "m_house.h"
#include "m_event.h"
#include "m_npc.h"

/* pause menu */
static int s_was_paused = 0;
static int s_pause_page = -1;
static int s_pause_sel = -1;

/* settings menu */
static int s_set_active = 0;
static PCSettingsMenuFocus s_focus;
static char s_focus_text[PC_ACCESS_SPEECH_MAX];
static int s_apply_hint_given = 0;   /* per menu session */
static int s_nav_hint_given = 0;     /* once per run (always at verbose) */
static int s_capture_hint_given = 0; /* once per run (always at verbose) */
static int s_res_secs_said = -1;

static int s_prev_speech_setting = 1;
static int s_notice_this_frame = 0;   /* a result notice is being spoken this frame */

/* One utterance per frame, built from the pieces below. */
static char s_out[PC_ACCESS_SPEECH_MAX];
static int s_out_len = 0;

static void out_reset(void) {
    s_out[0] = '\0';
    s_out_len = 0;
}

/* Appends a sentence, separated from the previous one by ". ". */
static void out_add(const char* text) {
    int n;
    if (!text || !*text || s_out_len >= (int)sizeof(s_out) - 4) {
        return;
    }
    if (s_out_len > 0) {
        char last = s_out[s_out_len - 1];
        n = snprintf(s_out + s_out_len, sizeof(s_out) - s_out_len, "%s%s",
                     (last == '.' || last == '?' || last == '!') ? " " : ". ", text);
    } else {
        n = snprintf(s_out, sizeof(s_out), "%s", text);
    }
    if (n > 0) {
        s_out_len += n;
        if (s_out_len >= (int)sizeof(s_out)) {
            s_out_len = (int)sizeof(s_out) - 1;
        }
    }
}

static void out_addf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void out_addf(const char* fmt, ...) {
    char buf[PC_ACCESS_SPEECH_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    out_add(buf);
}

/* Spoken name of a keyboard binding ("Space", "Left Shift"); SDL calls Enter "Return". */
static const char* key_name(PCInputCode code) {
    const char* n = pc_input_code_name(code);
    if (!n || !n[0]) {
        return "unbound";
    }
    return strcmp(n, "Return") == 0 ? "Enter" : n;
}

/* Name of the select / back keys for the current host. */
static const char* select_key(void) {
    return g_pc_paused ? "Enter" : key_name(g_pc_keybindings.a);
}

static const char* back_key(void) {
    return g_pc_paused ? "Escape" : key_name(g_pc_keybindings.b);
}

/* How to drive the settings menu from its current host. */
static void settings_hint(char* buf, int size) {
    if (g_pc_paused) {
        snprintf(buf, size, "Up and down move, left and right change tabs or values, Enter selects, Escape goes back");
    } else {
        /* title Options: driven by the game pad (stick / d-pad, A, B) */
        snprintf(buf, size, "%s and %s move, %s and %s change tabs or values, %s selects, %s goes back",
                 key_name(g_pc_keybindings.stick_up), key_name(g_pc_keybindings.stick_down),
                 key_name(g_pc_keybindings.stick_left), key_name(g_pc_keybindings.stick_right),
                 key_name(g_pc_keybindings.a), key_name(g_pc_keybindings.b));
    }
}

/* "Display: Windowed, 1 of 9" / "Video tab, 1 of 5". The position goes
 * after the first sentence so trailing warnings stay at the end. */
static void focus_with_position(const PCSettingsMenuFocus* fc, const char* text, char* buf, int size) {
    const char* rest;
    int head;
    int n, of;

    if (fc->sub == PC_SETTINGS_SUB_SETTINGS && fc->sel < 0) {
        n = fc->tab + 1;
        of = fc->tab_count;
    } else if (fc->capture || fc->count <= 0) {
        snprintf(buf, size, "%s", text);
        return;
    } else {
        n = fc->sel + 1;
        of = fc->count;
    }
    rest = strstr(text, ". ");
    head = rest ? (int)(rest - text) : (int)strlen(text);
    snprintf(buf, size, "%.*s, %d of %d%s", head, text, n, of, rest ? rest : "");
}

/* Full description for C (read context). */
static void settings_context(char* buf, int size) {
    PCSettingsMenuFocus fc;
    /* sized so page + position + hint always fit one speech buffer (the
     * longest real focus text is about 200 bytes) */
    char page[160], text[384], pos[448], hint[256];

    if (!pc_settings_menu_get_focus(&fc)) {
        buf[0] = '\0';
        return;
    }
    pc_settings_menu_page_text(page, sizeof(page));
    pc_settings_menu_focus_text(text, sizeof(text), 1);
    focus_with_position(&fc, text, pos, sizeof(pos));
    settings_hint(hint, sizeof(hint));
    if (fc.sub == PC_SETTINGS_SUB_SETTINGS && fc.sel >= 0) {
        snprintf(buf, size, "Settings, %s tab. %s.%s %s.", pc_settings_menu_tab_name(fc.tab), pos,
                 fc.dirty ? " You have unapplied changes; choose Apply to save them." : "", hint);
    } else if (fc.sub == PC_SETTINGS_SUB_SETTINGS) {
        snprintf(buf, size, "Settings. %s.%s %s.", pos,
                 fc.dirty ? " You have unapplied changes; choose Apply to save them." : "", hint);
    } else {
        snprintf(buf, size, "%s. %s. %s.", page, pos, hint);
    }
}

static void update_settings(const PCAFrame* f) {
    PCSettingsMenuFocus cur;
    char text[PC_ACCESS_SPEECH_MAX], pos[PC_ACCESS_SPEECH_MAX], page[256], hint[256], ctx[PC_ACCESS_SPEECH_MAX];
    int active = pc_settings_menu_get_focus(&cur);

    if (!active) {
        if (s_set_active) {
            pca_log("pcmenu: settings closed");
        }
        s_set_active = 0;
        s_res_secs_said = -1;
        return;
    }

    pc_settings_menu_focus_text(text, sizeof(text), 0);

    if (!s_set_active) {
        /* menu just opened (pause Settings or title Options) */
        s_apply_hint_given = 0;
        focus_with_position(&cur, text, pos, sizeof(pos));
        out_add("Settings");
        out_add(pos);
        if (!s_nav_hint_given || pca_verbosity() >= 2) {
            settings_hint(hint, sizeof(hint));
            out_add(hint);
            out_add("Accessibility options are on the Access tab");
            s_nav_hint_given = 1;
        }
        pca_log("pcmenu: settings opened (%s)", g_pc_paused ? "pause" : "title");
    } else if (cur.sub != s_focus.sub) {
        pc_settings_menu_page_text(page, sizeof(page));
        focus_with_position(&cur, text, pos, sizeof(pos));
        if (cur.sub == PC_SETTINGS_SUB_SETTINGS) {
            /* back from a sub-page: just the focused row */
            out_add(pos);
        } else {
            out_add(page);
            out_add(pos);
        }
        s_res_secs_said = -1;
        pca_log("pcmenu: settings sub-page %d", cur.sub);
    } else if (cur.capture != s_focus.capture) {
        /* capture armed: the focus text is the prompt; capture finished:
         * the notice already said the result. While a key capture waits,
         * pc_main hands it every key first, so F1 cannot explain it then. */
        if (cur.capture) {
            out_add(text);
            if (cur.col == 0 && (!s_capture_hint_given || pca_verbosity() >= 2)) {
                out_add("The next key you press is used, even F1");
                s_capture_hint_given = 1;
            }
        }
    } else if (cur.tab != s_focus.tab || cur.sel != s_focus.sel) {
        focus_with_position(&cur, text, pos, sizeof(pos));
        out_add(pos);
    } else if (cur.col != s_focus.col) {
        out_add(text);
    } else if (strcmp(text, s_focus_text) != 0 && !s_notice_this_frame) {
        /* value changed in place (an Apply result notice already covers its own row) */
        out_add(text);
        if (cur.dirty && !s_apply_hint_given && cur.sub == PC_SETTINGS_SUB_SETTINGS) {
            out_add("Choose Apply to save");
            s_apply_hint_given = 1;
        }
    }

    /* resolution auto-revert countdown */
    if (cur.sub == PC_SETTINGS_SUB_CONFIRM_RES) {
        if ((cur.res_secs == 10 || cur.res_secs == 5) && cur.res_secs != s_res_secs_said) {
            out_addf("%d seconds", cur.res_secs);
            s_res_secs_said = cur.res_secs;
        }
    }

    s_focus = cur;
    snprintf(s_focus_text, sizeof(s_focus_text), "%s", text);
    s_set_active = 1;

    settings_context(ctx, sizeof(ctx));
    pca_set_context_text(ctx);
    (void)f;
}

/* 1 when this player's house has been saved at before, 0 when never, -1
 * when not in a town with a resident player (title, visitor). Plain reads
 * of save data. */
static int house_saved(void) {
    int pl;

    if (g_pca.game_class != PCA_GAME_PLAY || g_pca.player == NULL || g_pca.title_demo ||
        Common_Get(now_private) == NULL) {
        return -1;
    }
    pl = Common_Get(player_no);
    if (pl < 0 || pl >= mPr_FOREIGNER) {
        return -1;
    }
    if (mEv_CheckFirstIntro()) {
        return 0; /* no house yet: the arrangement may still point at another player's */
    }
    return Save_Get(homes[mHS_get_arrange_idx(pl)]).flags.has_saved ? 1 : 0;
}

/* Quitting now brings Mr. Resetti next time: a saved game is being played
 * (loading marks the save as in play, and so does the gyroid's Save and
 * Continue; only Save and Quit clears it). Approximated as: in town, the
 * player has saved at their house before, and Resetti is not disabled. */
static int resetti_on_quit(void) {
    return !g_pc_settings.disable_resetti && house_saved() == 1;
}

/* The quit confirmation's warning, without a final period. */
static void quit_warning(char* buf, int size) {
    int saved = house_saved();

    if (resetti_on_quit()) {
        snprintf(buf, size, "Quit game? Progress since your last save will be lost, and Mr. Resetti comes next time, "
                            "even right after Save and Continue. To quit safely, choose No, talk to the gyroid in "
                            "front of your house and choose Save and Quit");
    } else if (saved == 0 && mEv_CheckFirstIntro()) {
        snprintf(buf, size, "Quit game? This game has never been saved, so quitting now loses it. You can save at "
                            "the gyroid in front of your house once you have a house");
    } else if (saved == 0) {
        /* the gyroid refuses until a villager is met (ac_haniwa_move.c_inc:169) */
        int need_friend = mEv_CheckFirstJob() && mNpc_GetFriendAnimalNum(&Common_Get(now_private)->player_ID) == 0;
        snprintf(buf, size, "Quit game? This game has never been saved, so quitting now loses it. To save, choose No "
                            "and talk to the gyroid in front of your house%s",
                 need_friend ? "; during your part-time job it saves only after you have talked to a villager" : "");
    } else {
        snprintf(buf, size, "Quit game? Progress since your last save will be lost. To save, choose No and talk to "
                            "the gyroid in front of your house");
    }
}

/* "Resume, 1 of 3" */
static void pause_item(char* buf, int size) {
    int sel = pc_pause_menu_selection();
    snprintf(buf, size, "%s, %d of %d", pc_pause_menu_item_label(sel), sel + 1, pc_pause_menu_item_count());
}

static void pause_context(char* buf, int size) {
    char item[128], warn[320];
    int page = pc_pause_menu_page();

    pause_item(item, sizeof(item));
    if (page == PC_PAUSE_PAGE_CONFIRM_QUIT) {
        quit_warning(warn, sizeof(warn));
        snprintf(buf, size, "%s. %s. Left and right arrows choose, Enter confirms, Escape goes back.", warn, item);
    } else {
        snprintf(buf, size, "Pause menu. %s. Up and down move, Enter selects, Escape resumes the game.", item);
    }
}

static void update_pause(const PCAFrame* f) {
    char item[128], ctx[PC_ACCESS_SPEECH_MAX];
    int page = pc_pause_menu_page();
    int sel;

    if (page < 0) {
        if (s_was_paused) {
            out_add("Resumed");
            pca_log("pcmenu: pause closed");
        }
        s_was_paused = 0;
        s_pause_page = -1;
        s_pause_sel = -1;
        return;
    }

    sel = pc_pause_menu_selection();
    if (page != PC_PAUSE_PAGE_SETTINGS) {
        pause_item(item, sizeof(item));
        if (!s_was_paused) {
            out_add("Paused");
            out_add(item);
            pca_log("pcmenu: pause opened");
        } else if (page != s_pause_page) {
            if (page == PC_PAUSE_PAGE_CONFIRM_QUIT) {
                char warn[320];
                quit_warning(warn, sizeof(warn));
                out_add(warn);
            } else {
                out_add("Pause menu");
            }
            out_add(item);
        } else if (sel != s_pause_sel) {
            out_add(item);
        }
        pause_context(ctx, sizeof(ctx));
        pca_set_context_text(ctx);
    }

    s_was_paused = 1;
    s_pause_page = page;
    s_pause_sel = sel;
    (void)f;
}

/* ------------------------------------------------------------------------- */
/* F1 help (registered with core, asked before its generic help)             */
/* ------------------------------------------------------------------------- */

/* Up/down, left/right and down keys of the settings menu for its host: the
 * pause menu reads the keyboard directly (arrows or W A S D), the title
 * Options menu reads the game pad bindings. */
static void ud_keys(char* buf, int size) {
    if (g_pc_paused) {
        snprintf(buf, size, "Up and down arrows");
    } else {
        snprintf(buf, size, "%s and %s", key_name(g_pc_keybindings.stick_up), key_name(g_pc_keybindings.stick_down));
    }
}

/* cap=0 for use mid-sentence. */
static void lr_keys(char* buf, int size, int cap) {
    if (g_pc_paused) {
        snprintf(buf, size, "%s and right arrows", cap ? "Left" : "left");
    } else {
        snprintf(buf, size, "%s and %s", key_name(g_pc_keybindings.stick_left),
                 key_name(g_pc_keybindings.stick_right));
    }
}

static const char* down_key(void) {
    return g_pc_paused ? "Down arrow" : key_name(g_pc_keybindings.stick_down);
}

/* What each tab holds (tap 2 on the tab row or on a setting). */
static const struct {
    const char* tab;
    const char* desc;
} s_tab_help[] = {
    { "Video", "Video tab: display mode, VSync, frame limit, edge smoothing, texture filter, resolution and texture "
               "loading." },
    { "Audio", "Audio tab: master volume of the game." },
    { "Controls", "Controls tab: gamepad stick dead zones, and Keybindings, the key editor." },
    { "Gameplay", "Gameplay tab: Mr. Resetti, the store upgrade rule, smooth acre scrolling and the NES picture "
                  "shape." },
    { "Access", "Access tab: speech, verbosity, cue volume, facing announcements, radar, step movement, dialogue "
                "interrupt, fishing assist, spoilers, speech log, and optional 3D audio with its speakers, volume, "
                "elevation and smoothing." },
};

/* What each setting does, keyed by its label (pc_settings_menu.c item tables). */
static const struct {
    const char* label;
    const char* desc;
} s_setting_help[] = {
    /* Video */
    { "Display", "windowed, fullscreen, or a borderless window." },
    { "VSync", "matches frames to the monitor to stop tearing." },
    { "Max FPS", "frame rate limit, uncapped or 60 to 360." },
    { "MSAA", "smooths jagged edges. Needs a restart." },
    { "Texture filter", "on uses the game's smooth texture filtering, off keeps pixels sharp." },
    { "Resolution", "window size. After Apply you have 15 seconds to keep it, or it changes back." },
    { "Textures", "how a texture pack loads: on demand, preload, or preload and cache. Needs a restart." },
    /* Audio */
    { "Master volume", "volume of all game sound. Cue volume on the Access tab sets the accessibility sounds." },
    /* Controls */
    { "Stick deadzone", "how far the gamepad's movement stick must move before it counts. Raise it if you drift." },
    { "C-stick deadzone", "the same for the gamepad's camera stick." },
    { "Keybindings", "changes which keys and gamepad buttons play the game. The accessibility keys are fixed." },
    /* Gameplay */
    { "Resetti", "when enabled, Mr. Resetti scolds you after you quit without saving." },
    { "Shop upgrade", "Multiplayer keeps the original rule that the last store upgrade needs a shopper from "
                      "another town; Singleplayer drops it." },
    { "Borderless acres", "on scrolls smoothly from acre to acre, off keeps the original acre-by-acre camera." },
    { "NES aspect", "shape of the NES picture, 4:3 or stretched to the window." },
    /* Access */
    { "Speech", "turns all speech on or off. If you turn it off, turn it back on here or in settings.ini." },
    { "Verbosity", "how much detail is spoken: terse, normal or verbose. F12 changes it during play." },
    { "Cue volume", "volume of the accessibility sounds such as radar pings and chimes. F10 and F11 change it during "
                    "play." },
    { "Facing tile", "says what is in front of you as you walk. F5 toggles it during play." },
    { "Radar", "short pings for nearby things, panned toward them. F6 toggles it during play." },
    { "Step movement", "each press of a movement key moves one tile. F7 toggles it during play." },
    { "Dialog interrupt", "on, a new conversation page cuts off the one being read; off, pages wait their turn." },
    { "Fishing assist", "Cue only plays a sound at the bite, Longer bite gives you more time to hook the fish, "
                        "Auto-hook hooks it for you." },
    { "Spoilers", "on also tells hidden things, such as what is buried or what a tree holds." },
    { "Speech log", "writes everything spoken to access_log.txt. Needs a restart." },
    { "3D audio", "optional Steam Audio 3D sound for headphones, for game sounds and cues. Off is normal stereo. "
                  "Unavailable means Steam Audio could not load; choose On and Apply to try again. F8 toggles it "
                  "during play." },
    { "Virtual speakers", "with 3D audio on, plays music and menu sounds through virtual front speakers." },
    { "3D volume", "loudness of sounds placed in 3D, up to 200 percent." },
    { "3D elevation", "how much of a sound's height above or below you is heard." },
    { "3D smoothing", "Smooth blends between directions; Nearest is crisper but can click." },
};

static const char* tab_help(int tab) {
    const char* name = pc_settings_menu_tab_name(tab);
    for (int i = 0; i < (int)(sizeof(s_tab_help) / sizeof(s_tab_help[0])); i++) {
        if (strcmp(name, s_tab_help[i].tab) == 0) {
            return s_tab_help[i].desc;
        }
    }
    return "";
}

/* The focused setting's label ("Max FPS" from "Max FPS: 60") and description. */
static const char* setting_help(char* label, int size) {
    char text[PC_ACCESS_SPEECH_MAX];
    int n = 0;

    pc_settings_menu_focus_text(text, sizeof(text), 0);
    while (text[n] && text[n] != ':' && text[n] != ',' && n < size - 1) {
        label[n] = text[n];
        n++;
    }
    label[n] = '\0';
    for (int i = 0; i < (int)(sizeof(s_setting_help) / sizeof(s_setting_help[0])); i++) {
        if (strcmp(label, s_setting_help[i].label) == 0) {
            return s_setting_help[i].desc;
        }
    }
    return NULL;
}

static void settings_help_text(const PCSettingsMenuFocus* fc, int tap, char* buf, int size) {
    char ud[64], lr[64], label[64];
    const char* desc;
    int items = fc->count - 2; /* settings page: items, then Apply, then Back */

    ud_keys(ud, sizeof(ud));
    lr_keys(lr, sizeof(lr), 1);
    switch (fc->sub) {
        case PC_SETTINGS_SUB_CONFIRM_RES:
            snprintf(buf, size, "Keep this resolution? %s choose Keep or Revert, %s confirms, %s reverts. It changes "
                     "back by itself in %d seconds.", lr, select_key(), back_key(), fc->res_secs);
            return;
        case PC_SETTINGS_SUB_CONFIRM_BACK:
            snprintf(buf, size, "Discard changes? Keep editing goes back to the settings, Discard leaves without "
                     "saving them. %s choose, %s confirms, %s keeps editing.", lr, select_key(), back_key());
            return;
        case PC_SETTINGS_SUB_BINDINGS:
            if (fc->capture) {
                if (fc->col) {
                    snprintf(buf, size, "Waiting for a controller button or trigger. Delete clears this binding, "
                                        "Escape cancels.");
                } else {
                    snprintf(buf, size, "Waiting for a key: press the new key or a mouse button. Escape cancels.");
                }
            } else if (tap >= 2) {
                snprintf(buf, size, "Bindings are saved as soon as you set them; Apply is not needed. While it waits "
                                    "for a key, the next key you press is used, even F1; Escape cancels. Avoid keys "
                                    "the accessibility hotkeys use: R, C, F, G, T, B, H, P, V, N, U, M, O, grave "
                                    "accent, Page Up, Page Down, Home, End, Backspace and F1 to F12. Restore defaults "
                                    "puts every key back.");
            } else {
                lr_keys(lr, sizeof(lr), 0);
                snprintf(buf, size, "Keybindings. %s choose a game button, %s choose the keyboard or gamepad column, "
                         "%s rebinds it: then press the new key. A key already in use swaps places with the old "
                         "one. Restore defaults and Back are at the bottom; %s goes back. Press F1 twice for more.",
                         ud, lr, select_key(), back_key());
            }
            return;
        default:
            break;
    }

    if (fc->sel < 0) {
        if (tap >= 2) {
            snprintf(buf, size, "%s", tab_help(fc->tab));
        } else {
            snprintf(buf, size, "Tab row, %s tab. %s switch tabs: Video, Audio, Controls, Gameplay and Access. %s "
                     "goes into the tab. Nothing changes until you choose Apply at the bottom; %s leaves. Press F1 "
                     "twice for what this tab holds.", pc_settings_menu_tab_name(fc->tab), lr, down_key(),
                     back_key());
        }
    } else if (fc->sel < items) {
        desc = setting_help(label, sizeof(label));
        if (tap >= 2) {
            snprintf(buf, size, "%s %s move; Apply and Back are below the last setting. C reads the selected "
                     "setting with details. %s goes back.", tab_help(fc->tab), ud, back_key());
        } else if (strcmp(label, "Keybindings") == 0) {
            snprintf(buf, size, "Keybindings: %s %s opens the key editor.", desc ? desc : "", select_key());
        } else {
            snprintf(buf, size, "%s: %s %s change it. Choose Apply at the bottom to save. Press F1 twice for this "
                     "tab.", label, desc ? desc : "", lr);
        }
    } else if (fc->sel == items) {
        snprintf(buf, size, "Apply saves your changes on every tab. %s %s applies.",
                 fc->dirty ? "You have unapplied changes." : "Nothing has changed yet.", select_key());
    } else {
        snprintf(buf, size, "Back leaves the settings. With unapplied changes it asks whether to discard them. %s "
                 "selects it.", select_key());
    }
}

static int pcmenu_help(const PCAFrame* f, int tap) {
    PCSettingsMenuFocus fc;
    char buf[PC_ACCESS_SPEECH_MAX];
    int page = pc_pause_menu_page();

    if (pc_settings_menu_get_focus(&fc)) {
        /* shared by the pause menu's Settings and the title screen's Options */
        settings_help_text(&fc, tap, buf, sizeof(buf));
        pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
        return 1;
    }
    if (page == PC_PAUSE_PAGE_CONFIRM_QUIT) {
        if (tap >= 2) {
            snprintf(buf, sizeof(buf), "To keep your progress, choose No, resume, talk to the Gyroid in front of your "
                     "house and choose Save and Quit. Save and Continue alone is not enough: closing the game "
                     "afterwards still counts as quitting without saving%s.", g_pc_settings.disable_resetti ? ""
                     : ", and Mr. Resetti visits next time, unless he is disabled in Settings, Gameplay tab");
            pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
        } else {
            /* same warning as the page announcement (Mr. Resetti when due) */
            char warn[320];
            quit_warning(warn, sizeof(warn));
            snprintf(buf, sizeof(buf), "%s. No goes back, Yes closes the game without saving. Left and right "
                     "arrows choose, Enter confirms, Escape goes back. Press F1 twice for more.", warn);
            pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
        }
        return 1;
    }
    if (page >= 0) {
        if (tap >= 2) {
            pca_say("The game is frozen while paused. Settings holds the video, audio, controls, gameplay and "
                    "accessibility options; the Access tab has speech, verbosity, radar, step movement, fishing "
                    "assist and 3D audio. Quit Game closes the game without saving; to save and quit, talk to the "
                    "Gyroid in front of your house and choose Save and Quit. R repeats, C reads the selected item.",
                    PCA_F_INTERRUPT | PCA_F_USER);
        } else {
            pca_say("Pause menu: Resume, Settings, Quit Game. Up and down arrows or W and S move, Enter or Space "
                    "selects, Escape resumes. Press F1 twice for more.", PCA_F_INTERRUPT | PCA_F_USER);
        }
        return 1;
    }
    (void)f;
    return 0;
}

void pca_pcmenu_init(void) {
    s_was_paused = 0;
    s_pause_page = -1;
    s_pause_sel = -1;
    s_set_active = 0;
    memset(&s_focus, 0, sizeof(s_focus));
    s_focus_text[0] = '\0';
    s_apply_hint_given = 0;
    s_nav_hint_given = 0;
    s_capture_hint_given = 0;
    s_res_secs_said = -1;
    s_prev_speech_setting = g_pc_settings.access_speech;
    out_reset();
    pca_register_help(pcmenu_help);
}

void pca_pcmenu_update(const PCAFrame* f) {
    const char* notice;

    out_reset();

    /* results of the last menu action (apply, captures, discard, revert) */
    notice = pc_settings_menu_pop_notice();
    s_notice_this_frame = notice != NULL;
    if (notice) {
        out_add(notice);
        pca_log("pcmenu: notice: %s", notice);
    }

    update_settings(f);
    update_pause(f);

    /* Speech was just switched off from the menu (Apply): one last utterance.
     * Core drops routed speech once access_speech is 0, so lift the setting
     * for this single call; core still applies --access-mute, the log and the
     * script hook. Nothing else reads the setting in between. */
    if (s_prev_speech_setting && !g_pc_settings.access_speech) {
        pca_log("pcmenu: speech turned off");
        out_add("Speech off. To turn it back on, open Settings, Access tab, Speech");
        g_pc_settings.access_speech = 1;
        pca_say(s_out, PCA_F_INTERRUPT | PCA_F_FORCE);
        g_pc_settings.access_speech = 0;
        out_reset();
    }
    s_prev_speech_setting = g_pc_settings.access_speech;

    if (s_out_len > 0) {
        pca_say(s_out, PCA_F_INTERRUPT);
    }
}

int pca_pcmenu_action(int action, const PCAFrame* f) {
    char ctx[PC_ACCESS_SPEECH_MAX];

    if (action != PCA_ACT_READ_CONTEXT) {
        return 0;
    }
    if (pc_settings_menu_active()) {
        settings_context(ctx, sizeof(ctx));
    } else if (pc_pause_menu_page() >= 0) {
        pause_context(ctx, sizeof(ctx));
    } else {
        return 0;
    }
    pca_set_context_text(ctx);
    pca_say(ctx, PCA_F_INTERRUPT | PCA_F_USER | PCA_F_NO_HISTORY);
    (void)f;
    return 1;
}
