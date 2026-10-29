/* pc_access_menu_other.c - menu2 module: narration for the submenu overlays
 * that the menu and editor modules do not own: town map, bank, loan
 * repayment, bulletin board, town tune, birthday, calendar, diary, diary
 * privacy question, pattern editor, memory-card letter / pattern storage,
 * GBA / e-Reader pattern transfer, gyroid message board and the empty
 * memory-card editor stub.
 *
 * Everything is polled once per frame from the focused overlay
 * (sm->current_menu_type) and its private struct (sm->overlay->*_ovl) and
 * diffed against the previous frame. Nothing here writes game state.
 *
 * F1 (menu2_help, registered with core) explains the focused overlay in its
 * current state; a second tap lists its reading hotkeys.
 *
 * The non-UI "overlay" code segments (m_huusui_room_ovl, m_mark_room_ovl,
 * m_all_grow_ovl, m_random_field_ovl) have no mSM_OVL_* id and draw nothing,
 * so there is nothing to narrate for them.
 */
#include "pc_access_internal.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "game.h"
#include "m_play.h"
#include "m_submenu.h"
#include "m_submenu_ovl.h"
#include "m_common_data.h"
#include "m_field_make.h"
#include "m_random_field.h"
#include "m_font.h"
#include "m_mail.h"
#include "m_npc.h"
#include "m_private.h"
#include "m_scene_table.h"
#include "m_tag_ovl.h"
#include "m_hand_ovl.h"
#include "m_inventory_ovl.h"
#include "m_needlework_ovl.h"
#include "m_map_ovl.h"
#include "m_bank_ovl.h"
#include "m_repay_ovl.h"
#include "m_notice_ovl.h"
#include "m_mscore_ovl.h"
#include "m_birthday_ovl.h"
#include "m_cpmail_ovl.h"
#include "m_cpwarning_ovl.h"
#include "m_cpedit_ovl.h"
#include "m_cporiginal_ovl.h"
#include "m_design_ovl.h"
#include "m_gba_ovl.h"
#include "m_diary_ovl.h"
#include "m_calendar_ovl.h"
#include "m_hboard_ovl.h"

/* ------------------------------------------------------------------------- */
/* Output buffers and helpers                                                */
/* ------------------------------------------------------------------------- */

#define M2_SAY 900
#define M2_CTX 1000
#define M2_KEY 256

typedef struct {
    char say[M2_SAY]; /* speech for this frame (change or full description) */
    char ctx[M2_CTX]; /* fuller text for the C key */
    char key[M2_KEY]; /* state key; "" = nothing to narrate right now */
    char note[160];   /* one-off remark ("Can't ...") spoken without touching the dedup key */
    int queue;        /* speak without interrupting (follows a long announcement) */
    int closing_ok;   /* `say` is a result message meant for a closing overlay */
} M2Out;

/* "Can't" remarks repeat at most this often while a refused key is held
 * (menu auto-repeat fires every 3 frames). */
#define M2_CANT_FRAMES 60
/* After "Town tune saved." etc. the parent stays silent this long while it
 * closes (it normally goes within a frame or two). */
#define M2_EE_RESULT_MS 1500

/* Keyboard names of the game buttons (default keybindings, as in the core's
 * help). Directions are spoken as left / right / up / down; the menu cursor
 * follows the movement keys, the arrow keys (C stick) and I J K L (d-pad). */
#define K_A "Space"
#define K_B "Left Shift"
#define K_START "Enter"
#define K_L "Q"
#define K_R "E"
#define K_MOVE "W A S D, the arrow keys or I J K L"

enum {
    M2_OPEN = 1,      /* overlay just opened: include the introduction */
    M2_PEEK = 2,      /* hotkey re-read: do not touch the diff state */
    M2_CLOSING = 4,   /* overlay is sliding out (proc MOVE -> END) */
    M2_FROM_SELF = 8, /* the same overlay was focused last frame */
};

/* Appends printf-style text to a NUL-terminated buffer. */
static void cat(char* buf, int size, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
static void cat(char* buf, int size, const char* fmt, ...) {
    va_list ap;
    int n = (int)strlen(buf);

    if (n >= size - 1) {
        return;
    }
    va_start(ap, fmt);
    vsnprintf(buf + n, (size_t)(size - n), fmt, ap);
    va_end(ap);
}

/* Game text (fixed size, space padded, may contain font control codes) to
 * UTF-8 on one line. */
static void game_text(char* out, int size, const u8* src, int len) {
    u8 tmp[1024];
    int n = 0;
    int i = 0;

    if (!out || size <= 0) {
        return;
    }
    out[0] = '\0';
    if (!src || len <= 0) {
        return;
    }
    if (len > (int)sizeof(tmp)) {
        len = (int)sizeof(tmp);
    }
    while (i < len) {
        u8 c = src[i];
        if (c == CHAR_CONTROL_CODE || c == CHAR_MESSAGE_TAG) {
            int sz = (i + 1 < len) ? mFont_CodeSize_get((u8*)src + i) : 1;
            i += (sz < 1) ? 1 : sz;
            continue;
        }
        tmp[n++] = c;
        i++;
    }
    while (n > 0 && (tmp[n - 1] == CHAR_SPACE || tmp[n - 1] == CHAR_NEW_LINE)) {
        n--;
    }
    if (n > 0) {
        pca_text_from_game(out, size, tmp, n, PCA_TXT_TRIM | PCA_TXT_NEWLINE_SP | PCA_TXT_SKIP_CODES);
    }
}

static void bells(char* out, int size, long long v) {
    if (v < 0) {
        v = 0;
    }
    if (v > 0xFFFFFFFFLL) {
        v = 0xFFFFFFFFLL;
    }
    pca_fmt_bells(out, size, (u32)v);
}

static const char* const s_month_names[12] = {
    "January", "February", "March",     "April",   "May",      "June",
    "July",    "August",   "September", "October", "November", "December",
};

static const char* const s_weekday_names[7] = {
    "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday",
};

static const char* month_name(int month1) {
    return (month1 >= 1 && month1 <= 12) ? s_month_names[month1 - 1] : "unknown month";
}

/* Block kind flags of a map acre (0-based map coords), 0 when unknown. */
static u32 map_block_kind(int mbx, int mbz) {
    if (g_block_kind_p == NULL || mbx + 1 < 0 || mbx + 1 >= BLOCK_X_NUM || mbz + 1 < 0 || mbz + 1 >= BLOCK_Z_NUM) {
        return 0;
    }
    return (u32)g_block_kind_p[BLOCKXZ_2_BLOCKIDX(mbx + 1, mbz + 1)];
}

/* "C-3" style label of a map acre (0-based map coords: column 0..4, row 0..5).
 * Blocks outside the town grid (the player's acre can be one) are named by
 * kind: the island row, ocean, or "outside town". */
static void acre_label(char* out, int size, int mbx, int mbz) {
    u32 kind;

    if (mbx >= 0 && mbx < FG_BLOCK_X_NUM && mbz >= 0 && mbz < FG_BLOCK_Z_NUM) {
        snprintf(out, (size_t)size, "%c-%d", 'A' + mbz, mbx + 1);
        return;
    }
    kind = map_block_kind(mbx, mbz);
    if (kind & mRF_BLOCKKIND_ISLAND) {
        snprintf(out, (size_t)size, "island %s", (kind & mRF_BLOCKKIND_ISLAND_LEFT) ? "west" : "east");
    } else if (kind & mRF_BLOCKKIND_OCEAN) {
        snprintf(out, (size_t)size, "ocean");
    } else {
        snprintf(out, (size_t)size, "outside town");
    }
}

/* "in C-3" / "on the island, west half" / "outside the town": where the
 * player's acre is, for "You are ...". */
static void map_where(char* out, int size, int mbx, int mbz) {
    u32 kind;

    if (mbx >= 0 && mbx < FG_BLOCK_X_NUM && mbz >= 0 && mbz < FG_BLOCK_Z_NUM) {
        snprintf(out, (size_t)size, "in %c-%d", 'A' + mbz, mbx + 1);
        return;
    }
    kind = map_block_kind(mbx, mbz);
    if (kind & mRF_BLOCKKIND_ISLAND) {
        snprintf(out, (size_t)size, "on the island, %s half", (kind & mRF_BLOCKKIND_ISLAND_LEFT) ? "west" : "east");
    } else if (kind & mRF_BLOCKKIND_OCEAN) {
        snprintf(out, (size_t)size, "at sea");
    } else {
        snprintf(out, (size_t)size, "outside the town");
    }
}

/* Name of player slot p (0..3), "" if unknown. */
static void player_slot_name(char* out, int size, int p) {
    out[0] = '\0';
    if (p >= 0 && p < PLAYER_NUM) {
        game_text(out, size, Save_Get(private_data[p]).player_ID.player_name, PLAYER_NAME_LEN);
    }
}

static int is_own_player(int p) {
    return p == (int)Common_Get(player_no);
}

static const char* const s_place_names[6] = {
    "Hundred thousands", "Ten thousands", "Thousands", "Hundreds", "Tens", "Ones",
};

/* Cursor of the bank / loan digit editors: 0..5 digit, 6 OK. */
static void digit_cursor_text(char* out, int size, int cursor) {
    if (cursor >= 0 && cursor < 6) {
        snprintf(out, (size_t)size, "%s digit", s_place_names[cursor]);
    } else {
        snprintf(out, (size_t)size, "OK");
    }
}

/* ------------------------------------------------------------------------- */
/* Town map                                                                  */
/* ------------------------------------------------------------------------- */

static const char* zone_name(int ux, int uz) {
    static const char* const names[3][3] = {
        { "north-west", "north", "north-east" },
        { "west", "center", "east" },
        { "south-west", "south", "south-east" },
    };
    int cx = ux < 6 ? 0 : (ux > 9 ? 2 : 1);
    int cz = uz < 6 ? 0 : (uz > 9 ? 2 : 1);
    return names[cz][cx];
}

static const char* map_building_name(int label_no) {
    switch (label_no) {
        case mMP_LABEL_SHOP: return "Nook's shop";
        case mMP_LABEL_POLICE: return "Police station";
        case mMP_LABEL_POST: return "Post office";
        case mMP_LABEL_SHRINE: return "Wishing well";
        case mMP_LABEL_STATION: return "Train station";
        case mMP_LABEL_JUNK: return "Dump";
        case mMP_LABEL_MUSEUM: return "Museum";
        case mMP_LABEL_NEEDLE: return "Able Sisters tailor shop";
        case mMP_LABEL_PORT: return "Dock";
        default: return NULL;
    }
}

/* Villager resident entry -> "Bob north-west, upper level". */
static void map_resident_text(mMP_Ovl_c* m, mMP_ResidentInfo_c* r, char* out, int size, int detail) {
    char name[48];
    int idx;

    out[0] = '\0';
    game_text(name, sizeof(name), r->name, PLAYER_NAME_LEN);
    cat(out, size, "%s", name[0] ? name : "someone");
    idx = (int)(r - m->animal_info);
    if (idx >= 0 && idx < ANIMAL_NUM_MAX) {
        Anmhome_c* home = &Save_Get(animals[idx]).home_info;
        if (home->ut_x < 16 && home->ut_z >= 1 && home->ut_z <= 16) {
            cat(out, size, " %s", zone_name(home->ut_x, home->ut_z - 1));
        }
    }
    if (detail) {
        /* house_layer: 0 is the highest cliff tier */
        if (mRF_CheckFieldStep3()) {
            if (r->house_layer == 0) {
                cat(out, size, ", top cliff");
            } else if (r->house_layer == 1) {
                cat(out, size, ", middle cliff");
            }
        } else if (r->house_layer == 0) {
            cat(out, size, ", up on the cliff");
        }
    }
}

/* Buildings of an acre from its block kind. The map only labels an acre with
 * a building when no house is there, so this names the ones the label hides
 * (`skip` = the label already spoken, -1 for none). */
static void map_kind_buildings(int mbx, int mbz, int skip, char* out, int size) {
    static const struct {
        u32 bit;
        int label;
    } kinds[] = {
        { mRF_BLOCKKIND_SHOP, mMP_LABEL_SHOP },       { mRF_BLOCKKIND_POLICE, mMP_LABEL_POLICE },
        { mRF_BLOCKKIND_POSTOFFICE, mMP_LABEL_POST }, { mRF_BLOCKKIND_SHRINE, mMP_LABEL_SHRINE },
        { mRF_BLOCKKIND_STATION, mMP_LABEL_STATION }, { mRF_BLOCKKIND_DUMP, mMP_LABEL_JUNK },
        { mRF_BLOCKKIND_MUSEUM, mMP_LABEL_MUSEUM },   { mRF_BLOCKKIND_TAILORS, mMP_LABEL_NEEDLE },
        { mRF_BLOCKKIND_DOCK, mMP_LABEL_PORT },
    };
    u32 kind = map_block_kind(mbx, mbz);
    int n = 0;

    out[0] = '\0';
    for (int i = 0; i < (int)(sizeof(kinds) / sizeof(kinds[0])); i++) {
        if ((kind & kinds[i].bit) && kinds[i].label != skip) {
            cat(out, size, "%s%s", n ? ", " : "", map_building_name(kinds[i].label));
            n++;
        }
    }
}

static void map_terrain_text(int mbx, int mbz, char* out, int size) {
    static const struct {
        u32 bit;
        const char* name;
    } kinds[] = {
        { mRF_BLOCKKIND_RIVER, "river" },     { mRF_BLOCKKIND_WATERFALL, "waterfall" },
        { mRF_BLOCKKIND_BRIDGE, "bridge" },   { mRF_BLOCKKIND_POOL, "pond" },
        { mRF_BLOCKKIND_CLIFF, "cliff" },     { mRF_BLOCKKIND_SLOPE, "ramp" },
        { mRF_BLOCKKIND_MARINE, "beach" },    { mRF_BLOCKKIND_RAILROAD, "railroad" },
        { mRF_BLOCKKIND_TUNNEL, "tunnel" },
    };
    u32 kind;
    int n = 0;

    out[0] = '\0';
    kind = map_block_kind(mbx, mbz);
    for (int i = 0; i < (int)(sizeof(kinds) / sizeof(kinds[0])); i++) {
        if (kind & kinds[i].bit) {
            cat(out, size, "%s%s", n ? ", " : "", kinds[i].name);
            n++;
        }
    }
}

/* Full description of one map acre. */
static void map_acre_text(mMP_Ovl_c* m, int mbx, int mbz, char* out, int size, int detail) {
    mMP_LabelInfo_c* li = &m->label_info[mbz][mbx];
    char lab[16];
    char part[256];
    int cnt = li->label_cnt;

    out[0] = '\0';
    acre_label(lab, sizeof(lab), mbx, mbz);
    cat(out, size, "%s.", lab);

    if (cnt > mMP_RESIDENTS_PER_BLOCK_MAX) {
        cnt = mMP_RESIDENTS_PER_BLOCK_MAX;
    }
    if (li->label_no == mMP_LABEL_NPC && cnt > 0) {
        cat(out, size, " %s:", cnt > 1 ? "Houses" : "House");
        for (int i = 0; i < cnt; i++) {
            if (li->residents[i] == NULL) {
                continue;
            }
            map_resident_text(m, li->residents[i], part, sizeof(part), detail);
            /* the cliff detail contains a comma: separate houses with ';' */
            cat(out, size, "%s %s", i ? (detail ? ";" : ",") : "", part);
        }
        cat(out, size, ".");
    } else if (li->label_no == mMP_LABEL_PLAYER && cnt > 0) {
        cat(out, size, " Player houses:");
        for (int i = 0; i < cnt; i++) {
            mMP_ResidentInfo_c* r = li->residents[i];
            if (r == NULL) {
                continue;
            }
            if (r->sex < 0) {
                snprintf(part, sizeof(part), "empty");
            } else {
                game_text(part, sizeof(part), r->name, PLAYER_NAME_LEN);
            }
            cat(out, size, "%s %s", i ? "," : "", part[0] ? part : "empty");
        }
        cat(out, size, ".");
    } else if (cnt > 0 && map_building_name(li->label_no)) {
        cat(out, size, " %s.", map_building_name(li->label_no));
    }
    /* a building the label does not show (houses take the label) */
    map_kind_buildings(mbx, mbz, (cnt > 0 && map_building_name(li->label_no)) ? li->label_no : -1, part,
                       sizeof(part));
    if (part[0]) {
        cat(out, size, " %s.", part);
    }

    if (detail) {
        map_terrain_text(mbx, mbz, part, sizeof(part));
        if (part[0]) {
            cat(out, size, " %c%s.", part[0] - 'a' + 'A', part + 1);
        }
    }
    if (mbx == m->player_bx && mbz == m->player_bz) {
        cat(out, size, " You are here.");
    }
}

static int d_map(Submenu_Overlay_c* ov, M2Out* o, int fl) {
    mMP_Ovl_c* m = ov->map_ovl;
    char acre[600];
    char town[64];
    char here[48];

    if (!m) {
        return 0;
    }
    map_where(here, sizeof(here), m->player_bx, m->player_bz);
    if (m->sel_bx >= FG_BLOCK_X_NUM || m->sel_bz >= FG_BLOCK_Z_NUM) {
        /* the cursor starts on the player's block, which can lie outside the
         * town grid (no label data there); left / up bring it back in */
        snprintf(o->key, sizeof(o->key), "m2/map/out/%d/%d", m->sel_bx, m->sel_bz);
        pca_text_town_name(town, sizeof(town));
        snprintf(o->say, sizeof(o->say), "%sCursor outside the town grid. You are %s. Move left or up.",
                 (fl & M2_OPEN) ? "Map. " : "", here);
        snprintf(o->ctx, sizeof(o->ctx), "Map of %s. Cursor outside the town grid. You are %s. " K_B " closes.",
                 town[0] ? town : "town", here);
        return 1;
    }
    map_acre_text(m, m->sel_bx, m->sel_bz, acre, sizeof(acre), pca_verbosity() >= 1);
    snprintf(o->key, sizeof(o->key), "m2/map/%d/%d", m->sel_bx, m->sel_bz);
    if (fl & M2_OPEN) {
        /* the cursor opens on the player's acre, whose text already ends in
         * "You are here" */
        pca_text_town_name(town, sizeof(town));
        if (m->sel_bx == m->player_bx && m->sel_bz == m->player_bz) {
            snprintf(o->say, sizeof(o->say), "Map of %s. %s", town[0] ? town : "town", acre);
        } else {
            snprintf(o->say, sizeof(o->say), "Map of %s. You are %s. %s", town[0] ? town : "town", here, acre);
        }
    } else {
        snprintf(o->say, sizeof(o->say), "%s", acre);
    }
    map_acre_text(m, m->sel_bx, m->sel_bz, acre, sizeof(acre), 1);
    snprintf(o->ctx, sizeof(o->ctx),
             "Map. Cursor on %s You are %s. " K_MOVE " move the cursor, " K_B " closes. F reads the acre, G says "
             "where you are, Ctrl+F lists buildings, V lists villager houses.",
             acre, here);
    return 1;
}

/* Hotkeys while the map is focused. */
static int map_action(Submenu_Overlay_c* ov, int action, char* out, int size) {
    mMP_Ovl_c* m = ov->map_ovl;
    char lab[48];
    char here[48];
    char part[256];
    int sel_ok;

    if (!m) {
        return 0;
    }
    sel_ok = m->sel_bx < FG_BLOCK_X_NUM && m->sel_bz < FG_BLOCK_Z_NUM;
    switch (action) {
        case PCA_ACT_LOCATION:
        case PCA_ACT_COORDS:
            acre_label(lab, sizeof(lab), m->sel_bx, m->sel_bz);
            map_where(here, sizeof(here), m->player_bx, m->player_bz);
            snprintf(out, (size_t)size, "Cursor %s. You are %s.", lab, here);
            return 1;
        case PCA_ACT_READ_FACING:
            if (!sel_ok) {
                snprintf(out, (size_t)size, "Cursor outside the town grid.");
                return 1;
            }
            map_acre_text(m, m->sel_bx, m->sel_bz, out, size, 1);
            return 1;
        case PCA_ACT_SCAN_NEARBY: {
            int n = 0;
            out[0] = '\0';
            cat(out, size, "Buildings:");
            for (int bz = 0; bz < FG_BLOCK_Z_NUM; bz++) {
                for (int bx = 0; bx < FG_BLOCK_X_NUM; bx++) {
                    mMP_LabelInfo_c* li = &m->label_info[bz][bx];
                    const char* name = NULL;
                    int shown = -1;
                    acre_label(lab, sizeof(lab), bx, bz);
                    if (li->label_cnt > 0) {
                        if (li->label_no == mMP_LABEL_PLAYER) {
                            name = "Player houses";
                        } else {
                            name = map_building_name(li->label_no);
                            shown = name ? li->label_no : -1;
                        }
                    }
                    if (name) {
                        cat(out, size, "%s %s %s", n ? "," : "", name, lab);
                        n++;
                    }
                    map_kind_buildings(bx, bz, shown, part, sizeof(part));
                    if (part[0]) {
                        cat(out, size, "%s %s %s", n ? "," : "", part, lab);
                        n++;
                    }
                }
            }
            if (n == 0) {
                cat(out, size, " none");
            }
            cat(out, size, ".");
            return 1;
        }
        case PCA_ACT_VILLAGERS: {
            int n = 0;
            out[0] = '\0';
            cat(out, size, "Villager houses:");
            for (int bz = 0; bz < FG_BLOCK_Z_NUM; bz++) {
                for (int bx = 0; bx < FG_BLOCK_X_NUM; bx++) {
                    mMP_LabelInfo_c* li = &m->label_info[bz][bx];
                    int cnt = li->label_cnt > mMP_RESIDENTS_PER_BLOCK_MAX ? mMP_RESIDENTS_PER_BLOCK_MAX : li->label_cnt;
                    if (li->label_no != mMP_LABEL_NPC) {
                        continue;
                    }
                    acre_label(lab, sizeof(lab), bx, bz);
                    for (int i = 0; i < cnt; i++) {
                        if (li->residents[i] == NULL) {
                            continue;
                        }
                        map_resident_text(m, li->residents[i], part, sizeof(part), 0);
                        cat(out, size, "%s %s in %s", n ? "," : "", part, lab);
                        n++;
                    }
                }
            }
            if (n == 0) {
                cat(out, size, " none");
            }
            cat(out, size, ".");
            return 1;
        }
        default:
            return 0;
    }
}

/* ------------------------------------------------------------------------- */
/* Bank and loan repayment                                                   */
/* ------------------------------------------------------------------------- */

static struct {
    int cursor, now, bank;
    int acct0;       /* account balance when the window opened */
    u32 cant_frame;  /* frame of the last "can't" remark */
} s_bank;

/* Menu trigger bits of this frame (the overlay acted on exactly these). */
static u32 menu_trigger(Submenu_Overlay_c* ov) {
    return ov->menu_control.trigger;
}

/* Rate limit for "can't" remarks; returns 1 when one may be spoken now. A
 * fresh press always may (mSM_make_trigger_data arms repeat_timer with 25 on
 * a new trigger and 3 on each auto-repeat); held repeats are throttled. */
static int cant_allowed(Submenu_Overlay_c* ov, u32* last_frame) {
    int fresh = ov->menu_control.repeat_timer > 3;

    if (!fresh && *last_frame != 0 && g_pca.frame - *last_frame < M2_CANT_FRAMES) {
        return 0;
    }
    *last_frame = g_pca.frame;
    return 1;
}

static void bank_state(mBN_Ovl_c* b, char* out, int size) {
    char acct[48], hand[48], amt[48];

    bells(acct, sizeof(acct), b->bank_bell);
    bells(hand, sizeof(hand), b->now_bell);
    bells(amt, sizeof(amt), b->bell);
    out[0] = '\0';
    if (b->now_bell < b->player_bell) {
        cat(out, size, "Deposit %s. ", amt);
    } else if (b->now_bell > b->player_bell) {
        cat(out, size, "Withdraw %s. ", amt);
    } else {
        cat(out, size, "No change. ");
    }
    cat(out, size, "Account %s, on hand %s.", acct, hand);
}

static int d_bank(Submenu_Overlay_c* ov, M2Out* o, int fl) {
    mBN_Ovl_c* b = ov->bank_ovl;
    char state[256], pos[64];

    if (!b) {
        return 0;
    }
    bank_state(b, state, sizeof(state));
    digit_cursor_text(pos, sizeof(pos), b->cursol);
    snprintf(o->key, sizeof(o->key), "m2/bank/%d/%d/%d", b->cursol, b->now_bell, b->bank_bell);
    if (fl & M2_OPEN) {
        snprintf(o->say, sizeof(o->say), "Bank. %s %s.%s", state, pos,
                 pca_verbosity() >= 1 ? " Up deposits, down withdraws, left and right choose the digit, " K_START
                                        " confirms, " K_B " cancels."
                                      : "");
    } else if (b->now_bell != s_bank.now || b->bank_bell != s_bank.bank) {
        snprintf(o->say, sizeof(o->say), "%s", state);
    } else if (b->cursol != s_bank.cursor) {
        snprintf(o->say, sizeof(o->say), "%s", pos);
    } else {
        snprintf(o->say, sizeof(o->say), "%s. %s", pos, state);
    }
    snprintf(o->ctx, sizeof(o->ctx),
             "Bank. %s Selected: %s. Up moves Bells at that digit into the account, down takes them out, left and right "
             "choose the digit, " K_START ", or " K_A " on OK, confirms, " K_B " cancels. B reads the amounts.",
             state, pos);
    if ((fl & M2_OPEN) && !(fl & M2_PEEK)) {
        s_bank.acct0 = b->bank_bell;
    }
    if ((fl & M2_CLOSING) && Common_Get(now_private)) {
        /* OK writes bank_account at once; B leaves it untouched. The result
         * is judged from the account: mBN_bank_ok rewrites now_bell to the
         * wallet alone (bags are rebuilt), so now_bell vs player_bell no
         * longer tells deposit from withdrawal once it has run. */
        long long delta = (long long)b->bank_bell - s_bank.acct0;
        char acct[48];
        bells(acct, sizeof(acct), b->bank_bell);
        o->closing_ok = 1;
        if ((u32)b->bank_bell != Common_Get(now_private)->bank_account) {
            snprintf(o->say, sizeof(o->say), "Cancelled, nothing changed.");
            snprintf(o->key, sizeof(o->key), "m2/bank/cancel");
        } else if (delta != 0) {
            bells(pos, sizeof(pos), delta < 0 ? -delta : delta);
            snprintf(o->say, sizeof(o->say), "%s %s. Account %s.", delta > 0 ? "Deposited" : "Withdrew", pos, acct);
            snprintf(o->key, sizeof(o->key), "m2/bank/done");
        } else {
            o->closing_ok = 0;
        }
    } else if (!(fl & (M2_OPEN | M2_PEEK)) && ov->menu_info[mSM_OVL_BANK].proc_status == mSM_OVL_PROC_PLAY &&
               b->cursol == s_bank.cursor && b->cursol >= 0 && b->cursol < mBN_CUSROL_OK &&
               b->now_bell == s_bank.now && b->bank_bell == s_bank.bank) {
        /* Up / Down refused at a limit (the game only buzzes) */
        u32 trig = menu_trigger(ov);
        if ((trig & (BUTTON_CUP | BUTTON_CDOWN)) &&
            !(trig & (BUTTON_B | BUTTON_START | BUTTON_CLEFT | BUTTON_CRIGHT)) && cant_allowed(ov, &s_bank.cant_frame)) {
            if (trig & BUTTON_CUP) {
                snprintf(o->note, sizeof(o->note), "Can't. %s",
                         b->now_bell <= 0 ? "No Bells on hand to deposit." : "The account is full.");
            } else {
                snprintf(o->note, sizeof(o->note), "Can't. %s",
                         b->bank_bell <= 0 ? "The account is empty." : "You can't carry more Bells.");
            }
        }
    }
    if (!(fl & M2_PEEK)) {
        s_bank.cursor = b->cursol;
        s_bank.now = b->now_bell;
        s_bank.bank = b->bank_bell;
    }
    return 1;
}

static struct {
    int cursor;
    u32 amount;
    u32 cant_frame;
} s_repay;

static void repay_state(mRP_Ovl_c* r, char* out, int size) {
    char pay[48], loan[48], money[48];

    bells(pay, sizeof(pay), r->repay_amount);
    bells(loan, sizeof(loan), r->loan);
    bells(money, sizeof(money), r->money);
    snprintf(out, (size_t)size, "Paying %s. Loan left %s, money left %s.", pay, loan, money);
}

static int d_repay(Submenu_Overlay_c* ov, M2Out* o, int fl) {
    mRP_Ovl_c* r = ov->repay_ovl;
    char state[256], pos[64], max[48];

    if (!r) {
        return 0;
    }
    repay_state(r, state, sizeof(state));
    digit_cursor_text(pos, sizeof(pos), r->cursor_idx);
    bells(max, sizeof(max), r->max_repay);
    snprintf(o->key, sizeof(o->key), "m2/repay/%d/%u", r->cursor_idx, (unsigned)r->repay_amount);
    if (fl & M2_OPEN) {
        snprintf(o->say, sizeof(o->say), "Loan payment. %s You can pay up to %s. %s.%s", state, max, pos,
                 pca_verbosity() >= 1 ? " Up and down change the digit, left and right choose the digit, " K_START
                                        " pays, " K_B " cancels."
                                      : "");
    } else if (r->repay_amount != s_repay.amount) {
        snprintf(o->say, sizeof(o->say), "%s", state);
    } else if (r->cursor_idx != s_repay.cursor) {
        snprintf(o->say, sizeof(o->say), "%s", pos);
    } else {
        snprintf(o->say, sizeof(o->say), "%s. %s", pos, state);
    }
    snprintf(o->ctx, sizeof(o->ctx),
             "Loan payment. %s Maximum %s. Selected: %s. Up and down change the amount at that digit, left and right "
             "choose the digit, " K_START ", or " K_A " on OK, pays, " K_B " cancels. B reads the amounts.",
             state, max, pos);
    if ((fl & M2_CLOSING) && Common_Get(now_private) && r->repay_amount != 0) {
        /* paying writes inventory.loan at once; B leaves it untouched */
        char pay[48], loan[48];
        bells(pay, sizeof(pay), r->repay_amount);
        bells(loan, sizeof(loan), r->loan);
        o->closing_ok = 1;
        if (Common_Get(now_private)->inventory.loan == r->loan) {
            snprintf(o->say, sizeof(o->say), "Paid %s. Loan left %s.", pay, loan);
            snprintf(o->key, sizeof(o->key), "m2/repay/done");
        } else {
            snprintf(o->say, sizeof(o->say), "Cancelled, nothing paid.");
            snprintf(o->key, sizeof(o->key), "m2/repay/cancel");
        }
    } else if (!(fl & (M2_OPEN | M2_PEEK | M2_CLOSING)) &&
               ov->menu_info[mSM_OVL_REPAY].proc_status == mSM_OVL_PROC_PLAY && r->cursor_idx == s_repay.cursor &&
               r->cursor_idx >= 0 && r->cursor_idx < mRP_CURSOR_OK && r->repay_amount == s_repay.amount) {
        /* Up / Down refused at a limit (mRP_move_Play only buzzes) */
        u32 trig = menu_trigger(ov);
        if ((trig & (BUTTON_CUP | BUTTON_CDOWN)) &&
            !(trig & (BUTTON_B | BUTTON_START | BUTTON_CLEFT | BUTTON_CRIGHT)) &&
            cant_allowed(ov, &s_repay.cant_frame)) {
            if (trig & BUTTON_CDOWN) {
                snprintf(o->note, sizeof(o->note), "Can't go lower.");
            } else {
                snprintf(o->note, sizeof(o->note), "Can't go higher. %s is the most you can pay.", max);
            }
        }
    }
    if (!(fl & M2_PEEK)) {
        s_repay.cursor = r->cursor_idx;
        s_repay.amount = r->repay_amount;
    }
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Bulletin board                                                            */
/* ------------------------------------------------------------------------- */

static void post_date(const lbRTC_time_c* t, char* out, int size) {
    if (t->month >= 1 && t->month <= 12 && t->day >= 1 && t->day <= 31) {
        snprintf(out, (size_t)size, "%s %d, %d", s_month_names[t->month - 1], t->day, t->year);
    } else {
        snprintf(out, (size_t)size, "no date");
    }
}

static void notice_post_text(int page, int count, char* out, int size) {
    mNtc_board_post_c* post = Save_GetPointer(noticeboard[page]);
    char date[48];
    char msg[700];

    post_date(&post->post_time, date, sizeof(date));
    game_text(msg, sizeof(msg), post->message, MAIL_BODY_LEN);
    snprintf(out, (size_t)size, "Post %d of %d, %s: %s", page + 1, count, date, msg[0] ? msg : "blank");
}

static int s_nt_mode = 0; /* notice mode seen last frame */

/* Edge state of the board's page flips (see notice_edge). */
static struct {
    int page;         /* post shown last frame, -1 unknown */
    u32 page_frame;   /* frame the shown post (or the mode) last changed */
    u32 edge_frame;   /* frame of the last "Newest post" / "Oldest post" */
    u32 trig;         /* menu trigger last frame (stale check) */
    int rt;
} s_nt_edge = { -1, 0, 0, 0, 0 };

/* A push past the newest or oldest post: mNT_Play_page_read ignores it and
 * plays nothing, so give the edge tone and say which end this is. Directions
 * come from the submenu trigger (main stick, arrow keys; I J K L too, though
 * the board itself ignores the d-pad), which also tells a fresh push from a
 * held repeat. Only a fresh push speaks; holding a direction through several
 * posts ends on the post text alone, with the edge tone at most once a second. */
static void notice_edge(Submenu_Overlay_c* ov, mNT_Ovl_c* n, int count, int prev_mode, int fl, M2Out* o) {
    mSM_Control_c* ctl = &ov->menu_control;
    u32 trig = ctl->trigger;
    int rt = ctl->repeat_timer;
    int stale = trig == s_nt_edge.trig && rt == s_nt_edge.rt;
    int page = n->disp_page;
    int fresh = rt > 3; /* mSM_make_trigger_data: 25 on a new trigger, 3 on repeats */
    int newer, older, hit_newer, hit_older;

    s_nt_edge.trig = trig;
    s_nt_edge.rt = rt;
    if ((fl & M2_OPEN) || page != s_nt_edge.page || n->mode != mNT_PLAY_PAGE_READ || prev_mode != mNT_PLAY_PAGE_READ) {
        s_nt_edge.page = page;
        s_nt_edge.page_frame = g_pca.frame;
        return;
    }
    if ((fl & M2_CLOSING) || stale || count <= 0 || n->now_page != n->disp_page ||
        ov->menu_info[mSM_OVL_NOTICE].proc_status != mSM_OVL_PROC_PLAY ||
        (trig & (BUTTON_A | BUTTON_B | BUTTON_START))) {
        return;
    }
    newer = (trig & (BUTTON_CRIGHT | BUTTON_CUP)) != 0;
    older = (trig & (BUTTON_CLEFT | BUTTON_CDOWN)) != 0;
    hit_newer = newer && n->now_page >= count - 1;
    hit_older = older && n->now_page == 0;
    if (!hit_newer && !hit_older) {
        return;
    }
    if (fresh) {
        if (g_pca.frame - s_nt_edge.edge_frame < 6) {
            return;
        }
    } else if (g_pca.frame - s_nt_edge.edge_frame < M2_CANT_FRAMES ||
               g_pca.frame - s_nt_edge.page_frame < M2_CANT_FRAMES) {
        return;
    }
    s_nt_edge.edge_frame = g_pca.frame;
    pc_access_cue(PC_ACCESS_CUE_EDGE, (trig & BUTTON_CRIGHT) ? 0.6f : (trig & BUTTON_CLEFT) ? -0.6f : 0.0f);
    if (!fresh) {
        /* a held direction repeats the tone only: speech would cut off the
         * post being read (and repeat every second while held) */
        return;
    }
    if (count == 1) {
        snprintf(o->note, sizeof(o->note), "Only post");
    } else {
        snprintf(o->note, sizeof(o->note), "%s post", hit_newer ? "Newest" : "Oldest");
    }
}

static int d_notice(Submenu_Overlay_c* ov, M2Out* o, int fl) {
    mNT_Ovl_c* n = ov->notice_ovl;
    char text[800];
    int count;
    int prev_mode = s_nt_mode;

    if (!n) {
        return 0;
    }
    /* back to reading after a post was thrown out: do not cut that off */
    o->queue = !(fl & M2_OPEN) && n->mode == mNT_PLAY_PAGE_READ && s_nt_mode != mNT_PLAY_PAGE_READ &&
               s_nt_mode != mNT_PLAY_PAGE_MOVE;
    if (!(fl & M2_PEEK)) {
        s_nt_mode = n->mode;
    }
    count = n->page_count;
    if (count > mNtc_BOARD_POST_COUNT) {
        count = mNtc_BOARD_POST_COUNT;
    }
    if (!(fl & M2_PEEK)) {
        notice_edge(ov, n, count, prev_mode, fl, o);
    }
    text[0] = '\0';
    if (n->mode == mNT_PLAY_PAGE_READ) {
        if (count <= 0) {
            snprintf(text, sizeof(text), "No posts. Press " K_A " to write one.");
            snprintf(o->key, sizeof(o->key), "m2/nt/empty");
        } else if (n->disp_page < count) {
            notice_post_text(n->disp_page, count, text, sizeof(text));
            snprintf(o->key, sizeof(o->key), "m2/nt/%d/%d", n->disp_page, count);
        }
    }
    if (fl & M2_OPEN) {
        if (count <= 0) {
            snprintf(o->say, sizeof(o->say), "Bulletin board. %s", text);
        } else {
            snprintf(o->say, sizeof(o->say), "Bulletin board, %d post%s. %s", count, count == 1 ? "" : "s", text);
        }
        if (!o->key[0]) {
            snprintf(o->key, sizeof(o->key), "m2/nt/open");
        }
    } else {
        snprintf(o->say, sizeof(o->say), "%s", text);
    }
    snprintf(o->ctx, sizeof(o->ctx),
             "Bulletin board, %d posts. %s Left and right turn pages, down goes to the oldest post, up to the newest, "
             K_A " writes a new post, " K_B " closes. F reads the post.",
             count, text);
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Town tune                                                                 */
/* ------------------------------------------------------------------------- */

static const char* const s_note_names[16] = {
    "low G", "low A", "low B", "C", "D", "E", "F", "G", "A", "B", "high C", "high D", "high E", "random", "rest", "hold",
};

static const char* note_name(int v) {
    return (v >= 0 && v < 16) ? s_note_names[v] : "unknown";
}

/* "C E G high C, rest hold A B, ..." (groups of four). */
static void tune_text(const u8* melody, char* out, int size) {
    out[0] = '\0';
    for (int i = 0; i < 16; i++) {
        cat(out, size, "%s%s", i == 0 ? "" : (i % 4 == 0 ? ", " : " "), note_name(melody[i]));
    }
}

static struct {
    int cursor, note, obey, menu, cleared, closing;
    u8 melody[16];
} s_ms;

static int d_mscore(Submenu_Overlay_c* ov, M2Out* o, int fl) {
    mMS_Ovl_c* m = ov->mscore_ovl;
    mSM_MenuInfo_c* mi = &ov->menu_info[mSM_OVL_MSCORE];
    char tune[256];
    char state[128];
    int obey, cur, note = -1;
    int all_rest = 1;
    int cleared = s_ms.cleared;

    if (!m) {
        return 0;
    }
    obey = mi->proc_status == mSM_OVL_PROC_OBEY;
    cur = m->cursor_idx;
    tune_text(m->melody, tune, sizeof(tune));
    for (int i = 0; i < 16; i++) {
        if (m->melody[i] != 14) {
            all_rest = 0;
        }
    }
    /* "Yes" in the clear dialog sets every note to rest while the dialog
     * is still shrinking; report it once the editor is back. */
    if (obey && all_rest && memcmp(s_ms.melody, m->melody, 16) != 0) {
        cleared = 1;
    }

    if (obey) {
        const char* yn = m->menu_idx == 0 ? "Yes" : "No";
        snprintf(o->key, sizeof(o->key), "m2/ms/clear/%d", m->menu_idx);
        snprintf(state, sizeof(state), "%s", yn);
        if (!s_ms.obey || (fl & M2_OPEN)) {
            snprintf(o->say, sizeof(o->say), "Clear all notes? %s", yn);
        } else {
            snprintf(o->say, sizeof(o->say), "%s", yn);
        }
    } else if (cur < 0) {
        snprintf(o->key, sizeof(o->key), "m2/ms/intro");
        snprintf(state, sizeof(state), "Playing the tune");
        snprintf(o->say, sizeof(o->say), "Town tune: %s", tune);
    } else if (cur >= 16) {
        snprintf(o->key, sizeof(o->key), "m2/ms/done");
        snprintf(state, sizeof(state), "Done button");
        snprintf(o->say, sizeof(o->say), "Done. Press " K_A " to finish.");
    } else {
        note = m->melody[cur];
        snprintf(o->key, sizeof(o->key), "m2/ms/%d/%d", cur, note);
        snprintf(state, sizeof(state), "Note %d: %s", cur + 1, note_name(note));
        if (cleared) {
            snprintf(o->say, sizeof(o->say), "All notes cleared. %s", state);
            cleared = 0;
        } else if (cur == s_ms.cursor && note != s_ms.note && !(fl & M2_OPEN)) {
            snprintf(o->say, sizeof(o->say), "%s", note_name(note));
        } else {
            snprintf(o->say, sizeof(o->say), "%s", state);
        }
        /* the intro playback just ended: do not cut off the introduction */
        o->queue = s_ms.cursor == -1;
    }
    if (fl & M2_OPEN) {
        char intro[M2_SAY];
        snprintf(intro, sizeof(intro), "Town tune editor. %s.%s", tune,
                 pca_verbosity() >= 1 ? " Left and right move between the 16 notes, up and down change the note, X plays, "
                                        "Y clears all, " K_R " quits without saving, " K_START " finishes."
                                      : "");
        if (cur >= 0) {
            cat(intro, sizeof(intro), " %s", state);
        }
        snprintf(o->say, sizeof(o->say), "%s", intro);
    }
    snprintf(o->ctx, sizeof(o->ctx),
             "Town tune: %s. %s. Left and right move between notes, up and down change the note, X plays the tune, Y "
             "clears all notes, " K_R " quits without saving, " K_START " finishes. F reads the whole tune.",
             tune, state);
    /* R closes straight from the editor (Start goes through "Is this OK?") */
    if ((fl & M2_CLOSING) && (fl & M2_FROM_SELF) && !s_ms.closing) {
        snprintf(o->say, sizeof(o->say), "Left without saving.");
        snprintf(o->key, sizeof(o->key), "m2/ms/quit");
        o->closing_ok = 1;
    }
    if (!(fl & M2_PEEK)) {
        s_ms.cursor = cur;
        s_ms.note = note;
        s_ms.obey = obey;
        s_ms.menu = m->menu_idx;
        s_ms.cleared = cleared;
        s_ms.closing = (fl & M2_CLOSING) != 0;
        memcpy(s_ms.melody, m->melody, 16);
    }
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Birthday                                                                  */
/* ------------------------------------------------------------------------- */

static struct {
    int idx, month, day;
} s_br;

static int d_birthday(Submenu_Overlay_c* ov, M2Out* o, int fl) {
    mBR_Ovl_c* b = ov->birthday_ovl;
    int month, day, idx;
    char date[48], field[96];

    if (!b) {
        return 0;
    }
    month = b->birthday_data[mBR_Ovl_IDX_MONTH];
    day = b->birthday_data[mBR_Ovl_IDX_DAY];
    idx = b->idx;
    snprintf(date, sizeof(date), "%s %d", month_name(month), day);
    if (idx == mBR_Ovl_IDX_MONTH) {
        snprintf(field, sizeof(field), "Month, %s", month_name(month));
    } else if (idx == mBR_Ovl_IDX_DAY) {
        snprintf(field, sizeof(field), "Day, %d", day);
    } else {
        snprintf(field, sizeof(field), "OK, %s. Press " K_A " to confirm.", date);
    }
    snprintf(o->key, sizeof(o->key), "m2/br/%d/%d/%d", idx, month, day);
    if (fl & M2_OPEN) {
        snprintf(o->say, sizeof(o->say), "When's your birthday? %s. %s.%s", date, field,
                 pca_verbosity() >= 1 ? " Up and down change, right or " K_A " moves on, left or " K_B " goes back, "
                                        K_START " confirms."
                                      : "");
    } else if (idx != s_br.idx) {
        snprintf(o->say, sizeof(o->say), "%s", field);
    } else if (month != s_br.month) {
        snprintf(o->say, sizeof(o->say), "%s", day != s_br.day ? date : month_name(month));
    } else if (day != s_br.day) {
        snprintf(o->say, sizeof(o->say), "%d", day);
    } else {
        snprintf(o->say, sizeof(o->say), "Birthday %s. %s", date, field);
    }
    snprintf(o->ctx, sizeof(o->ctx),
             "Birthday entry: %s. Selected: %s. Up and down change the value, right or " K_A " moves to the next "
             "field, left or " K_B " goes back, " K_START " confirms.",
             date, field);
    if (fl & M2_CLOSING) {
        snprintf(o->say, sizeof(o->say), "Birthday set to %s.", date);
        snprintf(o->key, sizeof(o->key), "m2/br/done");
        o->closing_ok = 1;
    }
    if (!(fl & M2_PEEK)) {
        s_br.idx = idx;
        s_br.month = month;
        s_br.day = day;
    }
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Diary privacy question                                                    */
/* ------------------------------------------------------------------------- */

static int d_cpwarning(Submenu_Overlay_c* ov, M2Out* o, int fl) {
    mCW_Ovl_c* c = ov->cpwarning_ovl;
    const char* yn;

    if (!c) {
        return 0;
    }
    yn = c->diary_edit_mode ? "No" : "Yes";
    snprintf(o->key, sizeof(o->key), "m2/cw/%d", c->diary_edit_mode ? 1 : 0);
    if (fl & M2_OPEN) {
        snprintf(o->say, sizeof(o->say), "Do you want to let anyone else see this diary? %s", yn);
    } else {
        snprintf(o->say, sizeof(o->say), "%s", yn);
    }
    snprintf(o->ctx, sizeof(o->ctx),
             "Do you want to let anyone else see this diary? %s selected. Left and right choose, " K_A " confirms.",
             yn);
    if (fl & M2_CLOSING) {
        snprintf(o->say, sizeof(o->say), "%s",
                 c->diary_edit_mode ? "Diary saved and locked." : "Diary saved. Others can read it.");
        snprintf(o->key, sizeof(o->key), "m2/cw/done");
        o->closing_ok = 1;
    }
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Calendar                                                                  */
/* ------------------------------------------------------------------------- */

static const char* const s_event_names[29] = {
    "New Year's Day",
    "Founder's Day",
    "Graduation Day",
    "April Fools' Day",
    "Town Day",
    "Mother's Day",
    "Sale Day",
    "Cherry Blossom Festival",
    "Spring Sports Fair",
    "Nature Day",
    "Spring Cleaning",
    "Father's Day",
    "Fishing Tourney",
    "Groundhog Day",
    "Explorer's Day",
    "Fireworks Show",
    "Meteor Shower",
    "Harvest Moon Festival",
    "Mayor's Day",
    "Officer's Day",
    "Fall Sports Fair",
    "Halloween",
    "Fishing Tourney",
    "Snow Day",
    "Labor Day",
    "Toy Day",
    "New Year's Eve Countdown",
    "Harvest Festival",
    "Birthday",
};

static void event_name(int ev, int owner, char* out, int size) {
    ev &= 0x7F;
    if (ev == 4) {
        char town[48];
        pca_text_town_name(town, sizeof(town));
        snprintf(out, (size_t)size, "%s Day", town[0] ? town : "Town");
    } else if (ev == 28) {
        if (is_own_player(owner)) {
            snprintf(out, (size_t)size, "your birthday");
        } else {
            char name[48];
            player_slot_name(name, sizeof(name), owner);
            snprintf(out, (size_t)size, "%s's birthday", name[0] ? name : "player");
        }
    } else if (ev >= 0 && ev < 29) {
        snprintf(out, (size_t)size, "%s", s_event_names[ev]);
    } else {
        snprintf(out, (size_t)size, "event");
    }
}

static void calendar_ym(int entry, int* year, int* month) {
    const lbRTC_time_c* now = Common_GetPointer(time.rtc_time);
    *year = (int)now->year - 1 + entry / 12;
    *month = entry % 12 + 1;
}

/* "October 2026, this month. 3 events: 2 Fishing Tourney, ..." */
static void calendar_month_text(mCD_Ovl_c* c, int owner, char* out, int size) {
    mCD_month_entry_c* e;
    int year, month;
    int days[lbRTC_MONTHS_MAX], evs[lbRTC_MONTHS_MAX];
    int n = 0, played = 0;
    char name[64];

    out[0] = '\0';
    if (c->_1056 >= mCD_YEARS_SHOWN * lbRTC_MONTHS_MAX) {
        return;
    }
    e = &c->month_entries[c->_1056];
    calendar_ym(c->_1056, &year, &month);
    cat(out, size, "%s %d", month_name(month), year);
    if (c->_1056 == c->_1059) {
        cat(out, size, ", this month");
    }
    for (int i = 0; i < e->_72 && i < lbRTC_MONTHS_MAX; i++) {
        int cell = e->_4A[i][0];
        int day = cell < 37 ? (e->day_data[cell] & 0x1F) : 0;
        int j = n;
        /* insertion sort by day */
        while (j > 0 && days[j - 1] > day) {
            days[j] = days[j - 1];
            evs[j] = evs[j - 1];
            j--;
        }
        days[j] = day;
        evs[j] = e->_4A[i][1];
        n++;
    }
    for (int i = 0; i < 37; i++) {
        if (e->_25[i]) {
            played++;
        }
    }
    if (n == 0) {
        cat(out, size, ". No events.");
    } else {
        cat(out, size, ". %d event%s:", n, n == 1 ? "" : "s");
        for (int i = 0; i < n; i++) {
            event_name(evs[i], owner, name, sizeof(name));
            cat(out, size, "%s %d %s", i ? "," : "", days[i], name);
        }
        cat(out, size, ".");
    }
    if (played > 0 && pca_verbosity() >= 1) {
        cat(out, size, " Played on %d day%s.", played, played == 1 ? "" : "s");
    }
}

/* "Tuesday October 25, today, you played: Fishing Tourney, attended" */
static void calendar_day_text(mCD_Ovl_c* c, int owner, char* out, int size) {
    mCD_month_entry_c* e;
    int year, month, cell, day, nev;
    char name[64];

    out[0] = '\0';
    if (c->_1056 >= mCD_YEARS_SHOWN * lbRTC_MONTHS_MAX || c->_1057 >= 37) {
        return;
    }
    e = &c->month_entries[c->_1056];
    cell = c->_1057;
    day = e->day_data[cell] & 0x1F;
    calendar_ym(c->_1056, &year, &month);
    cat(out, size, "%s %s %d", s_weekday_names[cell % 7], month_name(month), day);
    if (c->day_type == mCD_DAY_CURRENT) {
        cat(out, size, ", today");
    }
    if (e->_25[cell] == 2) {
        cat(out, size, ", went to the event");
    } else if (e->_25[cell] == 1) {
        cat(out, size, ", played");
    }
    nev = c->_1043 > 6 ? 6 : c->_1043;
    if (nev > 0) {
        cat(out, size, ":");
        for (int i = 0; i < nev; i++) {
            event_name(c->_103C[i], owner, name, sizeof(name));
            cat(out, size, "%s %s%s", i ? "," : "", name, (c->_103C[i] & 0x80) ? " (attended)" : "");
        }
        if (nev > 1) {
            cat(out, size, ". Up and down choose an event");
        }
    }
    cat(out, size, ".");
}

static struct {
    int proc, entry, cell, ev;
} s_cd;

static int d_calendar(Submenu_Overlay_c* ov, M2Out* o, int fl) {
    mCD_Ovl_c* c = ov->calendar_ovl;
    int owner = ov->menu_info[mSM_OVL_CALENDAR].data1;
    char text[700];
    char whose[64];

    if (!c) {
        return 0;
    }
    whose[0] = '\0';
    if (!is_own_player(owner)) {
        char name[48];
        player_slot_name(name, sizeof(name), owner);
        if (name[0]) {
            snprintf(whose, sizeof(whose), "%s's ", name);
        }
    }
    text[0] = '\0';
    if (c->move_proc_idx == mCD_MVPL_SELECT) {
        calendar_month_text(c, owner, text, sizeof(text));
        snprintf(o->key, sizeof(o->key), "m2/cd/m/%d", c->_1056);
        snprintf(o->say, sizeof(o->say), "%s", text);
    } else if (c->move_proc_idx == mCD_MVPL_DAY) {
        calendar_day_text(c, owner, text, sizeof(text));
        snprintf(o->key, sizeof(o->key), "m2/cd/d/%d/%d/%d", c->_1056, c->_1057, c->_1042);
        if (s_cd.proc == mCD_MVPL_DAY && s_cd.entry == c->_1056 && s_cd.cell == c->_1057 && s_cd.ev != c->_1042 &&
            c->_1043 > 1 && c->_1042 < 6 && !(fl & M2_OPEN)) {
            char name[64];
            event_name(c->_103C[c->_1042], owner, name, sizeof(name));
            snprintf(o->say, sizeof(o->say), "%s, %d of %d", name, c->_1042 + 1, c->_1043);
        } else {
            snprintf(o->say, sizeof(o->say), "%s", text);
        }
        /* back from the diary: let its closing message finish */
        o->queue = s_cd.proc == mCD_MVPL_ESCAPE || s_cd.proc == mCD_MVPL_ENTRANCE;
    }
    if (fl & M2_OPEN) {
        char intro[M2_SAY];
        snprintf(intro, sizeof(intro), "%sCalendar. %s%s", whose, text,
                 pca_verbosity() >= 1 ? " A and D change the month, " K_A " shows the days, " K_B " closes." : "");
        snprintf(o->say, sizeof(o->say), "%s", intro);
        if (!o->key[0]) {
            snprintf(o->key, sizeof(o->key), "m2/cd/open");
        }
    }
    if (c->move_proc_idx == mCD_MVPL_DAY) {
        snprintf(o->ctx, sizeof(o->ctx),
                 "%sCalendar, day view. %s Left and right move a day, up and down a week, or first through the events "
                 "of a busy day. " K_A " opens the diary for this month, " K_B " goes back to the month view. N lists "
                 "this month's events.",
                 whose, text);
    } else {
        snprintf(o->ctx, sizeof(o->ctx),
                 "%sCalendar, month view. %s A and D change the month, up returns to this month, " K_A " shows the "
                 "days, " K_B " closes.",
                 whose, text);
    }
    if (!(fl & M2_PEEK)) {
        s_cd.proc = c->move_proc_idx;
        s_cd.entry = c->_1056;
        s_cd.cell = c->_1057;
        s_cd.ev = c->_1042;
    }
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Diary                                                                     */
/* ------------------------------------------------------------------------- */

#define DI_LINES_MAX 40
/* Lines in view: mDI_move_cursol_lower stops at top == breaks - 6, i.e. with
 * the last of (breaks + 1) lines at the bottom of a 7-line window. */
#define DI_VISIBLE 7
#define DI_LINE_WIDTH 192

/* Splits diary text into display lines (pixel wrap at 192 like the game). */
static int diary_lines(const u8* text, int len, int* starts, int* lens) {
    int n = 0, width = 0, start = 0;

    for (int i = 0; i < len && n < DI_LINES_MAX; i++) {
        u8 c = text[i];
        int w;
        if (c == CHAR_NEW_LINE) {
            starts[n] = start;
            lens[n] = i - start;
            n++;
            start = i + 1;
            width = 0;
            continue;
        }
        w = mFont_GetCodeWidth(c, TRUE);
        if (width + w > DI_LINE_WIDTH && i > start) {
            starts[n] = start;
            lens[n] = i - start;
            n++;
            start = i;
            width = 0;
        }
        width += w;
    }
    if (n < DI_LINES_MAX && start < len) {
        starts[n] = start;
        lens[n] = len - start;
        n++;
    }
    return n;
}

/* One display line widened to whole words (the game wraps by pixel width,
 * so a line can start or end in the middle of a word). */
static void diary_line_words(const u8* text, int len, const int* starts, const int* lens, int n, int line, char* out,
                             int size) {
    int s, e;

    out[0] = '\0';
    if (line < 0 || line >= n) {
        return;
    }
    s = starts[line];
    e = starts[line] + lens[line];
    while (s > 0 && text[s - 1] != CHAR_SPACE && text[s - 1] != CHAR_NEW_LINE) {
        s--;
    }
    while (e < len && e > 0 && text[e] != CHAR_SPACE && text[e] != CHAR_NEW_LINE && text[e - 1] != CHAR_SPACE &&
           text[e - 1] != CHAR_NEW_LINE) {
        e++;
    }
    game_text(out, size, text + s, e - s);
}

/* Text of display lines [from, from+count): the raw bytes are converted in
 * one piece so words wrapped across lines stay whole. */
static void diary_range_text(const u8* text, const int* starts, const int* lens, int n, int from, int count, char* out,
                             int size) {
    int last = from + count - 1;

    out[0] = '\0';
    if (from < 0 || from >= n || count <= 0) {
        return;
    }
    if (last >= n) {
        last = n - 1;
    }
    game_text(out, size, text + starts[from], starts[last] + lens[last] - starts[from]);
}

static struct {
    int top, mode;
} s_di;

static int d_diary(Submenu_Overlay_c* ov, M2Out* o, int fl) {
    mDI_Ovl_c* d = ov->diary_ovl;
    mSM_MenuInfo_c* mi = &ov->menu_info[mSM_OVL_DIARY];
    int starts[DI_LINES_MAX], lens[DI_LINES_MAX];
    int len, n, top;
    char text[720]; /* speech is capped near 1 KB anyway; long diaries are read by scrolling */
    char title[96];
    char whose[48];

    if (!d || !d->current_entry) {
        return 0;
    }
    len = d->entry_len[mDI_FIELD_BODY];
    if (len < 0) {
        len = 0;
    }
    if (len > mDI_ENTRY_SIZE) {
        len = mDI_ENTRY_SIZE;
    }
    n = diary_lines(d->current_entry->text, len, starts, lens);
    top = d->_18 < 0 ? 0 : d->_18;

    whose[0] = '\0';
    if (!is_own_player(mi->data1)) {
        char name[40];
        player_slot_name(name, sizeof(name), mi->data1);
        if (name[0]) {
            snprintf(whose, sizeof(whose), "%s's ", name);
        }
    }
    snprintf(title, sizeof(title), "%s%s diary%s", whose, month_name(mi->data3 + 1),
             mi->data0 == 1 ? ", read only" : "");

    if (d->move_proc == 0 /* mDI_MOVE_READ */) {
        snprintf(o->key, sizeof(o->key), "m2/di/%d", top);
        if ((fl & M2_OPEN) || s_di.mode != 0) {
            if (n == 0) {
                snprintf(text, sizeof(text), "Empty.");
            } else {
                diary_range_text(d->current_entry->text, starts, lens, n, top, DI_VISIBLE, text, sizeof(text));
            }
            snprintf(o->say, sizeof(o->say), "%s. %d line%s. %s", title, n, n == 1 ? "" : "s", text);
        } else if (top != s_di.top && (top - s_di.top > 1 || s_di.top - top > 1)) {
            /* jumped 10 lines (arrow keys): read the whole new view */
            int last = top + DI_VISIBLE > n ? n : top + DI_VISIBLE;
            diary_range_text(d->current_entry->text, starts, lens, n, top, DI_VISIBLE, text, sizeof(text));
            snprintf(o->say, sizeof(o->say), "Lines %d to %d. %s", top + 1, last, text[0] ? text : "blank");
        } else if (top > s_di.top) {
            /* scrolled down: read the line that came into view at the bottom */
            int line = top + DI_VISIBLE - 1;
            if (line >= n) {
                line = n - 1;
            }
            diary_line_words(d->current_entry->text, len, starts, lens, n, line, text, sizeof(text));
            snprintf(o->say, sizeof(o->say), "%s", text[0] ? text : "blank line");
        } else if (top < s_di.top) {
            diary_line_words(d->current_entry->text, len, starts, lens, n, top, text, sizeof(text));
            snprintf(o->say, sizeof(o->say), "%s", text[0] ? text : "blank line");
        } else {
            diary_range_text(d->current_entry->text, starts, lens, n, top, DI_VISIBLE, text, sizeof(text));
            snprintf(o->say, sizeof(o->say), "%s. %s", title, text[0] ? text : "Empty.");
        }
    } else if (fl & M2_OPEN) {
        snprintf(o->say, sizeof(o->say), "%s.", title);
        snprintf(o->key, sizeof(o->key), "m2/di/open");
    }
    diary_range_text(d->current_entry->text, starts, lens, n, 0, n, text, sizeof(text));
    snprintf(o->ctx, sizeof(o->ctx), "%s, %d lines: %s %s", title, n, text[0] ? text : "Empty.",
             mi->data0 == 1 ? "W and S scroll, the Up and Down arrows jump 10 lines, " K_A ", " K_B " or " K_START
                              " closes."
                            : "W and S scroll, the Up and Down arrows jump 10 lines, " K_A " writes, " K_B " closes.");
    if (!(fl & M2_PEEK)) {
        s_di.top = top;
        s_di.mode = d->move_proc;
    }
    return 1;
}

static int diary_action(Submenu_Overlay_c* ov, int action, char* out, int size) {
    mDI_Ovl_c* d = ov->diary_ovl;
    int starts[DI_LINES_MAX], lens[DI_LINES_MAX];
    int len, n, top;

    if (!d || !d->current_entry) {
        return 0;
    }
    len = d->entry_len[mDI_FIELD_BODY];
    len = len < 0 ? 0 : (len > mDI_ENTRY_SIZE ? mDI_ENTRY_SIZE : len);
    n = diary_lines(d->current_entry->text, len, starts, lens);
    top = d->_18 < 0 ? 0 : d->_18;
    if (action == PCA_ACT_READ_FACING) {
        diary_range_text(d->current_entry->text, starts, lens, n, top, DI_VISIBLE, out, size);
        if (!out[0]) {
            snprintf(out, (size_t)size, "Empty.");
        }
        return 1;
    }
    if (action == PCA_ACT_READ_STANDING) {
        diary_range_text(d->current_entry->text, starts, lens, n, 0, n, out, size);
        if (!out[0]) {
            snprintf(out, (size_t)size, "Empty.");
        }
        return 1;
    }
    if (action == PCA_ACT_LOCATION) {
        snprintf(out, (size_t)size, "Lines %d to %d of %d.", n ? top + 1 : 0, top + DI_VISIBLE > n ? n : top + DI_VISIBLE,
                 n);
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Pattern editor                                                            */
/* ------------------------------------------------------------------------- */

#define DE_POS2TEXEL(x, y) \
    ((((x) & 7) + ((y) & 7) * 8 + ((((x) & 0x18) >> 3) + (((y) & 0x18) >> 3) * 4) * 0x40) >> 1)

static int design_pixel(const mDE_Ovl_c* d, int x, int y) {
    int idx;

    if (x < 0 || x > 31 || y < 0 || y > 31) {
        return 0;
    }
    idx = DE_POS2TEXEL(x, y);
    return (x & 1) ? (d->work_texture.data[idx] & 0x0F) : ((d->work_texture.data[idx] >> 4) & 0x0F);
}

/* Approximate colour name for an RGB value. */
static void colour_base_name(int r, int g, int b, char* out, int size) {
    int mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
    int mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
    int d = mx - mn;
    int l = (mx + mn) / 2;
    int h;
    const char* name;
    const char* prefix = "";

    if (d < 24 || (mx > 0 && d * 100 / mx < 14)) {
        if (l < 40) {
            name = "black";
        } else if (l < 95) {
            name = "dark gray";
        } else if (l < 165) {
            name = "gray";
        } else if (l < 225) {
            name = "light gray";
        } else {
            name = "white";
        }
        snprintf(out, (size_t)size, "%s", name);
        return;
    }
    if (mx == r) {
        h = (60 * (g - b)) / d;
    } else if (mx == g) {
        h = 120 + (60 * (b - r)) / d;
    } else {
        h = 240 + (60 * (r - g)) / d;
    }
    if (h < 0) {
        h += 360;
    }
    if (h < 15 || h >= 345) {
        name = "red";
    } else if (h < 42) {
        name = "orange";
    } else if (h < 68) {
        name = "yellow";
    } else if (h < 90) {
        name = "yellow green";
    } else if (h < 160) {
        name = "green";
    } else if (h < 195) {
        name = "turquoise";
    } else if (h < 255) {
        name = "blue";
    } else if (h < 290) {
        name = "purple";
    } else {
        name = "magenta";
    }
    if (h >= 10 && h < 50 && mx < 175) {
        name = "brown";
    } else if ((h >= 300 || h < 15) && l > 165) {
        name = "pink";
    }
    if (l < 75 && strcmp(name, "brown") != 0) {
        prefix = "dark ";
    } else if (l > 185 && strcmp(name, "pink") != 0) {
        prefix = "light ";
    }
    snprintf(out, (size_t)size, "%s%s", prefix, name);
}

/* Palette entry is see-through (RGB5A3 with alpha 0, as drawn by the game). */
static int design_clear(const mDE_Ovl_c* d, int idx) {
    u16 c;

    if (d->palette_p == NULL) {
        return idx == 0;
    }
    c = d->palette_p[idx];
    return !(c & 0x8000) && ((c >> 12) & 7) == 0;
}

/* Palette entry name; appends the index when another entry shares the name
 * (or always, when verbose). Pens only use 1..15; 0 is named from the
 * palette too because blank pixels can hold it. */
static void design_colour_ex(const mDE_Ovl_c* d, int idx, char* out, int size, int allow_idx) {
    char names[16][32];
    int dup = 0;

    if (idx < 0 || idx > 15) {
        snprintf(out, (size_t)size, "clear");
        return;
    }
    for (int i = 0; i < 16; i++) {
        if (design_clear(d, i)) {
            snprintf(names[i], sizeof(names[i]), "clear");
        } else {
            colour_base_name(d->rgb8_pal[i].r, d->rgb8_pal[i].g, d->rgb8_pal[i].b, names[i], sizeof(names[i]));
        }
    }
    for (int i = 1; i < 16; i++) {
        if (i != idx && strcmp(names[i], names[idx]) == 0) {
            dup = 1;
        }
    }
    if (allow_idx && (dup || pca_verbosity() >= 2)) {
        snprintf(out, (size_t)size, "%s %d", names[idx], idx);
    } else {
        snprintf(out, (size_t)size, "%s", names[idx]);
    }
}

/* Colour of a pixel (the number is added when the name is ambiguous). */
static void design_colour(const mDE_Ovl_c* d, int idx, char* out, int size) {
    design_colour_ex(d, idx, out, size, 1);
}

/* Colour name where the speech already states its number ("Colour 3 red"). */
static void design_colour_bare(const mDE_Ovl_c* d, int idx, char* out, int size) {
    design_colour_ex(d, idx, out, size, 0);
}

static int design_demo(void) {
    return Save_Get(scene_no) == SCENE_START_DEMO3;
}

static const char* design_tool_name(int row, int variant) {
    static const char* const pen[] = { "small pen", "medium pen", "large pen" };
    static const char* const fill[] = { "fill area", "vertical stripes", "horizontal stripes",
                                        "check fill", "polka dots", "fill everything" };
    static const char* const shape[] = { "square outline", "circle outline", "filled square", "filled circle", "line" };
    static const char* const stamp[] = { "heart stamp", "star stamp", "circle stamp", "square stamp" };
    static const char* const face[] = { "face stamp 1", "face stamp 2", "face stamp 3", "face stamp 4", "face stamp 5" };

    switch (row) {
        case 0: return (variant >= 0 && variant < 3) ? pen[variant] : "pen";
        case 1: return (variant >= 0 && variant < 6) ? fill[variant] : "fill";
        case 2: return (variant >= 0 && variant < 5) ? shape[variant] : "shape";
        case 3:
            if (design_demo()) {
                return (variant >= 0 && variant < 5) ? face[variant] : "stamp";
            }
            return (variant >= 0 && variant < 4) ? stamp[variant] : "stamp";
        case 4: return "undo";
        default: return "tool";
    }
}

/* Active tool: main_mode_act + that tool's chosen variant. */
static const char* design_active_tool(const mDE_Ovl_c* d) {
    switch (d->main_mode_act) {
        case mDE_MAIN_MODE_PEN: return design_tool_name(0, d->_6A0);
        case mDE_MAIN_MODE_NURI: return design_tool_name(1, d->_6A1);
        case mDE_MAIN_MODE_WAKU: return design_tool_name(2, d->_6A2);
        case mDE_MAIN_MODE_MARK: return design_tool_name(3, d->_6A3);
        case mDE_MAIN_MODE_UNDO: return "undo";
        default: return "tool";
    }
}

static const char* const s_design_mode_names[mDE_MODE_NUM] = { "Canvas", "Palette", "Grid", "Tools" };

static struct {
    int mode, x, y, pix, colour, row, var, act, grid, pal_cur, pal_no, shape;
    const char* tool; /* design_active_tool() last frame (static string) */
    u8 tex[mNW_DESIGN_TEX_SIZE]; /* work texture last frame (tex_ok) */
    int tex_ok, undo_flag, undone, edits;
} s_de;

/* Pixels of the pattern that differ from last frame's snapshot. */
static int design_changed(const mDE_Ovl_c* d) {
    int n = 0;

    if (!s_de.tex_ok) {
        return 0;
    }
    for (int i = 0; i < mNW_DESIGN_TEX_SIZE; i++) {
        u8 x = d->work_texture.data[i] ^ s_de.tex[i];
        n += ((x & 0xF0) != 0) + ((x & 0x0F) != 0);
    }
    return n;
}

static void design_mode_state(const mDE_Ovl_c* d, char* out, int size) {
    char col[48];

    out[0] = '\0';
    switch (d->mode) {
        case mDE_MODE_MAIN:
            design_colour(d, design_pixel(d, d->cursor_x, d->cursor_y), col, sizeof(col));
            /* "at": a palette number may follow an ambiguous colour name */
            cat(out, size, "%s at %d, %d", col, d->cursor_x + 1, d->cursor_y + 1);
            break;
        case mDE_MODE_PALLET:
            if (d->_6A5 == 0) {
                cat(out, size, "Palette set %d of 16. " K_A " next, " K_B " previous", d->palette_no + 1);
            } else {
                design_colour_bare(d, d->_6A5, col, sizeof(col));
                cat(out, size, "Colour %d: %s%s", d->_6A5, col, d->_6A5 == d->_6A4 ? ", current" : "");
            }
            break;
        case mDE_MODE_GRID:
            cat(out, size, "Grid %s. " K_A " toggles", d->_69D ? "on" : "off");
            break;
        case mDE_MODE_TOOL:
            cat(out, size, "%s", design_tool_name(d->_69F, d->_69E));
            break;
        default:
            break;
    }
}

static void design_summary(const mDE_Ovl_c* d, char* out, int size) {
    char col[48];

    design_colour_bare(d, d->_6A4, col, sizeof(col));
    snprintf(out, (size_t)size, "Tool %s, colour %d %s, palette set %d, grid %s.", design_active_tool(d), d->_6A4, col,
             d->palette_no + 1, d->_69D ? "on" : "off");
}

static int d_design(Submenu_Overlay_c* ov, M2Out* o, int fl) {
    mDE_Ovl_c* d = ov->design_ovl;
    char state[160], col[48], sum[200], name[48], edit[96];
    int pix, mode, changed, undone = s_de.undone, edits = s_de.edits;

    if (!d) {
        return 0;
    }
    mode = d->mode < mDE_MODE_NUM ? d->mode : 0;
    pix = design_pixel(d, d->cursor_x, d->cursor_y);
    design_mode_state(d, state, sizeof(state));
    design_summary(d, sum, sizeof(sum));

    /* stamps, fills, shapes and undo change many pixels, often not the one
     * under the cursor: say how many (mDE_undo flips _6DA on every undo) */
    changed = design_changed(d);
    edit[0] = '\0';
    if (mode == mDE_MODE_MAIN && s_de.tex_ok && !(fl & M2_OPEN)) {
        int act = d->main_mode_act;
        /* fresh presses only: held A repeats the menu trigger every 3 frames
         * (mSM_make_trigger_data), the editor acts on chkTrigger once */
        u32 trig = ov->menu_control.repeat_timer > 3 ? menu_trigger(ov) : 0;
        /* a tool switch also clears _6DA (mDE_main_mode_setup_action) */
        int undo_press = (trig & BUTTON_Y) || ((trig & BUTTON_A) && act == mDE_MAIN_MODE_UNDO);
        if (d->_6DA != s_de.undo_flag && (changed > 0 || undo_press)) {
            if (changed > 0) {
                undone = !undone;
                snprintf(edit, sizeof(edit), "%s, %d pixel%s. ", undone ? "Undone" : "Redone", changed,
                         changed == 1 ? "" : "s");
            } else {
                snprintf(edit, sizeof(edit), "Nothing to undo. ");
            }
        } else if ((trig & BUTTON_A) && (act == mDE_MAIN_MODE_NURI || act == mDE_MAIN_MODE_MARK)) {
            undone = 0;
            if (changed > 0) {
                snprintf(edit, sizeof(edit), "%s, %d pixel%s changed. ", design_active_tool(d), changed,
                         changed == 1 ? "" : "s");
                edit[0] = (char)toupper((unsigned char)edit[0]);
            } else {
                snprintf(edit, sizeof(edit), "No change. ");
            }
        } else if (changed > 0) {
            undone = 0; /* a pen stroke or a shape */
        }
        if (edit[0]) {
            edits++;
        }
    }

    switch (mode) {
        case mDE_MODE_MAIN:
            snprintf(o->key, sizeof(o->key), "m2/de/0/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d", d->cursor_x, d->cursor_y, pix,
                     d->_6A4, d->_69F, d->_69E, d->main_mode_act, d->_69D, d->_69A, edits);
            break;
        case mDE_MODE_PALLET:
            snprintf(o->key, sizeof(o->key), "m2/de/1/%d/%d", d->_6A5, d->palette_no);
            break;
        case mDE_MODE_GRID:
            snprintf(o->key, sizeof(o->key), "m2/de/2/%d", d->_69D);
            break;
        default:
            snprintf(o->key, sizeof(o->key), "m2/de/3/%d/%d", d->_69F, d->_69E);
            break;
    }

    if (fl & M2_OPEN) {
        name[0] = '\0';
        if (!design_demo()) {
            game_text(name, sizeof(name), Common_Get(now_private) ? Common_Get(now_private)->my_org[d->image_no & 7].name
                                                                  : NULL,
                      mNW_ORIGINAL_DESIGN_NAME_LEN);
        }
        snprintf(o->say, sizeof(o->say), "Pattern editor%s%s. 32 by 32. %s %s.%s", name[0] ? ": " : "", name, sum, state,
                 pca_verbosity() >= 1 ? " " K_L " and " K_R " switch between canvas, palette, grid and tools. " K_START
                                        " finishes. F reads the row, Alt+F the column, Ctrl+F the palette, H the tool."
                                      : "");
    } else if (mode != s_de.mode) {
        /* L / R also take the highlighted tool and, when the palette cursor
         * is on a colour, that colour (mDE_move_Play, mDE_move_tool_decide) */
        snprintf(o->say, sizeof(o->say), "%s. ", s_design_mode_names[mode]);
        if (s_de.tool && strcmp(design_active_tool(d), s_de.tool) != 0) {
            cat(o->say, sizeof(o->say), "Tool %s. ", design_active_tool(d));
        }
        if (d->_6A4 != s_de.colour) {
            design_colour_bare(d, d->_6A4, col, sizeof(col));
            cat(o->say, sizeof(o->say), "Colour %d %s. ", d->_6A4, col);
        }
        cat(o->say, sizeof(o->say), "%s", state);
    } else if (mode == mDE_MODE_MAIN) {
        o->say[0] = '\0';
        if (d->_69A && !s_de.shape) {
            cat(o->say, sizeof(o->say), "Start point %d, %d. Move and press " K_A " to draw. ", d->_678 + 1,
                d->_67C + 1);
        } else if (!d->_69A && s_de.shape) {
            /* A draws the shape; B, a tool switch or a mode change only
             * drops the start point (mDE_main_waku_move, setup_action) */
            if (!(menu_trigger(ov) & BUTTON_A)) {
                cat(o->say, sizeof(o->say), "Start point dropped. ");
            } else if (changed > 0) {
                snprintf(edit, sizeof(edit), "Drawn, %d pixel%s changed. ", changed, changed == 1 ? "" : "s");
            } else {
                snprintf(edit, sizeof(edit), "Drawn, no change. ");
            }
        }
        cat(o->say, sizeof(o->say), "%s", edit);
        if (d->_69F != s_de.row || d->_69E != s_de.var || d->main_mode_act != s_de.act) {
            cat(o->say, sizeof(o->say), "%s. ", design_tool_name(d->_69F, d->_69E));
        }
        if (d->_6A4 != s_de.colour) {
            design_colour_bare(d, d->_6A4, col, sizeof(col));
            cat(o->say, sizeof(o->say), "Colour %d %s. ", d->_6A4, col);
        }
        if (d->_69D != s_de.grid) {
            cat(o->say, sizeof(o->say), "Grid %s. ", d->_69D ? "on" : "off");
        }
        if (d->cursor_x != s_de.x || d->cursor_y != s_de.y) {
            cat(o->say, sizeof(o->say), "%s", state);
            if (d->_69A && pca_verbosity() >= 1) {
                int w = d->cursor_x - d->_678, h = d->cursor_y - d->_67C;
                cat(o->say, sizeof(o->say), ", size %d by %d", (w < 0 ? -w : w) + 1, (h < 0 ? -h : h) + 1);
            }
        } else if (pix != s_de.pix && !edit[0]) {
            design_colour(d, pix, col, sizeof(col));
            cat(o->say, sizeof(o->say), "%s", col);
        }
        if (!o->say[0]) {
            snprintf(o->say, sizeof(o->say), "%s", state);
        }
    } else if (mode == mDE_MODE_PALLET && d->palette_no != s_de.pal_no && d->_6A5 == s_de.pal_cur) {
        snprintf(o->say, sizeof(o->say), "Palette set %d", d->palette_no + 1);
    } else {
        snprintf(o->say, sizeof(o->say), "%s", state);
    }
    snprintf(o->ctx, sizeof(o->ctx),
             "Pattern editor, %s mode. %s %s. Canvas: W A S D move, " K_A " paints, " K_B " picks the colour under the "
             "cursor, the Up and Down arrows change colour, J and L change the tool's style, I and K change the tool, "
             "X grid, Y undo. " K_L " and " K_R " change mode. " K_START " finishes. F reads the row, Alt+F the "
             "column, Ctrl+F the palette, H the tool, G the position.",
             s_design_mode_names[mode], sum, state);
    if (!(fl & M2_PEEK)) {
        s_de.mode = mode;
        s_de.x = d->cursor_x;
        s_de.y = d->cursor_y;
        s_de.pix = pix;
        s_de.colour = d->_6A4;
        s_de.row = d->_69F;
        s_de.var = d->_69E;
        s_de.act = d->main_mode_act;
        s_de.grid = d->_69D;
        s_de.pal_cur = d->_6A5;
        s_de.pal_no = d->palette_no;
        s_de.shape = d->_69A;
        s_de.tool = design_active_tool(d);
        memcpy(s_de.tex, d->work_texture.data, sizeof(s_de.tex));
        s_de.tex_ok = 1;
        s_de.undo_flag = d->_6DA;
        s_de.undone = undone;
        s_de.edits = edits;
    }
    return 1;
}

/* Run-length reading of a row (is_col=0) or column of the pattern. */
static void design_line_text(const mDE_Ovl_c* d, int is_col, int n, char* out, int size) {
    char col[48];
    int run = 0, cur = -1;

    out[0] = '\0';
    cat(out, size, "%s %d:", is_col ? "Column" : "Row", n + 1);
    for (int i = 0; i <= 32; i++) {
        int c = -2;
        if (i < 32) {
            c = is_col ? design_pixel(d, n, i) : design_pixel(d, i, n);
        }
        if (c == cur) {
            run++;
            continue;
        }
        if (cur >= 0 && run > 0) {
            size_t cl;
            design_colour(d, cur, col, sizeof(col));
            cl = strlen(col);
            /* "3 of red 2" when the colour name carries its palette number */
            cat(out, size, " %d %s%s,", run, (cl > 0 && col[cl - 1] >= '0' && col[cl - 1] <= '9') ? "of " : "", col);
        }
        cur = c;
        run = 1;
    }
    {
        int len = (int)strlen(out);
        if (len > 0 && out[len - 1] == ',') {
            out[len - 1] = '.';
        }
    }
}

static int design_action(Submenu_Overlay_c* ov, int action, char* out, int size) {
    mDE_Ovl_c* d = ov->design_ovl;
    char col[48];

    if (!d) {
        return 0;
    }
    switch (action) {
        case PCA_ACT_READ_FACING:
            design_line_text(d, 0, d->cursor_y, out, size);
            return 1;
        case PCA_ACT_READ_STANDING:
            design_line_text(d, 1, d->cursor_x, out, size);
            return 1;
        case PCA_ACT_SCAN_NEARBY:
            out[0] = '\0';
            cat(out, size, "Palette set %d:", d->palette_no + 1);
            for (int i = 1; i < 16; i++) {
                design_colour_bare(d, i, col, sizeof(col));
                cat(out, size, "%s %d %s", i > 1 ? "," : "", i, col);
            }
            cat(out, size, ".");
            return 1;
        case PCA_ACT_HELD:
            design_summary(d, out, size);
            return 1;
        case PCA_ACT_LOCATION:
        case PCA_ACT_COORDS:
            design_colour(d, design_pixel(d, d->cursor_x, d->cursor_y), col, sizeof(col));
            snprintf(out, (size_t)size, "Column %d, row %d, of 32. %s.", d->cursor_x + 1, d->cursor_y + 1, col);
            return 1;
        default:
            return 0;
    }
}

/* ------------------------------------------------------------------------- */
/* Tag-cursor overlays: memory-card letters / patterns, GBA transfer         */
/* ------------------------------------------------------------------------- */

/* Option labels per mTG_TYPE_* (m_tag_ovl.c mTG_label_table, '|' separated). */
static const char* const s_tag_options[] = {
    NULL,                                     /* NONE */
    "Grab|Drop|Quit",                         /* FIELD_DEFAULT */
    "Grab|Drop|Bury|Quit",                    /* FIELD_DEFAULT_BURY */
    "Grab|Write Letter|Drop|Quit",            /* FIELD_LETTER */
    "Grab|Write Letter|Drop|Bury|Quit",       /* FIELD_LETTER_BURY */
    "Grab|Open|Drop|Quit",                    /* FIELD_HUKUBUKURO */
    "Grab|Open|Drop|Bury|Quit",               /* FIELD_HUKUBUKURO_BURY */
    "Grab|Release|Quit",                      /* FIELD_RELEASE */
    "Grab|Quit",                              /* CATCH_ITEM */
    "Grab|Drop|Plant|Quit",                   /* FIELD_PLANT */
    "Grab|Plant|Quit",                        /* FIELD_PLANT_JOB */
    "Grab|Open|Quit",                         /* PRESENT_ITEM */
    "Grab|Drop|Quit",                         /* ROOM_DEFAULT */
    "Grab|Drop|Put on Wall|Quit",             /* ROOM_WALL */
    "Grab|Drop|Spread on Floor|Quit",         /* ROOM_CARPET */
    "Grab|Write Letter|Drop|Quit",            /* ROOM_LETTER */
    "Grab|Open|Drop|Quit",                    /* ROOM_HUKUBUKURO */
    "Grab|Write Letter|Quit",                 /* OTHER_LETTER */
    "Grab|Open|Quit",                         /* OTHER_HUKUBUKURO */
    "Read|Grab|Throw Away|Quit",              /* DEF_RMAIL */
    "Read|Grab|Quit",                         /* ROOM_RMAIL */
    "Read|Grab|Present|Quit",                 /* DEF_RMAIL_PRE */
    "Rewrite|Grab|Throw Away|Quit",           /* DEF_SMAIL */
    "Rewrite|Grab|Quit",                      /* ROOM_SMAIL */
    "Rewrite|Grab|Present|Quit",              /* DEF_SMAIL_PRE */
    "Yes|Quit",                               /* DUMP_MAIL */
    "100|1000|10000|30000|Quit",              /* MONEY_SACK (dynamic in game) */
    "Give|Quit",                              /* QUEST_ITEM */
    "Sell|Quit",                              /* SELL_ITEM */
    "Give|Quit",                              /* GIVE_ITEM */
    "Send|Quit",                              /* SEND_MAIL */
    "Grab All|Grab One|Drop|Quit",            /* FIELD_TICKET */
    "Grab All|Grab One|Drop|Bury|Quit",       /* FIELD_TICKET_BURY */
    "Grab All|Grab One|Drop|Quit",            /* ROOM_TICKET */
    "Grab All|Grab One|Quit",                 /* CATCH_TICKET */
    "Put Away|Quit",                          /* PUTIN_ITEM */
    "Give|Quit",                              /* SHRINE_ITEM */
    "Grab|Give Away|Set Price|Display|Quit",  /* HANIWA_ITEM */
    "Give Away|Set Price|Display",            /* HANIWA_PUT_ITEM */
    "Price",                                  /* HANIWA_PRICE */
    "Take it|Quit",                           /* HANIWA_GET_ITEM */
    "Order|Quit",                             /* ORDER_ITEM */
    "Quit|Delete",                            /* CP_DELETE */
    "No|Yes",                                 /* CP_DELETE2 */
    "Throw All Away|Quit",                    /* FIELD_MAIL_MARK */
    "Yes|Quit",                               /* DUMP_MAIL_MARK_CONF */
    "Copy All|Throw All Away|Quit",           /* FIELD_MAIL_MARK2 */
    "Swap|Throw All Away|Quit",               /* CPACK_MAIL_MARK */
    "Sell All|Quit",                          /* SELL_ALL_ITEM */
    "Listen|Take out|Quit",                   /* MUSIC_SELECT */
    "Take out all|Quit",                      /* MUSIC_SELECT_MANY */
    "Grab All|Grab|Release|Quit",             /* FIELD_WISP */
    "Grab All|Grab|Quit",                     /* CATCH_WISP */
    "Give|Quit",                              /* TAG_HAND_OVER_CURATOR */
    "Use|Quit",                               /* TAG_NW_SELECT */
    "Grab|Use|Drop|Quit",                     /* TAG_NW_MY_ROOM */
    "Grab|Use|Quit",                          /* TAG_NW_OT_ROOM */
    "Grab|Use|Drop|Quit",                     /* TAG_NW_UG_ROOM */
    "Use on Clothes|Use on Umbrella|Use on Walls|Use on Floor|Quit", /* TAG_NW_MR_SEL_STICK */
    "Use on Clothes|Use on Umbrella|Quit",    /* TAG_NW_OR_SEL_STICK */
    "Drop as Clothes|Drop as Umbrella|Quit",  /* TAG_NW_SEL_PUT */
    "Basic Paste|Mix it up|Quit",             /* TAG_NW_SEL_STK_PATTERN */
    "Remove|Quit",                            /* TAG_REMOVE */
    "Drop All|Quit",                          /* TAG_PUT_ALL */
    "That's Fine|Never mind",                 /* TAG_PUT_CHK */
    "Grab|Grab One|Write Letter|Drop|Quit",   /* FIELD_LETTERS */
    "Grab|Grab One|Write Letter|Drop|Bury|Quit", /* FIELD_LETTERS_BURY */
    "Grab|Grab One|Write Letter|Drop|Quit",   /* ROOM_LETTERS */
    "Grab|Grab One|Write Letter|Quit",        /* OTHER_LETTERS */
    "Swap|Quit",                              /* CHANGE_ORIGINAL */
    "Grab|Throw Away|Quit",                   /* TAISOU_CARD */
    "Yes|Quit",                               /* DUMP_ITEM */
    "Grab|Erect|Throw Away|Quit",             /* FIELD_SIGN */
    "Grab|Let Go|Quit",                       /* FIELD_BALLOON */
    "Swap|Quit",                              /* TAG_NW_SELECT_CHANGE */
    "Drop|Quit",                              /* TAG_NW_SELECT_PUT */
    NULL,                                     /* 76 (unused) */
    "Give|Quit",                              /* TAG_PASSWORD_ITEM */
};
#define TAG_OPTION_TYPES ((int)(sizeof(s_tag_options) / sizeof(s_tag_options[0])))

static const char* tag_prompt(int type) {
    switch (type) {
        case mTG_TYPE_DUMP_MAIL:
        case mTG_TYPE_DUMP_MAIL_MARK_CONF:
        case mTG_TYPE_DUMP_ITEM:
            return "Throw it out? ";
        case mTG_TYPE_TAG_PUT_CHK:
            return "You'll lose that design. ";
        case mTG_TYPE_CP_DELETE2:
            return "Delete? ";
        default:
            return "";
    }
}

/* Option `row` of a popup type; returns the number of options. */
static int tag_option(int type, int row, char* out, int size) {
    const char* s;
    int n = 0;

    if (out && size > 0) {
        out[0] = '\0';
    }
    if (type <= 0 || type >= TAG_OPTION_TYPES || s_tag_options[type] == NULL) {
        return 0;
    }
    s = s_tag_options[type];
    while (*s) {
        const char* e = strchr(s, '|');
        int len = e ? (int)(e - s) : (int)strlen(s);
        if (n == row && out && size > 0) {
            snprintf(out, (size_t)size, "%.*s", len, s);
        }
        n++;
        if (!e) {
            break;
        }
        s = e + 1;
    }
    return n;
}

static void tag_option_list(int type, char* out, int size) {
    char opt[48];
    int n = tag_option(type, 0, NULL, 0);

    out[0] = '\0';
    for (int i = 0; i < n; i++) {
        tag_option(type, i, opt, sizeof(opt));
        cat(out, size, "%s%s", i ? ", " : "", opt);
    }
}

/* Tag cursor tables: column / row counts (m_tag_ovl.c mTG_table_data) and names. */
static const struct {
    s8 cols, rows;
    const char* name;
} s_tag_tables[] = {
    { 5, 3, "Pockets" },              /* ITEM */
    { 2, 5, "Your letters" },         /* MAIL */
    { 1, 1, "Wallet" },               /* MONEY */
    { 1, 1, "You" },                  /* PLAYER */
    { 1, 1, "Background" },           /* BG */
    { 2, 5, "Mailbox" },              /* MBOX */
    { 4, 1, "Gyroid" },               /* HANIWA */
    { 8, 5, "Collection" },           /* COLLECT */
    { 1, 3, "Page tabs" },            /* WCHANGE */
    { 4, 5, "Stored letters" },       /* CPMAIL */
    { 1, 8, "Folder tab" },           /* CPMAIL_WC */
    { 1, 1, "Folder name" },          /* CPMAIL_TI */
    { 1, 3, "Card editor" },          /* CPEDIT */
    { 1, 1, "Done" },                 /* CPEDIT_END */
    { 1, 7, "Catalog" },              /* CATALOG */
    { 1, 9, "Catalog tabs" },         /* CATALOG_WC */
    { 11, 5, "Songs" },               /* MUSIC_MAIN */
    { 2, 4, "Your patterns" },        /* NEEDLEWORK */
    { 3, 4, "Card patterns" },        /* CPORIGINAL */
    { 1, 1, "Inventory tab" },        /* INVENTORY_WC_ORG */
    { 2, 4, "Your patterns" },        /* CPORIGINAL_NW */
    { 1, 8, "Folder tab" },           /* CPORIGINAL_WC */
    { 1, 1, "Folder name" },          /* CPORIGINAL_TI */
    { 4, 2, "Game Boy patterns" },    /* GBA */
    { 2, 4, "Your patterns" },        /* GBA_NW */
    { 1, 1, "e-Reader pattern" },     /* CARD */
    { 2, 4, "Your patterns" },        /* CARD_NW */
};
#define TAG_TABLES ((int)(sizeof(s_tag_tables) / sizeof(s_tag_tables[0])))

/* Name of the open memory-card folder ("" if none). */
static void tag_folder_name(Submenu_Overlay_c* ov, int type, char* out, int size, int* folder_out) {
    int folder = -1;

    out[0] = '\0';
    if (type == mSM_OVL_CPMAIL && ov->cpmail_ovl && ov->cpmail_ovl->card_mail) {
        folder = ov->cpmail_ovl->page_order[0];
        if (folder >= 0 && folder < mCD_KEEP_MAIL_PAGE_COUNT) {
            game_text(out, size, ov->cpmail_ovl->card_mail->folder_names[folder], mCD_KEEP_MAIL_FOLDER_NAME_LEN);
        }
    } else if (type == mSM_OVL_CPORIGINAL && ov->cporiginal_ovl && ov->cporiginal_ovl->card_original) {
        folder = ov->cporiginal_ovl->page_order[0];
        if (folder >= 0 && folder < mCD_KEEP_ORIGINAL_PAGE_COUNT) {
            game_text(out, size, ov->cporiginal_ovl->card_original->folder_names[folder],
                      mCD_KEEP_ORIGINAL_FOLDER_NAME_LEN);
        }
    }
    if (folder >= 0 && !out[0]) {
        snprintf(out, (size_t)size, "folder %d", folder + 1);
    }
    if (folder_out) {
        *folder_out = folder;
    }
}

/* "Folder 1" for a default name ("folder 1"), "Folder Gifts" otherwise;
 * "" without a folder. */
static void tag_folder_phrase(const char* folder, char* out, int size) {
    out[0] = '\0';
    if (!folder[0]) {
        return;
    }
    if (strncmp(folder, "folder", 6) == 0 || strncmp(folder, "Folder", 6) == 0) {
        snprintf(out, (size_t)size, "F%s", folder + 1);
    } else {
        snprintf(out, (size_t)size, "Folder %s", folder);
    }
}

static int tag_hand_holding(Submenu_Overlay_c* ov) {
    mHD_Ovl_c* h = ov->hand_ovl;

    if (!h) {
        return 0;
    }
    return h->info.item != EMPTY_NO || !mMl_check_not_used_mail(&h->info.mail);
}

/* Identity of what the hand holds (a swap keeps holding but changes it). */
static u32 tag_hand_sig(Submenu_Overlay_c* ov) {
    mHD_Ovl_c* h = ov->hand_ovl;
    const u8* p;
    u32 sig = 2166136261u;

    if (!h) {
        return 0;
    }
    p = (const u8*)&h->info.mail;
    for (int i = 0; i < (int)sizeof(Mail_c); i++) {
        sig = (sig ^ p[i]) * 16777619u;
    }
    return sig ^ h->info.item;
}

/* X multi-select mark of a slot (the bitfield each table uses in
 * mTG_mark_bitfield_set). */
static int tag_slot_marked(Submenu_Overlay_c* ov, int table, int idx) {
    if (idx < 0 || idx > 31) {
        return 0;
    }
    switch (table) {
        case mTG_TABLE_MAIL:
            return ov->inventory_ovl && idx < 16 && ((ov->inventory_ovl->mail_mark_bitfield2 >> idx) & 1);
        case mTG_TABLE_CPMAIL:
            return ov->cpmail_ovl && ((ov->cpmail_ovl->mark_bitfield >> idx) & 1);
        case mTG_TABLE_NEEDLEWORK:
        case mTG_TABLE_CPORIGINAL_NW:
        case mTG_TABLE_GBA_NW:
        case mTG_TABLE_CARD_NW:
            return ov->needlework_ovl && idx < 16 && ((ov->needlework_ovl->mark_flg >> idx) & 1);
        case mTG_TABLE_CPORIGINAL:
            return ov->cporiginal_ovl && idx < 16 && ((ov->cporiginal_ovl->mark_flg >> idx) & 1);
        case mTG_TABLE_GBA:
        case mTG_TABLE_CARD:
            return ov->gba_ovl && idx < 16 && ((ov->gba_ovl->mark_flg >> idx) & 1);
        default:
            return 0;
    }
}

/* Folder tab row: "Folder tab 3: Gifts, open". The game only fills the tag
 * strings for named folders other than the open one, so read the card. */
static void tag_folder_tab_text(Submenu_Overlay_c* ov, int table, int row, char* out, int size) {
    char name[48];
    int open = 0;

    name[0] = '\0';
    if (table == mTG_TABLE_CPMAIL_WC && ov->cpmail_ovl) {
        if (ov->cpmail_ovl->card_mail && row >= 0 && row < mCD_KEEP_MAIL_PAGE_COUNT) {
            game_text(name, sizeof(name), ov->cpmail_ovl->card_mail->folder_names[row], mCD_KEEP_MAIL_FOLDER_NAME_LEN);
        }
        open = ov->cpmail_ovl->page_order[0] == row;
    } else if (table == mTG_TABLE_CPORIGINAL_WC && ov->cporiginal_ovl) {
        if (ov->cporiginal_ovl->card_original && row >= 0 && row < mCD_KEEP_ORIGINAL_PAGE_COUNT) {
            game_text(name, sizeof(name), ov->cporiginal_ovl->card_original->folder_names[row],
                      mCD_KEEP_ORIGINAL_FOLDER_NAME_LEN);
        }
        open = ov->cporiginal_ovl->page_order[0] == row;
    }
    snprintf(out, (size_t)size, "Folder tab %d%s%s%s", row + 1, name[0] ? ": " : "", name[0] ? name : ", unnamed",
             open ? ", open" : ". " K_A " opens it");
}

/* Cursor slot description: "Stored letters 3: Bob from Alice". `content`
 * (optional) receives just the thing in the slot ("Bob from Alice"). */
static void tag_slot_text(Submenu_Overlay_c* ov, int type, mTG_tag_c* t, char* out, int size, char* content,
                          int csize) {
    char s0[64], s1[64], s2[64], folder[48];
    int table = t->table;
    int cols = 1, rows = 1, idx;
    const char* name = "Item";

    if (content && csize > 0) {
        content[0] = '\0';
    }
    if (table >= 0 && table < TAG_TABLES) {
        cols = s_tag_tables[table].cols;
        rows = s_tag_tables[table].rows;
        name = s_tag_tables[table].name;
    }
    idx = t->tag_col + t->tag_row * cols;
    out[0] = '\0';
    if (table == mTG_TABLE_CPMAIL_TI || table == mTG_TABLE_CPORIGINAL_TI) {
        tag_folder_name(ov, type, folder, sizeof(folder), NULL);
        snprintf(out, (size_t)size, "Folder name: %s, " K_A " renames it", folder[0] ? folder : "none");
        return;
    }
    if (table == mTG_TABLE_CPMAIL_WC || table == mTG_TABLE_CPORIGINAL_WC) {
        tag_folder_tab_text(ov, table, t->tag_row, out, size);
        return;
    }
    game_text(s0, sizeof(s0), t->str0, mTG_TAG_SEL_STRING_LEN);
    game_text(s1, sizeof(s1), t->str1, mTG_TAG_SEL_STRING_LEN);
    game_text(s2, sizeof(s2), t->str2, mTG_TAG_SEL_STRING_LEN);
    if (cols * rows > 1) {
        cat(out, size, "%s %d", name, idx + 1);
    } else {
        cat(out, size, "%s", name);
    }
    if (s0[0] || s1[0] || s2[0]) {
        char thing[200];
        thing[0] = '\0';
        if (s0[0]) {
            cat(thing, sizeof(thing), "%s", s0);
        }
        if (s1[0]) {
            cat(thing, sizeof(thing), "%s%s", thing[0] ? " " : "", s1);
        }
        if (s2[0]) {
            cat(thing, sizeof(thing), "%s%s", thing[0] ? " " : "", s2);
        }
        cat(out, size, ": %s", thing);
        if (content && csize > 0) {
            snprintf(content, (size_t)csize, "%s", thing);
        }
    } else if (table != mTG_TABLE_INVENTORY_WC_ORG) {
        cat(out, size, ": empty");
    }
    if (tag_slot_marked(ov, table, idx)) {
        cat(out, size, ", marked");
    }
}

static struct {
    int level, ptype, prow, folder;
    int hold_ann;       /* holding state last announced at the cursor level */
    u32 hold_sig;       /* identity of the held thing when announced */
    char content[200];  /* slot content at the cursor last frame (what a grab picks up) */
    char held[200];     /* what the hand holds, "" when empty or unknown */
    char slot[256];
} s_tg;

static const char* tag_overlay_title(Submenu_Overlay_c* ov, int type) {
    switch (type) {
        case mSM_OVL_CPMAIL: return "Letter storage on the memory card";
        case mSM_OVL_CPORIGINAL: return "Pattern storage on the memory card";
        case mSM_OVL_GBA:
            return ov->menu_info[mSM_OVL_GBA].data0 == 4 ? "e-Reader card patterns" : "Game Boy Advance pattern transfer";
        default: return "Storage";
    }
}

static int d_tagged(Submenu_Overlay_c* ov, int type, M2Out* o, int fl) {
    mTG_Ovl_c* tg = ov->tag_ovl;
    mSM_MenuInfo_c* mi = &ov->menu_info[type];
    char slot[256], folder[48], fphrase[64], opt[64], list[256], content[200], held[200];
    int level, sel, ret, folder_no = -1, hold, busy = 0;
    u32 sig;

    /* the overlay switches the tag cursor to its own table on its first PLAY
     * frame (open_flag); before that the cursor still describes the parent */
    if (!tg || !mi->open_flag) {
        return 0;
    }
    if (type == mSM_OVL_CPMAIL) {
        if (!ov->cpmail_ovl) {
            return 0;
        }
        busy = ov->cpmail_ovl->page_move_timer != 0;
    } else if (type == mSM_OVL_CPORIGINAL) {
        if (!ov->cporiginal_ovl) {
            return 0;
        }
        busy = ov->cporiginal_ovl->timer != 0;
    } else if (type == mSM_OVL_GBA && !ov->gba_ovl) {
        return 0;
    }
    sel = tg->sel_tag_idx;
    ret = tg->ret_tag_idx;
    level = sel;
    if (ret < sel) {
        level = ret < 0 ? 0 : ret;
    }
    tag_folder_name(ov, type, folder, sizeof(folder), &folder_no);
    tag_folder_phrase(folder, fphrase, sizeof(fphrase));
    hold = tag_hand_holding(ov);
    sig = hold ? tag_hand_sig(ov) : 0;

    if (sel < 0 || level < 0 || level >= mTG_TAG_NUM || busy) {
        /* inactive or a folder is flipping: stay quiet */
        if (fl & M2_OPEN) {
            snprintf(o->say, sizeof(o->say), "%s.", tag_overlay_title(ov, type));
            snprintf(o->key, sizeof(o->key), "m2/tg/open/%d", type);
        }
        return 1;
    }

    tag_slot_text(ov, type, &tg->tags[0], slot, sizeof(slot), content, sizeof(content));
    /* what the hand holds: the slot content seen just before the grab */
    snprintf(held, sizeof(held), "%s", hold ? s_tg.held : "");
    if (level == 0 && hold && (!s_tg.hold_ann || sig != s_tg.hold_sig)) {
        snprintf(held, sizeof(held), "%s", s_tg.content);
    }
    if (level == 0) {
        snprintf(o->key, sizeof(o->key), "m2/tg/%d/%d/%d/%d/%d/%08x/%.150s", type, tg->tags[0].table,
                 tg->tags[0].tag_col, tg->tags[0].tag_row, hold, (unsigned)sig, slot);
        o->say[0] = '\0';
        if (!(fl & M2_OPEN)) {
            if (folder_no != s_tg.folder && fphrase[0]) {
                cat(o->say, sizeof(o->say), "%s. ", fphrase);
            }
            /* a grab (L, or Grab in the popup) takes what was in the slot the
             * cursor showed; a swap keeps holding but changes the thing */
            if (hold && (!s_tg.hold_ann || sig != s_tg.hold_sig)) {
                if (held[0]) {
                    cat(o->say, sizeof(o->say), "Holding %s. ", held);
                } else {
                    cat(o->say, sizeof(o->say), "Holding. ");
                }
            } else if (!hold && s_tg.hold_ann) {
                cat(o->say, sizeof(o->say), "Put down. ");
            }
        }
        cat(o->say, sizeof(o->say), "%s", slot);
    } else {
        mTG_tag_c* t = &tg->tags[level];
        int n = tag_option(t->type, t->tag_row, opt, sizeof(opt));
        snprintf(o->key, sizeof(o->key), "m2/tg/p/%d/%d/%d/%d", type, level, t->type, t->tag_row);
        if (n <= 0) {
            snprintf(o->say, sizeof(o->say), "Menu");
        } else if (level != s_tg.level || t->type != s_tg.ptype || (fl & M2_OPEN)) {
            tag_option_list(t->type, list, sizeof(list));
            snprintf(o->say, sizeof(o->say), "%s%s. %s", tag_prompt(t->type), list, opt);
        } else {
            snprintf(o->say, sizeof(o->say), "%s, %d of %d", opt, t->tag_row + 1, n);
        }
    }
    if (fl & M2_OPEN) {
        char intro[M2_SAY];
        snprintf(intro, sizeof(intro), "%s.%s%s%s %s", tag_overlay_title(ov, type), fphrase[0] ? " " : "", fphrase,
                 fphrase[0] ? "." : "", o->say);
        snprintf(o->say, sizeof(o->say), "%s", intro);
    }
    {
        char holdtxt[220];
        holdtxt[0] = '\0';
        if (hold) {
            snprintf(holdtxt, sizeof(holdtxt), " Holding %s.", held[0] ? held : "something");
        }
        snprintf(o->ctx, sizeof(o->ctx),
                 "%s.%s%s%s %s.%s " K_MOVE " move, " K_A " opens the options for the selected slot, " K_L " grabs or "
                 "puts down, X marks, %s" K_B " or " K_START " finishes and asks to save.",
                 tag_overlay_title(ov, type), fphrase[0] ? " " : "", fphrase, fphrase[0] ? "." : "", slot,
                 holdtxt, type == mSM_OVL_GBA ? "" : K_R " opens the next folder, ");
    }
    if (!(fl & M2_PEEK)) {
        s_tg.level = level;
        s_tg.ptype = level > 0 ? tg->tags[level].type : 0;
        s_tg.prow = level > 0 ? tg->tags[level].tag_row : 0;
        s_tg.folder = folder_no;
        if (level == 0) {
            /* holding edges are spoken at the cursor level only, so one that
             * happened under a closing popup is still announced */
            s_tg.hold_ann = hold;
            s_tg.hold_sig = sig;
            snprintf(s_tg.content, sizeof(s_tg.content), "%s", content);
            snprintf(s_tg.held, sizeof(s_tg.held), "%s", held);
        }
        snprintf(s_tg.slot, sizeof(s_tg.slot), "%s", slot);
    }
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Gyroid message board, memory-card editor stub                             */
/* ------------------------------------------------------------------------- */

static int d_hboard(Submenu_Overlay_c* ov, M2Out* o, int fl) {
    mSM_MenuInfo_c* mi = &ov->menu_info[mSM_OVL_HBOARD];
    char msg[400];
    int home = mi->data1;

    msg[0] = '\0';
    if (home >= 0 && home < PLAYER_NUM) {
        game_text(msg, sizeof(msg), Save_Get(homes[home]).haniwa.message, HANIWA_MESSAGE_LEN);
    }
    snprintf(o->ctx, sizeof(o->ctx), "Gyroid message for visitors: %s", msg[0] ? msg : "blank");
    if (mi->proc_status == mSM_OVL_PROC_MOVE && mi->next_proc_status == mSM_OVL_PROC_END) {
        /* editor finished, the board slides away */
        snprintf(o->say, sizeof(o->say), "Gyroid message saved: %s", msg[0] ? msg : "blank");
        snprintf(o->key, sizeof(o->key), "m2/hb/saved");
        o->closing_ok = 1;
        o->queue = 1; /* after the editor's own "Done" */
    }
    /* HBOARD is this module's alone (pca_editor_handles excludes it). On
     * open it puts the EDITOR on top within a frame, which the editor module
     * narrates (message, C, F1), so stay quiet until the board slides out. */
    (void)fl;
    return 1;
}

static int d_cpedit(Submenu_Overlay_c* ov, M2Out* o, int fl) {
    (void)ov;
    /* an empty stub in the game (no input handling, never opened) */
    snprintf(o->say, sizeof(o->say), "Memory card editor.");
    snprintf(o->ctx, sizeof(o->ctx), "Memory card editor. Nothing to edit here.");
    snprintf(o->key, sizeof(o->key), "m2/ce");
    (void)fl;
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Dispatch                                                                  */
/* ------------------------------------------------------------------------- */

static const char* ovl_name(int type) {
    switch (type) {
        case mSM_OVL_HBOARD: return "gyroid message board";
        case mSM_OVL_MAP: return "map";
        case mSM_OVL_NOTICE: return "bulletin board";
        case mSM_OVL_REPAY: return "loan payment";
        case mSM_OVL_MSCORE: return "town tune";
        case mSM_OVL_BIRTHDAY: return "birthday";
        case mSM_OVL_CPMAIL: return "letter storage";
        case mSM_OVL_CPWARNING: return "diary privacy";
        case mSM_OVL_CPEDIT: return "memory card editor";
        case mSM_OVL_BANK: return "bank";
        case mSM_OVL_CPORIGINAL: return "pattern storage";
        case mSM_OVL_DESIGN: return "pattern editor";
        case mSM_OVL_GBA: return "pattern transfer";
        case mSM_OVL_DIARY: return "diary";
        case mSM_OVL_CALENDAR: return "calendar";
        default: return "menu";
    }
}

int pca_menu2_handles(int menu_type) {
    switch (menu_type) {
        case mSM_OVL_HBOARD:
        case mSM_OVL_MAP:
        case mSM_OVL_NOTICE:
        case mSM_OVL_REPAY:
        case mSM_OVL_MSCORE:
        case mSM_OVL_BIRTHDAY:
        case mSM_OVL_CPMAIL:
        case mSM_OVL_CPWARNING:
        case mSM_OVL_CPEDIT:
        case mSM_OVL_BANK:
        case mSM_OVL_CPORIGINAL:
        case mSM_OVL_DESIGN:
        case mSM_OVL_GBA:
        case mSM_OVL_DIARY:
        case mSM_OVL_CALENDAR:
            return 1;
        default:
            return 0;
    }
}

/* Fills `o` for an overlay type; returns 0 when its data is not ready yet. */
static int describe(Submenu_Overlay_c* ov, int type, M2Out* o, int fl) {
    o->say[0] = '\0';
    o->ctx[0] = '\0';
    o->key[0] = '\0';
    o->note[0] = '\0';
    o->queue = 0;
    o->closing_ok = 0;
    switch (type) {
        case mSM_OVL_HBOARD: return d_hboard(ov, o, fl);
        case mSM_OVL_MAP: return d_map(ov, o, fl);
        case mSM_OVL_NOTICE: return d_notice(ov, o, fl);
        case mSM_OVL_REPAY: return d_repay(ov, o, fl);
        case mSM_OVL_MSCORE: return d_mscore(ov, o, fl);
        case mSM_OVL_BIRTHDAY: return d_birthday(ov, o, fl);
        case mSM_OVL_CPWARNING: return d_cpwarning(ov, o, fl);
        case mSM_OVL_CPEDIT: return d_cpedit(ov, o, fl);
        case mSM_OVL_BANK: return d_bank(ov, o, fl);
        case mSM_OVL_DESIGN: return d_design(ov, o, fl);
        case mSM_OVL_DIARY: return d_diary(ov, o, fl);
        case mSM_OVL_CALENDAR: return d_calendar(ov, o, fl);
        case mSM_OVL_CPMAIL:
        case mSM_OVL_CPORIGINAL:
        case mSM_OVL_GBA: return d_tagged(ov, type, o, fl);
        default: return 0;
    }
}

static int s_focus = mSM_OVL_NONE;      /* our overlay narrated last frame */
static u32 s_prev_stack = 0;            /* overlay types in the stack last frame */
static int s_prev_type = mSM_OVL_NONE;  /* focused overlay last frame (any module) */
static int s_ee_parent = mSM_OVL_NONE;  /* "Is this OK?" parent and answer, captured while it closes */
static int s_ee_result = -1;
static int s_ee_closing = mSM_OVL_NONE; /* parent closing after Yes / Throw it out: its result is the last word */
static Uint32 s_ee_closing_ticks = 0;
static int s_root = mSM_OVL_NONE;       /* bottom of the overlay stack while a submenu is open */
static int s_last_result = 0;           /* menu2's last speech was a result / outcome message */
static int s_help_registered = 0;       /* menu2_help handed to core once */
static M2Out s_out;                     /* scratch (kept off the stack) */

/* Forgets the previous-frame state of one overlay type (on open). */
static void reset_diff_state(int type) {
    switch (type) {
        case mSM_OVL_BANK:
            memset(&s_bank, 0, sizeof(s_bank));
            break;
        case mSM_OVL_REPAY:
            memset(&s_repay, 0, sizeof(s_repay));
            break;
        case mSM_OVL_MSCORE:
            memset(&s_ms, 0, sizeof(s_ms));
            s_ms.cursor = -2;
            break;
        case mSM_OVL_BIRTHDAY:
            memset(&s_br, 0, sizeof(s_br));
            break;
        case mSM_OVL_CALENDAR:
            memset(&s_cd, 0, sizeof(s_cd));
            break;
        case mSM_OVL_DIARY:
            memset(&s_di, 0, sizeof(s_di));
            break;
        case mSM_OVL_DESIGN:
            memset(&s_de, 0, sizeof(s_de));
            break;
        case mSM_OVL_CPMAIL:
        case mSM_OVL_CPORIGINAL:
        case mSM_OVL_GBA:
            memset(&s_tg, 0, sizeof(s_tg));
            s_tg.level = -1;
            s_tg.folder = -1;
            break;
        default:
            break;
    }
}

/* Overlay types in the stack whose top is `type`; *root gets the bottom one. */
static u32 stack_mask(Submenu_Overlay_c* ov, int type, int* root) {
    u32 m = 0;

    for (int n = 0; n < 12 && type > mSM_OVL_NONE && type < mSM_OVL_NUM; n++) {
        if (m & (1u << type)) {
            break;
        }
        m |= 1u << type;
        if (root) {
            *root = type;
        }
        type = ov->menu_info[type].pre_menu_type;
    }
    return m;
}

/* Announces what an "Is this OK?" answer did for one of our overlays.
 * Coupled with pc_access_editor.c ee_outcome: the editor stays silent for
 * Yes / Throw it out exactly when the box's pre_menu_type (read on its first
 * closing frame, as here) is its owner and that owner is a menu2 overlay
 * other than DIARY, i.e. NOTICE, MSCORE, DESIGN, CPMAIL, CPORIGINAL or GBA,
 * the parents spoken below. Rewrite (1), the diary and any other parent are
 * the editor's. Change both sides together. */
static void ee_outcome(void) {
    const char* text = NULL;
    int parent = s_ee_parent, result = s_ee_result;

    s_ee_parent = mSM_OVL_NONE;
    s_ee_result = -1;
    if (!pca_menu2_handles(parent) || result < 0) {
        return;
    }
    switch (parent) {
        case mSM_OVL_NOTICE:
            text = result == 0 ? "Posted on the bulletin board." : (result == 2 ? "Post thrown out." : NULL);
            break;
        case mSM_OVL_MSCORE:
            text = result == 0 ? "Town tune saved." : (result == 2 ? "Original tune kept." : NULL);
            break;
        case mSM_OVL_DESIGN:
            text = result == 0 ? "Pattern saved." : (result == 2 ? "Changes thrown out." : NULL);
            break;
        case mSM_OVL_CPMAIL:
        case mSM_OVL_CPORIGINAL:
        case mSM_OVL_GBA:
            text = result == 0 ? "Saved." : (result == 2 ? "Changes thrown out." : NULL);
            break;
        default:
            /* DIARY: "Yes" is followed by the privacy question, "Rewrite"
             * reopens the editor; both speak for themselves. */
            break;
    }
    pca_log("menu2: %s answer %d", ovl_name(parent), result);
    if (text) {
        /* USER: the facing read that follows the close must not cut it off */
        pca_say_checked(PCA_CH_MENU, text, NULL, PCA_F_INTERRUPT | PCA_F_FORCE | PCA_F_USER);
        pca_set_context_text(text);
        s_last_result = 1;
        s_ee_closing = parent;
        s_ee_closing_ticks = g_pca.ticks;
    }
}

/* ------------------------------------------------------------------------- */
/* F1 help                                                                   */
/* ------------------------------------------------------------------------- */

#define HELP_MORE " Press F1 twice for reading keys."

/* Controls of the memory-card / GBA screens (tag cursor or its popup). */
static void help_tagged(Submenu_Overlay_c* ov, int type, char* out, int size) {
    mTG_Ovl_c* tg = ov->tag_ovl;
    const char* things = type == mSM_OVL_CPMAIL ? "letter" : "pattern";
    int level = 0;

    if (tg && ov->menu_info[type].open_flag) {
        level = tg->sel_tag_idx;
        if (tg->ret_tag_idx < tg->sel_tag_idx) {
            level = tg->ret_tag_idx < 0 ? 0 : tg->ret_tag_idx;
        }
    }
    if (level > 0 && level < mTG_TAG_NUM) {
        snprintf(out, (size_t)size,
                 "Options for the selected %s. Up and down choose, " K_A " confirms, " K_B " goes back.", things);
        return;
    }
    if (type == mSM_OVL_GBA) {
        snprintf(out, (size_t)size,
                 "%s. " K_MOVE " move between the received patterns and your own. " K_A " opens the options for the "
                 "selected pattern. " K_L " grabs a pattern or puts down the one you hold, X marks patterns for a group "
                 "action. " K_B " or " K_START " finishes and asks to save.",
                 tag_overlay_title(ov, type));
        return;
    }
    snprintf(out, (size_t)size,
             "%s. " K_MOVE " move between your %ss, the stored %ss, the folder tabs and the folder name. " K_A
             " opens the options for the selected %s, opens a folder tab or renames the folder. " K_L " grabs a %s "
             "or puts down the one you hold, X marks %ss for a group action, " K_R " opens the next folder. " K_B
             " or " K_START " finishes and asks to save.",
             tag_overlay_title(ov, type), things, things, things, things, things);
}

/* Controls of the pattern editor's current mode. */
static void help_design(mDE_Ovl_c* d, char* out, int size) {
    int mode = d ? d->mode : mDE_MODE_MAIN;

    switch (mode) {
        case mDE_MODE_PALLET:
            snprintf(out, (size_t)size,
                     "Pattern editor, palette. W and S move between the palette set row and colours 1 to 15. On the "
                     "set row, " K_A " and " K_B " switch to the next or previous of 16 palette sets. " K_A " on a "
                     "colour picks it and returns to the canvas. " K_L " and " K_R " change mode and also pick the "
                     "highlighted colour. " K_START " finishes." HELP_MORE);
            break;
        case mDE_MODE_GRID:
            snprintf(out, (size_t)size,
                     "Pattern editor, grid. " K_A " turns the grid lines on or off. " K_L " and " K_R " change mode, "
                     K_START " finishes." HELP_MORE);
            break;
        case mDE_MODE_TOOL:
            snprintf(out, (size_t)size,
                     "Pattern editor, tools. W A S D choose a tool: rows are pens, fills, shapes, stamps and undo, "
                     "left and right pick the style. " K_A " takes it and returns to the canvas. " K_L " and " K_R
                     " change mode and also take the highlighted tool. " K_START " finishes." HELP_MORE);
            break;
        default:
            snprintf(out, (size_t)size,
                     "Pattern editor, canvas of 32 by 32. W A S D move the cursor. " K_A " paints with the tool; with "
                     "a pen, hold it and move to keep drawing. " K_B " picks up the colour under the cursor. The Up "
                     "and Down arrows change colour. J and L change the tool's style, I and K switch between pen, "
                     "fill, shape, stamp and undo. X turns the grid on or off, Y undoes. %s" K_L " and " K_R
                     " switch between canvas, palette, grid and tools. " K_START " finishes and asks to save."
                     HELP_MORE,
                     (d && d->main_mode_act == mDE_MAIN_MODE_WAKU)
                         ? "With a shape, " K_A " sets the start point, move, then " K_A " draws; " K_B " drops the "
                           "start point. "
                         : "");
            break;
    }
}

/* Keys and behaviour of an overlay (F1 once). */
static void help_controls(Submenu_Overlay_c* ov, int type, char* out, int size) {
    out[0] = '\0';
    switch (type) {
        case mSM_OVL_MAP:
            /* opened with X from the field (data0 1): X closes it too */
            snprintf(out, (size_t)size,
                     "Town map. " K_MOVE " move the cursor one acre at a time. Each acre is read as you go: its name, "
                     "houses and buildings, terrain at normal verbosity, and You are here on your own acre. Rows A to "
                     "F run north to south, columns 1 to 5 west to east. %s closes." HELP_MORE,
                     ov->menu_info[mSM_OVL_MAP].data0 == 1 ? K_A ", " K_B ", " K_START " or X"
                                                           : K_A ", " K_B " or " K_START);
            break;
        case mSM_OVL_BANK:
            snprintf(out, (size_t)size,
                     "Bank. The amount has six digits, hundred thousands down to ones, then OK. Left and right choose "
                     "a digit. Up deposits one unit of that digit, for example 1,000 Bells on the thousands digit; "
                     "down withdraws. " K_START ", or " K_A " on OK, confirms. " K_B " cancels without "
                     "changes." HELP_MORE);
            break;
        case mSM_OVL_REPAY:
            snprintf(out, (size_t)size,
                     "Loan payment. The amount has six digits, hundred thousands down to ones, then OK. Left and right "
                     "choose a digit, up and down raise or lower it. " K_START ", or " K_A " on OK, pays. " K_B
                     " cancels." HELP_MORE);
            break;
        case mSM_OVL_NOTICE:
            snprintf(out, (size_t)size,
                     "Bulletin board. It opens on the newest post. With W A S D or the arrow keys, left and right turn "
                     "to older or newer posts, down jumps to the oldest, up to the newest; a low tone means there are "
                     "no more posts that way. " K_A " writes a new post; in the editor, Tab turns on keyboard typing. "
                     K_B " or " K_START " closes." HELP_MORE);
            break;
        case mSM_OVL_MSCORE: {
            mMS_Ovl_c* m = ov->mscore_ovl;
            if (m && ov->menu_info[mSM_OVL_MSCORE].proc_status == mSM_OVL_PROC_OBEY) {
                snprintf(out, (size_t)size,
                         "Clear all notes? Up and down choose Yes or No, " K_A " confirms, " K_B " cancels.");
            } else {
                /* mMS_move_Play ignores input while any tune plays */
                snprintf(out, (size_t)size,
                         "%sTown tune editor, 16 notes. Right or " K_A " moves to the next note, left or " K_B
                         " back. Up and down change the note; the scale runs rest, hold, low G up to high E, then "
                         "random. X plays the tune; keys do nothing until it ends. Y clears all notes, " K_R
                         " leaves without saving, " K_START ", or " K_A " on Done, finishes and asks to save."
                         HELP_MORE,
                         (m && m->cursor_idx < 0) ? "The tune is playing; keys work once it stops. " : "");
            }
            break;
        }
        case mSM_OVL_BIRTHDAY:
            snprintf(out, (size_t)size,
                     "Birthday. Up and down change the month or day; values wrap around. Right or " K_A " moves to the "
                     "next field, left or " K_B " goes back. " K_A " on OK, or " K_START " from any field, confirms.");
            break;
        case mSM_OVL_CPWARNING:
            snprintf(out, (size_t)size,
                     "Diary privacy. Left chooses Yes, so others may read this diary; right chooses No, so it stays "
                     "locked. " K_A " confirms.");
            break;
        case mSM_OVL_CALENDAR:
            if (ov->calendar_ovl && ov->calendar_ovl->move_proc_idx == mCD_MVPL_DAY) {
                snprintf(out, (size_t)size,
                         "Calendar, day view. Left and right move a day, up and down a week; on a day with several "
                         "events, up and down first step through them. " K_A " opens this month's diary. " K_B
                         " goes back to the month view." HELP_MORE);
            } else {
                snprintf(out, (size_t)size,
                         "Calendar, month view. A and D change the month, up to 11 months either way; up returns to "
                         "this month. Each month is read with its events. " K_A " opens the day view. " K_B " or "
                         K_START " closes." HELP_MORE);
            }
            break;
        case mSM_OVL_DIARY:
            /* mDI_make_trigger_data reads only the main stick (one line) and
             * the C stick (10 lines); the d-pad (I J K L) is masked out */
            if (ov->menu_info[mSM_OVL_DIARY].data0 == 1) {
                snprintf(out, (size_t)size,
                         "Diary, read only. W and S scroll one line, the Up and Down arrows 10 lines. " K_A ", " K_B
                         " or " K_START " closes." HELP_MORE);
            } else {
                snprintf(out, (size_t)size,
                         "Diary. W and S scroll one line, the Up and Down arrows 10 lines. " K_A " or " K_START
                         " starts writing; in the editor, Tab turns on keyboard typing. " K_B " closes." HELP_MORE);
            }
            break;
        case mSM_OVL_DESIGN:
            help_design(ov->design_ovl, out, size);
            break;
        case mSM_OVL_CPMAIL:
        case mSM_OVL_CPORIGINAL:
        case mSM_OVL_GBA:
            help_tagged(ov, type, out, size);
            break;
        case mSM_OVL_HBOARD:
            snprintf(out, (size_t)size,
                     "Gyroid message board. The text editor opens for the message visitors see; Tab turns on keyboard "
                     "typing.");
            break;
        case mSM_OVL_CPEDIT:
            snprintf(out, (size_t)size, "Memory card editor. There is nothing to edit here.");
            break;
        default:
            break;
    }
}

/* Reading hotkeys of an overlay (F1 twice). */
static void help_keys(int type, char* out, int size) {
    switch (type) {
        case mSM_OVL_MAP:
            snprintf(out, (size_t)size,
                     "Map keys: F reads the acre under the cursor in full, G says where the cursor and you are, Ctrl+F "
                     "lists all buildings, V lists villager houses. C reads the acre with details.");
            break;
        case mSM_OVL_BANK:
            snprintf(out, (size_t)size,
                     "Bank keys: B reads the amount, your account and the Bells on hand. C reads it all with the "
                     "controls.");
            break;
        case mSM_OVL_REPAY:
            snprintf(out, (size_t)size,
                     "Loan keys: B reads the payment, the loan left and the money left. C reads it all with the "
                     "controls.");
            break;
        case mSM_OVL_NOTICE:
            snprintf(out, (size_t)size, "Bulletin board keys: F reads the post shown. C reads it with the controls.");
            break;
        case mSM_OVL_MSCORE:
            snprintf(out, (size_t)size,
                     "Town tune keys: F reads the whole tune, G the selected note. C reads the tune with the "
                     "controls.");
            break;
        case mSM_OVL_CALENDAR:
            snprintf(out, (size_t)size,
                     "Calendar keys: N or F reads this month's events, G the month or the selected day. C reads it "
                     "with the controls.");
            break;
        case mSM_OVL_DIARY:
            snprintf(out, (size_t)size,
                     "Diary keys: F reads the lines in view, Alt+F the whole diary, G which lines are in view. C reads "
                     "it all with the controls.");
            break;
        case mSM_OVL_DESIGN:
            snprintf(out, (size_t)size,
                     "Pattern editor keys: F reads the cursor's row, Alt+F its column, G the cursor position, H the "
                     "tool and colour, Ctrl+F the palette. C reads the state with the controls.");
            break;
        default:
            snprintf(out, (size_t)size,
                     "C reads this screen again with its controls. R repeats the last thing spoken.");
            break;
    }
}

/* F1 provider (registered with core, asked before its generic help): speaks
 * only while one of our overlays is focused. */
static int menu2_help(const PCAFrame* f, int tap) {
    Submenu* sm;
    Submenu_Overlay_c* ov;
    int type;
    char buf[PC_ACCESS_SPEECH_MAX];

    if (!f || f->paused || f->game_class != PCA_GAME_PLAY || f->play == NULL || !f->menu_open) {
        return 0;
    }
    sm = &((GAME_PLAY*)f->play)->submenu;
    ov = sm->overlay;
    type = sm->current_menu_type;
    if (ov == NULL || !pca_menu2_handles(type)) {
        return 0;
    }
    buf[0] = '\0';
    if (tap >= 2) {
        help_keys(type, buf, sizeof(buf));
    } else {
        help_controls(ov, type, buf, sizeof(buf));
    }
    if (!buf[0]) {
        return 0;
    }
    pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
    pca_log("menu2: help %s (tap %d)", ovl_name(type), tap);
    return 1;
}

void pca_menu2_init(void) {
    s_focus = mSM_OVL_NONE;
    s_prev_stack = 0;
    s_prev_type = mSM_OVL_NONE;
    s_ee_parent = mSM_OVL_NONE;
    s_ee_result = -1;
    s_ee_closing = mSM_OVL_NONE;
    s_root = mSM_OVL_NONE;
    s_last_result = 0;
    for (int t = mSM_OVL_NONE + 1; t < mSM_OVL_NUM; t++) {
        reset_diff_state(t);
    }
    /* core keeps its provider list across a shutdown / re-init */
    if (!s_help_registered) {
        pca_register_help(menu2_help);
        s_help_registered = 1;
    }
}

/* The whole submenu went away (or the scene left play). */
static void on_submenu_gone(const PCAFrame* f) {
    if (s_prev_type == mSM_OVL_EDITENDCHK) {
        ee_outcome();
    }
    if (s_focus != mSM_OVL_NONE) {
        pca_log("menu2: closed %s", ovl_name(s_focus));
    }
    /* a submenu rooted in one of our overlays closed without a result
     * message: confirm it (the menu module does the same for its menus) */
    if (pca_menu2_handles(s_root) && !s_last_result && !f->game_changed && f->game_class == PCA_GAME_PLAY) {
        pca_say("Closed", PCA_F_INTERRUPT);
        /* C must not re-read the closed board, map, ...; a result message
         * (s_last_result) stays readable, and a dialogue page or another
         * module's text spoken next sets its own */
        pca_set_context_text("");
    }
    s_focus = mSM_OVL_NONE;
    s_prev_stack = 0;
    s_prev_type = mSM_OVL_NONE;
    s_root = mSM_OVL_NONE;
    s_last_result = 0;
    s_ee_closing = mSM_OVL_NONE;
}

void pca_menu2_update(const PCAFrame* f) {
    Submenu* sm;
    Submenu_Overlay_c* ov;
    mSM_MenuInfo_c* mi;
    int type, opening, closing, fl, after_ee, root = mSM_OVL_NONE;
    u32 stack;

    if (f->paused) {
        return;
    }
    if (f->game_class != PCA_GAME_PLAY || f->play == NULL || !f->menu_open) {
        if (s_root != mSM_OVL_NONE || s_prev_type != mSM_OVL_NONE) {
            on_submenu_gone(f);
        }
        return;
    }
    sm = &((GAME_PLAY*)f->play)->submenu;
    ov = sm->overlay;
    type = sm->current_menu_type;
    if (ov == NULL || type <= mSM_OVL_NONE || type >= mSM_OVL_NUM) {
        return;
    }
    stack = stack_mask(ov, type, &root);
    s_root = root;
    /* speech right after "Is this OK?" closed queues behind its outcome
     * (spoken by ee_outcome here or by the editor module) */
    after_ee = s_prev_type == mSM_OVL_EDITENDCHK;

    /* capture the "Is this OK?" answer while it slides out */
    if (type == mSM_OVL_EDITENDCHK) {
        mSM_MenuInfo_c* ee = &ov->menu_info[mSM_OVL_EDITENDCHK];
        /* first closing frame only: a parent that finishes sliding out first
         * is spliced out of the stack (mSM_return_func), which rewrites the
         * box's pre_menu_type to NONE before the box itself is gone. The
         * editor module decides on that same first frame. */
        if (ee->proc_status == mSM_OVL_PROC_MOVE && ee->next_proc_status == mSM_OVL_PROC_END && s_ee_result < 0) {
            s_ee_result = ee->data1;
            s_ee_parent = ee->pre_menu_type;
        }
    } else if (after_ee) {
        ee_outcome();
    }

    if (!pca_menu2_handles(type)) {
        if (s_focus != mSM_OVL_NONE) {
            pca_log("menu2: %s covered by overlay %d", ovl_name(s_focus), type);
        }
        if (type != s_prev_type) {
            s_last_result = 0; /* another module speaks for this overlay */
        }
        s_focus = mSM_OVL_NONE;
        s_prev_stack = stack;
        s_prev_type = type;
        return;
    }

    mi = &ov->menu_info[type];
    opening = type != s_focus && !(s_prev_stack & (1u << type));
    closing = mi->proc_status == mSM_OVL_PROC_MOVE && mi->next_proc_status == mSM_OVL_PROC_END;
    if (opening) {
        reset_diff_state(type);
    }
    fl = (opening ? M2_OPEN : 0) | (closing ? M2_CLOSING : 0) | (s_prev_type == type ? M2_FROM_SELF : 0);
    if (!describe(ov, type, &s_out, fl)) {
        /* data not ready: retry next frame (keep `opening`) */
        s_prev_type = type;
        return;
    }
    if (opening) {
        pca_log("menu2: open %s", ovl_name(type));
        s_ee_closing = mSM_OVL_NONE;
        if (s_out.say[0]) {
            pca_say_checked(PCA_CH_MENU, s_out.say, s_out.key[0] ? s_out.key : NULL,
                            (after_ee ? 0 : PCA_F_INTERRUPT) | PCA_F_FORCE);
            s_last_result = 0;
        }
        if (s_out.ctx[0]) {
            pca_set_context_text(s_out.ctx);
        }
    } else if (type == s_ee_closing && (closing || f->ticks - s_ee_closing_ticks < M2_EE_RESULT_MS)) {
        /* back on the parent for the frames before it closes: no cursor
         * re-read, and s_last_result stays set so no "Closed" follows */
        if (type != s_focus) {
            pca_log("menu2: back to %s (closing after its result)", ovl_name(type));
        }
    } else {
        if (type != s_focus) {
            pca_log("menu2: back to %s", ovl_name(type));
        }
        if (type == s_ee_closing) {
            s_ee_closing = mSM_OVL_NONE; /* it stayed open after all */
            after_ee = 1;               /* queue behind the result */
        }
        /* closing overlays only speak their result message, so the answer of
         * "Is this OK?" (spoken by ee_outcome) is not cut off */
        if (s_out.key[0] && s_out.say[0] && (!closing || s_out.closing_ok)) {
            int flags = (s_out.queue || after_ee) ? 0 : PCA_F_INTERRUPT;
            if (pca_say_checked(PCA_CH_MENU, s_out.say, s_out.key, flags)) {
                if (closing) {
                    pca_log("menu2: %s result: %s", ovl_name(type), s_out.say);
                }
                if (s_out.ctx[0] && !closing) {
                    pca_set_context_text(s_out.ctx);
                } else if (closing) {
                    pca_set_context_text(s_out.say);
                }
                s_last_result = closing;
            }
        }
        if (s_out.note[0]) {
            pca_say(s_out.note, PCA_F_INTERRUPT);
            pca_log("menu2: %s note: %s", ovl_name(type), s_out.note);
            s_last_result = 0;
        }
    }
    s_focus = type;
    s_prev_stack = stack;
    s_prev_type = type;
}

int pca_menu2_action(int action, const PCAFrame* f) {
    Submenu* sm;
    Submenu_Overlay_c* ov;
    int type;
    char buf[PC_ACCESS_SPEECH_MAX];
    int handled = 0;

    if (!f || f->paused || f->game_class != PCA_GAME_PLAY || f->play == NULL || !f->menu_open) {
        return 0;
    }
    sm = &((GAME_PLAY*)f->play)->submenu;
    ov = sm->overlay;
    type = sm->current_menu_type;
    if (ov == NULL || !pca_menu2_handles(type)) {
        return 0;
    }
    buf[0] = '\0';

    if (action == PCA_ACT_READ_CONTEXT) {
        if (describe(ov, type, &s_out, M2_PEEK) && s_out.ctx[0]) {
            pca_set_context_text(s_out.ctx);
            pca_say(s_out.ctx, PCA_F_INTERRUPT | PCA_F_USER | PCA_F_NO_HISTORY);
            return 1;
        }
        return 0;
    }
    /* End / Ctrl+Return: the tracker would say B closes the menu, but in
     * these editors B steps back a note or field, or picks a colour */
    if (action == PCA_ACT_TRACK_GO || action == PCA_ACT_CURSOR_GO) {
        const char* why = NULL;
        switch (type) {
            case mSM_OVL_MSCORE:
                why = "Can't walk now: the town tune editor is open. " K_START " finishes and asks to save, " K_R
                      " leaves without saving. F1 lists its keys.";
                break;
            case mSM_OVL_DESIGN:
                why = "Can't walk now: the pattern editor is open. " K_START " finishes and asks to save. F1 lists "
                      "its keys.";
                break;
            case mSM_OVL_BIRTHDAY:
                why = "Can't walk now: set your birthday first. " K_START " confirms. F1 lists its keys.";
                break;
            default:
                break;
        }
        if (why) {
            pca_say(why, PCA_F_INTERRUPT | PCA_F_USER);
            pca_log("menu2: can't walk in %s", ovl_name(type));
            return 1;
        }
    }

    switch (type) {
        case mSM_OVL_MAP:
            handled = map_action(ov, action, buf, sizeof(buf));
            break;
        case mSM_OVL_DESIGN:
            handled = design_action(ov, action, buf, sizeof(buf));
            break;
        case mSM_OVL_DIARY:
            handled = diary_action(ov, action, buf, sizeof(buf));
            break;
        case mSM_OVL_BANK:
            if (action == PCA_ACT_MONEY && ov->bank_ovl) {
                bank_state(ov->bank_ovl, buf, sizeof(buf));
                handled = 1;
            }
            break;
        case mSM_OVL_REPAY:
            if (action == PCA_ACT_MONEY && ov->repay_ovl) {
                repay_state(ov->repay_ovl, buf, sizeof(buf));
                handled = 1;
            }
            break;
        case mSM_OVL_MSCORE:
            if ((action == PCA_ACT_READ_FACING || action == PCA_ACT_READ_STANDING) && ov->mscore_ovl) {
                char tune[256];
                tune_text(ov->mscore_ovl->melody, tune, sizeof(tune));
                snprintf(buf, sizeof(buf), "Town tune: %s.", tune);
                handled = 1;
            } else if (action == PCA_ACT_LOCATION && ov->mscore_ovl) {
                int cur = ov->mscore_ovl->cursor_idx;
                if (cur >= 0 && cur < 16) {
                    snprintf(buf, sizeof(buf), "Note %d of 16: %s.", cur + 1, note_name(ov->mscore_ovl->melody[cur]));
                } else if (cur < 0) {
                    snprintf(buf, sizeof(buf), "The tune is playing.");
                } else {
                    snprintf(buf, sizeof(buf), "Done button.");
                }
                handled = 1;
            }
            break;
        case mSM_OVL_NOTICE:
            if (action == PCA_ACT_READ_FACING && ov->notice_ovl) {
                mNT_Ovl_c* n = ov->notice_ovl;
                int count = n->page_count > mNtc_BOARD_POST_COUNT ? mNtc_BOARD_POST_COUNT : n->page_count;
                if (count > 0 && n->disp_page < count) {
                    notice_post_text(n->disp_page, count, buf, sizeof(buf));
                } else {
                    snprintf(buf, sizeof(buf), "No posts.");
                }
                handled = 1;
            }
            break;
        case mSM_OVL_CALENDAR:
            if ((action == PCA_ACT_EVENTS || action == PCA_ACT_READ_FACING) && ov->calendar_ovl) {
                calendar_month_text(ov->calendar_ovl, ov->menu_info[mSM_OVL_CALENDAR].data1, buf, sizeof(buf));
                handled = 1;
            } else if (action == PCA_ACT_LOCATION && ov->calendar_ovl) {
                if (ov->calendar_ovl->move_proc_idx == mCD_MVPL_DAY) {
                    calendar_day_text(ov->calendar_ovl, ov->menu_info[mSM_OVL_CALENDAR].data1, buf, sizeof(buf));
                } else {
                    int year, month;
                    calendar_ym(ov->calendar_ovl->_1056, &year, &month);
                    snprintf(buf, sizeof(buf), "%s %d.", month_name(month), year);
                }
                handled = 1;
            }
            break;
        default:
            break;
    }
    if (handled && buf[0]) {
        pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
        pca_log("menu2: hotkey %s on %s", pca_action_key_name(action), ovl_name(type));
        return 1;
    }
    return 0;
}
