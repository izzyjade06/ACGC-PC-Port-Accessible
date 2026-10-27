#include "pc_settings_menu.h"
#include "pc_settings.h"
#include "pc_keybindings.h"
#include "pc_menu_util.h"
#include "pc_text_draw.h"
#include "pc_hrtf.h"
#include "pc_access.h"

#include "graph.h"
#include "m_font.h"
#include "m_rcp.h"
#include "main.h" /* SCREEN_WIDTH_F */

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* --- Item IDs (stable across tabs - used by the dispatch switches) --- */
enum {
    ITEM_DISPLAY,
    ITEM_VSYNC,
    ITEM_MAX_FPS,
    ITEM_MSAA,
    ITEM_TEXTURE_FILTERING,
    ITEM_RES,
    ITEM_TEXTURES,
    ITEM_RESETTI,
    ITEM_SHOP_VISITOR,
    ITEM_BORDERLESS_ACRES,
    ITEM_NES_ASPECT,
    ITEM_MASTER_VOLUME,
    ITEM_STICK_DEADZONE,
    ITEM_CSTICK_DEADZONE,
    ITEM_BINDINGS,
    /* Access tab (screen reader layer + optional HRTF) */
    ITEM_ACC_SPEECH,
    ITEM_ACC_VERBOSITY,
    ITEM_ACC_CUE_VOLUME,
    ITEM_ACC_FACING,
    ITEM_ACC_BEACONS,
    ITEM_ACC_STEP,
    ITEM_ACC_INTERRUPT,
    ITEM_ACC_FISHING,
    ITEM_ACC_SPOILERS,
    ITEM_ACC_LOG,
    ITEM_HRTF,
    ITEM_HRTF_SPEAKERS,
    ITEM_HRTF_VOLUME,
    ITEM_HRTF_ELEVATION,
    ITEM_HRTF_INTERP,
};

/* Per-item static metadata. restart=1 appends " *" and folds into the
 * "requires restart" hint at the bottom of the page. */
typedef struct {
    const char* label;
    int         id;
    int         restart;
} Item;

static const Item tab_video_items[] = {
    { "Display",    ITEM_DISPLAY,  0 },
    { "VSync",      ITEM_VSYNC,    0 },
    { "Max FPS",    ITEM_MAX_FPS,  0 },
    { "MSAA",       ITEM_MSAA,     1 },
    { "Texture filter", ITEM_TEXTURE_FILTERING, 0 },
    { "Resolution", ITEM_RES,      0 },
    { "Textures",   ITEM_TEXTURES, 1 },
};

static const Item tab_gameplay_items[] = {
    { "Resetti",          ITEM_RESETTI,          0 },
    { "Shop upgrade",     ITEM_SHOP_VISITOR,     0 },
    { "Borderless acres", ITEM_BORDERLESS_ACRES, 0 },
    { "NES aspect",       ITEM_NES_ASPECT,       0 },
};

static const Item tab_audio_items[] = {
    { "Master volume", ITEM_MASTER_VOLUME, 0 },
};

static const Item tab_controls_items[] = {
    { "Stick deadzone",   ITEM_STICK_DEADZONE,  0 },
    { "C-stick deadzone", ITEM_CSTICK_DEADZONE, 0 },
    { "Keybindings",      ITEM_BINDINGS,        0 },
};

/* Labels must stay inside the game-font glyph set (see glyph_ok). */
static const Item tab_access_items[] = {
    { "Speech",           ITEM_ACC_SPEECH,     0 },
    { "Verbosity",        ITEM_ACC_VERBOSITY,  0 },
    { "Cue volume",       ITEM_ACC_CUE_VOLUME, 0 },
    { "Facing tile",      ITEM_ACC_FACING,     0 },
    { "Radar",            ITEM_ACC_BEACONS,    0 },
    { "Step movement",    ITEM_ACC_STEP,       0 },
    { "Dialog interrupt", ITEM_ACC_INTERRUPT,  0 },
    { "Fishing assist",   ITEM_ACC_FISHING,    0 },
    { "Spoilers",         ITEM_ACC_SPOILERS,   0 },
    { "Speech log",       ITEM_ACC_LOG,        1 },
    { "3D audio",         ITEM_HRTF,           0 },
    { "Virtual speakers", ITEM_HRTF_SPEAKERS,  0 },
    { "3D volume",        ITEM_HRTF_VOLUME,    0 },
    { "3D elevation",     ITEM_HRTF_ELEVATION, 0 },
    { "3D smoothing",     ITEM_HRTF_INTERP,    0 },
};

typedef struct {
    const char* name;
    const Item* items;
    int         count;
} Tab;

#define TAB_ITEMS(a) (a), (int)(sizeof(a) / sizeof((a)[0]))
static const Tab s_tabs[] = {
    { "Video",    TAB_ITEMS(tab_video_items) },
    { "Audio",    TAB_ITEMS(tab_audio_items) },
    { "Controls", TAB_ITEMS(tab_controls_items) },
    { "Gameplay", TAB_ITEMS(tab_gameplay_items) },
    { "Access",   TAB_ITEMS(tab_access_items) },
};
#define TAB_COUNT ((int)(sizeof(s_tabs) / sizeof(s_tabs[0])))

/* Item rows drawn at once; longer tabs (Access) scroll. */
#define ITEMS_VISIBLE 7

/* --- Sub-pages --- */
typedef enum {
    SUB_SETTINGS = 0,
    SUB_CONFIRM_RES = 1,
    SUB_CONFIRM_BACK = 2,
    SUB_BINDINGS = 3,
} SubPage;

static int     s_active = 0;
static SubPage s_sub    = SUB_SETTINGS;
static int     s_tab    = 0;
static int     s_sel    = -1; /* start on the tab row */
static int     s_item_scroll = 0; /* first item row drawn (tabs longer than ITEMS_VISIBLE) */

/* Pending edits - only committed to g_pc_settings on Apply. */
static PCSettings s_pending;
static int        s_pending_dirty = 0;

/* Live settings as last seen, to pick up hotkey changes (F5..F12) made
 * while the menu is open (accessibility fields only). */
static PCSettings s_live_seen;

/* The 3D audio row edits the real HRTF state, not the saved preference:
 * g_pc_settings.hrtf stays 1 when Steam Audio failed to load at startup
 * (so a missing phonon.dll doesn't rewrite settings.ini), and the row then
 * reads Unavailable instead of On. */
enum { HRTF_ROW_OFF = 0, HRTF_ROW_ON = 1, HRTF_ROW_UNAVAILABLE = 2 };
static int s_hrtf_row = HRTF_ROW_OFF;      /* pending row value */
static int s_hrtf_row_seen = HRTF_ROW_OFF; /* live state as last seen */

/* Real state: on, off, or wanted on (saved preference) but not loaded. */
static int hrtf_live_row(void) {
    if (pc_hrtf_active()) return HRTF_ROW_ON;
    if (g_pc_settings.hrtf && !pc_hrtf_available()) return HRTF_ROW_UNAVAILABLE;
    return HRTF_ROW_OFF;
}

static int hrtf_row_changed(void) {
    return s_hrtf_row != hrtf_live_row();
}

/* One-shot result text for the accessibility layer (pc_settings_menu_pop_notice). */
static char s_notice[256];
static char s_notice_out[256];

static void set_notice(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void set_notice(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_notice, sizeof(s_notice), fmt, ap);
    va_end(ap);
}

/* Resolution-change confirmation state. */
#define RES_CONFIRM_MS 15000u
static int    s_res_old_w = 0;
static int    s_res_old_h = 0;
static Uint32 s_res_deadline = 0;
static int    s_res_sel = 1;

/* Back-confirm state (Discard vs Keep editing when Back hit while dirty). */
static int    s_back_sel = 0; /* 0 = Keep editing (safe default), 1 = Discard */

/* --- Bindings editor (SUB_BINDINGS) state --- */
typedef struct {
    const char* label;
    int kb_off;            /* offset into PCKeybindings */
    int pad_off;           /* offset into PCPadBindings, -1 = not pad-bindable */
    const char* pad_fixed; /* pad column text when pad_off < 0 */
} BindRow;

#define BROW(lbl, kf, pf)      { lbl, offsetof(PCKeybindings, kf), offsetof(PCPadBindings, pf), NULL }
#define BROW_K(lbl, kf, fixed) { lbl, offsetof(PCKeybindings, kf), -1, fixed }

static const BindRow s_bind_rows[] = {
    BROW("A",     a,     a),
    BROW("B",     b,     b),
    BROW("X",     x,     x),
    BROW("Y",     y,     y),
    BROW("Start", start, start),
    BROW("Z",     z,     z),
    BROW("L",     l,     l),
    BROW("R",     r,     r),
    BROW_K("Stick Up",    stick_up,    "L-Stick"),
    BROW_K("Stick Down",  stick_down,  "L-Stick"),
    BROW_K("Stick Left",  stick_left,  "L-Stick"),
    BROW_K("Stick Right", stick_right, "L-Stick"),
    BROW_K("C-Stick Up",    cstick_up,    "R-Stick"),
    BROW_K("C-Stick Down",  cstick_down,  "R-Stick"),
    BROW_K("C-Stick Left",  cstick_left,  "R-Stick"),
    BROW_K("C-Stick Right", cstick_right, "R-Stick"),
    BROW("D-Pad Up",    dpad_up,    dpad_up),
    BROW("D-Pad Down",  dpad_down,  dpad_down),
    BROW("D-Pad Left",  dpad_left,  dpad_left),
    BROW("D-Pad Right", dpad_right, dpad_right),
};
#define BIND_ROW_COUNT    ((int)(sizeof(s_bind_rows) / sizeof(s_bind_rows[0])))
#define BIND_VISIBLE      9
#define BIND_IDX_DEFAULTS BIND_ROW_COUNT
#define BIND_IDX_BACK     (BIND_ROW_COUNT + 1)

static int s_bind_sel = 0;
static int s_bind_col = 0;      /* 0 = keyboard, 1 = gamepad */
static int s_bind_scroll = 0;
static int s_capture = 0;       /* waiting for the next key/button press */
static int s_capture_grace = 0; /* frames pad-driven hosts stay blocked after capture */

static PCInputCode* bind_kb_slot(int row) {
    return (PCInputCode*)((char*)&g_pc_keybindings + s_bind_rows[row].kb_off);
}

static PCPadCode* bind_pad_slot(int row) {
    if (s_bind_rows[row].pad_off < 0) return NULL;
    return (PCPadCode*)((char*)&g_pc_padbindings + s_bind_rows[row].pad_off);
}

/* Rebinding swaps with whichever action already used the code, so no
 * action ends up silently double-bound. Returns the swapped row or -1. */
static int bind_assign_kb(int row, PCInputCode code) {
    PCInputCode* dst = bind_kb_slot(row);
    int swapped = -1;
    for (int i = 0; i < BIND_ROW_COUNT; i++) {
        if (i == row) continue;
        PCInputCode* other = bind_kb_slot(i);
        if (*other == code) { *other = *dst; swapped = i; break; }
    }
    *dst = code;
    return swapped;
}

static int bind_assign_pad(int row, PCPadCode code) {
    PCPadCode* dst = bind_pad_slot(row);
    int swapped = -1;
    if (!dst) return -1;
    if (code >= 0) {
        for (int i = 0; i < BIND_ROW_COUNT; i++) {
            if (i == row) continue;
            PCPadCode* other = bind_pad_slot(i);
            if (other && *other == code) { *other = *dst; swapped = i; break; }
        }
    }
    *dst = code;
    return swapped;
}

/* Spoken names for binding cells (the drawn names are terse). */
static const char* speak_kb_name(PCInputCode code) {
    const char* name = pc_input_code_name(code);
    if (!name || !name[0]) return "nothing";
    return strcmp(name, "Return") == 0 ? "Enter" : name; /* SDL's name for Enter */
}

static const char* speak_pad_name(PCPadCode code) {
    if (code < 0) return "nothing";
    if (code & PC_PAD_AXIS_BIT) {
        switch (code & 0xFF) {
            case SDL_CONTROLLER_AXIS_TRIGGERLEFT:  return "left trigger";
            case SDL_CONTROLLER_AXIS_TRIGGERRIGHT: return "right trigger";
        }
        return "axis";
    }
    switch (code) {
        case SDL_CONTROLLER_BUTTON_A:             return "A button";
        case SDL_CONTROLLER_BUTTON_B:             return "B button";
        case SDL_CONTROLLER_BUTTON_X:             return "X button";
        case SDL_CONTROLLER_BUTTON_Y:             return "Y button";
        case SDL_CONTROLLER_BUTTON_LEFTSTICK:     return "left stick click";
        case SDL_CONTROLLER_BUTTON_RIGHTSTICK:    return "right stick click";
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:  return "left bumper";
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return "right bumper";
        case SDL_CONTROLLER_BUTTON_DPAD_UP:       return "D-pad up";
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN:     return "D-pad down";
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT:     return "D-pad left";
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:    return "D-pad right";
    }
    return pc_pad_code_name(code);
}

/* Spoken binding of a row in the given column (0 keyboard, 1 gamepad). */
static const char* bind_speak_cell(int row, int col) {
    if (col == 1) {
        PCPadCode* slot = bind_pad_slot(row);
        if (!slot) return s_bind_rows[row].pad_fixed ? s_bind_rows[row].pad_fixed : "fixed";
        return speak_pad_name(*slot);
    }
    return speak_kb_name(*bind_kb_slot(row));
}

/* Notice for a finished keybinding capture (spoken by the access layer). */
static void bind_notice(int row, int swapped) {
    if (swapped >= 0) {
        set_notice("%s set to %s. %s now uses %s", s_bind_rows[row].label, bind_speak_cell(row, s_bind_col),
                   s_bind_rows[swapped].label, bind_speak_cell(swapped, s_bind_col));
    } else {
        set_notice("%s set to %s", s_bind_rows[row].label, bind_speak_cell(row, s_bind_col));
    }
}

static void bind_enter_page(void) {
    s_sub = SUB_BINDINGS;
    s_bind_sel = 0;
    s_bind_col = 0;
    s_bind_scroll = 0;
    s_capture = 0;
}

static void bind_fix_scroll_and_col(void) {
    if (s_bind_sel < BIND_ROW_COUNT) {
        if (s_bind_sel < s_bind_scroll) s_bind_scroll = s_bind_sel;
        if (s_bind_sel >= s_bind_scroll + BIND_VISIBLE)
            s_bind_scroll = s_bind_sel - BIND_VISIBLE + 1;
        if (s_bind_col == 1 && s_bind_rows[s_bind_sel].pad_off < 0) s_bind_col = 0;
    }
}

static void capture_finish(int changed) {
    s_capture = 0;
    s_capture_grace = 15;
    if (changed) pc_keybindings_save();
}

/* The game font atlas only covers a subset of ASCII (see CHAR_* in
 * m_font.h): '*' is a tilde, '+' a heart, '/' a music note, ';' a droplet,
 * '\\' an annoyed face, '[' ']' '^' accented letters, etc. Replace
 * unsupported bytes so cells stay readable. */
static int glyph_ok(unsigned char c) {
    if (c >= '0' && c <= '9') return 1;
    if (c >= '@' && c <= 'Z') return 1;
    if (c >= 'a' && c <= 'z') return 1;
    switch (c) {
        case ' ': case '!': case '"': case '%': case '&': case '\'':
        case '(': case ')': case ',': case '-': case '.': case ':':
        case '<': case '=': case '>': case '?': case '_':
            return 1;
    }
    return 0;
}

static void sanitize_glyphs(char* s) {
    for (; *s; s++) {
        if (!glyph_ok((unsigned char)*s)) *s = '?';
    }
}

/* Startup snapshot + restart-required flag. Some settings (MSAA, texture
 * pack preload mode) only take effect on process restart. More might appear.*/
static PCSettings s_startup;
static int        s_startup_captured = 0;
static int        s_pending_restart = 0;

/* --- Dirty + helpers --- */

/* Video / gameplay / audio / input fields (everything pc_settings_apply uses). */
static int core_settings_differ(const PCSettings* a, const PCSettings* b) {
    return (a->fullscreen       != b->fullscreen) ||
           (a->vsync            != b->vsync) ||
           (a->max_fps          != b->max_fps) ||
           (a->msaa             != b->msaa) ||
           (a->texture_filtering != b->texture_filtering) ||
           (a->window_width     != b->window_width) ||
           (a->window_height    != b->window_height) ||
           (a->preload_textures != b->preload_textures) ||
           (a->disable_resetti  != b->disable_resetti) ||
           (a->disable_shop_visitor_req != b->disable_shop_visitor_req) ||
           (a->borderless_acres != b->borderless_acres) ||
           (a->nes_aspect       != b->nes_aspect) ||
           (a->master_volume    != b->master_volume) ||
           (a->stick_deadzone   != b->stick_deadzone) ||
           (a->cstick_deadzone  != b->cstick_deadzone);
}

/* Accessibility fields (Access tab). X-macro so sync/compare stay in step.
 * hrtf (3D audio on/off) is not here: the row edits s_hrtf_row. */
#define ACCESS_FIELDS(X) \
    X(access_speech) X(access_cue_volume) X(access_facing_read) X(access_beacons) \
    X(access_step_mode) X(access_verbosity) X(access_interrupt_dialog) X(access_fishing_assist) \
    X(access_spoilers) X(access_log) X(hrtf_virtual_speakers) X(hrtf_volume) \
    X(hrtf_elevation) X(hrtf_interpolation)

static int access_settings_differ(const PCSettings* a, const PCSettings* b) {
#define CMP_FIELD(f) if (a->f != b->f) return 1;
    ACCESS_FIELDS(CMP_FIELD)
#undef CMP_FIELD
    return 0;
}

static void recompute_dirty(void) {
    s_pending_dirty = core_settings_differ(&s_pending, &g_pc_settings) ||
                      access_settings_differ(&s_pending, &g_pc_settings) ||
                      hrtf_row_changed();
}

static void snapshot(void) {
    s_pending = g_pc_settings;
    s_live_seen = g_pc_settings;
    s_hrtf_row = s_hrtf_row_seen = hrtf_live_row();
    s_pending_dirty = 0;
}

/* Hotkeys (F5 facing, F8 3D audio, F10/F11 cue volume, ...) change the live
 * settings directly. Carry those into the pending copy so Apply does not
 * silently undo them. */
static void sync_external_changes(void) {
    int changed = 0;
    int live_row = hrtf_live_row();
#define SYNC_FIELD(f) \
    if (g_pc_settings.f != s_live_seen.f) { s_pending.f = g_pc_settings.f; changed = 1; }
    ACCESS_FIELDS(SYNC_FIELD)
#undef SYNC_FIELD
    /* the saved 3D audio preference is only changed by Apply (or F8) */
    s_pending.hrtf = g_pc_settings.hrtf;
    if (live_row != s_hrtf_row_seen) {
        s_hrtf_row = live_row;
        s_hrtf_row_seen = live_row;
        changed = 1;
    }
    s_live_seen = g_pc_settings;
    if (changed) recompute_dirty();
}

/* Per-item dispatch: cycle, format, changed. Add cases here when a
 * new setting row is added to any tab. */

static void item_cycle(int id, int dir) {
    switch (id) {
        case ITEM_DISPLAY: {
            int v = s_pending.fullscreen + (dir > 0 ? 1 : 2);
            s_pending.fullscreen = v % 3;
        } break;
        case ITEM_VSYNC:
            s_pending.vsync = !s_pending.vsync;
            break;
        case ITEM_MAX_FPS: {
            static const int steps[] = { 0, 60, 120, 180, 240, 300, 360 };
            int idx = 0;
            int count = sizeof(steps) / sizeof(steps[0]);
            for (int i = 0; i < count; i++) if (s_pending.max_fps == steps[i]) { idx = i; break; }
            idx = (idx + (dir > 0 ? 1 : count - 1)) % count;
            s_pending.max_fps = steps[idx];
        } break;
        case ITEM_MSAA: {
            static const int steps[] = { 0, 2, 4, 8 };
            int idx = 0;
            for (int i = 0; i < 4; i++) if (s_pending.msaa == steps[i]) { idx = i; break; }
            idx = (idx + (dir > 0 ? 1 : 3)) % 4;
            s_pending.msaa = steps[idx];
        } break;
        case ITEM_TEXTURE_FILTERING:
            s_pending.texture_filtering = !s_pending.texture_filtering;
            break;
        case ITEM_RES:
            pc_settings_cycle_resolution(&s_pending.window_width, &s_pending.window_height, dir);
            break;
        case ITEM_TEXTURES: {
            int v = s_pending.preload_textures + (dir > 0 ? 1 : -1);
            if (v < 0) v = 2;
            if (v > 2) v = 0;
            s_pending.preload_textures = v;
        } break;
        case ITEM_RESETTI:
            s_pending.disable_resetti = !s_pending.disable_resetti;
            break;
        case ITEM_SHOP_VISITOR:
            s_pending.disable_shop_visitor_req = !s_pending.disable_shop_visitor_req;
            break;
        case ITEM_BORDERLESS_ACRES:
            s_pending.borderless_acres = !s_pending.borderless_acres;
            break;
        case ITEM_NES_ASPECT:
            s_pending.nes_aspect = !s_pending.nes_aspect;
            break;
        case ITEM_MASTER_VOLUME: {
            int v = s_pending.master_volume + (dir > 0 ? 10 : -10);
            if (v < 0)   v = 0;
            if (v > 100) v = 100;
            s_pending.master_volume = v;
        } break;
        case ITEM_STICK_DEADZONE: {
            int v = s_pending.stick_deadzone + (dir > 0 ? 2 : -2);
            if (v < 0)  v = 0;
            if (v > 40) v = 40;
            s_pending.stick_deadzone = v;
        } break;
        case ITEM_CSTICK_DEADZONE: {
            int v = s_pending.cstick_deadzone + (dir > 0 ? 2 : -2);
            if (v < 0)  v = 0;
            if (v > 40) v = 40;
            s_pending.cstick_deadzone = v;
        } break;
        case ITEM_BINDINGS:
            /* opened via confirm, left/right does nothing */
            break;
        case ITEM_ACC_SPEECH:    s_pending.access_speech = !s_pending.access_speech; break;
        case ITEM_ACC_FACING:    s_pending.access_facing_read = !s_pending.access_facing_read; break;
        case ITEM_ACC_BEACONS:   s_pending.access_beacons = !s_pending.access_beacons; break;
        case ITEM_ACC_STEP:      s_pending.access_step_mode = !s_pending.access_step_mode; break;
        case ITEM_ACC_INTERRUPT: s_pending.access_interrupt_dialog = !s_pending.access_interrupt_dialog; break;
        case ITEM_ACC_SPOILERS:  s_pending.access_spoilers = !s_pending.access_spoilers; break;
        case ITEM_ACC_LOG:       s_pending.access_log = !s_pending.access_log; break;
        case ITEM_HRTF:
            if (hrtf_live_row() == HRTF_ROW_UNAVAILABLE) {
                /* Unavailable -> On (retry) -> Off (stop trying at startup) -> Unavailable */
                s_hrtf_row = (s_hrtf_row + (dir > 0 ? 2 : 1)) % 3;
            } else {
                s_hrtf_row = (s_hrtf_row == HRTF_ROW_ON) ? HRTF_ROW_OFF : HRTF_ROW_ON;
            }
            break;
        case ITEM_HRTF_SPEAKERS: s_pending.hrtf_virtual_speakers = !s_pending.hrtf_virtual_speakers; break;
        case ITEM_HRTF_INTERP:   s_pending.hrtf_interpolation = !s_pending.hrtf_interpolation; break;
        case ITEM_ACC_VERBOSITY:
            s_pending.access_verbosity = (s_pending.access_verbosity + (dir > 0 ? 1 : 2)) % 3;
            break;
        case ITEM_ACC_FISHING:
            s_pending.access_fishing_assist = (s_pending.access_fishing_assist + (dir > 0 ? 1 : 2)) % 3;
            break;
        case ITEM_ACC_CUE_VOLUME: {
            int v = s_pending.access_cue_volume + (dir > 0 ? 10 : -10);
            if (v < 0)   v = 0;
            if (v > 100) v = 100;
            s_pending.access_cue_volume = v;
        } break;
        case ITEM_HRTF_VOLUME: {
            int v = s_pending.hrtf_volume + (dir > 0 ? 10 : -10);
            if (v < 0)   v = 0;
            if (v > 200) v = 200;
            s_pending.hrtf_volume = v;
        } break;
        case ITEM_HRTF_ELEVATION: {
            int v = s_pending.hrtf_elevation + (dir > 0 ? 10 : -10);
            if (v < 0)   v = 0;
            if (v > 100) v = 100;
            s_pending.hrtf_elevation = v;
        } break;
    }
    recompute_dirty();
}

static void item_format(int id, char* buf, size_t n) {
    switch (id) {
        case ITEM_DISPLAY:
            snprintf(buf, n, "%s",
                s_pending.fullscreen == 0 ? "< Windowed >" :
                s_pending.fullscreen == 1 ? "< Fullscreen >" :
                                            "< Borderless >");
            break;
        case ITEM_VSYNC:
            snprintf(buf, n, "%s", s_pending.vsync ? "< On >" : "< Off >");
            break;
        case ITEM_MAX_FPS:
            if (s_pending.max_fps > 0) snprintf(buf, n, "< %d >", s_pending.max_fps);
            else                       snprintf(buf, n, "< Uncapped >");
            break;
        case ITEM_MSAA:
            if (s_pending.msaa > 0) snprintf(buf, n, "< %dx >", s_pending.msaa);
            else                    snprintf(buf, n, "< Off >");
            break;
        case ITEM_TEXTURE_FILTERING:
            snprintf(buf, n, "%s", s_pending.texture_filtering ? "< On >" : "< Off >");
            break;
        case ITEM_RES:
            snprintf(buf, n, "< %dx%d >", s_pending.window_width, s_pending.window_height);
            break;
        case ITEM_TEXTURES:
            snprintf(buf, n, "%s",
                s_pending.preload_textures == 0 ? "< On Demand >" :
                s_pending.preload_textures == 1 ? "< Preload >"   :
                                                  "< Preload&Cache >");
            break;
        case ITEM_RESETTI:
            /* disable_resetti flips the polarity - show the user-facing side. */
            snprintf(buf, n, "%s", s_pending.disable_resetti ? "< Disabled >" : "< Enabled >");
            break;
        case ITEM_SHOP_VISITOR:
            /* disable_shop_visitor_req flips the polarity - show the user-facing side. */
            snprintf(buf, n, "%s", s_pending.disable_shop_visitor_req ? "< Singleplayer >" : "< Multiplayer >");
            break;
        case ITEM_BORDERLESS_ACRES:
            snprintf(buf, n, "%s", s_pending.borderless_acres ? "< On >" : "< Off >");
            break;
        case ITEM_NES_ASPECT:
            snprintf(buf, n, "%s", s_pending.nes_aspect ? "< 4:3 >" : "< Stretch >");
            break;
        case ITEM_MASTER_VOLUME:
            snprintf(buf, n, "< %d%% >", s_pending.master_volume);
            break;
        case ITEM_STICK_DEADZONE:
            snprintf(buf, n, "< %d%% >", s_pending.stick_deadzone);
            break;
        case ITEM_CSTICK_DEADZONE:
            snprintf(buf, n, "< %d%% >", s_pending.cstick_deadzone);
            break;
        case ITEM_BINDINGS:
            snprintf(buf, n, "Edit...");
            break;
        case ITEM_ACC_SPEECH:
            snprintf(buf, n, "%s", s_pending.access_speech ? "< On >" : "< Off >");
            break;
        case ITEM_ACC_VERBOSITY:
            snprintf(buf, n, "%s",
                s_pending.access_verbosity == 0 ? "< Terse >" :
                s_pending.access_verbosity == 1 ? "< Normal >" :
                                                  "< Verbose >");
            break;
        case ITEM_ACC_CUE_VOLUME:
            snprintf(buf, n, "< %d%% >", s_pending.access_cue_volume);
            break;
        case ITEM_ACC_FACING:
            snprintf(buf, n, "%s", s_pending.access_facing_read ? "< On >" : "< Off >");
            break;
        case ITEM_ACC_BEACONS:
            snprintf(buf, n, "%s", s_pending.access_beacons ? "< On >" : "< Off >");
            break;
        case ITEM_ACC_STEP:
            snprintf(buf, n, "%s", s_pending.access_step_mode ? "< On >" : "< Off >");
            break;
        case ITEM_ACC_INTERRUPT:
            snprintf(buf, n, "%s", s_pending.access_interrupt_dialog ? "< On >" : "< Off >");
            break;
        case ITEM_ACC_FISHING:
            snprintf(buf, n, "%s",
                s_pending.access_fishing_assist == 0 ? "< Cue only >" :
                s_pending.access_fishing_assist == 1 ? "< Longer bite >" :
                                                       "< Auto-hook >");
            break;
        case ITEM_ACC_SPOILERS:
            snprintf(buf, n, "%s", s_pending.access_spoilers ? "< On >" : "< Off >");
            break;
        case ITEM_ACC_LOG:
            snprintf(buf, n, "%s", s_pending.access_log ? "< On >" : "< Off >");
            break;
        case ITEM_HRTF:
            snprintf(buf, n, "%s",
                s_hrtf_row == HRTF_ROW_ON          ? "< On >" :
                s_hrtf_row == HRTF_ROW_UNAVAILABLE ? "< Unavailable >" :
                                                     "< Off >");
            break;
        case ITEM_HRTF_SPEAKERS:
            snprintf(buf, n, "%s", s_pending.hrtf_virtual_speakers ? "< On >" : "< Off >");
            break;
        case ITEM_HRTF_VOLUME:
            snprintf(buf, n, "< %d%% >", s_pending.hrtf_volume);
            break;
        case ITEM_HRTF_ELEVATION:
            snprintf(buf, n, "< %d%% >", s_pending.hrtf_elevation);
            break;
        case ITEM_HRTF_INTERP:
            snprintf(buf, n, "%s", s_pending.hrtf_interpolation ? "< Smooth >" : "< Nearest >");
            break;
        default:
            buf[0] = '\0';
            break;
    }
}

static int item_changed(int id) {
    switch (id) {
        case ITEM_DISPLAY:    return s_pending.fullscreen       != g_pc_settings.fullscreen;
        case ITEM_VSYNC:      return s_pending.vsync            != g_pc_settings.vsync;
        case ITEM_MAX_FPS:    return s_pending.max_fps          != g_pc_settings.max_fps;
        case ITEM_MSAA:       return s_pending.msaa             != g_pc_settings.msaa;
        case ITEM_TEXTURE_FILTERING:
            return s_pending.texture_filtering != g_pc_settings.texture_filtering;
        case ITEM_RES:        return (s_pending.window_width  != g_pc_settings.window_width) ||
                                     (s_pending.window_height != g_pc_settings.window_height);
        case ITEM_TEXTURES:   return s_pending.preload_textures != g_pc_settings.preload_textures;
        case ITEM_RESETTI:    return s_pending.disable_resetti  != g_pc_settings.disable_resetti;
        case ITEM_SHOP_VISITOR: return s_pending.disable_shop_visitor_req != g_pc_settings.disable_shop_visitor_req;
        case ITEM_BORDERLESS_ACRES: return s_pending.borderless_acres != g_pc_settings.borderless_acres;
        case ITEM_NES_ASPECT:    return s_pending.nes_aspect    != g_pc_settings.nes_aspect;
        case ITEM_MASTER_VOLUME: return s_pending.master_volume != g_pc_settings.master_volume;
        case ITEM_STICK_DEADZONE:  return s_pending.stick_deadzone  != g_pc_settings.stick_deadzone;
        case ITEM_CSTICK_DEADZONE: return s_pending.cstick_deadzone != g_pc_settings.cstick_deadzone;
        case ITEM_BINDINGS:      return 0; /* bindings save themselves */
        case ITEM_ACC_SPEECH:     return s_pending.access_speech != g_pc_settings.access_speech;
        case ITEM_ACC_VERBOSITY:  return s_pending.access_verbosity != g_pc_settings.access_verbosity;
        case ITEM_ACC_CUE_VOLUME: return s_pending.access_cue_volume != g_pc_settings.access_cue_volume;
        case ITEM_ACC_FACING:     return s_pending.access_facing_read != g_pc_settings.access_facing_read;
        case ITEM_ACC_BEACONS:    return s_pending.access_beacons != g_pc_settings.access_beacons;
        case ITEM_ACC_STEP:       return s_pending.access_step_mode != g_pc_settings.access_step_mode;
        case ITEM_ACC_INTERRUPT:  return s_pending.access_interrupt_dialog != g_pc_settings.access_interrupt_dialog;
        case ITEM_ACC_FISHING:    return s_pending.access_fishing_assist != g_pc_settings.access_fishing_assist;
        case ITEM_ACC_SPOILERS:   return s_pending.access_spoilers != g_pc_settings.access_spoilers;
        case ITEM_ACC_LOG:        return s_pending.access_log != g_pc_settings.access_log;
        case ITEM_HRTF:           return hrtf_row_changed();
        case ITEM_HRTF_SPEAKERS:  return s_pending.hrtf_virtual_speakers != g_pc_settings.hrtf_virtual_speakers;
        case ITEM_HRTF_VOLUME:    return s_pending.hrtf_volume != g_pc_settings.hrtf_volume;
        case ITEM_HRTF_ELEVATION: return s_pending.hrtf_elevation != g_pc_settings.hrtf_elevation;
        case ITEM_HRTF_INTERP:    return s_pending.hrtf_interpolation != g_pc_settings.hrtf_interpolation;
    }
    return 0;
}

/* For items flagged restart=1. Does the live g_pc_settings value differ
 * from what the process booted with? Used after Apply to decide whether
 * the "restart required" banner should show. */
static int item_differs_from_startup(int id) {
    switch (id) {
        case ITEM_MSAA:     return g_pc_settings.msaa             != s_startup.msaa;
        case ITEM_TEXTURES: return g_pc_settings.preload_textures != s_startup.preload_textures;
        case ITEM_ACC_LOG:  return g_pc_settings.access_log       != s_startup.access_log;
    }
    return 0;
}

static void recompute_restart_needed(void) {
    s_pending_restart = 0;
    for (int t = 0; t < TAB_COUNT; t++) {
        const Tab* tab = &s_tabs[t];
        for (int i = 0; i < tab->count; i++) {
            if (tab->items[i].restart && item_differs_from_startup(tab->items[i].id)) {
                s_pending_restart = 1;
                return;
            }
        }
    }
}

/* --- Nav helpers --- */

static int cur_item_count(void) { return s_tabs[s_tab].count; }
static int idx_apply(void)      { return cur_item_count(); }
static int idx_back(void)       { return cur_item_count() + 1; }

/* Keep the selected item inside the drawn window of long tabs. */
static void fix_item_scroll(void) {
    int count = cur_item_count();
    if (count <= ITEMS_VISIBLE || s_sel < 0) {
        s_item_scroll = 0; /* short tab, or cursor on the tab row: show the top */
        return;
    }
    if (s_sel < count) {
        if (s_sel < s_item_scroll) s_item_scroll = s_sel;
        if (s_sel >= s_item_scroll + ITEMS_VISIBLE) s_item_scroll = s_sel - ITEMS_VISIBLE + 1;
    } else {
        s_item_scroll = count - ITEMS_VISIBLE; /* Apply/Back: show the last items */
    }
}

/* --- Apply / res-confirm finalisers --- */

static void res_confirm_keep(void) {
    pc_settings_save();
    printf("[SETTINGS] resolution kept: %dx%d\n",
           g_pc_settings.window_width, g_pc_settings.window_height);
}

static void res_confirm_revert(void) {
    g_pc_settings.window_width  = s_res_old_w;
    g_pc_settings.window_height = s_res_old_h;
    s_pending.window_width      = s_res_old_w;
    s_pending.window_height     = s_res_old_h;
    pc_settings_apply();
    pc_settings_save();
    recompute_dirty();
    printf("[SETTINGS] resolution reverted to %dx%d\n", s_res_old_w, s_res_old_h);
}

static void res_confirm_finish(void) {
    if (s_res_sel == 0) {
        res_confirm_keep();
        set_notice("Resolution kept: %d by %d", g_pc_settings.window_width, g_pc_settings.window_height);
    } else {
        res_confirm_revert();
        set_notice("Resolution reverted to %d by %d", s_res_old_w, s_res_old_h);
    }
    s_res_deadline = 0;
    s_sub = SUB_SETTINGS;
}

static void apply_pending(void) {
    char hrtf_msg[200];

    hrtf_msg[0] = '\0';
    /* a hotkey (F8, F5, ...) handled earlier this frame, before the tick */
    sync_external_changes();
    if (!s_pending_dirty) {
        set_notice("No changes to apply");
        return;
    }

    int res_changed = (s_pending.window_width  != g_pc_settings.window_width) ||
                      (s_pending.window_height != g_pc_settings.window_height);
    int core_changed = core_settings_differ(&s_pending, &g_pc_settings);
    int other_changed = core_changed || access_settings_differ(&s_pending, &g_pc_settings);
    int cue_changed = s_pending.access_cue_volume != g_pc_settings.access_cue_volume;
    if (res_changed) {
        s_res_old_w = g_pc_settings.window_width;
        s_res_old_h = g_pc_settings.window_height;
    }

    /* Optional HRTF: phonon.dll loads only when enabled; keep stereo if it
     * fails. On also retries after a failed load at startup. */
    if (hrtf_row_changed()) {
        if (s_hrtf_row == HRTF_ROW_ON) {
            if (pc_hrtf_set_enabled(1)) {
                s_pending.hrtf = 1;
                snprintf(hrtf_msg, sizeof(hrtf_msg), "3D audio on.");
            } else {
                /* like F8: a failed load leaves the saved preference as it
                 * was (hrtf=1 after a startup failure keeps retrying at start
                 * and the row reads Unavailable; hrtf=0 stays Off) */
                const char* why = pc_hrtf_status_text();
                snprintf(hrtf_msg, sizeof(hrtf_msg), "3D audio unavailable: %s.",
                         (why && why[0]) ? why : "Steam Audio did not load");
            }
        } else if (s_hrtf_row == HRTF_ROW_OFF) {
            /* Off, also from Unavailable: stop loading Steam Audio at startup */
            pc_hrtf_set_enabled(0);
            s_pending.hrtf = 0;
            snprintf(hrtf_msg, sizeof(hrtf_msg), "3D audio off.");
        }
        /* Unavailable is never a request (the sync above re-reads the row) */
    }

    g_pc_settings = s_pending;
    s_live_seen = g_pc_settings;
    s_hrtf_row = s_hrtf_row_seen = hrtf_live_row();
    /* pc_settings_apply re-applies the window mode, which recentres the
     * window; skip it when only accessibility settings changed. */
    if (core_changed) pc_settings_apply();
    if (cue_changed) pc_access_audio_set_volume(g_pc_settings.access_cue_volume);
    s_pending_dirty = 0;
    recompute_restart_needed();

    if (res_changed) {
        s_sub = SUB_CONFIRM_RES;
        s_res_sel = 1;
        s_res_deadline = SDL_GetTicks() + RES_CONFIRM_MS;
        set_notice("Settings applied.%s%s", hrtf_msg[0] ? " " : "", hrtf_msg);
        printf("[SETTINGS] resolution changed, awaiting confirmation (15s)\n");
    } else {
        const char* restart = s_pending_restart ? " Restart the game to apply all changes." : "";
        pc_settings_save();
        if (other_changed || !hrtf_msg[0]) {
            set_notice("Settings applied.%s%s%s", hrtf_msg[0] ? " " : "", hrtf_msg, restart);
        } else {
            /* only 3D audio changed: its result is the whole answer */
            set_notice("%s%s", hrtf_msg, restart);
        }
        printf("[SETTINGS] applied\n");
    }
}

/* =========================================================================
 * Public API
 * ========================================================================= */

void pc_settings_menu_enter(void) {
    /* First-time entry captures what the process actually booted with.
     * Anything that changes from here and can't live-apply gets flagged
     * as "restart required". */
    if (!s_startup_captured) {
        s_startup = g_pc_settings;
        s_startup_captured = 1;
    }
    snapshot();
    s_tab = 0;
    s_sel = -1;           /* start cursor on the tab row */
    s_item_scroll = 0;
    s_notice[0] = '\0';
    s_sub = SUB_SETTINGS;
    s_res_deadline = 0;
    s_capture = 0;
    s_capture_grace = 0;
    s_active = 1;
}

int pc_settings_menu_active(void) {
    return s_active;
}

/* --- Navigation --- */

int pc_settings_menu_nav_up(void) {
    if (!s_active) return 0;
    if (s_sub == SUB_BINDINGS) {
        if (s_capture) return 1;
        if (s_bind_sel > 0) s_bind_sel--;
        bind_fix_scroll_and_col();
        return 1;
    }
    if (s_sub != SUB_SETTINGS) return 1;
    /* Clamp at the top - no wrap. */
    if (s_sel == 0)      s_sel = -1;            /* first item -> tab row */
    else if (s_sel > 0)  s_sel--;
    fix_item_scroll();
    return 1;
}

int pc_settings_menu_nav_down(void) {
    if (!s_active) return 0;
    if (s_sub == SUB_BINDINGS) {
        if (s_capture) return 1;
        if (s_bind_sel < BIND_IDX_BACK) s_bind_sel++;
        bind_fix_scroll_and_col();
        return 1;
    }
    if (s_sub != SUB_SETTINGS) return 1;
    /* Clamp at the bottom - no wrap. */
    if (s_sel == -1)             s_sel = 0;     /* tab row -> first item */
    else if (s_sel < idx_back()) s_sel++;
    fix_item_scroll();
    return 1;
}

/* dir: -1 = left, +1 = right. Drives confirm-page choice toggles, tab
 * switching on the tab row, and value cycling on a selected item. */
static int nav_horizontal(int dir) {
    if (!s_active) return 0;
    if (s_sub == SUB_BINDINGS) {
        if (s_capture) return 1;
        if (s_bind_sel < BIND_ROW_COUNT) {
            if (dir > 0 && s_bind_rows[s_bind_sel].pad_off >= 0) s_bind_col = 1;
            else if (dir < 0)                                    s_bind_col = 0;
        }
        return 1;
    }
    if (s_sub == SUB_CONFIRM_RES) {
        s_res_sel = (s_res_sel + 1) % 2;
        return 1;
    }
    if (s_sub == SUB_CONFIRM_BACK) {
        s_back_sel = (s_back_sel + 1) % 2;
        return 1;
    }
    if (s_sel == -1) {
        /* Tab row: clamp at the ends, no wrap. */
        if (dir < 0) { if (s_tab > 0) s_tab--; }
        else         { if (s_tab < TAB_COUNT - 1) s_tab++; }
        s_item_scroll = 0;
    } else if (s_sel < cur_item_count()) {
        item_cycle(s_tabs[s_tab].items[s_sel].id, dir);
    }
    return 1;
}

int pc_settings_menu_nav_left(void)  { return nav_horizontal(-1); }
int pc_settings_menu_nav_right(void) { return nav_horizontal(+1); }

int pc_settings_menu_confirm(void) {
    if (!s_active) return 0;
    if (s_sub == SUB_BINDINGS) {
        if (s_capture) return 1;
        if (s_bind_sel < BIND_ROW_COUNT) {
            if (s_bind_col == 0 || bind_pad_slot(s_bind_sel)) s_capture = 1;
        } else if (s_bind_sel == BIND_IDX_DEFAULTS) {
            pc_keybindings_reset_defaults();
            pc_keybindings_save();
            set_notice("Keybindings restored to defaults");
        } else { /* Back */
            s_sub = SUB_SETTINGS;
        }
        return 1;
    }
    if (s_sub == SUB_CONFIRM_RES) {
        res_confirm_finish();
        return 1;
    }
    if (s_sub == SUB_CONFIRM_BACK) {
        if (s_back_sel == 1) {
            /* Discard - close the menu; pending edits drop on the floor. */
            set_notice("Changes discarded");
            s_active = 0;
            return 0;
        }
        s_sub = SUB_SETTINGS;
        return 1;
    }
    if (s_sel == -1) {
        /* Confirm on the tab row - just hop into the first item. */
        s_sel = 0;
        fix_item_scroll();
    } else if (s_sel < cur_item_count()) {
        int id = s_tabs[s_tab].items[s_sel].id;
        if (id == ITEM_BINDINGS) bind_enter_page();
        else                     item_cycle(id, +1);
    } else if (s_sel == idx_apply()) {
        apply_pending();
    } else if (s_sel == idx_back()) {
        if (s_pending_dirty) {
            s_sub = SUB_CONFIRM_BACK;
            s_back_sel = 0;
            return 1;
        }
        s_active = 0;
        return 0;
    }
    return 1;
}

int pc_settings_menu_cancel(void) {
    if (!s_active) return 0;
    if (s_sub == SUB_BINDINGS) {
        if (s_capture) { capture_finish(0); set_notice("Cancelled"); return 1; }
        s_sub = SUB_SETTINGS;
        return 1;
    }
    if (s_sub == SUB_CONFIRM_RES) {
        s_res_sel = 1; /* safer default on Esc/B */
        res_confirm_finish();
        return 1;
    }
    if (s_sub == SUB_CONFIRM_BACK) {
        /* Esc = cancel the confirm - snap back to the settings page. */
        s_sub = SUB_SETTINGS;
        return 1;
    }
    if (s_pending_dirty) {
        s_sub = SUB_CONFIRM_BACK;
        s_back_sel = 0;
        return 1;
    }
    s_active = 0;
    return 0;
}

void pc_settings_menu_tick(void) {
    if (!s_active) return;
    sync_external_changes();
    if (s_capture_grace > 0) s_capture_grace--;
    if (s_sub == SUB_CONFIRM_RES && s_res_deadline != 0) {
        if (SDL_GetTicks() >= s_res_deadline) {
            s_res_sel = 1;
            res_confirm_finish();
        }
    }
}

/* --- Keybinding capture --- */

int pc_settings_menu_capture_active(void) {
    return s_active && s_capture;
}

int pc_settings_menu_capture_blocking(void) {
    return s_active && (s_capture || s_capture_grace > 0);
}

int pc_settings_menu_handle_capture_event(const SDL_Event* e) {
    if (!pc_settings_menu_capture_active()) return 0;
    int row = s_bind_sel;
    if (row >= BIND_ROW_COUNT) { s_capture = 0; return 1; }

    switch (e->type) {
        case SDL_KEYDOWN: {
            if (e->key.repeat) return 1;
            SDL_Scancode sc = e->key.keysym.scancode;
            if (sc == SDL_SCANCODE_ESCAPE) { capture_finish(0); set_notice("Cancelled"); return 1; }
            if (s_bind_col == 1) {
                /* Delete/Backspace clears a pad binding; other keys ignored. */
                if (sc == SDL_SCANCODE_DELETE || sc == SDL_SCANCODE_BACKSPACE) {
                    bind_assign_pad(row, PC_PAD_NONE);
                    capture_finish(1);
                    set_notice("%s gamepad binding cleared", s_bind_rows[row].label);
                }
                return 1;
            }
            {
                int swapped = bind_assign_kb(row, (PCInputCode)sc);
                capture_finish(1);
                bind_notice(row, swapped);
            }
            return 1;
        }
        case SDL_MOUSEBUTTONDOWN: {
            int b = e->button.button;
            if (s_bind_col == 0 &&
                (b == SDL_BUTTON_LEFT || b == SDL_BUTTON_RIGHT || b == SDL_BUTTON_MIDDLE)) {
                int swapped = bind_assign_kb(row, PC_INPUT_MOUSE_BIT | b);
                capture_finish(1);
                bind_notice(row, swapped);
            }
            return 1;
        }
        case SDL_CONTROLLERBUTTONDOWN: {
            int b = e->cbutton.button;
            /* Back/Select is reserved for the pause menu - treat as cancel. */
            if (b == SDL_CONTROLLER_BUTTON_BACK) { capture_finish(0); set_notice("Cancelled"); return 1; }
            if (s_bind_col == 1) {
                int swapped = bind_assign_pad(row, (PCPadCode)b);
                capture_finish(1);
                bind_notice(row, swapped);
            }
            return 1;
        }
        case SDL_CONTROLLERAXISMOTION: {
            int ax = e->caxis.axis;
            if (s_bind_col == 1 && e->caxis.value > 16000 &&
                (ax == SDL_CONTROLLER_AXIS_TRIGGERLEFT ||
                 ax == SDL_CONTROLLER_AXIS_TRIGGERRIGHT)) {
                int swapped = bind_assign_pad(row, PC_PAD_AXIS_BIT | ax);
                capture_finish(1);
                bind_notice(row, swapped);
            }
            return 1;
        }
    }
    return 0;
}

/* =========================================================================
 * Drawing
 * ========================================================================= */

/* Changed-but-unapplied values render amber; otherwise the normal row color. */
static void value_colors(int selected, int changed, int* r, int* g, int* b, int* a) {
    if (changed) {
        *r = 255; *g = 215; *b = 90;
        *a = selected ? 255 : 200;
    } else {
        pc_menu_row_colors(selected, r, g, b, a);
    }
}

/* Tab row rendering: tabs are evenly spaced around the screen centre.
 * Active tab is highlighted; when the nav cursor is on the tab row, the
 * active tab also gets the bracketed "> name <" decoration. */
static void draw_tab_row(struct game_s* game, f32 y) {
    int on_tab_row = (s_sel == -1);

    /* Pre-measure widths and total horizontal extent so we can centre. */
    int widths[TAB_COUNT];
    int total = 0;
    int gap_px = 18;
    for (int t = 0; t < TAB_COUNT; t++) {
        widths[t] = pc_text_width(s_tabs[t].name);
        total += widths[t];
    }
    /* Narrow the gaps when the tabs would not fit the 320px screen. */
    if (TAB_COUNT > 1 && total + gap_px * (TAB_COUNT - 1) > 300) {
        gap_px = (300 - total) / (TAB_COUNT - 1);
        if (gap_px < 6) gap_px = 6;
    }
    total += gap_px * (TAB_COUNT - 1);

    f32 x = (SCREEN_WIDTH_F - (f32)total) * 0.5f;
    for (int t = 0; t < TAB_COUNT; t++) {
        const char* name = s_tabs[t].name;
        int active = (t == s_tab);
        int r, g, b, a;
        if (active && on_tab_row) { r = 255; g = 235; b = 120; a = 255; }
        else if (active)          { r = 255; g = 255; b = 255; a = 230; }
        else                      { r = 160; g = 160; b = 160; a = 180; }

        /* Active tab + cursor-on-tab-row gets the full bump; active but
         * cursor-off-tab-row stays normal size (the white color already
         * marks it). Inactive tabs render normal too. */
        f32 s = (active && on_tab_row) ? PC_MENU_SCALE_SELECTED : 1.0f;
        pc_text_draw(game, name, x, y, r, g, b, a, s);
        x += (f32)widths[t] + (f32)gap_px;
    }
}

static void draw_settings_page(struct game_s* game) {
    int r, g, b, a;
    f32 lx = 70.0f;
    f32 vx = 200.0f;
    f32 y_tab = 50.0f;
    f32 y0    = 78.0f;
    f32 line_h = 15.0f;

    pc_menu_draw_centered(game, "- Settings -", 30.0f, 255, 255, 255, 255, 1.0f);
    draw_tab_row(game, y_tab);

    const Tab* tab = &s_tabs[s_tab];
    for (int row = 0; row < ITEMS_VISIBLE; row++) {
        int i = s_item_scroll + row;
        if (i >= tab->count) break;
        const Item* it = &tab->items[i];
        int selected = (s_sel == i);

        char value_buf[64];
        item_format(it->id, value_buf, sizeof(value_buf));

        int changed = item_changed(it->id);
        f32 y = y0 + row * line_h;

        f32 s = selected ? PC_MENU_SCALE_SELECTED : 1.0f;
        pc_menu_row_colors(selected, &r, &g, &b, &a);
        pc_menu_draw_left(game, it->label, lx, y, r, g, b, a, s);
        value_colors(selected, changed, &r, &g, &b, &a);
        pc_menu_draw_left(game, value_buf, vx, y, r, g, b, a, s);
    }

    /* scroll indicators for long tabs (no arrow glyphs in the game font) */
    if (s_item_scroll > 0)
        pc_menu_draw_left(game, "...", 50.0f, y0, 180, 180, 180, 200, 1.0f);
    if (s_item_scroll + ITEMS_VISIBLE < tab->count)
        pc_menu_draw_left(game, "...", 50.0f, y0 + (ITEMS_VISIBLE - 1) * line_h, 180, 180, 180, 200, 1.0f);

    /* Anchor Apply/Back to the tallest tab's footprint so they don't
     * shift up when the user moves to a tab with fewer items. */
    int max_items = 0;
    for (int t = 0; t < TAB_COUNT; t++) {
        if (s_tabs[t].count > max_items) max_items = s_tabs[t].count;
    }
    if (max_items > ITEMS_VISIBLE) max_items = ITEMS_VISIBLE;

    /* Apply: green when there's something to apply. */
    f32 apy = y0 + max_items * line_h + 10.0f;
    int sel_apply = (s_sel == idx_apply());
    if (sel_apply && s_pending_dirty) {
        r = 120; g = 255; b = 140; a = 255;
    } else if (sel_apply) {
        r = 160; g = 160; b = 160; a = 220;
    } else if (s_pending_dirty) {
        r = 120; g = 220; b = 140; a = 200;
    } else {
        r = 120; g = 120; b = 120; a = 160;
    }
    pc_menu_draw_centered(game, "Apply", apy, r, g, b, a,
                          sel_apply ? PC_MENU_SCALE_SELECTED : 1.0f);

    /* Back */
    f32 bky = apy + line_h;
    int sel_back = (s_sel == idx_back());
    pc_menu_row_colors(sel_back, &r, &g, &b, &a);
    pc_menu_draw_centered(game, "Back", bky, r, g, b, a,
                          sel_back ? PC_MENU_SCALE_SELECTED : 1.0f);

    /* Restart banner stays up until the process actually restarts (survives
     * reopening the menu). Sits below Back so it never competes with the cursor. */
    if (s_pending_restart) {
        pc_menu_draw_centered(game, "Restart the game to apply all changes",
                              bky + line_h + 6.0f, 255, 195, 85, 230, 1.0f);
    }
}

static void draw_res_confirm_page(struct game_s* game) {
    char buf[48];

    pc_menu_draw_centered(game, "- Keep this resolution? -", 70.0f, 255, 255, 255, 255, 1.0f);

    snprintf(buf, sizeof(buf), "%dx%d",
             g_pc_settings.window_width, g_pc_settings.window_height);
    pc_menu_draw_centered(game, buf, 95.0f, 230, 230, 230, 255, 1.0f);

    Uint32 now = SDL_GetTicks();
    Uint32 ms_left = (now < s_res_deadline) ? s_res_deadline - now : 0;
    int secs = (int)((ms_left + 999) / 1000);
    snprintf(buf, sizeof(buf), "Reverting in %d...", secs);
    pc_menu_draw_centered(game, buf, 125.0f, 230, 200, 110, 255, 1.0f);

    pc_menu_draw_two_choice(game, "Keep", "Revert", s_res_sel, 160.0f);
}

/* Discard-changes confirmation shown when the user tries to Back out
 * while s_pending_dirty. No auto-timer (the user must pick). */
static void draw_back_confirm_page(struct game_s* game) {
    pc_menu_draw_centered(game, "- Discard changes? -", 80.0f, 255, 255, 255, 255, 1.0f);
    pc_menu_draw_centered(game, "You have unapplied changes.",
                          115.0f, 230, 230, 230, 255, 1.0f);
    pc_menu_draw_two_choice(game, "Keep editing", "Discard", s_back_sel, 160.0f);
}

/* Keyboard/gamepad columns for every remappable action, with scrolling.
 * Cells are selected with left/right; confirm arms capture for the cell. */
static void draw_bindings_page(struct game_s* game) {
    int r, g, b, a;
    f32 lx = 36.0f, kx = 128.0f, px = 232.0f;
    f32 y0 = 62.0f, line_h = 13.0f;

    pc_menu_draw_centered(game, "- Keybindings -", 28.0f, 255, 255, 255, 255, 1.0f);

    pc_menu_draw_left(game, "Action",   lx, 46.0f, 150, 150, 150, 200, 1.0f);
    pc_menu_draw_left(game, "Keyboard", kx, 46.0f, 150, 150, 150, 200, 1.0f);
    pc_menu_draw_left(game, "Gamepad",  px, 46.0f, 150, 150, 150, 200, 1.0f);

    for (int i = 0; i < BIND_VISIBLE; i++) {
        int row = s_bind_scroll + i;
        if (row >= BIND_ROW_COUNT) break;
        const BindRow* br = &s_bind_rows[row];
        f32 y = y0 + i * line_h;
        int row_sel = (s_bind_sel == row);
        char buf[48];

        pc_menu_row_colors(row_sel, &r, &g, &b, &a);
        pc_menu_draw_left(game, br->label, lx, y, r, g, b, a, 1.0f);

        /* Only game-charset ASCII renders (see glyph_ok), so the selected
         * cell is marked with <...> instead of brackets. */

        /* keyboard cell */
        {
            int cell_sel = row_sel && (s_bind_col == 0);
            if (cell_sel && s_capture) {
                snprintf(buf, sizeof(buf), "<press key>");
                r = 255; g = 140; b = 90; a = 255;
            } else {
                snprintf(buf, sizeof(buf), cell_sel ? "<%s>" : "%s",
                         pc_input_code_name(*bind_kb_slot(row)));
                sanitize_glyphs(buf);
                pc_menu_row_colors(cell_sel, &r, &g, &b, &a);
            }
            pc_menu_draw_left(game, buf, kx, y, r, g, b, a, 1.0f);
        }

        /* gamepad cell */
        {
            int cell_sel = row_sel && (s_bind_col == 1);
            if (br->pad_off < 0) {
                snprintf(buf, sizeof(buf), "%s", br->pad_fixed);
                r = 110; g = 110; b = 110; a = 160;
            } else if (cell_sel && s_capture) {
                snprintf(buf, sizeof(buf), "<press btn>");
                r = 255; g = 140; b = 90; a = 255;
            } else {
                snprintf(buf, sizeof(buf), cell_sel ? "<%s>" : "%s",
                         pc_pad_code_name(*bind_pad_slot(row)));
                pc_menu_row_colors(cell_sel, &r, &g, &b, &a);
            }
            pc_menu_draw_left(game, buf, px, y, r, g, b, a, 1.0f);
        }
    }

    /* scroll indicators (position implies direction; no arrow glyphs
     * exist in the game font) */
    if (s_bind_scroll > 0)
        pc_menu_draw_left(game, "...", 14.0f, y0, 180, 180, 180, 200, 1.0f);
    if (s_bind_scroll + BIND_VISIBLE < BIND_ROW_COUNT)
        pc_menu_draw_left(game, "...", 14.0f, y0 + (BIND_VISIBLE - 1) * line_h, 180, 180, 180, 200, 1.0f);

    /* footer rows */
    {
        int sel_def = (s_bind_sel == BIND_IDX_DEFAULTS);
        pc_menu_row_colors(sel_def, &r, &g, &b, &a);
        pc_menu_draw_centered(game, "Restore Defaults", 186.0f, r, g, b, a,
                              sel_def ? PC_MENU_SCALE_SELECTED : 1.0f);
    }
    {
        int sel_back = (s_bind_sel == BIND_IDX_BACK);
        pc_menu_row_colors(sel_back, &r, &g, &b, &a);
        pc_menu_draw_centered(game, "Back", 200.0f, r, g, b, a,
                              sel_back ? PC_MENU_SCALE_SELECTED : 1.0f);
    }

    /* hint line */
    if (s_capture) {
        pc_menu_draw_centered(game,
            s_bind_col == 0 ? "Press a key or mouse button (Esc cancels)"
                            : "Press a controller button (Del clears, Esc cancels)",
            218.0f, 255, 195, 85, 230, 1.0f);
    } else if (s_bind_sel < BIND_ROW_COUNT) {
        pc_menu_draw_centered(game, "Confirm to rebind", 218.0f, 150, 150, 150, 180, 1.0f);
    }
}

void pc_settings_menu_draw(struct game_s* game, int with_dim_backdrop) {
    if (!s_active || !game || !game->graph) return;
    if (with_dim_backdrop) pc_menu_dim_rect(game->graph, 180);
    if (s_sub == SUB_SETTINGS)          draw_settings_page(game);
    else if (s_sub == SUB_CONFIRM_RES)  draw_res_confirm_page(game);
    else if (s_sub == SUB_BINDINGS)     draw_bindings_page(game);
    else                                draw_back_confirm_page(game);
}

/* =========================================================================
 * Accessibility view (read by pc_access_pcmenu.c)
 * ========================================================================= */

static int res_seconds_left(void) {
    Uint32 now = SDL_GetTicks();
    Uint32 ms_left = (s_res_deadline != 0 && now < s_res_deadline) ? s_res_deadline - now : 0;
    return (int)((ms_left + 999) / 1000);
}

/* Drawn value text as speech: "< On >" -> "On", "1280x720" -> "1280 by 720". */
static void item_speech_value(int id, char* buf, int n) {
    char raw[64];
    char* p = raw;
    size_t len;

    switch (id) {
        case ITEM_RES:
            snprintf(buf, n, "%d by %d", s_pending.window_width, s_pending.window_height);
            return;
        case ITEM_TEXTURES:
            if (s_pending.preload_textures == 2) {
                snprintf(buf, n, "Preload and cache");
                return;
            }
            break;
        case ITEM_BINDINGS:
            snprintf(buf, n, "opens the key editor");
            return;
        case ITEM_HRTF_INTERP:
            snprintf(buf, n, "%s", s_pending.hrtf_interpolation ? "Smooth" : "Nearest");
            return;
        case ITEM_HRTF:
            if (s_hrtf_row == HRTF_ROW_UNAVAILABLE) {
                /* failure reason from the last load attempt */
                const char* why = pc_hrtf_status_text();
                snprintf(buf, n, "Unavailable. %s", (why && why[0]) ? why : "Steam Audio did not load");
                return;
            }
            break;
    }
    item_format(id, raw, sizeof(raw));
    if (p[0] == '<' && p[1] == ' ') p += 2;
    len = strlen(p);
    if (len >= 2 && p[len - 2] == ' ' && p[len - 1] == '>') p[len - 2] = '\0';
    snprintf(buf, n, "%s", p);
}

int pc_settings_menu_get_focus(PCSettingsMenuFocus* out) {
    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    if (!s_active) return 0;
    out->sub = (int)s_sub;
    out->tab = s_tab;
    out->tab_count = TAB_COUNT;
    out->dirty = s_pending_dirty;
    out->restart = s_pending_restart;
    switch (s_sub) {
        case SUB_SETTINGS:
            out->sel = s_sel;
            out->count = cur_item_count() + 2;
            break;
        case SUB_CONFIRM_RES:
            out->sel = s_res_sel;
            out->count = 2;
            out->res_secs = res_seconds_left();
            break;
        case SUB_CONFIRM_BACK:
            out->sel = s_back_sel;
            out->count = 2;
            break;
        case SUB_BINDINGS:
            out->sel = s_bind_sel;
            out->count = BIND_ROW_COUNT + 2;
            out->col = s_bind_col;
            out->capture = s_capture;
            break;
    }
    return 1;
}

void pc_settings_menu_focus_text(char* buf, int size, int detail) {
    char value[200]; /* the 3D audio row can carry a Steam Audio failure reason */

    if (!buf || size <= 0) return;
    buf[0] = '\0';
    if (!s_active) return;

    switch (s_sub) {
        case SUB_SETTINGS:
            if (s_sel < 0) {
                snprintf(buf, size, "%s tab", s_tabs[s_tab].name);
            } else if (s_sel < cur_item_count()) {
                const Item* it = &s_tabs[s_tab].items[s_sel];
                int changed = item_changed(it->id);
                item_speech_value(it->id, value, sizeof(value));
                if (it->id == ITEM_BINDINGS) {
                    snprintf(buf, size, "%s, %s", it->label, value);
                } else {
                    snprintf(buf, size, "%s: %s%s%s%s%s", it->label, value,
                             (detail && changed) ? ", changed, not applied yet" : "",
                             (detail && it->restart) ? ", needs restart" : "",
                             (it->id == ITEM_ACC_SPEECH && !s_pending.access_speech)
                                 ? ". Applying this turns off all speech" : "",
                             (detail && it->id == ITEM_HRTF && s_hrtf_row == HRTF_ROW_UNAVAILABLE)
                                 ? ". Choose On and Apply to try again, or Off to stop trying at startup" : "");
                }
            } else if (s_sel == idx_apply()) {
                snprintf(buf, size, "%s", s_pending_dirty ? "Apply" : "Apply, no changes");
            } else {
                snprintf(buf, size, "Back");
            }
            break;
        case SUB_CONFIRM_RES:
            snprintf(buf, size, "%s", s_res_sel == 0 ? "Keep" : "Revert");
            break;
        case SUB_CONFIRM_BACK:
            snprintf(buf, size, "%s", s_back_sel == 0 ? "Keep editing" : "Discard");
            break;
        case SUB_BINDINGS:
            if (s_bind_sel < BIND_ROW_COUNT) {
                const BindRow* br = &s_bind_rows[s_bind_sel];
                if (s_capture) {
                    if (s_bind_col == 0) {
                        snprintf(buf, size, "Press a key or mouse button for %s. Escape cancels", br->label);
                    } else {
                        snprintf(buf, size, "Press a controller button for %s. Delete clears, Escape cancels",
                                 br->label);
                    }
                } else if (detail) {
                    snprintf(buf, size, "%s, %s: %s. Keyboard %s, gamepad %s", br->label,
                             s_bind_col ? "gamepad" : "keyboard", bind_speak_cell(s_bind_sel, s_bind_col),
                             bind_speak_cell(s_bind_sel, 0), bind_speak_cell(s_bind_sel, 1));
                } else {
                    snprintf(buf, size, "%s, %s: %s", br->label, s_bind_col ? "gamepad" : "keyboard",
                             bind_speak_cell(s_bind_sel, s_bind_col));
                }
            } else if (s_bind_sel == BIND_IDX_DEFAULTS) {
                snprintf(buf, size, "Restore defaults");
            } else {
                snprintf(buf, size, "Back");
            }
            break;
    }
}

void pc_settings_menu_page_text(char* buf, int size) {
    if (!buf || size <= 0) return;
    buf[0] = '\0';
    if (!s_active) return;
    switch (s_sub) {
        case SUB_SETTINGS:
            snprintf(buf, size, "Settings");
            break;
        case SUB_CONFIRM_RES:
            snprintf(buf, size, "Keep this resolution? %d by %d. Reverting in %d seconds", g_pc_settings.window_width,
                     g_pc_settings.window_height, res_seconds_left());
            break;
        case SUB_CONFIRM_BACK:
            snprintf(buf, size, "Discard changes? You have unapplied changes");
            break;
        case SUB_BINDINGS:
            snprintf(buf, size, "Keybindings. Up and down choose an action, left and right choose keyboard or "
                                "gamepad, confirm to rebind");
            break;
    }
}

const char* pc_settings_menu_pop_notice(void) {
    if (!s_notice[0]) return NULL;
    snprintf(s_notice_out, sizeof(s_notice_out), "%s", s_notice);
    s_notice[0] = '\0';
    return s_notice_out;
}

const char* pc_settings_menu_tab_name(int tab) {
    return (tab >= 0 && tab < TAB_COUNT) ? s_tabs[tab].name : "";
}
