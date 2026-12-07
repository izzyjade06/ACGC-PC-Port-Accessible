/* pc_access_dialog.c - Accessibility: message window (NPC dialogue) and the
 * choice menu.
 *
 * Model (research msg-text.md section 10): a message is split into segments
 * at "stop" control codes (LAST, CONTINUE, BUTTON, SET_SELECT_WINDOW, BUTTON2,
 * MSG_TIME_END, GIVE_OPEN, GIVE_CLOSE). Stop ordinals never change when the
 * typewriter expands string inserts in place, so a segment index is a stable
 * page id for one message load. Segment k is spoken once, as soon as it is the
 * segment being typed (or about to be typed while the window opens) and the
 * choice menu is hidden. It is never spoken while the window waits for A in
 * front of it, so the reader never runs ahead of the game.
 *
 * String inserts that the typewriter has not reached yet are expanded ahead of
 * time by copying only the 2-byte insert code into a scratch buffer and calling
 * the game's own mMsg_Copy* function on it (same articles, capitalisation and
 * names as the game prints). Those functions only read the window and save
 * data; nothing in the window or message buffer is written. Random-number
 * (and seconds) inserts cannot be known in advance, so such a segment waits
 * until the game has typed past the insert. Once a spoken segment has finished typing, it is
 * decoded again from the game's own expanded text and re-spoken if it differs
 * (late-set free strings, clock rollover).
 *
 * Optional hook: src/game/m_msg_main.c_inc mMsg_LoadMsgData calls
 * pca_dialog_on_load() so a reload of the same message number is detected.
 *
 * Speech-only adjustments (the game's text is never touched): GameCube button
 * names get the bound keyboard key after their first mention on a page ("A
 * Button (Space)", pca_text_button_keys), and player / town names made only of
 * symbols ("! !") are spelled out in pages and choices. A press that cannot
 * move the choice cursor past the first / last option plays the edge cue.
 */
#include "pc_access_internal.h"
#include "pc_settings.h"

#include <ctype.h>
#include <string.h>
#include <dolphin/pad.h>

#include "game.h"
#include "m_play.h"
#include "m_msg.h"
#include "m_choice.h"
#include "m_font.h"
#include "m_npc.h"
#include "m_item_name.h"
#include "m_string.h"
#include "m_string_data.h"
#include "m_common_data.h"

/* called from mMsg_LoadMsgData (src/game/m_msg_main.c_inc) */
void pca_dialog_on_load(int msg_no);

/* pc_access_text.c, not in pc_access_internal.h yet: spoken form of a
 * fixed-width save-data name (symbol-only names spelled), decoded text with
 * the bound key after each GameCube button name, and the key bound to one
 * button. */
void pca_text_game_name(char* out, int size, const u8* raw, int len);
void pca_text_button_keys(char* out, int size, const char* in);
void pca_text_pad_key(char* out, int size, u16 button);

#define DLG_MAX_SEGS 64
#define DLG_EXPAND_MAX 1600         /* expanded game bytes for one range */
#define DLG_SCRATCH 256             /* one expanded insert (mail is 132 bytes) */
#define DLG_APPEAR_DELAY 3          /* polls in APPEAR before the first page is spoken */
#define DLG_NAME_MAX 64
#define DLG_OPT_MAX 128            /* one choice option (a spelled name can be long) */
#define DLG_REPEAT_GUARD_MS 250     /* identical page reloaded this fast is not repeated */
#define DLG_EDGE_MIN_MS 120         /* shortest gap between two choice edge cues */
#define DLG_EDGE_REPEAT_MS 600      /* gap while a direction is held against the edge */
#define DLG_SUB_MAX (PLAYER_NUM + 2) /* symbol-only names: town, players, current player */
#define DLG_SUB_SPOKEN 160
#define DLG_MSG_MIKO_OTHER_SIDE 0x1916 /* Katrina's New Year table, "talk to me from the other side" */

typedef struct {
    int s, e;                       /* byte range [s, e) of the segment text */
    int stop;                       /* stop code ending it, -1 for a trailing segment */
} PCADlgSeg;

typedef struct {
    PCADlgSeg seg[DLG_MAX_SEGS];
    int count;
    int passed;                     /* stop codes fully passed by the typewriter */
    int at_terminal;                /* cursor sits on LAST / CONTINUE / MSG_TIME_END */
} PCADlgSegInfo;

typedef struct {
    int open;                       /* window open and loaded */
    int visible;                    /* open and shown (not WAIT / closing) */
    int main_index;                 /* last polled mMsg_INDEX_* */
    int appear_polls;               /* polls spent in APPEAR */
    /* current message load */
    int msg_no;
    int last_end;
    u32 load_serial_seen;
    int spoken_segs;                /* segments [0, spoken_segs) handled for this load */
    int deferred_seg;               /* segment waiting for a random number / seconds, -1 none */
    /* speaker */
    int conv_spoke;                 /* a page was spoken in this conversation */
    char speaker[DLG_NAME_MAX];     /* speaker name announced last */
    /* last spoken page, for verification and context */
    int page_seg;                   /* segment index of page_text, -1 none */
    int page_verified;
    int page_had_prefix;
    char page_text[PC_ACCESS_SPEECH_MAX];
    /* choice */
    int ch_main;
    int ch_sel;
    int ch_auto;                    /* choice_automove_type last poll */
    float ch_timer;                 /* choice_automove_timer last poll */
    char ch_sig[PC_ACCESS_SPEECH_MAX];
    int answer_idx;
    char answer[DLG_OPT_MAX];
    /* A / B pressed while the page was still typing (mMsg_INDEX_CURSOL):
     * the game ignores it (mMsg_Check_ScrollOrder runs in NORMAL only) */
    int early_press;
} PCADlgState;

static PCADlgState s;
static u32 s_page_serial = 0;       /* unique key per spoken page (dialog channel) */
static u32 s_choice_counter = 0;    /* unique key per choice-menu opening */
static u32 s_load_serial = 0;
static int s_last_loaded_msg = -1;
static int s_quiet = 0;             /* attract-mode demo: track but never speak */
static char s_last_text[PC_ACCESS_SPEECH_MAX];
static char s_recent_said[PC_ACCESS_SPEECH_MAX];
static Uint32 s_recent_ticks = 0;
/* Presses of A / B / D-pad (the buttons that advance or skip text, PC
 * enhancements included). A page the player advanced to may cut off speech;
 * a page that follows on its own (timer, force-next chain) waits instead, so
 * timed text is never lost. */
static u32 s_user_presses = 0;
static u32 s_presses_at_page = 0;
static Uint32 s_edge_ticks = 0;     /* last choice edge cue */
static int s_early_hint_given = 0;  /* the "Space works now" tick was explained (once per run) */

#define DLG_ADVANCE_BUTTONS                                                                              \
    (PAD_BUTTON_A | PAD_BUTTON_B | PAD_BUTTON_UP | PAD_BUTTON_DOWN | PAD_BUTTON_LEFT | PAD_BUTTON_RIGHT)

void pca_dialog_on_load(int msg_no) {
    s_load_serial++;
    s_last_loaded_msg = msg_no;
}

/* ------------------------------------------------------------------------- */
/* Small text helpers                                                        */
/* ------------------------------------------------------------------------- */

/* Newlines/tabs to spaces, collapse runs of spaces, trim both ends. */
static void normalize_spaces(char* str) {
    char* r = str;
    char* w = str;
    int prev_space = 1;

    while (*r) {
        char c = *r++;
        if (c == '\n' || c == '\r' || c == '\t') {
            c = ' ';
        }
        if (c == ' ') {
            if (!prev_space) {
                *w++ = ' ';
                prev_space = 1;
            }
        } else {
            *w++ = c;
            prev_space = 0;
        }
    }
    if (w > str && w[-1] == ' ') {
        w--;
    }
    *w = '\0';
}

/* "Yes." -> "Yes" (keeps "..." ellipses). */
static void strip_period(char* str) {
    int n = (int)strlen(str);
    if (n >= 2 && str[n - 1] == '.' && str[n - 2] != '.') {
        str[n - 1] = '\0';
    }
}

static int text_equal_ci(const char* a, const char* b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return 0;
        }
        a++;
        b++;
    }
    return *a == *b;
}

/* Appends `src` to out (size bytes) at *len with an optional separator. */
static void append_text(char* out, int size, int* len, const char* sep, const char* src) {
    const char* parts[2];
    int i;

    if (!src || !src[0] || *len >= size - 1) {
        return;
    }
    parts[0] = (*len > 0 && sep) ? sep : "";
    parts[1] = src;
    for (i = 0; i < 2; i++) {
        int n = (int)strlen(parts[i]);
        if (n > size - 1 - *len) {
            n = size - 1 - *len; /* clip; speech text is bounded */
        }
        memcpy(out + *len, parts[i], (size_t)n);
        *len += n;
    }
    out[*len] = '\0';
}

/* Copies src into out (size bytes), never ending on half a UTF-8 sequence. */
static void copy_clip(char* out, int size, const char* src) {
    int n = (int)strlen(src);

    if (n >= size) {
        n = size - 1;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) {
            n--;
        }
    }
    memmove(out, src, (size_t)n);
    out[n] = '\0';
}

/* Appends n bytes of src at *o (bounded; UTF-8 sequences are never split). */
static void put_bytes(char* out, int size, int* o, const char* src, int n) {
    if (n > size - 1 - *o) {
        n = size - 1 - *o;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) {
            n--;
        }
    }
    if (n > 0) {
        memcpy(out + *o, src, (size_t)n);
        *o += n;
    }
}

/* Length of s[0, len) without an incomplete UTF-8 sequence at its end. */
static int utf8_whole_len(const char* s, int len) {
    int i = len;
    int cont = 0;
    unsigned char lead;
    int need;

    while (i > 0 && cont < 3 && ((unsigned char)s[i - 1] & 0xC0) == 0x80) {
        i--;
        cont++;
    }
    if (i <= 0) {
        return len;
    }
    lead = (unsigned char)s[i - 1];
    need = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : lead >= 0xC0 ? 1 : 0;
    return need > cont ? i - 1 : len;
}

static int is_alnum_byte(char c) {
    unsigned char u = (unsigned char)c;
    return (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z');
}

/* ------------------------------------------------------------------------- */
/* Symbol-only names                                                         */
/* ------------------------------------------------------------------------- */

/* A town or player named only with punctuation ("! !") is silent in most
 * screen readers. Their plain form inside pages and choices is replaced by the
 * spelled form from the text module. Only save-data names are checked. */
typedef struct {
    char plain[DLG_NAME_MAX];       /* as decoded inside dialogue: "! !" */
    char spoken[DLG_SUB_SPOKEN];    /* "exclamation mark exclamation mark" */
    int plain_len;
    int run_len;                    /* one glyph repeated (".", "!!"): its byte length, else 0 */
} PCADlgNameSub;

/* Byte length of the glyph plain is made of when it is one glyph repeated
 * with no space (".", "!!", "——"), else 0. */
static int name_run_len(const char* plain, int len) {
    int g = 1;

    while (g < len && ((unsigned char)plain[g] & 0xC0) == 0x80) {
        g++;
    }
    if (len <= 0 || plain[0] == ' ' || len % g != 0) {
        return 0;
    }
    for (int i = g; i < len; i += g) {
        if (memcmp(plain + i, plain, (size_t)g) != 0) {
            return 0;
        }
    }
    return g;
}

static PCADlgNameSub s_subs[DLG_SUB_MAX];
static int s_sub_count = 0;
static u32 s_sub_frame = 0xFFFFFFFFu;

static void name_sub_add(const u8* raw, int len) {
    char plain[DLG_NAME_MAX];
    char spoken[DLG_SUB_SPOKEN];
    int n = len;
    int i;

    while (n > 0 && (raw[n - 1] == CHAR_SPACE || raw[n - 1] == 0x00)) {
        n--;
    }
    if (n <= 0 || s_sub_count >= DLG_SUB_MAX) {
        return;
    }
    pca_text_from_game(plain, sizeof(plain), raw, n, PCA_TXT_TRIM | PCA_TXT_SKIP_CODES | PCA_TXT_NEWLINE_SP);
    normalize_spaces(plain);
    pca_text_game_name(spoken, sizeof(spoken), raw, len);
    if (!plain[0] || !spoken[0] || strcmp(plain, spoken) == 0) {
        return; /* blank, garbage, or a normal name spoken as is */
    }
    for (i = 0; i < s_sub_count; i++) {
        if (strcmp(s_subs[i].plain, plain) == 0) {
            return;
        }
    }
    /* longest first, so "! ! !" is replaced before "! !" */
    for (i = s_sub_count; i > 0 && s_subs[i - 1].plain_len < (int)strlen(plain); i--) {
        s_subs[i] = s_subs[i - 1];
    }
    snprintf(s_subs[i].plain, sizeof(s_subs[i].plain), "%s", plain);
    snprintf(s_subs[i].spoken, sizeof(s_subs[i].spoken), "%s", spoken);
    s_subs[i].plain_len = (int)strlen(s_subs[i].plain);
    s_subs[i].run_len = name_run_len(s_subs[i].plain, s_subs[i].plain_len);
    s_sub_count++;
}

/* Rebuilt at most once per frame (names change only in the editor). */
static void name_subs_refresh(void) {
    Private_c* priv;
    int i;

    if (s_sub_frame == g_pca.frame) {
        return;
    }
    s_sub_frame = g_pca.frame;
    s_sub_count = 0;
    name_sub_add(Save_Get(land_info).name, LAND_NAME_SIZE);
    for (i = 0; i < PLAYER_NUM; i++) {
        name_sub_add(Save_Get(private_data[i]).player_ID.player_name, PLAYER_NAME_LEN);
    }
    priv = Common_Get(now_private);
    if (priv != NULL) {
        name_sub_add(priv->player_ID.player_name, PLAYER_NAME_LEN);
    }
}

/* A name may start a match only at the start, after a space or an opening
 * quote / bracket, so "Wow!!" or "feelin'!" never lose a "!" to a player
 * named "!". */
static int sub_start_ok(const char* text, int i) {
    unsigned char p;

    if (i == 0) {
        return 1;
    }
    p = (unsigned char)text[i - 1];
    return p == ' ' || p == '"' || p == '(' || p >= 0x80;
}

/* Whether the name sb stands at text[i]: it starts as above, never runs into
 * a letter or digit, and a name of one repeated glyph is never cut from a
 * longer run: for a player named "." the "..." of "...Oh!" stays an ellipsis.
 * Only one more of the glyph may follow it, as sentence punctuation, and then
 * the text must end or break ("Welcome home, !!" for a player named "!"). */
static int sub_match_at(const char* text, int i, const PCADlgNameSub* sb) {
    const char* after = text + i + sb->plain_len;

    if (strncmp(text + i, sb->plain, (size_t)sb->plain_len) != 0 || !sub_start_ok(text, i) ||
        is_alnum_byte(*after)) {
        return 0;
    }
    if (sb->run_len > 0) {
        if (i >= sb->run_len && memcmp(text + i - sb->run_len, sb->plain, (size_t)sb->run_len) == 0) {
            return 0; /* the run started earlier */
        }
        /* strncmp matching means after[0, run_len) holds no terminator, so
         * next stays inside the string */
        if (strncmp(after, sb->plain, (size_t)sb->run_len) == 0) {
            const char* next = after + sb->run_len;
            unsigned char c = (unsigned char)*next;

            return c == '\0' || c == ' ' || c == '"' || c == ')' ||
                   (c >= 0x80 && strncmp(next, sb->plain, (size_t)sb->run_len) != 0);
        }
    }
    return 1;
}

/* Replaces symbol-only names in decoded text (in place, bounded by size). */
static void apply_name_subs(char* text, int size) {
    char buf[PC_ACCESS_SPEECH_MAX];
    int k;

    name_subs_refresh();
    for (k = 0; k < s_sub_count; k++) {
        const PCADlgNameSub* sb = &s_subs[k];
        const char* r = text;
        int o = 0;
        int changed = 0;

        if (strstr(text, sb->plain) == NULL) {
            continue;
        }
        while (*r && o < (int)sizeof(buf) - 1) {
            if (sub_match_at(text, (int)(r - text), sb)) {
                put_bytes(buf, sizeof(buf), &o, sb->spoken, (int)strlen(sb->spoken));
                r += sb->plain_len;
                changed = 1;
            } else {
                buf[o++] = *r++;
            }
        }
        if (changed) {
            if (*r) {
                o = utf8_whole_len(buf, o); /* clipped */
            }
            buf[o] = '\0';
            copy_clip(text, size, buf);
        }
    }
}

/* Game-charset bytes (no control codes) -> normalized UTF-8, symbol-only
 * names spelled. */
static void decode_game(const u8* g, int n, char* out, int size) {
    out[0] = '\0';
    if (n > 0) {
        pca_text_from_game(out, size, g, n, PCA_TXT_TRIM | PCA_TXT_SKIP_CODES | PCA_TXT_NEWLINE_SP);
    }
    normalize_spaces(out);
    if (out[0]) {
        apply_name_subs(out, size);
    }
}

/* ------------------------------------------------------------------------- */
/* Segments                                                                  */
/* ------------------------------------------------------------------------- */

static int is_stop_code(int code) {
    switch (code) {
        case mFont_CONT_CODE_LAST:
        case mFont_CONT_CODE_CONTINUE:
        case mFont_CONT_CODE_BUTTON:
        case mFont_CONT_CODE_SET_SELECT_WINDOW:
        case mFont_CONT_CODE_BUTTON2:
        case mFont_CONT_CODE_MSG_TIME_END:
        case mFont_CONT_CODE_GIVE_OPEN:
        case mFont_CONT_CODE_GIVE_CLOSE:
            return 1;
        default:
            return 0;
    }
}

static int is_terminal_code(int code) {
    return code == mFont_CONT_CODE_LAST || code == mFont_CONT_CODE_CONTINUE || code == mFont_CONT_CODE_MSG_TIME_END;
}

/* Valid length of the live message buffer (bounded so code sizes never read
 * past the 1600-byte buffer). */
static int msg_buf_len(const mMsg_Window_c* w) {
    int len = w->msg_data ? w->msg_data->msg_len : 0;
    if (len < 0) {
        len = 0;
    }
    if (len > mMsg_MSG_BUF_SIZE - 16) {
        len = mMsg_MSG_BUF_SIZE - 16;
    }
    return len;
}

static void scan_segments(const mMsg_Window_c* w, PCADlgSegInfo* si) {
    const u8* b = w->msg_data->text_buf.data;
    int len = msg_buf_len(w);
    int end_idx = w->end_text_cursor_idx;
    int i = 0;
    int start = 0;

    si->count = 0;
    si->passed = 0;
    si->at_terminal = 0;

    while (i < len) {
        int sz = mFont_CodeSize_get((u8*)b + i);
        if (sz < 1) {
            sz = 1;
        }
        if (b[i] == CHAR_CONTROL_CODE && i + 1 < len && is_stop_code(b[i + 1])) {
            if (si->count < DLG_MAX_SEGS) {
                si->seg[si->count].s = start;
                si->seg[si->count].e = i;
                si->seg[si->count].stop = b[i + 1];
                si->count++;
            }
            if (i + sz <= end_idx) {
                si->passed++;
            }
            start = i + sz;
        }
        i += sz;
    }
    if (start < len && si->count < DLG_MAX_SEGS) {
        si->seg[si->count].s = start;
        si->seg[si->count].e = len;
        si->seg[si->count].stop = -1;
        si->count++;
    }
    if (end_idx >= 0 && end_idx + 1 < len && b[end_idx] == CHAR_CONTROL_CODE && is_terminal_code(b[end_idx + 1])) {
        si->at_terminal = 1;
    }
}

/* Highest segment index that may be read now (-1 = none). Never past a
 * wait-for-A the player has not answered yet. for_speech=0 gives the page the
 * window currently shows, for re-reading. */
static int readable_limit(const mMsg_Window_c* w, const PCADlgSegInfo* si, int for_speech) {
    int shown = si->at_terminal ? si->passed : si->passed - 1;
    int limit;

    if (w->choice_window.main_index != mChoice_MAIN_HIDE) {
        limit = si->passed - 1; /* question; post-SELWIN text waits for the answer */
    } else {
        switch (w->main_index) {
            case mMsg_INDEX_CURSOL:
                limit = si->passed;
                break;
            case mMsg_INDEX_APPEAR:
                limit = (!for_speech || s.appear_polls >= DLG_APPEAR_DELAY) ? si->passed : -1;
                break;
            case mMsg_INDEX_NORMAL:
            case mMsg_INDEX_APPEAR_WAIT: /* may return to NORMAL: be conservative */
                limit = shown;
                break;
            default: /* WAIT, DISAPPEAR_WAIT, DISAPPEAR: hidden or closing */
                limit = for_speech ? -1 : shown;
                break;
        }
    }
    if (limit >= si->count) {
        limit = si->count - 1;
    }
    return limit;
}

/* ------------------------------------------------------------------------- */
/* Insert expansion (game's own copy functions on a scratch buffer)          */
/* ------------------------------------------------------------------------- */

/* Expands one string insert into tmp (>= DLG_SCRATCH bytes). Returns its
 * length, or -1 when the value cannot be known before the game types it. */
static int expand_insert(mMsg_Window_c* w, int code, u8* tmp, int* cap, int* cut, int* am) {
    int c = *cap ? 1 : 0;
    int art = *cut ? mIN_ARTICLE_NONE : mIN_ARTICLE_NUM; /* NUM = use the stored article */
    int n = 0;

    tmp[0] = CHAR_CONTROL_CODE;
    tmp[1] = (u8)code;

    switch (code) {
        case mFont_CONT_CODE_PUT_STRING_PLAYER_NAME:
            if (Common_Get(now_private) != NULL) {
                n = mMsg_CopyPlayerName(tmp, 0, 2, c);
            }
            *cap = 0;
            break;
        case mFont_CONT_CODE_PUT_STRING_TALK_NAME:
            n = mMsg_CopyTalkName(w->client_actor_p, tmp, 0, 2, c);
            *cap = 0;
            break;
        case mFont_CONT_CODE_PUT_STRING_TAIL:
            n = mMsg_CopyTail(w->client_actor_p, tmp, 0, 2, c);
            *cap = 0;
            break;
        case mFont_CONT_CODE_PUT_STRING_YEAR:
            n = mMsg_CopyYear(tmp, 0, 2);
            break;
        case mFont_CONT_CODE_PUT_STRING_MONTH:
            n = mMsg_CopyMonth(tmp, 0, 2);
            break;
        case mFont_CONT_CODE_PUT_STRING_WEEK:
            n = mMsg_CopyWeek(tmp, 0, 2);
            break;
        case mFont_CONT_CODE_PUT_STRING_DAY:
            n = mMsg_CopyDay(tmp, 0, 2);
            break;
        case mFont_CONT_CODE_PUT_STRING_HOUR:
            /* the cursor handler sets USE_AM from the RTC hour; mirror it locally */
            *am = Common_Get(time.rtc_time.hour) < 12;
            n = mMsg_CopyHour(tmp, 0, 2);
            break;
        case mFont_CONT_CODE_PUT_STRING_MIN:
            n = mMsg_CopyMin(tmp, 0, 2);
            break;
        case mFont_CONT_CODE_PUT_STRING_SEC:
            /* seconds change before the typewriter gets there: a lookahead
             * value would almost always be corrected (page heard twice) */
            return -1;
        case mFont_CONT_CODE_PUT_STRING_DETERMINATION: {
            int dl = w->choice_window.data.determination_len;
            if (dl > 0 && dl <= mChoice_CHOICE_STRING_LEN) {
                n = mMsg_CopyDetermination(w, tmp, 0, 2);
            }
            break;
        }
        case mFont_CONT_CODE_PUT_STRING_COUNTRY_NAME:
            n = mMsg_CopyCountryName(tmp, 0, 2, c);
            *cap = 0;
            break;
        case mFont_CONT_CODE_PUT_STRING_ISLAND_NAME:
            n = mMsg_CopyIslandName(tmp, 0, 2, c);
            *cap = 0; /* BUGFIXES build clears it too */
            break;
        case mFont_CONT_CODE_PUT_STRING_MAIL:
            n = mMsg_CopyMail(w, mMsg_MAIL_STR0, tmp, 0, 2, c);
            *cap = 0;
            break;
        case mFont_CONT_CODE_PUT_STRING_AM_PM: {
            u8 str[15];
            memset(str, CHAR_SPACE, sizeof(str)); /* the loader leaves dst untouched on a bad entry */
            mString_Load_StringFromRom(str, sizeof(str), *am ? mString_AM : mString_PM);
            n = mMsg_Get_Length_String(str, sizeof(str));
            if (n > 0) {
                memcpy(tmp, str, n);
            }
            break;
        }
        case mFont_CONT_CODE_PUT_STRING_RANDOM_NUMBER_2:
            return -1; /* get_random_timer (RNG): only the game's own expansion is right */
        default:
            if (code >= mFont_CONT_CODE_PUT_STRING_FREE0 && code <= mFont_CONT_CODE_PUT_STRING_FREE9) {
                n = mMsg_CopyFree(w, code - mFont_CONT_CODE_PUT_STRING_FREE0, tmp, 0, 2, art, c);
                *cut = 0;
                *cap = 0;
            } else if (code >= mFont_CONT_CODE_PUT_STRING_FREE10 && code <= mFont_CONT_CODE_PUT_STRING_FREE19) {
                n = mMsg_CopyFree(w, 10 + code - mFont_CONT_CODE_PUT_STRING_FREE10, tmp, 0, 2, art, c);
                *cut = 0;
                *cap = 0;
            } else if (code >= mFont_CONT_CODE_PUT_STRING_ITEM0 && code <= mFont_CONT_CODE_PUT_STRING_ITEM4) {
                n = mMsg_CopyItem(w, code - mFont_CONT_CODE_PUT_STRING_ITEM0, tmp, 0, 2, art, c);
                *cut = 0;
                *cap = 0;
            }
            break;
    }
    if (n < 0) {
        n = 0;
    }
    if (n > DLG_SCRATCH) {
        n = DLG_SCRATCH;
    }
    return n;
}

/* Expands the live buffer range [s, e) into plain game text: control codes
 * dropped, inserts expanded. Returns bytes written or -1 (see expand_insert).
 *
 * Bytes before the typewriter head (end_text_cursor_idx) were already processed
 * by the game: their inserts are expanded in place, but the CAPITAL_LETTER /
 * CUT_ARTICLE codes stay in the buffer. Those codes are ignored there (they
 * were consumed by the insert that followed them); at the head the pending
 * flags are taken from the window, as the typewriter will use them. */
static int expand_range(mMsg_Window_c* w, int start, int end, u8* out, int out_size) {
    const u8* b = w->msg_data->text_buf.data;
    int len = msg_buf_len(w);
    int head = w->end_text_cursor_idx;
    int pend_cap = (w->status_flags & mMsg_STATUS_FLAG_CAPITALIZE) != 0;
    int pend_cut = (w->status_flags & mMsg_STATUS_FLAG_CUT_ARTICLE) != 0;
    int am = (w->status_flags & mMsg_STATUS_FLAG_USE_AM) != 0;
    int cap = 0, cut = 0, at_head = 0;
    u8 tmp[DLG_SCRATCH + 16];
    int o = 0;
    int i = start;

    if (end > len) {
        end = len;
    }
    while (i < end && o < out_size) {
        u8 c = b[i];
        int sz = mFont_CodeSize_get((u8*)b + i);
        if (sz < 1) {
            sz = 1;
        }
        if (!at_head && i >= head) {
            at_head = 1;
            cap = pend_cap;
            cut = pend_cut;
        }
        if (c == CHAR_CONTROL_CODE) {
            int code = b[i + 1];
            if (code == mFont_CONT_CODE_CAPITAL_LETTER) {
                cap = at_head;
            } else if (code == mFont_CONT_CODE_CUT_ARTICLE) {
                cut = at_head;
            } else if (code == mFont_CONT_CODE_SPACE || code == mFont_CONT_CODE_CLEAR) {
                out[o++] = CHAR_SPACE;
            } else if (code < mFont_CONT_CODE_NUM && mFont_cont_attr_get(code) == mFont_CONT_ATTRIBUTE_STRING) {
                int n = expand_insert(w, code, tmp, &cap, &cut, &am);
                if (n < 0) {
                    return -1;
                }
                if (n > out_size - o) {
                    n = out_size - o;
                }
                memcpy(out + o, tmp, n);
                o += n;
            }
            /* every other code is silent */
        } else if (c != CHAR_MESSAGE_TAG) {
            out[o++] = c;
        }
        i += sz;
    }
    return o;
}

/* Decoded text of segment k. Returns its length, or -1 while it must wait. */
static int segment_text(mMsg_Window_c* w, const PCADlgSegInfo* si, int k, char* out, int size) {
    static u8 g[DLG_EXPAND_MAX];
    int n;
    const PCADlgSeg* sg;

    out[0] = '\0';
    if (k < 0 || k >= si->count) {
        return 0;
    }
    sg = &si->seg[k];
    n = expand_range(w, sg->s, sg->e, g, sizeof(g));
    if (n < 0) {
        return -1;
    }
    decode_game(g, n, out, size);
    return (int)strlen(out);
}

/* Text of the page the window shows now (up to the readable segment), starting
 * after the last page clear. Falls back to the last spoken page. */
static void current_page_text(mMsg_Window_c* w, const PCADlgSegInfo* si, char* out, int size) {
    static u8 g[DLG_EXPAND_MAX];
    const u8* b = w->msg_data->text_buf.data;
    int len = msg_buf_len(w);
    int cur = readable_limit(w, si, 0);
    int start, end, i, n;

    out[0] = '\0';
    if (cur >= 0 && cur < si->count) {
        end = si->seg[cur].e;
        start = w->start_text_cursor_idx;
        if (start < 0) {
            start = 0;
        }
        /* a CLEAR not processed yet still starts a new page */
        for (i = start; i < end && i < len;) {
            int sz = mFont_CodeSize_get((u8*)b + i);
            if (sz < 1) {
                sz = 1;
            }
            if (b[i] == CHAR_CONTROL_CODE && b[i + 1] == mFont_CONT_CODE_CLEAR) {
                start = i + sz;
            }
            i += sz;
        }
        if (start < end) {
            n = expand_range(w, start, end, g, sizeof(g));
            if (n < 0 && w->end_text_cursor_idx > start) {
                /* a random number lies ahead: read what is typed so far */
                int head = w->end_text_cursor_idx < end ? w->end_text_cursor_idx : end;
                n = expand_range(w, start, head, g, sizeof(g));
            }
            if (n > 0) {
                decode_game(g, n, out, size);
            }
        }
    }
    if (!out[0]) {
        snprintf(out, size, "%s", s.page_text);
    }
}

/* ------------------------------------------------------------------------- */
/* Speaker and choices                                                       */
/* ------------------------------------------------------------------------- */

/* Nameplate text: exactly what the window draws (mNpc_GetNpcWorldName). */
static void speaker_name(const mMsg_Window_c* w, char* out, int size) {
    u8 raw[ANIMAL_NAME_LEN];
    int len;

    out[0] = '\0';
    if (!w->show_actor_name || w->client_actor_p == NULL) {
        return;
    }
    if (!w->draw_flag || w->main_index == mMsg_INDEX_WAIT || w->main_index == mMsg_INDEX_DISAPPEAR_WAIT) {
        /* hidden window: the game does not touch the speaker actor now (it may
         * already be gone), so reuse the name announced last */
        snprintf(out, size, "%s", s.speaker);
        return;
    }
    memset(raw, CHAR_SPACE, sizeof(raw));
    mNpc_GetNpcWorldName(raw, w->client_actor_p);
    len = ANIMAL_NAME_LEN;
    while (len > 0 && (raw[len - 1] == CHAR_SPACE || raw[len - 1] == 0x00)) {
        len--;
    }
    if (len <= 0) {
        return;
    }
    /* l_no_name_npc_name (untranslated JP "no name"): no prefix */
    if (len >= 3 && raw[0] == 0xD4 && raw[1] == 0x8E && raw[2] == 0xA6) {
        return;
    }
    pca_text_from_game(out, size, raw, len, PCA_TXT_TRIM | PCA_TXT_SKIP_CODES);
    normalize_spaces(out);
    /* the ghost's "??????" nameplate until he gives his name (only he has
     * one, mNpc_GetNpcWorldName): punctuation is often not spoken, and the
     * tracker calls him Ghost too */
    if (out[0] && strspn(out, "?") == strlen(out)) {
        snprintf(out, size, "Ghost");
    }
}

static int choice_count(const mChoice_c* ch) {
    int n = ch->data.choice_num;
    if (n < 0) {
        n = 0;
    }
    if (n > mChoice_CHOICE_NUM) {
        n = mChoice_CHOICE_NUM;
    }
    return n;
}

static void choice_option(const mChoice_c* ch, int i, char* out, int size) {
    int len;

    out[0] = '\0';
    if (i < 0 || i >= mChoice_CHOICE_NUM) {
        return;
    }
    len = ch->data.string_lens[i];
    if (len < 0) {
        len = 0;
    }
    if (len > mChoice_CHOICE_STRING_LEN) {
        len = mChoice_CHOICE_STRING_LEN;
    }
    if (len > 0) {
        pca_text_from_game(out, size, ch->data.strings[i], len, PCA_TXT_TRIM | PCA_TXT_SKIP_CODES | PCA_TXT_NEWLINE_SP);
    }
    normalize_spaces(out);
    strip_period(out);
    if (!out[0]) {
        snprintf(out, size, "Option %d", i + 1);
    } else {
        apply_name_subs(out, size); /* player select: "! !" */
    }
}

/* "Yes, No" */
static void choice_list(const mChoice_c* ch, char* out, int size) {
    char opt[DLG_OPT_MAX];
    int n = choice_count(ch);
    int len = 0;

    out[0] = '\0';
    for (int i = 0; i < n; i++) {
        choice_option(ch, i, opt, sizeof(opt));
        append_text(out, size, &len, ", ", opt);
    }
}

/* "No, 2 of 2" (position only at normal verbosity and up) */
static void choice_selected(const mChoice_c* ch, char* out, int size) {
    char opt[DLG_OPT_MAX];
    int n = choice_count(ch);
    int sel = ch->selected_choice_idx;

    out[0] = '\0';
    if (sel < 0 || sel >= n) {
        return;
    }
    choice_option(ch, sel, opt, sizeof(opt));
    if (pca_verbosity() >= 1) {
        snprintf(out, size, "%s, %d of %d", opt, sel + 1, n);
    } else {
        snprintf(out, size, "%s", opt);
    }
}

/* What a page leaves to sight, said after it. Katrina answers only from
 * within 33.75 degrees of her facing, and she always turns back to face
 * south-east (ac_ev_miko_move.c_inc aEMK_actor_move, aEMK_talk_end_chk). */
static const char* page_hint(int msg_no) {
    if (msg_no == DLG_MSG_MIKO_OTHER_SIDE) {
        return "Stand south-east of Katrina, facing north-west, and talk again.";
    }
    return NULL;
}

/* Full description for C: speaker, page, options and selection. */
static void build_context(mMsg_Window_c* w, const PCADlgSegInfo* si, char* out, int size) {
    char page[PC_ACCESS_SPEECH_MAX];
    char name[DLG_NAME_MAX];
    char buf[PC_ACCESS_SPEECH_MAX];
    const mChoice_c* ch = &w->choice_window;
    int len = 0;

    out[0] = '\0';
    current_page_text(w, si, buf, sizeof(buf));
    pca_text_button_keys(page, sizeof(page), buf);
    speaker_name(w, name, sizeof(name));
    if (name[0] && page[0]) {
        len = snprintf(out, size, "%s: %s", name, page);
    } else {
        len = snprintf(out, size, "%s", page[0] ? page : name);
    }
    if (len < 0) {
        len = 0;
    }
    if (len > size - 1) {
        len = size - 1;
    }
    append_text(out, size, &len, " ", page_hint(w->msg_data ? w->msg_data->msg_no : -1));
    if ((ch->main_index == mChoice_MAIN_APPEAR || ch->main_index == mChoice_MAIN_NORMAL) && choice_count(ch) > 0) {
        char opts[PC_ACCESS_SPEECH_MAX - 16]; /* leaves room for "Choices: ." in buf */
        char sel[DLG_OPT_MAX + 16];

        choice_list(ch, opts, sizeof(opts));
        snprintf(buf, sizeof(buf), "Choices: %s.", opts);
        append_text(out, size, &len, " ", buf);
        if (ch->main_index == mChoice_MAIN_NORMAL) {
            choice_selected(ch, sel, sizeof(sel));
            if (sel[0]) {
                snprintf(buf, sizeof(buf), "Selected: %s.", sel);
                append_text(out, size, &len, " ", buf);
            }
        }
        if (ch->no_b_flag) {
            char last[DLG_OPT_MAX];
            char bkey[48];
            pca_text_pad_key(bkey, sizeof(bkey), PAD_BUTTON_B);
            choice_option(ch, choice_count(ch) - 1, last, sizeof(last));
            snprintf(buf, sizeof(buf), "%s picks %s.", bkey[0] ? bkey : "B", last);
            append_text(out, size, &len, " ", buf);
        }
    }
}

static void refresh_context(mMsg_Window_c* w, const PCADlgSegInfo* si) {
    char ctx[PC_ACCESS_SPEECH_MAX];
    build_context(w, si, ctx, sizeof(ctx));
    if (ctx[0]) {
        pca_set_context_text(ctx);
    }
}

/* ------------------------------------------------------------------------- */
/* Speaking pages                                                            */
/* ------------------------------------------------------------------------- */

/* Interrupt per access_interrupt_dialog, but only for a page the player
 * advanced to (pressed A/B/D-pad since the last page, e.g. to start talking or
 * to skip). Timed pages and force-next chains queue so nothing is cut off. */
static int dialog_flags(void) {
    if (!g_pc_settings.access_interrupt_dialog || s_user_presses == s_presses_at_page) {
        return 0;
    }
    return PCA_F_INTERRUPT;
}

/* Speaks one page (one or more segments joined) with the speaker prefix on the
 * first page of a conversation and whenever the speaker changes. from_start:
 * the page begins at segment 0 of a (re)load (only then the reload guard
 * applies, so two identical pages in a row are both read). */
static void speak_page(mMsg_Window_c* w, const PCADlgSegInfo* si, const char* body, int respeak, int from_start) {
    char name[DLG_NAME_MAX];
    char full[PC_ACCESS_SPEECH_MAX];
    char spoken[PC_ACCESS_SPEECH_MAX];
    char key[48];
    int prefix;
    int flags;
    Uint32 now = SDL_GetTicks();

    speaker_name(w, name, sizeof(name));
    if (respeak) {
        prefix = s.page_had_prefix && name[0];
    } else {
        prefix = name[0] && (!s.conv_spoke || strcmp(name, s.speaker) != 0);
        s.page_had_prefix = prefix;
    }
    snprintf(s.speaker, sizeof(s.speaker), "%s", name);
    s.conv_spoke = 1;

    /* button names get their keyboard key in speech only; s_last_text and
     * the reload guard keep the page as the game shows it */
    pca_text_button_keys(spoken, sizeof(spoken), body);
    if (prefix) {
        int pl = snprintf(full, sizeof(full), "%s: ", name);
        if (pl < 0 || pl >= (int)sizeof(full)) {
            pl = 0;
        }
        copy_clip(full + pl, (int)sizeof(full) - pl, spoken);
    } else {
        copy_clip(full, sizeof(full), spoken);
    }
    {
        int fl = (int)strlen(full);
        append_text(full, sizeof(full), &fl, " ", page_hint(s.msg_no));
    }
    snprintf(s_last_text, sizeof(s_last_text), "%s", body);

    pca_log("DLG %s msg=%d seg=%d: %s", respeak ? "respeak" : "page", s.msg_no, s.page_seg, full);
    refresh_context(w, si);

    /* the same page reloaded within a few frames is not repeated (sliding
     * window, so an actor reloading a page every frame never respeaks it) */
    if (!respeak && from_start && strcmp(body, s_recent_said) == 0 && now - s_recent_ticks < DLG_REPEAT_GUARD_MS) {
        s_recent_ticks = now;
        return;
    }
    snprintf(s_recent_said, sizeof(s_recent_said), "%s", body);
    s_recent_ticks = now;
    if (s_quiet) {
        return;
    }
    flags = respeak ? (PCA_F_INTERRUPT | PCA_F_FORCE) : dialog_flags();
    s_presses_at_page = s_user_presses;
    snprintf(key, sizeof(key), "page:%u:%d", (unsigned)s_page_serial, s.page_seg);
    pca_say_checked(PCA_CH_DIALOG, full, key, flags);
}

/* Speaks every readable segment not spoken yet (normally exactly one). */
static void speak_pending(mMsg_Window_c* w, const PCADlgSegInfo* si) {
    char batch[PC_ACCESS_SPEECH_MAX];
    char txt[PC_ACCESS_SPEECH_MAX];
    int blen = 0;
    int limit = readable_limit(w, si, 1);
    int from_start = s.spoken_segs == 0;

    batch[0] = '\0';
    while (s.spoken_segs <= limit) {
        int k = s.spoken_segs;
        int n = segment_text(w, si, k, txt, sizeof(txt));
        if (n < 0) {
            if (s.deferred_seg != k) {
                s.deferred_seg = k;
                pca_log("DLG msg=%d seg=%d waits for a random number / seconds", s.msg_no, k);
            }
            break;
        }
        s.deferred_seg = -1;
        s.spoken_segs++;
        if (!txt[0]) {
            continue;
        }
        append_text(batch, sizeof(batch), &blen, " ", txt);
        snprintf(s.page_text, sizeof(s.page_text), "%s", txt);
        s.page_seg = k;
        s.page_verified = 0;
    }
    if (blen > 0) {
        s_page_serial++;
        speak_page(w, si, batch, 0, from_start);
    }
}

/* Once the last spoken segment has finished typing, compare it with the
 * game's own expansion and re-speak it if they differ. */
static void verify_page(mMsg_Window_c* w, const PCADlgSegInfo* si) {
    char live[PC_ACCESS_SPEECH_MAX];
    int k = s.page_seg;
    int complete;

    if (k < 0 || s.page_verified) {
        return;
    }
    if (w->main_index != mMsg_INDEX_CURSOL && w->main_index != mMsg_INDEX_NORMAL) {
        return; /* hidden or closing: check once it is shown again */
    }
    complete = k < si->passed || (k == si->passed && w->main_index == mMsg_INDEX_NORMAL && si->at_terminal);
    if (!complete) {
        return;
    }
    s.page_verified = 1;
    if (segment_text(w, si, k, live, sizeof(live)) <= 0) {
        return;
    }
    if (text_equal_ci(live, s.page_text)) {
        return;
    }
    pca_log("DLG msg=%d seg=%d changed after typing (was: %s)", s.msg_no, k, s.page_text);
    snprintf(s.page_text, sizeof(s.page_text), "%s", live);
    speak_page(w, si, live, 1, 0);
}

/* The game clamps the choice cursor at the first / last option without a
 * sound (m_choice_main_normal.c_inc). Its auto-move state shows a press, or a
 * held repeat, that tried to move it, so keyboard, gamepad and scripted input
 * all get the edge cue: a fresh press quickly, a held direction slowly. */
static void choice_edge_check(const mChoice_c* ch, int n) {
    int a = ch->choice_automove_type;
    int prev = s.ch_auto;
    int sel = ch->selected_choice_idx;
    int stepped = ch->choice_automove_timer < s.ch_timer; /* a repeat step reset the timer */
    int dir = 0;
    int fresh = 0;
    Uint32 now;
    Uint32 gap;

    if (prev == mChoice_AUTOMOVE_STOPPED && a == mChoice_AUTOMOVE_DECREMENT_WAIT) {
        dir = -1;
        fresh = 1;
    } else if (prev == mChoice_AUTOMOVE_STOPPED && a == mChoice_AUTOMOVE_INCREMENT_WAIT) {
        dir = 1;
        fresh = 1;
    } else if (a == mChoice_AUTOMOVE_DECREMENT &&
               (prev == mChoice_AUTOMOVE_DECREMENT_WAIT || (prev == mChoice_AUTOMOVE_DECREMENT && stepped))) {
        dir = -1;
    } else if (a == mChoice_AUTOMOVE_INCREMENT &&
               (prev == mChoice_AUTOMOVE_INCREMENT_WAIT || (prev == mChoice_AUTOMOVE_INCREMENT && stepped))) {
        dir = 1;
    }
    if (dir == 0 || (dir < 0 && sel != 0) || (dir > 0 && sel != n - 1)) {
        return;
    }
    now = SDL_GetTicks();
    gap = now - s_edge_ticks;
    if (gap < DLG_EDGE_MIN_MS || (!fresh && gap < DLG_EDGE_REPEAT_MS)) {
        return;
    }
    s_edge_ticks = now;
    pca_log("DLG choice edge %s", dir < 0 ? "top" : "bottom");
    if (!s_quiet) {
        pc_access_cue(PC_ACCESS_CUE_EDGE, 0.0f);
    }
}

/* Choice menu: options when it becomes interactive (queued), then each cursor
 * move (interrupting), an edge cue when the cursor cannot move; remembers the
 * confirmed answer. */
static void choice_update(mMsg_Window_c* w, const PCADlgSegInfo* si) {
    mChoice_c* ch = &w->choice_window;
    int m = ch->main_index;
    int n = choice_count(ch);
    char sig[PC_ACCESS_SPEECH_MAX];
    char sel[DLG_OPT_MAX + 16];
    char out[PC_ACCESS_SPEECH_MAX];

    if (m == mChoice_MAIN_NORMAL && n > 0) {
        choice_list(ch, sig, sizeof(sig));
        if (s.ch_main != mChoice_MAIN_NORMAL || strcmp(sig, s.ch_sig) != 0) {
            int len = 0;

            snprintf(s.ch_sig, sizeof(s.ch_sig), "%s", sig);
            s.ch_sel = ch->selected_choice_idx;
            out[0] = '\0';
            append_text(out, sizeof(out), &len, NULL, pca_verbosity() >= 2 ? "Choices:" : "");
            append_text(out, sizeof(out), &len, " ", sig);
            /* the first option is often the risky one (Save & Quit): say
             * which is selected unless terse */
            if (s.ch_sel > 0 || pca_verbosity() >= 1) {
                choice_selected(ch, sel, sizeof(sel));
                append_text(out, sizeof(out), &len, ". ", sel);
            }
            pca_log("DLG choice open n=%d sel=%d: %s", n, s.ch_sel, sig);
            refresh_context(w, si);
            s_choice_counter++;
            if (!s_quiet) {
                char key[32];
                snprintf(key, sizeof(key), "choice:%u", (unsigned)s_choice_counter);
                pca_say_checked(PCA_CH_DIALOG, out, key, 0); /* queued: let the question finish */
            }
        } else if (ch->selected_choice_idx != s.ch_sel) {
            s.ch_sel = ch->selected_choice_idx;
            choice_selected(ch, sel, sizeof(sel));
            refresh_context(w, si);
            if (sel[0] && !s_quiet) {
                pca_say(sel, PCA_F_INTERRUPT);
            }
        } else {
            choice_edge_check(ch, n);
        }
        s.ch_auto = ch->choice_automove_type;
        s.ch_timer = ch->choice_automove_timer;
    } else if (s.ch_main == mChoice_MAIN_NORMAL && m != mChoice_MAIN_NORMAL) {
        int pick = ch->data.selected_choice_idx;

        if (pick >= 0 && pick < n) {
            s.answer_idx = pick;
            choice_option(ch, pick, s.answer, sizeof(s.answer));
            pca_log("DLG choice picked %d: %s", pick, s.answer);
            /* full pockets, "Let it go": mech says "Released the <name>" */
        } else {
            pca_log("DLG choice closed without an answer");
        }
        s.ch_sig[0] = '\0';
    }
    s.ch_main = m;
}

/* ------------------------------------------------------------------------- */
/* State                                                                     */
/* ------------------------------------------------------------------------- */

static void reset_message(const mMsg_Window_c* w) {
    s.msg_no = w ? w->msg_data->msg_no : -1;
    s.last_end = w ? w->end_text_cursor_idx : 0;
    s.load_serial_seen = s_load_serial;
    s.spoken_segs = 0;
    s.deferred_seg = -1;
    s.page_seg = -1;
    s.page_verified = 1;
    s.page_text[0] = '\0';
}

static void reset_all(void) {
    memset(&s, 0, sizeof(s));
    s.main_index = mMsg_INDEX_HIDE;
    s.ch_main = mChoice_MAIN_HIDE;
    s.answer_idx = -1;
    reset_message(NULL);
    pca_channel_reset(PCA_CH_DIALOG);
}

static void close_conversation(const char* why) {
    if (s.open) {
        pca_log("DLG close (%s)", why);
    }
    reset_all();
}

void pca_dialog_init(void) {
    reset_all();
    s_last_text[0] = '\0';
    s_recent_said[0] = '\0';
    s_recent_ticks = 0;
}

void pca_dialog_update(const PCAFrame* f) {
    mMsg_Window_c* w;
    mMsg_Data_c* md;
    PCADlgSegInfo si;
    int mi;

    if (f->game_changed || f->game_class != PCA_GAME_PLAY || f->play == NULL) {
        if (s.open) {
            close_conversation(f->game_changed ? "scene change" : "left play");
        }
        if (f->game_class != PCA_GAME_PLAY || f->play == NULL) {
            return;
        }
    }
    if (f->paused) {
        return; /* world frozen; nothing can change */
    }
    /* counted even while no window is open: the A that starts a talk counts */
    if (pca_pad_user_pressed() & DLG_ADVANCE_BUTTONS) {
        s_user_presses++;
    }
    w = mMsg_Get_base_window_p();
    if (w == NULL) {
        return;
    }
    md = w->msg_data;
    s_quiet = f->title_demo;
    mi = w->main_index;

    if (mi == mMsg_INDEX_HIDE || !w->data_loaded || md == NULL || !md->data_loaded) {
        if (s.open) {
            close_conversation("closed");
        }
        return;
    }

    if (!s.open) {
        char name[DLG_NAME_MAX];

        reset_all();
        s.open = 1;
        reset_message(w);
        speaker_name(w, name, sizeof(name));
        pca_log("DLG open msg=%d state=%d speaker=%s", md->msg_no, mi, name[0] ? name : "(none)");
    } else if (md->msg_no != s.msg_no || w->end_text_cursor_idx < s.last_end || s.load_serial_seen != s_load_serial) {
        pca_log("DLG load msg=%d (was %d, hook msg %d)", md->msg_no, s.msg_no, s_last_loaded_msg);
        reset_message(w);
    }
    s.last_end = w->end_text_cursor_idx;

    if (mi == mMsg_INDEX_APPEAR) {
        s.appear_polls = (s.main_index == mMsg_INDEX_APPEAR) ? s.appear_polls + 1 : 1;
    } else {
        s.appear_polls = 0;
    }
    /* an advance press while the text is still being written does nothing:
     * tick once it has finished and the press would work (only after such
     * a press, so ordinary pages stay quiet) */
    if (s.main_index == mMsg_INDEX_CURSOL && mi == mMsg_INDEX_CURSOL && f->game != NULL &&
        (f->game->pads[0].on.button & (BUTTON_A | BUTTON_B)) && w->choice_window.main_index == mChoice_MAIN_HIDE) {
        s.early_press = 1;
    } else if (s.main_index == mMsg_INDEX_CURSOL && mi != mMsg_INDEX_CURSOL) {
        if (s.early_press && mi == mMsg_INDEX_NORMAL && !s_quiet) {
            pc_access_audio_tone(990.0f, 40, 0.25f, 0.0f);
            pca_log("DLG ready tick after an early press");
            if (!s_early_hint_given) {
                char akey[48], bkey[48];
                s_early_hint_given = 1;
                pca_text_pad_key(akey, sizeof(akey), PAD_BUTTON_A);
                pca_text_pad_key(bkey, sizeof(bkey), PAD_BUTTON_B);
                /* B latches fast text (m_msg_cursol.c_inc, PC_ENHANCEMENTS) */
                pca_sayf(0, "%s works now. It does nothing until the text has finished appearing; this tick marks "
                         "that moment. %s makes the text appear faster.", akey[0] ? akey : "A",
                         bkey[0] ? bkey : "B");
            }
        }
        s.early_press = 0;
    }
    s.main_index = mi;
    s.visible = mi == mMsg_INDEX_APPEAR || mi == mMsg_INDEX_NORMAL || mi == mMsg_INDEX_CURSOL ||
                mi == mMsg_INDEX_APPEAR_WAIT;

    scan_segments(w, &si);
    speak_pending(w, &si);
    verify_page(w, &si);
    choice_update(w, &si);
}

int pca_dialog_action(int action, const PCAFrame* f) {
    mMsg_Window_c* w;
    PCADlgSegInfo si;
    char ctx[PC_ACCESS_SPEECH_MAX];

    if (action != PCA_ACT_READ_CONTEXT) {
        return 0;
    }
    if (!s.open || f->game_class != PCA_GAME_PLAY || f->play == NULL || f->menu_open || f->paused) {
        return 0;
    }
    /* keys are handled between frames: make sure the snapshot's play scene is
     * still the running game (not torn down / being rebuilt, which would leave
     * the window pointing at freed actors) */
    if (gamePT == NULL || gamePT != f->game || gamePT->exec != play_main) {
        return 0;
    }
    w = mMsg_Get_base_window_p();
    if (w == NULL || w->msg_data == NULL || w->main_index == mMsg_INDEX_HIDE || !w->data_loaded ||
        !w->msg_data->data_loaded) {
        return 0;
    }
    /* hidden for a cutscene or overlay: let the other modules answer */
    if (w->main_index == mMsg_INDEX_WAIT || w->main_index == mMsg_INDEX_DISAPPEAR_WAIT) {
        return 0;
    }
    scan_segments(w, &si);
    build_context(w, &si, ctx, sizeof(ctx));
    if (!ctx[0]) {
        return 0;
    }
    pca_set_context_text(ctx);
    pca_say(ctx, PCA_F_INTERRUPT | PCA_F_USER | PCA_F_NO_HISTORY);
    return 1;
}

int pca_dialog_active(void) {
    return s.open && s.visible;
}

const char* pca_dialog_last_text(void) {
    return s_last_text;
}
