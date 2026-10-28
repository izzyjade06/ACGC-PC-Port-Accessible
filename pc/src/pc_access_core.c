/* pc_access_core.c - Accessibility layer core: per-frame snapshot, hotkeys,
 * speech routing with dedup channels, virtual pad, logging.
 *
 * Hooks: pc_main.c (init, args, SDL key events), graph.c (pc_access_frame
 * after game_main), pc_pad.c (keyboard layer, virtual pad, rumble).
 */
#include "pc_access_internal.h"
#include "pc_settings.h"
#include "pc_keybindings.h"
#include "pc_pause_menu.h"
#include "pc_settings_menu.h"
#include "pc_typing.h"
#include "pc_hrtf.h"

#include <stdarg.h>
#include <ctype.h>
#include <dolphin/pad.h>

#include "game.h"
#include "m_play.h"
#include "m_submenu.h"
#include "m_msg.h"
#include "m_choice.h"
#include "m_player.h"
#include "m_player_lib.h"
#include "m_event.h"
#include "m_common_data.h"
#include "m_field_info.h"
#include "first_game.h"
#include "second_game.h"
#include "m_trademark.h"
#include "famicom_emu.h"
#include "m_prenmi.h"

PCAFrame g_pca;
int g_pca_log_enabled = 0;

static int s_inited = 0;
static int s_mute = 0;                 /* --access-mute: log only, no speech output */
static const char* s_script_path = NULL;
static FILE* s_log = NULL;

/* ------------------------------------------------------------------------- */
/* Logging                                                                   */
/* ------------------------------------------------------------------------- */

void pca_log(const char* fmt, ...) {
    va_list ap;

    if (!s_log) {
        return;
    }
    fprintf(s_log, "[%6u] ", (unsigned)g_pca.frame);
    va_start(ap, fmt);
    vfprintf(s_log, fmt, ap);
    va_end(ap);
    fputc('\n', s_log);
    fflush(s_log);
}

/* ------------------------------------------------------------------------- */
/* Speech routing                                                            */
/* ------------------------------------------------------------------------- */

typedef struct {
    char query[PC_ACCESS_SPEECH_MAX];
} PCAChanState;

static PCAChanState s_chan[PCA_CH_COUNT];
static Uint32 s_last_user_ticks = 0;
static Uint32 s_ambient_pause_until = 0;
static char s_last_ambient[PC_ACCESS_SPEECH_MAX];
static Uint32 s_last_ambient_ticks = 0;
static char s_context_text[PC_ACCESS_SPEECH_MAX];

void pca_say(const char* text, int flags) {
    Uint32 now;
    int interrupt;
    char buf[PC_ACCESS_SPEECH_MAX];
    int n = 0;

    if (!text) {
        return;
    }
    /* trim leading whitespace, drop trailing whitespace */
    while (*text == ' ' || *text == '\n' || *text == '\t') {
        text++;
    }
    snprintf(buf, sizeof(buf), "%s", text);
    n = (int)strlen(buf);
    while (n > 0 && (buf[n - 1] == ' ' || buf[n - 1] == '\n' || buf[n - 1] == '\t')) {
        buf[--n] = '\0';
    }
    if (n == 0) {
        return;
    }

    now = SDL_GetTicks();
    interrupt = (flags & PCA_F_INTERRUPT) != 0;
    if (flags & PCA_F_AMBIENT) {
        if (pca_ambient_paused()) {
            return;
        }
        if (strcmp(buf, s_last_ambient) == 0 && now - s_last_ambient_ticks < 400) {
            return;
        }
        snprintf(s_last_ambient, sizeof(s_last_ambient), "%s", buf);
        s_last_ambient_ticks = now;
        /* never cut off an answer the player just asked for */
        if (now - s_last_user_ticks < 1500) {
            interrupt = 0;
        }
    }
    if (flags & PCA_F_USER) {
        s_last_user_ticks = now;
    }

    pca_log("SAY%s %s", interrupt ? "!" : " ", buf);
    pca_script_on_speech(buf);
    if (!g_pc_settings.access_speech || s_mute) {
        return;
    }
    pc_access_speech_output(buf, interrupt, !(flags & PCA_F_NO_HISTORY));
}

void pca_sayf(int flags, const char* fmt, ...) {
    char buf[PC_ACCESS_SPEECH_MAX];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    pca_say(buf, flags);
}

int pca_say_checked(PCAChannel ch, const char* text, const char* query, int flags) {
    if (ch < 0 || ch >= PCA_CH_COUNT || !text) {
        return 0;
    }
    if (!query) {
        query = text;
    }
    if (!*query) {
        return 0;
    }
    if (!(flags & PCA_F_FORCE) && strcmp(s_chan[ch].query, query) == 0) {
        return 0;
    }
    snprintf(s_chan[ch].query, sizeof(s_chan[ch].query), "%s", query);
    pca_say(text, flags);
    return 1;
}

void pca_channel_reset(PCAChannel ch) {
    if (ch >= 0 && ch < PCA_CH_COUNT) {
        s_chan[ch].query[0] = '\0';
    }
}

void pca_ambient_pause_ms(Uint32 ms) {
    Uint32 until = SDL_GetTicks() + ms;
    if ((Sint32)(until - s_ambient_pause_until) > 0) {
        s_ambient_pause_until = until;
    }
}

int pca_ambient_paused(void) {
    return (Sint32)(s_ambient_pause_until - SDL_GetTicks()) > 0;
}

void pca_set_context_text(const char* text) {
    snprintf(s_context_text, sizeof(s_context_text), "%s", text ? text : "");
}

int pca_verbosity(void) {
    return g_pc_settings.access_verbosity;
}

/* Public simple API (pc_access.h) */
void pc_access_speak(const char* text, int interrupt) {
    pca_say(text, interrupt ? PCA_F_INTERRUPT : 0);
}

void pc_access_speakf(int interrupt, const char* fmt, ...) {
    char buf[PC_ACCESS_SPEECH_MAX];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    pca_say(buf, interrupt ? PCA_F_INTERRUPT : 0);
}

void pc_access_speak_queued(const char* text) {
    pca_say(text, 0);
}

#ifndef _WIN32
/* A failed start before the window (pc_main.c): the access layer is not up
 * yet, only the speech started early. Same settings as pca_say. */
int pc_access_speak_startup_error(const char* text) {
    if (!g_pc_settings.access_speech || s_mute || !pc_access_speech_available()) {
        return 0;
    }
    pc_access_speech_output(text, 1, 0);
    return 1;
}
#endif

/* ------------------------------------------------------------------------- */
/* Virtual pad                                                               */
/* ------------------------------------------------------------------------- */

#define PRESS_QUEUE 16

static struct {
    u16 buttons;
    int frames;
} s_press_q[PRESS_QUEUE];
static int s_press_head = 0, s_press_tail = 0;
static u16 s_press_now = 0;       /* buttons applied this frame */
static int s_press_left = 0;      /* frames remaining for s_press_now */
static int s_press_gap = 0;       /* released frames before the next press */
static int s_stick_active = 0;
static s8 s_stick_x = 0, s_stick_y = 0;
static int s_user_stick = 0;
static int s_user_sx = 0, s_user_sy = 0;
static u16 s_user_buttons = 0, s_user_prev_buttons = 0, s_user_pressed = 0;

void pca_pad_press(u16 buttons, int frames) {
    int next = (s_press_tail + 1) % PRESS_QUEUE;
    if (next == s_press_head || frames <= 0) {
        return;
    }
    s_press_q[s_press_tail].buttons = buttons;
    s_press_q[s_press_tail].frames = frames;
    s_press_tail = next;
}

void pca_pad_set_stick(int active, s8 x, s8 y) {
    s_stick_active = active;
    s_stick_x = active ? x : 0;
    s_stick_y = active ? y : 0;
}

void pca_pad_clear(void) {
    s_press_head = s_press_tail = 0;
    s_press_now = 0;
    s_press_left = 0;
    s_press_gap = 0;
    s_stick_active = 0;
}

int pca_pad_user_stick(void) { return s_user_stick; }
void pca_pad_user_stick_xy(int* x, int* y) {
    if (x) *x = s_user_sx;
    if (y) *y = s_user_sy;
}
u16 pca_pad_user_buttons(void) { return s_user_buttons; }
u16 pca_pad_user_pressed(void) { return s_user_pressed; }

/* Once per frame: advance the press queue. Each press is preceded by at least
 * one released frame because the game detects presses as edges. */
static void pad_advance(void) {
    s_user_pressed = (u16)(s_user_buttons & ~s_user_prev_buttons);
    s_user_prev_buttons = s_user_buttons;

    if (s_press_left > 0) {
        s_press_left--;
        if (s_press_left == 0) {
            s_press_now = 0;
            s_press_gap = 1;
        }
        return;
    }
    if (s_press_gap > 0) {
        s_press_gap--;
        return;
    }
    if (s_press_head != s_press_tail) {
        s_press_now = s_press_q[s_press_head].buttons;
        s_press_left = s_press_q[s_press_head].frames;
        s_press_head = (s_press_head + 1) % PRESS_QUEUE;
    }
}

static int key_bound_to_game(SDL_Scancode sc);

void pc_access_filter_pad(void* pad_status) {
    PADStatus* st = (PADStatus*)pad_status;

    if (!s_inited || !st) {
        return;
    }
    /* Scripted test runs must be deterministic: ignore the real keyboard and
     * any connected controller (stick drift, held keys). */
    if (pca_script_active()) {
        st->button = 0;
        st->stickX = st->stickY = 0;
        st->substickX = st->substickY = 0;
        st->triggerLeft = st->triggerRight = 0;
    }

    /* raw user input, before our overrides */
    s_user_buttons = st->button;
    s_user_stick = (st->stickX > 20 || st->stickX < -20 || st->stickY > 20 || st->stickY < -20);
    s_user_sx = st->stickX;
    s_user_sy = st->stickY;

    /* Right Shift held: walk slowly (keyboard movement is always full tilt,
     * which scares bugs and fish). */
    if (!s_stick_active && SDL_GetKeyboardState(NULL)[SDL_SCANCODE_RSHIFT] &&
        !key_bound_to_game(SDL_SCANCODE_RSHIFT)) {
        st->stickX = (s8)(st->stickX * 35 / 100);
        st->stickY = (s8)(st->stickY * 35 / 100);
    }

    /* The NES emulator's exit combo is an exact button match: never add input. */
    if (g_pc_nes_active || g_pca.game_class == PCA_GAME_FAMICOM) {
        return;
    }
    if (s_stick_active) {
        st->stickX = s_stick_x;
        st->stickY = s_stick_y;
    }
    st->button |= s_press_now;
}

/* ------------------------------------------------------------------------- */
/* Keyboard layer and hotkeys                                                */
/* ------------------------------------------------------------------------- */

enum { M_CTRL = 1, M_ALT = 2, M_SHIFT = 4 };

typedef struct {
    int action;
    SDL_Scancode key;
    int mods;
    const char* name;
} PCAKeyDef;

static const PCAKeyDef s_keys[] = {
    { PCA_ACT_REPEAT,          SDL_SCANCODE_R,        0,      "R" },
    { PCA_ACT_READ_CONTEXT,    SDL_SCANCODE_C,        0,      "C" },
    { PCA_ACT_READ_CONTEXT,    SDL_SCANCODE_C,        M_ALT,  "Alt+C" },
    { PCA_ACT_HELP,            SDL_SCANCODE_F1,       0,      "F1" },
    { PCA_ACT_SILENCE,         SDL_SCANCODE_F2,       0,      "F2" },
    { PCA_ACT_TIME,            SDL_SCANCODE_T,        0,      "T" },
    { PCA_ACT_MONEY,           SDL_SCANCODE_B,        0,      "B" },
    { PCA_ACT_LOCATION,        SDL_SCANCODE_G,        0,      "G" },
    { PCA_ACT_COORDS,          SDL_SCANCODE_G,        M_ALT,  "Alt+G" },
    { PCA_ACT_HELD,            SDL_SCANCODE_H,        0,      "H" },
    { PCA_ACT_POCKETS,         SDL_SCANCODE_P,        0,      "P" },
    { PCA_ACT_VILLAGERS,       SDL_SCANCODE_V,        0,      "V" },
    { PCA_ACT_EVENTS,          SDL_SCANCODE_N,        0,      "N" },
    { PCA_ACT_MAIL,            SDL_SCANCODE_U,        0,      "U" },
    { PCA_ACT_MUSEUM,          SDL_SCANCODE_M,        0,      "M" },
    { PCA_ACT_QUESTS,          SDL_SCANCODE_O,        0,      "O" },
    { PCA_ACT_READ_FACING,     SDL_SCANCODE_F,        0,      "F" },
    { PCA_ACT_READ_STANDING,   SDL_SCANCODE_F,        M_ALT,  "Alt+F" },
    { PCA_ACT_SCAN_NEARBY,     SDL_SCANCODE_F,        M_CTRL, "Ctrl+F" },
    { PCA_ACT_TRACK_CAT_PREV,  SDL_SCANCODE_PAGEUP,   M_CTRL, "Ctrl+Page Up" },
    { PCA_ACT_TRACK_CAT_NEXT,  SDL_SCANCODE_PAGEDOWN, M_CTRL, "Ctrl+Page Down" },
    { PCA_ACT_TRACK_PREV,      SDL_SCANCODE_PAGEUP,   0,      "Page Up" },
    { PCA_ACT_TRACK_NEXT,      SDL_SCANCODE_PAGEDOWN, 0,      "Page Down" },
    { PCA_ACT_TRACK_READ,      SDL_SCANCODE_HOME,     0,      "Home" },
    { PCA_ACT_TRACK_GO,        SDL_SCANCODE_END,      0,      "End" },
    { PCA_ACT_TRACK_SORT,      SDL_SCANCODE_GRAVE,    0,      "Grave accent" },
    { PCA_ACT_MARK_1,          SDL_SCANCODE_1,        M_ALT,  "Alt+1" },
    { PCA_ACT_MARK_2,          SDL_SCANCODE_2,        M_ALT,  "Alt+2" },
    { PCA_ACT_MARK_3,          SDL_SCANCODE_3,        M_ALT,  "Alt+3" },
    { PCA_ACT_MARK_4,          SDL_SCANCODE_4,        M_ALT,  "Alt+4" },
    { PCA_ACT_MARK_5,          SDL_SCANCODE_5,        M_ALT,  "Alt+5" },
    { PCA_ACT_MARK_6,          SDL_SCANCODE_6,        M_ALT,  "Alt+6" },
    { PCA_ACT_MARK_7,          SDL_SCANCODE_7,        M_ALT,  "Alt+7" },
    { PCA_ACT_MARK_8,          SDL_SCANCODE_8,        M_ALT,  "Alt+8" },
    { PCA_ACT_MARK_9,          SDL_SCANCODE_9,        M_ALT,  "Alt+9" },
    { PCA_ACT_MARK_10,         SDL_SCANCODE_0,        M_ALT,  "Alt+0" },
    { PCA_ACT_NAV_CANCEL,      SDL_SCANCODE_BACKSPACE,0,      "Backspace" },
    { PCA_ACT_CURSOR_UP,       SDL_SCANCODE_UP,       M_CTRL, "Ctrl+Up" },
    { PCA_ACT_CURSOR_DOWN,     SDL_SCANCODE_DOWN,     M_CTRL, "Ctrl+Down" },
    { PCA_ACT_CURSOR_LEFT,     SDL_SCANCODE_LEFT,     M_CTRL, "Ctrl+Left" },
    { PCA_ACT_CURSOR_RIGHT,    SDL_SCANCODE_RIGHT,    M_CTRL, "Ctrl+Right" },
    { PCA_ACT_CURSOR_GO,       SDL_SCANCODE_RETURN,   M_CTRL, "Ctrl+Enter" },
    { PCA_ACT_CURSOR_RESET,    SDL_SCANCODE_BACKSPACE,M_CTRL, "Ctrl+Backspace" },
    { PCA_ACT_STEP_TOGGLE,     SDL_SCANCODE_F7,       0,      "F7" },
    { PCA_ACT_TOGGLE_FACING,   SDL_SCANCODE_F5,       0,      "F5" },
    { PCA_ACT_TOGGLE_BEACONS,  SDL_SCANCODE_F6,       0,      "F6" },
    { PCA_ACT_TOGGLE_HRTF,     SDL_SCANCODE_F8,       0,      "F8" },
    { PCA_ACT_RESTART_SPEECH,  SDL_SCANCODE_F9,       0,      "F9" },
    { PCA_ACT_CUE_VOL_DOWN,    SDL_SCANCODE_F10,      0,      "F10" },
    { PCA_ACT_CUE_VOL_UP,      SDL_SCANCODE_F11,      0,      "F11" },
    { PCA_ACT_VERBOSITY,       SDL_SCANCODE_F12,      0,      "F12" },
};
#define NUM_KEYS ((int)(sizeof(s_keys) / sizeof(s_keys[0])))

const char* pca_action_key_name(int action) {
    for (int i = 0; i < NUM_KEYS; i++) {
        if (s_keys[i].action == action) {
            return s_keys[i].name;
        }
    }
    return "";
}

static int s_tap_action = PCA_ACT_NONE;
static Uint32 s_tap_ticks = 0;
static int s_tap_count = 0;

int pca_tap_count(void) {
    return s_tap_count;
}

/* Keys the game reads through keybindings.ini. */
static int key_bound_to_game(SDL_Scancode sc) {
    const PCKeybindings* kb = &g_pc_keybindings;
    const PCInputCode codes[] = {
        kb->a, kb->b, kb->x, kb->y, kb->start, kb->z, kb->l, kb->r,
        kb->stick_up, kb->stick_down, kb->stick_left, kb->stick_right,
        kb->cstick_up, kb->cstick_down, kb->cstick_left, kb->cstick_right,
        kb->dpad_up, kb->dpad_down, kb->dpad_left, kb->dpad_right,
    };
    for (int i = 0; i < (int)(sizeof(codes) / sizeof(codes[0])); i++) {
        if (!(codes[i] & PC_INPUT_MOUSE_BIT) && (SDL_Scancode)codes[i] == sc) {
            return 1;
        }
    }
    return 0;
}

int pc_access_keyboard_layer_active(void) {
    const Uint8* keys;

    if (!s_inited) {
        return 0;
    }
    keys = SDL_GetKeyboardState(NULL);
    if ((keys[SDL_SCANCODE_LCTRL] && !key_bound_to_game(SDL_SCANCODE_LCTRL)) ||
        (keys[SDL_SCANCODE_RCTRL] && !key_bound_to_game(SDL_SCANCODE_RCTRL)) ||
        (keys[SDL_SCANCODE_LALT] && !key_bound_to_game(SDL_SCANCODE_LALT)) ||
        (keys[SDL_SCANCODE_RALT] && !key_bound_to_game(SDL_SCANCODE_RALT))) {
        return 1;
    }
    return 0;
}

static void warn_key_conflicts(void) {
    char buf[256];
    int n = 0;

    buf[0] = '\0';
    for (int i = 0; i < NUM_KEYS; i++) {
        if (s_keys[i].mods == 0 && key_bound_to_game(s_keys[i].key)) {
            n += snprintf(buf + n, sizeof(buf) - n, "%s%s", n ? ", " : "", s_keys[i].name);
            if (n >= (int)sizeof(buf) - 16) {
                break;
            }
        }
    }
    if (buf[0]) {
        pca_log("key conflicts with game bindings: %s", buf);
        pca_sayf(0, "Warning: these accessibility keys are also bound to game buttons: %s. Use Ctrl or Alt with them, "
                    "or change keybindings.ini.", buf);
    }
}

/* ------------------------------------------------------------------------- */
/* Core actions                                                              */
/* ------------------------------------------------------------------------- */

static const char* const s_verbosity_names[] = { "Terse", "Normal", "Verbose" };

#define MAX_HELP_FNS 16
static PCAHelpFn s_help_fns[MAX_HELP_FNS];
static int s_help_count = 0;

void pca_register_help(PCAHelpFn fn) {
    if (fn && s_help_count < MAX_HELP_FNS) {
        s_help_fns[s_help_count++] = fn;
    }
}

static void speak_help(void) {
    const PCAFrame* f = &g_pca;
    int tap = pca_tap_count();

    for (int i = 0; i < s_help_count; i++) {
        if (s_help_fns[i](f, tap)) {
            return;
        }
    }

    if (f->paused) {
        pca_say("Pause menu. Up and down arrows move, Enter selects, Escape goes back. "
                "R repeats the last thing spoken.", PCA_F_INTERRUPT | PCA_F_USER);
        return;
    }
    if (g_pc_typing_mode && g_pc_editor_active) {
        pca_say("Typing mode. Type letters directly, Backspace deletes. Enter finishes one-line fields and starts "
                "a new line in letters; Ctrl+Enter always finishes. Ctrl+X changes the accent. Tab leaves typing "
                "mode. Alt+C reads the whole text.", PCA_F_INTERRUPT | PCA_F_USER);
        return;
    }
    if (f->menu_open) {
        pca_say("Menu. W A S D or arrows move the cursor, Space selects, Left Shift goes back, Enter closes. "
                "C reads details of the selected item. In text entry, Tab turns on keyboard typing.",
                PCA_F_INTERRUPT | PCA_F_USER);
        return;
    }
    if (f->msg_open) {
        pca_say("Conversation. Space continues, W and S choose an answer, C reads the current text again.",
                PCA_F_INTERRUPT | PCA_F_USER);
        return;
    }
    if (tap >= 2) {
        pca_say("Object tracker: Page Up and Page Down choose an object, Ctrl+Page Up and Page Down change category, "
                "Home says where it is, End walks there, Backspace stops walking, grave accent changes sorting. "
                "Alt+1 to Alt+0 read a marker, double tap to save or walk to it, triple tap to clear. "
                "Look cursor: Ctrl+arrows move it, Ctrl+Enter walks there, Ctrl+Backspace resets it. "
                "Toggles: F5 facing announcements, F6 radar, F7 step movement, F8 3D audio, F9 restart speech, "
                "F10 and F11 cue volume, F12 verbosity.", PCA_F_INTERRUPT | PCA_F_USER);
        return;
    }
    pca_say("Keys: W A S D move, hold Right Shift to walk slowly, Space is A, Left Shift is B, X and Y, Enter is "
            "Start, Q and E are L and R, I J K L is the d-pad. R repeat, C read again, F facing tile, Alt+F your tile, Ctrl+F nearby, "
            "G location, Alt+G coordinates, T time, B bells, H held item, P pockets, V villagers, N events, "
            "U mail, M museum, O favours. Press F1 twice for tracker and toggle keys.",
            PCA_F_INTERRUPT | PCA_F_USER);
}

static int core_action(int action) {
    char buf[128];

    switch (action) {
        case PCA_ACT_REPEAT:
            pc_access_speech_repeat(pca_tap_count() > 1);
            pca_log("REPEAT tap=%d", pca_tap_count());
            return 1;
        case PCA_ACT_SILENCE:
            pc_access_silence();
            return 1;
        case PCA_ACT_HELP:
            speak_help();
            return 1;
        case PCA_ACT_TOGGLE_FACING:
            g_pc_settings.access_facing_read = !g_pc_settings.access_facing_read;
            pc_settings_save();
            pc_access_cue(g_pc_settings.access_facing_read ? PC_ACCESS_CUE_TOGGLE_ON : PC_ACCESS_CUE_TOGGLE_OFF, 0.0f);
            pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "Facing announcements %s",
                     g_pc_settings.access_facing_read ? "on" : "off");
            return 1;
        case PCA_ACT_TOGGLE_BEACONS:
            g_pc_settings.access_beacons = !g_pc_settings.access_beacons;
            pc_settings_save();
            pc_access_cue(g_pc_settings.access_beacons ? PC_ACCESS_CUE_TOGGLE_ON : PC_ACCESS_CUE_TOGGLE_OFF, 0.0f);
            pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "Radar %s", g_pc_settings.access_beacons ? "on" : "off");
            return 1;
        case PCA_ACT_TOGGLE_HRTF: {
            int want = !pc_hrtf_active();
            int got = pc_hrtf_set_enabled(want);
            if (want && !got) {
                pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "3D audio unavailable: %s", pc_hrtf_status_text());
            } else {
                g_pc_settings.hrtf = got;
                pc_settings_save();
                pc_access_cue(got ? PC_ACCESS_CUE_TOGGLE_ON : PC_ACCESS_CUE_TOGGLE_OFF, 0.0f);
                pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "3D audio %s", got ? "on" : "off");
            }
            return 1;
        }
        case PCA_ACT_RESTART_SPEECH:
            pc_access_speech_redetect();
            return 1;
        case PCA_ACT_CUE_VOL_DOWN:
        case PCA_ACT_CUE_VOL_UP: {
            int v = g_pc_settings.access_cue_volume + (action == PCA_ACT_CUE_VOL_UP ? 10 : -10);
            if (v < 0) v = 0;
            if (v > 100) v = 100;
            g_pc_settings.access_cue_volume = v;
            pc_access_audio_set_volume(v);
            pc_settings_save();
            pc_access_cue(PC_ACCESS_CUE_PICKUP, 0.0f);
            snprintf(buf, sizeof(buf), "Cue volume %d", v);
            pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
            return 1;
        }
        case PCA_ACT_VERBOSITY:
            g_pc_settings.access_verbosity = (g_pc_settings.access_verbosity + 1) % 3;
            pc_settings_save();
            pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "%s verbosity", s_verbosity_names[g_pc_settings.access_verbosity]);
            return 1;
        default:
            return 0;
    }
}

typedef int (*PCAActionFn)(int action, const PCAFrame* f);

static const PCAActionFn s_action_chain[] = {
    pca_pcmenu_action, pca_scenes_action, pca_editor_action, pca_menu_action, pca_menu2_action,
    pca_dialog_action, pca_nav_action, pca_tracker_action, pca_mech_action, pca_world_action,
    pca_info_action,
};

void pca_dispatch_action(int action) {
    Uint32 now = SDL_GetTicks();

    if (action == s_tap_action && now - s_tap_ticks < 500) {
        s_tap_count++;
    } else {
        s_tap_count = 1;
    }
    s_tap_action = action;
    s_tap_ticks = now;
    /* Key events are pumped after the frame snapshot; if the GAME instance has
     * changed since (scene switch), don't let modules touch the old one. */
    if ((GAME*)gamePT != g_pca.game) {
        g_pca.game = (GAME*)gamePT;
        g_pca.game_class = PCA_GAME_NONE;
        g_pca.play = NULL;
        g_pca.player = NULL;
        g_pca.menu_open = 0;
        g_pca.menu_type = -1;
        g_pca.msg_open = 0;
        g_pca.msg_state = -1;
        g_pca.choice_open = 0;
        g_pca.player_free = 0;
    }
    pca_log("ACTION %s (tap %d)", pca_action_key_name(action), s_tap_count);

    /* speech control always works first */
    if (action == PCA_ACT_REPEAT || action == PCA_ACT_SILENCE || action == PCA_ACT_HELP) {
        core_action(action);
        return;
    }
    for (int i = 0; i < (int)(sizeof(s_action_chain) / sizeof(s_action_chain[0])); i++) {
        if (s_action_chain[i](action, &g_pca)) {
            return;
        }
    }
    if (core_action(action)) {
        return;
    }
    if (action == PCA_ACT_READ_CONTEXT) {
        if (s_context_text[0]) {
            pca_say(s_context_text, PCA_F_INTERRUPT | PCA_F_USER | PCA_F_NO_HISTORY);
        } else {
            pca_say("Nothing to read", PCA_F_INTERRUPT | PCA_F_USER);
        }
    }
}

static int current_mods(void) {
    SDL_Keymod m = SDL_GetModState();
    int mods = 0;
    if (m & KMOD_CTRL) mods |= M_CTRL;
    if (m & KMOD_ALT) mods |= M_ALT;
    if (m & KMOD_SHIFT) mods |= M_SHIFT;
    return mods;
}

int pc_access_handle_event(const union SDL_Event* ev) {
    const SDL_Event* e = (const SDL_Event*)ev;
    SDL_Scancode sc;
    int mods;
    int typing;

    if (!s_inited || !e || e->type != SDL_KEYDOWN || e->key.repeat) {
        return 0;
    }
    if (pc_settings_menu_capture_active()) {
        return 0;
    }
    sc = e->key.keysym.scancode;
    mods = current_mods() & ~M_SHIFT; /* Left Shift is the B button; ignore it for matching */
    typing = g_pc_typing_mode && g_pc_editor_active;

    for (int i = 0; i < NUM_KEYS; i++) {
        const PCAKeyDef* k = &s_keys[i];
        if (k->key != sc || k->mods != mods) {
            continue;
        }
        /* plain letters, Backspace and navigation keys belong to the editor while typing */
        if (typing && k->mods == 0 && !(sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12)) {
            return 0;
        }
        /* never steal a key the player bound to a game button */
        if (k->mods == 0 && key_bound_to_game(sc)) {
            return 0;
        }
        pca_dispatch_action(k->action);
        return 1;
    }
    return 0;
}

void pc_access_on_rumble(int on) {
    if (s_inited) {
        pca_on_rumble(on);
    }
}

/* ------------------------------------------------------------------------- */
/* Snapshot                                                                  */
/* ------------------------------------------------------------------------- */

static int classify_game(GAME* g) {
    if (!g) return PCA_GAME_NONE;
    if (g->exec == play_main) return PCA_GAME_PLAY;
    if (g->cleanup == first_game_cleanup) return PCA_GAME_FIRST;
    if (g->cleanup == second_game_cleanup) return PCA_GAME_SECOND;
    if (g->cleanup == trademark_cleanup) return PCA_GAME_TRADEMARK;
    if (g->cleanup == famicom_emu_cleanup) return PCA_GAME_FAMICOM;
    if (g->cleanup == prenmi_cleanup) return PCA_GAME_PRENMI;
    return PCA_GAME_OTHER;
}

static int player_index_is_free(int idx) {
    switch (idx) {
        case mPlayer_INDEX_WAIT:
        case mPlayer_INDEX_WALK:
        case mPlayer_INDEX_RUN:
        case mPlayer_INDEX_DASH:
        case mPlayer_INDEX_TURN_DASH:
        case mPlayer_INDEX_PUSH:
        case mPlayer_INDEX_PULL:
        case mPlayer_INDEX_READY_NET:
        case mPlayer_INDEX_READY_WALK_NET:
            return 1;
        default:
            return 0;
    }
}

static int fade_blocks_player(int fade) {
    switch (fade) {
        case FADE_TYPE_IN:
        case FADE_TYPE_OUT:
        case FADE_TYPE_OUT_START_EMU:
        case FADE_TYPE_OUT_RETURN_TITLE:
        case FADE_TYPE_OUT_GAME_END_TRAIN:
        case FADE_TYPE_OUT_GAME_END:
        case FADE_TYPE_OTHER_ROOM:
        case FADE_TYPE_OUT_NO_RESTART:
            return 1;
        default:
            return 0;
    }
}

static GAME* s_prev_game = NULL;
static void* s_prev_exec = NULL;
static u32 s_prev_game_frame = 0;
static int s_prev_menu_type = -1;
static int s_last_play_scene = -1;
static int s_prev_play_scene = -1;

static void build_snapshot(GAME* game, u32 frame) {
    PCAFrame* f = &g_pca;
    int prev_scene = f->scene;

    memset(f, 0, sizeof(*f));
    f->frame = frame;
    f->ticks = SDL_GetTicks();
    f->game = game;
    f->game_class = classify_game(game);
    f->scene = -1;
    f->prev_scene = s_prev_play_scene;
    f->msg_state = -1;
    f->menu_type = -1;
    f->main_index = -1;
    f->paused = g_pc_paused;
    f->nes_active = g_pc_nes_active;

    if (game != s_prev_game || (game && (void*)game->exec != s_prev_exec)) {
        f->game_changed = 1;
    }

    if (f->game_class == PCA_GAME_PLAY) {
        GAME_PLAY* play = (GAME_PLAY*)game;
        Submenu* sm = &play->submenu;
        mMsg_Window_c* w = mMsg_Get_base_window_p();

        if (play->game_frame < s_prev_game_frame) {
            f->game_changed = 1;
        }
        s_prev_game_frame = play->game_frame;

        f->play = play;
        f->scene = play->scene_id;
        if (f->game_changed || f->scene != prev_scene) {
            f->game_changed = 1;
        }
        f->title_demo = mEv_CheckTitleDemo() > mEv_TITLEDEMO_NONE;
        f->fading = fade_blocks_player(play->fb_fade_type);

        if (sm->process_status == mSM_PROCESS_PLAY && sm->overlay != NULL) {
            f->menu_open = 1;
            f->menu_type = sm->current_menu_type;
        }
        if (w) {
            f->msg_state = w->main_index;
            f->msg_open = w->main_index != 0;
            f->choice_open = w->choice_window.main_index != mChoice_MAIN_HIDE;
        }

        if (Common_Get(player_actor_exists)) {
            PLAYER_ACTOR* p = get_player_actor_withoutCheck(play);
            if (p) {
                ACTOR* a = (ACTOR*)p;
                f->player = (struct player_actor_s*)p;
                f->px = a->world.position.x;
                f->py = a->world.position.y;
                f->pz = a->world.position.z;
                f->ux = (int)(f->px / 40.0f);
                f->uz = (int)(f->pz / 40.0f);
                f->bx = f->ux >> 4;
                f->bz = f->uz >> 4;
                f->yaw = a->shape_info.rotation.y;
                f->dir4 = ((u16)(f->yaw + 0x2000)) >> 14;
                f->main_index = p->now_main_index;
            }
        }
        f->indoors = Common_Get(field_type) != mFI_FIELDTYPE2_FG;
        f->player_free = f->player != NULL && !f->menu_open && !f->msg_open && !f->fading && !f->paused &&
                         !f->title_demo && player_index_is_free(f->main_index);
    } else {
        s_prev_game_frame = 0;
    }

    f->menu_changed = f->menu_type != s_prev_menu_type;
    s_prev_menu_type = f->menu_type;
    if (f->game_changed && f->game_class == PCA_GAME_PLAY) {
        pca_log("SCENE %d (prev %d) class=%d", f->scene, s_last_play_scene, f->game_class);
    }
    if (f->game_class == PCA_GAME_PLAY && f->game_changed) {
        /* prev_scene keeps the scene we came from for this whole play instance */
        s_prev_play_scene = s_last_play_scene;
        s_last_play_scene = f->scene;
        f->prev_scene = s_prev_play_scene;
    }
    s_prev_game = game;
    s_prev_exec = game ? (void*)game->exec : NULL;
}

/* ------------------------------------------------------------------------- */
/* Lifecycle                                                                 */
/* ------------------------------------------------------------------------- */

void pc_access_parse_args(int argc, char** argv) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--access-log") == 0) {
            g_pca_log_enabled = 1;
        } else if (strcmp(argv[i], "--access-mute") == 0) {
            s_mute = 1;
        } else if (strcmp(argv[i], "--access-script") == 0 && i + 1 < argc) {
            s_script_path = argv[++i];
            g_pca_log_enabled = 1;
        }
    }
}

typedef void (*PCAInitFn)(void);
static const PCAInitFn s_inits[] = {
    pca_pcmenu_init, pca_scenes_init, pca_editor_init, pca_menu_init, pca_menu2_init, pca_dialog_init,
    pca_world_init, pca_nav_init, pca_tracker_init, pca_mech_init, pca_info_init,
};

typedef void (*PCAUpdateFn)(const PCAFrame* f);
static const PCAUpdateFn s_updates[] = {
    pca_pcmenu_update, pca_scenes_update, pca_editor_update, pca_menu_update, pca_menu2_update,
    pca_dialog_update, pca_world_update, pca_nav_update, pca_tracker_update, pca_mech_update,
    pca_info_update,
};

void pc_access_init(void) {
    if (s_inited) {
        return;
    }
    if (g_pc_settings.access_log) {
        g_pca_log_enabled = 1;
    }
    if (g_pca_log_enabled) {
        s_log = fopen("access_log.txt", "w");
    }
    memset(&g_pca, 0, sizeof(g_pca));
    g_pca.scene = -1;
    pc_access_speech_init();
    pc_access_audio_init();
    pc_access_audio_set_volume(g_pc_settings.access_cue_volume);
    for (int i = 0; i < (int)(sizeof(s_inits) / sizeof(s_inits[0])); i++) {
        s_inits[i]();
    }
    s_inited = 1;
    if (s_script_path) {
        pca_script_load(s_script_path);
    }
    pca_log("access layer initialized (speech=%d backend=%d)", g_pc_settings.access_speech,
            pc_access_speech_available());
    pca_say("Animal Crossing accessibility loaded. Press F1 for keys.", 0);
    warn_key_conflicts();
}

void pc_access_shutdown(void) {
    if (!s_inited) {
        return;
    }
    s_inited = 0;
    pc_access_audio_shutdown();
    pc_access_speech_shutdown();
    if (s_log) {
        fclose(s_log);
        s_log = NULL;
    }
}

void pc_access_frame(struct game_s* game) {
    u32 frame;

    if (!s_inited) {
        return;
    }
    frame = g_pca.frame + 1;
    build_snapshot((GAME*)game, frame);

    pca_script_update(&g_pca);
    pad_advance();
    for (int i = 0; i < (int)(sizeof(s_updates) / sizeof(s_updates[0])); i++) {
        s_updates[i](&g_pca);
    }
}
