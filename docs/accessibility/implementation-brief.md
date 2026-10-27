# ACGC accessibility layer — implementation brief

Goal: a blind player can play Animal Crossing (GameCube PC port, `C:/Users/<user>/ACGC-PC-Port`) completely,
from boot to every daily activity, using a screen reader (speech through Prism) plus audio cues. Modeled on
Stardew Access. Optional whole-game HRTF via Steam Audio (off by default).

## Architecture (already in place — read these files first)

- `pc/include/pc_access.h` — public API (lifecycle, speech, audio cues).
- `pc/include/pc_access_internal.h` — **the contract**: `PCAFrame` snapshot, hotkey actions, speech channels,
  text/world/nav APIs, virtual pad, module entry points (`pca_<module>_init/update/action`). Read it fully.
- `pc/src/pc_access_core.c` — builds `g_pca` each frame (after `game_main`, called from `src/graph.c`), maps keys to
  actions and offers each action to modules in order: pcmenu, scenes, editor, menu, menu2, dialog, nav, tracker,
  mech, world, info (first returning 1 consumes it). Implements speech routing, channels, virtual pad, logging.
- `pc/src/pc_access_script.c` — scripted input playback for tests (`--access-script FILE --access-mute`).
- `pc/src/pc_access_speech.c` (Prism), `pc/src/pc_access_audio.c` (synth cues + `pc_access_beacon`).
- `pc/include/pc_hrtf.h` — HRTF contract.
- Settings: `g_pc_settings.access_*` and `g_pc_settings.hrtf*` in `pc/include/pc_settings.h` (already added).
- Hooks already installed: `pc_main.c` (init, args, key events), `graph.c` (frame), `pc_pad.c` (keyboard layer:
  Ctrl/Alt held => game ignores keyboard; `pc_access_filter_pad`; rumble -> `pca_on_rumble`).

Update functions run once per frame on the game thread, after the whole game frame (`play_main` finished: player,
actors, submenu, message window all updated). Poll and diff against your own previous-frame state.

## Research (exhaustive, file:line accurate — use it, don't re-derive)

`C:/Users/<user>/AppData/Local/Temp/claude/C--Users-user-ACGC-PC-Port/e1f6ca80-166f-496b-bfbd-191e0ec1d952/scratchpad/research/`
- `msg-text.md` charset table (ready C array), control codes, message window, choice menu, names
- `submenu-core.md` submenu framework, inventory, tag popups (all option strings), hand, warnings, clock, item ids
- `submenu-other.md` editor/keyboard, letters, address book, map, catalog, bank, loan, board, tune, calendar, etc.
- `world-grid.md` coordinates, FG item layer, collision/walkability, acres, scenes, rooms/furniture
- `actors.md` actor lists, NPC names, bugs/fish control actors, structures, door approach tables
- `player.md` player struct, actions, facing, stick/camera math, input injection, action targets & results
- `gamestate.md` time/weather/money/residents/events/mail/quests/museum/shop accessors, 256-entry charset
- `pc-layer.md` PC layer, keys, audio, pause/settings menus, settings format
- `mechanics.md` fishing, bugs, bees, digging, trees, rocks, balloons, snowman, events, NES
- `scenes-flow.md` boot/title/player select/intro/train/save/NES/scene names
- `sda-arch.md`, `sda-world.md` Stardew Access design digests (narration formats, tracker, grid movement)
- `audio-engine.md`, `steam-audio.md` HRTF engine plan and Steam Audio ABI notes
- `gaps.md` (may appear later) completeness critic answers — read it if present.

## Rules for every implementer

1. **Only edit the files your module owns** (listed in your task). Never edit `pc_access_internal.h`,
   `pc_access.h`, `pc_access_core.c`, `pc_access_script.c` or another module's files. If you need something from the
   contract that doesn't exist, implement it `static` inside your file, or list it under `contract_requests` in your
   final answer. Decomp edits must be small and wrapped in `#ifdef TARGET_PC`.
2. Implement **all** of your module's `pca_<module>_init/update/action` functions and every contract function your
   module owns (see the ownership table at the top of `pc_access_internal.h`), with exactly the declared signatures.
3. C11, match the style of existing `pc/src` files (4-space indent, `/* */` comments, `static` helpers, short
   function comments). No C++.
4. Safety first: every pointer from game state can be NULL or stale between scenes. Check `f->play`, `f->player`,
   `f->game_class == PCA_GAME_PLAY` etc. before touching game structs. Never call game functions with side effects
   (RNG, state changes) — the research notes which ones are unsafe. Never write game state except where your task
   explicitly allows (assists).
5. Speech style:
   - Concise, most important word first: `"Apple, 3 north 2 east"`, `"Shovel. Dig, Quit"`.
   - Menus and navigation: `PCA_F_INTERRUPT`. Hotkey answers: `PCA_F_INTERRUPT | PCA_F_USER`.
     Automatic narration (facing tile, notifications): `PCA_F_AMBIENT` (+INTERRUPT if it should cut off other
     ambient speech). Dialogue pages: interrupt iff `g_pc_settings.access_interrupt_dialog`.
   - Use `pca_say_checked(channel, text, key, flags)` for anything polled every frame so it is spoken once per change.
   - Call `pca_set_context_text()` with a fuller description whenever you speak a menu item / dialogue page so the
     C key can re-read it.
   - Respect `pca_verbosity()` (0 terse, 1 normal, 2 verbose) for optional detail.
   - Game text is in the game charset: always convert with `pca_text_from_game()` (text module). Names via the
     `pca_text_*` helpers.
6. Directions: the camera faces north. Up/W = north = -Z, Down/S = south = +Z, right = east = +X.
   Units (tiles) are 40 world units; acres are 16x16 units. Yaw 0 = south, 0x4000 = east, 0x8000 = north.
7. Audio cues: `pc_access_cue(PC_ACCESS_CUE_*, pan)`, `pc_access_beacon(dx, dz, freq, wave)` (dx/dz in tiles,
   +dz = south). Keep cues short; never mask speech.
8. Log useful state transitions with `pca_log()` (written only when logging is on) — it's how we test without a
   screen.
9. Verify your files compile (no errors; fix all warnings in your files) with, from `C:/Users/<user>/ACGC-PC-Port/pc`:
   ```
   export PATH=/c/msys64/mingw32/bin:$PATH
   gcc -std=gnu11 -fsyntax-only -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-comment \
     -Wno-unused-function -Wno-builtin-declaration-mismatch -DTARGET_PC -DVERSION=0 -DF3DEX_GBI_2 -DNDEBUG \
     -DBUGFIXES -D_LANGUAGE_C -DPC_ENHANCEMENTS -DKEYBOARD_TYPING -I include -I ../include -I ../src -I .. \
     -I lib/glad/include -I lib/fixnes -I lib/steamaudio -I /c/msys64/mingw32/include/SDL2 src/<your file>.c
   ```
   (The `INT_MIN/INT_MAX redefined` warnings come from decomp headers; ignore them.) For decomp files add
   `-w -fpermissive`. Do NOT run the full build (other agents are editing in parallel); a later phase links everything.
10. Your final answer: files changed, what each function does, known limitations, `contract_requests` (things you
    needed from other modules/headers), and anything that must be verified in-game.

## Hotkeys (core maps these; modules implement the behaviour)

R repeat (tap twice: older) · C / Alt+C read again with details · F1 help · F2 silence · T time/date/weather ·
B bells · G location · Alt+G coordinates · H held/equipped · P pockets · V villagers · N events · U mail ·
M museum · O favours/errands · F facing tile · Alt+F standing tile · Ctrl+F nearby summary ·
Ctrl+PgUp/PgDn tracker category · PgUp/PgDn tracker object · Home describe object · End walk to object ·
` sort · Alt+1..0 markers (tap read, double-tap save/walk, triple clear) · Backspace stop walking ·
Ctrl+arrows look cursor · Ctrl+Enter walk to cursor · Ctrl+Backspace reset cursor · F5 facing announcements ·
F6 radar · F7 step movement · F8 3D audio · F9 restart speech · F10/F11 cue volume · F12 verbosity.
Game keys (do not use): WASD stick, arrows C-stick, Space A, LShift B, X, Y, Enter Start, Z, Q L, E R, IJKL d-pad,
Esc pause, F3 speedhack, Tab typing.
