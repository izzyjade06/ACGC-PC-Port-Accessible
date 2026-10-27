/* Shared settings page used by both the in-game pause
 * menu and the title-screen Options menu. */

#ifndef PC_SETTINGS_MENU_H
#define PC_SETTINGS_MENU_H

#include "pc_platform.h"

#ifdef __cplusplus
extern "C" {
#endif

struct game_s;

/* Snapshot g_pc_settings into the pending buffer, reset selection.
 * Call when opening the menu from either host (pause or title). */
void pc_settings_menu_enter(void);

/* 1 while the menu (settings page or res-confirm sub-page) is active. */
int  pc_settings_menu_active(void);

/* Navigation. Each returns 1 if the menu should stay open, 0 if the caller
 * should close (user picked Back from the settings page). */
int  pc_settings_menu_nav_up(void);
int  pc_settings_menu_nav_down(void);
int  pc_settings_menu_nav_left(void);
int  pc_settings_menu_nav_right(void);
int  pc_settings_menu_confirm(void);
int  pc_settings_menu_cancel(void); /* Esc/B - reverts on res-confirm, else closes */

/* Call once per frame while the revert menu is active. Auto-reverts if the 15s expires. */
void pc_settings_menu_tick(void);

/* Keybinding capture (bindings editor page). While capture is active the
 * host must feed raw SDL events here instead of translating them to nav
 * calls; pc_main routes key/mouse/controller events based on _active. */
int  pc_settings_menu_capture_active(void);
int  pc_settings_menu_handle_capture_event(const SDL_Event* e); /* 1 = consumed */

/* Like _active but stays up a few frames after a capture completes, so
 * pad-polling hosts (title menu) don't react to the just-pressed input. */
int  pc_settings_menu_capture_blocking(void);

/* Draw into NOW_FONT_DISP. with_dim_backdrop=1 dims the full screen behind
 * the menu (pause-menu style); =0 draws directly on top (title-screen
 * style). Font projection must already be loaded by the caller. */
void pc_settings_menu_draw(struct game_s* game, int with_dim_backdrop);

/* --- Read-only view for the accessibility layer (pc_access_pcmenu.c) --- */

enum {
    PC_SETTINGS_SUB_SETTINGS = 0,     /* tab row + items + Apply + Back */
    PC_SETTINGS_SUB_CONFIRM_RES = 1,  /* Keep / Revert after a resolution change */
    PC_SETTINGS_SUB_CONFIRM_BACK = 2, /* Keep editing / Discard */
    PC_SETTINGS_SUB_BINDINGS = 3,     /* keybinding editor */
};

typedef struct {
    int sub;        /* PC_SETTINGS_SUB_* */
    int tab;        /* current tab */
    int tab_count;
    int sel;        /* SETTINGS: -1 tab row, 0..items-1 item, items = Apply, items+1 = Back;
                       BINDINGS: row, rows = Restore Defaults, rows+1 = Back; confirm pages: choice 0/1 */
    int count;      /* focusable rows on the page (for "n of m"; tab row not counted) */
    int col;        /* BINDINGS: 0 keyboard, 1 gamepad */
    int capture;    /* BINDINGS: waiting for a key / button */
    int dirty;      /* unapplied changes */
    int restart;    /* a change needs a game restart */
    int res_secs;   /* CONFIRM_RES: seconds until auto-revert */
} PCSettingsMenuFocus;

/* Fills `out` and returns 1 while the menu is active, else 0. */
int  pc_settings_menu_get_focus(PCSettingsMenuFocus* out);
/* Speakable text of the focused element, without position ("Display: Windowed").
 * detail=1 adds state such as "changed" and "needs restart". */
void pc_settings_menu_focus_text(char* buf, int size, int detail);
/* Speakable intro for the current sub-page ("Keybindings", "Keep this resolution? ..."). */
void pc_settings_menu_page_text(char* buf, int size);
/* Tab name ("Video", "Access"), "" if out of range. */
const char* pc_settings_menu_tab_name(int tab);
/* One-shot result of the last action ("Settings applied", "A set to Space"), or NULL.
 * The returned text stays valid until the next call. */
const char* pc_settings_menu_pop_notice(void);

#ifdef __cplusplus
}
#endif

#endif /* PC_SETTINGS_MENU_H */
