/* pc_access_editor.c - Accessibility: free-text entry and letters.
 *
 * Narrates the text editor (on-screen keyboard and PC keyboard typing), the
 * one-line name boxes (LEDIT), letters (reading and writing), the address
 * book, the "Is this OK?" confirmation and the secret-code screens.
 *
 * Everything is polled once per frame after the game frame: the editor edits
 * its parent's buffer in place, so the buffer, caret and keyboard cursor are
 * shadowed and diffed against the previous frame (Stardew Access style
 * "speak when the state changes").
 */
#include "pc_access_internal.h"
#include "pc_typing.h"
#include "pc_keybindings.h"

#include <ctype.h>
#include <stdarg.h>

#include "game.h"
#include "m_play.h"
#include "m_submenu.h"
#include "m_submenu_ovl.h"
#include "m_editor_ovl.h"
#include "m_board_ovl.h"
#include "m_address_ovl.h"
#include "m_editEndChk_ovl.h"
#include "m_ledit_ovl.h"
#include "m_passwordMake_ovl.h"
#include "m_passwordChk_ovl.h"
#include "m_mail.h"
#include "m_font.h"
#include "m_name_table.h"
#include "m_item_name.h"
#include "m_string.h"
#include "m_string_data.h"
#include "ac_npc_majin3.h"

/* src/game/m_editor_ovl.c (TARGET_PC accessor) */
extern int mED_pc_get_key_code(mED_Ovl_c* editor_ovl, int col, int row);

#define ED_TEXT_MAX 1024     /* longest editable buffer is the diary (31 x 32) */
#define ED_LINES_MAX 40
#define STACK_MAX 8
#define LONG_MAX_TEXT 4096

/* ------------------------------------------------------------------------- */
/* Static game strings (function-static in the overlays, duplicated here)    */
/* ------------------------------------------------------------------------- */

static const char* const s_ledit_title[mLE_TYPE_NUM] = {
    "Enter your name.", "Enter Destination.", "Enter something!", "Say it!",
    "Request a song!",  "Enter a name.",      "Enter a destination.",
};
static const char* const s_ledit_purpose[mLE_TYPE_NUM] = {
    "Your name", "Town name", "Catchphrase", "Mr. Resetti's phrase",
    "Song request", "Pattern name", "Island name",
};
static const char* const s_ee_answer[3] = { "Yes", "Rewrite", "Throw it out" };
static const char* const s_kb_page[mED_INPUT_MODE_NUM] = { "Letters", "Symbols", "Marks" };
static const char* const s_ad_page[mAD_PAGE_NUM] = { "Players", "Neighbors", "More neighbors" };
static const char* const s_bd_field[mBD_FIELD_NUM] = { "Greeting line", "Body", "Signature" };

/* ------------------------------------------------------------------------- */
/* Small helpers                                                             */
/* ------------------------------------------------------------------------- */

static int clampi(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Appends formatted text to a NUL-terminated buffer. */
static void cat(char* out, int size, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
static void cat(char* out, int size, const char* fmt, ...) {
    va_list ap;
    int n = (int)strlen(out);

    if (n >= size - 1) {
        return;
    }
    va_start(ap, fmt);
    vsnprintf(out + n, size - n, fmt, ap);
    va_end(ap);
}

/* Game text -> one spoken line (newlines become spaces, trimmed). */
static void game_text(char* out, int size, const u8* s, int len) {
    out[0] = '\0';
    if (s == NULL || len <= 0) {
        return;
    }
    pca_text_from_game(out, size, s, len, PCA_TXT_TRIM | PCA_TXT_SKIP_CODES | PCA_TXT_NEWLINE_SP);
}

/* Fixed-size name field: strip trailing spaces and NULs. */
static void name_text(char* out, int size, const u8* s, int max) {
    while (max > 0 && (s[max - 1] == CHAR_SPACE || s[max - 1] == 0)) {
        max--;
    }
    game_text(out, size, s, max);
}

/* Spoken name of one game character. */
static const char* ch_name(int c) {
    const char* n;

    if (c < 0 || c > 255) {
        return "";
    }
    if (c == CHAR_NEW_LINE) {
        return "new line";
    }
    if (c == CHAR_SPACE) {
        return "space";
    }
    n = pca_text_char_name((u8)c);
    if (n == NULL || n[0] == '\0') {
        n = pca_text_char_utf8((u8)c);
    }
    if (n == NULL || n[0] == '\0' || (n[0] == ' ' && n[1] == '\0')) {
        n = "blank";
    }
    return n;
}

static int is_separator(u8 c) {
    return c == CHAR_SPACE || c == CHAR_NEW_LINE || c == 0xD2 || c == 0xD3;
}

static const char* plural(int n) {
    return n == 1 ? "" : "s";
}

/* Spoken text already ends in punctuation that gives a pause. */
static int ends_pause(const char* s) {
    int n = (int)strlen(s);

    return n > 0 && strchr(".!?,;:", s[n - 1]) != NULL;
}

/* A space before the next sentence unless out is empty or ends in one. */
static void sep(char* out, int size) {
    int n = (int)strlen(out);

    if (n > 0 && out[n - 1] != ' ') {
        cat(out, size, " ");
    }
}

/* Appends "<label>: <text>." as its own sentence (no "." after a pause mark). */
static void add_sentence(char* out, int size, const char* label, const char* text) {
    sep(out, size);
    if (label != NULL) {
        cat(out, size, "%s: ", label);
    }
    cat(out, size, "%s%s", text, ends_pause(text) ? "" : ".");
}

/* "3 spaces" / "2 new lines and 1 space" for a run of blank characters. */
static void blank_run_text(char* out, int size, const u8* s, int a, int b) {
    int sp = 0;
    int nl = 0;
    int i;

    out[0] = '\0';
    for (i = a; i < b; i++) {
        if (s[i] == CHAR_NEW_LINE) {
            nl++;
        } else {
            sp++;
        }
    }
    if (nl > 0) {
        cat(out, size, "%d new line%s", nl, plural(nl));
    }
    if (sp > 0) {
        cat(out, size, "%s%d space%s", nl > 0 ? " and " : "", sp, plural(sp));
    }
}

/* Spoken form of a text field. Hard line breaks become sentence breaks, so
 * "hi" + new line + "p" reads "hi. p". With `exact` it also says what plain
 * reading hides: leading and trailing spaces or new lines ("18 spaces, then
 * To Teddy"), blank lines between lines, and text made only of spaces
 * ("3 spaces"). Writes "" for an empty field. */
static void text_speech(char* out, int size, const u8* s, int len, int exact) {
    char seg[ED_TEXT_MAX * 2];
    char ws[64];
    int first = -1;
    int last = -1;
    int blank = 0;
    int any = 0;
    int a;
    int i;

    out[0] = '\0';
    if (s == NULL || len <= 0) {
        return;
    }
    for (i = 0; i < len; i++) {
        if (!is_separator(s[i])) {
            if (first < 0) {
                first = i;
            }
            last = i;
        }
    }
    if (first < 0) {
        if (exact) {
            blank_run_text(out, size, s, 0, len);
        }
        return;
    }
    if (exact && first > 0) {
        blank_run_text(ws, sizeof(ws), s, 0, first);
        cat(out, size, "%s, then ", ws);
    }
    for (a = first; a <= last;) {
        int b = a;
        while (b <= last && s[b] != CHAR_NEW_LINE) {
            b++;
        }
        game_text(seg, sizeof(seg), s + a, b - a);
        if (seg[0] == '\0') {
            blank++;
        } else {
            if (any) {
                cat(out, size, "%s", ends_pause(out) ? " " : ". ");
                if (exact && blank > 0) {
                    cat(out, size, "%d blank line%s. ", blank, plural(blank));
                }
            }
            cat(out, size, "%s", seg);
            any = 1;
            blank = 0;
        }
        a = b + 1;
    }
    if (exact && last + 1 < len) {
        blank_run_text(ws, sizeof(ws), s, last + 1, len);
        cat(out, size, ", then %s", ws);
    }
}

/* Speaks text that may be longer than one speech buffer: first chunk with
 * `flags`, the rest queued behind it. */
static void say_long(const char* text, int flags) {
    const int chunk = PC_ACCESS_SPEECH_MAX - 64;
    char buf[PC_ACCESS_SPEECH_MAX];
    int len = (int)strlen(text);
    int pos = 0;
    int first = 1;

    while (pos < len) {
        int n = len - pos;
        if (n > chunk) {
            n = chunk;
            while (n > chunk / 2 && text[pos + n] != ' ') {
                n--;
            }
        }
        memcpy(buf, text + pos, n);
        buf[n] = '\0';
        pca_say(buf, first ? flags : (flags & ~PCA_F_INTERRUPT));
        first = 0;
        pos += n;
    }
}

/* Key name from keybindings.ini ("Space", "Left Shift", "Enter"). */
static const char* bind_name(PCInputCode code) {
    const char* n = pc_input_code_name(code);

    if (n == NULL || n[0] == '\0') {
        return "unbound";
    }
    if (strcmp(n, "Return") == 0) {
        return "Enter";
    }
    return n;
}

/* ------------------------------------------------------------------------- */
/* Submenu stack                                                             */
/* ------------------------------------------------------------------------- */

typedef struct {
    GAME_PLAY* play;
    Submenu* sm;
    Submenu_Overlay_c* ov;
    int cur;                 /* focused (top) overlay type */
    int stack[STACK_MAX];    /* stack[0] = cur, then parents */
    int n;
} EdCtx;

static int ctx_build(const PCAFrame* f, EdCtx* c) {
    int t;

    memset(c, 0, sizeof(*c));
    c->cur = -1;
    if (f == NULL || f->game_class != PCA_GAME_PLAY || f->play == NULL || !f->menu_open) {
        return 0;
    }
    c->play = (GAME_PLAY*)f->play;
    c->sm = &c->play->submenu;
    c->ov = c->sm->overlay;
    if (c->ov == NULL) {
        return 0;
    }
    c->cur = c->sm->current_menu_type;
    t = c->cur;
    while (t > mSM_OVL_NONE && t < mSM_OVL_NUM && c->n < STACK_MAX) {
        int i;
        for (i = 0; i < c->n; i++) {
            if (c->stack[i] == t) {
                return c->n > 0; /* corrupt parent chain */
            }
        }
        c->stack[c->n++] = t;
        t = c->ov->menu_info[t].pre_menu_type;
    }
    return c->n > 0;
}

static int ctx_has(const EdCtx* c, int type) {
    int i;

    for (i = 0; i < c->n; i++) {
        if (c->stack[i] == type) {
            return 1;
        }
    }
    return 0;
}

static mSM_MenuInfo_c* ctx_info(const EdCtx* c, int type) {
    return &c->ov->menu_info[type];
}

/* Overlays narrated here (the focused type). HBOARD (gyroid message board)
 * is menu2's alone: it opens the EDITOR on top of itself, and only while that
 * editor overlay is focused (menu_type EDITOR) does this module speak, answer
 * C or give F1 help. WARNING over the editor is the menu module's. */
int pca_editor_handles(int menu_type) {
    switch (menu_type) {
        case mSM_OVL_EDITOR:
        case mSM_OVL_LEDIT:
        case mSM_OVL_BOARD:
        case mSM_OVL_EDITENDCHK:
        case mSM_OVL_ADDRESS:
        case mSM_OVL_PASSWORDMAKE:
        case mSM_OVL_PASSWORDCHK:
            return 1;
        case mSM_OVL_HBOARD:
        default:
            return 0;
    }
}

/* ------------------------------------------------------------------------- */
/* Editor view                                                               */
/* ------------------------------------------------------------------------- */

typedef struct {
    int type;                /* mED_TYPE_* */
    int proc;                /* editor proc_status */
    int field;               /* letter field / secret-code entry (0 otherwise) */
    const u8* str;           /* buffer being edited */
    int len;
    int cursor;              /* caret index into text */
    int line;                /* caret visual line (_24) */
    int max_lines;
    int input_length;
    int col, row, mode, shift, arrange;
    int pw_line;             /* secret code check: line 0/1 */
    int header_pos;          /* letter header caret relative to the recipient name */
    int command;
    int processed;
    int now_code;            /* character being typed this frame */
    u8 text[ED_TEXT_MAX];    /* copy of the text (secret code check: both lines, 28 chars); keep last */
} EdView;

static int ed_view(const EdCtx* c, EdView* v) {
    mED_Ovl_c* ed = c->ov->editor_ovl;
    mSM_MenuInfo_c* mi = ctx_info(c, mSM_OVL_EDITOR);

    memset(v, 0, offsetof(EdView, text));
    if (ed == NULL || ed->input_str == NULL || mi->data0 < 0 || mi->data0 >= mED_TYPE_NUM) {
        return 0;
    }
    v->type = mi->data0;
    v->proc = mi->proc_status;
    v->str = ed->input_str;
    v->line = ed->_24;
    v->max_lines = ed->max_line_no;
    v->input_length = ed->input_length;
    v->col = ed->select_col;
    v->row = ed->select_row;
    v->mode = ed->input_mode;
    v->shift = ed->shift_mode;
    v->arrange = ed->arrange;
    v->command = ed->command;
    v->processed = ed->command_processed;
    v->now_code = ed->now_code;

    if (v->type == mED_TYPE_PASSWORDCHK && c->ov->passwordChk_ovl != NULL) {
        mPC_Ovl_c* pc = c->ov->passwordChk_ovl;
        v->pw_line = clampi(pc->selected_line, 0, 1);
        memcpy(v->text, pc->line0, mPC_STR_SIZE);
        memcpy(v->text + mPC_STR_SIZE, pc->line1, mPC_STR_SIZE);
        v->len = mPC_STR_SIZE * mPC_LINE_COUNT;
        v->cursor = v->pw_line * mPC_STR_SIZE + clampi(ed->cursor_idx, 0, mPC_STR_SIZE);
        return 1;
    }

    v->len = clampi(ed->now_str_len, 0, ED_TEXT_MAX);
    memcpy(v->text, ed->input_str, v->len);
    v->cursor = clampi(ed->cursor_idx, 0, v->len);
    if (v->type == mED_TYPE_BOARD && c->ov->board_ovl != NULL) {
        v->field = clampi(c->ov->board_ovl->field, 0, mBD_FIELD_NUM - 1);
        v->header_pos = c->ov->board_ovl->header_pos;
    } else if (v->type == mED_TYPE_PASSWORDMAKE && c->ov->passwordMake_ovl != NULL) {
        v->field = clampi(c->ov->passwordMake_ovl->selected_idx, 0, mPM_ENTRY_NUM - 1);
    }
    return 1;
}

/* Visual line starts, wrapping by pixel width like mED_get_col_line_width. */
static int ed_lines(const EdCtx* c, const EdView* v, int* starts) {
    mED_Ovl_c* ed = c->ov->editor_ovl;
    int lw = (ed != NULL && ed->line_width > 0) ? ed->line_width : 192;
    int cut = v->type != mED_TYPE_PASSWORDCHK;
    int n = 1;
    int w = 0;
    int i;

    starts[0] = 0;
    for (i = 0; i < v->len; i++) {
        u8 ch = v->text[i];
        if (ch == CHAR_NEW_LINE) {
            if (n < ED_LINES_MAX) {
                starts[n++] = i + 1;
            }
            w = 0;
        } else {
            int cw = mFont_GetCodeWidth(ch, cut);
            if (w + cw > lw) {
                if (n < ED_LINES_MAX) {
                    starts[n++] = i;
                }
                w = cw;
            } else {
                w += cw;
            }
        }
    }
    return n;
}

/* Text of visual line `line` ("" when blank). */
static void ed_line_text(const EdCtx* c, const EdView* v, int line, char* out, int size) {
    int starts[ED_LINES_MAX];
    int n = ed_lines(c, v, starts);
    int a;
    int b;

    out[0] = '\0';
    if (line < 0 || line >= n) {
        return;
    }
    a = starts[line];
    b = line + 1 < n ? starts[line + 1] : v->len;
    if (b > a && v->text[b - 1] == CHAR_NEW_LINE) {
        b--;
    }
    game_text(out, size, v->text + a, b - a);
    if (out[0] == '\0' && b > a) {
        blank_run_text(out, size, v->text, a, b); /* "3 spaces", not "blank" */
    }
}

/* Spelled characters "c, a, t" of text[a..b). */
static void spell(char* out, int size, const u8* s, int a, int b) {
    int i;

    out[0] = '\0';
    for (i = a; i < b; i++) {
        cat(out, size, "%s%s", i > a ? ", " : "", ch_name(s[i]));
    }
}

/* Word around (or just before) the caret: [*a, *b). */
static int ed_word_at(const EdView* v, int pos, int* a, int* b) {
    int s = clampi(pos, 0, v->len);
    int e;

    if ((s >= v->len || is_separator(v->text[s])) && s > 0 && !is_separator(v->text[s - 1])) {
        s--;
    }
    if (s >= v->len || is_separator(v->text[s])) {
        return 0;
    }
    e = s;
    while (s > 0 && !is_separator(v->text[s - 1])) {
        s--;
    }
    while (e < v->len && !is_separator(v->text[e])) {
        e++;
    }
    *a = s;
    *b = e;
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Letters                                                                   */
/* ------------------------------------------------------------------------- */

/* Greeting line with the recipient name spliced in, as the board draws it
 * (`exact`: see text_speech). */
static void bd_header_text(const EdCtx* c, int writing, int exact, char* out, int size) {
    mBD_Ovl_c* bd = c->ov->board_ovl;
    int open = ctx_info(c, mSM_OVL_BOARD)->data0;
    Mail_ct_c* ct;
    u8 tmp[MAIL_HEADER_LEN + PLAYER_NAME_LEN];
    int hlen;
    int hbs;
    int nl;
    int n = 0;

    out[0] = '\0';
    if (bd == NULL) {
        return;
    }
    ct = &bd->mail.content;
    hlen = clampi(bd->lengths[mBD_FIELD_HEADER], 0, MAIL_HEADER_LEN);
    if (open == mSM_BD_OPEN_WRITE_ISLAND || (!writing && open == mSM_BD_OPEN_READ_ISLAND)) {
        text_speech(out, size, ct->header, hlen, exact);
        return;
    }
    if (!writing && (ct->mail_type == mMl_TYPE_SHOP_SALE_LEAFLET || ct->mail_type == mMl_TYPE_BROKER_SALE_LEAFLET ||
                     ct->mail_type == mMl_TYPE_OMIKUJI)) {
        text_speech(out, size, ct->header, MAIL_HEADER_LEN, 0);
        return;
    }
    hbs = clampi(ct->header_back_start, 0, MAIL_HEADER_LEN);
    nl = clampi(bd->header_name_len, 0, PLAYER_NAME_LEN);
    memcpy(tmp, ct->header, hbs);
    n = hbs;
    memcpy(tmp + n, bd->mail.header.recipient.personalID.player_name, nl);
    n += nl;
    if (hlen > hbs) {
        memcpy(tmp + n, ct->header + hbs, hlen - hbs);
        n += hlen - hbs;
    }
    text_speech(out, size, tmp, n, exact);
}

static void bd_recipient(const EdCtx* c, char* out, int size) {
    mBD_Ovl_c* bd = c->ov->board_ovl;

    out[0] = '\0';
    if (bd != NULL) {
        name_text(out, size, bd->mail.header.recipient.personalID.player_name, PLAYER_NAME_LEN);
    }
}

/* Whole letter as read on screen: each part its own sentence ("Greeting:
 * ...  Body: ...  Signature: ...", labels from verbosity 1), body lines
 * separated by sentence breaks. */
static void bd_letter_text(const EdCtx* c, int writing, int with_paper, char* out, int size) {
    mBD_Ovl_c* bd = c->ov->board_ovl;
    char buf[ED_TEXT_MAX * 2];
    int labels = writing || pca_verbosity() >= 1;

    out[0] = '\0';
    if (bd == NULL) {
        return;
    }
    if (!writing) {
        name_text(buf, sizeof(buf), bd->mail.header.sender.personalID.player_name, PLAYER_NAME_LEN);
        if (buf[0]) {
            cat(out, size, "Letter from %s.", buf);
        } else {
            cat(out, size, "Letter.");
        }
    } else {
        bd_recipient(c, buf, sizeof(buf));
        cat(out, size, "Letter to %s.", buf[0] ? buf : "nobody yet");
    }
    if (with_paper) {
        pca_text_item_name(buf, sizeof(buf), (u16)(ITM_PAPER_START + (bd->mail.content.paper_type % PAPER_UNIQUE_NUM)));
        if (buf[0]) {
            cat(out, size, " On %s.", buf);
        }
    }
    bd_header_text(c, writing, writing, buf, sizeof(buf));
    if (buf[0]) {
        add_sentence(out, size, labels ? "Greeting" : NULL, buf);
    }
    text_speech(buf, sizeof(buf), bd->mail.content.body, clampi(bd->lengths[mBD_FIELD_BODY], 0, MAIL_BODY_LEN),
                writing);
    if (buf[0]) {
        add_sentence(out, size, labels ? "Body" : NULL, buf);
    }
    text_speech(buf, sizeof(buf), bd->mail.content.footer,
                clampi(bd->lengths[mBD_FIELD_FOOTER], 0, MAIL_FOOTER_LEN), writing);
    if (buf[0]) {
        add_sentence(out, size, labels ? "Signature" : NULL, buf);
    }
    if (!writing && bd->mail.present != EMPTY_NO) {
        pca_text_item_name_article(buf, sizeof(buf), bd->mail.present);
        if (buf[0]) {
            cat(out, size, " Attached present: %s.", buf);
        } else {
            cat(out, size, " A present is attached.");
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Editor descriptions                                                       */
/* ------------------------------------------------------------------------- */

static int ledit_type(const EdCtx* c) {
    if (!ctx_has(c, mSM_OVL_LEDIT)) {
        return -1;
    }
    {
        int t = ctx_info(c, mSM_OVL_LEDIT)->data0;
        return (t >= 0 && t < mLE_TYPE_NUM) ? t : -1;
    }
}

/* Mr. Resetti's "Say it!" (gaps G9): the only opener passes actor->reply as
 * the LEDIT buffer (ac_npc_majin3_talk.c_inc:75), and the typed text must
 * match ROM string RESETTI_GOOD_WORD_START + reply_idx exactly (16 bytes,
 * case-sensitive, space padded). Writes the expected phrase as game text. */
static int ledit_reset_phrase(const EdCtx* c, u8* out, int size) {
    mSM_MenuInfo_c* li;
    NPC_MAJIN3_ACTOR* actor;
    int idx;

    if (size < mString_DEFAULT_STR_SIZE || ledit_type(c) != mLE_TYPE_RESET) {
        return 0;
    }
    li = ctx_info(c, mSM_OVL_LEDIT);
    if (li->data2 == NULL) {
        return 0;
    }
    actor = (NPC_MAJIN3_ACTOR*)((u8*)li->data2 - offsetof(NPC_MAJIN3_ACTOR, reply));
    idx = actor->reply_idx;
    if (idx < 0 || idx > mString_RESETTI_GOOD_WORD_END - mString_RESETTI_GOOD_WORD_START) {
        return 0;
    }
    /* the loader leaves dst untouched when the string has no data address */
    memset(out, CHAR_SPACE, mString_DEFAULT_STR_SIZE);
    mString_Load_StringFromRom(out, mString_DEFAULT_STR_SIZE, mString_RESETTI_GOOD_WORD_START + idx);
    return 1;
}

/* K.K. song request: index of the song whose 16-byte name equals the typed
 * text (the game's own test in mLE_move_Wait), -1 if none. */
static int ledit_song_match(const EdView* v) {
    u8 buf[mIN_ITEM_NAME_LEN];
    int n = clampi(v->len, 0, mIN_ITEM_NAME_LEN);
    int i;

    memset(buf, CHAR_SPACE, sizeof(buf));
    memcpy(buf, v->text, n);
    for (i = 0; i < MINIDISK_NUM; i++) {
        if (memcmp(itemName_minidisk + i * mIN_ITEM_NAME_LEN, buf, mIN_ITEM_NAME_LEN) == 0) {
            return i;
        }
    }
    return -1;
}

/* "Matching songs: K.K. Bossa, K.K. Ballad" for what has been typed so far. */
static void ledit_song_hint(const EdView* v, char* out, int size) {
    char name[64];
    int len = v->len;
    int found = 0;
    int total = 0;
    int i;

    out[0] = '\0';
    len = clampi(len, 0, mIN_ITEM_NAME_LEN);
    while (len > 0 && v->text[len - 1] == CHAR_SPACE) {
        len--;
    }
    if (len <= 0) {
        return;
    }
    if (ledit_song_match(v) >= 0) {
        snprintf(out, size, "This is a K.K. song title.");
        return;
    }
    for (i = 0; i < MINIDISK_NUM; i++) {
        if (memcmp(itemName_minidisk + i * mIN_ITEM_NAME_LEN, v->text, len) == 0) {
            total++;
            if (found < 6) {
                name_text(name, sizeof(name), itemName_minidisk + i * mIN_ITEM_NAME_LEN, mIN_ITEM_NAME_LEN);
                cat(out, size, "%s%s", found ? ", " : "Matching songs: ", name);
                found++;
            }
        }
    }
    if (total > found) {
        cat(out, size, ", and %d more", total - found);
    }
    if (found) {
        cat(out, size, ".");
    } else {
        snprintf(out, size, "No K.K. song starts like this.");
    }
}

/* Extra help for some name boxes ("" for the others). */
static void ledit_extra(const EdCtx* c, const EdView* v, char* out, int size) {
    u8 phrase[mString_DEFAULT_STR_SIZE];
    char buf[128];

    out[0] = '\0';
    if (v->type != mED_TYPE_LEDIT) {
        return;
    }
    if (ledit_reset_phrase(c, phrase, sizeof(phrase))) {
        name_text(buf, sizeof(buf), phrase, sizeof(phrase));
        snprintf(out, size, "Phrase to type, exactly: %s.", buf);
    } else if (ledit_type(c) == mLE_TYPE_REQUEST) {
        ledit_song_hint(v, out, size);
    }
}

/* What is being written and how much fits. */
static void ed_purpose(const EdCtx* c, const EdView* v, char* out, int size) {
    char name[64];

    out[0] = '\0';
    switch (v->type) {
        case mED_TYPE_BOARD:
            bd_recipient(c, name, sizeof(name));
            snprintf(out, size, "Letter to %s.", name[0] ? name : "nobody yet");
            break;
        case mED_TYPE_HBOARD:
            snprintf(out, size, "Gyroid message, up to %d lines.", v->max_lines);
            break;
        case mED_TYPE_NOTICE:
            snprintf(out, size, "Bulletin board post, up to %d lines.", v->max_lines);
            break;
        case mED_TYPE_LEDIT: {
            int t = ledit_type(c);
            if (t >= 0) {
                snprintf(out, size, "%s %s, up to %d characters.", s_ledit_title[t], s_ledit_purpose[t],
                         v->input_length);
            } else {
                snprintf(out, size, "Name entry, up to %d characters.", v->input_length);
            }
            break;
        }
        case mED_TYPE_CP_TITLE:
            snprintf(out, size, "Folder name, up to %d characters.", v->input_length);
            break;
        case mED_TYPE_DIARY:
            snprintf(out, size, "Diary entry, up to %d lines.", v->max_lines);
            break;
        case mED_TYPE_PASSWORDMAKE:
            snprintf(out, size, "Enter a receiver. Secret code for a town name and a player name.");
            break;
        case mED_TYPE_PASSWORDCHK:
            snprintf(out, size, "Enter a secret code. Two lines of %d characters.", mPC_STR_SIZE);
            break;
        default:
            break;
    }
}

/* Name of the current field with its capacity ("" for single-field editors). */
static void ed_field_label(const EdView* v, char* out, int size) {
    out[0] = '\0';
    switch (v->type) {
        case mED_TYPE_BOARD:
            if (v->field == mBD_FIELD_BODY) {
                snprintf(out, size, "%s, up to %d lines", s_bd_field[v->field], v->max_lines);
            } else {
                snprintf(out, size, "%s", s_bd_field[v->field]);
            }
            break;
        case mED_TYPE_PASSWORDMAKE:
            snprintf(out, size, "%s, up to %d characters", v->field == mPM_ENTRY_TOWN ? "Town name" : "Player name",
                     v->field == mPM_ENTRY_TOWN ? LAND_NAME_SIZE : PLAYER_NAME_LEN);
            break;
        case mED_TYPE_PASSWORDCHK:
            snprintf(out, size, "Line %d", v->pw_line + 1);
            break;
        default:
            break;
    }
}

/* Text of the current field, exact about blank space ("3 spaces"); "empty"
 * when there is nothing. */
static void ed_field_text(const EdCtx* c, const EdView* v, char* out, int size) {
    out[0] = '\0';
    if (v->type == mED_TYPE_BOARD && v->field == mBD_FIELD_HEADER) {
        bd_header_text(c, 1, 1, out, size);
    } else if (v->type == mED_TYPE_PASSWORDCHK) {
        /* fixed 14-character lines: the trailing spaces are padding */
        game_text(out, size, v->text + v->pw_line * mPC_STR_SIZE, mPC_STR_SIZE);
    } else {
        text_speech(out, size, v->text, v->len, 1);
    }
    if (out[0] == '\0') {
        snprintf(out, size, "%s", v->len == 0 || v->type == mED_TYPE_PASSWORDCHK ? "empty" : "blank");
    }
}

/* What is at the caret: a character, the recipient name, or the end. */
static void ed_caret_char(const EdCtx* c, const EdView* v, char* out, int size) {
    mBD_Ovl_c* bd = c->ov->board_ovl;

    if (v->type == mED_TYPE_BOARD && v->field == mBD_FIELD_HEADER && bd != NULL &&
        ctx_info(c, mSM_OVL_BOARD)->data0 != mSM_BD_OPEN_WRITE_ISLAND &&
        v->header_pos == mBD_HEADER_POS_PRE_NAME && v->cursor == bd->mail.content.header_back_start) {
        char name[64];
        bd_recipient(c, name, sizeof(name));
        snprintf(out, size, "recipient %s", name);
        return;
    }
    if (v->type == mED_TYPE_PASSWORDCHK) {
        int in_line = v->cursor - v->pw_line * mPC_STR_SIZE;
        if (in_line >= mPC_STR_SIZE) {
            snprintf(out, size, "end of line");
        } else {
            snprintf(out, size, "%s", ch_name(v->text[v->cursor]));
        }
        return;
    }
    if (v->cursor >= v->len) {
        snprintf(out, size, "end");
    } else {
        snprintf(out, size, "%s", ch_name(v->text[v->cursor]));
    }
}

/* Room left in a one-line field. The game takes a character only while the
 * text stays within input_length characters AND line_width pixels
 * (mED_input_single_line, mED_input_footer_line_sub), so the greeting line
 * (112 px) can be full long before 24 characters: measure both. */
static void ed_room_text(const EdCtx* c, const EdView* v, char* out, int size) {
    mED_Ovl_c* ed = c->ov->editor_ovl;
    int lw = (ed != NULL && ed->line_width > 0) ? ed->line_width : 0;
    int chars = v->input_length - v->len;
    int aw = mFont_GetCodeWidth('a', TRUE);
    int narrow = mFont_GetCodeWidth(CHAR_SPACE, TRUE);
    int px = 0;
    int fit;
    int i;

    for (i = 0; i < v->len; i++) {
        px += mFont_GetCodeWidth(v->text[i], TRUE);
    }
    px = lw - px; /* pixels left */
    if (mFont_GetCodeWidth('.', TRUE) < narrow) {
        narrow = mFont_GetCodeWidth('.', TRUE);
    }
    fit = chars;
    if (lw > 0 && aw > 0 && px / aw < fit) {
        fit = px / aw;
    }
    if (fit > 0) {
        snprintf(out, size, "room for about %d more character%s.", fit, plural(fit));
    } else if (chars > 0 && (lw <= 0 || px >= narrow)) {
        snprintf(out, size, "almost full.");
    } else {
        snprintf(out, size, "full.");
    }
}

/* "Line 2 of 6, character 1, e. 2 lines used." / "Character 3, end. 2
 * characters used, room for about 9 more characters." */
static void ed_caret_position(const EdCtx* c, const EdView* v, char* out, int size) {
    char ch[64];
    char room[96];

    ed_caret_char(c, v, ch, sizeof(ch));
    out[0] = '\0';
    if (v->type == mED_TYPE_PASSWORDCHK) {
        snprintf(out, size, "Line %d, character %d of %d, %s.", v->pw_line + 1,
                 v->cursor - v->pw_line * mPC_STR_SIZE + 1, mPC_STR_SIZE, ch);
    } else if (v->max_lines > 1) {
        int starts[ED_LINES_MAX];
        int n = ed_lines(c, v, starts);
        int line = 0;
        while (line + 1 < n && starts[line + 1] <= v->cursor) {
            line++;
        }
        snprintf(out, size, "Line %d of %d, character %d, %s. %d line%s used.", line + 1, v->max_lines,
                 v->cursor - starts[line] + 1, ch, n, plural(n));
        if (v->input_length > 0 && v->len >= v->input_length * v->max_lines) {
            cat(out, size, " Full.");
        }
    } else {
        ed_room_text(c, v, room, sizeof(room));
        if (v->type == mED_TYPE_BOARD && v->field == mBD_FIELD_HEADER) {
            /* the recipient name is not part of this buffer: a count would mislead */
            room[0] = (char)toupper((unsigned char)room[0]);
            snprintf(out, size, "Character %d, %s. %s", v->cursor + 1, ch, room);
        } else {
            snprintf(out, size, "Character %d, %s. %d character%s used, %s", v->cursor + 1, ch, v->len,
                     plural(v->len), room);
        }
    }
}

/* Key under the on-screen keyboard cursor. */
static void ed_key_text(const EdCtx* c, const EdView* v, char* out, int size) {
    int code = mED_pc_get_key_code(c->ov->editor_ovl, v->col, v->row);

    snprintf(out, size, "%s", code < 0 ? "unknown" : ch_name(code));
    if (pca_verbosity() >= 2) {
        cat(out, size, ", row %d column %d", v->row + 1, v->col + 1);
    }
}

static const char* ed_shift_name(const EdView* v) {
    return v->shift == mED_SHIFT_UPPER ? "Capitals and numbers" : "Lowercase";
}

/* Full description: purpose, every field, caret. */
static void ed_full_text(const EdCtx* c, const EdView* v, char* out, int size) {
    char buf[ED_TEXT_MAX * 2];
    char label[96];
    int reset = v->type == mED_TYPE_LEDIT && ledit_type(c) == mLE_TYPE_RESET;

    out[0] = '\0';
    ed_purpose(c, v, buf, sizeof(buf));
    cat(out, size, "%s ", buf);
    if (reset) {
        /* Mr. Resetti: the phrase to copy matters most, so it comes first */
        ledit_extra(c, v, buf, sizeof(buf));
        if (buf[0]) {
            cat(out, size, "%s ", buf);
        }
    }
    if (v->type == mED_TYPE_BOARD && c->ov->board_ovl != NULL) {
        mBD_Ovl_c* bd = c->ov->board_ovl;
        bd_header_text(c, 1, 1, buf, sizeof(buf));
        add_sentence(out, size, "Greeting line", buf[0] ? buf : "empty");
        text_speech(buf, sizeof(buf), bd->mail.content.body, clampi(bd->lengths[mBD_FIELD_BODY], 0, MAIL_BODY_LEN),
                    1);
        add_sentence(out, size, "Body", buf[0] ? buf : "empty");
        text_speech(buf, sizeof(buf), bd->mail.content.footer,
                    clampi(bd->lengths[mBD_FIELD_FOOTER], 0, MAIL_FOOTER_LEN), 1);
        add_sentence(out, size, "Signature", buf[0] ? buf : "empty");
        sep(out, size);
        cat(out, size, "Editing the %s. ", v->field == mBD_FIELD_HEADER ? "greeting line" :
                                            v->field == mBD_FIELD_BODY ? "body" : "signature");
    } else if (v->type == mED_TYPE_PASSWORDMAKE && c->ov->passwordMake_ovl != NULL) {
        mPM_Ovl_c* pm = c->ov->passwordMake_ovl;
        name_text(buf, sizeof(buf), pm->town_name, LAND_NAME_SIZE);
        cat(out, size, "Town name: %s. ", buf[0] ? buf : "empty");
        name_text(buf, sizeof(buf), pm->player_name, PLAYER_NAME_LEN);
        cat(out, size, "Player name: %s. ", buf[0] ? buf : "empty");
        ed_field_label(v, label, sizeof(label));
        cat(out, size, "Editing %s. ", label);
    } else if (v->type == mED_TYPE_PASSWORDCHK) {
        game_text(buf, sizeof(buf), v->text, mPC_STR_SIZE);
        cat(out, size, "Line 1: %s. ", buf[0] ? buf : "empty");
        game_text(buf, sizeof(buf), v->text + mPC_STR_SIZE, mPC_STR_SIZE);
        cat(out, size, "Line 2: %s. ", buf[0] ? buf : "empty");
    } else {
        ed_field_text(c, v, buf, sizeof(buf));
        add_sentence(out, size, "Text", buf);
        sep(out, size);
    }
    ed_caret_position(c, v, buf, sizeof(buf));
    cat(out, size, "%s", buf);
    if (!reset) {
        ledit_extra(c, v, buf, sizeof(buf));
        if (buf[0]) {
            cat(out, size, " %s", buf);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* State                                                                     */
/* ------------------------------------------------------------------------- */

static struct {
    /* editor */
    int ed_active;
    EdView prev;
    int typing;
    /* address book */
    int ad_in_stack;
    int ad_focus;
    int ad_new_letter;
    int ad_proc;
    int ad_page;
    int ad_sel;
    int ad_spoken_page;
    int board_first;
    int ad_rewrite;          /* opened with mAD_OPEN_WAIT (Rewrite in the pockets): the editor follows at once */
    u32 ad_trig;             /* menu trigger / repeat timer last frame (stale-trigger test) */
    int ad_rt;
    int ad_edge_armed;       /* no direction held since the book took focus: edges may be reported */
    u8 ad_recipient[PLAYER_NAME_LEN];
    /* edge feedback (no-op caret / delete / page commands) */
    int edge_kind;
    u32 edge_frame;
    u32 edge_cue_frame;
    /* "Is this OK?" */
    int ee_active;
    int ee_moving;
    int ee_sel;
    int ee_done;
    /* letters */
    int bd_in_stack;
    int bd_read_done;
    /* word command in progress (typing mode): steps still to be applied */
    int batch_left;
    int batch_kind;          /* PCA_ACT_CURSOR_LEFT / _RIGHT / _RESET */
    u32 batch_frame;
    int batch_steps;
    char batch_text[128];    /* the word being deleted */
} S;

static void reset_state(void) {
    int typing = S.typing;

    memset(&S, 0, sizeof(S));
    S.typing = typing;
    S.ad_spoken_page = -1;
}

/* ------------------------------------------------------------------------- */
/* Edge feedback                                                             */
/* ------------------------------------------------------------------------- */

#define EDGE_QUIET_FRAMES 32     /* the same edge again sooner: a held key repeating, cue only */
#define EDGE_HELD_CUE_FRAMES 30  /* held against the edge: one cue every half second (menu: 600 ms), so
                                  * the 60 ms tone never turns into a buzz over speech */

/* A command that did nothing: the edge cue panned toward the edge, and a
 * short word. A key held against the edge repeats only the cue, slowly. */
static void edge_feedback(int kind, const char* word, float pan) {
    u32 now = g_pca.frame;
    int quiet = kind == S.edge_kind && now - S.edge_frame < EDGE_QUIET_FRAMES;

    S.edge_kind = kind;
    S.edge_frame = now;
    if (!quiet || now - S.edge_cue_frame >= EDGE_HELD_CUE_FRAMES) {
        pc_access_cue(PC_ACCESS_CUE_EDGE, pan);
        S.edge_cue_frame = now;
    }
    if (!quiet) {
        pca_say(word, PCA_F_INTERRUPT);
        pca_log("EDITOR edge kind=%d '%s'", kind, word);
    }
}

/* ------------------------------------------------------------------------- */
/* Editor narration                                                          */
/* ------------------------------------------------------------------------- */

static void ed_announce_open(const EdCtx* c, const EdView* v) {
    char out[LONG_MAX_TEXT];
    char buf[ED_TEXT_MAX * 2];
    char label[96];
    int verb = pca_verbosity();

    out[0] = '\0';
    if (S.ad_rewrite && v->type == mED_TYPE_BOARD && ctx_has(c, mSM_OVL_BOARD) &&
        ctx_info(c, mSM_OVL_BOARD)->data0 == mSM_BD_OPEN_REWRITE) {
        /* Rewrite from the pockets: the address book flashed by unannounced */
        cat(out, sizeof(out), "Rewriting letter. ");
    }
    S.ad_rewrite = 0;
    ed_purpose(c, v, buf, sizeof(buf));
    cat(out, sizeof(out), "%s ", buf);
    ed_field_label(v, label, sizeof(label));
    ed_field_text(c, v, buf, sizeof(buf));
    add_sentence(out, sizeof(out), label[0] ? label : NULL, buf);
    sep(out, sizeof(out));
    if (ledit_type(c) == mLE_TYPE_RESET) {
        ledit_extra(c, v, buf, sizeof(buf));
        if (buf[0]) {
            cat(out, sizeof(out), "%s Press %s twice to spell it. ", buf, g_pc_typing_mode ? "Alt+C" : "C");
        }
    } else if (ledit_type(c) == mLE_TYPE_REQUEST && verb >= 1) {
        cat(out, sizeof(out), "Type the exact song title; %s lists matching songs. ", g_pc_typing_mode ? "Alt+C" : "C");
    }
    if (verb >= 1 && v->len > 0 && v->type != mED_TYPE_PASSWORDCHK) {
        ed_caret_char(c, v, buf, sizeof(buf));
        cat(out, sizeof(out), "Cursor: %s. ", buf);
    }
    if (verb >= 1) {
        ed_key_text(c, v, buf, sizeof(buf));
        cat(out, sizeof(out), "Keyboard: %s, %s. ", s_kb_page[clampi(v->mode, 0, mED_INPUT_MODE_NUM - 1)], buf);
    }
#ifdef KEYBOARD_TYPING
    if (g_pc_typing_mode) {
        cat(out, sizeof(out), "Typing mode on.");
    } else {
        cat(out, sizeof(out), "Press Tab to type with your keyboard%s.", verb >= 1 ? ", or F1 for keys" : "");
    }
#else
    if (verb >= 1) {
        cat(out, sizeof(out), "Press F1 for keys.");
    }
#endif
    pca_log("EDITOR open type=%d field=%d len=%d", v->type, v->field, v->len);
    say_long(out, PCA_F_INTERRUPT);
    ed_full_text(c, v, buf, sizeof(buf));
    pca_set_context_text(buf);
}

static void ed_say_typing_mode(const EdCtx* c, const EdView* v) {
    char buf[256];
    int verb = pca_verbosity();

    if (g_pc_typing_mode) {
        if (verb == 0) {
            pca_say("Typing on", PCA_F_INTERRUPT);
        } else {
            snprintf(buf, sizeof(buf), "Typing mode on. %s%s Tab turns it off.",
                     v->type == mED_TYPE_BOARD ? "Enter goes to the next line or part, Ctrl+Enter finishes."
                     : v->max_lines > 1        ? "Enter starts a new line, Ctrl+Enter finishes."
                                               : "Enter finishes.",
                     verb >= 2 ? " Backspace deletes, arrow keys move the cursor, Ctrl+X changes the accent." : "");
            pca_say(buf, PCA_F_INTERRUPT);
        }
    } else {
        char key[64];
        ed_key_text(c, v, key, sizeof(key));
        snprintf(buf, sizeof(buf), "Typing mode off. On-screen keyboard, %s", key);
        pca_say(buf, PCA_F_INTERRUPT);
    }
    pca_log("EDITOR typing=%d", g_pc_typing_mode);
}

/* Field switch (letter part, secret-code entry). */
static void ed_say_field(const EdCtx* c, const EdView* v) {
    char label[96];
    char text[ED_TEXT_MAX * 2];
    char out[LONG_MAX_TEXT];

    ed_field_label(v, label, sizeof(label));
    ed_field_text(c, v, text, sizeof(text));
    snprintf(out, sizeof(out), "%s: %s", label[0] ? label : "Text", text);
    say_long(out, PCA_F_INTERRUPT);
}

/* Echo of inserted / deleted / replaced text. Returns 1 when something was said. */
static int ed_say_text_change(const EdCtx* c, const EdView* o, const EdView* v) {
    char out[ED_TEXT_MAX * 2];
    char buf[ED_TEXT_MAX * 2];
    int p = 0;
    int s = 0;
    int min;
    int ins;
    int del;
    int pw = v->type == mED_TYPE_PASSWORDCHK;

    if (o->len == v->len && memcmp(o->text, v->text, v->len) == 0) {
        return 0;
    }
    out[0] = '\0';

    /* the common cases, using the caret to pick the right character */
    if ((v->len == o->len + 1 || pw) && v->cursor == o->cursor + 1 && o->cursor < v->len) {
        u8 ch = v->text[o->cursor];
        snprintf(out, sizeof(out), "%s", ch_name(ch));
        if (pca_verbosity() >= 2 && is_separator(ch)) {
            /* word echo: the word just finished */
            int a;
            int b;
            if (o->cursor > 0 && ed_word_at(v, o->cursor - 1, &a, &b) && b <= o->cursor) {
                game_text(buf, sizeof(buf), v->text + a, b - a);
                cat(out, sizeof(out), ", %s", buf);
            }
        }
        if (!pw && v->max_lines <= 1 && v->input_length > 0 && v->len >= v->input_length) {
            cat(out, sizeof(out), ", full");
        }
    } else if ((v->len == o->len - 1 || pw) && v->cursor == o->cursor - 1 && v->cursor < o->len) {
        snprintf(out, sizeof(out), "%s deleted", ch_name(o->text[v->cursor]));
    } else {
        min = o->len < v->len ? o->len : v->len;
        while (p < min && o->text[p] == v->text[p]) {
            p++;
        }
        while (s < min - p && o->text[o->len - 1 - s] == v->text[v->len - 1 - s]) {
            s++;
        }
        ins = v->len - p - s;
        del = o->len - p - s;
        if (ins > 0) {
            if (ins == 1) {
                snprintf(out, sizeof(out), "%s", ch_name(v->text[p]));
            } else {
                game_text(out, sizeof(out), v->text + p, ins);
            }
        } else if (del > 0) {
            if (del == 1) {
                snprintf(out, sizeof(out), "%s deleted", ch_name(o->text[p]));
            } else {
                game_text(buf, sizeof(buf), o->text + p, del);
                snprintf(out, sizeof(out), "%s deleted", buf[0] ? buf : "text");
            }
        }
    }
    if (pw && v->pw_line != o->pw_line) {
        cat(out, sizeof(out), "%sline %d", out[0] ? ", " : "", v->pw_line + 1);
    }
    if (out[0]) {
        pca_say(out, PCA_F_INTERRUPT);
        return 1;
    }
    return 0;
}

/* Caret moved without a text change. */
static void ed_say_caret(const EdCtx* c, const EdView* o, const EdView* v) {
    char out[ED_TEXT_MAX * 2];
    char ch[64];

    ed_caret_char(c, v, ch, sizeof(ch));
    if (v->type == mED_TYPE_PASSWORDCHK) {
        if (v->pw_line != o->pw_line) {
            char line[64];
            game_text(line, sizeof(line), v->text + v->pw_line * mPC_STR_SIZE, mPC_STR_SIZE);
            snprintf(out, sizeof(out), "Line %d: %s. %s", v->pw_line + 1, line[0] ? line : "empty", ch);
        } else {
            snprintf(out, sizeof(out), "%s", ch);
        }
    } else if (v->max_lines > 1 && v->line != o->line &&
               (v->command == mED_COMMAND_CURSOL_UPPER || v->command == mED_COMMAND_CURSOL_LOWER)) {
        char line[ED_TEXT_MAX]; /* one line; leaves room for "Line N: " in out */
        ed_line_text(c, v, v->line, line, sizeof(line));
        snprintf(out, sizeof(out), "Line %d: %s", v->line + 1, line[0] ? line : "blank");
    } else if (v->max_lines > 1 && v->line != o->line) {
        snprintf(out, sizeof(out), "Line %d, %s", v->line + 1, ch);
    } else {
        snprintf(out, sizeof(out), "%s", ch);
    }
    pca_say(out, PCA_F_INTERRUPT);
}

static int ed_all_spaces(const EdView* v) {
    int i;

    for (i = 0; i < v->len; i++) {
        if (v->text[i] != CHAR_SPACE) {
            return 0;
        }
    }
    return 1;
}

/* A caret or delete command the editor did not carry out: Down on the
 * signature, Up on the greeting or the first line, Backspace or Left at the
 * start, Right with nothing more to do. The game is silent for most of these
 * (command_processed stays FALSE and nothing changes). Returns 1 if handled. */
static int ed_noop_edge(const EdView* o, const EdView* v) {
    int parts = v->type == mED_TYPE_BOARD || v->type == mED_TYPE_PASSWORDMAKE;
    int lines = v->max_lines > 1 || v->type == mED_TYPE_PASSWORDCHK;
    const char* word;
    float pan = 0.0f;

    if (v->proc != mSM_OVL_PROC_PLAY || o->proc != mSM_OVL_PROC_PLAY || v->processed ||
        (o->command == v->command && !o->processed)) {
        return 0;
    }
    if (v->field != o->field || v->str != o->str || v->cursor != o->cursor || v->len != o->len ||
        v->header_pos != o->header_pos || v->pw_line != o->pw_line) {
        return 0;
    }
    switch (v->command) {
        case mED_COMMAND_BACKSPACE:
        case mED_COMMAND_CURSOL_LEFT:
            word = v->len == 0 ? "Empty" : "Start";
            pan = -0.6f;
            break;
        case mED_COMMAND_CURSOL_RIGHT:
            word = v->len == 0 ? "Empty" : "End";
            pan = 0.6f;
            break;
        case mED_COMMAND_CURSOL_UPPER:
            word = parts ? "First part" : lines ? "First line" : "One line only";
            break;
        case mED_COMMAND_CURSOL_LOWER:
            word = parts ? "Last part" : lines ? "Last line" : "One line only";
            break;
        default:
            return 0;
    }
    edge_feedback(v->command, word, pan);
    return 1;
}

static void ed_update_keyboard(const EdCtx* c, const EdView* o, const EdView* v) {
    char key[64];
    char out[160];

    if (v->mode == o->mode && v->shift == o->shift && v->arrange == o->arrange && v->col == o->col &&
        v->row == o->row) {
        return;
    }
    ed_key_text(c, v, key, sizeof(key));
    if (v->mode != o->mode) {
        snprintf(out, sizeof(out), "%s, %s", s_kb_page[clampi(v->mode, 0, mED_INPUT_MODE_NUM - 1)], key);
    } else if (v->shift != o->shift) {
        if (v->mode != mED_INPUT_MODE_LETTER) {
            return; /* shift only changes the letters page */
        }
        snprintf(out, sizeof(out), "%s, %s", ed_shift_name(v), key);
    } else if (v->arrange != o->arrange) {
        snprintf(out, sizeof(out), "%s layout, %s", v->arrange == mED_ARRANGE_ALPHA ? "Alphabetical" : "QWERTY", key);
    } else {
        snprintf(out, sizeof(out), "%s", key);
    }
    pca_say(out, PCA_F_INTERRUPT);
}

static void ed_update_text(const EdCtx* c, const EdView* o, const EdView* v) {
    char buf[ED_TEXT_MAX * 2];

    /* finished (Start / Enter): the editor slides out */
    if (o->proc == mSM_OVL_PROC_PLAY && v->proc == mSM_OVL_PROC_MOVE && v->command == mED_COMMAND_END_EDIT) {
        if (v->max_lines <= 1 && v->type != mED_TYPE_PASSWORDCHK) {
            ed_field_text(c, v, buf, sizeof(buf));
            if (ledit_type(c) == mLE_TYPE_REQUEST) {
                pca_sayf(PCA_F_INTERRUPT, "Done, %s. %s", buf,
                         ledit_song_match(v) >= 0 ? "A K.K. song title." : "Not a K.K. song title.");
            } else {
                pca_sayf(PCA_F_INTERRUPT, "Done, %s", buf);
            }
        } else {
            pca_say("Done", PCA_F_INTERRUPT);
        }
        pca_log("EDITOR end type=%d len=%d", v->type, v->len);
        return;
    }

    /* finish refused */
    if (v->proc == mSM_OVL_PROC_PLAY && v->command == mED_COMMAND_END_EDIT && !v->processed &&
        !(o->command == mED_COMMAND_END_EDIT && !o->processed)) {
        if (v->type == mED_TYPE_LEDIT) {
            if (o->len == 0 || ed_all_spaces(o)) {
                pca_say("Can't be blank. Type something first.", PCA_F_INTERRUPT);
            } else {
                pca_say("Not accepted, the text was cleared. Try a different one.", PCA_F_INTERRUPT);
            }
            pca_log("EDITOR end refused (ledit)");
            return;
        }
        if (v->type == mED_TYPE_PASSWORDMAKE && v->field == mPM_ENTRY_PLAYER && v->len == 0) {
            pca_say("Player name can't be blank.", PCA_F_INTERRUPT);
            return;
        }
    }
    /* a character the field silently refused (new line in a one-line field, full code line) */
    if (v->proc == mSM_OVL_PROC_PLAY && v->command == mED_COMMAND_OUTPUT_CODE && !v->processed &&
        !(o->command == mED_COMMAND_OUTPUT_CODE && !o->processed)) {
        if (v->now_code == CHAR_NEW_LINE) {
            pca_say("No new line here", PCA_F_INTERRUPT);
        } else if (v->type == mED_TYPE_PASSWORDCHK) {
            pca_say("Line full", PCA_F_INTERRUPT);
        } else {
            pca_sayf(PCA_F_INTERRUPT, "Can't type %s here", ch_name(v->now_code));
        }
        return;
    }
    /* secret code receiver: Start/Down on an empty town name is refused */
    if (v->type == mED_TYPE_PASSWORDMAKE && v->proc == mSM_OVL_PROC_PLAY && v->field == mPM_ENTRY_TOWN &&
        v->command == mED_COMMAND_CURSOL_LOWER && !v->processed && v->len == 0 &&
        !(o->command == mED_COMMAND_CURSOL_LOWER && !o->processed)) {
        pca_say("Town name can't be blank.", PCA_F_INTERRUPT);
        return;
    }
    /* caret / delete commands that did nothing */
    if (ed_noop_edge(o, v)) {
        return;
    }

    /* field switch (letter part / secret-code entry) */
    if (v->field != o->field || (v->type != mED_TYPE_PASSWORDCHK && v->str != o->str)) {
        ed_say_field(c, v);
        return;
    }

    if (ed_say_text_change(c, o, v)) {
        return;
    }

    /* the address book takes over on the recipient name: it narrates itself */
    if (v->header_pos != o->header_pos &&
        (v->header_pos == mBD_HEADER_POS_ON_NAME || o->header_pos == mBD_HEADER_POS_ON_NAME)) {
        return;
    }

    if (v->cursor != o->cursor || v->pw_line != o->pw_line || v->header_pos != o->header_pos ||
        (v->line != o->line && v->max_lines > 1)) {
        ed_say_caret(c, o, v);
    }
}

/* ------------------------------------------------------------------------- */
/* Word commands (typing mode): Ctrl+Left/Right jump, Ctrl+Backspace delete  */
/* ------------------------------------------------------------------------- */

/* Caret index after a word jump / start of the word a delete removes. */
static int ed_word_target(const EdView* v, int dir) {
    int p = v->cursor;

    if (dir < 0) {
        while (p > 0 && is_separator(v->text[p - 1])) {
            p--;
        }
        while (p > 0 && !is_separator(v->text[p - 1])) {
            p--;
        }
    } else {
        while (p < v->len && !is_separator(v->text[p])) {
            p++;
        }
        while (p < v->len && is_separator(v->text[p])) {
            p++;
        }
    }
    return p;
}

/* Spoken once the last step of a word command has been applied. */
static void ed_say_batch_done(const EdCtx* c, const EdView* v) {
    char buf[ED_TEXT_MAX * 2];
    int a;
    int b;

    if (S.batch_kind == PCA_ACT_CURSOR_RESET) {
        pca_sayf(PCA_F_INTERRUPT, "%s deleted", S.batch_text[0] ? S.batch_text : "word");
    } else if (v->cursor >= v->len) {
        pca_say("end", PCA_F_INTERRUPT);
    } else if (v->cursor == 0 && S.batch_kind == PCA_ACT_CURSOR_LEFT && !ed_word_at(v, 0, &a, &b)) {
        pca_say("start", PCA_F_INTERRUPT);
    } else if (!is_separator(v->text[v->cursor]) && ed_word_at(v, v->cursor, &a, &b)) {
        game_text(buf, sizeof(buf), v->text + a, b - a);
        pca_say(buf[0] ? buf : ch_name(v->text[v->cursor]), PCA_F_INTERRUPT);
    } else {
        ed_caret_char(c, v, buf, sizeof(buf));
        pca_say(buf, PCA_F_INTERRUPT);
    }
}

/* Queues the single caret / backspace steps of a word command. */
static void ed_word_command(const EdView* v, int action, u32 frame) {
#ifdef KEYBOARD_TYPING
    int dir = action == PCA_ACT_CURSOR_RIGHT ? 1 : -1;
    int target;
    int steps;
    int cmd;
    int i;
    const int flags = PCA_F_INTERRUPT | PCA_F_USER;

    if (!(g_pc_typing_mode && g_pc_editor_active)) {
        pca_say("Word commands work in typing mode. Press Tab first.", flags);
        return;
    }
    if (v->type == mED_TYPE_PASSWORDCHK) {
        pca_say("Not available for secret codes", flags);
        return;
    }
    if (S.batch_left > 0) {
        return;
    }
    target = ed_word_target(v, dir);
    steps = dir > 0 ? target - v->cursor : v->cursor - target;
    if (steps <= 0) {
        pca_say(dir > 0 ? "end" : "start", flags);
        return;
    }
    steps = clampi(steps, 1, PC_TYPING_QUEUE_SIZE - 1 - g_pc_typing_queue.count);
    if (steps <= 0) {
        return;
    }
    S.batch_text[0] = '\0';
    if (action == PCA_ACT_CURSOR_RESET) {
        cmd = PC_TYPING_CMD_BACKSPACE;
        game_text(S.batch_text, sizeof(S.batch_text), v->text + v->cursor - steps, steps);
    } else {
        cmd = dir > 0 ? PC_TYPING_CMD_RIGHT : PC_TYPING_CMD_LEFT;
    }
    for (i = 0; i < steps; i++) {
        pc_typing_queue_push(cmd);
    }
    S.batch_left = steps;
    S.batch_steps = steps;
    S.batch_kind = action;
    S.batch_frame = frame;
    pca_log("EDITOR word command %d steps=%d", action, steps);
#else
    (void)v;
    (void)action;
    (void)frame;
    pca_say("Word commands need keyboard typing", PCA_F_INTERRUPT | PCA_F_USER);
#endif
}

static void update_editor(const EdCtx* c, int addr_focus) {
    EdView v;
    EdView* o = &S.prev;
    char dropped[16];

    if (!ctx_has(c, mSM_OVL_EDITOR) || !ed_view(c, &v)) {
        if (S.ed_active) {
            pca_log("EDITOR closed");
        }
        S.ed_active = 0;
        return;
    }
    if (!S.ed_active) {
        S.ed_active = 1;
        S.typing = g_pc_typing_mode;
        pc_typing_take_dropped(dropped, sizeof(dropped));
        ed_announce_open(c, &v);
        S.prev = v;
        return;
    }

    if (g_pc_typing_mode != S.typing) {
        S.typing = g_pc_typing_mode;
        ed_say_typing_mode(c, &v);
    }
    if (pc_typing_take_dropped(dropped, sizeof(dropped))) {
        pca_sayf(PCA_F_INTERRUPT, "%s not available", dropped);
    }

    /* a word command that stalled (refused step, address book took over) */
    if (S.batch_left > 0 && g_pca.frame - S.batch_frame > (u32)(S.batch_steps * 2 + 30)) {
        S.batch_left = 0;
    }

    if (c->cur == mSM_OVL_EDITOR && !addr_focus) {
        if (S.batch_left > 0 && v.proc == mSM_OVL_PROC_PLAY && v.field == o->field && v.str == o->str &&
            v.header_pos == o->header_pos) {
            /* fold the single steps of a word command into one announcement */
            if (v.cursor != o->cursor || v.len != o->len || memcmp(o->text, v.text, v.len) != 0) {
                if (--S.batch_left == 0) {
                    ed_say_batch_done(c, &v);
                }
            }
        } else {
            S.batch_left = 0;
            ed_update_text(c, o, &v);
            ed_update_keyboard(c, o, &v);
        }
        if (memcmp(o->text, v.text, v.len) != 0 || o->len != v.len || o->field != v.field) {
            char full[LONG_MAX_TEXT];
            ed_full_text(c, &v, full, sizeof(full));
            pca_set_context_text(full);
        }
    }
    S.prev = v;
}

/* ------------------------------------------------------------------------- */
/* Address book                                                              */
/* ------------------------------------------------------------------------- */

/* "<page>: <name>, 2 of 5" for the selected entry. */
static void ad_entry_text(mAD_Ovl_c* ad, int with_page, char* out, int size) {
    int page = clampi(ad->curIdx, 0, mAD_PAGE_NUM - 1);
    int sel = ad->selected_entry;
    int count = ad->page_entry_count[page];
    Mail_nm_c* nm = NULL;
    char name[64];

    out[0] = '\0';
    if (page == mAD_PAGE_PLAYER) {
        if (sel < PLAYER_NUM + 1) {
            nm = &ad->player_mail_name[sel];
        }
    } else {
        int idx = (page == mAD_PAGE_NPC1 ? mAD_PAGE_MAX_ENTRIES : 0) + sel;
        if (idx < ANIMAL_NUM_MAX) {
            nm = &ad->animal_mail_name[idx];
        }
    }
    if (nm == NULL) {
        return;
    }
    name_text(name, sizeof(name), nm->personalID.player_name, PLAYER_NAME_LEN);
    if (with_page) {
        cat(out, size, "%s: ", s_ad_page[page]);
    }
    cat(out, size, "%s", name[0] ? name : "no name");
    if (nm->type == mMl_NAME_TYPE_MUSEUM) {
        cat(out, size, ", museum");
    }
    if (count > 0) {
        cat(out, size, ", %d of %d", sel + 1, count);
    }
}

/* Key hint; the page keys only when there is another page to turn to. */
static void ad_hint(const mAD_Ovl_c* ad, char* out, int size) {
    const PCKeybindings* kb = &g_pc_keybindings;

    cat(out, size, " %s and %s choose, ", bind_name(kb->stick_up), bind_name(kb->stick_down));
    if (ad->page_count > 1) {
        cat(out, size, "%s and %s turn the page, ", bind_name(kb->stick_left), bind_name(kb->stick_right));
    }
    cat(out, size, "%s picks, %s goes back.", bind_name(kb->a), bind_name(kb->b));
}

/* A direction in this frame's menu trigger that left the selection where it
 * was (mAD_move_cursol: with one page there is no page to turn, so Left,
 * Right, Up on the first name and Down on the last do nothing). */
static void ad_update_edge(const mAD_Ovl_c* ad, u32 trig, int stale) {
    int count = ad->page_entry_count[clampi(ad->curIdx, 0, mAD_PAGE_NUM - 1)];
    const char* word = NULL;
    float pan = 0.0f;
    int kind;

    if (stale || (trig & (BUTTON_A | BUTTON_B | BUTTON_START)) != 0 || ad->page_count > 1) {
        return;
    }
    /* same order as mAD_move_cursol */
    if (trig & BUTTON_CLEFT) {
        word = "Only one page";
        pan = -0.6f;
        kind = 100 + PCA_DIR_W;
    } else if (trig & BUTTON_CDOWN) {
        if (ad->selected_entry >= count - 1) {
            word = "End of the list";
        }
        kind = 100 + PCA_DIR_S;
    } else if (trig & BUTTON_CUP) {
        if (ad->selected_entry == 0) {
            word = "Top of the list";
        }
        kind = 100 + PCA_DIR_N;
    } else if (trig & BUTTON_CRIGHT) {
        word = "Only one page";
        pan = 0.6f;
        kind = 100 + PCA_DIR_E;
    } else {
        return;
    }
    if (word != NULL) {
        edge_feedback(kind, word, pan);
    }
}

static void update_address(const EdCtx* c) {
    mAD_Ovl_c* ad = c->ov->address_ovl;
    mBD_Ovl_c* bd = c->ov->board_ovl;
    mSM_MenuInfo_c* mi = ctx_info(c, mSM_OVL_ADDRESS);
    mSM_Control_c* ctl = &c->ov->menu_control;
    int in = ad != NULL && ctx_has(c, mSM_OVL_ADDRESS);
    int focus;
    int stale;
    int dir_held;
    char out[512];
    char buf[256];

    if (!in) {
        if (S.ad_in_stack && S.board_first && bd != NULL && bd->first && ctx_has(c, mSM_OVL_BOARD)) {
            pca_say("Letter cancelled", PCA_F_INTERRUPT);
        }
        S.ad_in_stack = 0;
        S.ad_focus = 0;
        S.ad_rewrite = 0;
        return;
    }
    /* a live trigger never repeats with the same repeat timer on two frames
     * in a row (mSM_make_trigger_data zeroes it between repeats) */
    stale = ctl->trigger == S.ad_trig && ctl->repeat_timer == S.ad_rt;
    S.ad_trig = ctl->trigger;
    S.ad_rt = ctl->repeat_timer;
    if (!S.ad_in_stack) {
        S.ad_rewrite = mi->data0 == mAD_OPEN_WAIT;
    }
    S.ad_in_stack = 1;
    S.board_first = bd != NULL ? bd->first : 0;
    /* Rewrite (mAD_OPEN_WAIT): the book waits from its first frame and opens
     * the editor at once, so it never has focus and says nothing */
    focus = (c->cur == mSM_OVL_ADDRESS && mi->proc_status != mSM_OVL_PROC_WAIT) ||
            (c->cur == mSM_OVL_EDITOR && mi->proc_status == mSM_OVL_PROC_PLAY);
    /* a direction still held from the editor (L held along the greeting onto
     * the name) keeps repeating into the book: no edge until it is let go */
    dir_held = (ctl->last_trigger & (BUTTON_CUP | BUTTON_CDOWN | BUTTON_CLEFT | BUTTON_CRIGHT)) != 0;

    if (!focus) {
        if (S.ad_focus && !S.ad_new_letter && bd != NULL) {
            if (memcmp(S.ad_recipient, bd->mail.header.recipient.personalID.player_name, PLAYER_NAME_LEN) != 0) {
                bd_recipient(c, buf, sizeof(buf));
                pca_sayf(PCA_F_INTERRUPT, "To %s", buf);
            } else {
                pca_say("Back to the letter", PCA_F_INTERRUPT);
            }
        }
        S.ad_focus = 0;
        return;
    }

    out[0] = '\0';
    if (!S.ad_focus) {
        S.ad_focus = 1;
        S.ad_new_letter = bd != NULL ? bd->first : 0;
        if (bd != NULL) {
            memcpy(S.ad_recipient, bd->mail.header.recipient.personalID.player_name, PLAYER_NAME_LEN);
        }
        S.ad_proc = ad->proc_idx;
        S.ad_page = ad->curIdx;
        S.ad_sel = ad->selected_entry;
        S.ad_spoken_page = -1;
        S.ad_edge_armed = !dir_held;
        switch (ad->proc_idx) {
            case mAD_PROC_REFUSE:
                snprintf(out, sizeof(out), "Your address book is empty! Press %s to close.",
                         bind_name(g_pc_keybindings.a));
                break;
            case mAD_PROC_START:
                if (S.ad_new_letter && bd != NULL) {
                    cat(out, sizeof(out), "New letter");
                    if (pca_verbosity() >= 1) {
                        pca_text_item_name(buf, sizeof(buf),
                                           (u16)(ITM_PAPER_START + (bd->mail.content.paper_type % PAPER_UNIQUE_NUM)));
                        if (buf[0]) {
                            cat(out, sizeof(out), " on %s", buf);
                        }
                    }
                    cat(out, sizeof(out), ". ");
                }
                cat(out, sizeof(out), "Choose an addressee. Press %s to open the address book, %s to cancel.",
                    bind_name(g_pc_keybindings.a), bind_name(g_pc_keybindings.b));
                break;
            case mAD_PROC_SELECT:
                cat(out, sizeof(out), "%s", S.ad_new_letter ? "Choose an addressee. " : "Choose a new addressee. ");
                ad_entry_text(ad, 1, buf, sizeof(buf));
                cat(out, sizeof(out), "%s.", buf);
                S.ad_spoken_page = ad->curIdx;
                if (pca_verbosity() >= 1) {
                    ad_hint(ad, out, sizeof(out));
                }
                break;
            default:
                break;
        }
        if (out[0]) {
            pca_say(out, PCA_F_INTERRUPT);
            pca_set_context_text(out);
        }
        pca_log("ADDRESS focus proc=%d page=%d", ad->proc_idx, ad->curIdx);
        return;
    }
    if (!dir_held) {
        S.ad_edge_armed = 1;
    }

    if (ad->proc_idx == mAD_PROC_SELECT) {
        if (S.ad_proc != mAD_PROC_SELECT || ad->curIdx != S.ad_page || ad->selected_entry != S.ad_sel) {
            int with_page = ad->curIdx != S.ad_spoken_page;
            ad_entry_text(ad, with_page, buf, sizeof(buf));
            snprintf(out, sizeof(out), "%s", buf);
            if (S.ad_proc == mAD_PROC_START && pca_verbosity() >= 1) {
                cat(out, sizeof(out), ".");
                ad_hint(ad, out, sizeof(out));
            }
            pca_say(out, PCA_F_INTERRUPT);
            pca_set_context_text(out);
            S.ad_spoken_page = ad->curIdx;
        } else if (mi->proc_status == mSM_OVL_PROC_PLAY && S.ad_edge_armed) {
            ad_update_edge(ad, ctl->trigger, stale);
        }
        S.ad_page = ad->curIdx;
        S.ad_sel = ad->selected_entry;
    } else if (ad->proc_idx == mAD_PROC_REFUSE && S.ad_proc != mAD_PROC_REFUSE) {
        pca_say("Your address book is empty!", PCA_F_INTERRUPT);
    }
    S.ad_proc = ad->proc_idx;
}

/* ------------------------------------------------------------------------- */
/* "Is this OK?"                                                             */
/* ------------------------------------------------------------------------- */

static int ee_answer_count(const EdCtx* c) {
    int type = ctx_info(c, mSM_OVL_EDITENDCHK)->data0;
    return type == mEE_TYPE_BOARD ? 2 : 3;
}

/* Overlay that acts on the answer. pre_menu_type is not reliable: a letter's
 * box is opened while the editor is still on top and is spliced onto ADDRESS
 * when the editor closes (mSM_return_func), so search the stack instead. */
static int ee_owner(const EdCtx* c) {
    int i;

    for (i = 1; i < c->n; i++) {
        switch (c->stack[i]) {
            case mSM_OVL_BOARD:
            case mSM_OVL_DIARY:
            case mSM_OVL_NOTICE:
            case mSM_OVL_MSCORE:
            case mSM_OVL_DESIGN:
            case mSM_OVL_CPMAIL:
            case mSM_OVL_CPORIGINAL:
            case mSM_OVL_GBA:
                return c->stack[i];
            default:
                break;
        }
    }
    return mSM_OVL_NONE;
}

static void ee_outcome(const EdCtx* c, const mSM_MenuInfo_c* mi) {
    int answer = mi->data1;
    int owner = ee_owner(c);
    const char* s = NULL;

    /* Shared rule with menu2 (pc_access_menu_other.c ee_outcome): both decide
     * on the box's first closing frame from its pre_menu_type. That is stack[1],
     * so owner == pre_menu_type exactly when the parent is an owner overlay.
     * menu2 then speaks Yes / Throw it out for NOTICE, MSCORE, DESIGN, CPMAIL,
     * CPORIGINAL and GBA (all owners); it is silent for DIARY and for any other
     * parent (EDITOR still on top, TAG, NONE after a splice), and we speak. */
    if (answer != 1 && owner != mSM_OVL_DIARY && pca_menu2_handles(owner) && mi->pre_menu_type == owner) {
        pca_log("EDITENDCHK answer=%d owner=%d (menu2 speaks)", answer, owner);
        return;
    }
    if (answer == 1) {
        s = "Rewrite";
    } else if (answer == 2) {
        switch (owner) {
            case mSM_OVL_NOTICE: s = "Post thrown out."; break;
            case mSM_OVL_MSCORE: s = "Original tune kept."; break;
            default:             s = "Changes thrown out."; break;
        }
    } else {
        switch (owner) {
            case mSM_OVL_BOARD:  s = "Letter written."; break;
            case mSM_OVL_DIARY:  s = "Diary saved."; break;
            case mSM_OVL_NOTICE: s = "Posted on the bulletin board."; break;
            case mSM_OVL_MSCORE: s = "Town tune saved."; break;
            case mSM_OVL_DESIGN: s = "Pattern saved."; break;
            default:             s = "Saved."; break;
        }
    }
    pca_say(s, PCA_F_INTERRUPT);
    pca_set_context_text(s);
    pca_log("EDITENDCHK answer=%d owner=%d pre=%d", answer, owner, mi->pre_menu_type);
}

static void ee_text(const EdCtx* c, char* out, int size) {
    mEE_Ovl_c* ee = c->ov->editEndChk_ovl;
    int num = ee_answer_count(c);
    int i;

    snprintf(out, size, "Is this OK?");
    if (ee == NULL) {
        return;
    }
    if (!ee->moving_in) {
        cat(out, size, " Press %s to see the choices, %s to rewrite.", bind_name(g_pc_keybindings.a),
            bind_name(g_pc_keybindings.b));
        return;
    }
    cat(out, size, " Choices:");
    for (i = 0; i < num; i++) {
        cat(out, size, " %s%s", s_ee_answer[i], i + 1 < num ? "," : ".");
    }
    cat(out, size, " Selected: %s.", s_ee_answer[clampi(ee->selected_answer, 0, num - 1)]);
}

static void update_editendchk(const EdCtx* c) {
    mEE_Ovl_c* ee = c->ov->editEndChk_ovl;
    mSM_MenuInfo_c* mi = ctx_info(c, mSM_OVL_EDITENDCHK);
    int num;
    char out[256];

    if (c->cur != mSM_OVL_EDITENDCHK || ee == NULL) {
        S.ee_active = 0;
        return;
    }
    num = ee_answer_count(c);
    if (!S.ee_active) {
        S.ee_active = 1;
        S.ee_moving = ee->moving_in;
        S.ee_sel = ee->selected_answer;
        S.ee_done = 0;
        if (pca_verbosity() >= 1) {
            ee_text(c, out, sizeof(out));
        } else {
            snprintf(out, sizeof(out), "Is this OK?");
        }
        pca_say(out, PCA_F_INTERRUPT);
        ee_text(c, out, sizeof(out));
        pca_set_context_text(out);
        return;
    }
    if (!S.ee_done && mi->proc_status == mSM_OVL_PROC_MOVE && mi->next_proc_status == mSM_OVL_PROC_END) {
        S.ee_done = 1;
        ee_outcome(c, mi);
        return;
    }
    if (ee->moving_in && (!S.ee_moving || ee->selected_answer != S.ee_sel)) {
        int sel = clampi(ee->selected_answer, 0, num - 1);
        snprintf(out, sizeof(out), "%s, %d of %d", s_ee_answer[sel], sel + 1, num);
        if (!S.ee_moving && pca_verbosity() >= 1) {
            cat(out, sizeof(out), ". %s and %s choose, %s confirms.", bind_name(g_pc_keybindings.stick_up),
                bind_name(g_pc_keybindings.stick_down), bind_name(g_pc_keybindings.a));
        }
        pca_say(out, PCA_F_INTERRUPT);
        ee_text(c, out, sizeof(out));
        pca_set_context_text(out);
    }
    S.ee_moving = ee->moving_in;
    S.ee_sel = ee->selected_answer;
}

/* ------------------------------------------------------------------------- */
/* Letters (reading)                                                         */
/* ------------------------------------------------------------------------- */

static int bd_reading(const EdCtx* c) {
    int open = ctx_info(c, mSM_OVL_BOARD)->data0;
    return open == mSM_BD_OPEN_READ || open == mSM_BD_OPEN_READ_ISLAND;
}

static void update_board(const EdCtx* c) {
    char out[LONG_MAX_TEXT];

    if (c->ov->board_ovl == NULL || !ctx_has(c, mSM_OVL_BOARD)) {
        S.bd_in_stack = 0;
        S.bd_read_done = 0;
        return;
    }
    if (!S.bd_in_stack) {
        S.bd_in_stack = 1;
        S.bd_read_done = 0;
    }
    if (c->cur == mSM_OVL_BOARD && bd_reading(c) && !S.bd_read_done) {
        S.bd_read_done = 1;
        bd_letter_text(c, 0, pca_verbosity() >= 2, out, sizeof(out));
        if (pca_verbosity() >= 1) {
            cat(out, sizeof(out), " Press %s to close.", bind_name(g_pc_keybindings.a));
        }
        say_long(out, PCA_F_INTERRUPT);
        bd_letter_text(c, 0, 1, out, sizeof(out));
        pca_set_context_text(out);
        pca_log("BOARD read");
    }
}

/* ------------------------------------------------------------------------- */
/* F1 help (registered with core)                                            */
/* ------------------------------------------------------------------------- */

/* "W A S D" / "I J K L": four direction bindings in up, left, down, right order. */
static void keys4(char* out, int size, PCInputCode up, PCInputCode left, PCInputCode down, PCInputCode right) {
    snprintf(out, size, "%s %s %s %s", bind_name(up), bind_name(left), bind_name(down), bind_name(right));
}

/* What Enter does in typing mode. *ctrl_differs = 1 when Ctrl+Enter must be
 * used to finish instead (letters before the signature, multi-line text). */
static const char* help_enter(const EdView* v, int* ctrl_differs) {
    *ctrl_differs = 0;
    switch (v->type) {
        case mED_TYPE_BOARD:
            if (v->field == mBD_FIELD_HEADER) {
                *ctrl_differs = 1;
                return "Enter goes on to the body";
            }
            if (v->field == mBD_FIELD_BODY) {
                *ctrl_differs = 1;
                return "Enter starts a new line";
            }
            return "Enter finishes the letter";
        case mED_TYPE_PASSWORDMAKE:
            /* Ctrl+Enter is the same end command: it also moves on from the town name */
            return v->field == mPM_ENTRY_TOWN ? "Enter goes on to the player name" : "Enter finishes";
        case mED_TYPE_PASSWORDCHK:
            return "Enter checks the code";
        default:
            if (v->max_lines > 1) {
                *ctrl_differs = 1;
                return "Enter starts a new line";
            }
            return "Enter finishes";
    }
}

/* What the Start key (Enter) does on the on-screen keyboard. */
static const char* help_start(const EdView* v) {
    if (v->type == mED_TYPE_PASSWORDMAKE && v->field == mPM_ENTRY_TOWN) {
        return "goes on to the player name";
    }
    if (v->type == mED_TYPE_PASSWORDCHK) {
        return "checks the code";
    }
    return "finishes";
}

/* First part of the editor help: what is being written and its own keys. */
static void help_editor_context(const EdCtx* c, const EdView* v, int typing, char* out, int size) {
    const PCKeybindings* kb = &g_pc_keybindings;
    const char* rd = typing ? "Alt+C" : "C";
    int lt = ledit_type(c);
    char ud[64];
    char buf[160];

    if (typing) {
        snprintf(ud, sizeof(ud), "The up and down arrows");
    } else {
        snprintf(ud, sizeof(ud), "%s and %s", bind_name(kb->dpad_up), bind_name(kb->dpad_down));
    }
    switch (v->type) {
        case mED_TYPE_BOARD:
            bd_recipient(c, buf, sizeof(buf));
            cat(out, size, "Letter to %s, editing the %s. %s move between lines, and between the greeting, body and "
                "signature. ", buf[0] ? buf : "nobody yet",
                v->field == mBD_FIELD_HEADER ? "greeting" : v->field == mBD_FIELD_BODY ? "body" : "signature", ud);
            if (ctx_info(c, mSM_OVL_BOARD)->data0 != mSM_BD_OPEN_WRITE_ISLAND) {
                cat(out, size, "To change the addressee, move the text cursor onto the name in the greeting. ");
            }
            break;
        case mED_TYPE_LEDIT:
            if (lt == mLE_TYPE_RESET) {
                cat(out, size, "Mr. Resetti's phrase. Type it exactly, with the same capitals and spaces. %s reads "
                    "the phrase, %s twice spells it. ", rd, rd);
            } else if (lt == mLE_TYPE_REQUEST) {
                cat(out, size, "Song request. Type the exact title; %s lists the songs that match. ", rd);
            } else {
                ed_purpose(c, v, buf, sizeof(buf));
                cat(out, size, "%s ", buf);
            }
            break;
        case mED_TYPE_PASSWORDMAKE:
            if (typing) {
                cat(out, size, "Secret code receiver: town name, then player name. Enter or the down arrow goes on "
                    "to the player name, the up arrow goes back. ");
            } else {
                cat(out, size, "Secret code receiver: town name, then player name. %s or %s goes on to the player "
                    "name, %s goes back. ", bind_name(kb->start), bind_name(kb->dpad_down), bind_name(kb->dpad_up));
            }
            break;
        case mED_TYPE_PASSWORDCHK:
            cat(out, size, "Secret code: 2 lines of %d characters; typing past the end of line 1 goes on to line 2. "
                "%s switch lines. ", mPC_STR_SIZE, ud);
            break;
        default:
            ed_purpose(c, v, buf, sizeof(buf));
            cat(out, size, "%s ", buf);
            break;
    }
}

/* F1 tap 1 in the editor: context, then the keys of the current input mode
 * (`more` adds the pointer to F1 twice). */
static void help_editor_keys(const EdCtx* c, const EdView* v, int typing, int more, char* out, int size) {
    const PCKeybindings* kb = &g_pc_keybindings;
    char move[64];
    char caret[64];

    help_editor_context(c, v, typing, out, size);
#ifdef KEYBOARD_TYPING
    if (typing) {
        int ctrl_differs;
        const char* enter = help_enter(v, &ctrl_differs);
        cat(out, size, "Typing mode: type normally, Backspace deletes, the arrow keys move the text cursor. %s%s. "
            "Ctrl+X changes the accent of the letter before the cursor. Tab returns to the on-screen keyboard. ",
            enter, ctrl_differs ? ", Ctrl+Enter finishes" : "");
        if (more) {
            cat(out, size, "F1 twice for reading keys.");
        }
        return;
    }
#endif
    keys4(move, sizeof(move), kb->stick_up, kb->stick_left, kb->stick_down, kb->stick_right);
    keys4(caret, sizeof(caret), kb->dpad_up, kb->dpad_left, kb->dpad_down, kb->dpad_right);
    cat(out, size, "On-screen keyboard: %s move the key cursor, %s types, %s deletes, %s move the text cursor, %s adds "
        "a space, %s shift, %s next keyboard page, %s layout, %s changes the accent, %s %s. ", move,
        bind_name(kb->a), bind_name(kb->b), caret, bind_name(kb->r), bind_name(kb->l), bind_name(kb->y),
        bind_name(kb->z), bind_name(kb->x), bind_name(kb->start), help_start(v));
#ifdef KEYBOARD_TYPING
    cat(out, size, "Tab types with your keyboard instead. ");
#endif
    if (more) {
        cat(out, size, "F1 twice for reading keys.");
    }
}

/* F1 tap 2 in the editor: the access layer's reading keys. */
static void help_editor_reading(const EdCtx* c, const EdView* v, int typing, char* out, int size) {
    const char* rd = typing ? "Alt+C" : "C";
    int pw = v->type == mED_TYPE_PASSWORDCHK;

    if (ledit_type(c) == mLE_TYPE_RESET) {
        cat(out, size, "Reading keys: %s reads Mr. Resetti's phrase and your text, twice spells both", rd);
    } else {
        cat(out, size, "Reading keys: %s reads everything, twice %s", rd,
            pw ? "spells the current line" : v->max_lines <= 1 ? "spells the text" : "spells the word at the cursor");
    }
    cat(out, size, ", three times lists every key. Alt+G says where the cursor is. Ctrl+Up reads the %s. ",
        v->max_lines > 1 || pw ? "current line" : "text");
    if (typing && !pw) {
        cat(out, size, "Ctrl+Left and Ctrl+Right jump by word, Ctrl+Backspace deletes a word. ");
    } else if (!typing) {
        cat(out, size, "R repeats the last thing said.");
    }
}

static void help_editendchk(const EdCtx* c, char* out, int size) {
    mEE_Ovl_c* ee = c->ov->editEndChk_ovl;
    const PCKeybindings* kb = &g_pc_keybindings;
    const char* yes;

    if (!ee->moving_in) {
        snprintf(out, size, "Is this OK? %s shows the choices, %s goes back to editing.", bind_name(kb->a),
                 bind_name(kb->b));
        return;
    }
    switch (ee_owner(c)) {
        case mSM_OVL_BOARD:  yes = "finishes the letter"; break;
        case mSM_OVL_DIARY:  yes = "saves the entry"; break;
        case mSM_OVL_NOTICE: yes = "posts it"; break;
        case mSM_OVL_MSCORE: yes = "saves the tune"; break;
        case mSM_OVL_DESIGN: yes = "saves the pattern"; break;
        default:             yes = "saves"; break;
    }
    snprintf(out, size, "Is this OK? %s and %s choose, %s confirms, %s goes back to editing. Yes %s, Rewrite edits "
             "again%s. C reads the choices.", bind_name(kb->stick_up), bind_name(kb->stick_down), bind_name(kb->a),
             bind_name(kb->b), yes, ee_answer_count(c) > 2 ? ", Throw it out drops the changes" : "");
}

static void help_address(const EdCtx* c, char* out, int size) {
    mAD_Ovl_c* ad = c->ov->address_ovl;
    mBD_Ovl_c* bd = c->ov->board_ovl;
    const PCKeybindings* kb = &g_pc_keybindings;
    int first = bd != NULL && bd->first;

    if (ad->proc_idx == mAD_PROC_REFUSE) {
        snprintf(out, size, "Your address book is empty. %s closes it.", bind_name(kb->a));
    } else if (ad->proc_idx == mAD_PROC_START) {
        snprintf(out, size, "Choose an addressee. %s opens the address book, %s cancels the letter.",
                 bind_name(kb->a), bind_name(kb->b));
    } else {
        snprintf(out, size, "Address book: %s and %s choose a name, ", bind_name(kb->stick_up),
                 bind_name(kb->stick_down));
        if (ad->page_count > 1) {
            cat(out, size, "%s and %s turn the page, ", bind_name(kb->stick_left), bind_name(kb->stick_right));
        } else {
            cat(out, size, "there is only one page, ");
        }
        cat(out, size, "%s picks it, %s %s. C reads the selected name.", bind_name(kb->a), bind_name(kb->b),
            first ? "cancels the letter" : "goes back to the letter");
    }
}

/* Registered F1 provider: speaks only while one of this module's overlays has
 * focus (HBOARD and WARNING are left to menu2 / menu). */
static int editor_help(const PCAFrame* f, int tap) {
    EdCtx c;
    EdView v;
    char out[LONG_MAX_TEXT];

    if (f == NULL || f->paused || !ctx_build(f, &c) || !pca_editor_handles(c.cur)) {
        return 0;
    }
    out[0] = '\0';
    if (c.cur == mSM_OVL_EDITENDCHK) {
        if (c.ov->editEndChk_ovl == NULL) {
            return 0;
        }
        help_editendchk(&c, out, sizeof(out));
    } else if ((c.cur == mSM_OVL_ADDRESS || S.ad_focus) && c.ov->address_ovl != NULL &&
               ctx_has(&c, mSM_OVL_ADDRESS)) {
        help_address(&c, out, sizeof(out));
    } else if (c.cur == mSM_OVL_EDITOR && ed_view(&c, &v)) {
        /* same test core uses to route keys: only then do plain letters type
         * and the reading keys need Alt / Ctrl */
        int typing = g_pc_typing_mode && g_pc_editor_active;
        if (tap >= 2) {
            help_editor_reading(&c, &v, typing, out, sizeof(out));
        } else {
            help_editor_keys(&c, &v, typing, 1, out, sizeof(out));
        }
    } else if (c.cur == mSM_OVL_BOARD && c.ov->board_ovl != NULL && bd_reading(&c)) {
        snprintf(out, sizeof(out), "Reading a letter. C reads it again, %s closes it.",
                 bind_name(g_pc_keybindings.a));
    } else {
        return 0; /* LEDIT / password / letter overlays between editor sessions */
    }
    say_long(out, PCA_F_INTERRUPT | PCA_F_USER);
    pca_log("EDITOR help cur=%d tap=%d", c.cur, tap);
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Module entry points                                                       */
/* ------------------------------------------------------------------------- */

void pca_editor_init(void) {
    static int s_help_registered = 0;

    memset(&S, 0, sizeof(S));
    S.ad_spoken_page = -1;
    /* core keeps its provider list across a shutdown / re-init */
    if (!s_help_registered) {
        pca_register_help(editor_help);
        s_help_registered = 1;
    }
}

void pca_editor_update(const PCAFrame* f) {
    EdCtx c;
    int addr_focus;

    if (f->game_changed) {
        reset_state();
    }
    if (!ctx_build(f, &c)) {
        if (S.ed_active || S.ad_in_stack || S.bd_in_stack || S.ee_active) {
            reset_state();
        }
#ifdef KEYBOARD_TYPING
        /* safety net: the submenu closed without the editor's End proc running */
        if (g_pc_editor_open && f->game_class != PCA_GAME_NONE) {
            pc_typing_set_editor_state(PC_TYPING_EDITOR_CLOSED);
        }
#endif
        return;
    }
#ifdef KEYBOARD_TYPING
    if (g_pc_editor_open && (!ctx_has(&c, mSM_OVL_EDITOR) || c.ov->editor_ovl == NULL)) {
        pc_typing_set_editor_state(PC_TYPING_EDITOR_CLOSED);
    }
#endif

    update_board(&c);
    update_address(&c);
    addr_focus = S.ad_focus;
    update_editendchk(&c);
    update_editor(&c, addr_focus);
}

/* C / Alt+C: tap 1 reads everything, tap 2 spells, tap 3 lists the keys.
 * Returns 0 when there is nothing of ours to read (an overlay sliding in or
 * out with no editor on top), so core can re-read the last context text. */
static int read_context(const EdCtx* c, int tap) {
    char out[LONG_MAX_TEXT];
    EdView v;
    int editor_focus = ctx_has(c, mSM_OVL_EDITOR) && ed_view(c, &v);
    int addr_focus = S.ad_focus && c->ov->address_ovl != NULL;
    const int flags = PCA_F_INTERRUPT | PCA_F_USER | PCA_F_NO_HISTORY;

    out[0] = '\0';
    if (c->cur == mSM_OVL_EDITENDCHK && c->ov->editEndChk_ovl != NULL) {
        ee_text(c, out, sizeof(out));
    } else if (addr_focus) {
        mAD_Ovl_c* ad = c->ov->address_ovl;
        if (ad->proc_idx == mAD_PROC_REFUSE) {
            snprintf(out, sizeof(out), "Your address book is empty!");
        } else if (ad->proc_idx == mAD_PROC_START) {
            snprintf(out, sizeof(out), "Choose an addressee. Press %s to open the address book.",
                     bind_name(g_pc_keybindings.a));
        } else {
            /* same words as the announcement when the book opened */
            char buf[256];
            int pages = ad->page_count;
            ad_entry_text(ad, 1, buf, sizeof(buf));
            snprintf(out, sizeof(out), "%s %s. %d page%s.", S.ad_new_letter ? "Choose an addressee." :
                     "Choose a new addressee.", buf, pages, plural(pages));
            ad_hint(ad, out, sizeof(out));
        }
    } else if (editor_focus) {
        if (tap >= 3) {
            /* every key: the F1 texts, so both stay in step */
            int typing = g_pc_typing_mode && g_pc_editor_active;
            help_editor_keys(c, &v, typing, 0, out, sizeof(out));
            help_editor_reading(c, &v, typing, out, sizeof(out));
        } else if (tap == 2) {
            char sp[LONG_MAX_TEXT - 32]; /* leaves room for "Line N: " in out */
            int a;
            int b;
            if (v.type == mED_TYPE_PASSWORDCHK) {
                spell(sp, sizeof(sp), v.text, v.pw_line * mPC_STR_SIZE, v.pw_line * mPC_STR_SIZE + mPC_STR_SIZE);
                snprintf(out, sizeof(out), "Line %d: %s", v.pw_line + 1, sp);
            } else if (v.max_lines <= 1) {
                u8 phrase[mString_DEFAULT_STR_SIZE];
                if (ledit_reset_phrase(c, phrase, sizeof(phrase))) {
                    /* Mr. Resetti: the phrase to copy first, then what has been typed */
                    int n = (int)sizeof(phrase);
                    while (n > 0 && phrase[n - 1] == CHAR_SPACE) {
                        n--;
                    }
                    spell(sp, sizeof(sp), phrase, 0, n);
                    snprintf(out, sizeof(out), "Phrase: %s. ", sp);
                    spell(sp, sizeof(sp), v.text, 0, v.len);
                    cat(out, sizeof(out), "Typed: %s.", v.len > 0 ? sp : "nothing yet");
                } else {
                    spell(sp, sizeof(sp), v.text, 0, v.len);
                    snprintf(out, sizeof(out), "%s", v.len > 0 ? sp : "empty");
                }
            } else if (ed_word_at(&v, v.cursor, &a, &b)) {
                spell(sp, sizeof(sp), v.text, a, b);
                snprintf(out, sizeof(out), "%s", sp);
            } else {
                snprintf(out, sizeof(out), "No word at the cursor");
            }
        } else {
            ed_full_text(c, &v, out, sizeof(out));
        }
    } else if (c->ov->board_ovl != NULL && ctx_has(c, mSM_OVL_BOARD)) {
        bd_letter_text(c, !bd_reading(c), 1, out, sizeof(out));
    }
    if (!out[0]) {
        return 0;
    }
    say_long(out, flags);
    return 1;
}

int pca_editor_action(int action, const PCAFrame* f) {
    EdCtx c;
    EdView v;
    int editor_focus;

    if (!ctx_build(f, &c) || !pca_editor_handles(c.cur)) {
        return 0;
    }
    editor_focus = c.cur == mSM_OVL_EDITOR && !S.ad_focus && ed_view(&c, &v);

    switch (action) {
        case PCA_ACT_READ_CONTEXT:
            return read_context(&c, pca_tap_count());
        case PCA_ACT_COORDS:
            if (editor_focus) {
                char out[256];
                ed_caret_position(&c, &v, out, sizeof(out));
                pca_say(out, PCA_F_INTERRUPT | PCA_F_USER);
                return 1;
            }
            return 0;
        case PCA_ACT_CURSOR_GO:
            if (editor_focus) {
#ifdef KEYBOARD_TYPING
                if (g_pc_typing_mode && g_pc_editor_active) {
                    pc_typing_queue_push(PC_TYPING_CMD_FINISH);
                    return 1;
                }
#endif
                pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "Press %s to finish", bind_name(g_pc_keybindings.start));
                return 1;
            }
            return 0;
        case PCA_ACT_TRACK_GO:
            /* the tracker would say B closes the menu; here B deletes */
            if (editor_focus) {
                pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "Can't walk now: the text editor is open. %s finishes, F1 "
                         "lists its keys.", bind_name(g_pc_keybindings.start));
                return 1;
            }
            if (c.cur == mSM_OVL_EDITENDCHK) {
                pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "Can't walk now: answer Is this OK? first. %s confirms.",
                         bind_name(g_pc_keybindings.a));
                return 1;
            }
            return 0;
        case PCA_ACT_NAV_CANCEL:
            if (editor_focus) {
                pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "%s deletes. Press Tab to type with your keyboard.",
                         bind_name(g_pc_keybindings.b));
                return 1;
            }
            return 0;
        /* Ctrl+arrows / Ctrl+Backspace would move the world look cursor (nav) */
        case PCA_ACT_CURSOR_LEFT:
        case PCA_ACT_CURSOR_RIGHT:
        case PCA_ACT_CURSOR_RESET:
            if (editor_focus) {
                ed_word_command(&v, action, f->frame);
                return 1;
            }
            return 0;
        case PCA_ACT_CURSOR_UP:
        case PCA_ACT_CURSOR_DOWN:
            if (editor_focus) {
                char out[ED_TEXT_MAX * 2];
                if (v.max_lines > 1) {
                    char line[ED_TEXT_MAX]; /* one line; leaves room for "Line N: " in out */
                    int starts[ED_LINES_MAX];
                    int n = ed_lines(&c, &v, starts);
                    int l = 0;
                    while (l + 1 < n && starts[l + 1] <= v.cursor) {
                        l++;
                    }
                    ed_line_text(&c, &v, l, line, sizeof(line));
                    snprintf(out, sizeof(out), "Line %d: %s", l + 1, line[0] ? line : "blank");
                } else {
                    ed_field_text(&c, &v, out, sizeof(out));
                }
                pca_say(out, PCA_F_INTERRUPT | PCA_F_USER);
                return 1;
            }
            return 0;
        default:
            return 0;
    }
}
