# Dialogue / Message Windows and Text Encoding — Research Report

Subsystem: dialogue windows (`mMsg`), choice menus (`mChoice`), font/charset (`mFont`), string ROM (`mString`), item and NPC names.
Repo: `C:/Users/<user>/ACGC-PC-Port` (32-bit MinGW GCC build; game code uses `#ifdef TARGET_PC`).
Build defines (pc/CMakeLists.txt:34-43): `TARGET_PC VERSION=0 F3DEX_GBI_2 NDEBUG BUGFIXES _LANGUAGE_C PC_ENHANCEMENTS KEYBOARD_TYPING`. `IMPROVEMENTS` is **not** defined.

I checked everything here against the source. I also checked the charset and the message data against the real US disc image in the repo root (`Animal Crossing (USA).iso`, GAFE01, a trimmed 27.5 MB image). I read it without changing anything: Python decoded the font atlas and the message archives in memory. Section 12 lists what that showed.

---

## 0. TL;DR (the things an implementer needs first)

* **One global window.** `mMsg_Window_c* w = mMsg_Get_base_window_p();` returns `&mMsg_window`, a static in `src/game/m_msg.c:20`. Choice menu: `&w->choice_window`, also returned by `mChoice_Get_base_window_p()`. The text buffer is `w->msg_data->text_buf.data` (`u8[1600]`), and its valid length is `w->msg_data->msg_len`. The message id is `w->msg_data->msg_no`, or `mMsg_Get_msg_num(w)`, which returns -1 if nothing is loaded. **`w->msg_no` is unused (always 0). Do not use it.**
* **Typewriter.** The characters on screen are `text_buf.data[w->start_text_cursor_idx .. w->end_text_cursor_idx)`. Skip control codes with `mFont_CodeSize_get()`.
* **State.** `w->main_index` uses this enum: `HIDE=0, APPEAR=1, NORMAL=2 (fully typed, waiting for A), CURSOL=3 (typing), DISAPPEAR=4, APPEAR_WAIT=5, WAIT=6 (temporarily hidden), DISAPPEAR_WAIT=7`.
* **Escape byte `0x7F` (CHAR_CONTROL_CODE).** It is followed by a code byte (0x00..0x7A = 123 codes), then 0..12 argument bytes. Total size per code: `mFont_CodeSize_get(p)` (table in `src/game/m_font_main.c_inc:42-166`). Byte `0x80` (CHAR_MESSAGE_TAG) is a 2-byte item that is always skipped; it never occurs in US data. Byte `0xCD` is newline.
* **Inserts are expanded lazily and in place.** A string insert such as player name, NPC name, catchphrase, free string or item is replaced inside `text_buf` only when the typewriter cursor reaches it (`src/game/m_msg_cursol.c_inc`). Text after the cursor still has raw codes. To speak a page as soon as it starts, run your own expander. The game's `mMsg_Copy*` functions are `extern` and work on any buffer, so you can call them on a 2-byte scratch buffer. See §10.3.
* **Charset.** Single-byte, Latin-1-like, with game-specific symbols. Section 2 has the full 256-entry table, checked against the actual font glyphs. Section 2.5 has a ready-to-paste C array.
* **Page structure in real data.** A page ends at `0x7F 0x04` (BUTTON: wait for A), usually followed by `0xCD 0x7F 0x02` (newline + CLEAR page). The message ends at `0x7F 0x00` (LAST: close window), `0x7F 0x01` (CONTINUE: load `continue_msg_no`) or `0x7F 0x58` (MSG_TIME_END: auto-close). A choice is `<SET_SELECT_STRING_n ids...> <BUTTON> <SET_SELECT_WINDOW> <SET_NEXT_MESSAGE_k...>`.
* **Recommended approach.** Poll once per frame, after `mMsg_Main` (`src/game/m_play.c:541`):
  * Track *segments*. A segment is the text between two "stop" codes; the stop-code ordinal does not change when inserts expand.
  * Speak segment k, using lookahead expansion, when the window is in CURSOL/APPEAR and the choice menu is hidden.
  * Check it against the game's own expanded text once the segment has finished typing.
  * Announce choice options when the menu opens, and the selection whenever `choice_window.selected_choice_idx` changes.
  * Optionally add a 1-line hook in `mMsg_LoadMsgData` so a new message load is always detected.

---

## 1. File map and architecture

| File | Role |
|---|---|
| `include/m_msg.h` | Window/data structs, state enums, status flags, all public `mMsg_*` APIs and macros |
| `include/m_msg_data.h` | `MSG_MAX 0x3F91` plus a few named message ids |
| `include/m_msg_enum.h` | 16k `#define MSG_n n` lines (no semantics) |
| `src/game/m_msg.c` | Statics `mMsg_data`/`mMsg_window` (lines 19-20), state dispatch tables (48-80), draw (82-96), `mMsg_ct`/`mMsg_Main`/`mMsg_Draw` (109-133). It #includes all the `.c_inc` files below |
| `src/game/m_msg_ctrl.c_inc` | `mMsg_Get_base_window_p` (1), request/priority helpers, `mMsg_Set_client_actor_p` (39, computes the nameplate), `mMsg_request_main_*`, `mMsg_Set_free_str*` (174-230), `mMsg_Set_item_str*` (232-257), `mMsg_Set_mail_str` (263), `mMsg_Get_msg_num` (326) |
| `src/game/m_msg_main.c_inc` | Code predicates (`mMsg_Check_LastCode_forData` etc.), `mMsg_Get_BodyParam` (283), `mMsg_LoadMsgData` (325), `mMsg_ChangeMsgData` (380), `mMsg_init` (403), `mMsg_Get_Length_String` (470), `mMsg_MoveDataCut` (553), and all `mMsg_Copy*` insert expanders (620-957) |
| `src/game/m_msg_cursol.c_inc` | Typewriter state CURSOL: per-control-code handlers (21-954), dispatch table (956-1098), main typewriter loop `mMsg_Main_Cursol_ControlCursol` (1100-1233), `mMsg_Main_Cursol` (1241), `mMsg_MainSetup_Cursol` (1252) |
| `src/game/m_msg_normal.c_inc` | State NORMAL (fully typed). A-press/advance logic (`mMsg_request_main_index_fromNormal`, 38-85), `mMsg_end_to_disappear` (28), `mMsg_MainSetup_Normal` (119) |
| `src/game/m_msg_appear.c_inc` | `mMsg_MainSetup_Appear` (30): **loads the message**, sets speaker and nameplate colours by sex |
| `m_msg_disappear*.c_inc`, `m_msg_appear_wait.c_inc`, `m_msg_wait.c_inc`, `m_msg_hide.c_inc` | The other states. Hide setup calls `mMsg_init` (a full reset) |
| `src/game/m_msg_draw_font.c_inc` | `mMsg_draw_font`: draws `[start_text_cursor_idx, end_text_cursor_idx)`, up to 4 lines |
| `src/game/m_msg_draw_window.c_inc` | Window body, nameplate (`mMsg_DrawWindowClientName`: `mNpc_GetNpcWorldName`), continue arrow |
| `src/game/m_msg_sound.c_inc` | Animalese voice (per-char `voice_array`), page SE, BGM/SE control codes, voice mode |
| `include/m_choice.h`, `src/game/m_choice.c` + `m_choice_*.c_inc` | Choice window (embedded in the msg window) |
| `include/m_font.h` | `CHAR_*` charset defines (14-271), `mFont_CONT_CODE_*` enum (285-413), attributes (416-428), `mFontChar`/`mFontSentence` |
| `src/game/m_font.c` | `mFont_UnintToString` (77), `mFont_char_save_data_check` (135), `mFont_small_to_capital` (139, case table) |
| `src/game/m_font_main.c_inc` | `mFont_cont_info_tbl` (42-166: size + attribute per code), `mFont_CodeSize_get` (168), `mFont_cont_attr_get` (193), sentence renderer (`mFontSentence_gppDraw_main` ~1052) |
| `include/m_string.h`, `include/m_string_data.h`, `src/game/m_string.c` | String ROM (`string_data.bin`) loader and string ids |
| `include/m_item_name.h`, `src/game/m_item_name.c` | `mIN_copy_name_str`, `mIN_get_item_article`, article enum |
| `src/game/m_name_table.c`, `include/m_name_table.h` | Item id typing macros (`ITEM_NAME_GET_TYPE` …), `mNT_check_unknown` |
| `src/game/m_npc.c` | NPC name APIs (3774-3960), `mNpc_GetWordEnding` (2051), `mNpc_GetNpcSex` (4098) |
| `src/game/m_editor_ovl.c` | On-screen keyboard tables (lines 19-131). Useful cross-check of the charset |
| `pc/src/pc_typing.c` | PC physical-keyboard → game-code map (UTF-8 → game). See §2.4 for its caveats |
| `pc/src/pc_text_draw.c` | PC UI text drawer. It uses the same font atlas but takes raw bytes (no table) |

**Where it runs:** `mMsg_Main(game)` is called only from `Game_play_move_fbdemo_not_move` in `src/game/m_play.c:541`. That happens only while `play->submenu.process_status == mSM_PROCESS_WAIT`, so the message state is frozen while a submenu is open. `mMsg_Draw` is called at `m_play.c:771`, and `mMsg_ct` at `m_play.c:491` (on each play-scene init, it calls `mMsg_init` and `mChoice_ct`). The play scene is active when `gamePT != NULL && gamePT->exec == play_main` (`include/game.h:79`, `src/game/m_play.c:466`).

**Who opens windows:** almost all NPC talk goes through `m_demo.c` talk handling. `mMsg_request_main_appear(msg_win, demo->current.actor, demo->data.talk.display_name, &window_color, msg_no, mDemo_MSG_PRIORITY=5)` is at `src/game/m_demo.c:443`. Event or system messages use `actor=NULL, show_name=FALSE` (`m_demo.c:658`). About 40 actor files call `mMsg_ChangeMsgData`, `mMsg_Set_free_str*`, etc. directly.

---

## 2. The 8-bit character encoding

### 2.1 Sources

* `include/m_font.h:14-271` defines a name for every byte (`CHAR_*`). That is the canonical table, but a few names are misleading (see 2.3).
* The **font atlas** `FONT_nes_tex_font1` (`src/data/font/FONT_nes_tex_font1.c`, 0x6000 bytes, I4, 192x256 = 16x16 cells of 12x16 px, cell = byte value) is loaded from `foresta.rel` offset `0x4E1A40` (`pc/src/pc_assets.c:14600`). I decoded it from the ISO and looked at every glyph. The table below follows the **glyph shapes**.
* `src/game/m_editor_ovl.c:19-131` holds the keyboard pages (letters/signs/marks) and the "ornament" table that cycles accent variants. It confirms the groupings, e.g. `0x18`/`0x8D` belong to the O/0 family.
* `src/game/m_font.c:139` (`mFont_small_to_capital`) holds 56 lower/upper pairs and confirms the case pairs.
* `src/game/m_msg_sound.c_inc:1-26` (`voice_array`) holds a phonetic class per byte, which corroborates the vowel families.

There is **no kana in the US font**. Bytes 0xD5-0xFF have blank glyphs. They appear only in untranslated Japanese leftover messages (0x1711, 0x1712, 0x17EB, 0x17EC) and in `l_no_name_npc_name` (`src/game/m_npc.c:155`).

### 2.2 Full table (byte → Unicode)

Glyph grid. Row = high nibble, column = low nibble:

| | _0 | _1 | _2 | _3 | _4 | _5 | _6 | _7 | _8 | _9 | _A | _B | _C | _D | _E | _F |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 0_ | ¡ | ¿ | Ä | À | Á | Â | Ã | Å | Ç | È | É | Ê | Ë | Ì | Í | Î |
| 1_ | Ï | Ð | Ñ | Ò | Ó | Ô | Õ | Ö | Ø | Ù | Ú | Û | Ü | ß | Þ | à |
| 2_ | (space) | ! | " | á | â | % | & | ' | ( | ) | ~ | ♥ | , | - | . | ♪ |
| 3_ | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | : | 💧 | < | = | > | ? |
| 4_ | @ | A | B | C | D | E | F | G | H | I | J | K | L | M | N | O |
| 5_ | P | Q | R | S | T | U | V | W | X | Y | Z | ã | 💢 | ä | å | _ |
| 6_ | ç | a | b | c | d | e | f | g | h | i | j | k | l | m | n | o |
| 7_ | p | q | r | s | t | u | v | w | x | y | z | è | é | ê | ë | **ESC (0x7F)** |
| 8_ | **TAG (0x80)** | ì | í | î | ï | · | ð | ñ | ò | ó | ô | õ | ö | ø | ù | ú |
| 9_ | — | û | ü | ý | ÿ | þ | Ý | ¦ | § | ª | º | ‖ | µ | ³ | ² | ¹ |
| A_ | ¯ | ¬ | Æ | æ | „ | » | « | ☀ | ☁ | ☂ | 🌀 | ☃ | (lines→) | (←lines) | / | ∞ |
| B_ | ○ | ✕ | □ | △ | + | ⚡ | ♂ | ♀ | ✿ | ★ | 💀 | 😮 | 😄 | 😢 | 😠 | 😃 |
| C_ | × | ÷ | 🔨 | 🎀 | ✉ | 💰 | 🐾 | 🐶 | 🐱 | 🐰 | 🐙 | 🐮 | 🐷 | **newline (0xCD)** | 🐟 | 🐞 |
| D_ | ; | # | (narrow space) | (wide space) | 🔑 | “ * | ” * | ‘ * | ’ * | Œ * | œ * | ᵉ * | ᵉʳ * | ʳᵉ * | \ * | (none) |
| E_ | (none) ×16 | | | | | | | | | | | | | | | |
| F_ | (none) ×16 | | | | | | | | | | | | | | | |

`*` 0xD5-0xDE are "EU-only" by the header comment (`m_font.h:227-237`). Their glyphs are blank in the US font, so they never render in GAFE01. Their meanings come from the `CHAR_*` names and only matter for a PAL build.

Detailed list. **ASCII-identical bytes** are 0x20-0x22, 0x25-0x29, 0x2C-0x2E, 0x30-0x3A, 0x3C-0x5A, 0x5F, 0x61-0x7A; each means the same as its ASCII code. **ASCII-different bytes** are 0x23, 0x24, 0x2A, 0x2B, 0x2F, 0x3B, 0x5B-0x5E, 0x60, 0x7B-0x7E. There is no `#`, `$`, `*`, `[`, `\`, `]`, `^`, `` ` ``, `{`, `|`, `}` at their ASCII positions.

| Byte | CHAR_ name (m_font.h) | Unicode | Notes / speech name |
|---|---|---|---|
| 00 | INVERT_EXCLAMATION | U+00A1 ¡ | |
| 01 | INVERT_QUESTIONMARK | U+00BF ¿ | |
| 02 | DIAERESIS_A | U+00C4 Ä | |
| 03 | GRAVE_A | U+00C0 À | |
| 04 | ACUTE_A | U+00C1 Á | |
| 05 | CIRCUMFLEX_A | U+00C2 Â | |
| 06 | TILDE_A | U+00C3 Ã | |
| 07 | ANGSTROM_A | U+00C5 Å | |
| 08 | CEDILLA | U+00C7 Ç | |
| 09 | GRAVE_E | U+00C8 È | |
| 0A | ACUTE_E | U+00C9 É | |
| 0B | CIRCUMFLEX_E | U+00CA Ê | |
| 0C | DIARESIS_E | U+00CB Ë | |
| 0D | GRAVE_I | U+00CC Ì | |
| 0E | ACUTE_I | U+00CD Í | |
| 0F | CIRCUMFLEX_I | U+00CE Î | |
| 10 | DIARESIS_I | U+00CF Ï | |
| 11 | ETH | U+00D0 Ð | |
| 12 | TILDE_N | U+00D1 Ñ | |
| 13 | GRAVE_O | U+00D2 Ò | |
| 14 | ACUTE_O | U+00D3 Ó | |
| 15 | CIRCUMFLEX_O | U+00D4 Ô | |
| 16 | TILDE_O | U+00D5 Õ | |
| 17 | DIARESIS_O | U+00D6 Ö | |
| 18 | **OE** | **U+00D8 Ø** | The glyph is O with a stroke. pc_typing maps U+00D8 to it. The editor ornament table groups it with `0`/`O`. **Not Œ.** |
| 19 | GRAVE_U | U+00D9 Ù | |
| 1A | ACUTE_U | U+00DA Ú | |
| 1B | CIRCUMFLEX_U | U+00DB Û | |
| 1C | DIARESIS_U | U+00DC Ü | |
| 1D | LOWER_BETA | U+00DF ß | |
| 1E | THORN | U+00DE Þ | |
| 1F | GRAVE_a | U+00E0 à | |
| 20 | SPACE | U+0020 | |
| 21 | EXCLAMATION | ! | |
| 22 | QUOTATION | " | |
| 23 | ACUTE_a | U+00E1 á | (ASCII '#') |
| 24 | CIRCUMFLEX_a | U+00E2 â | (ASCII '$') |
| 25 | PERCENT | % | |
| 26 | AMPERSAND | & | |
| 27 | APOSTROPHE | ' | |
| 28/29 | ( ) | ( ) | |
| 2A | TILDE | ~ | (ASCII '*') |
| 2B | SYMBOL_HEART | U+2665 ♥ | "heart". Used in US data ("dreams♥") |
| 2C | COMMA | , | |
| 2D | DASH | - | short hyphen |
| 2E | PERIOD | . | |
| 2F | SYMBOL_MUSIC_NOTE | U+266A ♪ | "music note". Used 73 times in US data |
| 30-39 | digits | 0-9 | |
| 3A | COLON | : | |
| 3B | SYMBOL_DROPLET | U+1F4A7 💧 | "sweat drop" (manga sweat). ASCII ';' position |
| 3C-3F | < = > ? | same | |
| 40 | AT_SIGN | @ | |
| 41-5A | A-Z | A-Z | |
| 5B | TILDE_a | U+00E3 ã | |
| 5C | SYMBOL_ANNOYED | U+1F4A2 💢 | Anger vein mark. "anger mark" |
| 5D | DIARESIS_a | U+00E4 ä | |
| 5E | ANGSTROM_a | U+00E5 å | |
| 5F | UNDERSCORE | _ | |
| 60 | LOWER_CEDILLA | U+00E7 ç | |
| 61-7A | a-z | a-z | |
| 7B | GRAVE_e | U+00E8 è | |
| 7C | ACUTE_e | U+00E9 é | |
| 7D | CIRCUMFLEX_e | U+00EA ê | |
| 7E | DIARESIS_e | U+00EB ë | |
| 7F | CONTROL_CODE | — | Escape. Never printed. See §3 |
| 80 | MESSAGE_TAG | — | 2-byte item (0x80 + 1 byte). Skipped by cursor and renderer. 0 occurrences in US data |
| 81 | GRAVE_i | U+00EC ì | |
| 82 | ACUTE_i | U+00ED í | |
| 83 | CIRCUMFLEX_i | U+00EE î | |
| 84 | DIARESIS_i | U+00EF ï | |
| 85 | INTERPUNCT | U+00B7 · | |
| 86 | LOWER_ETH | U+00F0 ð | |
| 87 | TILDE_n | U+00F1 ñ | |
| 88 | GRAVE_o | U+00F2 ò | |
| 89 | ACUTE_o | U+00F3 ó | |
| 8A | CIRCUMFLEX_o | U+00F4 ô | |
| 8B | TILDE_o | U+00F5 õ | |
| 8C | DIARESIS_o | U+00F6 ö | |
| 8D | **oe** | **U+00F8 ø** | o with a stroke (pc_typing maps U+00F8 here) |
| 8E | GRAVE_u | U+00F9 ù | |
| 8F | ACUTE_u | U+00FA ú | |
| 90 | **HYPHEN** | **U+2014 —** | A long bar, 10 px wide vs 7 px for 0x2D. It is the JP long-vowel "ー" slot. The keyboard offers both. Speak as a dash or pause |
| 91 | CIRCUMFLEX_u | U+00FB û | |
| 92 | DIARESIS_u | U+00FC ü | |
| 93 | ACUTE_y | U+00FD ý | |
| 94 | DIARESIS_y | U+00FF ÿ | |
| 95 | LOWER_THORN | U+00FE þ | |
| 96 | ACUTE_Y | U+00DD Ý | |
| 97 | BROKEN_BAR | U+00A6 ¦ | |
| 98 | SILCROW | U+00A7 § | |
| 99 | FEMININE_ORDINAL | U+00AA ª | |
| 9A | MASCULINE_ORDINAL | U+00BA º | |
| 9B | DOUBLE_VERTICAL_BAR | U+2016 ‖ | |
| 9C | LATIN_MU | U+00B5 µ | |
| 9D | SUPERSCRIPT_THREE | U+00B3 ³ | |
| 9E | SUPERSCRIPT_TWO | U+00B2 ² | |
| 9F | SUPRESCRIPT_ONE | U+00B9 ¹ | |
| A0 | MACRON_SYMBOL | U+00AF ¯ | |
| A1 | LOGICAL_NEGATION | U+00AC ¬ | |
| A2 | ASH | U+00C6 Æ | |
| A3 | LOWER_ASH | U+00E6 æ | |
| A4 | INVERT_QUOTATION | U+201E „ | Low double quote. Ornament-paired with 0x22 |
| A5 | GUILLEMET_OPEN | **U+00BB »** | The glyph points right. In US data it is used as the *closing* mark (`«item»`) |
| A6 | GUILLEMET_CLOSE | **U+00AB «** | The glyph points left. Used as the *opening* mark |
| A7 | SYMBOL_SUN | U+2600 ☀ | "sun" |
| A8 | SYMBOL_CLOUD | U+2601 ☁ | "cloud" |
| A9 | SYMBOL_UMBRELLA | U+2602 ☂ | "umbrella" |
| AA | SYMBOL_WIND | U+1F300 🌀 | Swirl glyph. "wind" (Unicode choice approximate) |
| AB | SYMBOL_SNOWMAN | U+2603 ☃ | "snowman". US text uses it as an emote wrapper ("☃sigh☃") |
| AC | LINES_CONVERGE_RIGHT | (no equivalent) | Manga emphasis lines converging to the right. Speak nothing or "lines" |
| AD | LINES_CONVERGE_LEFT | (no equivalent) | Mirror of AC |
| AE | FORWARD_SLASH | / | The real slash ("24/7", "and/or") |
| AF | INFINITY | U+221E ∞ | |
| B0 | CIRCLE | U+25CB ○ | |
| B1 | CROSS | U+2715 ✕ | |
| B2 | SQUARE | U+25A1 □ | |
| B3 | TRIANGLE | U+25B3 △ | |
| B4 | PLUS | + | The real plus |
| B5 | SYMBOL_LIGTNING | U+26A1 ⚡ | |
| B6 | MARS_SYMBOL | U+2642 ♂ | |
| B7 | VENUS_SYMBOL | U+2640 ♀ | |
| B8 | SYMBOL_FLOWER | U+273F ✿ | |
| B9 | SYMBOL_STAR | U+2605 ★ | |
| BA | SYMBOL_SKULL | U+1F480 💀 | |
| BB | SYMBOL_SURPRISE | U+1F62E 😮 | Round open mouth |
| BC | SYMBOL_HAPPY | U+1F604 😄 | |
| BD | SYMBOL_SAD | U+1F622 😢 | Glyph: eyebrows slant down to the outside, frown |
| BE | SYMBOL_ANGRY | U+1F620 😠 | Glyph: eyebrows slant inward |
| BF | SYMBOL_SMILE | U+1F603 😃 | Big open smile |
| C0 | DIMENSION_SIGN | U+00D7 × | |
| C1 | OBELUS_SIGN | U+00F7 ÷ | |
| C2 | SYMBOL_HAMMER | U+1F528 🔨 | (glyph shape uncertain: hammer or mallet) |
| C3 | SYMBOL_RIBBON | U+1F380 🎀 | Bow |
| C4 | SYMBOL_MAIL | U+2709 ✉ | |
| C5 | SYMBOL_MONEY | U+1F4B0 💰 | Money bag |
| C6 | SYMBOL_PAW | U+1F43E 🐾 | |
| C7 | SYMBOL_SQUIRREL | U+1F436 🐶 **(uncertain)** | Square ears, wide face. Dog (or bear). Not obviously a squirrel |
| C8 | SYMBOL_CAT | U+1F431 🐱 | Pointed ears |
| C9 | SYMBOL_RABBIT | U+1F430 🐰 | Long ears |
| CA | SYMBOL_OCTOPUS | U+1F419 🐙 **(uncertain)** | Round, no ears. Octopus, bird or frog |
| CB | SYMBOL_COW | U+1F42E 🐮 | Horns |
| CC | SYMBOL_PIG | U+1F437 🐷 | Snout |
| CD | NEW_LINE | U+000A | Line break. The glyph slot holds a mug-like icon that is never drawn in messages (`mFont_SENTENCE_SKIP_DRAW_NEW_LINE`) |
| CE | SYMBOL_FISH | U+1F41F 🐟 | |
| CF | SYMBOL_BUG | U+1F41E 🐞 | Beetle with antennae |
| D0 | SEMICOLON | ; | The real semicolon (15 uses) |
| D1 | HASHTAG | # | |
| D2 | SPACE_2 | space | Short space |
| D3 | SPACE_3 | space | Wide space. The editor treats it specially (`m_editor_ovl.c:477`) |
| D4 | SYMBOL_KEY | U+1F511 🔑 | |
| D5 | LEFT_QUOTATION | U+201C “ | EU only, blank in US |
| D6 | RIGHT_QUOTATION | U+201D ” | EU only |
| D7 | LEFT_APOSTROPHE | U+2018 ‘ | EU only |
| D8 | RIGHT_APOSTROPHE | U+2019 ’ | EU only |
| D9 | ETHEL | U+0152 Œ | EU only ("ethel" is the name of œ) |
| DA | LOWER_ETHEL | U+0153 œ | EU only |
| DB | ORDINAL_e | ᵉ | EU only (French ordinal) |
| DC | ORDINAL_er | ᵉʳ | EU only |
| DD | ORDINAL_re | ʳᵉ | EU only |
| DE | BACKSLASH | \ | EU only |
| DF-FF | CHAR_223..CHAR_255 | (none) | Unused in US. They are kana in JP leftovers. Drop them |

### 2.3 Discrepancies between `m_font.h` names and the real glyphs

1. `CHAR_OE` (0x18) / `CHAR_oe` (0x8D) are **Ø / ø**, not Œ/œ. (Œ/œ are 0xD9/0xDA, EU only.)
2. `CHAR_GUILLEMET_OPEN` (0xA5) is shaped **»**, and `CHAR_GUILLEMET_CLOSE` (0xA6) is shaped **«**. US data writes `«…»` as `A6 … A5`.
3. `CHAR_HYPHEN` (0x90) is a **long dash** (JP "ー"). `CHAR_DASH` (0x2D) is the normal hyphen.
4. `CHAR_SYMBOL_ANNOYED` (0x5C) is the manga **anger-vein mark 💢**.
5. `CHAR_SYMBOL_SQUIRREL` (0xC7) looks like a dog/bear face. `CHAR_SYMBOL_OCTOPUS` (0xCA) is an earless round face. Both are uncertain. They never occur in US scripted text, only in player-typed text.
6. `CHAR_INVERT_QUOTATION` (0xA4) is the **low double quote „**.

### 2.4 `pc/src/pc_typing.c` caveat (do not use it as a reverse table)

`pc_utf8_to_game_code()` (pc_typing.c:37-97) uses an *identity* ASCII map. ASCII `*` becomes game 0x2A, which is **~**. `+` becomes 0x2B **♥**. `/` becomes 0x2F **♪**. `;` becomes 0x3B **💧**. `\` becomes 0x5C **💢**. `#`, `$`, `[`, `]`, `^`, `` ` ``, `{`, `|`, `}`, `~` map to -1. Its Latin-1 block (U+00C0..U+00FF) is correct, and it maps U+00D8/U+00F8 to `CHAR_OE`/`CHAR_oe`, which confirms Ø/ø. So pc_typing is reliable for accented letters only. Real ASCII-like targets would be: `/` → 0xAE, `+` → 0xB4, `;` → 0xD0, `#` → 0xD1, `\` → 0xDE (EU).

### 2.5 Ready-to-paste C tables

UTF-8 encoded as `\x` escapes, so the C file encoding does not matter. An empty string means "emit nothing". 0xCD maps to `"\n"`. Turn it into a space for speech.

```c
/* game byte -> UTF-8. 0x7F (escape) and 0x80 (tag) must be handled before lookup. */
static const char* const pc_acc_char_utf8[256] = {
    /* 00 */ "\xC2\xA1", "\xC2\xBF", "\xC3\x84", "\xC3\x80", "\xC3\x81", "\xC3\x82", "\xC3\x83", "\xC3\x85", "\xC3\x87", "\xC3\x88", "\xC3\x89", "\xC3\x8A", "\xC3\x8B", "\xC3\x8C", "\xC3\x8D", "\xC3\x8E",
    /* 10 */ "\xC3\x8F", "\xC3\x90", "\xC3\x91", "\xC3\x92", "\xC3\x93", "\xC3\x94", "\xC3\x95", "\xC3\x96", "\xC3\x98", "\xC3\x99", "\xC3\x9A", "\xC3\x9B", "\xC3\x9C", "\xC3\x9F", "\xC3\x9E", "\xC3\xA0",
    /* 20 */ " ", "!", "\"", "\xC3\xA1", "\xC3\xA2", "%", "&", "'", "(", ")", "~", "\xE2\x99\xA5", ",", "-", ".", "\xE2\x99\xAA",
    /* 30 */ "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", ":", "\xF0\x9F\x92\xA7", "<", "=", ">", "?",
    /* 40 */ "@", "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M", "N", "O",
    /* 50 */ "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z", "\xC3\xA3", "\xF0\x9F\x92\xA2", "\xC3\xA4", "\xC3\xA5", "_",
    /* 60 */ "\xC3\xA7", "a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l", "m", "n", "o",
    /* 70 */ "p", "q", "r", "s", "t", "u", "v", "w", "x", "y", "z", "\xC3\xA8", "\xC3\xA9", "\xC3\xAA", "\xC3\xAB", "",
    /* 80 */ "", "\xC3\xAC", "\xC3\xAD", "\xC3\xAE", "\xC3\xAF", "\xC2\xB7", "\xC3\xB0", "\xC3\xB1", "\xC3\xB2", "\xC3\xB3", "\xC3\xB4", "\xC3\xB5", "\xC3\xB6", "\xC3\xB8", "\xC3\xB9", "\xC3\xBA",
    /* 90 */ "\xE2\x80\x94", "\xC3\xBB", "\xC3\xBC", "\xC3\xBD", "\xC3\xBF", "\xC3\xBE", "\xC3\x9D", "\xC2\xA6", "\xC2\xA7", "\xC2\xAA", "\xC2\xBA", "\xE2\x80\x96", "\xC2\xB5", "\xC2\xB3", "\xC2\xB2", "\xC2\xB9",
    /* A0 */ "\xC2\xAF", "\xC2\xAC", "\xC3\x86", "\xC3\xA6", "\xE2\x80\x9E", "\xC2\xBB", "\xC2\xAB", "\xE2\x98\x80", "\xE2\x98\x81", "\xE2\x98\x82", "\xF0\x9F\x8C\x80", "\xE2\x98\x83", "", "", "/", "\xE2\x88\x9E",
    /* B0 */ "\xE2\x97\x8B", "\xE2\x9C\x95", "\xE2\x96\xA1", "\xE2\x96\xB3", "+", "\xE2\x9A\xA1", "\xE2\x99\x82", "\xE2\x99\x80", "\xE2\x9C\xBF", "\xE2\x98\x85", "\xF0\x9F\x92\x80", "\xF0\x9F\x98\xAE", "\xF0\x9F\x98\x84", "\xF0\x9F\x98\xA2", "\xF0\x9F\x98\xA0", "\xF0\x9F\x98\x83",
    /* C0 */ "\xC3\x97", "\xC3\xB7", "\xF0\x9F\x94\xA8", "\xF0\x9F\x8E\x80", "\xE2\x9C\x89", "\xF0\x9F\x92\xB0", "\xF0\x9F\x90\xBE", "\xF0\x9F\x90\xB6", "\xF0\x9F\x90\xB1", "\xF0\x9F\x90\xB0", "\xF0\x9F\x90\x99", "\xF0\x9F\x90\xAE", "\xF0\x9F\x90\xB7", "\n", "\xF0\x9F\x90\x9F", "\xF0\x9F\x90\x9E",
    /* D0 */ ";", "#", " ", " ", "\xF0\x9F\x94\x91", "\xE2\x80\x9C", "\xE2\x80\x9D", "\xE2\x80\x98", "\xE2\x80\x99", "\xC5\x92", "\xC5\x93", "\xE1\xB5\x89", "\xE1\xB5\x89\xCA\xB3", "\xCA\xB3\xE1\xB5\x89", "\\", "",
    /* E0 */ "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "",
    /* F0 */ "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "",
};

/* Optional words for symbol glyphs (verbose mode or character-by-character review).
 * NULL = use pc_acc_char_utf8. SAPI usually cannot read emoji, and NVDA reads many but not all,
 * so a word table is safer for speech. */
static const char* const pc_acc_char_speech[256] = {
    [0x2B] = "heart", [0x2F] = "music note", [0x3B] = "sweat drop", [0x5C] = "anger mark",
    [0x85] = "dot", [0x90] = "dash", [0x97] = "broken bar", [0x98] = "section sign", [0x9B] = "double bar",
    [0xA4] = "low quote", [0xA7] = "sun", [0xA8] = "cloud", [0xA9] = "umbrella", [0xAA] = "wind swirl",
    [0xAB] = "snowman", [0xAC] = "lines right", [0xAD] = "lines left", [0xAF] = "infinity",
    [0xB0] = "circle", [0xB1] = "cross", [0xB2] = "square", [0xB3] = "triangle", [0xB5] = "lightning",
    [0xB6] = "male sign", [0xB7] = "female sign", [0xB8] = "flower", [0xB9] = "star", [0xBA] = "skull",
    [0xBB] = "surprised face", [0xBC] = "happy face", [0xBD] = "sad face", [0xBE] = "angry face",
    [0xBF] = "grinning face", [0xC0] = "times", [0xC1] = "divided by", [0xC2] = "hammer", [0xC3] = "ribbon",
    [0xC4] = "letter", [0xC5] = "money bag", [0xC6] = "paw print", [0xC7] = "dog face", [0xC8] = "cat face",
    [0xC9] = "rabbit face", [0xCA] = "octopus", [0xCB] = "cow face", [0xCC] = "pig face",
    [0xCE] = "fish", [0xCF] = "bug", [0xD4] = "key",
};
```

Recommended speech normalisation for dialogue:
* Newline (0xCD): output a space. Lines wrap mid-sentence.
* Collapse runs of spaces.
* Trim the result.
* Pass ♥ and ♪ through (NVDA reads them) or replace them with words, as a user option.
* `0xD2`/`0xD3`: space.
* Unknown or blank bytes: drop.
* String fields are padded with **0x20**. Also strip trailing **0x00** in name fields. Byte 0x00 is a real glyph (¡), but uninitialized name buffers can contain zeros. `l_no_name_npc_name` = `{0xD4,0x8E,0xA6,0x90,0x85,0x42,0,0}` is the untranslated JP "no name". When a decoded speaker name equals it, speak "unknown".

---

## 3. Message control codes

### 3.1 Encoding rules

* A control code is `0x7F <code> [args…]`. Total byte size = `mFont_cont_info_tbl[code].size` (`src/game/m_font_main.c_inc:42-166`). Codes outside 0..0x7A have size 2. Use `extern int mFont_CodeSize_get(u8* str)` (`m_font_main.c_inc:168`): it returns 1 for an ordinary char, 2 for 0x80 TAG, and the table size for 0x7F. Never hand-roll the sizes.
* 16-bit args (message numbers, select-string ids) are **big-endian**: `(data[i+2] << 8) | data[i+3]`. They are byte data, so no PC byteswap is needed.
* The cursor dispatcher is `mMsg_Main_Cursol_Proc_ControlCursol` (`src/game/m_msg_cursol.c_inc:956-1098`). Each handler returns `mMsg_RESULT_VOID=0` (keep typing in the same frame), `mMsg_RESULT_FALSE=1` (stop: go to NORMAL), or `mMsg_RESULT_TRUE=2` (stop this frame, stay in CURSOL).
* The renderer interprets only the attribute SENTENCE codes (0x52, 0x53, 0x5A, 0x67) and CHARACTER codes (0x50, 0x54) (`m_font_main.c_inc` ~1052-1087). It skips all others.
* `mFont_cont_attr_get(code)` returns the attribute enum: `0, DEMO=1, STRING=2, 3, SENTENCE=4, CHARACTER=5, BGM=6, SE=7, AGB_DUMMY=8` (`m_font.h:416-428`). **Attribute STRING (2) = string insert.**

### 3.2 Full code table

"US#" is the number of occurrences across all 17,500 US messages (ISO scan). "Stop" marks codes that end a typing run. §10 treats those as segment boundaries.

| Hex | Enum (`mFont_CONT_CODE_`) | Size | Args (after 0x7F code) | Runtime meaning (cursor handler) | US# |
|---|---|---|---|---|---|
| 00 | LAST | 2 | — | **Stop / end of conversation.** 1-frame delay (TRUE, then FALSE); `end_text_cursor_idx` stays **on** the code. Goes to NORMAL. On A: DISAPPEAR, or idle if `IDLING_REQ` | 10064 |
| 01 | CONTINUE | 2 | — | **Stop / chain.** Like LAST. On A: `mMsg_ChangeMsgData(continue_msg_no)` (unless `continue_cancel_flag`), new message in CURSOL | 5809 |
| 02 | CLEAR | 2 | — | Page clear: `start_text_cursor_idx = end` (after the code), resets line colours, 20-frame timer. Returns TRUE. In data it nearly always comes right after a BUTTON + newline | 16638 |
| 03 | CURSOR_SET_TIME | 3 | t | Pause: `cursor_timer = t*2` frames @60fps. Skipped if `cancel_flag` | 78072 |
| 04 | BUTTON | 2 | — | **Stop / wait for A.** First pass sets `LAST_DELAY` and returns TRUE (end = on code). Second pass advances past the code and returns FALSE → NORMAL (continue arrow). On A: back to CURSOL (page SE) | 19783 |
| 05 | COLOR | 5 | r g b | Colour of the current line (`font_color[now_display_line]`) | 2593 |
| 06 | ABLE_CANCEL | 2 | — | `cancelable_flag = TRUE`. A/B then skips the typewriter | 6 |
| 07 | UNABLE_CANCEL | 2 | — | `cancel_flag = cancelable_flag = FALSE` | 8 |
| 08 | SET_DEMO_ORDER_PLAYER | 5 | idx, u16 val | `mDemo_Set_OrderValue(mDemo_ORDER_PLAYER, idx, val)` | 29 |
| 09 | SET_DEMO_ORDER_NPC0 | 5 | idx, u16 val | Same, NPC0 (speaker animation/expression cues) | 31068 |
| 0A | SET_DEMO_ORDER_NPC1 | 5 | idx, u16 val | NPC1 | 3 |
| 0B | SET_DEMO_ORDER_NPC2 | 5 | idx, u16 val | NPC2 | 0 |
| 0C | SET_DEMO_ORDER_QUEST | 5 | idx, u16 val | Quest order (e.g. opens the birthday picker) | 2102 |
| 0D | SET_SELECT_WINDOW | 2 | — | **Stop / show choice.** end advances past the code; `mChoice_Change_request_main_index(..., APPEAR)`; returns TRUE. The cursor is frozen while the choice is not HIDE, plus a 3-tick `hide_choice_window_timer` | 1520 |
| 0E | SET_NEXT_MESSAGE_F | 4 | u16 msg | Unconditional: `continue_msg_no = msg` (0xFFFF means set `continue_cancel_flag`, so CONTINUE closes instead) | 729 |
| 0F-12 | SET_NEXT_MESSAGE_0..3 | 4 | u16 msg | Same, applied only if `mChoice_Get_ChoseNum() == n` | 1180/1176/290/138 |
| 13 | SET_NEXT_MESSAGE_RANDOM_2 | 6 | 2×u16 | Random continue msg | 183 |
| 14 | SET_NEXT_MESSAGE_RANDOM_3 | 8 | 3×u16 | | 203 |
| 15 | SET_NEXT_MESSAGE_RANDOM_4 | 10 | 4×u16 | | 57 |
| 16 | SET_SELECT_STRING_2 | 6 | 2×u16 select ids | Loads choice strings (`mChoice_Load_ChoseStringFromRom`) into the choice window via `mChoice_Set_choice_data` (`m_msg_cursol.c_inc:242-310`) | 951 |
| 17 | SET_SELECT_STRING_3 | 8 | 3×u16 | | 189 |
| 18 | SET_SELECT_STRING_4 | 10 | 4×u16 | | 198 |
| 19 | SET_FORCE_NEXT | 2 | — | `force_next = TRUE`: NORMAL auto-advances without A | 1576 |
| 1A | PUT_STRING_PLAYER_NAME | 2 | — | **Insert** player name. The game also inserts a `SET_COLOR_CHAR (75,95,155)` before it | 3707 |
| 1B | PUT_STRING_TALK_NAME | 2 | — | **Insert** speaker NPC name (`client_actor_p`) | 599 |
| 1C | PUT_STRING_TAIL | 2 | — | **Insert** speaker catchphrase | 10173 |
| 1D | PUT_STRING_YEAR | 2 | — | **Insert** year (RTC) | 25 |
| 1E | PUT_STRING_MONTH | 2 | — | **Insert** month name | 20 |
| 1F | PUT_STRING_WEEK | 2 | — | **Insert** weekday name | 7 |
| 20 | PUT_STRING_DAY | 2 | — | **Insert** ordinal day ("1st") | 19 |
| 21 | PUT_STRING_HOUR | 2 | — | **Insert** hour 1-12. Also sets `USE_AM` from the RTC hour | 73 |
| 22 | PUT_STRING_MIN | 2 | — | **Insert** minutes, 2 digits | 34 |
| 23 | PUT_STRING_SEC | 2 | — | **Insert** seconds | 14 |
| 24-2D | PUT_STRING_FREE0..9 | 2 | — | **Insert** `free_str[n]` (+ article). FREE1/2/5 may add a colour code | 474,541,579,117,235,130,112,146,92,36 |
| 2E | PUT_STRING_DETERMINATION | 2 | — | **Insert** the chosen choice text (`choice_window.data.determination_string`) | 81 |
| 2F | PUT_STRING_COUNTRY_NAME | 2 | — | **Insert** town name (+ JP "mura" string 0x1E4, which is empty in US) | 452 |
| 30 | PUT_STRING_RANDOM_NUMBER_2 | 2 | — | **Insert** random 0-99 (`get_random_timer`) | 59 |
| 31-35 | PUT_STRING_ITEM0..4 | 2 | — | **Insert** `item_str[n]` (+ article) | 727,261,214,162,121 |
| 36-3F | PUT_STRING_FREE10..19 | 2 | — | **Insert** `free_str[10..19]` (+ article) | 128,12,283,74,5,156,28,11,36,208 |
| 40 | PUT_STRING_MAIL | 2 | — | **Insert** `mail_str[0]` (up to 132 bytes, may contain newlines) | 1 |
| 41-4A | SET_PLAYER_DESTINY0..9 | 2 | — | `mDemo_Set_change_player_destiny(n)` (fortune: 0 normal, 1 popular, 2 unpopular, 3 bad luck, 4 money luck, 5 goods luck) | 33,1,5,2,2,2,0… |
| 4B-4F | SET_MESSAGE_CONTENTS_NORMAL/ANGRY/SAD/FUN/SLEEPY | 2 | — | Voice mood (`mMsg_sound_MessageStatus`). **Could be announced as tone** | 28,54,65,218,30 |
| 50 | SET_COLOR_CHAR | 6 | r g b count | Colours the next `count` chars (keyword highlight) | 2131 |
| 51 | SOUND_CUT | 3 | flag | flag≠0 clears `SOUND_CUT`, 0 sets it (voice cut) | 88 |
| 52 | SET_LINE_OFFSET | 3 | b | y offset = b-128 (render) | 305 |
| 53 | SET_LINE_TYPE | 3 | b | 0 top / 1 center / 2 bottom (render) | 346 |
| 54 | SET_CHAR_SCALE | 3 | b | Next char scale b/32 (render) | 3076 |
| 55 | BUTTON2 | 2 | — | **Stop / wait for A**, like BUTTON but without the page-turn SE | 170 |
| 56 | BGM_MAKE | 4 | bgm(<9), stop(<3) | Start music | 22 |
| 57 | BGM_DELETE | 4 | bgm, stop | Stop music | 23 |
| 58 | MSG_TIME_END | 3 | t | **Stop / timed close.** `end_timer = ((t-1)<<2)+1` frames, no continue arrow; auto DISAPPEAR when it expires | 400 |
| 59 | SOUND_TRG_SYS | 3 | se(<7) | System SE | 250 |
| 5A | SET_LINE_SCALE | 3 | b | Line scale b/32 (render) | 303 |
| 5B | SOUND_NO_PAGE | 2 | — | Suppress the page-turn SE | 14 |
| 5C | VOICE_TRUE | 2 | — | Voice spec on (only for the Mamedanuki NPCs) | 161 |
| 5D | VOICE_FALSE | 2 | — | Voice spec off | 171 |
| 5E | SELECT_NO_B | 2 | — | `choice.no_b_flag`: B picks the last option | 308 |
| 5F | GIVE_OPEN | 2 | — | **Conditional wait** until a hand-over item exists (`Common_Get(clip).handOverItem_clip->master_actor`) | 0 |
| 60 | GIVE_CLOSE | 2 | — | **Conditional wait** until the hand-over item is gone | 8 |
| 61 | SET_MESSAGE_CONTENTS_GLOOMY | 2 | — | Voice mood | 0 |
| 62 | SELECT_NO_B_CLOSE | 2 | — | `no_b_flag` + `no_close_flag` | 14 |
| 63 | SET_NEXT_MESSAGE_RANDOM_SECTION | 6 | u16 base, u16 max | Random continue in [base,max] | 6 |
| 64,65 | AGB_DUMMY0/1 | 3 | 1 byte | GBA leftover, ignored | 0 |
| 66 | AGB_DUMMY2 | 4 | 2 bytes | ignored | 0 |
| 67 | SPACE | 3 | px | Horizontal gap of px pixels. **Treat as a space** | 6 |
| 68,69 | AGB_DUMMY3/4 | 2 | — | ignored | 0 |
| 6A | AGB_MALE_FEMALE_CHECK | 6 | u16 male, u16 female | Continue msg chosen by player gender | 9 |
| 6B,6C | AGB_DUMMY5/6 | 2 | — | ignored | 0 |
| 6D-70 | AGB_DUMMY7..10 | 3 | 1 byte | ignored | 0 |
| 71 | PUT_STRING_ISLAND_NAME | 2 | — | **Insert** island name | 10 |
| 72 | SET_CURSOR_JUST | 2 | — | `CURSOL_JUST` flag: no skip, no fast text (timed or lyric text) | 143 |
| 73 | CLR_CURSOR_JUST | 2 | — | clears it | 132 |
| 74 | CUT_ARTICLE | 2 | — | Next FREE/ITEM insert gets no article | 1097 |
| 75 | CAPITAL_LETTER | 2 | — | Capitalize the first char of the next insert (`mFont_small_to_capital`) | 125 |
| 76 | PUT_STRING_AM_PM | 2 | — | **Insert** "a.m."/"p.m." (string 1/2) from the `USE_AM` flag | 45 |
| 77,78 | SET_NEXT_MESSAGE_4/5 | 4 | u16 msg | Conditional on choice 4/5 | 19,18 |
| 79 | SET_SELECT_STRING_5 | 12 | 5×u16 | | 1 |
| 7A | SET_SELECT_STRING_6 | 14 | 6×u16 | | 18 |

**Stop codes (segment boundaries):** 0x00 LAST, 0x01 CONTINUE, 0x04 BUTTON, 0x0D SET_SELECT_WINDOW, 0x55 BUTTON2, 0x58 MSG_TIME_END, 0x5F GIVE_OPEN, 0x60 GIVE_CLOSE. (0x02 CLEAR and 0x03 pause also return TRUE, but they only pause; they are not semantic page ends.)

**String-insert codes (attribute STRING):** 0x1A-0x40, 0x71, 0x76. Each has a source:

| Code(s) | Source (exact) | Raw length | Copy function (all `extern`) |
|---|---|---|---|
| 1A player | `Common_Get(now_private)->player_ID.player_name` | 8 (PLAYER_NAME_LEN) | `mMsg_CopyPlayerName(u8* data, int idx, int len, u32 cap)` m_msg_main.c_inc:620 |
| 1B talk name | `mNpc_GetNpcWorldName(name, w->client_actor_p)` | 8 (ANIMAL_NAME_LEN) | `mMsg_CopyTalkName(ACTOR*, data, idx, len, cap)` :635 |
| 1C tail | `mNpc_GetWordEnding(actor)` → `npc->npc_info.animal->catchphrase` (or a JP default) | 10 (ANIMAL_CATCHPHRASE_LEN) | `mMsg_CopyTail(ACTOR*, …)` :658 |
| 1D-23 date/time | `Common_Get(time.rtc_time).{year,month,weekday,day,hour,min,sec}` → `mString_Load_*StringFromRom` | ≤15 | `mMsg_CopyYear/Month/Week/Day/Hour/Min/Sec(data, idx, len)` :674-749 |
| 24-2D, 36-3F free | `w->free_str[n]` (16) + article `w->free_str_article[n]` | 16 | `mMsg_CopyFree(w, n, data, idx, len, article /*mIN_ARTICLE_NUM = use stored*/, cap)` :751 |
| 2E determination | `w->choice_window.data.determination_string/len` | 16 | `mMsg_CopyDetermination(w, data, idx, len)` :818 |
| 2F town | `mLd_GetLandName()` = `Save_Get(land_info.name)` | 8 (LAND_NAME_SIZE) | `mMsg_CopyCountryName(data, idx, len, cap)` :828 |
| 30 random | `get_random_timer(0,100)%100` | ≤2 | `mMsg_CopyRamdomNumber2(data, idx, len)` :892 (non-deterministic) |
| 31-35 item | `w->item_str[n]` (16) + `w->item_str_article[n]` | 16 | `mMsg_CopyItem(w, n, data, idx, len, article, cap)` :904 |
| 40 mail | `w->mail_str[0]` (132, pre-wrapped with 0xCD) | 132 | `mMsg_CopyMail(w, 0, data, idx, len, cap)` :938 |
| 71 island | `Save_Get(island).name` | 8 (mISL_ISLAND_NAME_LEN) | `mMsg_CopyIslandName(data, idx, len, cap)` :862 |
| 76 am/pm | `mString_Load_StringFromRom(buf, 15, (w->status_flags & mMsg_STATUS_FLAG_USE_AM) ? 1 : 2)` → "a.m."/"p.m." | 15 | `mMsg_CopyAmPm(w, data, idx, len)` :878 |

Articles: `mString_Load_StringFromRom(buf, 16, mString_ARTICLE_START (0x737) + article)` where `mIN_ARTICLE_NONE=0, A=1 ("a"), AN=2 ("an"), THE=3 ("the"), SOME=4 ("some")` (ROM verified; string 0x737 itself is the placeholder "TRANSLATE" and is never used). The article plus a space goes **before** the free/item string.

Each Copy function uses `mMsg_MoveDataCut` (:553) to replace the 2-byte code with the string, in place, and returns the new total length. The caller in the cursor handler writes it back to `msg_data->msg_len`.

---

## 4. How a message is loaded and stored

* **Resources:** `message_data.bin` + `message_data_table.bin` (in `forest_2nd.arc`, ARAM). The table is a big-endian `u32[]` of *end* offsets. Message i occupies `[tbl[i-1], tbl[i])` (`[0, tbl[0])` for i=0). Table ROM starts: `JW_GetAramAddress(RESOURCE_MESSAGE_TABLE)` / `JW_GetAramAddress(RESOURCE_MESSAGE)`. They are cached in statics `Msg_table_rom_start`/`Msg_rom_start` (`m_msg.c:16-17`, set in `mMsg_aram_init2` :104). The same scheme serves `select_data*` (choice strings, `RESOURCE_SELECT(_TABLE)`), `string_data*` (`RESOURCE_STRING(_TABLE)`), and mail/ps/super data.
* `extern void mMsg_Get_BodyParam(u32 table_addr, u32 data_addr, int index, u32* addr, u32* size)` (`m_msg_main.c_inc:283-303`) does the lookup. **On PC** it byte-swaps the 16-word table chunk (`pc_bswap32_array`, :291-294).
* `static int mMsg_LoadMsgData(mMsg_Data_c* msg_data, int index, int cut)` (:325-378):
  1. `mFRm_set_msg_idx(index)`.
  2. `_JW_GetResourceAram` copies the 32-byte-aligned block into `msg_data->text_buf.data`, then shifts it to offset 0.
  3. **PC hack** (:353-366): for messages 12410 and 12620 (Kapp'n island arrival), the first `7F 04` becomes `7F 00`, which truncates the GBA page.
  4. Sets `msg_no = index`, `data_loaded = TRUE`, `msg_len = mMsg_Count_MsgData()` (bytes up to and including the first LAST/CONTINUE/MSG_TIME_END), and `cut`.
  * Callers: `mMsg_MainSetup_Appear` (`m_msg_appear.c_inc:34`) and `mMsg_ChangeMsgData` (`m_msg_main.c_inc:380`). `mMsg_ChangeMsgData` is called by NORMAL→CONTINUE handling and directly by about 40 actor files (e.g. `ac_quest_talk_init.c:1901`, `ac_haniwa_move.c_inc:373`, `m_soncho.c`). It resets `end_text_cursor_idx = 0`, calls `mMsg_Clear_CursolIndex` (start = end, line colours reset, `now_display_line = 0`) and sets a 20-frame timer.
* **Buffer:** `mMsg_Data_c mMsg_data` (static `m_msg.c:19`) is reached via `w->msg_data`. `text_buf.data[mMsg_MSG_BUF_SIZE=1600]`, growth is capped at `mMsg_MSG_BUF_MAX=1536`. Bytes beyond `msg_len` are garbage (DMA padding or old text). **Always bound scans by `msg_len`.** The largest US message is 1463 raw bytes (0x3A5E). A segment is at most 208 raw bytes, and at most 4-7 newline-separated lines per segment (the window shows `text_lines = mMsg_MAX_LINE = 4`).
* **Loading any message yourself** (for preview or history): use the same three calls with your own aligned buffer. Use `JW_GetAramAddress(RESOURCE_MESSAGE_TABLE/RESOURCE_MESSAGE)` (`include/jsyswrap.h`, enum at :54-71), then `mMsg_Get_BodyParam`, then `_JW_GetResourceAram(ALIGN_PREV(addr,32), buf, ALIGN_NEXT(ofs+size,32))`. It is synchronous on PC. Call it only on the game thread: both helpers use static scratch buffers.

---

## 5. Runtime state (verbatim definitions)

### 5.1 Constants and enums — `include/m_msg.h:15-103`

```c
#define mMsg_MSG_BUF_MAX 1536
#define mMsg_MSG_BUF_SIZE 1600
#define mMsg_FREE_STRING_LEN 16
#define mMsg_MAIL_STRING_LEN 132
#define mMsg_MAX_LINE 4
#define mMsg_BUTTON_TURN_TIME 60.0f

enum {
    mMsg_INDEX_HIDE,           /* 0 window closed (mMsg_init state) */
    mMsg_INDEX_APPEAR,         /* 1 zoom-in (18 frames); message already loaded */
    mMsg_INDEX_NORMAL,         /* 2 text fully typed for this run; waiting for A / timer / force_next */
    mMsg_INDEX_CURSOL,         /* 3 typewriter running (also: frozen while choice window visible) */
    mMsg_INDEX_DISAPPEAR,      /* 4 zoom-out then HIDE */
    mMsg_INDEX_APPEAR_WAIT,    /* 5 re-appear after WAIT (returns to saved CURSOL/NORMAL) */
    mMsg_INDEX_WAIT,           /* 6 hidden but alive (draw_flag = FALSE), e.g. during a submenu/cutscene */
    mMsg_INDEX_DISAPPEAR_WAIT, /* 7 zoom-out into WAIT */
    mMsg_INDEX_NUM
};
enum { mMsg_FREE_STR0 … mMsg_FREE_STR19, mMsg_FREE_STR_NUM /*20*/ };
enum { mMsg_ITEM_STR0 … mMsg_ITEM_STR4, mMsg_ITEM_STR_NUM /*5*/ };
enum { mMsg_MAIL_STR0, mMsg_MAIL_STR_NUM /*1*/ };
enum { mMsg_RESULT_VOID, mMsg_RESULT_FALSE, mMsg_RESULT_TRUE, mMsg_RESULT_NUM };

#define mMsg_STATUS_FLAG_SOUND_CUT (1 << 0)
#define mMsg_STATUS_FLAG_NO_SE_PAGE_OKURI (1 << 1)
#define mMsg_STATUS_FLAG_NO_ZOOMUP (1 << 2)
#define mMsg_STATUS_FLAG_LAST_DELAY (1 << 3)   /* 1-frame delay toggle used by stop codes */
#define mMsg_STATUS_FLAG_SPEC_VOICE (1 << 4)
#define mMsg_STATUS_FLAG_VOICE_ENTRY (1 << 5)
#define mMsg_STATUS_FLAG_IDLING_REQ (1 << 6)   /* at LAST: don't close, idle in NORMAL */
#define mMsg_STATUS_FLAG_IDLING_NOW (1 << 7)
#define mMsg_STATUS_FLAG_FAST_TEXT (1 << 8)    /* 2x typewriter (B held / PC: latched) */
#define mMsg_STATUS_FLAG_NOT_PAUSE_FRAME (1 << 9)
#define mMsg_STATUS_FLAG_UTTER (1 << 10)
#define mMsg_STATUS_FLAG_NO_ZOOMDOWN (1 << 11)
#define mMsg_STATUS_FLAG_VOICE_CLICK (1 << 12)
#define mMsg_STATUS_FLAG_VOICE_SILENT (1 << 13)
#define mMsg_STATUS_FLAG_CURSOL_JUST (1 << 14) /* no skip/fast text (timed text) */
#define mMsg_STATUS_FLAG_CUT_ARTICLE (1 << 15)
#define mMsg_STATUS_FLAG_CAPITALIZE (1 << 16)
#define mMsg_STATUS_FLAG_USE_AM (1 << 17)
#define mMsg_STATUS_FLAG_18 (1 << 18)
```

### 5.2 Structs — `include/m_msg.h:108-265` (verbatim; offset comments are from the GC build and partly wrong; access by name)

```c
typedef struct { int saved_main_index; } mMsg_MainAppearWait_Data_c;
typedef struct { int saved_main_index; } mMsg_MainDisappearWait_Data_c;
typedef struct { int last_main_index; } mMsg_MainWait_Data_c;
typedef union {
    mMsg_MainAppearWait_Data_c main_appear_wait;
    mMsg_MainDisappearWait_Data_c main_disappear_wait;
    mMsg_MainWait_Data_c main_wait;
    u64 align;
} mMsg_Main_Data_c;

typedef struct { ACTOR* speaker_actor; int msg_no; int name_shown_flag; rgba_t window_color; } mMsg_Request_MainAppear_Data_c;
typedef struct { int last_main_index; u32 setup_flag; } mMsg_Request_MainAppearWait_Data_c;
typedef struct { int wait_flag; } mMsg_Request_MainCursor_Data_c;
typedef struct { int last_main_index; } mMsg_Request_MainDisappearWait_Data_c;
typedef struct { int wait_flag; } mMsg_Request_MainNormal_Data_c;
typedef struct { int last_main_index; } mMsg_Request_MainWait_Data_c;
typedef union { /* the six request structs above */ u64 align; } mMsg_Request_Data_c;

typedef union { u8 data[mMsg_MSG_BUF_SIZE] ATTRIBUTE_ALIGN(32); u64 align; } mMsg_MsgBuf_c;

struct message_data_s {
    int data_loaded;
    int msg_no;          /* <-- current message id */
    int msg_len;         /* valid bytes (grows as inserts expand) */
    int cut;
    mMsg_MsgBuf_c text_buf;
};

struct message_window_s {
    /* 0x000 */ int data_loaded;          /* TRUE after a successful appear-load; FALSE after mMsg_init */
    /* 0x004 */ int msg_no;               /* UNUSED (always 0) */
    /* 0x008 */ int _008;
    /* 0x00C */ mMsg_Data_c* msg_data;    /* -> static mMsg_data */
    /* 0x010 */ f32 center_x;
    /* 0x014 */ f32 center_y;
    /* 0x018 */ f32 width;
    /* 0x01C */ f32 height;

    /* 0x020 */ ACTOR* client_actor_p;    /* speaker (may be NULL) */
    /* 0x024 */ int show_actor_name;      /* nameplate visible */
    /* 0x028 */ int client_name_len;      /* trimmed length of speaker name */
    /* 0x02C */ f32 nameplate_x;
    /* 0x030 */ f32 nameplate_y;

    /* 0x034 */ int show_continue_button; /* continue arrow drawn (NORMAL && end_timer==0) */

    /* 0x038 */ u8 free_str[mMsg_FREE_STR_NUM][mMsg_FREE_STRING_LEN];   /* 20 x 16, space padded */
    /* 0x178 */ int free_str_article[mMsg_FREE_STR_NUM];

    /* 0x1C8 */ u8 item_str[mMsg_ITEM_STR_NUM][mIN_ITEM_NAME_LEN];      /* 5 x 16, space padded */
    /* 0x218 */ int item_str_article[mMsg_ITEM_STR_NUM];

    /* 0x22C */ u8 mail_str[mMsg_MAIL_STR_NUM][mMsg_MAIL_STRING_LEN];   /* 1 x 132 */

    /* 0x2B0 */ rgba_t name_text_color;
    /* 0x2B4 */ rgba_t name_background_color;   /* blue-ish = male NPC, pink = female, green = other */

    /* 0x2B8 */ rgba_t window_background_color;
    /* 0x2BC */ rgba_t font_color[mMsg_MAX_LINE];

    /* 0x2CC */ rgba_t continue_button_color;

    /* 0x2D0 */ f32 font_scale_x;
    /* 0x2D4 */ f32 font_scale_y;

    /* 0x2D8 */ int _2D8;
    /* 0x2DC */ int _2DC;

    /* 0x2E0 */ int text_lines;            /* 4 */
    /* 0x2E4 */ int now_display_line;      /* line index the cursor is on (reset on CLEAR) */

    /* 0x2E8 */ mChoice_c choice_window;   /* <-- the choice menu */

    /* 0x3E8 */ int _3E8;

    /* 0x3EC */ f32 end_timer;             /* MSG_TIME_END countdown (frames) */
    /* 0x3EE */ s16 animal_voice_idx;
    /* 0x3F0 */ int voice_sfx_idx;
    /* 0x3F4 */ u8 voice_idx;
    /* 0x3F5 */ u8 voice2_idx;
    /* 0x3F6 */ u8 voice3_idx;
    /* 0x3F7 */ s8 hide_choice_window_timer;
    /* 0x3F8 */ u8 force_voice_enable_flag;
    /* 0x3FC */ int spec;
    /* 0x400 */ u8 free_str_color_idx[4];  /* [0..2] colour ids for FREE1/2/5; [3] = voice-entry flag (!) */
    /* 0x408 */ u8 _404[8]; // unused?
    /* 0x40C */ u32 status_flags;

    /* 0x410 */ f32 timer;                 /* appear/disappear animation timer */
    /* 0x414 */ f32 cursor_timer;          /* typewriter countdown (60fps frames; 2.0 per char) */
    /* 0x418 */ f32 continue_button_timer;

    /* 0x41C */ int start_text_cursor_idx; /* first byte of the visible page */
    /* 0x420 */ int end_text_cursor_idx;   /* one past last revealed byte (typewriter head) */
    /* 0x424 */ f32 window_scale;
    /* 0x428 */ f32 text_scale;

    /* 0x42C */ int requested_main_index;  /* -1 = none */
    /* 0x430 */ int requested_priority;    /* reset to 4 by every setup; normal requests use 5, forceoff 9 */

    /* 0x434 */ int main_index;            /* mMsg_INDEX_* */
    /* 0x438 */ int draw_flag;
    /* 0x43C */ int cancel_flag;           /* typewriter skip in progress */
    /* 0x440 */ int cancelable_flag;
    /* 0x444 */ int continue_msg_no;       /* next message for CONTINUE (0xFFFF/-1 = none) */
    /* 0x448 */ int continue_cancel_flag;
    /* 0x44C */ int force_next;
    /* 0x450 */ int lock_continue;         /* A does nothing while set (arrow hidden) */
    /* 0x454 */ u8 now_utter;              /* NPC voice playing this frame */

    /* 0x458 */ mMsg_Main_Data_c main_data;
    /* 0x460 */ mMsg_Request_Data_c request_data;
};
```

### 5.3 State machine (who moves `main_index`)

The request mechanism: `mMsg_Change_request_main_index(w, idx, prio)` succeeds only if `prio > w->requested_priority` (`m_msg_ctrl.c_inc:9-17`). The state's `MainSetup_*` runs inside `mMsg_MainSetup_Window` during the same `mMsg_Main` call and resets `requested_priority = 4`, `requested_main_index = -1`.

```
HIDE ──mMsg_request_main_appear(w, actor, show_name, &col, msg_no, prio)──► APPEAR
        MainSetup_Appear: mMsg_LoadMsgData; client_actor/nameplate; data_loaded=1; start=end=0
APPEAR ──18 frames (scale)──► CURSOL  (cursor_timer = 20)
CURSOL ──stop code returns FALSE (BUTTON/BUTTON2 2nd pass, LAST/CONTINUE/TIME_END 2nd pass)──► NORMAL
        (while choice != HIDE: cursor frozen, stays CURSOL)
NORMAL ──A/B trigger (PC: also D-pad) or force_next, and !lock_continue──►
        next byte = CONTINUE && !continue_cancel_flag → mMsg_ChangeMsgData(continue_msg_no) → CURSOL (page SE unless force_next/SELWIN-next/NO_SE)
        next = CONTINUE&&cancel | LAST | MSG_TIME_END → DISAPPEAR   (LAST && IDLING_REQ → stay NORMAL, set IDLING_NOW)
        otherwise (after BUTTON) → CURSOL (page SE)
NORMAL ──end_timer crosses 1.0 while next is MSG_TIME_END──► DISAPPEAR
DISAPPEAR ──18 frames──► HIDE   (MainSetup_Hide → mMsg_init(): data_loaded=0, msg_data->data_loaded=0, indices 0)
(not WAIT-series) ──mMsg_request_main_disappear_wait_type1/2 (only if choice HIDE)──► DISAPPEAR_WAIT ──► WAIT (draw_flag=0)
WAIT ──mMsg_request_main_appear_wait_type1/2──► APPEAR_WAIT ──► CURSOL or NORMAL (saved; setup_flag&1 clears page)
any ──mMsg_request_main_forceoff() (prio 9)──► HIDE
```

Relevant files and lines: `m_msg_normal.c_inc:38-85` (NORMAL decisions), `m_msg_appear.c_inc:30-89`, `m_msg_cursol.c_inc:1235-1272`, `m_msg_disappear.c_inc:18-49`, `m_msg_ctrl.c_inc:64-150`.

### 5.4 Typewriter mechanics — `mMsg_Main_Cursol_ControlCursol` (`m_msg_cursol.c_inc:1100-1233`)

* Each frame: `cursor_timer -= dt` (×2 with `FAST_TEXT`, set to 0 if `cancel_flag`). While `cursor_timer <= 0` and the choice is hidden, it consumes bytes from `end_text_cursor_idx`:
  * newline: `now_display_line++`.
  * 0x80: skip.
  * 0x7F: dispatch the handler (string inserts expand **here**).
  * normal char: `end_text_cursor_idx` advances, `cursor_timer += 2` (30 chars/s at 60fps). Animalese is triggered via `mMsg_sound_CodeVoice`.
* `cancel_flag` (set when A/B is pressed on an ABLE_CANCEL message) makes the loop run to the next stop code within one frame. It also skips pauses and voice.
* `PC_ENHANCEMENTS` (:1108-1113): B (trigger), or holding L/R/D-pad, latches `FAST_TEXT` for the rest of the run. `mMsg_Check_ScrollOrder` (`m_msg_normal.c_inc:1-7`) also accepts D-pad presses to advance.
* **Visible text:** `mMsg_draw_font` (`m_msg_draw_font.c_inc:1-118`) renders `[start_text_cursor_idx, end_text_cursor_idx)` line by line, at most `text_lines` (4) lines, stopping at LAST/CONTINUE/TIME_END.

---

## 6. Detection recipes (polling)

`w = mMsg_Get_base_window_p()`, `md = w->msg_data`, `ch = &w->choice_window`.

| Event | How to detect |
|---|---|
| Window open (any) | `w->main_index != mMsg_INDEX_HIDE && w->data_loaded && md->data_loaded` |
| Window visible | above, and `main_index` not in {WAIT, DISAPPEAR_WAIT} (`draw_flag` is FALSE in WAIT) |
| New conversation | transition from closed to open, i.e. `main_index` becomes APPEAR (MainSetup_Appear just loaded `md->msg_no`) |
| New message loaded (continue or actor change) | `md->msg_no != last_msg_no` **or** `w->end_text_cursor_idx < last_end_idx` (ChangeMsgData resets to 0). Most robust: the optional hook in `mMsg_LoadMsgData` (§10.1) |
| Page cleared | `w->start_text_cursor_idx` changed (CLEAR processed, or ChangeMsgData / appear_wait clear) |
| Typewriter progress | `w->end_text_cursor_idx - w->start_text_cursor_idx` (bytes incl. codes). Typing iff `main_index == CURSOL && ch->main_index == mChoice_MAIN_HIDE` and the next stop has not been reached |
| Run fully displayed | `main_index == NORMAL`. Also "effectively complete": `CURSOL && ch->main_index != HIDE` (choice shown) or CURSOL stalled on GIVE_OPEN/CLOSE |
| Waiting for A | `main_index == NORMAL && w->show_continue_button && !w->lock_continue && !w->force_next` (arrow visible). What A will do: look at `md->text_buf.data[w->end_text_cursor_idx]`: if `0x7F` followed by `0x01` it loads the next message (`w->continue_msg_no`); `0x00` closes; `0x58` is timed; anything else means more text in this message |
| Timed auto-close | `main_index == NORMAL && w->end_timer > 0` |
| Idle at end (NPC keeps window up) | `w->status_flags & mMsg_STATUS_FLAG_IDLING_NOW` (`mMsg_Check_idling_now(w)`) |
| Choice shown / interactive | `ch->main_index` in {APPEAR=1, NORMAL=2} (input only in NORMAL). `mChoice_check_main_normal(ch)` |
| Choice closed | `ch->main_index` becomes DISAPPEAR(3), then HIDE(0). Result: `ch->data.selected_choice_idx` (`mChoice_Get_ChoseNum`) |
| Window closing / closed | `main_index == DISAPPEAR`, then HIDE (state wiped by `mMsg_init`) |
| Temporarily hidden | `main_index` in {DISAPPEAR_WAIT, WAIT}. Text may change while hidden (actors call ChangeMsgData during WAIT), then APPEAR_WAIT |
| NPC voice playing | `mMsg_Check_NowUtter()` |

Convenience predicates (all `extern`): `mMsg_Check_MainNormal(w)`, `mMsg_Check_MainNormalContinue(w)` (NORMAL and next is CONTINUE), `mMsg_Check_MainHide(w)`, `mMsg_Check_MainDisappear(w)`, `mMsg_Check_main_wait(w)`, `mMsg_Check_not_series_main_wait(w)`, `mMsg_Get_msg_num(w)`.

---

## 7. The choice menu (`m_choice`)

### 7.1 Definitions — `include/m_choice.h` (verbatim)

```c
#define mChoice_CHOICE_STRING_LEN 16
#define mChoice_SELECT_STR_NUM 607
enum choice { mChoice_CHOICE0, … mChoice_CHOICE5, mChoice_CHOICE_NUM /*6*/ };
enum { mChoice_AUTOMOVE_STOPPED, mChoice_AUTOMOVE_INCREMENT_WAIT, mChoice_AUTOMOVE_INCREMENT,
       mChoice_AUTOMOVE_DECREMENT_WAIT, mChoice_AUTOMOVE_DECREMENT, mChoice_AUTOMOVE_NUM };
enum { mChoice_MAIN_HIDE, mChoice_MAIN_APPEAR, mChoice_MAIN_NORMAL, mChoice_MAIN_DISAPPEAR, mChoice_MAIN_INDEX_NUM };

struct choice_data_s {
    u8 strings[mChoice_CHOICE_NUM][mChoice_CHOICE_STRING_LEN]; /* NOT padded: use string_lens */
    int string_lens[mChoice_CHOICE_NUM];
    u8 determination_string[mChoice_CHOICE_STRING_LEN];         /* copy of chosen string */
    int determination_len;
    int choice_num;                                              /* number of options */
    int selected_choice_idx;                                     /* FINAL answer; -1 while open */
};

struct choice_s {
    /* 0x00 */ f32 center_x;  /* 0x04 */ f32 center_y;
    /* 0x08 */ f32 center_x_begin; /* 0x0C */ f32 center_y_begin;
    /* 0x10 */ f32 center_x_target; /* 0x14 */ f32 center_y_target;
    /* 0x18 */ rgba_t text_color; /* 0x1C */ f32 text_scale_x; /* 0x20 */ f32 text_scale_y;
    /* 0x24 */ f32 text_x; /* 0x28 */ f32 text_y;
    /* 0x2C */ f32 scale_x; /* 0x30 */ f32 scale_y;
    /* 0x34 */ mChoice_Data_c data;
    /* 0xC8 */ int selected_choice_idx;   /* LIVE cursor (0..choice_num-1) */
    /* 0xCC */ rgba_t selected_choice_text_color;
    /* 0xD0 */ rgba_t background_color;
    /* 0xD4 */ f32 _D4; /* 0xD8 */ f32 _D8;
    /* 0xDC */ f32 scale;
    /* 0xE0 */ int main_index;            /* mChoice_MAIN_* */
    /* 0xE4 */ int requested_main_index;
    /* 0xE8 */ int window_visible_flag;
    /* 0xEC */ int font_visible_flag;     /* TRUE only in NORMAL */
    /* 0xF0 */ int choice_automove_type;
    /* 0xF4 */ f32 choice_automove_timer;
    /* 0xF8 */ f32 timer;
    /* 0xFC */ u8 no_b_flag;              /* B selects the last option */
    /* 0xFD */ u8 no_close_flag;
};
```

### 7.2 Behaviour

* **Access:** `mChoice_c* ch = mChoice_Get_base_window_p();` (= `&mMsg_Get_base_window_p()->choice_window`, `src/game/m_choice_main.c_inc:1-3`). Per frame: `mChoice_Main(&mMsg_window.choice_window, game)`, right after the msg window in `mMsg_Main` (`m_msg.c:126-129`).
* **Strings are set** by `mChoice_Set_choice_data(ch, s0,l0, …, s5,l5)` (`m_choice_main.c_inc:85-113`). It resets `choice_num = 0`, then adds each non-NULL string. It copies only `mMsg_Get_Length_String(str, max_len)` bytes (trailing spaces trimmed) and sets `string_lens[i]`. Bytes after `string_lens[i]` are stale.
  * Message-driven sources: SET_SELECT_STRING_2..6 (0x16-0x18, 0x79, 0x7A) call `mChoice_Load_ChoseStringFromRom(ch, str, id, actor)` (:521-564; `select_data.bin` id < 607). That also expands PLAYER/TALK/TAIL/date/FREE/DETERMINATION/COUNTRY/RANDOM/ITEM/ISLAND/AMPM inserts (:367-519). No US select string contains control codes.
  * Direct actor sources: `ac_my_room_msg_ctrl.c_inc`, `ac_quest_manager.c`, `npc/ac_npc_p_sel2_talk.c_inc`, `npc/event/ac_ev_yomise_move.c_inc`.
  * Polling `ch->data` covers both.
* **Opening:** the SET_SELECT_WINDOW (0x0D) code requests APPEAR. `mChoice_MainSetup_Appear` (`m_choice_main_appear.c_inc:37-46`) sets `window_visible_flag`, calls `mChoice_Clear_ChoseNum` (data.selected = -1), plays SE `NA_SE_SENTAKU_OPEN`, and lays out the window. After 10.2 frames it moves to NORMAL (`font_visible_flag = TRUE`).
* **Input (NORMAL)** — `mChoice_Main_Normal_SetChoice` (`m_choice_main_normal.c_inc:10-127`):
  * Up/down on the stick, C-stick or D-pad moves `ch->selected_choice_idx`, with auto-repeat at 18 then 9 frames. It clamps to [0, choice_num-1] and does not wrap. It plays `NA_SE_CURSOL` on a successful move.
  * **A** confirms: `mChoice_determimation_set` copies `strings[idx]` into `determination_string` and sets `data.selected_choice_idx = idx`.
  * **B** confirms the last option only if `no_b_flag`.
  * Confirming moves to DISAPPEAR (10.2 frames), then HIDE (`mChoice_init` resets `selected_choice_idx = 0`).
* **Effect on msg:** the msg cursor is frozen while `ch->main_index != HIDE`, plus a 3-tick grace period (`hide_choice_window_timer`). After that, the cursor resumes and processes SET_NEXT_MESSAGE_k codes, which test `mChoice_Get_ChoseNum()`. Usually FORCENEXT then CONTINUE follow.
* In US data the sequence is always `…question? <SET_SELECT_STRING_n> [<SELECT_NO_B>] <BUTTON> <SET_SELECT_WINDOW> <SET_NEXT_MESSAGE_0..> <SET_FORCE_NEXT> <CONTINUE>`. All 1520 SELWIN follow a BUTTON directly, so the question waits for one A press before the menu pops up. 26 messages have text after SELWIN in the same message, often `<CLEAR><DETERMINATION>... I see.` (e.g. 0x854, 0x872, 0x88D, 0x9C8).

---

## 8. Speaker name (nameplate) and NPC name lookup

* The speaker is set at appear by `mMsg_Set_client_actor_p(w, actor, show_name)` (`m_msg_ctrl.c_inc:39-62`). It stores `client_actor_p` and `show_actor_name`, calls `mNpc_GetNpcWorldName(name, actor)`, then sets `client_name_len = mMsg_Get_Length_String(name, ANIMAL_NAME_LEN)`. The nameplate is drawn only if `show_actor_name` (`m_msg_draw_window.c_inc:86-89`). Its colour reflects `mNpc_GetNpcSex` (`m_msg_appear.c_inc:53-82`).
* **Get the speaker name:** `if (w->show_actor_name && w->client_actor_p) { u8 n[ANIMAL_NAME_LEN]; mNpc_GetNpcWorldName(n, w->client_actor_p); len = mMsg_Get_Length_String(n, 8); }`. This is exactly what the nameplate draws.
* NPC name APIs (`include/m_npc.h:417-425`, `src/game/m_npc.c`). All write `ANIMAL_NAME_LEN` = 8 bytes, space padded, in the game encoding:
  * `void mNpc_GetNpcWorldName(u8* dst, ACTOR* actor)` (m_npc.c:3921). By actor: villager via `npc_info.animal->id`, or event/mask/special NPC. The ghost has the special name "??????" (string 0x6D7).
  * `void mNpc_GetActorWorldName(u8* dst, mActor_name_t npc_id)` (:3897). By id: villagers from `npc_name_str_table.bin`, special NPCs from the string ROM (`l_sp_actor_name` table). Results are cached (`l_npc_name_cache`).
  * `u8* mNpc_GetNpcWorldNameP(mActor_name_t npc_id)` (:3907). Returns a pointer to a static buffer.
  * `void mNpc_GetNpcWorldNameAnm(u8* dst, AnmPersonalID_c* anm_id)` (:3850). For an `Animal_c`'s `id`.
  * `void mNpc_GetNpcWorldNameTableNo(u8* dst, mActor_name_t npc_id)` (:3805) and `void mNpc_LoadNpcNameString(u8* dst, u8 name_id)` (:3774). Raw villager table, `RESOURCE_NPC_NAME_STR_TABLE`, 8 bytes per name.
  * `u8* mNpc_GetWordEnding(ACTOR* actor)` (:2051). Catchphrase, 10 bytes (`Animal_c.catchphrase[ANIMAL_CATCHPHRASE_LEN]`, m_npc.h:205).
  * `int mNpc_GetNpcSex(ACTOR*)` (:4098).
  * Missing name: `l_no_name_npc_name` (JP bytes `D4 8E A6 90 85 42 00 00`). Missing catchphrase: `l_no_ending_npc_ending` (`D3 AF 9D 20`). Treat both as "none".
* Talking to a villager uses `demo->data.talk.display_name` as `show_name` (m_demo.c:443). System and event messages pass `NULL`/`FALSE`, so no speaker prefix.

---

## 9. Other name and string accessors

| What | Accessor | Type / length | Notes |
|---|---|---|---|
| Item name | `void mIN_copy_name_str(u8* dst, mActor_name_t item)` (`src/game/m_item_name.c:476`) | writes 16 bytes (`mIN_ITEM_NAME_LEN`), space padded | Handles `NAME_TYPE_ITEM1`, `FTR0`, `FTR1`, signboards; "unknown" for `mNT_check_unknown`. **For other name types (scenery ITEM0, structures, NPC ids) it writes nothing, so pre-fill `dst` with spaces.** `EMPTY_NO` gives all spaces. Tables are in RAM (`itemName_*`, `ftrName_table`, `ftrName2_table`), so no ARAM access and it is cheap |
| Item article | `int mIN_get_item_article(mActor_name_t item)` (:550) | `mIN_ARTICLE_NONE/A/AN/THE/SOME` = 0..4 | Article text = string `0x737 + art` ("a", "an", "the", "some") |
| Player name | `Common_Get(now_private)->player_ID.player_name` | `u8[8]` (PLAYER_NAME_LEN, `include/m_personal_id.h:17,21`) | `now_private` may be NULL outside play. Gender: `Common_Get(now_private)->gender` (`include/m_private.h:192`) |
| Town name | `u8* mLd_GetLandName()` (`src/game/m_land.c:212`) = `Save_Get(land_info.name)` | `u8[8]` (LAND_NAME_SIZE) | `mLd_GetLandNameStringAddMura(buf)` exists too (it adds the JP suffix; empty in US) |
| Island name | `Save_Get(island).name` (`include/m_island.h:71`) | `u8[8]` (mISL_ISLAND_NAME_LEN) | |
| Free / item strings set by actors | `w->free_str[0..19]` / `w->item_str[0..4]` + `*_article` | 16 each | Setters: `mMsg_Set_free_str(_cl)(_art)`, `mMsg_Set_item_str(_art)`, macros `mMsg_SET_FREE_STR(...)` etc. (`m_msg.h:347-366`) |
| Generic ROM string | `void mString_Load_StringFromRom(u8* dst, int dst_len, int str_no)` (`src/game/m_string.c:22`) | `str_no` < 0x7FF; space padded | Ids (`include/m_string_data.h`): AM=1 "a.m.", PM=2 "p.m.", WEEKDAY_START=9 (Sunday..Saturday), DAY_START=0x64E ("1st".."31st"), MONTH_START=0x66D (January..December), ARTICLE_START=0x737, 0x1E4 = "" (JP "mura"), 0x6D7 = "??????" |
| Number to digits | `int mFont_UnintToString(u8* str, int figure, u32 num, int figure_start, int left_cut, int fill_zero, int separator)` (`src/game/m_font.c:77`) | | Game-encoded digits; `separator` inserts commas |
| Choice string by id | `void mChoice_Load_ChoseStringFromRom(mChoice_c* ch, u8* dst16, int str_no, ACTOR* actor)` | 16, space padded, inserts expanded | `ch` is unused by the function, so it is safe for preview |
| Trimmed length | `int mMsg_Get_Length_String(u8* str, int str_len)` | | Strips trailing 0x20 only |
| Case | `u8 mFont_small_to_capital(u8 c)` | | 56 pairs |

All these strings use the game encoding from §2. Decode with `pc_acc_char_utf8` after trimming.

---

## 10. Recommended implementation

### 10.1 Where to run, and the optional hooks

1. **Per-frame poll (required).** Call `pc_access_msg_update()` once per frame from the access layer's main tick, guarded by `gamePT && gamePT->exec == play_main`. For exact ordering, add one hook right after `mMsg_Main(game);` in `src/game/m_play.c:541`:
   ```c
   mMsg_Main(game);
   #ifdef TARGET_PC
       { extern void pc_access_msg_update(GAME*); pc_access_msg_update(game); }
   #endif
   ```
   Polling from the general PC loop also works, because the state is static and frozen while submenus are open.
2. **Load hook (optional, recommended).** In `mMsg_LoadMsgData`, after `msg_data->cut = cut;` (`src/game/m_msg_main.c_inc:371`):
   ```c
   #ifdef TARGET_PC
       { extern void pc_access_msg_on_load(int msg_no); pc_access_msg_on_load(index); }
   #endif
   ```
   It just increments a `load_serial`. That catches a reload of the *same* message number, which polling sees only as `end_text_cursor_idx` dropping.
3. No other game-code hooks are needed. Add the new `pc/src/pc_access_*.c` files to the explicit PC source list in `pc/CMakeLists.txt` (around lines 269-300).

### 10.2 Segment model (why, and the algorithm)

**Why not use `start_text_cursor_idx` as the page id?**
* Many A-waits are *not* followed by CLEAR. Example (msg 0x48A): "...and some money.<A>⏎I'll give you a carpet." appends below the old lines.
* Inserts after the cursor expand later and shift every absolute index.

**Segment definition.** Segment k is the bytes between the (k-1)-th and the k-th **stop code** (0x00, 0x01, 0x04, 0x0D, 0x55, 0x58, 0x5F, 0x60). Inserted strings never contain 0x7F, so stop ordinals do not change when inserts expand.

"Passed stops" = stop codes with `idx + size <= end_text_cursor_idx`:
* BUTTON/BUTTON2: counted as passed only after their second pass, i.e. when NORMAL is entered.
* SELWIN: passed immediately.
* LAST/CONTINUE/TIME_END: never passed (end stays on them).

The segment being typed (or awaiting A) has index `passed`.

**Per-frame algorithm:**

```c
typedef struct {
    int active, msg_no, last_end, load_serial_seen;
    int spoken_segs;            /* segments [0, spoken_segs) already announced for this load */
    char spoken[16][512];       /* optional: text spoken per segment (for verification) */
    int  verified_segs;
    int  ch_main, ch_sel;       /* last choice state */
    ACTOR* last_speaker;
} PcAccMsg;

static int is_stop(u8 c) { return c==0x00||c==0x01||c==0x04||c==0x0D||c==0x55||c==0x58||c==0x5F||c==0x60; }

/* count stops fully passed by the cursor; also return byte range of segment `seg` */
static int acc_passed_stops(const u8* b, int len, int end_idx) {
    int i = 0, n = 0;
    while (i < len) {
        int sz = mFont_CodeSize_get((u8*)b + i);
        if (b[i] == 0x7F && is_stop(b[i + 1])) { if (i + sz <= end_idx) n++; else break; }
        i += sz;
    }
    return n;
}
static int acc_segment_range(const u8* b, int len, int seg, int* s, int* e) {
    int i = 0, k = 0; *s = 0;
    while (i < len) {
        int sz = mFont_CodeSize_get((u8*)b + i);
        if (b[i] == 0x7F && is_stop(b[i + 1])) {
            if (k == seg) { *e = i; return 1; }
            k++; *s = i + sz;
        }
        i += sz;
    }
    *e = len; return k == seg;   /* trailing segment without stop */
}

void pc_access_msg_update(GAME* game) {
    mMsg_Window_c* w = mMsg_Get_base_window_p();
    mMsg_Data_c* md = w->msg_data;
    mChoice_c* ch = &w->choice_window;
    if (w->main_index == mMsg_INDEX_HIDE || !w->data_loaded || !md || !md->data_loaded) {
        if (S.active) { /* closed: optional earcon "dialogue closed" */ }
        S.active = 0; S.ch_main = mChoice_MAIN_HIDE; return;
    }
    int newmsg = !S.active || md->msg_no != S.msg_no || w->end_text_cursor_idx < S.last_end
                 || S.load_serial_seen != g_load_serial;
    if (newmsg) { S.active = 1; S.msg_no = md->msg_no; S.spoken_segs = 0; S.verified_segs = 0;
                  S.load_serial_seen = g_load_serial; }
    S.last_end = w->end_text_cursor_idx;

    int typing_state = (w->main_index == mMsg_INDEX_CURSOL || w->main_index == mMsg_INDEX_APPEAR
                        || w->main_index == mMsg_INDEX_APPEAR_WAIT);
    if (ch->main_index == mChoice_MAIN_HIDE && typing_state) {
        int passed = acc_passed_stops(md->text_buf.data, md->msg_len, w->end_text_cursor_idx);
        while (S.spoken_segs <= passed) {           /* catch up; normally exactly one */
            char txt[1024]; acc_expand_segment(w, S.spoken_segs, txt, sizeof txt);  /* §10.3 */
            if (txt[0]) speak_dialogue(w, txt, /*interrupt*/1);   /* prefix speaker on first segment */
            S.spoken_segs++;
        }
    }
    /* optional verification: when main_index == NORMAL, decode the live (now expanded) segment
       `passed-1` (or `passed` for LAST/CONTINUE/TIME_END) and re-speak if it differs (random number,
       late-set free string). */
    acc_choice_update(w, ch);                       /* §10.4 */
}
```

Notes:
* In NORMAL (arrow showing) the A-press has not happened yet, so the *next* segment must not be spoken. That is why speaking is gated on CURSOL/APPEAR/APPEAR_WAIT. The transition NORMAL→A→CURSOL is always visible for at least one poll: setup happens in the same `mMsg_Main` call, and typing starts on the next frame.
* Speaking at APPEAR gives the lowest latency (about 300 ms before typing starts). The risk: an actor that sets a free string during the 18 appear frames. The verification step covers that. To be extra safe, speak at the first CURSOL frame instead.
* While the choice window is visible, do not speak post-SELWIN segments. They may contain `<DETERMINATION>`, which is only valid after the choice.
* WAIT/DISAPPEAR_WAIT: do not speak (window hidden). New text is picked up when APPEAR_WAIT/CURSOL resumes.
* Interrupt policy (Stardew Access style): a new dialogue segment interrupts. The choice-open announcement is queued so the question can finish. Choice cursor moves interrupt.

### 10.3 Expanding a segment (lookahead) using the game's own Copy functions

**The trick: isolated insert.** Put just the 2-byte code into a scratch buffer and call the matching `mMsg_Copy*` with `start_idx=0, len=2`. `mMsg_MoveDataCut` replaces the code with the string and returns its length. Article prefixing (CopyFree/CopyItem) and capitalisation behave exactly as in the game.

```c
static int acc_insert(mMsg_Window_c* w, u8 code, u8* out /* >= 256 */, int* cap, int* cut, int* am) {
    int c = *cap ? 1 : 0, n = 0;
    out[0] = CHAR_CONTROL_CODE; out[1] = code;
    switch (code) {
    case mFont_CONT_CODE_PUT_STRING_PLAYER_NAME: n = mMsg_CopyPlayerName(out, 0, 2, c); *cap = 0; break;
    case mFont_CONT_CODE_PUT_STRING_TALK_NAME:   n = mMsg_CopyTalkName(w->client_actor_p, out, 0, 2, c); *cap = 0; break;
    case mFont_CONT_CODE_PUT_STRING_TAIL:        n = mMsg_CopyTail(w->client_actor_p, out, 0, 2, c); *cap = 0; break;
    case mFont_CONT_CODE_PUT_STRING_YEAR:  n = mMsg_CopyYear(out, 0, 2); break;
    case mFont_CONT_CODE_PUT_STRING_MONTH: n = mMsg_CopyMonth(out, 0, 2); break;
    case mFont_CONT_CODE_PUT_STRING_WEEK:  n = mMsg_CopyWeek(out, 0, 2); break;
    case mFont_CONT_CODE_PUT_STRING_DAY:   n = mMsg_CopyDay(out, 0, 2); break;
    case mFont_CONT_CODE_PUT_STRING_HOUR:  *am = Common_Get(time.rtc_time.hour) < 12; n = mMsg_CopyHour(out, 0, 2); break;
    case mFont_CONT_CODE_PUT_STRING_MIN:   n = mMsg_CopyMin(out, 0, 2); break;
    case mFont_CONT_CODE_PUT_STRING_SEC:   n = mMsg_CopySec(out, 0, 2); break;
    case mFont_CONT_CODE_PUT_STRING_DETERMINATION: n = mMsg_CopyDetermination(w, out, 0, 2); break;
    case mFont_CONT_CODE_PUT_STRING_COUNTRY_NAME:  n = mMsg_CopyCountryName(out, 0, 2, c); *cap = 0; break;
    case mFont_CONT_CODE_PUT_STRING_ISLAND_NAME:   n = mMsg_CopyIslandName(out, 0, 2, c); *cap = 0; break;
    case mFont_CONT_CODE_PUT_STRING_MAIL:          n = mMsg_CopyMail(w, 0, out, 0, 2, c); *cap = 0; break;
    case mFont_CONT_CODE_PUT_STRING_AM_PM: {
        u8 s[15]; mString_Load_StringFromRom(s, 15, *am ? mString_AM : mString_PM);
        n = mMsg_Get_Length_String(s, 15); memcpy(out, s, n); break; }
    case mFont_CONT_CODE_PUT_STRING_RANDOM_NUMBER_2: return -1;   /* unknowable: verify after typing */
    default:
        if (code >= mFont_CONT_CODE_PUT_STRING_FREE0 && code <= mFont_CONT_CODE_PUT_STRING_FREE9)
            n = mMsg_CopyFree(w, code - mFont_CONT_CODE_PUT_STRING_FREE0, out, 0, 2,
                              *cut ? mIN_ARTICLE_NONE : mIN_ARTICLE_NUM, c), *cut = 0, *cap = 0;
        else if (code >= mFont_CONT_CODE_PUT_STRING_FREE10 && code <= mFont_CONT_CODE_PUT_STRING_FREE19)
            n = mMsg_CopyFree(w, 10 + code - mFont_CONT_CODE_PUT_STRING_FREE10, out, 0, 2,
                              *cut ? mIN_ARTICLE_NONE : mIN_ARTICLE_NUM, c), *cut = 0, *cap = 0;
        else if (code >= mFont_CONT_CODE_PUT_STRING_ITEM0 && code <= mFont_CONT_CODE_PUT_STRING_ITEM4)
            n = mMsg_CopyItem(w, code - mFont_CONT_CODE_PUT_STRING_ITEM0, out, 0, 2,
                              *cut ? mIN_ARTICLE_NONE : mIN_ARTICLE_NUM, c), *cut = 0, *cap = 0;
        break;
    }
    return n;
}

/* Expand + decode one segment of the LIVE buffer (works whether or not the game already expanded part of it). */
static void acc_expand_segment(mMsg_Window_c* w, int seg, char* dst, int cap_bytes) {
    const u8* b = w->msg_data->text_buf.data; int s, e;
    if (!acc_segment_range(b, w->msg_data->msg_len, seg, &s, &e)) { dst[0] = 0; return; }
    int cap = 0, cut = 0, am = (w->status_flags & mMsg_STATUS_FLAG_USE_AM) != 0;
    u8 tmp[256]; int o = 0; int i = s;
    while (i < e) {
        u8 c = b[i]; int sz = mFont_CodeSize_get((u8*)b + i);
        if (c == CHAR_CONTROL_CODE) {
            u8 code = b[i + 1];
            if (code == mFont_CONT_CODE_CAPITAL_LETTER) cap = 1;
            else if (code == mFont_CONT_CODE_CUT_ARTICLE) cut = 1;
            else if (code == mFont_CONT_CODE_SPACE) append(dst, &o, " ");
            else if (mFont_cont_attr_get(code) == mFont_CONT_ATTRIBUTE_STRING) {
                int n = acc_insert(w, code, tmp, &cap, &cut, &am);
                if (n < 0) append(dst, &o, "some number");          /* or mark segment "verify" */
                for (int k = 0; k < n; k++) append_char(dst, &o, tmp[k]);
            }
            /* all other codes: silent */
        } else if (c == CHAR_MESSAGE_TAG) { /* skip */ }
        else append_char(dst, &o, c);  /* 0xCD -> ' ', else pc_acc_char_utf8[c] */
        i += sz;
    }
    /* collapse spaces, trim */
}
```

Caveats:
* `mFont_cont_attr_get` returns STRING for 0x1A-0x40, 0x71, 0x76, so every insert goes through `acc_insert`.
* The game itself (cursor path) also inserts a `SET_COLOR_CHAR` before player names and before FREE1/2/5 with colours. These are silent anyway.
* Island name: the original game leaves `CAPITALIZE` set after an island insert. That bug is fixed under `BUGFIXES` (defined in the PC build), so clearing `cap` matches the PC build.
* Call these only on the game thread. `mString_Load_StringFromRom`, `mMsg_Get_BodyParam` and `mNpc_LoadNpcNameString` use static scratch buffers.

### 10.4 Choice announcements

```c
static void acc_choice_update(mMsg_Window_c* w, mChoice_c* ch) {
    int m = ch->main_index;
    if (m == mChoice_MAIN_NORMAL && S.ch_main != mChoice_MAIN_NORMAL) {        /* became interactive */
        /* "Choices: <opt1>, <opt2>. <selected>, 1 of N"  (queue, don't interrupt the question) */
        S.ch_sel = ch->selected_choice_idx;
    } else if (m == mChoice_MAIN_NORMAL && ch->selected_choice_idx != S.ch_sel) {
        S.ch_sel = ch->selected_choice_idx;   /* "<opt>, k of N" (interrupt) */
    } else if (m == mChoice_MAIN_DISAPPEAR && S.ch_main == mChoice_MAIN_NORMAL) {
        /* optional confirmation: ch->data.strings[ch->data.selected_choice_idx] */
    }
    S.ch_main = m;
}
```

Decode option i as `ch->data.strings[i][0 .. ch->data.string_lens[i])`; the number of options is `ch->data.choice_num`. If `ch->no_b_flag` is set, B means "pick the last option", so the help text can say "B: <last option>". Optional extra: append the options to the question when that segment is spoken. Pre-read them from the SET_SELECT_STRING ids in the segment with `mChoice_Load_ChoseStringFromRom(ch, buf, id, w->client_actor_p)` (side-effect free).

### 10.5 Speech formatting (borrowing from Stardew Access `Patches/OtherMenuPatches/DialogueBoxPatch.cs`)

* First segment of a conversation, with a nameplate: `"<Speaker>: <text>"`. Later segments: text only. The speaker name is re-announced when `client_actor_p` changes.
* Config toggles: auto-read NPC dialogue / system messages / choices. Add a **"repeat dialogue" hotkey**. It re-speaks the last segment, or decodes exactly what is on screen: `[start_text_cursor_idx, end_text_cursor_idx)` of the live buffer, skipping codes.
* **Dialogue history** ring buffer (speaker + text) with previous/next hotkeys.
* Earcons when NORMAL is entered with the arrow showing. Pick the sound from the next code: "more" tick (after BUTTON), "continues" (CONTINUE), "end" (LAST); no earcon for the timed MSG_TIME_END.
* Optionally announce mood codes 0x4B-0x4F/0x61 ("(angry)") in verbose mode.
* Animalese conflicting with TTS: the player can set the in-game voice to Silent (`Save_Get(config).voice_mode`, `Config_VOICE_MODE_SILENT`, `include/m_config.h:19-29`). The access layer can force it per window with `mMsg_sound_set_voice_silent(w, TRUE)`.
* **Optional "instant text" mode** (experimental): while `main_index == CURSOL && !(status_flags & CURSOL_JUST)`, set `w->status_flags |= mMsg_STATUS_FLAG_FAST_TEXT` (2x), or set `w->cancel_flag = TRUE` (whole run in one frame; it also skips pauses and voice, exactly like pressing A on cancelable text). The `CURSOL_JUST` guard keeps timed or lyric text in sync. `cancel_flag` is cleared again in `mMsg_MainSetup_Normal`.

---

## 11. Pitfalls and edge cases

* `w->msg_no` is dead. Use `w->msg_data->msg_no` or `mMsg_Get_msg_num(w)`.
* `text_buf` beyond `msg_len` is garbage. After a page, earlier pages stay in the buffer (indices move; nothing is erased).
* String fields are padded with 0x20 (not 0). Choice `strings[]` are *not* padded, so use `string_lens`. Name buffers may contain 0x00 = '¡'.
* `mIN_copy_name_str` leaves `dst` untouched for non-item name types.
* The message window exists only in the play scene. When the scene changes, `mMsg_ct` reinitialises it. Do not trust stale state when `gamePT->exec != play_main`.
* `client_actor_p` can be NULL. `mMsg_CopyTalkName`/`mMsg_CopyTail` handle NULL. `mNpc_GetNpcSex(NULL)` would crash (it reads `actor->npc_id`), so do not call it with NULL.
* Randomised continues (RANDOM_2/3/4, RANDOM_SECTION, MALE_FEMALE) are resolved by the cursor. You only see the chosen message when it loads.
* RANDOM_NUMBER_2 (59 uses, e.g. msg 0x528) cannot be predicted. Re-speak after typing, or say "some number".
* Untranslated JP leftovers (0x1711, 0x1712, 0x17EB, 0x17EC) and debug messages (0x0-0x7) decode to junk or blanks. Drop bytes ≥0xDF.
* PC_ENHANCEMENTS lets the D-pad also advance or speed up text. If the access layer maps keys to the D-pad, every D-pad press advances dialogue.
* `hide_choice_window_timer`: after the choice closes, the cursor waits 3 ticks before typing resumes. This is harmless.
* `lock_continue`: A does nothing and the arrow is hidden. Do not play the "press A" earcon then.

---

## 12. Facts verified against the US ISO (GAFE01, in-repo `Animal Crossing (USA).iso`)

* FST files: `foresta.rel.szs` (Yaz0), `forest_1st.arc` (RARC: `select_data(.bin/_table)`, `string_data(.bin/_table)`), `forest_2nd.arc` (RARC: `message_data.bin` + `message_data_table.bin` (17,500 entries, 16,273 non-empty), `npc_name_str_table.bin` 8-byte records e.g. "Bob     ").
* Font atlas at `foresta.rel` + 0x4E1A40 (0x6000 bytes, I4). All 256 glyphs were rendered and compared. Rows 0xD5-0xFF are blank.
* Control-code frequencies are listed in §3.2. 0x80 tags: 0 occurrences.
* What follows a BUTTON (0x04), excluding the test messages: newline 16,130 times (14,673 of them `⏎ CLEAR`, i.e. a new page; 1,457 newline + more text appended *below* without clearing), NPC0 1,982, SELWIN 1,520, a plain char 110, and others below 15.
* Segments per message: 1 (6,745 msgs), 2 (3,300), 3 (3,228), 4 (1,563) … max 47. A segment is at most 208 raw bytes.
* String ROM: 1="a.m.", 2="p.m.", 9="Sunday" … 0xF="Saturday", 0x1E4="", 0x64E="1st" … 0x66C="31st", 0x66D="January" … 0x678="December", 0x6D7="??????", 0x737="TRANSLATE", 0x738="a", 0x739="an", 0x73A="the", 0x73B="some".
* Select strings: 0x03 "Yes.", 0x04 "No.", 0x27 "Let's trade!", 0x10 "No, thanks...", and so on. No select string contains control codes.
* Sample decoded message 0x100 (after expansion): "Yeah, I'll give you a carpet! It's just a little gesture of appreciation, from me to you, <catchphrase>!" followed by CONTINUE.

---

## 13. Open questions / uncertainties

1. Glyph identity of 0xC7 (dog vs bear vs squirrel) and 0xCA (octopus vs bird vs frog). The Unicode choice for 0xAA (wind swirl) and 0xAC/0xAD (emphasis lines, no Unicode equivalent) is approximate. None of these occur in US scripted text.
2. Whether to speak at APPEAR (lowest latency) or at the first CURSOL frame (safer against late-set free strings). Verification makes both safe. Pick based on testing.
3. The meanings of DEMO_ORDER (0x08-0x0C) values (expressions or animations) were not decoded. They could drive "(Nook looks surprised)" style cues; the m_demo / NPC research could confirm this.
4. Text displays outside `mMsg` (letters/board `m_board_ovl`, `m_handbill`, bulletin boards, submenus, title/player-select, the `m_editor_ovl` keyboard) use the same charset but not this window. They belong to other subsystem reports.
5. The EU/PAL meanings of 0xD5-0xDE come only from the header names. Their glyphs were not verified (the US font is blank there).
