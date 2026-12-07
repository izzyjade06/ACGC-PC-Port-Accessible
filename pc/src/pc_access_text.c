/* pc_access_text.c - Game charset -> UTF-8, spoken character names, item /
 * NPC / player / town names and number, time and date formatting for the
 * accessibility layer.
 *
 * Game strings are fixed-length, padded with 0x20 (sometimes 0x00) and use
 * the game's own 8-bit charset. The table below follows the real US font
 * glyphs (checked against the GAFE01 font atlas), not the m_font.h names
 * where they disagree (0x18/0x8D are O/o with stroke, 0xA5/0xA6 are
 * swapped guillemets, 0x90 is a long dash, 0x5C is the anger mark).
 * In speech mode (PCA_TXT_NEWLINE_SP) pictographic glyphs become words
 * ("heart", "music note") because many voices drop emoji silently.
 * Player, town, NPC and design names made only of punctuation ("! !") are
 * spelled with character names, since voices skip such names entirely.
 * pca_text_button_keys adds the bound keyboard key after GameCube button
 * names in decoded text ("A Button (Space)"), for speech only.
 *
 * Everything here runs on the game thread only: the NPC name helpers use the
 * game's static ARAM/ROM scratch buffers.
 */
#include "pc_access_internal.h"
#include "pc_keybindings.h"

#include <dolphin/pad.h>

#include "m_common_data.h"
#include "m_font.h"
#include "m_item_name.h"
#include "m_name_table.h"
#include "m_room_type.h"
#include "m_npc.h"
#include "m_actor.h"
#include "m_private.h"
#include "m_needlework.h"
#include "m_field_info.h"
#include "m_house.h"

/* ------------------------------------------------------------------------- */
/* Charset                                                                   */
/* ------------------------------------------------------------------------- */

/* game byte -> UTF-8 ("" = blank glyph / never printed). 0x7F (escape) and
 * 0x80 (tag) are handled before lookup; 0xCD is the game newline. */
static const char* const s_char_utf8[256] = {
    /* 00 */ "\xC2\xA1", "\xC2\xBF", "\xC3\x84", "\xC3\x80", "\xC3\x81", "\xC3\x82", "\xC3\x83", "\xC3\x85",
             "\xC3\x87", "\xC3\x88", "\xC3\x89", "\xC3\x8A", "\xC3\x8B", "\xC3\x8C", "\xC3\x8D", "\xC3\x8E",
    /* 10 */ "\xC3\x8F", "\xC3\x90", "\xC3\x91", "\xC3\x92", "\xC3\x93", "\xC3\x94", "\xC3\x95", "\xC3\x96",
             "\xC3\x98", "\xC3\x99", "\xC3\x9A", "\xC3\x9B", "\xC3\x9C", "\xC3\x9F", "\xC3\x9E", "\xC3\xA0",
    /* 20 */ " ", "!", "\"", "\xC3\xA1", "\xC3\xA2", "%", "&", "'",
             "(", ")", "~", "\xE2\x99\xA5", ",", "-", ".", "\xE2\x99\xAA",
    /* 30 */ "0", "1", "2", "3", "4", "5", "6", "7",
             "8", "9", ":", "\xF0\x9F\x92\xA7", "<", "=", ">", "?",
    /* 40 */ "@", "A", "B", "C", "D", "E", "F", "G",
             "H", "I", "J", "K", "L", "M", "N", "O",
    /* 50 */ "P", "Q", "R", "S", "T", "U", "V", "W",
             "X", "Y", "Z", "\xC3\xA3", "\xF0\x9F\x92\xA2", "\xC3\xA4", "\xC3\xA5", "_",
    /* 60 */ "\xC3\xA7", "a", "b", "c", "d", "e", "f", "g",
             "h", "i", "j", "k", "l", "m", "n", "o",
    /* 70 */ "p", "q", "r", "s", "t", "u", "v", "w",
             "x", "y", "z", "\xC3\xA8", "\xC3\xA9", "\xC3\xAA", "\xC3\xAB", "",
    /* 80 */ "", "\xC3\xAC", "\xC3\xAD", "\xC3\xAE", "\xC3\xAF", "\xC2\xB7", "\xC3\xB0", "\xC3\xB1",
             "\xC3\xB2", "\xC3\xB3", "\xC3\xB4", "\xC3\xB5", "\xC3\xB6", "\xC3\xB8", "\xC3\xB9", "\xC3\xBA",
    /* 90 */ "\xE2\x80\x94", "\xC3\xBB", "\xC3\xBC", "\xC3\xBD", "\xC3\xBF", "\xC3\xBE", "\xC3\x9D", "\xC2\xA6",
             "\xC2\xA7", "\xC2\xAA", "\xC2\xBA", "\xE2\x80\x96", "\xC2\xB5", "\xC2\xB3", "\xC2\xB2", "\xC2\xB9",
    /* A0 */ "\xC2\xAF", "\xC2\xAC", "\xC3\x86", "\xC3\xA6", "\xE2\x80\x9E", "\xC2\xBB", "\xC2\xAB", "\xE2\x98\x80",
             "\xE2\x98\x81", "\xE2\x98\x82", "\xF0\x9F\x8C\x80", "\xE2\x98\x83", "", "", "/", "\xE2\x88\x9E",
    /* B0 */ "\xE2\x97\x8B", "\xE2\x9C\x95", "\xE2\x96\xA1", "\xE2\x96\xB3", "+", "\xE2\x9A\xA1", "\xE2\x99\x82",
             "\xE2\x99\x80", "\xE2\x9C\xBF", "\xE2\x98\x85", "\xF0\x9F\x92\x80", "\xF0\x9F\x98\xAE", "\xF0\x9F\x98\x84",
             "\xF0\x9F\x98\xA2", "\xF0\x9F\x98\xA0", "\xF0\x9F\x98\x83",
    /* C0 */ "\xC3\x97", "\xC3\xB7", "\xF0\x9F\x94\xA8", "\xF0\x9F\x8E\x80", "\xE2\x9C\x89", "\xF0\x9F\x92\xB0",
             "\xF0\x9F\x90\xBE", "\xF0\x9F\x90\xB6", "\xF0\x9F\x90\xB1", "\xF0\x9F\x90\xB0", "\xF0\x9F\x90\x99",
             "\xF0\x9F\x90\xAE", "\xF0\x9F\x90\xB7", "\n", "\xF0\x9F\x90\x9F", "\xF0\x9F\x90\x9E",
    /* D0 */ ";", "#", " ", " ", "\xF0\x9F\x94\x91", "\xE2\x80\x9C", "\xE2\x80\x9D", "\xE2\x80\x98",
             "\xE2\x80\x99", "\xC5\x92", "\xC5\x93", "\xE1\xB5\x89", "\xE1\xB5\x89\xCA\xB3", "\xCA\xB3\xE1\xB5\x89",
             "\\", "",
    /* E0 */ "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "",
    /* F0 */ "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "",
};

_Static_assert(sizeof(s_char_utf8) / sizeof(s_char_utf8[0]) == 256, "charset table must have 256 entries");

/* Words for the pictographic glyphs, used in speech mode (PCA_TXT_NEWLINE_SP):
 * SAPI and OneCore voices drop emoji and most dingbats without a sound, so
 * "dreams<heart>" would lose the heart. Punctuation-like glyphs keep their
 * UTF-8 form. */
static const char* const s_char_speech[256] = {
    [0x2B] = "heart",          [0x2F] = "music note",   [0x3B] = "sweat drop",  [0x5C] = "anger mark",
    [0xA7] = "sun",            [0xA8] = "cloud",        [0xA9] = "umbrella",    [0xAA] = "wind swirl",
    [0xAB] = "snowman",        [0xAF] = "infinity",     [0xB0] = "circle",      [0xB1] = "cross",
    [0xB2] = "square",         [0xB3] = "triangle",     [0xB5] = "lightning",   [0xB6] = "male sign",
    [0xB7] = "female sign",    [0xB8] = "flower",       [0xB9] = "star",        [0xBA] = "skull",
    [0xBB] = "surprised face", [0xBC] = "happy face",   [0xBD] = "sad face",    [0xBE] = "angry face",
    [0xBF] = "grinning face",  [0xC2] = "hammer",       [0xC3] = "ribbon",      [0xC4] = "letter",
    [0xC5] = "money bag",      [0xC6] = "paw print",    [0xC7] = "dog face",    [0xC8] = "cat face",
    [0xC9] = "rabbit face",    [0xCA] = "octopus",      [0xCB] = "cow face",    [0xCC] = "pig face",
    [0xCE] = "fish",           [0xCF] = "bug",          [0xD4] = "key",
};

const char* pca_text_char_utf8(u8 c) {
    if (c == CHAR_CONTROL_CODE || c == CHAR_MESSAGE_TAG) {
        return "";
    }
    return s_char_utf8[c];
}

/* Output buffer state for pca_text_from_game. */
typedef struct {
    char* buf;
    int size;
    int len;
    int trim;     /* drop leading whitespace */
    int collapse; /* merge runs of spaces (speech mode) */
    int full;     /* a glyph did not fit: stop */
} PCATextOut;

/* Appends one glyph, never splitting a UTF-8 sequence. */
static void tout_put(PCATextOut* t, const char* g) {
    int n;

    if (t->full || !g[0]) {
        return;
    }
    if (g[0] == ' ' || g[0] == '\n') {
        if (t->trim && t->len == 0) {
            return; /* leading whitespace */
        }
        if (t->collapse && g[0] == ' ' && t->len > 0 && t->buf[t->len - 1] == ' ') {
            return;
        }
    }
    n = (int)strlen(g);
    if (t->len + n >= t->size) {
        t->full = 1;
        return;
    }
    memcpy(t->buf + t->len, g, (size_t)n);
    t->len += n;
}

int pca_text_from_game(char* out, int out_size, const u8* src, int len, int flags) {
    PCATextOut t;
    int i = 0;
    int trim = (flags & PCA_TXT_TRIM) != 0;
    int speech = (flags & PCA_TXT_NEWLINE_SP) != 0;
    int pending_space = 0; /* a symbol word was just written */

    if (!out || out_size <= 0) {
        return 0;
    }
    out[0] = '\0';
    if (!src || len <= 0) {
        return 0;
    }
    /* Uninitialised / zeroed name buffers are padded with 0x00, which is the
     * glyph for an inverted exclamation mark; it never ends real text. */
    if (trim) {
        while (len > 0 && src[len - 1] == 0x00) {
            len--;
        }
    }

    t.buf = out;
    t.size = out_size;
    t.len = 0;
    t.trim = trim;
    t.collapse = speech;
    t.full = 0;

    while (i < len && !t.full) {
        u8 c = src[i];
        const char* g;
        const char* word = NULL;
        int step = 1;

        if (c == CHAR_CONTROL_CODE) {
            /* 0x7F <code> [args]: size from the game's own table */
            if (!(flags & PCA_TXT_SKIP_CODES) || i + 1 >= len) {
                break;
            }
            step = mFont_CodeSize_get((u8*)src + i);
            g = (src[i + 1] == mFont_CONT_CODE_SPACE) ? " " : "";
        } else if (c == CHAR_MESSAGE_TAG) {
            step = 2;
            g = "";
        } else if (c == CHAR_NEW_LINE) {
            g = speech ? " " : "\n";
        } else {
            g = s_char_utf8[c];
            if (speech && s_char_speech[c]) {
                word = s_char_speech[c];
            }
        }
        if (step < 1) {
            step = 1;
        }
        i += step;

        if (word) {
            tout_put(&t, " ");
            tout_put(&t, word);
            pending_space = 1;
            continue;
        }
        if (!g[0]) {
            continue;
        }
        if (pending_space) {
            pending_space = 0;
            if (g[0] != ' ' && g[0] != '\n' && !strchr(".,!?:)'\"", g[0])) {
                tout_put(&t, " ");
            }
        }
        tout_put(&t, g);
    }

    if (trim) {
        while (t.len > 0 && (out[t.len - 1] == ' ' || out[t.len - 1] == '\n')) {
            t.len--;
        }
    }
    out[t.len] = '\0';
    return t.len;
}

/* ------------------------------------------------------------------------- */
/* Spoken character names (spelling / character review)                     */
/* ------------------------------------------------------------------------- */

#define CHAR_NAME_LEN 32

static char s_char_names[256][CHAR_NAME_LEN];
static int s_char_names_ready = 0;

typedef struct {
    u8 code;
    const char* name;
} PCACharName;

/* Accented letters: base letter (case gives "capital") + accent word. */
typedef struct {
    u8 code;
    char base;
    const char* accent;
} PCAAccent;

static const PCAAccent s_accents[] = {
    { 0x02, 'A', "umlaut" },     { 0x03, 'A', "grave" },      { 0x04, 'A', "acute" },
    { 0x05, 'A', "circumflex" }, { 0x06, 'A', "tilde" },      { 0x07, 'A', "ring" },
    { 0x08, 'C', "cedilla" },    { 0x09, 'E', "grave" },      { 0x0A, 'E', "acute" },
    { 0x0B, 'E', "circumflex" }, { 0x0C, 'E', "umlaut" },     { 0x0D, 'I', "grave" },
    { 0x0E, 'I', "acute" },      { 0x0F, 'I', "circumflex" }, { 0x10, 'I', "umlaut" },
    { 0x12, 'N', "tilde" },      { 0x13, 'O', "grave" },      { 0x14, 'O', "acute" },
    { 0x15, 'O', "circumflex" }, { 0x16, 'O', "tilde" },      { 0x17, 'O', "umlaut" },
    { 0x18, 'O', "slash" },      { 0x19, 'U', "grave" },      { 0x1A, 'U', "acute" },
    { 0x1B, 'U', "circumflex" }, { 0x1C, 'U', "umlaut" },     { 0x1F, 'a', "grave" },
    { 0x23, 'a', "acute" },      { 0x24, 'a', "circumflex" }, { 0x5B, 'a', "tilde" },
    { 0x5D, 'a', "umlaut" },     { 0x5E, 'a', "ring" },       { 0x60, 'c', "cedilla" },
    { 0x7B, 'e', "grave" },      { 0x7C, 'e', "acute" },      { 0x7D, 'e', "circumflex" },
    { 0x7E, 'e', "umlaut" },     { 0x81, 'i', "grave" },      { 0x82, 'i', "acute" },
    { 0x83, 'i', "circumflex" }, { 0x84, 'i', "umlaut" },     { 0x87, 'n', "tilde" },
    { 0x88, 'o', "grave" },      { 0x89, 'o', "acute" },      { 0x8A, 'o', "circumflex" },
    { 0x8B, 'o', "tilde" },      { 0x8C, 'o', "umlaut" },     { 0x8D, 'o', "slash" },
    { 0x8E, 'u', "grave" },      { 0x8F, 'u', "acute" },      { 0x91, 'u', "circumflex" },
    { 0x92, 'u', "umlaut" },     { 0x93, 'y', "acute" },      { 0x94, 'y', "umlaut" },
    { 0x96, 'Y', "acute" },
};

static const PCACharName s_symbol_names[] = {
    { 0x00, "inverted exclamation mark" }, { 0x01, "inverted question mark" },
    { 0x11, "capital eth" },               { 0x1D, "sharp s" },
    { 0x1E, "capital thorn" },             { 0x20, "space" },
    { 0x21, "exclamation mark" },          { 0x22, "quote" },
    { 0x25, "percent" },                   { 0x26, "ampersand" },
    { 0x27, "apostrophe" },                { 0x28, "left paren" },
    { 0x29, "right paren" },               { 0x2A, "tilde" },
    { 0x2B, "heart" },                     { 0x2C, "comma" },
    { 0x2D, "dash" },                      { 0x2E, "period" },
    { 0x2F, "music note" },                { 0x3A, "colon" },
    { 0x3B, "sweat drop" },                { 0x3C, "less than" },
    { 0x3D, "equals" },                    { 0x3E, "greater than" },
    { 0x3F, "question mark" },             { 0x40, "at sign" },
    { 0x5C, "anger mark" },                { 0x5F, "underscore" },
    { 0x85, "middle dot" },                { 0x86, "eth" },
    { 0x90, "long dash" },                 { 0x95, "thorn" },
    { 0x97, "broken bar" },                { 0x98, "section sign" },
    { 0x99, "feminine ordinal" },          { 0x9A, "masculine ordinal" },
    { 0x9B, "double bar" },                { 0x9C, "micro sign" },
    { 0x9D, "superscript 3" },             { 0x9E, "superscript 2" },
    { 0x9F, "superscript 1" },             { 0xA0, "macron" },
    { 0xA1, "not sign" },                  { 0xA2, "capital A E" },
    { 0xA3, "a e" },                       { 0xA4, "low quote" },
    { 0xA5, "right angle quote" },         { 0xA6, "left angle quote" },
    { 0xA7, "sun" },                       { 0xA8, "cloud" },
    { 0xA9, "umbrella" },                  { 0xAA, "wind swirl" },
    { 0xAB, "snowman" },                   { 0xAC, "lines right" },
    { 0xAD, "lines left" },                { 0xAE, "slash" },
    { 0xAF, "infinity" },                  { 0xB0, "circle" },
    { 0xB1, "cross" },                     { 0xB2, "square" },
    { 0xB3, "triangle" },                  { 0xB4, "plus" },
    { 0xB5, "lightning" },                 { 0xB6, "male sign" },
    { 0xB7, "female sign" },               { 0xB8, "flower" },
    { 0xB9, "star" },                      { 0xBA, "skull" },
    { 0xBB, "surprised face" },            { 0xBC, "happy face" },
    { 0xBD, "sad face" },                  { 0xBE, "angry face" },
    { 0xBF, "grinning face" },             { 0xC0, "times" },
    { 0xC1, "divided by" },                { 0xC2, "hammer" },
    { 0xC3, "ribbon" },                    { 0xC4, "letter" },
    { 0xC5, "money bag" },                 { 0xC6, "paw print" },
    { 0xC7, "dog face" },                  { 0xC8, "cat face" },
    { 0xC9, "rabbit face" },               { 0xCA, "octopus" },
    { 0xCB, "cow face" },                  { 0xCC, "pig face" },
    { 0xCD, "new line" },                  { 0xCE, "fish" },
    { 0xCF, "bug" },                       { 0xD0, "semicolon" },
    { 0xD1, "number sign" },               { 0xD2, "short space" },
    { 0xD3, "wide space" },                { 0xD4, "key" },
    { 0xD5, "left quote" },                { 0xD6, "right quote" },
    { 0xD7, "left single quote" },         { 0xD8, "right single quote" },
    { 0xD9, "capital O E" },               { 0xDA, "o e" },
    { 0xDB, "superscript e" },             { 0xDC, "superscript e r" },
    { 0xDD, "superscript r e" },           { 0xDE, "backslash" },
};

static void build_char_names(void) {
    int i;

    memset(s_char_names, 0, sizeof(s_char_names));
    for (i = 0; i < 26; i++) {
        snprintf(s_char_names['a' + i], CHAR_NAME_LEN, "%c", 'a' + i);
        snprintf(s_char_names['A' + i], CHAR_NAME_LEN, "capital %c", 'A' + i);
    }
    for (i = 0; i < 10; i++) {
        snprintf(s_char_names['0' + i], CHAR_NAME_LEN, "%d", i);
    }
    for (i = 0; i < (int)(sizeof(s_accents) / sizeof(s_accents[0])); i++) {
        const PCAAccent* a = &s_accents[i];
        if (a->base >= 'A' && a->base <= 'Z') {
            snprintf(s_char_names[a->code], CHAR_NAME_LEN, "capital %c %s", a->base, a->accent);
        } else {
            snprintf(s_char_names[a->code], CHAR_NAME_LEN, "%c %s", a->base, a->accent);
        }
    }
    for (i = 0; i < (int)(sizeof(s_symbol_names) / sizeof(s_symbol_names[0])); i++) {
        snprintf(s_char_names[s_symbol_names[i].code], CHAR_NAME_LEN, "%s", s_symbol_names[i].name);
    }
    /* 0x7F escape, 0x80 tag and the blank 0xDF..0xFF glyphs stay "" */
    s_char_names_ready = 1;
}

const char* pca_text_char_name(u8 c) {
    if (!s_char_names_ready) {
        build_char_names();
    }
    return s_char_names[c];
}

/* ------------------------------------------------------------------------- */
/* Name helpers                                                              */
/* ------------------------------------------------------------------------- */

/* Copies s into out; when it has to truncate it never leaves half of a UTF-8
 * sequence at the end (a broken sequence can make the speech backend drop or
 * garble the whole string). */
static void out_str(char* out, int size, const char* s) {
    int n;

    if (!out || size <= 0) {
        return;
    }
    if (!s) {
        s = "";
    }
    n = (int)strlen(s);
    if (n >= size) {
        n = size - 1;
        while (n > 0 && ((u8)s[n] & 0xC0) == 0x80) {
            n--; /* s[n] continues a sequence: cut before its lead byte */
        }
    }
    memcpy(out, s, (size_t)n);
    out[n] = '\0';
}

/* Length of a fixed-width game name with trailing 0x20 / 0x00 padding removed. */
static int name_len(const u8* s, int len) {
    while (len > 0 && (s[len - 1] == CHAR_SPACE || s[len - 1] == 0x00)) {
        len--;
    }
    return len;
}

/* The untranslated JP "no name" placeholder (l_no_name_npc_name in m_npc.c),
 * or bytes that have no glyph in the US font: not a real name. */
static int name_is_garbage(const u8* s, int len) {
    static const u8 no_name[6] = { 0xD4, 0x8E, 0xA6, 0x90, 0x85, 0x42 };
    int i;

    if (len >= 6 && memcmp(s, no_name, sizeof(no_name)) == 0) {
        return 1;
    }
    for (i = 0; i < len; i++) {
        if (s[i] >= 0xD5 || s[i] == CHAR_CONTROL_CODE || s[i] == CHAR_MESSAGE_TAG) {
            return 1;
        }
    }
    return 0;
}

/* Blank glyphs: space, short / wide space, newline. */
static int glyph_is_space(u8 c) {
    return c == CHAR_SPACE || c == 0xD2 || c == 0xD3 || c == CHAR_NEW_LINE;
}

/* A glyph a voice reads aloud even at its lowest punctuation level: letters
 * (accented and ligatures too), digits (superscripts too) and the pictographs
 * that speech mode turns into words. */
static int glyph_is_wordlike(u8 c) {
    static const u8 letters[] = {
        0x11, 0x1D, 0x1E, 0x86, 0x95, 0x99, 0x9A, 0x9C, 0x9D,
        0x9E, 0x9F, 0xA2, 0xA3, 0xD9, 0xDA, 0xDB, 0xDC, 0xDD,
    };
    int i;

    if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || s_char_speech[c]) {
        return 1;
    }
    for (i = 0; i < (int)(sizeof(s_accents) / sizeof(s_accents[0])); i++) {
        if (s_accents[i].code == c) {
            return 1;
        }
    }
    for (i = 0; i < (int)sizeof(letters); i++) {
        if (letters[i] == c) {
            return 1;
        }
    }
    return 0;
}

/* A trimmed name made only of punctuation / symbols ("! !"): screen readers
 * at their default punctuation level say nothing for it. */
static int name_is_symbolic(const u8* s, int n) {
    int glyphs = 0;
    int i;

    for (i = 0; i < n; i++) {
        if (glyph_is_space(s[i])) {
            continue;
        }
        if (glyph_is_wordlike(s[i])) {
            return 0;
        }
        glyphs++;
    }
    return glyphs > 0;
}

/* Spells a symbolic name with character names: "! !" -> "exclamation mark
 * exclamation mark". Spaces are left out and the names are joined by spaces
 * (a comma would sound like a list separator in choices); a run of three or
 * more of one glyph is counted ("period 3 times"). */
static int spell_symbolic_name(char* out, int size, const u8* s, int n) {
    u8 g[64];
    int count = 0;
    int len = 0;
    int i = 0;

    for (int k = 0; k < n && count < (int)sizeof(g); k++) {
        if (!glyph_is_space(s[k])) {
            g[count++] = s[k];
        }
    }
    out[0] = '\0';
    while (i < count && len < size - 1) {
        const char* nm = pca_text_char_name(g[i]);
        char piece[48];
        int run = 1;
        int w;

        while (i + run < count && g[i + run] == g[i]) {
            run++;
        }
        if (!nm[0]) {
            nm = "symbol";
        }
        if (run >= 3) {
            w = snprintf(piece, sizeof(piece), "%s%s %d times", len ? " " : "", nm, run);
            i += run;
        } else {
            w = snprintf(piece, sizeof(piece), "%s%s", len ? " " : "", nm);
            i++;
        }
        if (w <= 0) {
            break;
        }
        if (w >= (int)sizeof(piece)) {
            w = (int)sizeof(piece) - 1;
        }
        if (w > size - 1 - len) {
            /* a small buffer: whole words only, unless nothing fits yet */
            if (len == 0) {
                memcpy(out, piece, (size_t)(size - 1));
                len = size - 1;
            }
            break;
        }
        memcpy(out + len, piece, (size_t)w);
        len += w;
    }
    out[len] = '\0';
    return len;
}

/* Fixed-width game name -> trimmed UTF-8 ("" when blank or garbage). With
 * spell set, a name of symbols only is spelled out (see spell_symbolic_name). */
static int game_name_decode(char* out, int size, const u8* s, int len, int spell) {
    int n;

    if (!out || size <= 0) {
        return 0;
    }
    out[0] = '\0';
    if (!s) {
        return 0;
    }
    n = name_len(s, len);
    if (n <= 0 || name_is_garbage(s, n)) {
        return 0;
    }
    if (spell && name_is_symbolic(s, n)) {
        return spell_symbolic_name(out, size, s, n);
    }
    return pca_text_from_game(out, size, s, n, PCA_TXT_TRIM | PCA_TXT_SKIP_CODES | PCA_TXT_NEWLINE_SP);
}

static int game_name_to_utf8(char* out, int size, const u8* s, int len) {
    return game_name_decode(out, size, s, len, 0);
}

/* Spoken form of any fixed-width player / town / design name from save data
 * (symbol-only names spelled). Not in pc_access_internal.h yet: the dialog
 * module declares it to spell names inside dialogue and choices. */
void pca_text_game_name(char* out, int size, const u8* raw, int len);

void pca_text_game_name(char* out, int size, const u8* raw, int len) {
    if (!out || size <= 0) {
        return;
    }
    game_name_decode(out, size, raw, len, 1);
}

/* NPC names come from ARAM / the string ROM, which are set up by mainproc
 * before the first game frame. Never touch them before the first frame. */
static int names_ready(void) {
    return g_pca.frame > 0;
}

static const char* const s_articles[mIN_ARTICLE_NUM] = { "", "a", "an", "the", "some" };

static const char* vowel_article(const char* s) {
    char c = s ? s[0] : 0;
    if (c >= 'A' && c <= 'Z') {
        c = (char)(c - 'A' + 'a');
    }
    return (c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u') ? "an" : "a";
}

static int contains_nocase(const char* hay, const char* needle) {
    size_t nl = strlen(needle);
    for (; *hay; hay++) {
        size_t k;
        for (k = 0; k < nl; k++) {
            char a = hay[k];
            if (!a) {
                return 0;
            }
            if (a >= 'A' && a <= 'Z') {
                a = (char)(a - 'A' + 'a');
            }
            if (a != needle[k]) {
                break;
            }
        }
        if (k == nl) {
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Items                                                                     */
/* ------------------------------------------------------------------------- */

/* US ROM names that were never translated (decoded from GAFE01 itemName_etc). */
typedef struct {
    u16 item;
    const char* name;
    int article;
} PCAItemOverride;

static const PCAItemOverride s_item_overrides[] = {
    { ITM_QST_LETTER, "letter", mIN_ARTICLE_A },
    { ITM_QST_CLOTH, "clothing", mIN_ARTICLE_SOME },
    { ITM_QST_MONEY, "money", mIN_ARTICLE_SOME },
    { ITM_MONEY1000BELL, "1,000 Bells", mIN_ARTICLE_NONE }, /* ROM name is "money1000Bell" */
    { ITM_FORTUNE_SLIP, "fortune slip", mIN_ARTICLE_A },
    { ITM_TOWN_MAP, "town map", mIN_ARTICLE_A },
};

enum { STACK_NONE, STACK_PAPER, STACK_TICKET, STACK_WISP };

/* Base (singular) name and article of an item. Returns the stack count (1 for
 * non-stacking items, 0 for empty / nameless ids). */
static int item_base(u16 item, char* out, int size, int* article, int* stack_kind) {
    u8 raw[mIN_ITEM_NAME_LEN];
    int i;
    int count = 1;
    int art = mIN_ARTICLE_NONE;
    mActor_name_t conv;

    out[0] = '\0';
    *article = mIN_ARTICLE_NONE;
    *stack_kind = STACK_NONE;
    if (item == EMPTY_NO || item == RSV_NO) {
        return 0;
    }

    if (ITEM_IS_PAPER(item)) {
        *stack_kind = STACK_PAPER;
        count = PAPER2STACK(item - ITM_PAPER_START) + 1;
    } else if (item >= ITM_TICKET_START && item < ITM_TICKET_START + TICKET_NUM) {
        *stack_kind = STACK_TICKET;
        count = TICKET_COUNT(item);
    } else if (ITEM_IS_WISP(item)) {
        *stack_kind = STACK_WISP;
        count = WISP_COUNT(item);
    }

    for (i = 0; i < (int)(sizeof(s_item_overrides) / sizeof(s_item_overrides[0])); i++) {
        if (s_item_overrides[i].item == item) {
            out_str(out, size, s_item_overrides[i].name);
            *article = s_item_overrides[i].article;
            return count;
        }
    }

    /* own-design umbrellas carry the design's name */
    if (item >= ITM_MY_ORG_UMBRELLA0 && item <= ITM_MY_ORG_UMBRELLA7) {
        Private_c* priv = Common_Get(now_private);
        char design[64];

        design[0] = '\0';
        if (priv) {
            game_name_decode(design, sizeof(design), priv->my_org[(item - ITM_MY_ORG_UMBRELLA0) & 7].name,
                             mNW_ORIGINAL_DESIGN_NAME_LEN, 1);
        }
        if (!design[0]) {
            out_str(out, size, "my design umbrella");
        } else if (contains_nocase(design, "umbrella") || contains_nocase(design, "parasol")) {
            out_str(out, size, design);
        } else {
            snprintf(out, (size_t)size, "%s umbrella", design);
        }
        *article = (vowel_article(out)[1] == 'n') ? mIN_ARTICLE_AN : mIN_ARTICLE_A;
        return count;
    }

    /* wearing your own design: the hand / clothes slot holds RSV_CLOTH and
     * cloth.idx is 0x100 + the design (mHD_sasu2_move) */
    if (ITEM_IS_RSVCLOTH(item)) {
        Private_c* priv = Common_Get(now_private);
        char design[64];

        design[0] = '\0';
        if (priv && ITEM_IS_RSVCLOTH(priv->cloth.item) && (priv->cloth.idx & 0x100)) {
            game_name_decode(design, sizeof(design), priv->my_org[priv->cloth.idx & 7].name,
                             mNW_ORIGINAL_DESIGN_NAME_LEN, 1);
        }
        if (design[0]) {
            snprintf(out, (size_t)size, "your design %s", design);
        } else {
            out_str(out, size, "your own design");
        }
        return count;
    }

    /* own-design mannequins and umbrellas show a design of the house owner
     * (aMyfmanekin_dma, aMFU_dma); elsewhere name them from your own */
    if (ITEM_IS_MYMANNIQUIN(item) || ITEM_IS_MYUMBRELLA(item)) {
        int mannequin = ITEM_IS_MYMANNIQUIN(item);
        int no = ((item - (mannequin ? FTR_CLOTH_MANNIQUIN_MY_ORIGINAL0 : FTR_MYUMBRELLA_START)) >> 2) & 7;
        Private_c* priv = Common_Get(now_private);
        char design[64];

        if (g_pca.game_class == PCA_GAME_PLAY && mFI_IS_PLAYER_ROOM(mFI_GetFieldId())) {
            int pl = mHS_get_pl_no(mFI_GET_PLAYER_ROOM_NO(mFI_GetFieldId()));
            if (pl >= 0 && pl < PLAYER_NUM) {
                priv = &Save_Get(private_data[pl]);
            }
        }
        design[0] = '\0';
        if (priv) {
            game_name_decode(design, sizeof(design), priv->my_org[no].name, mNW_ORIGINAL_DESIGN_NAME_LEN, 1);
        }
        if (design[0]) {
            if (mannequin) {
                snprintf(out, (size_t)size, "mannequin wearing %s", design);
            } else if (contains_nocase(design, "umbrella") || contains_nocase(design, "parasol")) {
                out_str(out, size, design);
            } else {
                snprintf(out, (size_t)size, "%s umbrella", design);
            }
            *article = (vowel_article(out)[1] == 'n') ? mIN_ARTICLE_AN : mIN_ARTICLE_A;
            return count;
        }
        /* no design name: the ROM name below */
    }

    /* mIN_copy_name_str leaves dst untouched for scenery / structures / NPC ids */
    memset(raw, CHAR_SPACE, sizeof(raw));
    mIN_copy_name_str(raw, item);
    if (!game_name_to_utf8(out, size, raw, mIN_ITEM_NAME_LEN)) {
        return 0;
    }

    conv = mRmTp_FtrItemNo2Item1ItemNo(item, FALSE);
    if (!mNT_check_unknown(conv)) {
        art = mIN_get_item_article(item);
    }
    if (art < 0 || art >= mIN_ARTICLE_NUM) {
        art = mIN_ARTICLE_NONE;
    }
    *article = art;
    return count;
}

/* Full name including the stack count: "3 sheets of airmail paper",
 * "2 January tickets", "4 spirits". Returns the article index to use (none
 * for counted stacks), or -1 when the item has no name. */
static int item_name_full(char* out, int size, u16 item) {
    char base[96];
    int art;
    int kind;
    int count = item_base(item, base, sizeof(base), &art, &kind);

    out[0] = '\0';
    if (count <= 0 || !base[0]) {
        return -1;
    }
    if (count > 1) {
        if (kind == STACK_PAPER) {
            snprintf(out, (size_t)size, "%d sheets of %s", count, base);
        } else {
            snprintf(out, (size_t)size, "%d %ss", count, base);
        }
        return mIN_ARTICLE_NONE;
    }
    out_str(out, size, base);
    return art;
}

void pca_text_item_name(char* out, int size, u16 item) {
    char buf[128];

    if (!out || size <= 0) {
        return;
    }
    out[0] = '\0';
    if (item_name_full(buf, sizeof(buf), item) < 0) {
        return;
    }
    out_str(out, size, buf);
}

void pca_text_item_name_article(char* out, int size, u16 item) {
    char buf[128];
    char full[144];
    int art;

    if (!out || size <= 0) {
        return;
    }
    out[0] = '\0';
    art = item_name_full(buf, sizeof(buf), item);
    if (art < 0) {
        return;
    }
    if (art > mIN_ARTICLE_NONE && art < mIN_ARTICLE_NUM) {
        snprintf(full, sizeof(full), "%s %s", s_articles[art], buf);
        out_str(out, size, full);
    } else {
        out_str(out, size, buf);
    }
}

void pca_text_room_design_name(char* out, int size, int wall, int num) {
    char design[64];
    int idx, room, pl;
    mActor_name_t field_id;

    if (!out || size <= 0) {
        return;
    }
    out_str(out, size, "your own design");
    if (g_pca.game_class != PCA_GAME_PLAY || (wall ? !WALL_IS_MY_ORIG(num) : !FLOOR_IS_MY_ORIG(num))) {
        return;
    }
    idx = (num - (wall ? WALL_MY_ORIG_START : FLOOR_MY_ORIG_START)) & 7;
    /* the room owner's design, as mRmTp_CopyWallData / mRmTp_CopyFloorData pick it */
    field_id = mFI_GetFieldId();
    room = mFI_GET_TYPE(field_id) == mFI_FIELD_PLAYER0_ROOM ? (field_id - mFI_FIELD_PLAYER0_ROOM) & 3 : 0;
    pl = mHS_get_pl_no_detail(room);
    if (pl < 0 || pl >= PLAYER_NUM) {
        pl = 0;
    }
    design[0] = '\0';
    game_name_decode(design, sizeof(design), Save_Get(private_data[pl]).my_org[idx].name,
                     mNW_ORIGINAL_DESIGN_NAME_LEN, 1);
    if (design[0]) {
        snprintf(out, (size_t)size, "%s %s", pl == Common_Get(player_no) ? "your design" : "the design", design);
    }
}

/* ------------------------------------------------------------------------- */
/* NPCs                                                                      */
/* ------------------------------------------------------------------------- */

/* English names for special NPC ids missing from l_sp_actor_name (the game
 * returns its untranslated JP placeholder for them). P_SEL2 / RESTART are the
 * villager at player select / save (registered as event NPCs by
 * Scene_player_select and ac_animal_logo), so they normally resolve to the
 * real villager first. */
static const struct {
    u16 id;
    const char* name;
} s_npc_fallbacks[] = {
    { SP_NPC_P_SEL2, "villager" },
    { SP_NPC_SLEEP_OBABA, "old woman" },
    { SP_NPC_ENGINEER, "train engineer" },
    { SP_NPC_RESTART, "villager" },
    { SP_NPC_EV_DOKUTU, "visitor" },
    { SP_NPC_PRESENT_NPC, "villager" },
    { SP_NPC_GO_HONE_NPC, "villager" },
    { SP_NPC_SASHO, "conductor" },
    { SP_NPC_CASTAWAY, "castaway" },
    { SP_NPC_EV_SUMMERCAMP_0, "camper" },
    /* in the table, but keep English names in case the ROM string is unavailable */
    { SP_NPC_SHOP_MASTER, "Tom Nook" },
    { SP_NPC_BROKER, "Redd" },
    { SP_NPC_POST_GIRL, "Pelly" },
    { SP_NPC_POST_GIRL2, "Phyllis" },
    { SP_NPC_POLICE, "Copper" },
    { SP_NPC_POLICE2, "Booker" },
    { SP_NPC_STATION_MASTER, "Porter" },
    { SP_NPC_GUIDE, "Rover" },
    { SP_NPC_GUIDE2, "Rover" },
    { SP_NPC_MAJIN, "Mr. Resetti" },
    { SP_NPC_SENDO, "Kapp'n" },
    { SP_NPC_CURATOR, "Blathers" },
    { SP_NPC_NEEDLEWORK0, "Mabel" },
    { SP_NPC_NEEDLEWORK1, "Sable" },
};

static int is_halloween_id(u16 id) {
    return id >= SP_NPC_EV_HALLOWEEN_0 && id <= SP_NPC_EV_HALLOWEEN_4;
}

/* Event villager ids (fireworks, foot race, ...) registered in event_npc. */
static int is_event_villager_id(u16 id) {
    return (id >= SP_NPC_EV_HALLOWEEN_0 && id <= SP_NPC_EV_HALLOWEEN_4) ||
           (id >= SP_NPC_EV_HANABI_0 && id <= SP_NPC_EV_HANABI_4) ||
           (id >= SP_NPC_EV_TOKYOSO_0 && id <= SP_NPC_EV_TOKYOSO_4) ||
           (id >= SP_NPC_EV_HANAMI_0 && id <= SP_NPC_EV_HANAMI_4) ||
           (id >= SP_NPC_EV_TUKIMI_0 && id <= SP_NPC_EV_TUKIMI_4) ||
           (id >= SP_NPC_EV_COUNTDOWN_0 && id <= SP_NPC_EV_COUNTDOWN_4) ||
           (id >= SP_NPC_EV_TURI_0 && id <= SP_NPC_EV_TURI_4) ||
           (id >= SP_NPC_EV_TAISOU_1 && id <= SP_NPC_EV_TAISOU_4) ||
           (id >= SP_NPC_EV_TAMAIRE_0 && id <= SP_NPC_EV_TAMAIRE_4) ||
           (id >= SP_NPC_EV_HATUMODE_0 && id <= SP_NPC_EV_HATUMODE_4) ||
           id == SP_NPC_EV_KAMAKURA_0 ||
           (id >= SP_NPC_EV_TUNAHIKI_0 && id <= SP_NPC_EV_TUNAHIKI_4) ||
           (id >= SP_NPC_EV_HARVEST_0 && id <= SP_NPC_EV_HARVEST_4) ||
           (id >= SP_NPC_EV_GROUNDHOG_0 && id <= SP_NPC_EV_GROUNDHOG_4);
}

/* English fallback when the game has no usable name for an id. */
static const char* npc_fallback_name(u16 id) {
    int i;

    for (i = 0; i < (int)(sizeof(s_npc_fallbacks) / sizeof(s_npc_fallbacks[0])); i++) {
        if (s_npc_fallbacks[i].id == id) {
            return s_npc_fallbacks[i].name;
        }
    }
    if (is_halloween_id(id)) {
        return "costumed villager";
    }
    if (ITEM_NAME_GET_TYPE(id) == NAME_TYPE_NPC || is_event_villager_id(id)) {
        return "villager";
    }
    if (ITEM_NAME_GET_TYPE(id) == NAME_TYPE_SPNPC) {
        return "visitor";
    }
    return "";
}

/* "??????" is the ghost's hidden name (string 0x6D7). */
static int name_all_question(const char* s) {
    if (!s[0]) {
        return 0;
    }
    for (; *s; s++) {
        if (*s != '?') {
            return 0;
        }
    }
    return 1;
}

/* Small cache of resolved id -> name (names by id never change). */
#define NPC_CACHE_SIZE 32

static struct {
    u16 id;
    char name[32];
} s_npc_cache[NPC_CACHE_SIZE];
static int s_npc_cache_next = 0;

static const char* npc_cache_get(u16 id) {
    int i;
    for (i = 0; i < NPC_CACHE_SIZE; i++) {
        if (s_npc_cache[i].name[0] && s_npc_cache[i].id == id) {
            return s_npc_cache[i].name;
        }
    }
    return NULL;
}

static void npc_cache_put(u16 id, const char* name) {
    if (!name[0]) {
        return;
    }
    s_npc_cache[s_npc_cache_next].id = id;
    out_str(s_npc_cache[s_npc_cache_next].name, (int)sizeof(s_npc_cache[0].name), name);
    s_npc_cache_next = (s_npc_cache_next + 1) % NPC_CACHE_SIZE;
}

/* Villager or special NPC name by a final (resolved) id. */
static void npc_name_by_id(char* out, int size, u16 id) {
    u8 raw[ANIMAL_NAME_LEN];
    const char* cached;

    out[0] = '\0';
    if (id == EMPTY_NO || id == RSV_NO) {
        return;
    }
    /* By id the ghost's real name would always come back (mNpc_GetActorWorldName
     * ignores the reveal state); the game shows "??????" until he introduces
     * himself, and only the actor path (pca_text_npc_name) knows which. */
    if (id == SP_NPC_EV_GHOST) {
        out_str(out, size, "ghost");
        return;
    }
    cached = npc_cache_get(id);
    if (cached) {
        out_str(out, size, cached);
        return;
    }
    /* safe for any id: villagers by table, specials (incl. gyroids, snowmen)
     * from l_sp_actor_name, anything else yields the JP placeholder */
    if (names_ready()) {
        memset(raw, CHAR_SPACE, sizeof(raw));
        mNpc_GetActorWorldName(raw, id);
        game_name_decode(out, size, raw, ANIMAL_NAME_LEN, 1);
        if (out[0]) {
            npc_cache_put(id, out);
            return;
        }
    }
    out_str(out, size, npc_fallback_name(id));
}

void pca_text_npc_name_id(char* out, int size, u16 npc_id) {
    u16 id = npc_id;

    if (!out || size <= 0) {
        return;
    }
    out[0] = '\0';
    if (npc_id == EMPTY_NO || npc_id == RSV_NO) {
        return;
    }
    if (is_halloween_id(npc_id)) {
        out_str(out, size, "costumed villager");
        return;
    }
    /* event and mask NPCs stand in for a real villager */
    if (ITEM_NAME_GET_TYPE(npc_id) == NAME_TYPE_SPNPC) {
        mNpc_EventNpc_c* ev = mNpc_GetSameEventNpc(npc_id);
        if (ev && ev->in_use && ev->npc_id != EMPTY_NO && ev->npc_id != RSV_NO) {
            id = ev->npc_id;
        } else {
            mNpc_MaskNpc_c* mask = mNpc_GetSameMaskNpc(npc_id);
            if (mask && mask->in_use && mask->npc_id != EMPTY_NO && mask->npc_id != RSV_NO) {
                id = mask->npc_id;
            }
        }
    }
    npc_name_by_id(out, size, id);
    if (!out[0]) {
        out_str(out, size, npc_fallback_name(npc_id));
    }
}

void pca_text_npc_name(char* out, int size, struct actor_s* npc) {
    ACTOR* actor = (ACTOR*)npc;
    u8 raw[ANIMAL_NAME_LEN];
    u16 id;

    if (!out || size <= 0) {
        return;
    }
    out[0] = '\0';
    if (!actor) {
        return;
    }
    id = actor->npc_id;
    /* Halloween villagers are anonymous in costume */
    if (is_halloween_id(id)) {
        out_str(out, size, "costumed villager");
        return;
    }
    if (names_ready()) {
        memset(raw, CHAR_SPACE, sizeof(raw));
        mNpc_GetNpcWorldName(raw, actor);
        game_name_to_utf8(out, size, raw, ANIMAL_NAME_LEN);
        if (name_all_question(out)) {
            out_str(out, size, "ghost");
        } else if (out[0]) {
            int n = name_len(raw, ANIMAL_NAME_LEN);
            if (name_is_symbolic(raw, n)) {
                spell_symbolic_name(out, size, raw, n);
            }
        }
    }
    if (!out[0]) {
        pca_text_npc_name_id(out, size, id);
    }
}

/* ------------------------------------------------------------------------- */
/* Player and town                                                           */
/* ------------------------------------------------------------------------- */

void pca_text_player_name(char* out, int size) {
    Private_c* priv;

    if (!out || size <= 0) {
        return;
    }
    out[0] = '\0';
    priv = Common_Get(now_private);
    if (!priv) {
        return;
    }
    game_name_decode(out, size, priv->player_ID.player_name, PLAYER_NAME_LEN, 1);
}

void pca_text_town_name(char* out, int size) {
    if (!out || size <= 0) {
        return;
    }
    out[0] = '\0';
    game_name_decode(out, size, Save_Get(land_info).name, LAND_NAME_SIZE, 1);
}

/* ------------------------------------------------------------------------- */
/* GameCube button names -> keyboard keys (speech only)                      */
/* ------------------------------------------------------------------------- */

enum { BK_A, BK_B, BK_X, BK_Y, BK_Z, BK_L, BK_R, BK_START, BK_STICK, BK_CSTICK, BK_DPAD, BK_LR };

/* Spelled exactly as the US messages print them (checked against the GAFE01
 * text) and matched case-sensitively, so "A button nose" stays as it is. Most
 * specific first; a plural "s" is accepted ("C Sticks"). */
static const struct {
    const char* word;
    int key;
} s_button_words[] = {
    { "+Control Pad", BK_DPAD },  { "Control Pad", BK_DPAD },  { "Control Stick", BK_STICK },
    { "C Stick", BK_CSTICK },     { "L and R Button", BK_LR }, { "L or R Button", BK_LR },
    { "START Button", BK_START }, { "Start Button", BK_START }, { "START", BK_START },
    { "A Button", BK_A },         { "B Button", BK_B },        { "X Button", BK_X },
    { "Y Button", BK_Y },         { "Z Button", BK_Z },        { "L Button", BK_L },
    { "R Button", BK_R },
};

static int is_alnum_ascii(char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

/* Keyboard key name from keybindings.ini ("" when unbound). */
static const char* bound_key(PCInputCode code) {
    const char* n;

    if (code <= 0) {
        return "";
    }
    n = pc_input_code_name(code);
    if (n == NULL || strcmp(n, "Unknown") == 0) {
        return "";
    }
    return strcmp(n, "Return") == 0 ? "Enter" : n;
}

/* "W A S D", "arrow keys", "I J K L" ("" if any direction is unbound). */
static void bound_quad(char* out, int size, PCInputCode up, PCInputCode left, PCInputCode down, PCInputCode right) {
    const char* u = bound_key(up);
    const char* l = bound_key(left);
    const char* d = bound_key(down);
    const char* r = bound_key(right);

    out[0] = '\0';
    if (up == SDL_SCANCODE_UP && left == SDL_SCANCODE_LEFT && down == SDL_SCANCODE_DOWN && right == SDL_SCANCODE_RIGHT) {
        snprintf(out, (size_t)size, "arrow keys");
    } else if (u[0] && l[0] && d[0] && r[0]) {
        snprintf(out, (size_t)size, "%s %s %s %s", u, l, d, r);
    }
}

/* Spoken key for a BK_* button: "Space", "Q key", "W A S D", "Q and E". */
static void button_key_text(int bk, char* out, int size) {
    const PCKeybindings* kb = &g_pc_keybindings;
    const char* k = "";

    out[0] = '\0';
    switch (bk) {
        case BK_A: k = bound_key(kb->a); break;
        case BK_B: k = bound_key(kb->b); break;
        case BK_X: k = bound_key(kb->x); break;
        case BK_Y: k = bound_key(kb->y); break;
        case BK_Z: k = bound_key(kb->z); break;
        case BK_L: k = bound_key(kb->l); break;
        case BK_R: k = bound_key(kb->r); break;
        case BK_START: k = bound_key(kb->start); break;
        case BK_STICK:
            bound_quad(out, size, kb->stick_up, kb->stick_left, kb->stick_down, kb->stick_right);
            return;
        case BK_CSTICK:
            bound_quad(out, size, kb->cstick_up, kb->cstick_left, kb->cstick_down, kb->cstick_right);
            return;
        case BK_DPAD:
            bound_quad(out, size, kb->dpad_up, kb->dpad_left, kb->dpad_down, kb->dpad_right);
            return;
        case BK_LR: {
            const char* l = bound_key(kb->l);
            const char* r = bound_key(kb->r);
            if (l[0] && r[0]) {
                snprintf(out, (size_t)size, "%s and %s", l, r);
            }
            return;
        }
        default:
            return;
    }
    if (k[0]) {
        /* a lone letter reads better as "Q key" */
        snprintf(out, (size_t)size, k[1] ? "%s" : "%s key", k);
    }
}

/* Spoken key bound to one GameCube button (PAD_BUTTON_A/B/X/Y/START,
 * PAD_TRIGGER_Z/L/R): "Left Shift", "Y key"; "" when unbound. Not in
 * pc_access_internal.h yet. */
void pca_text_pad_key(char* out, int size, u16 button);

void pca_text_pad_key(char* out, int size, u16 button) {
    int bk;

    if (!out || size <= 0) {
        return;
    }
    out[0] = '\0';
    switch (button) {
        case PAD_BUTTON_A: bk = BK_A; break;
        case PAD_BUTTON_B: bk = BK_B; break;
        case PAD_BUTTON_X: bk = BK_X; break;
        case PAD_BUTTON_Y: bk = BK_Y; break;
        case PAD_BUTTON_START: bk = BK_START; break;
        case PAD_TRIGGER_Z: bk = BK_Z; break;
        case PAD_TRIGGER_L: bk = BK_L; break;
        case PAD_TRIGGER_R: bk = BK_R; break;
        default: return;
    }
    button_key_text(bk, out, size);
}

/* Length of the button word at r (0 = none), plural "s" included. */
static int button_word_at(const char* r, const char* word) {
    int n = (int)strlen(word);

    if (strncmp(r, word, (size_t)n) != 0) {
        return 0;
    }
    if (r[n] == 's' && !is_alnum_ascii(r[n + 1])) {
        return n + 1;
    }
    return is_alnum_ascii(r[n]) ? 0 : n;
}

/* Two or more capitals and no lower-case letter in [b, e). */
static int word_is_caps(const char* b, const char* e) {
    int up = 0;

    for (; b < e; b++) {
        if (*b >= 'a' && *b <= 'z') {
            return 0;
        }
        if (*b >= 'A' && *b <= 'Z') {
            up++;
        }
    }
    return up >= 2;
}

/* A bare "START" inside shouted text ("LET'S START!") is a word, not the
 * button: the word before or after it is in capitals too. */
static int shouted_near(const char* in, const char* r, int n) {
    const char* b = r;
    const char* e = r + n;
    const char* p;

    if (b > in && b[-1] == ' ') {
        b--;
    }
    for (p = b; p > in && (is_alnum_ascii(p[-1]) || p[-1] == '\''); p--) {
    }
    if (word_is_caps(p, b)) {
        return 1;
    }
    if (*e == ' ') {
        e++;
    }
    for (p = e; is_alnum_ascii(*p) || *p == '\''; p++) {
    }
    return word_is_caps(e, p);
}

/* Appends n bytes of src at *o (bounded; UTF-8 sequences are never split). */
static void put_clip(char* out, int size, int* o, const char* src, int n) {
    if (n > size - 1 - *o) {
        n = size - 1 - *o;
        while (n > 0 && ((u8)src[n] & 0xC0) == 0x80) {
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
    u8 lead;
    int need;

    while (i > 0 && cont < 3 && ((u8)s[i - 1] & 0xC0) == 0x80) {
        i--;
        cont++;
    }
    if (i <= 0) {
        return len;
    }
    lead = (u8)s[i - 1];
    need = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : lead >= 0xC0 ? 1 : 0;
    return need > cont ? i - 1 : len;
}

/* Copies decoded game text in to out, adding the bound keyboard key after the
 * first mention of each GameCube button: "press the A Button (Space) to go
 * inside". Speech only; never feed the result back into the game. Not in
 * pc_access_internal.h yet (dialog uses it; the bulletin board could). */
void pca_text_button_keys(char* out, int size, const char* in);

void pca_text_button_keys(char* out, int size, const char* in) {
    unsigned done = 0;
    const char* r = in;
    int o = 0;

    if (!out || size <= 0) {
        return;
    }
    out[0] = '\0';
    if (!in) {
        return;
    }
    while (*r && o < size - 1) {
        int matched = 0;

        if (r == in || !is_alnum_ascii(r[-1])) {
            for (int w = 0; w < (int)(sizeof(s_button_words) / sizeof(s_button_words[0])); w++) {
                int bk = s_button_words[w].key;
                int n = button_word_at(r, s_button_words[w].word);
                char key[48];

                if (n <= 0) {
                    continue;
                }
                if (strcmp(s_button_words[w].word, "START") == 0 && shouted_near(in, r, n)) {
                    break; /* a shouted word, copied as is */
                }
                put_clip(out, size, &o, r, n);
                r += n;
                if (!(done & (1u << bk))) {
                    done |= 1u << bk;
                    button_key_text(bk, key, sizeof(key));
                    if (key[0]) {
                        put_clip(out, size, &o, " (", 2);
                        put_clip(out, size, &o, key, (int)strlen(key));
                        put_clip(out, size, &o, ")", 1);
                    }
                }
                matched = 1;
                break;
            }
        }
        if (!matched) {
            out[o++] = *r++;
        }
    }
    if (*r) {
        o = utf8_whole_len(out, o); /* clipped */
    }
    out[o] = '\0';
}

/* ------------------------------------------------------------------------- */
/* Numbers, time, date                                                       */
/* ------------------------------------------------------------------------- */

void pca_fmt_bells(char* out, int size, u32 bells) {
    char digits[16];
    char grouped[24];
    int len;
    int o = 0;
    int i;

    if (!out || size <= 0) {
        return;
    }
    len = snprintf(digits, sizeof(digits), "%u", (unsigned)bells);
    for (i = 0; i < len && o < (int)sizeof(grouped) - 1; i++) {
        grouped[o++] = digits[i];
        if (len - i - 1 > 0 && (len - i - 1) % 3 == 0 && o < (int)sizeof(grouped) - 1) {
            grouped[o++] = ',';
        }
    }
    grouped[o] = '\0';
    snprintf(out, (size_t)size, "%s %s", grouped, bells == 1 ? "Bell" : "Bells");
}

void pca_fmt_time(char* out, int size, int hour, int min) {
    int h12;

    if (!out || size <= 0) {
        return;
    }
    hour = ((hour % 24) + 24) % 24;
    min = ((min % 60) + 60) % 60;
    h12 = hour % 12;
    if (h12 == 0) {
        h12 = 12;
    }
    snprintf(out, (size_t)size, "%d:%02d %s", h12, min, hour < 12 ? "AM" : "PM");
}

static const char* const s_weekdays[7] = {
    "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday",
};

static const char* const s_months[12] = {
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December",
};

/* weekday 0 = Sunday (lbRTC), month 1-12. Out-of-range parts are left out. */
void pca_fmt_date(char* out, int size, int weekday, int month, int day, int year) {
    int n = 0;

    if (!out || size <= 0) {
        return;
    }
    out[0] = '\0';
    if (weekday >= 0 && weekday < 7) {
        n += snprintf(out + n, (size_t)(size - n), "%s", s_weekdays[weekday]);
    }
    if (n < size && month >= 1 && month <= 12) {
        n += snprintf(out + n, (size_t)(size - n), "%s%s", n ? ", " : "", s_months[month - 1]);
        if (n < size && day >= 1 && day <= 31) {
            n += snprintf(out + n, (size_t)(size - n), " %d", day);
        }
    }
    if (n < size && year > 0 && pca_verbosity() >= 2) {
        snprintf(out + n, (size_t)(size - n), "%s%d", n ? ", " : "", year);
    }
}
