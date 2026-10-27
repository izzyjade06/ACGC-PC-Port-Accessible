/* pc_typing.c - Keyboard typing mode for the in-game text editor.
 * When the editor overlay is open, Tab toggles typing mode.
 * SDL_TEXTINPUT events are mapped to game character codes and queued.
 * The editor overlay (m_editor_ovl.c) consumes from the queue each frame.
 *
 * The editor reports its state every frame (pc_typing_set_editor_state):
 * while it waits under a warning popup or is frozen under the address book,
 * typed keys drive the game pad again (so the popup can be dismissed with
 * Space) without leaving typing mode. */
#include "pc_typing.h"

#ifdef KEYBOARD_TYPING
#include "pc_keybindings.h"
#include "m_font.h"

int           g_pc_typing_mode = 0;
int           g_pc_editor_active = 0;
int           g_pc_editor_open = 0;
PCTypingQueue g_pc_typing_queue = {0};

static int    s_editor_state = PC_TYPING_EDITOR_CLOSED;
static int    s_release_wait = 0;      /* keeping keys away from the pad until game keys are released */
static Uint32 s_release_start = 0;
static char   s_dropped[8];
static int    s_dropped_pending = 0;

#define RELEASE_WAIT_MAX_MS 1500

void pc_typing_queue_clear(void) {
    g_pc_typing_queue.head = 0;
    g_pc_typing_queue.tail = 0;
    g_pc_typing_queue.count = 0;
}

void pc_typing_queue_push(int code) {
    if (g_pc_typing_queue.count >= PC_TYPING_QUEUE_SIZE) return;
    g_pc_typing_queue.entries[g_pc_typing_queue.tail] = code;
    g_pc_typing_queue.tail = (g_pc_typing_queue.tail + 1) % PC_TYPING_QUEUE_SIZE;
    g_pc_typing_queue.count++;
}

int pc_typing_queue_pop(int* out) {
    if (g_pc_typing_queue.count <= 0) return 0;
    *out = g_pc_typing_queue.entries[g_pc_typing_queue.head];
    g_pc_typing_queue.head = (g_pc_typing_queue.head + 1) % PC_TYPING_QUEUE_SIZE;
    g_pc_typing_queue.count--;
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Character mapping                                                         */
/* ------------------------------------------------------------------------- */

#define MAP_IGNORE (-2) /* invisible code point (variation selector, joiner): drop silently */

/* ASCII -> game code. The game charset reuses several ASCII slots for other
 * glyphs (0x2A is '~', 0x2B a heart, 0x2F a music note, 0x3B a sweat drop,
 * 0x5C an anger mark), so those characters map to their real game glyphs. */
static const short s_ascii_map[128] = {
    -1,-1,-1,-1,-1,-1,-1,-1, -1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1, -1,-1,-1,-1,-1,-1,-1,-1,
    /*  sp    !    "     #    $    %    &    '    (    )     *     +    ,    -    .     /  */
       ' ', '!', '"', 0xD1,  -1, '%', '&','\'', '(', ')', 0xC0, 0xB4, ',', '-', '.', 0xAE,
    /*  0-9, :, ;, <, =, >, ? */
       '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', ':', 0xD0, '<', '=', '>', '?',
       '@', 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M', 'N', 'O',
    /*  P..Z, [, \ (no glyph in the US font), ], ^, _ */
       'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X', 'Y', 'Z',  -1,  -1,  -1,  -1, '_',
    /*  ` */
        -1, 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm', 'n', 'o',
    /*  p..z, {, | (broken bar), }, ~ */
       'p', 'q', 'r', 's', 't', 'u', 'v', 'w', 'x', 'y', 'z',  -1, 0x97,  -1, 0x2A,  -1,
};

/* U+00A0..U+00BF */
static const short s_latin1_sym[32] = {
    0x20,                     /* A0 no-break space */
    CHAR_INVERT_EXCLAMATION,  /* A1 ¡ */
    -1, -1, -1, -1,           /* A2 ¢  A3 £  A4 ¤  A5 ¥ */
    0x97,                     /* A6 ¦ */
    0x98,                     /* A7 § */
    -1, -1,                   /* A8 ¨  A9 © */
    0x99,                     /* AA ª */
    0xA6,                     /* AB « (game 0xA6 is drawn pointing left) */
    0xA1,                     /* AC ¬ */
    MAP_IGNORE,               /* AD soft hyphen */
    -1,                       /* AE ® */
    0xA0,                     /* AF ¯ */
    -1, -1,                   /* B0 °  B1 ± */
    0x9E,                     /* B2 ² */
    0x9D,                     /* B3 ³ */
    -1,                       /* B4 ´ */
    0x9C,                     /* B5 µ */
    -1,                       /* B6 ¶ */
    0x85,                     /* B7 · */
    -1,                       /* B8 ¸ */
    0x9F,                     /* B9 ¹ */
    0x9A,                     /* BA º */
    0xA5,                     /* BB » (game 0xA5 is drawn pointing right) */
    -1, -1, -1,               /* BC ¼  BD ½  BE ¾ */
    CHAR_INVERT_QUESTIONMARK, /* BF ¿ */
};

/* U+00C0..U+00DF: uppercase accented (D7 is the multiplication sign) */
static const short s_latin1_upper[32] = {
    CHAR_GRAVE_A, CHAR_ACUTE_A, CHAR_CIRCUMFLEX_A, CHAR_TILDE_A,
    CHAR_DIAERESIS_A, CHAR_ANGSTROM_A, CHAR_ASH, CHAR_CEDILLA,
    CHAR_GRAVE_E, CHAR_ACUTE_E, CHAR_CIRCUMFLEX_E, CHAR_DIARESIS_E,
    CHAR_GRAVE_I, CHAR_ACUTE_I, CHAR_CIRCUMFLEX_I, CHAR_DIARESIS_I,
    CHAR_ETH, CHAR_TILDE_N,
    CHAR_GRAVE_O, CHAR_ACUTE_O, CHAR_CIRCUMFLEX_O, CHAR_TILDE_O,
    CHAR_DIARESIS_O, 0xC0,
    CHAR_OE, CHAR_GRAVE_U, CHAR_ACUTE_U, CHAR_CIRCUMFLEX_U,
    CHAR_DIARESIS_U, CHAR_ACUTE_Y, CHAR_THORN, CHAR_LOWER_BETA
};

/* U+00E0..U+00FF: lowercase accented (F7 is the division sign) */
static const short s_latin1_lower[32] = {
    CHAR_GRAVE_a, CHAR_ACUTE_a, CHAR_CIRCUMFLEX_a, CHAR_TILDE_a,
    CHAR_DIARESIS_a, CHAR_ANGSTROM_a, CHAR_LOWER_ASH, CHAR_LOWER_CEDILLA,
    CHAR_GRAVE_e, CHAR_ACUTE_e, CHAR_CIRCUMFLEX_e, CHAR_DIARESIS_e,
    CHAR_GRAVE_i, CHAR_ACUTE_i, CHAR_CIRCUMFLEX_i, CHAR_DIARESIS_i,
    CHAR_LOWER_ETH, CHAR_TILDE_n,
    CHAR_GRAVE_o, CHAR_ACUTE_o, CHAR_CIRCUMFLEX_o, CHAR_TILDE_o,
    CHAR_DIARESIS_o, 0xC1,
    CHAR_oe, CHAR_GRAVE_u, CHAR_ACUTE_u, CHAR_CIRCUMFLEX_u,
    CHAR_DIARESIS_u, CHAR_ACUTE_y, CHAR_LOWER_THORN, CHAR_DIARESIS_y
};

/* Other code points with a game glyph (symbols and emoji the font has). */
static const struct {
    int cp;
    short code;
} s_symbol_map[] = {
    { 0x2013, 0x90 }, { 0x2014, 0x90 }, { 0x2015, 0x90 }, /* dashes -> long dash */
    { 0x2016, 0x9B }, /* ‖ */
    { 0x2018, 0x27 }, { 0x2019, 0x27 }, { 0x201A, 0x2C }, /* curly single quotes */
    { 0x201C, 0x22 }, { 0x201D, 0x22 }, { 0x201E, 0xA4 }, /* curly double quotes, low quote */
    { 0x2022, 0x85 }, /* bullet -> middle dot */
    { 0x2212, 0x2D }, /* minus sign */
    { 0x221E, 0xAF }, /* ∞ */
    { 0x25CB, 0xB0 }, { 0x25EF, 0xB0 }, /* circle */
    { 0x2715, 0xB1 }, { 0x2716, 0xB1 }, { 0x2717, 0xB1 }, { 0x274C, 0xB1 }, /* cross */
    { 0x25A1, 0xB2 }, /* square */
    { 0x25B3, 0xB3 }, /* triangle */
    { 0x2600, 0xA7 }, /* sun */
    { 0x2601, 0xA8 }, /* cloud */
    { 0x2602, 0xA9 }, { 0x2614, 0xA9 }, /* umbrella */
    { 0x2603, 0xAB }, { 0x26C4, 0xAB }, /* snowman */
    { 0x2605, 0xB9 }, { 0x2606, 0xB9 }, { 0x2B50, 0xB9 }, /* star */
    { 0x2640, 0xB7 }, /* female */
    { 0x2642, 0xB6 }, /* male */
    { 0x2661, 0x2B }, { 0x2665, 0x2B }, { 0x2764, 0x2B }, /* heart */
    { 0x266A, 0x2F }, { 0x266B, 0x2F }, /* music note */
    { 0x26A1, 0xB5 }, /* lightning */
    { 0x2709, 0xC4 }, /* letter */
    { 0x273F, 0xB8 }, { 0x2740, 0xB8 }, { 0x1F338, 0xB8 }, /* flower */
    { 0x1F300, 0xAA }, /* wind swirl */
    { 0x1F380, 0xC3 }, /* ribbon */
    { 0x1F419, 0xCA }, /* octopus */
    { 0x1F41E, 0xCF }, /* bug */
    { 0x1F41F, 0xCE }, /* fish */
    { 0x1F42E, 0xCB }, /* cow */
    { 0x1F430, 0xC9 }, /* rabbit */
    { 0x1F431, 0xC8 }, /* cat */
    { 0x1F436, 0xC7 }, /* dog */
    { 0x1F437, 0xCC }, /* pig */
    { 0x1F43E, 0xC6 }, /* paw */
    { 0x1F480, 0xBA }, /* skull */
    { 0x1F4A2, 0x5C }, /* anger mark */
    { 0x1F4A7, 0x3B }, /* sweat drop */
    { 0x1F4B0, 0xC5 }, /* money bag */
    { 0x1F511, 0xD4 }, /* key */
    { 0x1F528, 0xC2 }, /* hammer */
    { 0x1F603, 0xBF }, /* grinning face */
    { 0x1F604, 0xBC }, /* happy face */
    { 0x1F620, 0xBE }, /* angry face */
    { 0x1F622, 0xBD }, /* sad face */
    { 0x1F62E, 0xBB }, /* surprised face */
};

/* Decodes one UTF-8 sequence. Returns the code point (-1 if malformed) and
 * the number of bytes consumed (>= 1, never past a NUL) in *len. */
static int utf8_decode(const char* text, int* len) {
    const unsigned char* p = (const unsigned char*)text;
    int cp;
    int n;
    int i;

    if (p[0] < 0x80) {
        *len = 1;
        return p[0];
    }
    if ((p[0] & 0xE0) == 0xC0) {
        n = 2;
        cp = p[0] & 0x1F;
    } else if ((p[0] & 0xF0) == 0xE0) {
        n = 3;
        cp = p[0] & 0x0F;
    } else if ((p[0] & 0xF8) == 0xF0) {
        n = 4;
        cp = p[0] & 0x07;
    } else {
        *len = 1;
        return -1;
    }
    for (i = 1; i < n; i++) {
        if ((p[i] & 0xC0) != 0x80) {
            *len = i;
            return -1;
        }
        cp = (cp << 6) | (p[i] & 0x3F);
    }
    *len = n;
    return cp;
}

/* Code point -> game code, -1 when the font has no such glyph, MAP_IGNORE for
 * invisible code points. */
static int codepoint_to_game(int cp) {
    int i;

    if (cp < 0) {
        return -1;
    }
    if (cp < 0x80) {
        return s_ascii_map[cp];
    }
    if (cp >= 0xA0 && cp < 0xC0) {
        return s_latin1_sym[cp - 0xA0];
    }
    if (cp >= 0xC0 && cp < 0xE0) {
        return s_latin1_upper[cp - 0xC0];
    }
    if (cp >= 0xE0 && cp <= 0xFF) {
        return s_latin1_lower[cp - 0xE0];
    }
    if ((cp >= 0xFE00 && cp <= 0xFE0F) || cp == 0x200B || cp == 0x200C || cp == 0x200D || cp == 0xFEFF) {
        return MAP_IGNORE;
    }
    for (i = 0; i < (int)(sizeof(s_symbol_map) / sizeof(s_symbol_map[0])); i++) {
        if (s_symbol_map[i].cp == cp) {
            return s_symbol_map[i].code;
        }
    }
    return -1;
}

/* Map a UTF-8 character from SDL_TEXTINPUT to an AC game character code.
 * Returns -1 for unmappable characters. */
int pc_utf8_to_game_code(const char* text) {
    int len;
    int code;

    if (text == NULL) {
        return -1;
    }
    code = codepoint_to_game(utf8_decode(text, &len));
    return code < 0 ? -1 : code;
}

int pc_typing_take_dropped(char* out, int size) {
    if (!s_dropped_pending) {
        return 0;
    }
    s_dropped_pending = 0;
    if (out != NULL && size > 0) {
        snprintf(out, size, "%s", s_dropped);
    }
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Editor state                                                              */
/* ------------------------------------------------------------------------- */

/* Any key the game reads through keybindings.ini held right now. */
static int game_keys_held(void) {
    const Uint8* keys = SDL_GetKeyboardState(NULL);
    const PCKeybindings* kb = &g_pc_keybindings;
    const PCInputCode codes[] = {
        kb->a, kb->b, kb->x, kb->y, kb->start, kb->z, kb->l, kb->r,
        kb->stick_up, kb->stick_down, kb->stick_left, kb->stick_right,
        kb->cstick_up, kb->cstick_down, kb->cstick_left, kb->cstick_right,
        kb->dpad_up, kb->dpad_down, kb->dpad_left, kb->dpad_right,
    };
    int i;

    if (keys == NULL) {
        return 0;
    }
    for (i = 0; i < (int)(sizeof(codes) / sizeof(codes[0])); i++) {
        PCInputCode c = codes[i];
        if (!(c & PC_INPUT_MOUSE_BIT) && c > 0 && c < SDL_NUM_SCANCODES && keys[c]) {
            return 1;
        }
    }
    return 0;
}

static void typing_mode_off(void) {
    g_pc_typing_mode = 0;
    SDL_StopTextInput();
    pc_typing_queue_clear();
}

/* Hand the keyboard back to the pad (and leave typing mode if the editor closed). */
static void release_keyboard(void) {
    s_release_wait = 0;
    g_pc_editor_active = 0;
    if (!g_pc_editor_open && g_pc_typing_mode) {
        typing_mode_off();
    }
}

void pc_typing_set_editor_state(int state) {
    int prev = s_editor_state;

    s_editor_state = state;
    if (state == PC_TYPING_EDITOR_ACCEPTING) {
        g_pc_editor_open = 1;
        g_pc_editor_active = 1;
        s_release_wait = 0;
        return;
    }

    g_pc_editor_open = (state == PC_TYPING_EDITOR_SUSPENDED);
    if (prev == PC_TYPING_EDITOR_ACCEPTING) {
        /* keys typed after the warning/close must not leak into the editor later */
        pc_typing_queue_clear();
    }
    if (!g_pc_editor_active) {
        if (!g_pc_editor_open && g_pc_typing_mode) {
            typing_mode_off();
        }
        return;
    }
    /* A key that was held while typing (Space, Enter, Left Shift...) would
     * reach the game as a fresh button press the moment the keyboard maps to
     * the pad again, instantly dismissing the warning. Wait for release. */
    if (g_pc_typing_mode && game_keys_held()) {
        if (!s_release_wait) {
            s_release_wait = 1;
            s_release_start = SDL_GetTicks();
        }
        return;
    }
    release_keyboard();
}

int pc_typing_editor_state(void) {
    return s_editor_state;
}

/* ------------------------------------------------------------------------- */
/* Events                                                                    */
/* ------------------------------------------------------------------------- */

static void record_dropped(const char* p, int n) {
    int i;

    if (n <= 0 || n >= (int)sizeof(s_dropped)) {
        return;
    }
    for (i = 0; i < n; i++) {
        s_dropped[i] = p[i];
    }
    s_dropped[n] = '\0';
    s_dropped_pending = 1;
}

void pc_typing_handle_event(const SDL_Event* event) {
    int accepting = g_pc_typing_mode && s_editor_state == PC_TYPING_EDITOR_ACCEPTING;

    if (event->type == SDL_KEYDOWN) {
        SDL_Keycode sym = event->key.keysym.sym;
        Uint16 mod = event->key.keysym.mod;
        int ctrl = (mod & KMOD_CTRL) && !(mod & KMOD_ALT);

        if (sym == SDLK_TAB && !event->key.repeat && g_pc_editor_open && !(mod & KMOD_ALT)) {
            g_pc_typing_mode ^= 1;
            pc_typing_queue_clear();
            if (g_pc_typing_mode) {
                SDL_StartTextInput();
            } else {
                SDL_StopTextInput();
                s_release_wait = 0;
                if (s_editor_state != PC_TYPING_EDITOR_ACCEPTING) {
                    g_pc_editor_active = 0;
                }
            }
            return;
        }

        if (accepting) {
            switch (sym) {
                case SDLK_BACKSPACE: pc_typing_queue_push(PC_TYPING_CMD_BACKSPACE); break;
                case SDLK_RETURN:
                case SDLK_KP_ENTER:
                    pc_typing_queue_push(ctrl ? PC_TYPING_CMD_FINISH : PC_TYPING_CMD_ENTER);
                    break;
                case SDLK_LEFT:      pc_typing_queue_push(PC_TYPING_CMD_LEFT); break;
                case SDLK_RIGHT:     pc_typing_queue_push(PC_TYPING_CMD_RIGHT); break;
                case SDLK_UP:        pc_typing_queue_push(PC_TYPING_CMD_UP); break;
                case SDLK_DOWN:      pc_typing_queue_push(PC_TYPING_CMD_DOWN); break;
                case SDLK_x:
                    if (ctrl) {
                        pc_typing_queue_push(PC_TYPING_CMD_EXCHANGE);
                    }
                    break;
                default: break;
            }
        }
    }

    if (event->type == SDL_TEXTINPUT && accepting) {
        const char* p = event->text.text;
        while (*p) {
            int n;
            int cp = utf8_decode(p, &n);
            int code = codepoint_to_game(cp);
            if (code >= 0) {
                pc_typing_queue_push(code);
            } else if (code == -1 && cp >= 0x20) {
                /* report only real characters; malformed bytes would be spoken as garbage */
                record_dropped(p, n);
            }
            p += n;
        }
    }
}

void pc_typing_update(void) {
    if (s_release_wait) {
        if (s_editor_state == PC_TYPING_EDITOR_ACCEPTING) {
            s_release_wait = 0;
        } else if (!g_pc_typing_mode || !game_keys_held() ||
                   SDL_GetTicks() - s_release_start > RELEASE_WAIT_MAX_MS) {
            release_keyboard();
        }
        return;
    }
    if (g_pc_typing_mode && !g_pc_editor_open) {
        g_pc_editor_active = 0;
        typing_mode_off();
    }
}

#endif /* KEYBOARD_TYPING */
