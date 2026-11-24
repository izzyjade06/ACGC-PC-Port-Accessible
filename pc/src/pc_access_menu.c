/* pc_access_menu.c - Accessibility: submenu dispatch and narration.
 *
 * Owns the inventory in every open mode (pockets, sell, give, send letter,
 * put away, donate, swap...), the shared tag cursor and its action popups,
 * the held item ("hand"), warning popups, the clock (TIMEIN), the mailbox,
 * gyroid storage, the catalog, the music player, the design lists and the
 * memory-card storage screens. Overlays another module claims
 * (pca_editor_handles / pca_menu2_handles) are skipped: no narration, no
 * F1 help, no edge cue, and no "Closed" when the stack closes under them.
 *
 * F1 (registered help provider) explains the keys of the focused screen in
 * its current state (cursor, action popup, price editor, holding an item);
 * a second tap adds details. A direction that leaves the cursor in place
 * plays PC_ACCESS_CUE_EDGE, rate-limited.
 *
 * Everything is polled once per frame after the game frame and diffed
 * against the previous frame. The cursor of every tag-using overlay is
 * ov->tag_ovl->tags[0]; open action popups are tags[1..3].
 */
#include "pc_access_internal.h"
#include "pc_settings.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "game.h"
#include "m_play.h"
#include "m_submenu.h"
#include "m_submenu_ovl.h"
#include "m_inventory_ovl.h"
#include "m_tag_ovl.h"
#include "m_hand_ovl.h"
#include "m_warning_ovl.h"
#include "m_timeIn_ovl.h"
#include "m_catalog_ovl.h"
#include "m_music_ovl.h"
#include "m_needlework_ovl.h"
#include "m_cporiginal_ovl.h"
#include "m_haniwa_ovl.h"
#include "m_mailbox_ovl.h"
#include "m_cpmail_ovl.h"
#include "m_card.h"
#include "m_common_data.h"
#include "m_name_table.h"
#include "m_mail.h"
#include "m_shop.h"
#include "m_kabu_manager.h"
#include "m_font.h"
#include "m_house.h"
#include "m_msg.h"
#include "m_museum_display.h"
#include "lb_rtc.h"

#include <dolphin/pad.h>

/* src/game/m_tag_ovl.c (TARGET_PC accessor): popup option labels. */
extern int mTG_pc_get_label(int type, int line, const u8** out);

#define MENU_TEXT 768
#define SE_ERROR_BUZZER 0x100A    /* MONO(NA_SE_A): "can't" buzzer */
#define SELL_RATIO 4              /* SELL_BUY_RATIO, ac_npc_shop_common.h */
#define QSTR_TYPE_OMIKUJI 9       /* mTG_QSTR_TYPE_OMIKUJI (local enum in m_tag_ovl.c) */
#define CATALOG_PRICE_WAIT 8      /* frames to wait for the catalog price */
#define CL_DRAW_FTR 0             /* mCL_DRAW_TYPE_FTR (local enum in m_catalog_ovl.c) */
#define ABUF_MAX_FRAMES 45        /* longest wait to replay a Space press the gliding hand swallowed */
#define ABUF_GUARD_FRAMES 6       /* our own replayed press is not buffered again */
#define CHOICE_RECENT_FRAMES 150  /* a chosen popup option explains a close this long */
#define QUEUE_EXPIRE_FRAMES 120   /* the first read after a title queues only this long */
#define REMOVE_WAIT_MAX 120       /* longest wait for a throw-away / open animation */
#define STACK_MAX 12
#define FOREIGN_RECENT_FRAMES 90  /* another module's overlay was focused this recently */
#define EDGE_MIN_MS 120           /* shortest gap between two edge cues */
#define EDGE_REPEAT_MS 600        /* gap while a direction is held against an edge */
#define MBOX_REFUSE_MS 2500       /* "Can't put letters into the mailbox" at most this often */
#define MENU_REPEAT_FRESH 25      /* mSM_make_trigger_data: repeat_timer on a fresh press */
#define DIR_BUTTONS (BUTTON_CLEFT | BUTTON_CRIGHT | BUTTON_CUP | BUTTON_CDOWN)
#define ACT_BUTTONS (BUTTON_A | BUTTON_B | BUTTON_START | BUTTON_Y | BUTTON_L | BUTTON_R | BUTTON_X)

/* ------------------------------------------------------------------------- */
/* Static tables                                                             */
/* ------------------------------------------------------------------------- */

/* columns per mTG_TABLE_* (mirror of mTG_table_data, m_tag_ovl.c:124) */
static const u8 s_table_cols[mTG_TABLE_NUM] = {
    5, 2, 1, 1, 1, 2, 4, 8, 1, 4, 1, 1, 1, 1, 1, 1, 11, 2, 3, 1, 2, 1, 1, 4, 2, 1, 2,
};

static const char* const s_menu_titles[mSM_OVL_NUM] = {
    "",                   /* NONE */
    "Pockets",            /* INVENTORY */
    "Gyroid message",     /* HBOARD */
    "Set the clock",      /* TIMEIN */
    "Text entry",         /* LEDIT */
    "Map",                /* MAP */
    "Bulletin board",     /* NOTICE */
    "Loan payment",       /* REPAY */
    "Town tune",          /* MSCORE */
    "Birthday",           /* BIRTHDAY */
    "Keyboard",           /* EDITOR */
    "Mailbox",            /* MAILBOX */
    "Letter",             /* BOARD */
    "Address book",       /* ADDRESS */
    "Gyroid storage",     /* HANIWA */
    "Is this OK?",        /* EDITENDCHK */
    "Warning",            /* WARNING */
    "Letter storage",     /* CPMAIL */
    "Diary question",     /* CPWARNING */
    "Edit",               /* CPEDIT */
    "Catalog",            /* CATALOG */
    "Music",              /* MUSIC */
    "Bank",               /* BANK */
    "Designs",            /* NEEDLEWORK */
    "Memory card designs",/* CPORIGINAL */
    "Design editor",      /* DESIGN */
    "Design transfer",    /* GBA */
    "Diary",              /* DIARY */
    "Calendar",           /* CALENDAR */
    "Secret code",        /* PASSWORDMAKE */
    "Secret code",        /* PASSWORDCHK */
};

/* mWR_WARNING_* texts (m_warning_ovl.c:28-248) */
static const char* const s_warning_texts[mWR_WARNING_NUM] = {
    "You can't hold any more letters! Want to throw away some old ones?",
    "You can't pull out a present when your item screen is full!",
    "You can't carry more than 99,999 Bells!",
    "You can't mail turnips or living things!",
    "You can't mail someone else's belongings!",
    "",
    "",
    "",
    "You can't sell someone else's belongings!", /* the game shows an empty box */
    "You can't put any more items out!",
    "You can't put any more items there!",
    "You can't drop any more items here!",
    "You can't plant anything here!",
    "You can't open a bag unless you have room for three more items!",
    "You can't mail a wrapped present!",
    "You can't carry any more letters, so you can't write a new one!",
    "You can't pull anything out when your item screen is full!",
    "There's already music in there!",
    "Your item screen is full, so you can't use a pattern!",
    "You can't put a sign up here!",
    "You can put signs up only in your own village!",
    "You can't put signs on the island!",
    "You can't mail an exercise card!",
    "This diary is locked!",
    "You can't leave this NES on the island!",
    "You don't have room to write any more.",
    "You entered letters that have nothing to do with secret codes!",
    "You can't mail this item!",
};

/* mTG_catalog_str (m_tag_ovl.c:595) */
static const char* const s_catalog_names[mCL_MENU_NUM] = {
    "Furniture", "Wallpaper", "Carpet", "Clothing", "Items", "Stationery", "Gyroids", "Fossils", "Music",
};

static const char* const s_month_names[12] = {
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December",
};

static const char* const s_weekday_names[7] = {
    "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday",
};

static const char* const s_price_digits[5] = {
    "ten thousands", "thousands", "hundreds", "tens", "ones",
};

/* ------------------------------------------------------------------------- */
/* State                                                                     */
/* ------------------------------------------------------------------------- */

typedef struct {
    int open;                 /* submenu was open last frame */
    int focus;                /* focused mSM_OVL_* last frame (-1 none) */
    int owned;                /* this module narrates the focused overlay */
    int root;                 /* bottom of the overlay stack last frame */
    int root_owned;
    u32 focus_frame;          /* frame of the last focus change */
    int queue_next;           /* next menu speech queues behind the title */
    u32 queue_frame;          /* frame queue_next was set */
    u32 last_speech_frame;
    u32 hand_speech_frame;    /* frame of the last hand announcement */
    u32 page_spoke_frame;     /* frame of the last page / category announcement */
    int prev_stack[STACK_MAX];/* overlay stack (top first) last frame */
    int prev_stack_n;

    /* pages / folders */
    int iv_page;
    int cl_page;
    int folder;

    /* tag cursor + popups */
    int lvl;                  /* effective tag level last frame, -2 unknown */
    int cur_tbl, cur_idx;
    char cur_text[MENU_TEXT];
    int cur_wait;             /* frames waited for a pending description */
    int pop_type, pop_row, pop_lvl;
    int pop_types[mTG_TAG_NUM];   /* popup type seen at each level */
    f32 pop_scale;
    u32 pop_price;
    int pop_digit;

    int remove_wait;          /* frames waited for a throw-away / open animation */
    char result_prefix[160];  /* "Threw away apple" spoken before the next cursor read */
    int closing_seen;         /* the focused overlay's slide-out was noticed */

    /* hand */
    int hand_valid;
    u16 hand_item;
    u32 hand_cond;
    int hand_mail;
    int hand_ret;             /* the held thing is being put back (B), seen while holding */
    char hand_name[128];      /* spoken name of the held thing */

    /* warning / clock / gyroid */
    int warn_sel;
    int ti_sel, ti_val;
    int hw_msg;

    /* last chosen popup option (for the close / result announcement) */
    char last_choice[64];
    u32 last_choice_frame;
    int choice_type, choice_row;
    char choice_item[128];    /* what the cursor was on when the option was chosen */
    char choice_note[256];    /* what a chosen option did ("Walls now show Rose") */
    char close_note[160];     /* "Released bass": spoken with "Closed" */
    int choice_kept;          /* the choice outlived a return to the pockets (the stack closes next) */
    u32 foreign_frame;        /* last frame an overlay this module doesn't narrate had focus */
    u32 foreign_switch_frame; /* last focus change between two such overlays (0 none) */
    u32 mail_mask;          /* used pocket letter slots, last frame an owned overlay had focus */
    int mail_mask_valid;
} MenuState;

static MenuState s;

/* Edge bump: what the focused overlay's input acted on, per frame. */
enum { EDGE_NONE, EDGE_CURSOR, EDGE_POPUP, EDGE_PRICE, EDGE_CLOCK, EDGE_YESNO };

typedef struct {
    int kind;                 /* EDGE_*; NONE when the overlay takes no direction input */
    int type;                 /* focused overlay */
    int lvl;                  /* tag level */
    int tbl, col, row;        /* tag position, clock field, warning Yes/No */
    int top, page;            /* catalog scroll and category, pockets page */
    int ptype;                /* popup type */
    u32 price;                /* gyroid price editor value */
    f32 scale;                /* popup open scale */
} EdgeSnap;

static EdgeSnap s_edge_prev;
static Uint32 s_edge_ticks = 0;
static int s_edge_dir = -1;
static int s_help_registered = 0;

/* error buzzer tap (pca_on_sys_se, game thread) */
static int s_buzz_pending = 0;
static u32 s_buzz_frame = 0;

/* ------------------------------------------------------------------------- */
/* Small helpers                                                             */
/* ------------------------------------------------------------------------- */

static void append(char* buf, int size, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
static void append(char* buf, int size, const char* fmt, ...) {
    int n = (int)strlen(buf);
    va_list ap;

    if (n >= size - 1) {
        return;
    }
    va_start(ap, fmt);
    vsnprintf(buf + n, size - n, fmt, ap);
    va_end(ap);
}

/* Game-charset string -> UTF-8, dropping the tag overlay's colour codes
 * (0x7F, SET_COLOR_CHAR, r, g, b, len) and trimming the space padding. */
static void game_str(char* out, int size, const u8* src, int len) {
    u8 tmp[160];
    int n = 0;

    if (size <= 0) {
        return;
    }
    out[0] = '\0';
    if (src == NULL || len <= 0) {
        return;
    }
    for (int i = 0; i < len && n < (int)sizeof(tmp); i++) {
        if (src[i] == CHAR_CONTROL_CODE) {
            if (i + 1 < len && src[i + 1] == mFont_CONT_CODE_SET_COLOR_CHAR) {
                i += 5;
            } else {
                i += 1;
            }
            continue;
        }
        tmp[n++] = src[i];
    }
    if (n > 0) {
        pca_text_from_game(out, size, tmp, n, PCA_TXT_TRIM | PCA_TXT_SKIP_CODES | PCA_TXT_NEWLINE_SP);
    }
}

static void fmt_bells(char* out, int size, u32 bells) {
    pca_fmt_bells(out, size, bells);
    if (!out[0]) {
        snprintf(out, size, "%u Bells", (unsigned)bells);
    }
}

static int menu_type_mine(int t) {
    switch (t) {
        case mSM_OVL_INVENTORY:
        case mSM_OVL_TIMEIN:
        case mSM_OVL_WARNING:
        case mSM_OVL_MAILBOX:
        case mSM_OVL_HANIWA:
        case mSM_OVL_CPMAIL:
        case mSM_OVL_CPEDIT:
        case mSM_OVL_CATALOG:
        case mSM_OVL_MUSIC:
        case mSM_OVL_NEEDLEWORK:
        case mSM_OVL_CPORIGINAL:
        case mSM_OVL_GBA:
            return 1;
        default:
            return 0;
    }
}

static int menu_type_owned(int t) {
    return menu_type_mine(t) && !pca_editor_handles(t) && !pca_menu2_handles(t);
}

/* Is `type` anywhere in the overlay stack whose top is `top`? */
static int stack_has(Submenu_Overlay_c* ov, int top, int type) {
    int t = top;
    for (int n = 0; n < 12 && t > mSM_OVL_NONE && t < mSM_OVL_NUM; n++) {
        if (t == type) {
            return 1;
        }
        t = ov->menu_info[t].pre_menu_type;
    }
    return 0;
}

static int stack_root(Submenu_Overlay_c* ov, int top) {
    int t = top;
    int root = top;
    for (int n = 0; n < 12 && t > mSM_OVL_NONE && t < mSM_OVL_NUM; n++) {
        root = t;
        t = ov->menu_info[t].pre_menu_type;
    }
    return root;
}

/* The overlay stack, top first. A child's pre_menu_type is cleared when it
 * closes (mSM_return_func), so "returning to a parent" is decided from the
 * stack remembered from the previous frame. */
static int stack_list(Submenu_Overlay_c* ov, int top, int* out, int max) {
    int n = 0;
    int t = top;

    while (n < max && t > mSM_OVL_NONE && t < mSM_OVL_NUM) {
        out[n++] = t;
        t = ov->menu_info[t].pre_menu_type;
    }
    return n;
}

static int table_index(const mTG_tag_c* t) {
    int cols;
    int idx;

    if (t->table < 0 || t->table >= mTG_TABLE_NUM) {
        return -1;
    }
    cols = s_table_cols[t->table];
    idx = t->tag_col + t->tag_row * cols;
    return idx < 0 ? 0 : idx;
}

/* Effective popup level: 0 = cursor, 1..3 = popup depth, -1 inactive. While
 * popups shrink away (ret_tag_idx < sel_tag_idx) the lower level counts. */
static int tag_level(const mTG_Ovl_c* tg) {
    int lvl = tg->sel_tag_idx;

    if (lvl < 0) {
        return -1;
    }
    if (tg->ret_tag_idx < lvl) {
        lvl = tg->ret_tag_idx < 0 ? 0 : tg->ret_tag_idx;
    }
    if (lvl >= mTG_TAG_NUM) {
        lvl = mTG_TAG_NUM - 1;
    }
    return lvl;
}

static Submenu* get_submenu(const PCAFrame* f) {
    GAME_PLAY* play;

    if (f->game_class != PCA_GAME_PLAY || f->play == NULL) {
        return NULL;
    }
    play = (GAME_PLAY*)f->play;
    if (play->submenu.overlay == NULL) {
        return NULL;
    }
    return &play->submenu;
}

/* The next menu line queues behind a title / page / result just spoken. */
static void set_queue_next(void) {
    s.queue_next = 1;
    s.queue_frame = g_pca.frame;
}

/* Speech for menu narration: interrupts, except the first line after a title
 * (or after a hand announcement made this frame), which queues behind it. */
static void menu_say(const char* text, const char* key) {
    int queue;

    if (!text || !text[0]) {
        return;
    }
    if (s.queue_next && g_pca.frame - s.queue_frame > QUEUE_EXPIRE_FRAMES) {
        s.queue_next = 0;
    }
    queue = s.queue_next || s.hand_speech_frame == g_pca.frame;
    if (pca_say_checked(PCA_CH_MENU, text, key, queue ? 0 : PCA_F_INTERRUPT)) {
        s.queue_next = 0;
        s.last_speech_frame = g_pca.frame;
    }
}

static void menu_say_now(const char* text, int flags) {
    if (!text || !text[0]) {
        return;
    }
    pca_say(text, flags);
    s.last_speech_frame = g_pca.frame;
}

/* ------------------------------------------------------------------------- */
/* Items                                                                     */
/* ------------------------------------------------------------------------- */

/* Item name. pca_text_item_name already includes stack counts ("3 sheets of
 * ...", "2 ... tickets") and own-design umbrella names. */
static void item_name(char* out, int size, u16 item) {
    out[0] = '\0';
    if (item == EMPTY_NO) {
        return;
    }
    pca_text_item_name(out, size, item);
    if (!out[0]) {
        snprintf(out, size, "item %04X", (unsigned)item);
    }
}

/* Extra stack detail not in the name: the raffle month (detailed only, and
 * only when the name does not already say it). */
static void item_count_suffix(char* out, int size, u16 item, int detailed) {
    if (detailed && ITEM_IS_ITEM1(item) && ITEM_NAME_GET_CAT(item) == ITEM1_CAT_TICKET) {
        int m = TICKET_MONTH(item);
        if (m >= 1 && m <= 12) {
            char abbr[4];
            snprintf(abbr, sizeof(abbr), "%.3s", s_month_names[m - 1]);
            if (strstr(out, abbr) == NULL) {
                append(out, size, ", %s", s_month_names[m - 1]);
            }
        }
    }
}

static const char* item_category(u16 item) {
    if (item == EMPTY_NO) {
        return "";
    }
    if (ITEM_IS_FTR(item)) {
        if (item >= HANIWA_START && item <= HANIWA_END) {
            return "gyroid";
        }
        if (item >= FTR_DINO_START && item <= FTR_DINO_END) {
            return "fossil";
        }
        return "furniture";
    }
    if (!ITEM_IS_ITEM1(item)) {
        return "object";
    }
    switch (ITEM_NAME_GET_CAT(item)) {
        case ITEM1_CAT_PAPER:
            return "stationery";
        case ITEM1_CAT_MONEY:
            return "bag of Bells";
        case ITEM1_CAT_TOOL:
            return ITEM_IS_UMBRELLA2(item) ? "umbrella" : "tool";
        case ITEM1_CAT_FISH:
            return "fish";
        case ITEM1_CAT_CLOTH:
            return "clothing";
        case ITEM1_CAT_ETC:
            switch (mNT_get_itemTableNo(item)) {
                case mNT_ITEM_TYPE_FOSSIL:
                    return "fossil";
                case mNT_ITEM_TYPE_TRASH:
                    return "trash";
                case mNT_ITEM_TYPE_SHELLA:
                case mNT_ITEM_TYPE_SHELLB:
                case mNT_ITEM_TYPE_SHELLC:
                    return "shell";
                case mNT_ITEM_TYPE_OMIKUJI:
                    return "fortune";
                case mNT_ITEM_TYPE_TAISOU:
                    return "exercise card";
                case mNT_ITEM_TYPE_BAG:
                    return "bag of Bells";
                default:
                    return "item";
            }
        case ITEM1_CAT_CARPET:
            return "carpet";
        case ITEM1_CAT_WALL:
            return "wallpaper";
        case ITEM1_CAT_FRUIT:
            return "food";
        case ITEM1_CAT_PLANT:
            return "plant";
        case ITEM1_CAT_MINIDISK:
            return "music";
        case ITEM1_CAT_DUMMY:
            return "diary";
        case ITEM1_CAT_TICKET:
            return "raffle ticket";
        case ITEM1_CAT_INSECT:
            return ITEM_IS_WISP(item) ? "spirit" : "insect";
        case ITEM1_CAT_HUKUBUKURO:
            return "grab bag";
        case ITEM1_CAT_KABU:
            return "turnips";
        default:
            return "item";
    }
}

/* ". fossil" after a name, unless the name already ends in that word (the
 * unidentified fossil is called "fossil"). */
static void append_category(char* out, int size, u16 item) {
    const char* c = item_category(item);
    size_t ol = strlen(out), cl = strlen(c);

    if (!c[0]) {
        return;
    }
    if (ol >= cl && SDL_strcasecmp(out + ol - cl, c) == 0 && (ol == cl || out[ol - cl - 1] == ' ')) {
        return;
    }
    append(out, size, ". %s", c);
}

/* What Nook pays for an item (ac_npc_shop_common.c:2987). */
static u32 item_sell_price(u16 item) {
    if (item == EMPTY_NO) {
        return 0;
    }
    if (ITEM_IS_ITEM1(item) && ITEM_NAME_GET_CAT(item) == ITEM1_CAT_KABU) {
        static const int kabu_count[4] = { 10, 50, 100, 0 };
        int k = item - ITM_KABU_START;
        if (k < 0 || k > 3) {
            k = 3;
        }
        return (u32)Kabu_get_price() * (u32)kabu_count[k];
    }
    return mSP_ItemNo2ItemPrice(item) / SELL_RATIO;
}

/* Name of the thing the hand holds. */
static void hand_thing_name(char* out, int size, u16 item, u32 cond, int mail) {
    if (mail && item == EMPTY_NO) {
        snprintf(out, size, "letter");
    } else if (ITEM_IS_RSVNWORG(item) || ITEM_IS_RSVCPORG(item) || ITEM_IS_RSVGBAORG(item)) {
        snprintf(out, size, "design");
    } else if (cond == mPr_ITEM_COND_PRESENT) {
        snprintf(out, size, "present");
    } else {
        item_name(out, size, item);
        item_count_suffix(out, size, item, 0);
    }
}

/* Closing the full-pockets swap screen lets a fish, insect or balloon go and
 * drops anything else on the ground (mTG_exchange_proc). */
static int held_lets_go(u16 item) {
    return ITEM_IS_BALLOON(item) || (ITEM_IS_ITEM1(item) && (ITEM_NAME_GET_CAT(item) == ITEM1_CAT_FISH ||
                                                             ITEM_NAME_GET_CAT(item) == ITEM1_CAT_INSECT));
}

/* Name of what the hand holds right now; a held letter names its sender and
 * a held design (needlework list) its pattern name. */
static void hand_name_now(Submenu* sm, char* out, int size, mHD_Ovl_c* hd) {
    u16 item = hd->info.item;
    int mail = !mMl_check_not_used_mail(&hd->info.mail);

    if (ITEM_IS_RSVNWORG(item) && sm->overlay->needlework_ovl != NULL) {
        char name[64];
        game_str(name, sizeof(name), mNW_get_image_name(sm, item - RSV_NW_ORIGINAL0), mNW_ORIGINAL_DESIGN_NAME_LEN);
        snprintf(out, size, "design%s%s", name[0] ? " " : "", name);
        return;
    }
    if (ITEM_IS_RSVCLOTH(item)) {
        /* Wear on a design (mTG_nw_st_wear_proc): the design list cursor
         * stays on it until the clothes change (mHD_sasu2_move) */
        mTG_Ovl_c* tg = sm->overlay->tag_ovl;
        char name[64];
        name[0] = '\0';
        if (sm->overlay->needlework_ovl != NULL && tg != NULL &&
            (tg->tags[0].table == mTG_TABLE_NEEDLEWORK || tg->tags[0].table == mTG_TABLE_CPORIGINAL_NW ||
             tg->tags[0].table == mTG_TABLE_GBA_NW || tg->tags[0].table == mTG_TABLE_CARD_NW)) {
            int idx = table_index(&tg->tags[0]);
            if (idx >= 0 && idx < mNW_DESIGN_COUNT) {
                game_str(name, sizeof(name), mNW_get_image_name(sm, idx), mNW_ORIGINAL_DESIGN_NAME_LEN);
            }
        }
        if (name[0]) {
            snprintf(out, size, "your design %s", name);
        } else {
            item_name(out, size, item);
        }
        return;
    }
    if (item == EMPTY_NO && mail) {
        char from[64];
        game_str(from, sizeof(from), hd->info.mail.header.sender.personalID.player_name, PLAYER_NAME_LEN);
        if (from[0]) {
            snprintf(out, size, "letter from %s", from);
        } else {
            snprintf(out, size, "letter");
        }
        return;
    }
    hand_thing_name(out, size, item, hd->info.item_cond, mail);
}

/* ------------------------------------------------------------------------- */
/* Letters                                                                   */
/* ------------------------------------------------------------------------- */

/* "Letter to Bob from Alice, unread, with present". use_tag: the letter is
 * under the cursor, so the game's own popup strings in tags[0] apply. */
static void mail_describe(char* out, int size, Mail_c* mail, const mTG_tag_c* cur, int detailed) {
    char a[96], b[96], c[96];

    out[0] = '\0';
    if (mail == NULL || mMl_check_not_used_mail(mail)) {
        snprintf(out, size, "Empty");
        return;
    }
    if (cur != NULL && cur->arrow_dir != 0) {
        game_str(a, sizeof(a), cur->str2, mTG_TAG_SEL_STRING_LEN);
        game_str(b, sizeof(b), cur->str0, mTG_TAG_SEL_STRING_LEN);
        game_str(c, sizeof(c), cur->str1, mTG_TAG_SEL_STRING_LEN);
        if (cur->str2_type == QSTR_TYPE_OMIKUJI) {
            snprintf(out, size, "%s %s %s", b, a, c);
        } else {
            snprintf(out, size, "%s %s %s", a, b, c);
        }
    }
    if (!out[0] || out[0] == ' ') {
        game_str(c, sizeof(c), mail->header.sender.personalID.player_name, PLAYER_NAME_LEN);
        if (c[0]) {
            snprintf(out, size, "Letter from %s", c);
        } else {
            snprintf(out, size, "Letter");
        }
    }
    switch (mail->content.font) {
        case mMl_FONT_RECV:
        case mMl_FONT_RECV_PLAYER_PRESENT:
            append(out, size, ", unread");
            break;
        case mMl_FONT_SEND:
            append(out, size, ", written by you");
            break;
        default:
            if (detailed) {
                append(out, size, ", read");
            }
            break;
    }
    if (mail->present != EMPTY_NO) {
        append(out, size, ", with present");
    }
    if (detailed) {
        char paper[64];
        item_name(paper, sizeof(paper), (u16)(ITM_PAPER_START + (mail->content.paper_type % PAPER_UNIQUE_NUM)));
        if (paper[0]) {
            append(out, size, ". On %s", paper);
        }
    }
}

/* The letters of a letter grid (your letters, the mailbox, a letter storage
 * folder): array, slot count, columns and spoken grid name. 0 otherwise. */
static int letter_table_info(Submenu* sm, int table, Mail_c** mails, int* count, int* cols, const char** name) {
    Private_c* priv = Common_Get(now_private);

    switch (table) {
        case mTG_TABLE_MAIL:
            if (priv == NULL) {
                return 0;
            }
            *mails = priv->mail;
            *count = mPr_INVENTORY_MAIL_COUNT;
            *name = "Your letters";
            break;
        case mTG_TABLE_MBOX: {
            mHm_hs_c* home = Common_Get(now_home);
            if (home == NULL) {
                return 0;
            }
            *mails = home->mailbox;
            *count = HOME_MAILBOX_SIZE;
            *name = "Mailbox";
            break;
        }
        case mTG_TABLE_CPMAIL: {
            mCM_Ovl_c* cm = sm->overlay->cpmail_ovl;
            int folder;
            if (cm == NULL || cm->card_mail == NULL) {
                return 0;
            }
            folder = cm->page_order[0];
            if (folder < 0 || folder >= mCD_KEEP_MAIL_PAGE_COUNT) {
                return 0;
            }
            *mails = cm->card_mail->mail[folder];
            *count = mCD_KEEP_MAIL_COUNT;
            *name = "Letter storage";
            break;
        }
        default:
            return 0;
    }
    *cols = s_table_cols[table];
    return *cols > 0;
}

/* Nearest other letter in a grid from slot idx: "slot 1, 2 up". out is ""
 * when there is none. Returns how many letters the grid holds. */
static int nearest_letter(Mail_c* mails, int count, int cols, int idx, char* out, int size) {
    int n = 0;
    int best = -1;
    int best_d = 1 << 30;
    int r0 = idx / cols;
    int c0 = idx % cols;

    out[0] = '\0';
    for (int k = 0; k < count; k++) {
        int d;
        if (mMl_check_not_used_mail(&mails[k])) {
            continue;
        }
        n++;
        if (k == idx) {
            continue;
        }
        d = abs(k / cols - r0) + abs(k % cols - c0);
        if (d < best_d) {
            best_d = d;
            best = k;
        }
    }
    if (best >= 0) {
        int dr = best / cols - r0;
        int dc = best % cols - c0;
        snprintf(out, size, "slot %d", best + 1);
        if (dr != 0) {
            append(out, size, ", %d %s", abs(dr), dr < 0 ? "up" : "down");
        }
        if (dc != 0) {
            append(out, size, "%s%d %s", dr != 0 ? " " : ", ", abs(dc), dc < 0 ? "left" : "right");
        }
    }
    return n;
}

/* Entering a letter grid from another table: the grids sound alike and are
 * entered part-way down, so name the grid and the slot ("Your letters, slot
 * 5 of 10, empty. Nearest letter: slot 1, 2 up"). text is the cursor text.
 * first: the screen's first read (the title named it), said only for an
 * empty slot with letters elsewhere ("Send which letter?" opens on slot 1).
 * Returns 0 (out untouched) when there is nothing to add. */
static int letter_table_entry(Submenu* sm, const mTG_tag_c* cur, int idx, int first, const char* text, char* out,
                              int size) {
    Mail_c* mails = NULL;
    int count = 0;
    int cols = 0;
    const char* name = "";
    char near[64];
    int n;
    int empty;

    if (!letter_table_info(sm, cur->table, &mails, &count, &cols, &name) || idx < 0 || idx >= count) {
        return 0;
    }
    n = nearest_letter(mails, count, cols, idx, near, sizeof(near));
    empty = mMl_check_not_used_mail(&mails[idx]);
    if (first && (!empty || n == 0 || pca_verbosity() < 1)) {
        return 0;
    }
    if (empty) {
        snprintf(out, size, "%s, slot %d of %d, empty", name, idx + 1, count);
        if (pca_verbosity() >= 1) {
            if (n == 0) {
                append(out, size, ", no letters");
            } else if (near[0]) {
                append(out, size, ". Nearest letter: %s", near);
            }
        }
    } else {
        snprintf(out, size, "%s, slot %d of %d: %s", name, idx + 1, count, text);
    }
    return 1;
}

/* Used pocket letter slots as a bit mask. */
static u32 pocket_mail_mask(void) {
    Private_c* priv = Common_Get(now_private);
    u32 mask = 0;

    if (priv == NULL) {
        return 0;
    }
    for (int i = 0; i < mPr_INVENTORY_MAIL_COUNT && i < 32; i++) {
        if (!mMl_check_not_used_mail(&priv->mail[i])) {
            mask |= 1u << i;
        }
    }
    return mask;
}

/* ------------------------------------------------------------------------- */
/* Cursor description                                                        */
/* ------------------------------------------------------------------------- */

static int collect_caught_count(mIV_Ovl_c* inv, int page) {
    int n = 0;

    if (inv == NULL || inv->set_collect_itemNo_proc == NULL) {
        return 0;
    }
    for (int i = 0; i < mIV_COLLECT_NUM; i++) {
        if (inv->set_collect_itemNo_proc(i, page) != EMPTY_NO) {
            n++;
        }
    }
    return n;
}

/* Why the curator's list refuses a pocket item (mSM_check_item_for_curator:
 * only normal items that mMmd_GetDisplayInfo says can be donated, and
 * unidentified fossils, are selectable). */
static const char* curator_cant_word(u16 item, int cond) {
    if (cond != mPr_ITEM_COND_NORMAL) {
        return "can't donate";
    }
    return mMmd_GetDisplayInfo(item) == mMmd_DISPLAY_ALREADY_DONATED ? "already in the museum" : "not for the museum";
}

static const char* iv_cant_word(int mode) {
    switch (mode) {
        case mSM_IV_OPEN_SELL:
            return "can't sell";
        case mSM_IV_OPEN_QUEST:
        case mSM_IV_OPEN_GIVE:
        case mSM_IV_OPEN_TAKE:
        case mSM_IV_OPEN_SHRINE:
        case mSM_IV_OPEN_PASSWORD:
            return "can't give";
        case mSM_IV_OPEN_SEND_MAIL:
            return "can't send";
        case mSM_IV_OPEN_PUTIN_FTR:
        case mSM_IV_OPEN_MINIDISK:
            return "can't put away";
        case mSM_IV_OPEN_CURATOR:
            return "can't donate";
        default:
            return "unavailable";
    }
}

/* Pocket slot text: "apple, sells for 25 Bells, slot 3". */
static void describe_pocket(Submenu* sm, const mTG_tag_c* cur, int idx, int in_inv, int detailed, char* out,
                            int size) {
    Submenu_Overlay_c* ov = sm->overlay;
    mIV_Ovl_c* inv = ov->inventory_ovl;
    Private_c* priv = Common_Get(now_private);
    int mode = in_inv ? ov->menu_info[mSM_OVL_INVENTORY].data0 : -1;
    int restricted = in_inv && inv != NULL && mode != mSM_IV_OPEN_NORMAL && mode != mSM_IV_OPEN_EXCHANGE;
    int selectable = 1;
    u16 item;
    int cond;

    if (priv == NULL || idx < 0 || idx >= mPr_POCKETS_SLOT_COUNT) {
        return;
    }
    item = priv->inventory.pockets[idx];
    cond = mPr_GET_ITEM_COND(priv->inventory.item_conditions, idx);
    if (restricted) {
        selectable = (inv->selectable_item_bitfield >> idx) & 1;
    }

    if (item == EMPTY_NO) {
        snprintf(out, size, "Empty");
    } else if (cond == mPr_ITEM_COND_PRESENT) {
        snprintf(out, size, detailed ? "Wrapped present" : "Present");
    } else {
        item_name(out, size, item);
        item_count_suffix(out, size, item, detailed);
        if (detailed) {
            append_category(out, size, item);
            if (item == ITM_FOSSIL) {
                append(out, size, ", not yet identified; Blathers at the museum can assess it");
            }
        }
        if (cond == mPr_ITEM_COND_QUEST) {
            char a[96], b[96], c[96];
            a[0] = b[0] = c[0] = '\0';
            if (cur != NULL && cur->arrow_dir != 0 && cur->table == mTG_TABLE_ITEM) {
                game_str(a, sizeof(a), cur->str2, mTG_TAG_SEL_STRING_LEN);
                game_str(b, sizeof(b), cur->str0, mTG_TAG_SEL_STRING_LEN);
                game_str(c, sizeof(c), cur->str1, mTG_TAG_SEL_STRING_LEN);
            }
            if (a[0] && b[0]) {
                append(out, size, ", %s %s %s", a, b, c);
            } else {
                append(out, size, ", someone else's");
            }
        }
    }

    if (item != EMPTY_NO && in_inv && inv != NULL && ((inv->item_mark_bitfield >> idx) & 1)) {
        append(out, size, ", marked");
    }
    if (item != EMPTY_NO && !selectable) {
        append(out, size, ", %s", mode == mSM_IV_OPEN_CURATOR ? curator_cant_word(item, cond) : iv_cant_word(mode));
    }
    if (item != EMPTY_NO && cond != mPr_ITEM_COND_PRESENT) {
        if (mode == mSM_IV_OPEN_SELL && selectable) {
            char bells[48];
            fmt_bells(bells, sizeof(bells), item_sell_price(item));
            append(out, size, ", sells for %s", bells);
        } else if (detailed && cond == mPr_ITEM_COND_NORMAL) {
            u32 p = item_sell_price(item);
            if (p > 0) {
                char bells[48];
                fmt_bells(bells, sizeof(bells), p);
                append(out, size, ". Nook pays %s", bells);
            }
        }
    }
    if (detailed) {
        append(out, size, ". Slot %d of %d", idx + 1, mPr_POCKETS_SLOT_COUNT);
    } else if (pca_verbosity() >= 2) {
        append(out, size, ", slot %d", idx + 1);
    }
}

static void describe_haniwa_slot(Submenu* sm, int idx, int detailed, char* out, int size) {
    Submenu_Overlay_c* ov = sm->overlay;
    int home = ov->menu_info[mSM_OVL_HANIWA].data1;
    int nhomes = (int)(sizeof(Save_Get(homes)) / sizeof(Save_Get(homes[0])));
    Haniwa_Item_c* hi;

    if (home < 0 || home >= nhomes || idx < 0 || idx >= HANIWA_ITEM_HOLD_NUM) {
        snprintf(out, size, "Gyroid slot %d", idx + 1);
        return;
    }
    hi = &Save_Get(homes[home]).haniwa.items[idx];
    if (hi->item == EMPTY_NO) {
        snprintf(out, size, "Empty");
    } else {
        item_name(out, size, hi->item);
        item_count_suffix(out, size, hi->item, detailed);
        switch (hi->exchange_type) {
            case mHm_HANIWA_TRADE_0:
                append(out, size, ", free");
                break;
            case mHm_HANIWA_TRADE_2: {
                char bells[48];
                fmt_bells(bells, sizeof(bells), hi->extra_data);
                append(out, size, ", %s", bells);
                break;
            }
            default:
                append(out, size, ", display only");
                break;
        }
        if (detailed) {
            append_category(out, size, hi->item);
        }
    }
    if (detailed) {
        append(out, size, ". Gyroid slot %d of %d", idx + 1, HANIWA_ITEM_HOLD_NUM);
        if (ov->menu_info[mSM_OVL_HANIWA].data0 == mSM_HANIWA_OPEN_ENTRUST) {
            char bells[48];
            fmt_bells(bells, sizeof(bells), Save_Get(homes[home]).haniwa.bells);
            append(out, size, ". Earnings held: %s", bells);
        }
    } else if (pca_verbosity() >= 2) {
        append(out, size, ", gyroid slot %d", idx + 1);
    }
}

/* Catalog list row. Sets *pending while the overlay has not yet produced the
 * price of the selected row. */
static void describe_catalog(Submenu* sm, const mTG_tag_c* cur, int detailed, char* out, int size, int* pending) {
    mCL_Ovl_c* cl = sm->overlay->catalog_ovl;
    mCL_Menu_c* menu;
    int cat;
    int sel;
    u16 item;
    char name[96];

    if (cl == NULL) {
        return;
    }
    cat = cl->page_order[0];
    if (cat < 0 || cat >= mCL_MENU_NUM) {
        return;
    }
    menu = &cl->menu_data[cat];
    sel = menu->top_idx + cur->tag_row;
    if (menu->item_count <= 0) {
        snprintf(out, size, "No items");
        return;
    }
    if (sel < 0 || sel >= menu->item_count || sel >= mCL_MENU_ITEM_MAX) {
        snprintf(out, size, "Empty");
        return;
    }
    item = menu->item_list[sel];
    item_name(name, sizeof(name), item);
    snprintf(out, size, "%s", name);
    if (detailed) {
        append_category(out, size, item);
    }
    {
        int di = cl->item_data_idx & 1;
        /* mCL_catalog_ovl_init fills item_data[0] for the first furniture
         * row (price included) but never sets its item_no, so the row the
         * catalog opens on would wait for a price that is already there. */
        int first_row = di == 0 && cl->item_data[0].item_no == EMPTY_NO && cat == mCL_MENU_FTR && sel == 0 &&
                        ITEM_IS_FTR(item) && cl->item_data[0].gfx_type == CL_DRAW_FTR;
        if (cl->item_data[di].item_no == item || first_row) {
            if (cl->item_data[di].price == 0) {
                append(out, size, ", not for sale");
            } else {
                char bells[48];
                fmt_bells(bells, sizeof(bells), cl->item_data[di].price);
                append(out, size, ", %s", bells);
            }
        } else if (pending) {
            *pending = 1;
        }
    }
    if (detailed) {
        append(out, size, ". Item %d of %d in %s", sel + 1, menu->item_count, s_catalog_names[cat]);
        if (menu->completed_flag) {
            append(out, size, ", category complete");
        }
        append(out, size, ". Space orders it");
    } else if (pca_verbosity() >= 1) {
        append(out, size, ", %d of %d", sel + 1, menu->item_count);
    }
}

static void describe_design(Submenu* sm, const mTG_tag_c* cur, int idx, int detailed, char* out, int size) {
    Submenu_Overlay_c* ov = sm->overlay;
    char name[96];
    int marked = 0;

    name[0] = '\0';
    if (cur->arrow_dir != 0) {
        game_str(name, sizeof(name), cur->str0, mTG_TAG_SEL_STRING_LEN);
    }
    switch (cur->table) {
        case mTG_TABLE_NEEDLEWORK:
        case mTG_TABLE_CPORIGINAL_NW:
        case mTG_TABLE_GBA_NW:
        case mTG_TABLE_CARD_NW:
            if (ov->needlework_ovl != NULL && idx >= 0 && idx < mNW_DESIGN_COUNT) {
                marked = (ov->needlework_ovl->mark_flg >> idx) & 1;
            }
            break;
        case mTG_TABLE_CPORIGINAL:
            if (ov->cporiginal_ovl != NULL && idx >= 0 && idx < mCO_ORIGINAL_NUM) {
                marked = (ov->cporiginal_ovl->mark_flg >> idx) & 1;
            }
            break;
        default:
            break;
    }
    if (name[0]) {
        snprintf(out, size, "%s", name);
    } else {
        snprintf(out, size, "Design %d", idx + 1);
    }
    if (marked) {
        append(out, size, ", marked");
    }
    if (detailed || pca_verbosity() >= 2) {
        append(out, size, ", pattern %d", idx + 1);
    }
}

static void folder_name_cpmail(Submenu* sm, int folder, char* out, int size) {
    mCM_Ovl_c* cm = sm->overlay->cpmail_ovl;

    out[0] = '\0';
    if (cm != NULL && cm->card_mail != NULL && folder >= 0 && folder < mCD_KEEP_MAIL_PAGE_COUNT) {
        game_str(out, size, cm->card_mail->folder_names[folder], mCD_KEEP_MAIL_FOLDER_NAME_LEN);
    }
}

static void folder_name_cporiginal(Submenu* sm, int folder, char* out, int size) {
    mCO_Ovl_c* co = sm->overlay->cporiginal_ovl;

    out[0] = '\0';
    if (co != NULL && co->card_original != NULL && folder >= 0 && folder < mCO_PAGE_NUM) {
        game_str(out, size, mCO_get_folder_name(sm, folder), mCO_FOLDER_NAME_LEN);
    }
}

/* Describes the tag cursor (tags[0]). detailed = READ_CONTEXT text. */
static void describe_cursor(Submenu* sm, int detailed, char* out, int size, int* pending) {
    Submenu_Overlay_c* ov = sm->overlay;
    mTG_Ovl_c* tg = ov->tag_ovl;
    mTG_tag_c* cur;
    mIV_Ovl_c* inv = ov->inventory_ovl;
    mHD_Ovl_c* hd = ov->hand_ovl;
    Private_c* priv = Common_Get(now_private);
    int focus = sm->current_menu_type;
    int in_inv = stack_has(ov, focus, mSM_OVL_INVENTORY) && inv != NULL;
    int mode = in_inv ? ov->menu_info[mSM_OVL_INVENTORY].data0 : -1;
    int idx;
    u16 held = (hd != NULL) ? hd->info.item : EMPTY_NO;
    char tmp[128];

    out[0] = '\0';
    if (tg == NULL) {
        return;
    }
    cur = &tg->tags[0];
    idx = table_index(cur);

    switch (cur->table) {
        case mTG_TABLE_ITEM:
            describe_pocket(sm, cur, idx, in_inv, detailed, out, size);
            break;

        case mTG_TABLE_MAIL: {
            if (priv == NULL || idx < 0 || idx >= mPr_INVENTORY_MAIL_COUNT) {
                break;
            }
            mail_describe(out, size, &priv->mail[idx], cur, detailed);
            if (mMl_check_not_used_mail(&priv->mail[idx])) {
                snprintf(out, size, "Empty letter slot");
            } else {
                if (in_inv && ((inv->mail_mark_bitfield2 >> idx) & 1)) {
                    append(out, size, ", marked");
                }
                if (in_inv && mode == mSM_IV_OPEN_SEND_MAIL && !((inv->selectable_mail_bitfield >> idx) & 1)) {
                    append(out, size, ", can't send");
                }
            }
            if (detailed) {
                append(out, size, ". Your letters, slot %d of %d", idx + 1, mPr_INVENTORY_MAIL_COUNT);
            } else if (pca_verbosity() >= 2) {
                append(out, size, ", letter slot %d", idx + 1);
            }
            break;
        }

        case mTG_TABLE_MBOX: {
            mHm_hs_c* home = Common_Get(now_home);
            if (home == NULL || idx < 0 || idx >= HOME_MAILBOX_SIZE) {
                snprintf(out, size, "Mailbox slot %d", idx + 1);
                break;
            }
            mail_describe(out, size, &home->mailbox[idx], cur, detailed);
            if (mMl_check_not_used_mail(&home->mailbox[idx])) {
                /* distinct from your "Empty letter slot" next to it */
                snprintf(out, size, "Empty mailbox slot");
            } else if (ov->mailbox_ovl != NULL && ((ov->mailbox_ovl->mark_bitfield >> idx) & 1)) {
                append(out, size, ", marked");
            }
            if (detailed) {
                append(out, size, ". Mailbox, slot %d of %d", idx + 1, HOME_MAILBOX_SIZE);
            } else if (pca_verbosity() >= 2) {
                append(out, size, ", mailbox slot %d", idx + 1);
            }
            break;
        }

        case mTG_TABLE_CPMAIL: {
            mCM_Ovl_c* cm = ov->cpmail_ovl;
            int folder;
            if (cm == NULL || cm->card_mail == NULL || idx < 0 || idx >= mCD_KEEP_MAIL_COUNT) {
                break;
            }
            folder = cm->page_order[0];
            if (folder < 0 || folder >= mCD_KEEP_MAIL_PAGE_COUNT) {
                break;
            }
            mail_describe(out, size, &cm->card_mail->mail[folder][idx], cur, detailed);
            if (mMl_check_not_used_mail(&cm->card_mail->mail[folder][idx])) {
                snprintf(out, size, "Empty storage slot");
            } else if ((cm->mark_bitfield >> idx) & 1) {
                append(out, size, ", marked");
            }
            if (detailed || pca_verbosity() >= 2) {
                append(out, size, ", stored letter %d", idx + 1);
            }
            break;
        }

        case mTG_TABLE_MONEY: {
            char bells[48];
            u32 wallet = priv ? priv->inventory.wallet : 0;
            fmt_bells(bells, sizeof(bells), wallet);
            snprintf(out, size, "Wallet, %s", bells);
            if (held != EMPTY_NO && ITEM_IS_ITEM1(held) && ITEM_NAME_GET_CAT(held) == ITEM1_CAT_MONEY) {
                append(out, size, ", drop to add the Bells");
            } else if (detailed && wallet >= 100) {
                append(out, size, ". Space takes out a bag of Bells");
            }
            break;
        }

        case mTG_TABLE_PLAYER: {
            u16 eq = priv ? priv->equipment : EMPTY_NO;
            if (eq != EMPTY_NO) {
                item_name(tmp, sizeof(tmp), eq);
                snprintf(out, size, "You, %s equipped", tmp);
            } else {
                snprintf(out, size, "You, nothing equipped");
            }
            if (priv != NULL && (detailed || pca_verbosity() >= 1) && priv->cloth.item != EMPTY_NO) {
                item_name(tmp, sizeof(tmp), priv->cloth.item);
                append(out, size, ", wearing %s", tmp);
            }
            if (held != EMPTY_NO && ITEM_IS_ITEM1(held)) {
                switch (ITEM_NAME_GET_CAT(held)) {
                    case ITEM1_CAT_CLOTH:
                        append(out, size, ", drop to wear");
                        break;
                    case ITEM1_CAT_FRUIT:
                        append(out, size, ", drop to eat");
                        break;
                    case ITEM1_CAT_TOOL:
                        append(out, size, ", drop to equip");
                        break;
                    default:
                        break;
                }
            } else if (detailed) {
                append(out, size, ". Drop clothing here to wear it, fruit to eat it, or a tool to equip it");
            }
            break;
        }

        case mTG_TABLE_BG: {
            u16 bg = priv ? priv->backgound_texture : EMPTY_NO;
            if (bg != EMPTY_NO) {
                item_name(tmp, sizeof(tmp), bg);
                snprintf(out, size, "Background, %s", tmp);
            } else {
                snprintf(out, size, "Background");
            }
            if (held != EMPTY_NO) {
                append(out, size, ", drop to use as background");
            }
            break;
        }

        case mTG_TABLE_WCHANGE: {
            static const char* const pages[3] = { "Fish page tab", "Items page tab", "Insect page tab" };
            snprintf(out, size, "%s", (cur->tag_row >= 0 && cur->tag_row < 3) ? pages[cur->tag_row] : "Page tab");
            if (inv != NULL && cur->tag_row == inv->page_order[0]) {
                append(out, size, ", current page");
            }
            if (detailed) {
                append(out, size, ". Space opens it. E also switches pages");
            }
            break;
        }

        case mTG_TABLE_INVENTORY_WC_ORG:
            snprintf(out, size, "Designs tab");
            break;

        case mTG_TABLE_COLLECT: {
            u16 got = EMPTY_NO;
            if (inv != NULL && inv->set_collect_itemNo_proc != NULL && idx >= 0 && idx < mIV_COLLECT_NUM) {
                got = inv->set_collect_itemNo_proc(idx, inv->page_order[0]);
            }
            if (got != EMPTY_NO) {
                item_name(out, size, got);
                append(out, size, ", caught");
            } else {
                snprintf(out, size, "Not caught");
            }
            if (detailed || pca_verbosity() >= 2) {
                append(out, size, ", row %d column %d", cur->tag_row + 1, cur->tag_col + 1);
            }
            break;
        }

        case mTG_TABLE_HANIWA:
            describe_haniwa_slot(sm, idx, detailed, out, size);
            break;

        case mTG_TABLE_CATALOG:
            describe_catalog(sm, cur, detailed, out, size, pending);
            break;

        case mTG_TABLE_CATALOG_WC: {
            int c = cur->tag_row;
            mCL_Ovl_c* cl = ov->catalog_ovl;
            if (c < 0 || c >= mCL_MENU_NUM) {
                break;
            }
            snprintf(out, size, "%s tab", s_catalog_names[c]);
            if (cl != NULL) {
                append(out, size, ", %d items", cl->menu_data[c].item_count);
                if (cl->menu_data[c].completed_flag) {
                    append(out, size, ", complete");
                }
            }
            break;
        }

        case mTG_TABLE_MUSIC_MAIN: {
            int known;
            if (idx < 0 || idx >= mMU_COL_NUM * mMU_ROW_NUM) {
                break;
            }
            known = ChkRoomMusicBox(idx);
            if (known) {
                item_name(out, size, (u16)(ITM_MINIDISK_START + idx));
            } else {
                snprintf(out, size, "Unknown song");
            }
            if (ov->music_ovl != NULL && ChkMusicBox(ov->music_ovl->mark_flg, idx)) {
                append(out, size, ", marked");
            }
            if (detailed || pca_verbosity() >= 2) {
                append(out, size, ", song %d of %d", idx + 1, mMU_COL_NUM * mMU_ROW_NUM);
            }
            break;
        }

        case mTG_TABLE_NEEDLEWORK:
        case mTG_TABLE_CPORIGINAL:
        case mTG_TABLE_CPORIGINAL_NW:
        case mTG_TABLE_GBA:
        case mTG_TABLE_GBA_NW:
        case mTG_TABLE_CARD:
        case mTG_TABLE_CARD_NW:
            describe_design(sm, cur, idx, detailed, out, size);
            break;

        case mTG_TABLE_CPMAIL_WC: {
            folder_name_cpmail(sm, cur->tag_row, tmp, sizeof(tmp));
            snprintf(out, size, "Folder %d", cur->tag_row + 1);
            if (tmp[0]) {
                append(out, size, ", %s", tmp);
            }
            if (ov->cpmail_ovl != NULL && ov->cpmail_ovl->page_order[0] == cur->tag_row) {
                append(out, size, ", open");
            }
            break;
        }

        case mTG_TABLE_CPMAIL_TI:
        case mTG_TABLE_CPORIGINAL_TI: {
            if (cur->table == mTG_TABLE_CPMAIL_TI) {
                folder_name_cpmail(sm, ov->cpmail_ovl ? ov->cpmail_ovl->page_order[0] : -1, tmp, sizeof(tmp));
            } else {
                folder_name_cporiginal(sm, ov->cporiginal_ovl ? mCO_top_folder(sm) : -1, tmp, sizeof(tmp));
            }
            snprintf(out, size, "Folder name%s%s, Space renames", tmp[0] ? ", " : "", tmp);
            break;
        }

        case mTG_TABLE_CPORIGINAL_WC: {
            folder_name_cporiginal(sm, cur->tag_row, tmp, sizeof(tmp));
            snprintf(out, size, "Folder %d", cur->tag_row + 1);
            if (tmp[0]) {
                append(out, size, ", %s", tmp);
            }
            if (ov->cporiginal_ovl != NULL && mCO_top_folder(sm) == cur->tag_row) {
                append(out, size, ", open");
            }
            break;
        }

        default:
            if (cur->arrow_dir != 0) {
                game_str(out, size, cur->str0, mTG_TAG_SEL_STRING_LEN);
            }
            if (!out[0]) {
                snprintf(out, size, "Row %d, column %d", cur->tag_row + 1, cur->tag_col + 1);
            }
            break;
    }
}

/* ------------------------------------------------------------------------- */
/* Popups                                                                    */
/* ------------------------------------------------------------------------- */

static void popup_label(int type, int row, char* out, int size) {
    const u8* str = NULL;

    out[0] = '\0';
    if (mTG_pc_get_label(type, row, &str) > 0 && str != NULL) {
        game_str(out, size, str, mTG_TAG_STR_LEN);
    }
}

static const char* popup_prompt(int type) {
    switch (type) {
        case mTG_TYPE_DUMP_MAIL:
        case mTG_TYPE_DUMP_ITEM:
        case mTG_TYPE_DUMP_MAIL_MARK_CONF:
            return "Throw it out?";
        case mTG_TYPE_TAG_PUT_CHK:
            return "You'll lose that design.";
        case mTG_TYPE_CP_DELETE2:
            return "Delete it?";
        default:
            return NULL;
    }
}

static u32 haniwa_price(Submenu* sm) {
    return sm->overlay->haniwa_ovl ? sm->overlay->haniwa_ovl->price : 0;
}

/* Short name of what is under the cursor, for popup headers. */
static void cursor_short_name(Submenu* sm, char* out, int size) {
    char buf[MENU_TEXT];
    char* sep;
    mTG_Ovl_c* tg = sm->overlay->tag_ovl;
    Private_c* priv = Common_Get(now_private);

    if (tg != NULL && tg->tags[0].table == mTG_TABLE_PLAYER && priv != NULL) {
        if (priv->equipment != EMPTY_NO) {
            item_name(out, size, priv->equipment);
        } else {
            snprintf(out, size, "You");
        }
        return;
    }
    describe_cursor(sm, 0, buf, sizeof(buf), NULL);
    /* keep only the first clause ("apple", "Letter to Bob from Alice");
     * ", " so that "1,000 Bells" stays whole */
    sep = strstr(buf, ", ");
    if (sep) {
        *sep = '\0';
    }
    snprintf(out, size, "%.*s", size - 1, buf); /* popup headers are short; clip */
}

/* Full popup text: "<item>: Grab, Drop, Quit" (+ current option when not the first). */
static void describe_popup(Submenu* sm, int lvl, int detailed, char* out, int size) {
    mTG_tag_c* t = &sm->overlay->tag_ovl->tags[lvl];
    int type = t->type;
    int lines = mTG_pc_get_label(type, 0, NULL);
    const char* prompt = popup_prompt(type);
    char head[160];
    char lab[64];

    out[0] = '\0';
    head[0] = '\0';
    if (lvl == 1) {
        cursor_short_name(sm, head, sizeof(head));
    }

    if (type == mTG_TYPE_HANIWA_PRICE) {
        char bells[48];
        int d = t->tag_col;
        fmt_bells(bells, sizeof(bells), haniwa_price(sm));
        snprintf(out, size, "Set price, %s, %s digit", bells, (d >= 0 && d < 5) ? s_price_digits[d] : "");
        if (detailed || pca_verbosity() >= 1) {
            append(out, size, ". W and S change the digit, A and D choose the digit, Space sets the price");
        }
        return;
    }

    if (head[0]) {
        snprintf(out, size, "%s: ", head);
    }
    if (prompt) {
        append(out, size, "%s ", prompt);
    }
    for (int i = 0; i < lines && i < 8; i++) {
        popup_label(type, i, lab, sizeof(lab));
        append(out, size, "%s%s", i ? ", " : "", lab[0] ? lab : "?");
    }
    if (lines <= 0) {
        append(out, size, "Options");
    }
    if (t->tag_row > 0 && t->tag_row < lines) {
        popup_label(type, t->tag_row, lab, sizeof(lab));
        append(out, size, ". On %s", lab);
    }
    if (detailed) {
        append(out, size, ". %d options, W and S choose, Space selects, Left Shift goes back", lines);
    }
}

/* ------------------------------------------------------------------------- */
/* Titles                                                                    */
/* ------------------------------------------------------------------------- */

static void inventory_title(Submenu* sm, char* out, int size) {
    Submenu_Overlay_c* ov = sm->overlay;
    mSM_MenuInfo_c* mi = &ov->menu_info[mSM_OVL_INVENTORY];
    Private_c* priv = Common_Get(now_private);
    char tmp[128];

    out[0] = '\0';
    switch (mi->data0) {
        case mSM_IV_OPEN_NORMAL:
        case mSM_IV_OPEN_12:
            snprintf(out, size, "Pockets");
            if (pca_verbosity() >= 2 && priv != NULL) {
                int used = 0;
                for (int i = 0; i < mPr_POCKETS_SLOT_COUNT; i++) {
                    used += priv->inventory.pockets[i] != EMPTY_NO;
                }
                append(out, size, ", %d of %d used, %d letters", used, mPr_POCKETS_SLOT_COUNT,
                       mMl_count_use_mail_space(priv->mail, mPr_INVENTORY_MAIL_COUNT));
            }
            break;
        case mSM_IV_OPEN_MAILBOX:
        case mSM_IV_OPEN_HANIWA_ENTRUST:
        case mSM_IV_OPEN_HANIWA_TAKE:
        case mSM_IV_OPEN_CPMAIL:
            /* the overlay pushed on top announces itself */
            break;
        case mSM_IV_OPEN_QUEST:
            /* only slot data1 is selectable; the Give / Quit popup opens at once */
            tmp[0] = '\0';
            if (priv != NULL && mi->data1 >= 0 && mi->data1 < mPr_POCKETS_SLOT_COUNT &&
                priv->inventory.pockets[mi->data1] != EMPTY_NO) {
                if (mPr_GET_ITEM_COND(priv->inventory.item_conditions, mi->data1) == mPr_ITEM_COND_PRESENT) {
                    snprintf(tmp, sizeof(tmp), "present");
                } else {
                    item_name(tmp, sizeof(tmp), priv->inventory.pockets[mi->data1]);
                }
            }
            if (tmp[0]) {
                snprintf(out, size, "Give %s?", tmp);
            } else {
                snprintf(out, size, "Give this item?");
            }
            break;
        case mSM_IV_OPEN_SELL:
            snprintf(out, size, "Sell which item? X marks several");
            break;
        case mSM_IV_OPEN_GIVE:
        case mSM_IV_OPEN_PASSWORD:
            snprintf(out, size, "Give which item?");
            break;
        case mSM_IV_OPEN_SEND_MAIL:
            snprintf(out, size, "Send which letter?");
            if (priv != NULL && mMl_count_use_mail_space(priv->mail, mPr_INVENTORY_MAIL_COUNT) == 0) {
                append(out, size, " You have no letters. Left Shift cancels.");
            }
            break;
        case mSM_IV_OPEN_TAKE:
            snprintf(out, size, mi->data1 == 1 ? "Give which fish?" : mi->data1 == 2 ? "Give which insect?"
                                                                                       : "Give which item?");
            break;
        case mSM_IV_OPEN_PUTIN_FTR:
            snprintf(out, size, "Put away which item?");
            break;
        case mSM_IV_OPEN_MINIDISK:
            snprintf(out, size, "Put in which music?");
            break;
        case mSM_IV_OPEN_SHRINE:
            snprintf(out, size, "Offer which item?");
            break;
        case mSM_IV_OPEN_EXCHANGE: {
            mHD_Ovl_c* hd = ov->hand_ovl;
            if (hd != NULL && hd->info.item != EMPTY_NO) {
                hand_thing_name(tmp, sizeof(tmp), hd->info.item, hd->info.item_cond, 0);
                snprintf(out, size, "Pockets full, holding %s. Drop it on an item to swap, or press Left Shift to %s",
                         tmp, held_lets_go(hd->info.item) ? "let it go" : "drop it on the ground");
            } else {
                snprintf(out, size, "Pockets full");
            }
            break;
        }
        case mSM_IV_OPEN_CURATOR:
            snprintf(out, size, "Donate which item?");
            break;
        default:
            snprintf(out, size, "Pockets");
            break;
    }
}

static void build_title(Submenu* sm, int type, char* out, int size) {
    Submenu_Overlay_c* ov = sm->overlay;
    char tmp[128];

    out[0] = '\0';
    switch (type) {
        case mSM_OVL_INVENTORY:
            inventory_title(sm, out, size);
            break;
        case mSM_OVL_MAILBOX: {
            mHm_hs_c* home = Common_Get(now_home);
            snprintf(out, size, "Mailbox");
            if (home != NULL) {
                append(out, size, ", %d letters", mMl_count_use_mail_space(home->mailbox, HOME_MAILBOX_SIZE));
            }
            break;
        }
        case mSM_OVL_HANIWA:
            snprintf(out, size, ov->menu_info[mSM_OVL_HANIWA].data0 == mSM_HANIWA_OPEN_TAKE ? "Gyroid's items"
                                                                                             : "Gyroid storage");
            break;
        case mSM_OVL_CATALOG: {
            mCL_Ovl_c* cl = ov->catalog_ovl;
            snprintf(out, size, "Catalog");
            if (cl != NULL && cl->page_order[0] < mCL_MENU_NUM) {
                int c = cl->page_order[0];
                append(out, size, ", %s, %d items", s_catalog_names[c], cl->menu_data[c].item_count);
            }
            break;
        }
        case mSM_OVL_MUSIC: {
            int n = 0;
            for (int i = 0; i < mMU_COL_NUM * mMU_ROW_NUM; i++) {
                n += ChkRoomMusicBox(i) ? 1 : 0;
            }
            snprintf(out, size, "Music, %d songs", n);
            break;
        }
        case mSM_OVL_CPMAIL:
            snprintf(out, size, "Letter storage");
            if (ov->cpmail_ovl != NULL) {
                folder_name_cpmail(sm, ov->cpmail_ovl->page_order[0], tmp, sizeof(tmp));
                if (tmp[0]) {
                    append(out, size, ", %s", tmp);
                }
            }
            break;
        case mSM_OVL_TIMEIN:
            snprintf(out, size, "Set the clock");
            if (pca_verbosity() >= 1) {
                append(out, size, ". W and S change, A and D move, Enter confirms");
            }
            break;
        case mSM_OVL_WARNING: {
            int w = ov->menu_info[mSM_OVL_WARNING].data0;
            const char* text = (w >= 0 && w < mWR_WARNING_NUM) ? s_warning_texts[w] : "";
            snprintf(out, size, "%s", text[0] ? text : "Warning");
            if (w == mWR_WARNING_MAILBOX && ov->warning_ovl != NULL) {
                append(out, size, " Yes or No: %s", ov->warning_ovl->selected == 0 ? "Yes" : "No");
            }
            break;
        }
        default:
            if (type > mSM_OVL_NONE && type < mSM_OVL_NUM) {
                snprintf(out, size, "%s", s_menu_titles[type]);
            }
            break;
    }
}

/* ------------------------------------------------------------------------- */
/* Clock (TIMEIN)                                                            */
/* ------------------------------------------------------------------------- */

static void timein_value_text(const mTI_Ovl_c* ti, int sel, int with_name, char* out, int size) {
    int hour = ti->values[mTI_IDX_HOUR] % 24;
    int min = ti->values[mTI_IDX_MIN] % 60;
    int month = ti->values[mTI_IDX_MONTH];
    int day = ti->values[mTI_IDX_DAY];
    int year = GAME_YEAR_MIN + ti->values[mTI_IDX_YEAR];
    int wd = -1;

    if (month >= 1 && month <= 12 && day >= 1 && day <= 31) {
        wd = lbRTC_Week((lbRTC_year_t)year, (lbRTC_month_t)month, (lbRTC_day_t)day);
    }
    out[0] = '\0';
    switch (sel) {
        case mTI_IDX_HOUR: {
            int h12 = hour % 12 == 0 ? 12 : hour % 12;
            snprintf(out, size, "%s%d %s", with_name ? "Hour, " : "", h12, hour < 12 ? "AM" : "PM");
            break;
        }
        case mTI_IDX_MIN:
            snprintf(out, size, "%s%02d", with_name ? "Minute, " : "", min);
            break;
        case mTI_IDX_MONTH:
            snprintf(out, size, "%s%s", with_name ? "Month, " : "",
                     (month >= 1 && month <= 12) ? s_month_names[month - 1] : "?");
            break;
        case mTI_IDX_DAY:
            snprintf(out, size, "%s%d", with_name ? "Day, " : "", day);
            if (wd >= 0 && wd < 7) {
                append(out, size, ", %s", s_weekday_names[wd]);
            }
            break;
        case mTI_IDX_YEAR:
            snprintf(out, size, "%s%d", with_name ? "Year, " : "", year);
            break;
        default: {
            char t[48], d[96];
            t[0] = d[0] = '\0';
            pca_fmt_time(t, sizeof(t), hour, min);
            if (!t[0]) {
                snprintf(t, sizeof(t), "%d:%02d", hour, min);
            }
            /* the year matters while setting the clock: always say it
             * (pca_fmt_date leaves it out below verbosity 2) */
            snprintf(d, sizeof(d), "%s%s%s %d, %d", (wd >= 0 && wd < 7) ? s_weekday_names[wd] : "",
                     (wd >= 0 && wd < 7) ? ", " : "", (month >= 1 && month <= 12) ? s_month_names[month - 1] : "?",
                     day, year);
            if (sel == mTI_IDX_OK) {
                snprintf(out, size, "OK, %s, %s. Space or Enter confirms", t, d);
            } else {
                snprintf(out, size, "%s, %s", t, d); /* sel -1: summary only */
            }
            break;
        }
    }
}

static void update_timein(Submenu* sm) {
    mTI_Ovl_c* ti = sm->overlay->timeIn_ovl;
    char text[256], key[64];
    int sel, val;

    if (ti == NULL) {
        return;
    }
    sel = ti->sel_idx;
    if (sel < 0 || sel > mTI_IDX_OK) {
        return;
    }
    val = sel < mTI_IDX_NUM ? ti->values[sel] : -1;
    if (sel == s.ti_sel && val == s.ti_val) {
        return;
    }
    timein_value_text(ti, sel, sel != s.ti_sel, text, sizeof(text));
    snprintf(key, sizeof(key), "ti:%d:%d", sel, val);
    menu_say(text, key);
    {
        char ctx[400], sum[200], named[160];
        timein_value_text(ti, -1, 0, sum, sizeof(sum));
        timein_value_text(ti, sel, 1, named, sizeof(named));
        if (sel < mTI_IDX_NUM) {
            snprintf(ctx, sizeof(ctx), "Clock: %s. Editing %s", sum, named);
        } else {
            snprintf(ctx, sizeof(ctx), "%s", named);
        }
        pca_set_context_text(ctx);
    }
    pca_log("MENU timein sel=%d val=%d", sel, val);
    s.ti_sel = sel;
    s.ti_val = val;
}

/* ------------------------------------------------------------------------- */
/* Warning                                                                   */
/* ------------------------------------------------------------------------- */

static void update_warning(Submenu* sm) {
    Submenu_Overlay_c* ov = sm->overlay;
    int w = ov->menu_info[mSM_OVL_WARNING].data0;
    char key[32];

    if (ov->warning_ovl == NULL || w != mWR_WARNING_MAILBOX) {
        return;
    }
    if (ov->warning_ovl->selected != s.warn_sel) {
        if (s.warn_sel >= 0) {
            snprintf(key, sizeof(key), "wr:%d", ov->warning_ovl->selected);
            menu_say(ov->warning_ovl->selected == 0 ? "Yes" : "No", key);
        }
        s.warn_sel = ov->warning_ovl->selected;
    }
}

/* ------------------------------------------------------------------------- */
/* Hand (held item)                                                          */
/* ------------------------------------------------------------------------- */

/* Speaks picked up / placed / swapped. Returns 1 when it spoke. */
static int update_hand(Submenu* sm) {
    Submenu_Overlay_c* ov = sm->overlay;
    mHD_Ovl_c* hd = ov->hand_ovl;
    mTG_Ovl_c* tg = ov->tag_ovl;
    u16 item;
    u32 cond;
    int mail;
    int was, now;
    char prev_name[128], now_name[128], text[MENU_TEXT];

    if (hd == NULL) {
        s.hand_valid = 0;
        return 0;
    }
    item = hd->info.item;
    cond = hd->info.item_cond;
    mail = !mMl_check_not_used_mail(&hd->info.mail);
    if (!s.hand_valid) {
        s.hand_valid = 1;
        s.hand_item = item;
        s.hand_cond = cond;
        s.hand_mail = mail;
        s.hand_ret = (item != EMPTY_NO || mail) && hd->info.ret_flag;
        hand_name_now(sm, s.hand_name, sizeof(s.hand_name), hd);
        return 0;
    }
    if (item == s.hand_item && mail == s.hand_mail && (item == EMPTY_NO || cond == s.hand_cond)) {
        /* mHD_open_end_proc clears ret_flag on the very frame the hand
         * empties, so remember that B sent the held thing back */
        if ((item != EMPTY_NO || mail) && hd->info.ret_flag) {
            s.hand_ret = 1;
        }
        return 0;
    }

    was = s.hand_item != EMPTY_NO || s.hand_mail;
    now = item != EMPTY_NO || mail;
    snprintf(prev_name, sizeof(prev_name), "%s", s.hand_name[0] ? s.hand_name : "item");
    hand_name_now(sm, now_name, sizeof(now_name), hd);
    text[0] = '\0';

    if (!was && now) {
        snprintf(text, sizeof(text), "Holding %s", now_name);
    } else if (was) {
        int tbl = tg ? tg->tags[0].table : -1;
        int idx = tg ? table_index(&tg->tags[0]) : -1;
        u16 pi = s.hand_item;
        int pcat = (pi != EMPTY_NO && ITEM_IS_ITEM1(pi)) ? ITEM_NAME_GET_CAT(pi) : -1;

        if (s.hand_ret || hd->info.ret_flag) {
            snprintf(text, sizeof(text), "Put back %s", prev_name);
        } else if (tbl == mTG_TABLE_PLAYER || ITEM_IS_RSVCLOTH(pi) ||
                   (ITEM_IS_MYUMBRELLA_TOOL(pi) && Common_Get(now_private) != NULL &&
                    Common_Get(now_private)->equipment == pi)) {
            /* own designs are worn or held as an umbrella straight from the
             * design list (mTG_nw_st_wear_proc / _umbrella_proc, hold_tbl NUM) */
            if (pcat == ITEM1_CAT_CLOTH || ITEM_IS_RSVCLOTH(pi)) {
                snprintf(text, sizeof(text), "Wearing %s", prev_name);
            } else if (pcat == ITEM1_CAT_FRUIT || pcat == ITEM1_CAT_KABU) {
                /* mHD_open_end_proc_item_type3: fruit and turnips are eaten */
                snprintf(text, sizeof(text), "Ate %s", prev_name);
            } else if (pcat == ITEM1_CAT_TOOL) {
                snprintf(text, sizeof(text), "Equipped %s", prev_name);
            } else {
                snprintf(text, sizeof(text), "Placed %s", prev_name);
            }
        } else if (tbl == mTG_TABLE_MONEY) {
            Private_c* priv = Common_Get(now_private);
            char bells[48];
            fmt_bells(bells, sizeof(bells), priv ? priv->inventory.wallet : 0);
            snprintf(text, sizeof(text), "Added to wallet, %s", bells);
        } else if (tbl == mTG_TABLE_BG) {
            snprintf(text, sizeof(text), "Background set to %s", prev_name);
        } else if ((tbl == mTG_TABLE_MAIL || tbl == mTG_TABLE_MBOX || tbl == mTG_TABLE_CPMAIL) && !s.hand_mail) {
            snprintf(text, sizeof(text), "Attached %s to the letter", prev_name);
        } else if (tbl == mTG_TABLE_HANIWA) {
            snprintf(text, sizeof(text), "Put %s with the gyroid", prev_name);
        } else {
            snprintf(text, sizeof(text), "Placed %s", prev_name);
            if (pca_verbosity() >= 2 && idx >= 0) {
                append(text, sizeof(text), ", slot %d", idx + 1);
            }
        }
        if (now) {
            append(text, sizeof(text), ". Holding %s", now_name);
            if (ov->inventory_ovl != NULL && ov->menu_info[mSM_OVL_INVENTORY].data0 == mSM_IV_OPEN_EXCHANGE &&
                !hd->info.ret_flag) {
                /* full-pockets swap: only closing empties the hand */
                append(text, sizeof(text), ". Space on another item swaps again; Left Shift %s",
                       held_lets_go(item) ? "lets it go" : "drops it on the ground");
            }
        }
    }

    pca_log("MENU hand %04X(%d) -> %04X(%d) mail %d->%d", (unsigned)s.hand_item, (int)s.hand_cond, (unsigned)item,
            (int)cond, s.hand_mail, mail);
    s.hand_item = item;
    s.hand_cond = cond;
    s.hand_mail = mail;
    s.hand_ret = now && hd->info.ret_flag;
    snprintf(s.hand_name, sizeof(s.hand_name), "%s", now ? now_name : "");
    if (text[0]) {
        s.queue_next = 0;
        menu_say_now(text, PCA_F_INTERRUPT);
        s.hand_speech_frame = g_pca.frame;
        pca_set_context_text(text);
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Tag-using overlays                                                        */
/* ------------------------------------------------------------------------- */

/* Page / category / folder flips. Returns 1 while a flip animates (cursor
 * narration waits so it describes the new page). */
static int update_pages(Submenu* sm, int type) {
    Submenu_Overlay_c* ov = sm->overlay;
    char text[160];

    if (type == mSM_OVL_INVENTORY && ov->inventory_ovl != NULL) {
        mIV_Ovl_c* inv = ov->inventory_ovl;
        int page = inv->page_order[0];
        if (inv->page_move_timer != 0) {
            return 1;
        }
        if (page != s.iv_page) {
            if (s.iv_page >= 0) {
                if (page == mIV_PAGE_FISH_COLLECTION) {
                    snprintf(text, sizeof(text), "Fish page, %d of %d caught", collect_caught_count(inv, page),
                             mIV_COLLECT_NUM);
                } else if (page == mIV_PAGE_INSECT_COLLECTION) {
                    snprintf(text, sizeof(text), "Insect page, %d of %d caught", collect_caught_count(inv, page),
                             mIV_COLLECT_NUM);
                } else {
                    snprintf(text, sizeof(text), "Items page");
                }
                menu_say_now(text, PCA_F_INTERRUPT);
                set_queue_next();
                s.page_spoke_frame = g_pca.frame;
                pca_log("MENU page %d", page);
            }
            s.iv_page = page;
        }
    } else if (type == mSM_OVL_CATALOG && ov->catalog_ovl != NULL) {
        mCL_Ovl_c* cl = ov->catalog_ovl;
        int c = cl->page_order[0];
        if (cl->page_timer != 0) {
            return 1;
        }
        if (c != s.cl_page) {
            if (s.cl_page >= 0 && c >= 0 && c < mCL_MENU_NUM) {
                snprintf(text, sizeof(text), "%s, %d items%s", s_catalog_names[c], cl->menu_data[c].item_count,
                         cl->menu_data[c].completed_flag ? ", complete" : "");
                menu_say_now(text, PCA_F_INTERRUPT);
                set_queue_next();
                s.page_spoke_frame = g_pca.frame;
                pca_log("MENU catalog page %d", c);
            }
            s.cl_page = c;
        }
    } else if (type == mSM_OVL_CPMAIL && ov->cpmail_ovl != NULL) {
        mCM_Ovl_c* cm = ov->cpmail_ovl;
        int fo = cm->page_order[0];
        if (cm->page_move_timer != 0) {
            return 1;
        }
        if (fo != s.folder) {
            if (s.folder >= 0) {
                char nm[64];
                folder_name_cpmail(sm, fo, nm, sizeof(nm));
                snprintf(text, sizeof(text), "Folder %d%s%s", fo + 1, nm[0] ? ", " : "", nm);
                menu_say_now(text, PCA_F_INTERRUPT);
                set_queue_next();
            }
            s.folder = fo;
        }
    } else if (type == mSM_OVL_CPORIGINAL && ov->cporiginal_ovl != NULL) {
        mCO_Ovl_c* co = ov->cporiginal_ovl;
        int fo = co->page_order[0];
        if (co->timer != 0) {
            return 1;
        }
        if (fo != s.folder) {
            if (s.folder >= 0) {
                char nm[64];
                folder_name_cporiginal(sm, fo, nm, sizeof(nm));
                snprintf(text, sizeof(text), "Folder %d%s%s", fo + 1, nm[0] ? ", " : "", nm);
                menu_say_now(text, PCA_F_INTERRUPT);
                set_queue_next();
            }
            s.folder = fo;
        }
    }
    return 0;
}

/* Gyroid reactions ("Got it!", "Thank you very much!", "You can't afford that."). */
static void update_haniwa_msg(Submenu* sm) {
    mHW_Ovl_c* hw = sm->overlay->haniwa_ovl;
    char text[64];

    if (hw == NULL) {
        return;
    }
    if (hw->msg_idx != s.hw_msg) {
        int prev = s.hw_msg;
        s.hw_msg = hw->msg_idx;
        if (prev < -1) {
            return; /* baseline */
        }
        switch (hw->msg_idx) {
            case mHW_MSG_KASIKO:
            case mHW_MSG_MOU:
            case mHW_MSG_OKANE:
            case mHW_MSG_MAIDO:
                game_str(text, sizeof(text), hw->msg, mHW_OVL_MSG_SIZE);
                if (text[0]) {
                    pca_say(text, 0);
                    s.last_speech_frame = g_pca.frame;
                    pca_log("MENU gyroid says '%s'", text);
                }
                break;
            default:
                break;
        }
    }
}

/* What a decorating choice did, for the close announcement. Mech speaks the
 * rest once the room has changed: Put on Wall / Spread on Floor ("Wallpaper
 * now X; Y went to your pockets") and a design's mannequin or umbrella
 * (mTG_nw_drop_furniture reserves it: "Placed mannequin wearing X 1 north"). */
static void choice_effect(Submenu* sm) {
    mTG_Ovl_c* tg = sm->overlay->tag_ovl;
    const char* design = s.choice_item[0] ? s.choice_item : "your design";

    s.choice_note[0] = '\0';
    switch (s.choice_type) {
        case mTG_TYPE_TAG_NW_SEL_STK_PATTERN:
            /* reached from Use on Walls (row 2) or Use on Floor (row 3) of
             * the level-2 popup (mTG_nw_stk_pat_proc reads tags[2]) */
            if (s.choice_row <= 1 && tg != NULL) {
                int floor = tg->tags[2].tag_row == 3;
                snprintf(s.choice_note, sizeof(s.choice_note), "%s now show%s %s%s", floor ? "Floor" : "Walls",
                         floor ? "s" : "", design, s.choice_row == 1 ? ", mixed up" : "");
            }
            break;
        default:
            break;
    }
}

/* Remembers the popup option chosen with A this frame. */
static void track_choice(Submenu* sm) {
    u32 trig = sm->overlay->menu_control.trigger;
    char lab[40];

    if (s.lvl < 1 || s.pop_type <= mTG_TYPE_NONE || s.pop_type == mTG_TYPE_HANIWA_PRICE) {
        return;
    }
    if (!(trig & BUTTON_A) || s.pop_scale < 1.0f) {
        return;
    }
    popup_label(s.pop_type, s.pop_row, lab, sizeof(lab));
    if (lab[0]) {
        snprintf(s.last_choice, sizeof(s.last_choice), "%s", lab);
        s.last_choice_frame = g_pca.frame;
        s.choice_type = s.pop_type;
        s.choice_row = s.pop_row;
        /* the slot still holds the thing for throw-away / open animations */
        cursor_short_name(sm, s.choice_item, sizeof(s.choice_item));
        choice_effect(sm);
        pca_log("MENU chose '%s' (type %d row %d) on '%s'%s%s", lab, s.pop_type, s.pop_row, s.choice_item,
                s.choice_note[0] ? ": " : "", s.choice_note);
    }
}

/* Result of a popup choice that returns to the cursor instead of closing the
 * menu (the item itself changes after an animation). */
static void make_result_prefix(char* out, int size) {
    int recent = s.last_choice[0] && g_pca.frame - s.last_choice_frame <= CHOICE_RECENT_FRAMES;

    out[0] = '\0';
    if (!recent) {
        return;
    }
    switch (s.choice_type) {
        case mTG_TYPE_DUMP_ITEM:
        case mTG_TYPE_DUMP_MAIL:
            if (strcmp(s.last_choice, "Yes") == 0) {
                snprintf(out, size, "Threw away %s", s.choice_item[0] ? s.choice_item : "it");
            }
            break;
        case mTG_TYPE_DUMP_MAIL_MARK_CONF:
            if (strcmp(s.last_choice, "Yes") == 0) {
                snprintf(out, size, "Threw away the marked letters");
            }
            break;
        case mTG_TYPE_PRESENT_ITEM:
            if (strcmp(s.last_choice, "Open") == 0) {
                snprintf(out, size, "Opened the present");
            }
            break;
        case mTG_TYPE_FIELD_HUKUBUKURO:
        case mTG_TYPE_FIELD_HUKUBUKURO_BURY:
        case mTG_TYPE_ROOM_HUKUBUKURO:
        case mTG_TYPE_OTHER_HUKUBUKURO:
            if (strcmp(s.last_choice, "Open") == 0) {
                snprintf(out, size, "Opened the grab bag");
            }
            break;
        default:
            break;
    }
}

/* The focused overlay is sliding out (closing). */
static int overlay_closing(Submenu* sm, int type) {
    mSM_MenuInfo_c* mi = &sm->overlay->menu_info[type];

    return mi->proc_status == mSM_OVL_PROC_END ||
           (mi->proc_status == mSM_OVL_PROC_MOVE && mi->next_proc_status == mSM_OVL_PROC_END);
}

/* First frame of a slide-out: in the full-pockets swap screen, B / Start
 * disposes of the held thing (mTG_exchange_proc) without emptying the hand. */
static void note_closing(Submenu* sm, int type) {
    Submenu_Overlay_c* ov = sm->overlay;
    mHD_Ovl_c* hd = ov->hand_ovl;
    u16 item;
    char name[128];

    s.close_note[0] = '\0';
    if (type != mSM_OVL_INVENTORY || ov->menu_info[mSM_OVL_INVENTORY].data0 != mSM_IV_OPEN_EXCHANGE || hd == NULL) {
        return;
    }
    item = hd->info.item;
    if (item == EMPTY_NO) {
        return;
    }
    hand_name_now(sm, name, sizeof(name), hd);
    if (ITEM_IS_ITEM1(item) &&
        (ITEM_NAME_GET_CAT(item) == ITEM1_CAT_FISH || ITEM_NAME_GET_CAT(item) == ITEM1_CAT_INSECT)) {
        snprintf(s.close_note, sizeof(s.close_note), "Released %s", name);
    } else if (ITEM_IS_BALLOON(item)) {
        snprintf(s.close_note, sizeof(s.close_note), "Let go of %s", name);
    } else {
        snprintf(s.close_note, sizeof(s.close_note), "Dropped %s", name);
    }
    pca_log("MENU exchange close: %s", s.close_note);
}

static void update_tag(Submenu* sm, int type) {
    Submenu_Overlay_c* ov = sm->overlay;
    mTG_Ovl_c* tg = ov->tag_ovl;
    int lvl;
    int hand_spoke;
    int flipping;

    if (tg == NULL) {
        s.lvl = -2;
        return;
    }
    lvl = tag_level(tg);
    track_choice(sm);
    hand_spoke = update_hand(sm);
    if (overlay_closing(sm, type)) {
        /* Drop / Sell / Give / B: nothing to narrate while it slides away */
        if (!s.closing_seen) {
            s.closing_seen = 1;
            note_closing(sm, type);
        }
        s.lvl = -2;
        return;
    }
    s.closing_seen = 0;
    flipping = update_pages(sm, type);
    if (type == mSM_OVL_HANIWA) {
        update_haniwa_msg(sm);
    }

    if (lvl < 0 || flipping) {
        s.lvl = lvl < 0 ? -1 : s.lvl;
        return;
    }

    if (lvl == 0) {
        mTG_tag_c* cur = &tg->tags[0];
        int idx = table_index(cur);
        int pending = 0;
        char text[MENU_TEXT];
        char key[MENU_TEXT + 48];
        int pos_changed = cur->table != s.cur_tbl || idx != s.cur_idx;
        int moved = pos_changed || s.lvl != 0;

        if (s.lvl >= 1) {
            /* back from a popup without the menu closing: the choice is done */
            if (!s.result_prefix[0]) {
                make_result_prefix(s.result_prefix, sizeof(s.result_prefix));
            }
            s.last_choice[0] = '\0';
        }
        if (ov->inventory_ovl != NULL && ov->inventory_ovl->remove_timer > 0 && s.remove_wait < REMOVE_WAIT_MAX) {
            /* throw-away / present / grab-bag animation: the slot changes when
             * it ends. s.lvl is kept so the cursor is re-read then; no A press
             * is taken as a popup choice meanwhile. */
            s.remove_wait++;
            s.pop_scale = 0.0f;
            return;
        }
        s.remove_wait = 0;
        describe_cursor(sm, 0, text, sizeof(text), &pending);
        if (!text[0]) {
            s.lvl = lvl;
            return;
        }
        if (moved) {
            s.cur_wait = 0;
        }
        if (pending && s.cur_wait < CATALOG_PRICE_WAIT) {
            s.cur_wait++;
            s.cur_tbl = cur->table;
            s.cur_idx = idx;
            s.lvl = lvl;
            return;
        }
        if (moved || strcmp(text, s.cur_text) != 0) {
            int tab_just_spoken = cur->table == mTG_TABLE_WCHANGE && ov->inventory_ovl != NULL &&
                                  cur->tag_row == ov->inventory_ovl->page_order[0] &&
                                  g_pca.frame - s.page_spoke_frame <= 2;
            s.cur_wait = 0;
            if (s.choice_kept) {
                /* back on the pockets with the menu open: that choice is done */
                s.choice_kept = 0;
                s.last_choice[0] = '\0';
                s.choice_note[0] = '\0';
            }
            if ((hand_spoke && !pos_changed) || tab_just_spoken) {
                /* the hand / page announcement already covers this change
                 * (R puts the cursor on the new page's tab) */
                s.result_prefix[0] = '\0';
            } else {
                char shown[MENU_TEXT + 128];
                char said[MENU_TEXT + 300];
                if (!(cur->table != s.cur_tbl &&
                      letter_table_entry(sm, cur, idx, s.cur_tbl < 0, text, shown, sizeof(shown)))) {
                    snprintf(shown, sizeof(shown), "%s", text);
                }
                if (s.result_prefix[0] && cur->table == mTG_TABLE_ITEM && strcmp(text, "Empty") == 0) {
                    /* "It's in your letters, slot 1. Empty" sounds like the
                     * letter slot is empty: name the pocket slot */
                    snprintf(shown, sizeof(shown), "Empty item slot");
                }
                if (s.result_prefix[0]) {
                    snprintf(said, sizeof(said), "%s. %s", s.result_prefix, shown);
                    s.result_prefix[0] = '\0';
                } else {
                    snprintf(said, sizeof(said), "%s", shown);
                }
                snprintf(key, sizeof(key), "cur:%d:%d:%d:%s", type, cur->table, idx, text);
                menu_say(said, key);
                pca_log("MENU cursor tbl=%d idx=%d '%s'", cur->table, idx, said);
            }
            {
                char detail[MENU_TEXT];
                describe_cursor(sm, 1, detail, sizeof(detail), NULL);
                pca_set_context_text(detail);
            }
            snprintf(s.cur_text, sizeof(s.cur_text), "%s", text);
        }
        s.cur_tbl = cur->table;
        s.cur_idx = idx;
        s.pop_type = -1;
    } else {
        mTG_tag_c* t = &tg->tags[lvl];
        char text[MENU_TEXT];
        char key[96];

        if (lvl < s.lvl && s.lvl >= 1 && s.pop_types[lvl] == t->type && t->type != mTG_TYPE_HANIWA_PRICE) {
            /* a nested popup closed: back on this one, say only the option */
            popup_label(t->type, t->tag_row, text, sizeof(text));
            snprintf(key, sizeof(key), "back:%d:%d:%d:%d", lvl, t->type, t->tag_row, (int)g_pca.frame);
            menu_say(text, key);
            {
                char detail[MENU_TEXT];
                describe_popup(sm, lvl, 1, detail, sizeof(detail));
                pca_set_context_text(detail);
            }
            s.pop_type = t->type;
            s.pop_row = t->tag_row;
            s.pop_lvl = lvl;
        } else if (lvl != s.lvl || t->type != s.pop_type || lvl != s.pop_lvl) {
            describe_popup(sm, lvl, 0, text, sizeof(text));
            snprintf(key, sizeof(key), "pop:%d:%d:%d", lvl, t->type, (int)g_pca.frame);
            menu_say(text, key);
            {
                char detail[MENU_TEXT];
                describe_popup(sm, lvl, 1, detail, sizeof(detail));
                pca_set_context_text(detail);
            }
            pca_log("MENU popup lvl=%d type=%d '%s'", lvl, t->type, text);
            s.pop_type = t->type;
            s.pop_row = t->tag_row;
            s.pop_lvl = lvl;
            s.pop_types[lvl] = t->type;
            s.pop_price = haniwa_price(sm);
            s.pop_digit = t->tag_col;
        } else if (t->type == mTG_TYPE_HANIWA_PRICE) {
            u32 price = haniwa_price(sm);
            if (price != s.pop_price) {
                char bells[64];
                fmt_bells(bells, sizeof(bells), price);
                if (price == 0) {
                    append(bells, sizeof(bells), ", free"); /* A with 0 sets mHm_HANIWA_TRADE_0 */
                }
                snprintf(key, sizeof(key), "price:%u", (unsigned)price);
                menu_say(bells, key);
                s.pop_price = price;
            }
            if (t->tag_col != s.pop_digit) {
                int d = t->tag_col;
                snprintf(key, sizeof(key), "digit:%d", d);
                menu_say((d >= 0 && d < 5) ? s_price_digits[d] : "digit", key);
                s.pop_digit = d;
            }
        } else if (t->tag_row != s.pop_row) {
            int lines = mTG_pc_get_label(t->type, 0, NULL);
            popup_label(t->type, t->tag_row, text, sizeof(text));
            if (pca_verbosity() >= 2 && lines > 0) {
                append(text, sizeof(text), ", %d of %d", t->tag_row + 1, lines);
            }
            snprintf(key, sizeof(key), "opt:%d:%d:%d", lvl, t->type, t->tag_row);
            menu_say(text, key);
            pca_log("MENU option %d '%s'", t->tag_row, text);
            s.pop_row = t->tag_row;
        }
        s.pop_scale = t->scale;
        /* s.lvl > 0 makes the cursor re-read when the popup closes */
    }
    s.lvl = lvl;
}

/* ------------------------------------------------------------------------- */
/* Focus changes, open / close                                               */
/* ------------------------------------------------------------------------- */

static void reset_tracking(void) {
    s.lvl = -2;
    s.cur_tbl = -1;
    s.cur_idx = -1;
    s.cur_text[0] = '\0';
    s.cur_wait = 0;
    s.pop_type = -1;
    s.pop_row = -1;
    s.pop_lvl = -1;
    s.pop_scale = 0.0f;
    for (int i = 0; i < mTG_TAG_NUM; i++) {
        s.pop_types[i] = -1;
    }
    s.hand_valid = 0;
    s.hand_ret = 0;
    s.hand_name[0] = '\0';
    s.warn_sel = -1;
    s.ti_sel = -1;
    s.ti_val = -1;
    s.hw_msg = -2;
    s.remove_wait = 0;
    s.result_prefix[0] = '\0';
    s.closing_seen = 0;
}

static void on_focus(Submenu* sm, int prev, int type) {
    Submenu_Overlay_c* ov = sm->overlay;
    int returning = 0;
    int prev_foreign = prev > mSM_OVL_NONE && prev < mSM_OVL_NUM && !menu_type_owned(prev);
    char title[MENU_TEXT];

    /* back to an overlay that was under the previous focus (a warning,
     * letter or design list closed): re-read the cursor, no title */
    for (int i = 1; i < s.prev_stack_n; i++) {
        if (s.prev_stack[i] == type) {
            returning = 1;
            break;
        }
    }
    if (prev_foreign && !menu_type_owned(type)) {
        /* "Is this OK?" -> letter, address book -> letter: the editor or
         * menu2 speaks its result on such a switch */
        s.foreign_switch_frame = g_pca.frame;
    }
    s.focus_frame = g_pca.frame;
    s.owned = menu_type_owned(type);
    reset_tracking();
    pca_channel_reset(PCA_CH_MENU);
    s.queue_next = 0;
    /* a design-list choice that closes the menu (Basic Paste, Use on Floor,
     * Drop as Clothes) hands focus back to the pockets for a few frames
     * first: keep it for the close line. The next cursor read drops it if
     * the menu stays open. */
    s.choice_kept = returning && s.last_choice[0] && g_pca.frame - s.last_choice_frame < CHOICE_RECENT_FRAMES;
    if (!s.choice_kept) {
        s.last_choice[0] = '\0';
        s.choice_note[0] = '\0';
    }
    s.close_note[0] = '\0';

    /* page baselines: no announcement for the page we open on */
    s.iv_page = ov->inventory_ovl ? ov->inventory_ovl->page_order[0] : -1;
    s.cl_page = ov->catalog_ovl ? ov->catalog_ovl->page_order[0] : -1;
    s.folder = -1;
    if (type == mSM_OVL_CPMAIL && ov->cpmail_ovl) {
        s.folder = ov->cpmail_ovl->page_order[0];
    } else if (type == mSM_OVL_CPORIGINAL && ov->cporiginal_ovl) {
        s.folder = ov->cporiginal_ovl->page_order[0];
    }
    if (ov->warning_ovl && type == mSM_OVL_WARNING) {
        s.warn_sel = ov->warning_ovl->selected;
    }

    pca_log("MENU focus %d -> %d (mode %d, owned %d, returning %d)", prev, type,
            ov->menu_info[type].data0, s.owned, returning);

    if (!s.owned) {
        /* nobody narrates it: at least say what opened */
        if (!menu_type_mine(type) && !pca_editor_handles(type) && !pca_menu2_handles(type) && !returning) {
            build_title(sm, type, title, sizeof(title));
            menu_say_now(title, PCA_F_INTERRUPT);
        }
        return;
    }
    if (returning) {
        /* the cursor is re-read in update_tag. Back from the editor's or
         * menu2's overlay right after their result ("Letter written.",
         * "Letter cancelled"): queue behind it instead of cutting it off,
         * and say where a new letter went. Closing a letter being read
         * (no result, maybe still speaking) keeps the interrupt. */
        int after_result = prev_foreign &&
                           (prev == mSM_OVL_EDITENDCHK || prev == mSM_OVL_ADDRESS ||
                            (s.foreign_switch_frame != 0 &&
                             g_pca.frame - s.foreign_switch_frame < FOREIGN_RECENT_FRAMES));
        if (after_result) {
            set_queue_next();
            pca_log("MENU back after a result: cursor read queues");
            if (type == mSM_OVL_INVENTORY && s.mail_mask_valid) {
                u32 added = pocket_mail_mask() & ~s.mail_mask;
                for (int i = 0; i < mPr_INVENTORY_MAIL_COUNT && i < 32; i++) {
                    if ((added >> i) & 1) {
                        snprintf(s.result_prefix, sizeof(s.result_prefix), "It's in your letters, slot %d", i + 1);
                        pca_log("MENU new letter in slot %d", i + 1);
                        break;
                    }
                }
            }
        }
        return;
    }
    build_title(sm, type, title, sizeof(title));
    if (title[0]) {
        menu_say_now(title, PCA_F_INTERRUPT);
        pca_set_context_text(title);
        /* the first cursor / field read queues behind the title; a warning
         * has no such read, so its Yes / No toggles interrupt */
        if (type != mSM_OVL_WARNING) {
            set_queue_next();
        }
    }
}

static void on_close(void) {
    pca_log("MENU closed (root %d owned %d, focus owned %d)", s.root, s.root_owned, s.owned);
    /* A stack that closes while the editor's or menu2's overlay has focus
     * (letter storage, "Is this OK?") is theirs to announce. */
    if (s.root_owned && s.owned) {
        char text[sizeof(s.choice_note) + 16];
        int flags = g_pca.frame - s.hand_speech_frame < 20 ? 0 : PCA_F_INTERRUPT;
        if (s.root == mSM_OVL_TIMEIN) {
            /* Start or A on OK always commits the clock (mTI_window_close) */
            snprintf(text, sizeof(text), "Clock set");
        } else if (s.close_note[0]) {
            snprintf(text, sizeof(text), "%s. Closed", s.close_note);
        } else if (s.choice_note[0] && g_pca.frame - s.last_choice_frame < CHOICE_RECENT_FRAMES) {
            snprintf(text, sizeof(text), "%s. Closed", s.choice_note);
        } else if (s.last_choice[0] && g_pca.frame - s.last_choice_frame < CHOICE_RECENT_FRAMES &&
                   strcmp(s.last_choice, "Quit") != 0) {
            snprintf(text, sizeof(text), "%s. Closed", s.last_choice);
        } else {
            snprintf(text, sizeof(text), "Closed");
        }
        /* queue behind a hand announcement just made, or behind the result
         * another module spoke for its overlay that just slid away */
        if (g_pca.frame - s.foreign_frame < FOREIGN_RECENT_FRAMES) {
            flags = 0;
        }
        menu_say_now(text, flags);
    }
    if (s.owned) {
        /* C must not re-read the closed menu's cursor or popup (the mailbox
         * slot, a warning), also when the stack's root is another module's
         * or the scene changed; a dialogue page or another module's text
         * spoken next sets its own */
        pca_set_context_text("");
        pca_log("MENU context cleared (menu closed)");
    }
    s.open = 0;
    s.focus = -1;
    s.owned = 0;
    s.root = -1;
    s.root_owned = 0;
    s.queue_next = 0;
    s.last_choice[0] = '\0';
    s.choice_note[0] = '\0';
    s.close_note[0] = '\0';
    s.choice_kept = 0;
    s.prev_stack_n = 0;
    s.mail_mask_valid = 0;
    reset_tracking();
    pca_channel_reset(PCA_CH_MENU);
}

/* The message window started to close (or vanished while showing a page):
 * forget the context, or C would re-read a conversation that has ended. The
 * dialog module updates after this one, so a page it speaks later still sets
 * its own; with a menu open the menu's text is kept. */
static void update_dialog_close(const PCAFrame* f) {
    static int prev = -1;
    int now = f->msg_state;
    int closing;

    closing = now != prev && (now == mMsg_INDEX_DISAPPEAR ||
                              (now == mMsg_INDEX_HIDE && (prev == mMsg_INDEX_APPEAR || prev == mMsg_INDEX_NORMAL ||
                                                          prev == mMsg_INDEX_CURSOL)));
    if (closing && f->game_class == PCA_GAME_PLAY && !f->game_changed && !f->menu_open && !f->paused) {
        pca_set_context_text("");
        pca_log("MENU context cleared (message window %d -> %d)", prev, now);
    }
    prev = now;
}

/* Why the error buzzer sounded, judged from what the cursor is on: an empty
 * slot, or something this screen can't take (mTG_check_move_proc). */
static void buzz_reason(const PCAFrame* f, char* out, int size) {
    Submenu* sm = get_submenu(f);
    Submenu_Overlay_c* ov;
    mTG_Ovl_c* tg;
    mHD_Ovl_c* hd;
    mTG_tag_c* cur;
    Private_c* priv = Common_Get(now_private);
    int in_inv, mode, idx;

    snprintf(out, size, "Can't");
    if (sm == NULL || sm->overlay == NULL) {
        return;
    }
    ov = sm->overlay;
    tg = ov->tag_ovl;
    hd = ov->hand_ovl;
    if (tg == NULL || tag_level(tg) != 0) {
        return;
    }
    if (hd != NULL && (hd->info.item != EMPTY_NO || !mMl_check_not_used_mail(&hd->info.mail))) {
        snprintf(out, size, "Can't put it there");
        return;
    }
    cur = &tg->tags[0];
    idx = table_index(cur);
    in_inv = stack_has(ov, sm->current_menu_type, mSM_OVL_INVENTORY) && ov->inventory_ovl != NULL;
    mode = in_inv ? ov->menu_info[mSM_OVL_INVENTORY].data0 : -1;
    switch (cur->table) {
        case mTG_TABLE_ITEM:
            if (priv == NULL || idx < 0 || idx >= mPr_POCKETS_SLOT_COUNT) {
                break;
            }
            if (priv->inventory.pockets[idx] == EMPTY_NO) {
                snprintf(out, size, "That slot is empty");
            } else if (in_inv && mode != mSM_IV_OPEN_NORMAL && mode != mSM_IV_OPEN_EXCHANGE &&
                       !((ov->inventory_ovl->selectable_item_bitfield >> idx) & 1)) {
                const char* w = iv_cant_word(mode);
                int cond = mPr_GET_ITEM_COND(priv->inventory.item_conditions, idx);
                if (mode == mSM_IV_OPEN_CURATOR && cond == mPr_ITEM_COND_NORMAL) {
                    snprintf(out, size, "%s",
                             mMmd_GetDisplayInfo(priv->inventory.pockets[idx]) == mMmd_DISPLAY_ALREADY_DONATED
                                 ? "The museum already has that"
                                 : "The museum doesn't take that");
                } else if (strcmp(w, "can't put away") == 0) {
                    snprintf(out, size, "Can't put that away");
                } else if (strncmp(w, "can't ", 6) == 0) {
                    snprintf(out, size, "Can't %s that", w + 6);
                } else {
                    snprintf(out, size, "Can't choose that");
                }
            }
            break;
        case mTG_TABLE_MAIL:
        case mTG_TABLE_MBOX:
        case mTG_TABLE_CPMAIL: {
            /* "Send which letter?" after the only letter was sent included */
            Mail_c* mails = NULL;
            int count = 0;
            int cols = 0;
            const char* name = "";
            char near[64];
            int n;
            if (!letter_table_info(sm, cur->table, &mails, &count, &cols, &name) || idx < 0 || idx >= count) {
                break;
            }
            if (mMl_check_not_used_mail(&mails[idx])) {
                n = nearest_letter(mails, count, cols, idx, near, sizeof(near));
                snprintf(out, size, "That slot is empty");
                if (n == 0 && cur->table == mTG_TABLE_MAIL && mode == mSM_IV_OPEN_SEND_MAIL) {
                    append(out, size, ". You have no letters to send. Left Shift cancels");
                } else if (n == 0) {
                    append(out, size, ". No letters here");
                } else if (near[0]) {
                    append(out, size, ". Nearest letter: %s", near);
                }
            } else if (cur->table == mTG_TABLE_MAIL && mode == mSM_IV_OPEN_SEND_MAIL &&
                       !((ov->inventory_ovl->selectable_mail_bitfield >> idx) & 1)) {
                snprintf(out, size, "Can't send that letter");
            }
            break;
        }
        default:
            break;
    }
}

/* "Can't" for the error buzzer when nothing else explained it. */
static void update_buzzer(const PCAFrame* f) {
    u32 age;
    char why[160];

    if (!s_buzz_pending) {
        return;
    }
    age = f->frame - s_buzz_frame;
    if (!f->menu_open || !s.owned) {
        if (age > 2) {
            s_buzz_pending = 0;
        }
        return;
    }
    if (s.focus_frame > s_buzz_frame || s.last_speech_frame > s_buzz_frame || f->menu_type == mSM_OVL_WARNING) {
        s_buzz_pending = 0;
        pca_log("MENU buzzer explained");
        return;
    }
    if (age >= 4) {
        s_buzz_pending = 0;
        buzz_reason(f, why, sizeof(why));
        menu_say_now(why, PCA_F_INTERRUPT);
        pca_log("MENU buzzer: %s", why);
    }
}

/* ------------------------------------------------------------------------- */
/* Edge bump cue                                                             */
/* ------------------------------------------------------------------------- */

/* Does the tag overlay act on cursor / popup input this frame? Mirrors the
 * gates in mTG_move_func, mTG_normal_move, mTG_move_base_mailbox and the
 * overlays' move_Play procs (m_tag_ovl.c:8057, 7989). ignore_move: answer as
 * if the hand had already reached the cursor (move_flag clear). */
static int tag_input_live(Submenu* sm, int type, int ignore_move) {
    Submenu_Overlay_c* ov = sm->overlay;
    mSM_MenuInfo_c* mi = &ov->menu_info[type];
    mTG_Ovl_c* tg = ov->tag_ovl;
    mHD_Ovl_c* hd = ov->hand_ovl;
    mIV_Ovl_c* inv = ov->inventory_ovl;

    if (tg == NULL || hd == NULL || !mi->open_flag) {
        return 0;
    }
    if (tg->sel_tag_idx < 0 || tg->sel_tag_idx >= mTG_TAG_NUM || tg->sel_tag_idx != tg->ret_tag_idx) {
        return 0; /* a popup is opening or shrinking away */
    }
    if ((tg->nw_gba_flags & 0x3) != 0 || ov->segment.player_anime_timer > 0) {
        return 0;
    }
    if (inv != NULL && (hd->info.wait_timer > 0 || inv->remove_timer > 0)) {
        return 0;
    }
    if ((hd->info.move_flag && !ignore_move) || hd->info.act == mHD_ACTION_CLOSE ||
        hd->info.act == mHD_ACTION_CLOSE2 || hd->info.act == mHD_ACTION_OPEN) {
        return 0; /* the hand is animating */
    }
    switch (type) {
        case mSM_OVL_INVENTORY:
            if (inv == NULL || inv->page_move_timer != 0) {
                return 0;
            }
            if (mi->data0 == mSM_IV_OPEN_EXCHANGE && hd->info.item == EMPTY_NO &&
                mMl_check_not_used_mail(&hd->info.mail)) {
                return 0; /* the swap screen is closing itself */
            }
            break;
        case mSM_OVL_CATALOG:
            if (ov->catalog_ovl == NULL || ov->catalog_ovl->page_timer != 0) {
                return 0;
            }
            break;
        case mSM_OVL_MAILBOX:
            if (ov->mailbox_ovl == NULL || ov->mailbox_ovl->mark_flag == 2 || ov->mailbox_ovl->open_flag) {
                return 0; /* letters are being moved */
            }
            break;
        default:
            break;
    }
    return 1;
}

static void edge_snapshot(Submenu* sm, int type, EdgeSnap* e) {
    Submenu_Overlay_c* ov = sm->overlay;
    mSM_MenuInfo_c* mi = &ov->menu_info[type];
    mTG_Ovl_c* tg = ov->tag_ovl;
    mTG_tag_c* t;

    memset(e, 0, sizeof(*e));
    e->kind = EDGE_NONE;
    e->type = type;
    if (mi->proc_status != mSM_OVL_PROC_PLAY || overlay_closing(sm, type)) {
        return;
    }
    if (type == mSM_OVL_TIMEIN) {
        if (ov->timeIn_ovl != NULL && !ov->timeIn_ovl->input_disabled_flag) {
            e->kind = EDGE_CLOCK;
            e->row = ov->timeIn_ovl->sel_idx;
        }
        return;
    }
    if (type == mSM_OVL_WARNING) {
        if (ov->warning_ovl != NULL && mi->data0 == mWR_WARNING_MAILBOX) {
            e->kind = EDGE_YESNO;
            e->row = ov->warning_ovl->selected;
        }
        return;
    }
    if (!tag_input_live(sm, type, 0)) {
        return;
    }
    e->lvl = tg->sel_tag_idx;
    t = &tg->tags[e->lvl];
    e->tbl = t->table;
    e->col = t->tag_col;
    e->row = t->tag_row;
    e->ptype = t->type;
    e->scale = t->scale;
    if (e->lvl == 0) {
        mHD_Ovl_c* hd = ov->hand_ovl;
        /* mTG_move_move only moves with the hand at rest */
        if (t->type != mTG_TYPE_NONE ||
            (hd->info.act != mHD_ACTION_CLOSE_KEEP && hd->info.act != mHD_ACTION_SASU)) {
            return;
        }
        e->kind = EDGE_CURSOR;
        if (type == mSM_OVL_CATALOG) {
            int c = ov->catalog_ovl->page_order[0];
            e->page = c;
            if (c >= 0 && c < mCL_MENU_NUM) {
                e->top = ov->catalog_ovl->menu_data[c].top_idx;
            }
        } else if (type == mSM_OVL_INVENTORY) {
            e->page = ov->inventory_ovl->page_order[0];
        }
    } else if (t->type == mTG_TYPE_HANIWA_PRICE) {
        e->kind = EDGE_PRICE;
        e->price = haniwa_price(sm);
    } else if (t->type != mTG_TYPE_NONE) {
        e->kind = EDGE_POPUP;
    }
}

/* A subtle bump, panned toward the edge. A fresh press may bump again
 * quickly; holding the direction repeats it slowly. */
static void edge_cue(int dir, int fresh, Uint32 now) {
    Uint32 gap = now - s_edge_ticks;

    if (gap < EDGE_MIN_MS || (!fresh && dir == s_edge_dir && gap < EDGE_REPEAT_MS)) {
        return;
    }
    s_edge_ticks = now;
    s_edge_dir = dir;
    pc_access_cue(PC_ACCESS_CUE_EDGE, dir == PCA_DIR_W ? -0.6f : dir == PCA_DIR_E ? 0.6f : 0.0f);
    pca_log("MENU edge dir=%d", dir);
}

static int trig_dir(u32 trig, int vertical_first) {
    if (vertical_first) {
        if (trig & BUTTON_CDOWN) {
            return PCA_DIR_S;
        }
        if (trig & BUTTON_CUP) {
            return PCA_DIR_N;
        }
    }
    if (trig & BUTTON_CLEFT) {
        return PCA_DIR_W;
    }
    if (trig & BUTTON_CDOWN) {
        return PCA_DIR_S;
    }
    if (trig & BUTTON_CUP) {
        return PCA_DIR_N;
    }
    return PCA_DIR_E;
}

/* Our update runs after the game frame: a direction in this frame's menu
 * trigger that left the cursor where it was last frame hit an edge. */
static void update_edge(Submenu* sm, int type, Uint32 now_ticks) {
    static u32 prev_trig = 0;
    static int prev_rt = -1;
    mSM_Control_c* ctl = &sm->overlay->menu_control;
    u32 trig = ctl->trigger;
    EdgeSnap now;
    EdgeSnap* p = &s_edge_prev;
    int dir = -1;
    int bump = 0;
    /* A live trigger never repeats with the same repeat timer on two frames
     * in a row (it is zeroed between repeats); if it does, the submenu did not
     * run this frame and the trigger is stale. */
    int stale = trig == prev_trig && ctl->repeat_timer == prev_rt;

    prev_trig = trig;
    prev_rt = ctl->repeat_timer;
    edge_snapshot(sm, type, &now);
    if (now.kind != EDGE_NONE && p->kind == now.kind && p->type == now.type && p->lvl == now.lvl && !stale &&
        (trig & DIR_BUTTONS) != 0 && (trig & ACT_BUTTONS) == 0) {
        int same = p->tbl == now.tbl && p->col == now.col && p->row == now.row && p->top == now.top &&
                   p->page == now.page && p->ptype == now.ptype && p->price == now.price;
        switch (now.kind) {
            case EDGE_CURSOR:
                dir = trig_dir(trig, 0); /* mTG_move_cursol_base order */
                bump = same;
                break;
            case EDGE_POPUP:
            case EDGE_PRICE:
                /* options and digits move only once the popup is fully open */
                dir = trig_dir(trig, 1);
                bump = same && p->scale >= 1.0f;
                break;
            case EDGE_CLOCK:
                /* mTI_move_Play: values wrap; the field list ends at hour and OK */
                if (trig & BUTTON_CLEFT) {
                    dir = PCA_DIR_W;
                    bump = p->row == 0 && now.row == 0;
                } else {
                    dir = (trig & BUTTON_CRIGHT) ? PCA_DIR_E : (trig & BUTTON_CUP) ? PCA_DIR_N : PCA_DIR_S;
                    bump = p->row == mTI_IDX_OK && now.row == mTI_IDX_OK;
                }
                break;
            case EDGE_YESNO:
                if (trig & BUTTON_CLEFT) {
                    dir = PCA_DIR_W;
                    bump = p->row == 0 && now.row == 0;
                } else if (trig & BUTTON_CRIGHT) {
                    dir = PCA_DIR_E;
                    bump = p->row == 1 && now.row == 1;
                }
                break;
            default:
                break;
        }
    }
    if (bump) {
        int fresh = ctl->repeat_timer == MENU_REPEAT_FRESH;
        mHD_Ovl_c* hd = sm->overlay->hand_ovl;
        int holding = hd != NULL && (hd->info.item != EMPTY_NO || !mMl_check_not_used_mail(&hd->info.mail));
        static Uint32 refused_ticks = 0;
        if (now.kind == EDGE_CURSOR && type == mSM_OVL_MAILBOX && dir == PCA_DIR_W && now.tbl == mTG_TABLE_MAIL &&
            now.col == 0 && holding && fresh && (refused_ticks == 0 || now_ticks - refused_ticks >= MBOX_REFUSE_MS)) {
            /* mTG_move_cursol_between_table_mailbox crosses into the mailbox
             * only with an empty hand: say why instead of the bare bump
             * (a quick second press only bumps, not restarting the line) */
            menu_say_now("Can't put letters into the mailbox, only take them out", PCA_F_INTERRUPT);
            refused_ticks = now_ticks;
            s_edge_ticks = now_ticks;
            s_edge_dir = dir;
            pca_log("MENU edge dir=%d: letter held, mailbox refused", dir);
        } else {
            edge_cue(dir, fresh, now_ticks);
        }
    }
    *p = now;
}

/* ------------------------------------------------------------------------- */
/* Space pressed while the hand glides                                       */
/* ------------------------------------------------------------------------- */

/* After a cursor move the hand glides to the new slot for a few frames, and
 * mTG_move_func takes no input until it arrives (move_flag set). The cursor
 * is spoken at once, so a quick Space ("drop to wear") was silently lost.
 * Such a press is remembered and pressed again once the hand is there, as
 * long as the cursor stays put and nothing else is pressed meanwhile. */
static struct {
    int armed;
    u32 frame;               /* frame of the lost press */
    int type, tbl, idx;      /* where the cursor was */
    u32 dirs;                /* directions held with the press (their re-triggers are not new input) */
    u32 replay_frame;        /* frame of the last replayed press */
    int prev_gliding;        /* last frame: input live except for the gliding hand */
    u32 prev_trig;           /* stale-trigger check, as in update_edge */
    int prev_rt;
} s_abuf;

static void abuf_reset(void) {
    s_abuf.armed = 0;
    s_abuf.prev_gliding = 0;
}

/* The cursor (no popup) would take Space now; ignore_move as in tag_input_live. */
static int cursor_takes_a(Submenu* sm, int type, int ignore_move) {
    mTG_Ovl_c* tg = sm->overlay->tag_ovl;
    mHD_Ovl_c* hd = sm->overlay->hand_ovl;

    if (sm->overlay->menu_info[type].proc_status != mSM_OVL_PROC_PLAY || overlay_closing(sm, type) ||
        !tag_input_live(sm, type, ignore_move)) {
        return 0;
    }
    return tg->sel_tag_idx == 0 && tg->tags[0].type == mTG_TYPE_NONE &&
           (hd->info.act == mHD_ACTION_CLOSE_KEEP || hd->info.act == mHD_ACTION_SASU);
}

static void update_abuf(Submenu* sm, int type) {
    mSM_Control_c* ctl = &sm->overlay->menu_control;
    mTG_Ovl_c* tg = sm->overlay->tag_ovl;
    mHD_Ovl_c* hd = sm->overlay->hand_ovl;
    u32 trig = ctl->trigger;
    int stale = trig == s_abuf.prev_trig && ctl->repeat_timer == s_abuf.prev_rt;
    int live, gliding, tbl, idx;

    s_abuf.prev_trig = trig;
    s_abuf.prev_rt = ctl->repeat_timer;
    if (tg == NULL || hd == NULL) {
        abuf_reset();
        return;
    }
    tbl = tg->tags[0].table;
    idx = table_index(&tg->tags[0]);
    live = cursor_takes_a(sm, type, 0);
    gliding = !live && hd->info.move_flag != mHD_MOVE_NONE && cursor_takes_a(sm, type, 1);

    if (!stale && (trig & (ACT_BUTTONS | DIR_BUTTONS))) {
        /* a movement key still held may add its direction bit */
        if ((trig & ACT_BUTTONS) == BUTTON_A && s_abuf.prev_gliding &&
            g_pca.frame - s_abuf.replay_frame > ABUF_GUARD_FRAMES) {
            /* the game ran this frame with the hand still gliding: lost */
            s_abuf.armed = 1;
            s_abuf.frame = g_pca.frame;
            s_abuf.type = type;
            s_abuf.tbl = tbl;
            s_abuf.idx = idx;
            s_abuf.dirs = trig & DIR_BUTTONS;
            pca_log("MENU Space while the hand glides (tbl=%d idx=%d): buffered", tbl, idx);
        } else if (s_abuf.armed && ((trig & ACT_BUTTONS) || (trig & DIR_BUTTONS & ~s_abuf.dirs))) {
            /* another button or a new direction. A direction still held from
             * before the press re-triggers on the next frame (the trigger
             * changes from dir+A back to dir) and repeats later: that is not
             * new input; if it moves the cursor the check below drops us. */
            s_abuf.armed = 0;
            pca_log("MENU buffered Space dropped (new input)");
        }
    }
    if (s_abuf.armed) {
        if (type != s_abuf.type || tbl != s_abuf.tbl || idx != s_abuf.idx ||
            g_pca.frame - s_abuf.frame > ABUF_MAX_FRAMES) {
            s_abuf.armed = 0;
            pca_log("MENU buffered Space dropped (cursor moved or timed out)");
        } else if (live && !(pca_pad_user_buttons() & PAD_BUTTON_A)) {
            /* a fresh edge is needed: wait while the real key is still held */
            pca_pad_press(PAD_BUTTON_A, 2);
            s_abuf.armed = 0;
            s_abuf.replay_frame = g_pca.frame;
            pca_log("MENU buffered Space replayed after %u frames", (unsigned)(g_pca.frame - s_abuf.frame));
        }
    }
    s_abuf.prev_gliding = gliding;
}

/* ------------------------------------------------------------------------- */
/* F1 help                                                                   */
/* ------------------------------------------------------------------------- */

#define HELP_MORE " F1 twice for more."
#define HELP_TAIL                                                                                    \
    " C reads details of what is selected, R repeats the last thing said. A low tone means the cursor " \
    "can't go further that way."

static const char s_help_tail[] = HELP_TAIL;

/* Overlays where Q (L) grabs or drops at once (mTG_move_catch). */
static int quick_grab_works(Submenu* sm, int type) {
    Submenu_Overlay_c* ov = sm->overlay;
    int mode = ov->menu_info[type].data0;

    switch (type) {
        case mSM_OVL_INVENTORY:
            return mode == mSM_IV_OPEN_NORMAL || mode == mSM_IV_OPEN_EXCHANGE;
        case mSM_OVL_HANIWA:
            return mode == mSM_HANIWA_OPEN_ENTRUST;
        case mSM_OVL_MAILBOX:
            return 1;
        case mSM_OVL_NEEDLEWORK:
            return mode != mNW_OPEN_DESIGN;
        default:
            return 0;
    }
}

static const char* iv_mode_verb(int mode) {
    switch (mode) {
        case mSM_IV_OPEN_SELL:
            return "Sell";
        case mSM_IV_OPEN_SEND_MAIL:
            return "Send";
        case mSM_IV_OPEN_PUTIN_FTR:
        case mSM_IV_OPEN_MINIDISK:
            return "Put Away";
        default:
            return "Give";
    }
}

static void help_popup(Submenu* sm, int type, int lvl, int more, char* out, int size) {
    Submenu_Overlay_c* ov = sm->overlay;
    mTG_tag_c* t = &ov->tag_ovl->tags[lvl];
    int quest = type == mSM_OVL_INVENTORY && ov->menu_info[mSM_OVL_INVENTORY].data0 == mSM_IV_OPEN_QUEST;
    char opts[MENU_TEXT];

    if (t->type == mTG_TYPE_HANIWA_PRICE) {
        char bells[48];
        int d = t->tag_col;
        fmt_bells(bells, sizeof(bells), haniwa_price(sm));
        if (more) {
            snprintf(out, size, "Prices go from 0 to 99,999 Bells. Enter also goes back.%s", HELP_TAIL);
        } else {
            snprintf(out, size,
                     "Set price, %s. W and S raise or lower the %s digit, A and D choose another digit. Space sets "
                     "the price; 0 Bells gives it away free. Left Shift goes back.%s",
                     bells, (d >= 0 && d < 5) ? s_price_digits[d] : "selected", HELP_MORE);
        }
        return;
    }
    if (more) {
        snprintf(out, size, "%s C reads the options again. %s",
                 quest ? "Enter also cancels the gift." : "Enter also goes back.",
                 "A low tone means there are no more options that way.");
        return;
    }
    describe_popup(sm, lvl, 0, opts, sizeof(opts));
    snprintf(out, size, "%s. W and S choose, Space selects, %s.%s", opts[0] ? opts : "Options",
             quest ? "Left Shift closes without giving" : "Left Shift goes back", HELP_MORE);
}

static void help_holding(Submenu* sm, int type, int more, char* out, int size) {
    Submenu_Overlay_c* ov = sm->overlay;
    int mode = ov->menu_info[type].data0;
    char name[128];

    if (more) {
        if (type == mSM_OVL_INVENTORY && mode == mSM_IV_OPEN_NORMAL) {
            snprintf(out, size,
                     "Drop clothing on yourself to wear it, fruit to eat it, or a tool to equip it. Drop Bells on "
                     "the wallet to add them, or an item on a letter to attach it as a present.%s",
                     HELP_TAIL);
        } else {
            snprintf(out, size, "Enter also puts it back.%s", HELP_TAIL);
        }
        return;
    }
    hand_name_now(sm, name, sizeof(name), ov->hand_ovl);
    if (type == mSM_OVL_MAILBOX) {
        /* mTG_move_cursol_between_table_mailbox: no crossing left while holding */
        snprintf(out, size,
                 "Holding %s. Move to a slot and press Space to put it there; on a full slot the two swap. Q also "
                 "drops it. While you hold a letter, A won't move from your letters to the mailbox: letters can't "
                 "be put into the mailbox. Left Shift puts it back.%s",
                 name, HELP_MORE);
        return;
    }
    if (type == mSM_OVL_HANIWA && mode == mSM_HANIWA_OPEN_ENTRUST) {
        snprintf(out, size,
                 "Holding %s. Move up to one of the gyroid's slots and press Space, then choose Give Away, Set "
                 "Price or Display. Space on a pocket slot puts it back there. Left Shift puts it back.%s",
                 name, HELP_MORE);
        return;
    }
    snprintf(out, size, "Holding %s. Move to a slot and press Space to put it there; on a full slot the two swap.%s "
             "Left Shift puts it back.%s",
             name, quick_grab_works(sm, type) ? " Q also drops it." : "", HELP_MORE);
}

static void help_inventory(Submenu* sm, int more, char* out, int size) {
    Submenu_Overlay_c* ov = sm->overlay;
    mIV_Ovl_c* inv = ov->inventory_ovl;
    int mode = ov->menu_info[mSM_OVL_INVENTORY].data0;
    int page = inv != NULL ? inv->page_order[0] : mIV_PAGE_INVENTORY;
    char title[MENU_TEXT];

    switch (mode) {
        case mSM_IV_OPEN_NORMAL:
        case mSM_IV_OPEN_12:
            if (page == mIV_PAGE_FISH_COLLECTION || page == mIV_PAGE_INSECT_COLLECTION) {
                const char* what = page == mIV_PAGE_FISH_COLLECTION ? "fish" : "insects";
                if (more) {
                    snprintf(out, size, "Caught %s are named; the rest say not caught. The tabs at the right edge "
                             "switch pages.%s", what, HELP_TAIL);
                } else {
                    snprintf(out, size, "%s page: 40 %s, 8 to a row. W A S D move, E flips to the next page. "
                             "Left Shift, Enter or Y closes.%s",
                             page == mIV_PAGE_FISH_COLLECTION ? "Fish" : "Insect", what, HELP_MORE);
                }
                return;
            }
            if (more) {
                snprintf(out, size,
                         "X marks several items or letters so one action covers them all, such as Drop All. Your 10 "
                         "letter slots are 2 across and 5 down; moving into them names the slot and the nearest "
                         "letter. Space on the wallet takes out a bag of Bells. The tab at the far left opens your "
                         "designs; the tabs at the far right switch to the fish and insect pages.%s",
                         HELP_TAIL);
            } else {
                snprintf(out, size,
                         "Pockets. W A S D move between your 15 item slots, your letters on the right, and the "
                         "wallet and yourself above. Space opens the actions for what is selected, such as Grab "
                         "to move it. Q grabs or drops at once. E flips to the fish and insect pages. Left Shift, "
                         "Enter or Y closes.%s",
                         HELP_MORE);
            }
            return;
        case mSM_IV_OPEN_EXCHANGE: {
            mHD_Ovl_c* hd = ov->hand_ovl;
            char name[128];
            if (more) {
                snprintf(out, size, "Your pockets are full, so the new item can only come in by swapping.%s",
                         HELP_TAIL);
                return;
            }
            name[0] = '\0';
            if (hd != NULL && hd->info.item != EMPTY_NO) {
                hand_thing_name(name, sizeof(name), hd->info.item, hd->info.item_cond, 0);
            }
            snprintf(out, size, "Pockets full%s%s. Move to one of your items and press Space to swap them. Left "
                     "Shift or Enter closes and gets rid of whatever you are holding: a fish or bug is let go, "
                     "anything else is dropped on the ground.%s",
                     name[0] ? ", holding " : "", name, HELP_MORE);
            return;
        }
        case mSM_IV_OPEN_SELL:
            if (more) {
                snprintf(out, size, "Each item says what Nook pays; items he won't take say can't sell. X marks "
                         "several so Sell All sells them together.%s", HELP_TAIL);
            } else {
                snprintf(out, size, "Sell which item? W A S D move, Space chooses the item, then Sell. X marks "
                         "several. Left Shift or Enter stops selling.%s", HELP_MORE);
            }
            return;
        case mSM_IV_OPEN_QUEST:
            if (more) {
                snprintf(out, size, "%s", s_help_tail + 1);
            } else {
                snprintf(out, size, "Give this item? Space opens Give or Quit, Left Shift closes without giving.%s",
                         HELP_MORE);
            }
            return;
        case mSM_IV_OPEN_GIVE:
        case mSM_IV_OPEN_PASSWORD:
        case mSM_IV_OPEN_TAKE:
        case mSM_IV_OPEN_SHRINE:
        case mSM_IV_OPEN_CURATOR:
        case mSM_IV_OPEN_PUTIN_FTR:
        case mSM_IV_OPEN_MINIDISK:
        case mSM_IV_OPEN_SEND_MAIL:
            if (more) {
                snprintf(out, size, "Things you can't choose here say so.%s", HELP_TAIL);
            } else {
                inventory_title(sm, title, sizeof(title));
                snprintf(out, size, "%s W A S D move, Space chooses, then %s. Left Shift or Enter cancels.%s",
                         title[0] ? title : "Choose an item.", iv_mode_verb(mode), HELP_MORE);
            }
            return;
        default:
            if (more) {
                snprintf(out, size, "%s", s_help_tail + 1);
            } else {
                snprintf(out, size, "Pockets. W A S D move, Space chooses, Left Shift or Enter closes.%s", HELP_MORE);
            }
            return;
    }
}

/* Help text for the focused overlay (tap 1: essentials, tap 2: more). */
static void build_help(Submenu* sm, int type, int more, char* out, int size) {
    Submenu_Overlay_c* ov = sm->overlay;
    mSM_MenuInfo_c* mi = &ov->menu_info[type];
    mTG_Ovl_c* tg = ov->tag_ovl;
    mHD_Ovl_c* hd = ov->hand_ovl;
    int lvl;
    int holding;

    out[0] = '\0';
    if (type == mSM_OVL_WARNING) {
        int w = mi->data0;
        const char* text = (w >= 0 && w < mWR_WARNING_NUM && s_warning_texts[w][0]) ? s_warning_texts[w] : "Warning.";
        if (w == mWR_WARNING_MAILBOX) {
            if (more) {
                snprintf(out, size, "Enter confirms the selected answer too.%s", HELP_TAIL);
            } else {
                snprintf(out, size, "%s A and D choose Yes or No, Space confirms, Left Shift answers No.%s", text,
                         HELP_MORE);
            }
        } else {
            snprintf(out, size, "%s Space, Left Shift or Enter closes it. C reads it again.", text);
        }
        return;
    }
    if (type == mSM_OVL_TIMEIN) {
        if (more) {
            snprintf(out, size, "Values wrap around, and an impossible day is corrected for you. C reads the whole "
                     "date and time. A low tone means there is no field further that way.");
        } else {
            snprintf(out, size, "Set the clock. A and D move between hour, minute, month, day, year and OK; W and S "
                     "change the value. Space also goes to the next field, Left Shift to the previous one. Enter, "
                     "or Space on OK, sets the clock.%s", HELP_MORE);
        }
        return;
    }
    if (tg == NULL) {
        /* cursor not set up yet (first frames): still name the keys */
        build_title(sm, type, out, size);
        append(out, size, "%sW A S D move, Space selects, Left Shift or Enter goes back.", out[0] ? ". " : "");
        return;
    }

    lvl = tag_level(tg);
    if (lvl >= 1) {
        help_popup(sm, type, lvl, more, out, size);
        return;
    }
    holding = hd != NULL && (hd->info.item != EMPTY_NO || !mMl_check_not_used_mail(&hd->info.mail));
    if (holding && !(type == mSM_OVL_INVENTORY && mi->data0 == mSM_IV_OPEN_EXCHANGE)) {
        help_holding(sm, type, more, out, size);
        return;
    }

    switch (type) {
        case mSM_OVL_INVENTORY:
            help_inventory(sm, more, out, size);
            break;
        case mSM_OVL_MAILBOX:
            if (more) {
                snprintf(out, size, "X marks several letters to move or throw away together. Each side is 2 slots "
                         "across and 5 down; moving across names the side and the slot. Holding a letter, Space "
                         "drops it into a slot, but you can't move it from your letters into the mailbox.%s",
                         HELP_TAIL);
            } else {
                snprintf(out, size, "Mailbox. Its 10 letters are on the left, your 10 letters on the right; A and D "
                         "move across. Space opens Read, Grab and the other options. Q grabs or drops a letter at "
                         "once. Letters only go from the mailbox to your letters, not back. Left Shift or Enter "
                         "closes.%s", HELP_MORE);
            }
            break;
        case mSM_OVL_HANIWA:
            if (mi->data0 == mSM_HANIWA_OPEN_ENTRUST) {
                if (more) {
                    snprintf(out, size, "C on a gyroid slot also says the Bells earned from sales.%s", HELP_TAIL);
                } else {
                    snprintf(out, size,
                             "Gyroid storage. The gyroid's 4 slots are on top, your pockets below; W and S switch "
                             "rows. Grab an item from your pockets with Space or Q, move up to a gyroid slot and "
                             "press Space, then choose Give Away, Set Price or Display. Space on a gyroid slot "
                             "takes the item back or changes its terms. Left Shift or Enter closes.%s",
                             HELP_MORE);
                }
            } else {
                if (more) {
                    snprintf(out, size, "Each slot says free, display only, or its price.%s", HELP_TAIL);
                } else {
                    snprintf(out, size, "Gyroid's items: 4 slots on top, your pockets below. Press Space on an item "
                             "and choose Take it; you pay its price if it has one. Left Shift or Enter closes.%s",
                             HELP_MORE);
                }
            }
            break;
        case mSM_OVL_CATALOG:
            if (more) {
                snprintf(out, size, "Each item says its price or not for sale; C adds its category and position.%s",
                         HELP_TAIL);
            } else if (tg->tags[0].table == mTG_TABLE_CATALOG_WC) {
                snprintf(out, size, "Category tabs. W and S choose a category, Space opens it, moving left returns "
                         "to the list. E switches to the next category. Left Shift or Enter closes.%s", HELP_MORE);
            } else {
                snprintf(out, size, "Catalog. W and S move one item, arrow Up and Down jump 7, arrow Left goes to "
                         "the first item and arrow Right to the last. Space then Order buys it. D moves to the "
                         "category tabs, E switches to the next category. Left Shift or Enter closes.%s", HELP_MORE);
            }
            break;
        case mSM_OVL_MUSIC:
            if (more) {
                snprintf(out, size, "Songs you own are named; marked songs say marked.%s", HELP_TAIL);
            } else {
                snprintf(out, size, "Music. 55 songs in 5 rows of 11; songs you don't have yet say unknown song. "
                         "W A S D move. Space on a song gives Listen or Take out. X marks several songs to take out "
                         "together. Left Shift or Enter closes.%s", HELP_MORE);
            }
            break;
        case mSM_OVL_NEEDLEWORK:
            if (more) {
                snprintf(out, size, "C reads the pattern's name and number.%s", HELP_TAIL);
            } else {
                snprintf(out, size, "Designs: your 8 patterns, 2 across and 4 down. W A S D move, Space shows what "
                         "you can do with the selected pattern.%s Left Shift or Enter goes back.%s",
                         quick_grab_works(sm, type) ? " Q grabs or drops at once." : "", HELP_MORE);
            }
            break;
        default:
            if (more) {
                snprintf(out, size, "%s", s_help_tail + 1);
            } else {
                build_title(sm, type, out, size);
                append(out, size, ". W A S D move, Space selects, Left Shift or Enter goes back.%s", HELP_MORE);
            }
            break;
    }
}

/* F1 provider (registered with core): speaks only for an overlay this module
 * narrates, never for the editor's or menu2's. Tap 2 and later give the
 * details, like the editor's and menu2's providers (core's generic menu text
 * would be less accurate here). */
static int menu_help(const PCAFrame* f, int tap) {
    Submenu* sm;
    int type;
    char text[1024];

    if (f == NULL || tap < 1 || f->paused || !f->menu_open) {
        return 0;
    }
    sm = get_submenu(f);
    if (sm == NULL) {
        return 0;
    }
    type = sm->current_menu_type;
    if (type <= mSM_OVL_NONE || type >= mSM_OVL_NUM || !menu_type_owned(type)) {
        return 0;
    }
    build_help(sm, type, tap >= 2, text, sizeof(text));
    if (!text[0]) {
        return 0;
    }
    pca_say(text, PCA_F_INTERRUPT | PCA_F_USER);
    s.last_speech_frame = f->frame;
    pca_log("MENU help type=%d tap=%d", type, tap);
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Module entry points                                                       */
/* ------------------------------------------------------------------------- */

void pca_menu_init(void) {
    memset(&s, 0, sizeof(s));
    s.focus = -1;
    s.root = -1;
    reset_tracking();
    s_buzz_pending = 0;
    memset(&s_edge_prev, 0, sizeof(s_edge_prev));
    s_edge_dir = -1;
    memset(&s_abuf, 0, sizeof(s_abuf));
    if (!s_help_registered) {
        pca_register_help(menu_help);
        s_help_registered = 1;
    }
}

void pca_menu_update(const PCAFrame* f) {
    Submenu* sm = get_submenu(f);
    int type;

    if (f->game_changed && s.open) {
        /* new scene: drop state silently */
        s.root_owned = 0;
        on_close();
    }
    update_dialog_close(f);
    if (sm == NULL || !f->menu_open) {
        if (s.open) {
            on_close();
        }
        s_edge_prev.kind = EDGE_NONE;
        abuf_reset();
        update_buzzer(f);
        return;
    }
    type = sm->current_menu_type;
    if (type <= mSM_OVL_NONE || type >= mSM_OVL_NUM) {
        return; /* first PLAY frame: overlay not linked yet */
    }
    if (!s.open) {
        s.open = 1;
        s.focus = -1;
        s.last_choice[0] = '\0';
    }
    if (type != s.focus) {
        int prev = s.focus;
        s.focus = type;
        on_focus(sm, prev, type);
    }
    s.root = stack_root(sm->overlay, type);
    s.root_owned = menu_type_owned(s.root);

    if (s.owned) {
        int tagged = 1;
        switch (type) {
            case mSM_OVL_WARNING:
                update_warning(sm);
                tagged = 0;
                break;
            case mSM_OVL_TIMEIN:
                update_timein(sm);
                tagged = 0;
                break;
            default:
                update_tag(sm, type);
                break;
        }
        /* letters held before the editor takes focus: on return the new one
         * is located ("It's in your letters, slot 1") */
        s.mail_mask = pocket_mail_mask();
        s.mail_mask_valid = 1;
        if (f->paused) {
            s_edge_prev.kind = EDGE_NONE; /* play logic is frozen; the trigger is stale */
            abuf_reset();
        } else {
            update_edge(sm, type, f->ticks);
            if (tagged) {
                update_abuf(sm, type);
            } else {
                abuf_reset();
            }
        }
    } else {
        /* the editor or menu2 (or nobody) narrates this overlay */
        s.foreign_frame = f->frame;
        s_edge_prev.kind = EDGE_NONE;
        abuf_reset();
    }
    s.prev_stack_n = stack_list(sm->overlay, type, s.prev_stack, STACK_MAX);
    update_buzzer(f);
}

/* End / Ctrl+Return with a menu narrated here open: the tracker would only
 * say "a menu is open". Name it and what Left Shift does first: it puts a
 * held thing back, closes a popup, steps back to the overlay below, or in
 * the full-pockets swap screen gets rid of what is held. */
static void cant_walk_text(Submenu* sm, int type, char* out, int size) {
    Submenu_Overlay_c* ov = sm->overlay;
    mHD_Ovl_c* hd = ov->hand_ovl;
    mTG_Ovl_c* tg = ov->tag_ovl;
    int mode = ov->menu_info[mSM_OVL_INVENTORY].data0;
    int holding = hd != NULL && (hd->info.item != EMPTY_NO || !mMl_check_not_used_mail(&hd->info.mail));
    int parent = ov->menu_info[type].pre_menu_type;
    char held[128];

    held[0] = '\0';
    if (holding) {
        hand_name_now(sm, held, sizeof(held), hd);
    }
    if (type == mSM_OVL_WARNING) {
        if (ov->menu_info[mSM_OVL_WARNING].data0 == mWR_WARNING_MAILBOX) {
            snprintf(out, size, "Can't walk now: answer the warning first. Space confirms, Left Shift answers No");
        } else {
            snprintf(out, size, "Can't walk now: a warning is open. Space closes it");
        }
        return;
    }
    if (type == mSM_OVL_TIMEIN) {
        snprintf(out, size, "Can't walk now: set the clock first. Enter sets it");
        return;
    }
    if (type == mSM_OVL_INVENTORY && mode == mSM_IV_OPEN_EXCHANGE && hd != NULL && hd->info.item != EMPTY_NO) {
        snprintf(out, size, "Can't walk now: pockets full, holding %s. Space on one of your items swaps them; "
                 "Left Shift %s and closes", held,
                 held_lets_go(hd->info.item) ? "lets it go" : "drops it on the ground");
        return;
    }
    if (type == mSM_OVL_INVENTORY && mode == mSM_IV_OPEN_QUEST) {
        /* the Give / Quit popup opens at once */
        snprintf(out, size, "Can't walk now: choose Give or Quit, or Left Shift closes without giving");
        return;
    }
    if (type == mSM_OVL_INVENTORY && !holding && (tg == NULL || tag_level(tg) < 1)) {
        /* Sell / Give / Donate...: an item is being asked for */
        switch (mode) {
            case mSM_IV_OPEN_SELL:
                snprintf(out, size, "Can't walk now: choose what to sell, or Left Shift stops selling");
                return;
            case mSM_IV_OPEN_GIVE:
            case mSM_IV_OPEN_PASSWORD:
            case mSM_IV_OPEN_TAKE:
            case mSM_IV_OPEN_SHRINE:
            case mSM_IV_OPEN_CURATOR:
            case mSM_IV_OPEN_PUTIN_FTR:
            case mSM_IV_OPEN_MINIDISK:
            case mSM_IV_OPEN_SEND_MAIL:
                snprintf(out, size, "Can't walk now: choose an item first, or Left Shift cancels");
                return;
            default:
                break;
        }
    }
    snprintf(out, size, "Can't walk now: %s open", s_menu_titles[type][0] ? s_menu_titles[type] : "a menu");
    if (tg != NULL && tag_level(tg) >= 1) {
        append(out, size, ". Left Shift closes the options; press it again to close the menu");
    } else if (holding) {
        append(out, size, ", holding %s. Left Shift puts it back; press it again to close the menu", held);
    } else if (parent > mSM_OVL_NONE && parent < mSM_OVL_NUM && parent != type && s_menu_titles[parent][0]) {
        append(out, size, ", Left Shift goes back to %s", s_menu_titles[parent]);
    } else {
        append(out, size, ", Left Shift closes it");
    }
}

int pca_menu_action(int action, const PCAFrame* f) {
    Submenu* sm;
    char text[MENU_TEXT];
    int type;

    if (action == PCA_ACT_TRACK_GO || action == PCA_ACT_CURSOR_GO) {
        sm = get_submenu(f);
        if (sm == NULL || !f->menu_open || !s.owned || sm->current_menu_type != s.focus) {
            return 0;
        }
        cant_walk_text(sm, s.focus, text, sizeof(text));
        pca_say(text, PCA_F_INTERRUPT | PCA_F_USER);
        pca_log("MENU can't walk: %s", text);
        return 1;
    }
    if (action != PCA_ACT_READ_CONTEXT) {
        return 0;
    }
    sm = get_submenu(f);
    if (sm == NULL || !f->menu_open || !s.owned) {
        return 0;
    }
    type = sm->current_menu_type;
    if (type != s.focus) {
        return 0;
    }
    text[0] = '\0';
    switch (type) {
        case mSM_OVL_WARNING:
            build_title(sm, type, text, sizeof(text));
            break;
        case mSM_OVL_TIMEIN:
            if (sm->overlay->timeIn_ovl != NULL) {
                char sum[200];
                timein_value_text(sm->overlay->timeIn_ovl, -1, 0, sum, sizeof(sum));
                snprintf(text, sizeof(text), "Clock: %s", sum);
                if (sm->overlay->timeIn_ovl->sel_idx >= 0 && sm->overlay->timeIn_ovl->sel_idx < mTI_IDX_NUM) {
                    char cur[96];
                    timein_value_text(sm->overlay->timeIn_ovl, sm->overlay->timeIn_ovl->sel_idx, 1, cur,
                                      sizeof(cur));
                    append(text, sizeof(text), ". Editing %s", cur);
                }
            }
            break;
        default: {
            mTG_Ovl_c* tg = sm->overlay->tag_ovl;
            int lvl = tg ? tag_level(tg) : -1;
            if (lvl == 0) {
                describe_cursor(sm, 1, text, sizeof(text), NULL);
            } else if (lvl > 0) {
                describe_popup(sm, lvl, 1, text, sizeof(text));
            }
            if (sm->overlay->hand_ovl != NULL &&
                (sm->overlay->hand_ovl->info.item != EMPTY_NO ||
                 !mMl_check_not_used_mail(&sm->overlay->hand_ovl->info.mail))) {
                char held[128];
                hand_name_now(sm, held, sizeof(held), sm->overlay->hand_ovl);
                append(text, sizeof(text), "%sHolding %s", text[0] ? ". " : "", held);
            }
            break;
        }
    }
    if (!text[0]) {
        build_title(sm, type, text, sizeof(text));
    }
    if (!text[0]) {
        return 0;
    }
    pca_set_context_text(text);
    pca_say(text, PCA_F_INTERRUPT | PCA_F_USER | PCA_F_NO_HISTORY);
    s.last_speech_frame = f->frame;
    return 1;
}

/* Called from sAdo_SysTrgStart (src/audio.c) on the game thread. */
void pca_on_sys_se(u16 se_id) {
    if (se_id == SE_ERROR_BUZZER) {
        pca_log("SE error buzzer (menu %d)", g_pca.menu_type);
        s_buzz_pending = 1;
        s_buzz_frame = g_pca.frame;
    }
}
