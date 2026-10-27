# PC platform layer research: hooks for the screen-reader accessibility layer

Repository: `C:/Users/<user>/ACGC-PC-Port` (GAFE01_00 / USA, built with `VERSION=0`).
Scope: `pc/` platform layer (main loop, SDL event pump, input, audio, PC menus, settings, logging, CMake) plus `src/padmgr.c` and the jaudio_NES SFX API.

All line numbers were taken from the working tree on 2026-10-25. Code blocks are verbatim unless marked "sketch".

---

## 0. TL;DR: where to hook

| Need | Hook point | Why |
|---|---|---|
| Per-frame access update (polling, speech queue, cue timers) | End of `pc_platform_poll_events()` in `pc/src/pc_main.c` (after the `while (SDL_PollEvent)` loop, just before `return 1;` at line 237) | Runs once per presented frame on the game thread. That covers gameplay, title, loading (JKRDvdAramRipper also calls `VIWaitForRetrace`), and the NES emulator. It runs after this frame's `game_main()` and before this frame's `Na_GameFrame()`, so SFX you trigger here are processed in the same frame. Synthetic pad state you set here is read by the next frame's `PADRead`. |
| Alternative or extra per-frame hook that has the `GAME*` | `src/graph.c:389`, right after `pc_pause_menu_draw(game);` inside the `#ifdef TARGET_PC` block of `graph_main` (the `#else` branch at 367-439 is the one compiled for VERSION 0) | Only runs during game scenes. You get `GAME* game` directly and can append debug overlays to `NOW_FONT_DISP`. |
| Keyboard hotkeys | `pc_platform_poll_events()` `case SDL_KEYDOWN:` (pc_main.c:178), placed right after the `pc_settings_menu_capture_active()` check (181-184) and before F3, Esc and pause handling. Add a new `case SDL_KEYUP:`; it is not handled today. | Swallowing the SDL event does not stop the game from seeing the key. The game polls `SDL_GetKeyboardState` in `PADRead` (pc_pad.c:57), so hotkeys must use unbound keys or be masked in `PADRead` (section 2.5). |
| Controller hotkeys | `case SDL_CONTROLLERBUTTONDOWN:` (pc_main.c:208). LB, L3, R3 and Guide are unbound by default. | Back is reserved for the pause menu. |
| Synthetic input (auto-walk, menu helpers) | End of `PADRead()` in `pc/src/pc_pad.c`, after line 172 (`status[0].err = 0;`) and before `return PAD_CHAN0_BIT;` (174) | Both input paths (padmgr to `game->pads`, and JUTGamePad) go through `PADRead`. The pause and drain suppression in `padmgr_UpdatePC` still applies afterwards, which is correct. |
| Own PCM beeps or radar | (a) A second SDL audio device, which is what `pc/src/pc_access_audio.c` already does. (b) Or a mix hook at the end of `pc_audio_callback()` (pc_audio.c:63-92). | Mixing on the consumer side gives about 16 ms latency and is independent of the ring-buffer producers (there are two during NES). |
| Game SFX feedback | `sAdo_SysTrgStart(id)` for UI sounds in any scene. `Sou_TrgStart(id, vol, optVol, freqScale, pan, reverb, dist)` for custom pan and pitch. `sAdo_OngenTrgStart(id, &pos)` only in the play scene. | See section 4.6. |
| Pause or settings menu narration | Add accessor functions to `pc_pause_menu.c` and `pc_settings_menu.c`; all menu state is `static`. | See section 5. |
| New settings | `PCSettings` (pc_settings.h:8-24) plus `pc_settings.c`, and a new tab in `pc_settings_menu.c` | See section 5.5. |
| Debug log | Do not rely on stdout. It is redirected to `NUL` unless `--verbose`, and the exe is `-mwindows`. Write your own `access_log.txt` and/or use `OutputDebugStringA`. | See section 6. |
| Build | `cmake --build C:/Users/<user>/ACGC-PC-Port/pc/build32` with `C:/msys64/mingw32/bin` on PATH. The build directory is already configured for Ninja. `build_pc.sh` would try `-G "MinGW Makefiles"` and fail on the generator mismatch. | See section 7. |

### 0.1 Concurrent work found mid-research

While this research was running, another agent added these files (untracked, plus a modified CMakeLists.txt). The implementer should build on them rather than start over:

- `pc/include/pc_access.h` (71 lines). Declares the speech API (`pc_access_speak`, `pc_access_speakf`, `pc_access_speak_queued`, `pc_access_silence`, `pc_access_speech_repeat`, ...) and the cue API (`PCAccessTone`, `PCAccessCue`, `pc_access_audio_play`, `pc_access_cue`, `pc_access_beacon`).
- `pc/src/pc_access_speech.c`. Uses the vendored Prism library (`pc/lib/prism/prism.dll`, PE32 i386, MPL-2.0; ethindp/prism) loaded with LoadLibrary. Prism picks NVDA, JAWS, SAPI or OneCore. Calls run on the game thread, with history and 400 ms de-duplication.
- `pc/src/pc_access_audio.c`. Runs its own SDL audio device at 44100 Hz float stereo with 24 voices and equal-power pan, and uses `SDL_LockAudioDevice` for thread safety. This is option (a) in section 4.4.
- `pc/lib/steamaudio/phonon.dll` (46 MB, PE32 i386) is used for an optional HRTF mode. `pc/tools/fetch_steamaudio.ps1` and `pc/tools/build_prism_x86.ps1` were also added.
- `pc/CMakeLists.txt` now has these additions:
  - lines 381-382: `file(GLOB PC_ACCESS_SOURCES CONFIGURE_DEPENDS ".../src/pc_access*.c")` followed by `list(APPEND PC_SOURCES ${PC_ACCESS_SOURCES})`. Any new `pc/src/pc_access_*.c` is picked up automatically on the next configure, and gets the PC warning flags because `PC_C_SOURCES` is derived after this point (line 391).
  - lines 472-493: a post-build copy of `prism.dll` plus its LICENSE and NOTICE (unconditional), and `phonon.dll` if present, into `bin/`, with install rules.
- `.gitignore` gained `*.iso`, `*.ciso`, `*.gcm` and `pc/lib/steamaudio/phonon.dll`.

None of the hooks in sections 2-5 (pc_main.c, pc_pad.c, pc_settings*.c, pc_pause_menu.c) exist yet. `git status` shows those files unmodified.

---

## 1. Boot and frame timeline (exact call order)

### 1.1 Boot (`pc/src/pc_main.c`, `main()` at 260-405)

1. CLI parse (261-332): `--verbose`/`-v` sets `g_pc_verbose = 1`; also `--profile`, `--framelimit N`, `--no-framelimit`, `--model-viewer`, `--time H[:M[:S]]`, `--date M/D[/Y]`, `--rain [light|normal|heavy]`, `--uber-shader`.
2. stdout and stderr are redirected to `NUL` unless verbose or profile (336-347).
3. The exe image range is computed (349-380).
4. `SDL_SetMainReady(); pc_settings_load(); pc_keybindings_load(); pc_platform_init(); pc_disc_init();` (382-386).
   - `pc_platform_init()` (43-119) calls `SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_AUDIO | SDL_INIT_TIMER)`, then creates the window and GL context.
   - **Suggested `pc_access_init()` location: right after `pc_platform_init()`** (window and SDL audio subsystem exist, settings are loaded). Add `pc_access_shutdown()` to `pc_platform_shutdown()` (134-150).
5. `pc_assets_init()` failure shows `SDL_ShowSimpleMessageBox` (387-397). That is a native Win32 message box, which screen readers read on their own.
6. `ac_entry(); boot_main(argc, argv);` (399-400) enters the game. It does not return until quit.
7. `pc_disc_shutdown(); pc_platform_shutdown();` (402-403).

The game audio device does not exist until jaudio's `StartAudioThread()` runs (`src/static/jaudio_NES/internal/audiothread.c:51-89`). That function calls `Jac_Init()`, which calls `AIInit()` (which opens the SDL device) and `AIStartDMA()` (which unpauses it), then starts the producer thread. A separate access audio device can therefore make sound earlier than the game can.

### 1.2 Per-frame (`src/graph.c`, `graph_proc` at 442-512; `graph_main` `#else` branch at 367-439)

`graph_proc` loops `while (game_is_doing(game) && g_pc_running)`, computes `graph->dt`, then calls `graph_main(__graph, game)`:

```
graph_main (graph.c:367)
 ├─ graph_setup_double_buffer
 ├─ game_get_controller(game)                       graph.c:372 → src/game.c:113
 │    └─ padmgr_RequestPadData(game->pads, 1)       src/padmgr.c:390 (once-per-frame guard on pc_frame_counter)
 │         └─ padmgr_UpdatePC()                     padmgr.c:317
 │              ├─ JW_JUTGamePad_read()             → JUTGamePad::read → PADRead(mPadStatus) + PADClamp  [PADRead #1, rate-limited to ≥16ms]
 │              ├─ PADRead(pad_status)              [PADRead #2]  → pc_pad.c:54
 │              ├─ GC→N64 button conversion → this->cur_pads[]
 │              ├─ pause / drain suppression (g_pc_paused, g_pc_pause_input_drain)
 │              └─ padmgr_HandleDoneReadPadMsg → padmgr pads → copied into game->pads[]
 ├─ game_main(game)                                 src/game.c:138  (mTM_time, this->exec(this) e.g. play_main, mBGM_main)
 ├─ pc_pause_menu_draw(game)                        graph.c:389   ← optional access hook here
 ├─ graph_draw_finish + graph_task_set00            graph.c:402/410
 │    └─ JW_BeginFrame, emu64_taskstart (DL→GX→GL), JW_EndFrame
 │         └─ VIWaitForRetrace()                    pc/src/pc_vi.c:36
 │              ├─ pc_platform_poll_events()        pc_vi.c:47 → pc_main.c:163  ← SDL events + MAIN ACCESS HOOK
 │              ├─ pc_gx_draw_pending, SDL_GL_SwapWindow
 │              ├─ frame pacing (spin/sleep to 1/g_frame_limiter)
 │              ├─ FPS → SDL_SetWindowTitle every 60 frames (pc_vi.c:119-134)  ← see §8.1 (NVDA chatter)
 │              └─ pc_frame_counter++
 ├─ graph_audio_gameframe → sAdo_GameFrame → Na_GameFrame   graph.c:426 (60 Hz ticks; queues audio commands)
 └─ reset_check
```

Things to know:
- On PC, `JW_EndFrame()` (`src/static/jsyswrap.cpp:344-351`) only calls `VIWaitForRetrace()`, so poll events runs once per drawn frame. If a frame skips display (`game->disable_display`, or `skip_frame < SREG 3`), `VIWaitForRetrace` is not called for that frame. Your hook then misses that frame, and `pc_frame_counter` does not advance. This is harmless.
- `VIWaitForRetrace` is also called directly by boot (`boot.c:338`), `second_game.c:52`, the NES loop (`famicom_emu.c:169`) and DVD/ARAM loading (`JKRDvdAramRipper.cpp:91,356`). Poll events, and therefore your hook, keeps running during those phases. `gamePT` may be NULL or point at a non-play scene.
- Scene detection: `extern GAME* gamePT;` (`src/game.c:26`). It is set in `game_ct` and NULLed in `game_dt`. The play scene is `gamePT != NULL && gamePT->exec == play_main` (`m_play.c:466`, `play_main` declared in `include/m_play.h:129`). Other exec functions: `famicom_emu_main` (`famicom_emu.c:159`) and `player_select_main` (`player_select.c:228`).
- While the PC pause menu is open, `Game_play_move` returns early (`src/game/m_play.c:553-558`) and the world freezes. `graph_main`, audio and `pc_platform_poll_events` keep running.

---

## 2. SDL event pump, keyboard, and default bindings

### 2.1 The pump: `pc_platform_poll_events()` (`pc/src/pc_main.c:163-238`, verbatim)

```c
int pc_platform_poll_events(void) {
    SDL_Event event;

    pc_typing_update();

    while (SDL_PollEvent(&event)) {
        switch (event.type) {
            case SDL_QUIT:
                g_pc_running = 0;
                return 0;
            case SDL_WINDOWEVENT:
                if (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
                    pc_platform_update_window_size();
                }
                break;
            case SDL_KEYDOWN:
                /* Keybinding capture eats all input first (works from both
                 * the pause menu and the title Options menu). */
                if (pc_settings_menu_capture_active()) {
                    pc_settings_menu_handle_capture_event(&event);
                    break;
                }
                if (event.key.keysym.sym == SDLK_F3 && !event.key.repeat) {
                    pc_speedhack_toggle();
                    break;
                }
                if (event.key.keysym.sym == SDLK_ESCAPE && !event.key.repeat) {
                    if (g_pc_paused) {
                        pc_pause_menu_handle_event(&event);
                    } else {
                        pc_pause_menu_toggle();
                    }
                    break;
                }
                if (g_pc_paused) {
                    pc_pause_menu_handle_event(&event);
                    break; /* swallow all keys while paused */
                }
                pc_typing_handle_event(&event);
                break;
            case SDL_MOUSEBUTTONDOWN:
                if (pc_settings_menu_capture_active()) {
                    pc_settings_menu_handle_capture_event(&event);
                }
                break;
            case SDL_CONTROLLERBUTTONDOWN:
                if (pc_settings_menu_capture_active()) {
                    pc_settings_menu_handle_capture_event(&event);
                    break;
                }
                if (g_pc_paused) {
                    pc_pause_menu_handle_event(&event);
                    break;
                }
                /* Back/Select opens the pause menu (controller Esc). */
                if (event.cbutton.button == SDL_CONTROLLER_BUTTON_BACK) {
                    pc_pause_menu_toggle();
                }
                break;
            case SDL_CONTROLLERAXISMOTION:
                if (pc_settings_menu_capture_active()) {
                    pc_settings_menu_handle_capture_event(&event);
                    break;
                }
                if (g_pc_paused) {
                    pc_pause_menu_handle_event(&event);
                }
                break;
            case SDL_TEXTINPUT:
                if (g_pc_paused) break;
                pc_typing_handle_event(&event);
                break;
        }
    }
    return 1;
}
```

Facts about this pump:
- It is the only event pump. It runs on the main or game thread from `VIWaitForRetrace()`. `pc_texture_pack.c` calls `SDL_PumpEvents()` (lines 822, 1022, 1080) during preload only to keep the window alive; events are queued and processed later.
- `SDL_KEYUP`, `SDL_CONTROLLERBUTTONUP`, `SDL_MOUSEMOTION` and `SDL_CONTROLLERDEVICEADDED/REMOVED` are ignored. Controller hotplug is polled inside `PADRead`.
- `SDL_QUIT` returns immediately, so code after the loop is skipped on quit. Alt+F4 or the window close button generate `SDL_QUIT`.
- While `g_pc_paused`, every key goes to the pause menu (keys are swallowed). If access hotkeys should work while paused (repeat last speech, stop speech, describe), put your handler **before** the Esc and paused checks.
- `pc_typing_handle_event` (pc_typing.c:99-138): Tab toggles typing mode only when `g_pc_editor_active` (set by `src/game/m_editor_ovl.c:1820`, cleared at 1886). In typing mode, Backspace, Return, KP_Enter and the arrows are queued as editor commands and `SDL_TEXTINPUT` characters are queued. `PADRead` ignores the keyboard while `g_pc_typing_mode && g_pc_editor_active`.

### 2.2 Recommended insertion (sketch)

```c
            case SDL_KEYDOWN:
                if (pc_settings_menu_capture_active()) { ...unchanged...; break; }
#ifdef PC_ACCESS
                /* Global accessibility hotkeys. Return 1 = consumed. Never consume Esc/F3. */
                if (pc_access_handle_event(&event)) break;
#endif
                ...F3 / Esc / paused / typing unchanged...
            case SDL_KEYUP:                       /* NEW: needed for hold-type hotkeys */
#ifdef PC_ACCESS
                pc_access_handle_event(&event);
#endif
                break;
            ...
            case SDL_CONTROLLERBUTTONDOWN:
                if (pc_settings_menu_capture_active()) { ...; break; }
#ifdef PC_ACCESS
                if (pc_access_handle_event(&event)) break;   /* e.g. LB / L3 / R3 chords */
#endif
                ...
        }
    }
#ifdef PC_ACCESS
    pc_access_frame();   /* per-frame poll: menus, game state, speech queue, cue timers, virtual pad timers */
#endif
    return 1;
```

There is no `PC_ACCESS` define yet. Either add one to `add_compile_definitions` (CMakeLists.txt:34-43, next to `PC_ENHANCEMENTS` and `KEYBOARD_TYPING`) or call the functions unconditionally.

Event details: use `event.key.repeat` (nonzero for OS auto-repeat), `event.key.keysym.scancode` (positional, which is what keybindings.ini uses), `event.key.keysym.sym` (layout keycode, which the pause menu uses), and `event.key.keysym.mod` (`KMOD_LCTRL`, `KMOD_RCTRL`, `KMOD_CTRL`, `KMOD_SHIFT`, `KMOD_ALT`, `KMOD_GUI`). For held modifiers you can also call `SDL_GetModState()`.

### 2.3 Game input is polled, not event-driven

`PADRead` (`pc/src/pc_pad.c:54-175`) reads `const u8* keys = SDL_GetKeyboardState(NULL);` at line 57 every time it is called (twice per frame). **Consuming an SDL_KEYDOWN event does not hide the key from the game.** Any key that is in `g_pc_keybindings` drives the pad while it is held. The model viewer also polls the keyboard state (pc_model_viewer.c:492, 524), but only in debug mode.

`PADRead` verbatim (input part):

```c
u32 PADRead(PADStatus* status) {
    memset(status, 0, sizeof(PADStatus) * 4);

    const u8* keys = SDL_GetKeyboardState(NULL);
    u32 mouse = SDL_GetMouseState(NULL, NULL);
    u16 buttons = 0;
    s8 stickX = 0, stickY = 0;
    s8 cstickX = 0, cstickY = 0;

    /* Suppress keyboard-to-button mapping when typing into the in-game text editor */
    if (!(g_pc_typing_mode && g_pc_editor_active)) {
        /* helper: check if a PCInputCode is currently pressed */
        #define INPUT_PRESSED(code) \
            (((code) & PC_INPUT_MOUSE_BIT) \
                ? (mouse & SDL_BUTTON((code) & 0xFF)) \
                : keys[(SDL_Scancode)(code)])

        /* buttons (from keybindings.ini) */
        PCKeybindings* kb = &g_pc_keybindings;
        if (INPUT_PRESSED(kb->a))     buttons |= PAD_BUTTON_A;
        if (INPUT_PRESSED(kb->b))     buttons |= PAD_BUTTON_B;
        if (INPUT_PRESSED(kb->x))     buttons |= PAD_BUTTON_X;
        if (INPUT_PRESSED(kb->y))     buttons |= PAD_BUTTON_Y;
        if (INPUT_PRESSED(kb->start)) buttons |= PAD_BUTTON_START;
        if (INPUT_PRESSED(kb->z))     buttons |= PAD_TRIGGER_Z;
        if (INPUT_PRESSED(kb->l))     buttons |= PAD_TRIGGER_L;
        if (INPUT_PRESSED(kb->r))     buttons |= PAD_TRIGGER_R;

        /* main stick */
        if (INPUT_PRESSED(kb->stick_up))    stickY += STICK_MAGNITUDE;   /* STICK_MAGNITUDE = 80 (line 9) */
        if (INPUT_PRESSED(kb->stick_down))  stickY -= STICK_MAGNITUDE;
        if (INPUT_PRESSED(kb->stick_left))  stickX -= STICK_MAGNITUDE;
        if (INPUT_PRESSED(kb->stick_right)) stickX += STICK_MAGNITUDE;
        /* C-stick */  ... cstick_* the same into cstickX/cstickY ...
        /* D-pad */    ... dpad_* → PAD_BUTTON_UP/DOWN/LEFT/RIGHT ...
        #undef INPUT_PRESSED
    }
    /* hotplug (103-118), then gamepad buttons/axes OR'd in (119-165), stick deadzone from g_pc_settings */
    ...
    status[0].button = buttons;
    status[0].stickX = stickX;
    status[0].stickY = stickY;
    status[0].substickX = cstickX;
    status[0].substickY = cstickY;
    status[0].err = 0; /* PAD_ERR_NONE */

    return PAD_CHAN0_BIT; /* Controller 1 connected */
}
```

### 2.4 Every default binding and hard-coded key (avoid these for hotkeys)

**Keyboard bindings** (`pc/src/pc_keybindings.c:4-32`, `s_kb_defaults`, SDL scancodes, user-remappable in `keybindings.ini`):

| GC input | Default key | GC input | Default key |
|---|---|---|---|
| A | Space | Stick up/down/left/right | W / S / A / D |
| B | Left Shift | C-stick up/down/left/right | Up / Down / Left / Right arrows |
| X | X | D-pad up/down/left/right | I / K / J / L |
| Y | Y | L / R | Q / E |
| Start | Return (Enter) | Z | Z |

Mouse1, Mouse2 and Mouse3 can be bound (`PC_INPUT_MOUSE_BIT 0x10000 | SDL_BUTTON_*`) but are unbound by default.

**Gamepad bindings** (`pc_keybindings.c:36-49`, `s_pad_defaults`): A, B, X and Y map to SDL A/B/X/Y. Start is START. Z is RIGHTSHOULDER (RB). L is LT axis and R is RT axis (`PC_PAD_AXIS_BIT 0x100 | SDL_CONTROLLER_AXIS_TRIGGERLEFT/RIGHT`, pressed above 12800). The D-pad maps to the D-pad. The sticks are hard-wired: left stick is the main stick, right stick is the C-stick. **Unbound by default: LEFTSHOULDER (LB), LEFTSTICK (L3), RIGHTSTICK (R3), GUIDE, MISC1, paddles, TOUCHPAD.** BACK is reserved: it opens or closes the pause menu (pc_main.c:218-220) and cancels a binding capture (pc_settings_menu.c:732).

**Hard-coded keys:**

| Key | Where | Effect |
|---|---|---|
| F3 | pc_main.c:185 | Toggles the 10x speedhack (`PC_SPEEDHACK_MULTIPLIER 10.0`, pc_platform.h:36; the title says "[5x]") and changes the window title |
| Escape | pc_main.c:189 | Opens or closes the pause menu (blocked while `g_pc_title_main_menu_visible` or `g_pc_nes_active`). In the pause menu it means Cancel. In capture it cancels. |
| Tab | pc_typing.c:101 | Toggles typing mode, only while the in-game editor is open |
| Backspace, Return, KP_Enter, Up/Down/Left/Right | pc_typing.c:111-120 | Editor commands while in typing mode |
| any printable key | `SDL_TEXTINPUT` | Typed into the editor while in typing mode |
| Up/W, Down/S, Left/A, Right/D, Return/KP_Enter/Space, Escape | pc_pause_menu.c:136-152 (`translate_key`, **SDL keycodes**) | Pause menu navigation while paused |
| any key, Delete/Backspace | pc_settings_menu.c:698-751 | Binding capture (eats everything while active) |
| Alt+F4 | Windows | Window close, which becomes SDL_QUIT |

**Free keys in gameplay** (not bound and not hard-coded): F1, F2, F4-F12, the number row 1-0, `-`, `=`, `[`, `]`, `;`, `'`, `,`, `.`, `/`, `\`, `` ` ``, Home, End, Page Up, Page Down, Insert, Delete, Backspace (outside typing mode), the numpad, the letters **B C F G H M N O P R T U V**, Left/Right Ctrl, Left/Right Alt, and Right Shift. Modifier+key chords on bound letters still trigger the game. They are only usable if you mask them (section 2.5).

**Screen reader and OS interactions to plan around:**
- NVDA and JAWS consume their own modifier gestures before the game sees them: Insert (desktop layout), CapsLock (laptop layout), and numpad keys with NumLock off (NVDA desktop review cursor). Avoid Insert, CapsLock and the numpad as primary hotkeys.
- Stardew Access already documents this: with NVDA, speech can be cut off by typed keys. The fix is NVDA sleep mode or turning off "Speech interrupt for typed characters", ideally through an NVDA configuration profile (`C:/Users/<user>/stardew-access/docs/features.md:22-23`). The same applies here: SDL2 enables text input by default and WM_CHAR is generated for WASD and similar keys. Put this in the user docs.
- **Left Shift is B (run/cancel).** NVDA uses Ctrl to stop speech and Shift to pause speech (user guide). Expect interactions; test this and consider recommending sleep mode or a profile.
- Five Shift presses trigger the Windows Sticky Keys prompt. F10 and plain Alt can activate the system menu in some setups. F12 breaks into an attached debugger.
- Stardew Access defaults that clash with AC bindings: `k` (coordinates), `j` (tile), `q` (time), `i` (grid movement or first item) and `l` (cursor lock) are all bound here. Remap them to free keys, for example C for coordinates, T for time, G or N for the facing tile, H for status, PageUp/PageDown/Home/End for the object tracker, `` ` `` for sort order, and Alt+Space or F-keys for repeat.

### 2.5 Hiding hotkeys from the game (masking), sketch

Options:
1. **Use only unbound keys.** No code is needed, but the user can rebind game keys onto your hotkeys (`bind_assign_kb` only swaps among game rows).
2. **Mask in `PADRead`.** Replace line 57 with a filtered copy:

```c
/* pc_pad.c */
const u8* keys = SDL_GetKeyboardState(NULL);
#ifdef PC_ACCESS
keys = pc_access_filter_keys(keys);   /* returns static u8[SDL_NUM_SCANCODES] copy with claimed scancodes zeroed */
#endif
```

```c
/* pc_access_input.c (sketch) */
static u8 s_masked[SDL_NUM_SCANCODES];
static u8 s_claimed[SDL_NUM_SCANCODES];       /* set on our KEYDOWN, cleared on KEYUP */
const u8* pc_access_filter_keys(const u8* real) {
    memcpy(s_masked, real, SDL_NUM_SCANCODES);
    for (int i = 0; i < SDL_NUM_SCANCODES; i++) if (s_claimed[i]) s_masked[i] = 0;
    if (s_modifier_layer_active) {            /* e.g. while LCtrl/LAlt held, hide all bound keys */
        /* zero every scancode in g_pc_keybindings */
    }
    return s_masked;
}
```

Claim a scancode when your handler consumes its KEYDOWN, and release it on KEYUP. This is why `SDL_KEYUP` handling is needed. `SDL_NUM_SCANCODES` is 512, so the memcpy costs nothing.

---

## 3. Injecting synthetic controller input

### 3.1 Data structures

`include/dolphin/pad.h` (verbatim):

```c
#define PAD_CHAN0_BIT 0x80000000
#define PAD_MAX_CONTROLLERS     4
#define PAD_BUTTON_LEFT  (1 << 0)   // 0x0001
#define PAD_BUTTON_RIGHT (1 << 1)   // 0x0002
#define PAD_BUTTON_DOWN  (1 << 2)   // 0x0004
#define PAD_BUTTON_UP    (1 << 3)   // 0x0008
#define PAD_TRIGGER_Z    (1 << 4)   // 0x0010
#define PAD_TRIGGER_R    (1 << 5)   // 0x0020
#define PAD_TRIGGER_L    (1 << 6)   // 0x0040
#define PAD_BUTTON_A     (1 << 8)   // 0x0100
#define PAD_BUTTON_B     (1 << 9)   // 0x0200
#define PAD_BUTTON_X     (1 << 10)  // 0x0400
#define PAD_BUTTON_Y     (1 << 11)  // 0x0800
#define PAD_BUTTON_MENU  (1 << 12)  // 0x1000
#define PAD_BUTTON_START (1 << 12)  // 0x1000
#define PAD_ERR_NONE 0
#define PAD_ERR_NO_CONTROLLER -1

typedef struct PADStatus
{
    /*0x00*/ u16 button;
    /*0x02*/ s8 stickX;
    /*0x03*/ s8 stickY;
    /*0x04*/ s8 substickX;
    /*0x05*/ s8 substickY;
    /*0x06*/ u8 triggerLeft;
    /*0x07*/ u8 triggerRight;
    /*0x08*/ u8 analogA;
    /*0x09*/ u8 analogB;
    /*0x0A*/ s8 err;
} PADStatus;
```

`include/libultra/osContPad.h` (TARGET_PC branch) and `include/libu64/pad.h`:

```c
typedef struct {
    /* 0x00 */ u16 button;
    /* 0x02 */ s8 stick_x;
    /* 0x03 */ s8 stick_y;
    /* 0x04 */ u8 errno;
} OSContPad;

/* sizeof(pad_t) == 0x18 */
typedef struct {
  /* 0x00 */ OSContPad now;
  /* 0x06 */ OSContPad last;
  /* 0x0C */ OSContPad on;    /* buttons that went 0→1 this frame */
  /* 0x12 */ OSContPad off;   /* buttons that went 1→0; off.stick_* = "logical" stick (x*60/72) */
} pad_t;
```

N64 button constants used by the game (`include/types.h:113-129`): `BUTTON_CRIGHT 0x0001, BUTTON_CLEFT 0x0002, BUTTON_CDOWN 0x0004, BUTTON_CUP 0x0008, BUTTON_R 0x0010, BUTTON_L 0x0020, BUTTON_X 0x0040, BUTTON_Y 0x0080, BUTTON_DRIGHT 0x0100, BUTTON_DLEFT 0x0200, BUTTON_DDOWN 0x0400, BUTTON_DUP 0x0800, BUTTON_START 0x1000, BUTTON_Z 0x2000, BUTTON_B 0x4000, BUTTON_A 0x8000`.

`GAME` (`include/game.h:17-34`): `pad_t pads[MAXCONTROLLERS]` at 0x14, `int pad_initialized` at 0x74, `MCON mcon` at 0xA8. Reach it with `gamePT->pads[0]`.

### 3.2 GC to N64 conversion and suppression (`src/padmgr.c:317-387`, verbatim core)

```c
static void padmgr_UpdatePC(void) {
    PADStatus pad_status[MAXCONTROLLERS];
    int i;

    JW_JUTGamePad_read();
    PADRead(pad_status);
    for (i = 0; i < MAXCONTROLLERS; i++) {
        u16 gc = pad_status[i].button;
        u16 n64 = 0;
        if (gc & 0x0100) n64 |= 0x8000; /* A */
        if (gc & 0x0200) n64 |= 0x4000; /* B */
        if (gc & 0x0400) n64 |= 0x0040; /* X */
        if (gc & 0x0800) n64 |= 0x0080; /* Y */
        if (gc & 0x1000) n64 |= 0x1000; /* START */
        if (gc & 0x0010) n64 |= 0x2000; /* Z */
        if (gc & 0x0020) n64 |= 0x0010; /* R */
        if (gc & 0x0040) n64 |= 0x0020; /* L */
        if (gc & 0x0008) n64 |= 0x0800; /* D-Up */
        if (gc & 0x0004) n64 |= 0x0400; /* D-Down */
        if (gc & 0x0001) n64 |= 0x0200; /* D-Left */
        if (gc & 0x0002) n64 |= 0x0100; /* D-Right */
        if (pad_status[i].substickX >= 29)  n64 |= 0x0001; /* C-Right */
        if (pad_status[i].substickX <= -29) n64 |= 0x0002; /* C-Left */
        if (pad_status[i].substickY >= 29)  n64 |= 0x0008; /* C-Up */
        if (pad_status[i].substickY <= -29) n64 |= 0x0004; /* C-Down */
        this->cur_pads[i].button = n64;
        this->cur_pads[i].stick_x = pad_status[i].stickX;
        this->cur_pads[i].stick_y = pad_status[i].stickY;
        this->cur_pads[i].errno = 0; /* CONT_NO_ERROR */
    }
    {
        extern int g_pc_paused;
        extern int g_pc_pause_input_drain;
        int suppress = g_pc_paused;
        if (g_pc_pause_input_drain) {
            int any_button = 0;
            for (i = 0; i < MAXCONTROLLERS; i++) {
                if (this->cur_pads[i].button != 0) { any_button = 1; break; }
            }
            if (any_button) suppress = 1;
            else            g_pc_pause_input_drain = 0;
        }
        if (suppress) {
            for (i = 0; i < MAXCONTROLLERS; i++) {
                this->cur_pads[i].button = 0;
                this->cur_pads[i].stick_x = 0;
                this->cur_pads[i].stick_y = 0;
            }
        }
    }
    this->device_type[0] = PADMGR_TYPE_CONTROLLER;
    padmgr_HandleDoneReadPadMsg();
}
```

Edge detection (`padmgr.c:156-165`): `trigger = last.button ^ now.button; on.button |= trigger & now.button; off.button |= trigger & last.button; pad_correct_stick(pad);`. With `flag=1`, `padmgr_RequestPadData_NonLock` copies the padmgr pad to `game->pads` and clears `on` and `off`. The guard in `padmgr_RequestPadData` (`padmgr.c:390-412`) does the full poll once per `pc_frame_counter` value.

Consequences:
- **Triggers (`pads[0].on.button`) need a released frame between presses.** A synthetic tap must be held for at least 1 frame (2 is safer) and released for at least 1 frame before the next tap of the same button.
- Analog triggers and `analogA/B` never reach `game->pads`; only the L and R digital bits do. The C-stick becomes the C-buttons at |value| ≥ 29.
- `PADRead` runs twice per frame. Path #1 is `JW_JUTGamePad_read` (rate-limited to ≥16 ms in `jsyswrap.cpp:281-289`), which feeds JUTGamePad. That path is used by `initial_menu.c:256-257` (`JW_JUTGamepad_getButton/getTrigger`) and by `famicom.cpp:2601-2607` and `2812`. Path #2 feeds `game->pads`. **Injection must be idempotent within a frame**: compute it from state, and advance timers once per frame in `pc_access_frame()`, not inside `PADRead`.
- The pause and drain suppression applies after `PADRead`, so injected input is suppressed while paused. Holding injected buttons right after Resume would keep `g_pc_pause_input_drain` active.
- `PADClamp` runs only on path #1. `game->pads` gets raw values, so keyboard diagonals produce (±80, ±80).

### 3.3 How the game reads the stick and buttons (`src/game/m_controller.c`)

```c
#define STICK_MIN 9.899495f           /* include/m_controller.h:34 */
#define STICK_MAX 61.0f
extern void mCon_main(GAME* game) {   /* called from m_play.c:867 */
  f32 stick_x = getJoystick_X();      /* = gamePT->pads[0].now.stick_x, 0 during title demo */
  f32 stick_y = getJoystick_Y();
  mCon_calc(&game->mcon, stick_x, stick_y);
}
```

`mCon_calc` treats a radius ≤ 9.9 as zero and clamps above 61 to 61. It produces `move_angle = atans_table(stick_x, stick_y)`, plus `move_pR` and `adjusted_pR` in the 0..1 range. Also in m_controller.c: `chkButton(mask)`, `getButton()`, `chkTrigger(mask)` and `getTrigger()` read `gamePT->pads[0].now/on.button` and return 0 while `mEv_IsTitleDemo()`. For auto-walk, a stick radius of 61 or more gives full analog speed. Running needs B held (an N64-mapped `BUTTON_B`), but check the player state machine. Stick +Y is "up" on screen. How the player converts `move_angle` with the camera yaw is outside this subsystem; ask the player/camera research.

### 3.4 Injection design (sketch)

```c
/* pc_access.h */
typedef struct {
    int  active;
    int  override_stick;   /* 1 = replace the user's stick; 0 = only when user stick is centred */
    int  suppress_user;    /* 1 = drop real buttons/stick (during auto-walk)                     */
    s8   stick_x, stick_y; /* main stick, |r| >= 61 = full speed                                 */
    s8   cstick_x, cstick_y;
    u16  hold;             /* PAD_BUTTON_* / PAD_TRIGGER_* bits held while set                   */
    u16  tap;              /* bits pressed for tap_frames frames then auto-released              */
    int  tap_frames;       /* decremented once per frame in pc_access_frame()                    */
} PCAccessVirtualPad;
extern PCAccessVirtualPad g_pc_access_vpad;

/* pc_pad.c, end of PADRead() just before `return PAD_CHAN0_BIT;` */
#ifdef PC_ACCESS
    pc_access_apply_virtual_pad(&status[0]);
#endif

/* pc_access_input.c */
void pc_access_apply_virtual_pad(PADStatus* s) {
    const PCAccessVirtualPad* v = &g_pc_access_vpad;
    if (!v->active) return;
    if (v->suppress_user) { s->button = 0; s->stickX = s->stickY = 0; s->substickX = s->substickY = 0; }
    if (v->override_stick || (s->stickX == 0 && s->stickY == 0)) { s->stickX = v->stick_x; s->stickY = v->stick_y; }
    if (v->cstick_x || v->cstick_y) { s->substickX = v->cstick_x; s->substickY = v->cstick_y; }
    s->button |= v->hold;
    if (v->tap_frames > 0) s->button |= v->tap;
}
```

Menu helpers can tap `PAD_BUTTON_UP/DOWN/LEFT/RIGHT` (D-pad), `PAD_BUTTON_A/B/START`, or C-stick values (±80) for C-left/right tab switching in the inventory. The title Options menu (`ac_animal_logo.c:338-425`) reads `gamePT->pads[PAD0].on.button` and `now.stick_x/y` with 8-10 frame cooldowns, so it also responds to injected input.

Other places to inject, if you need them:
- Directly overwrite `padmgr_class.cur_pads[0]` (`extern padmgr padmgr_class;`, `include/padmgr.h:89`). This requires a hook inside `padmgr_UpdatePC` between the conversion and the suppression block, which means editing game code. The `PADRead` hook is cleaner.
- Write `gamePT->pads[0]` after `game_get_controller` (graph.c:372) and before `game_main`. This also needs a hook in graph.c, and you would have to compute `on`/`off` yourself.

---

## 4. Audio architecture (pc_audio.c) and mixing your own PCM

### 4.1 Threads

| Thread | What it does |
|---|---|
| Game (main) thread | `graph_audio_gameframe` calls `sAdo_GameFrame()` then `Na_GameFrame()` (`src/audio.c:45-48`). Audio commands are queued through `Z_osSendMesg` and `Z_osRecvMesg`, protected by an SDL mutex (`src/static/jaudio_NES/internal/os.c:7-20, 47+`). All `sAdo_*`, `Na_*` and `Sou_*` calls must happen here. |
| "AudioProducer" SDL thread | `pc_audio_producer_func` (pc_audio.c:38-49) loops while `audio_thread_running`. When the ring fill drops below `AUDIO_PRODUCE_THRESHOLD` (4480 samples, about 70 ms), it calls `pc_audio_process_frame()` (audiothread.c:92-109): `UpdateDSP`/`DspFrameEnd` then `Jac_UpdateDAC()` then `AIInitDMA(dac, DAC_SIZE*2)` (`aictrl.c:278-301`), which writes into the ring. |
| SDL audio device thread | `pc_audio_callback` (pc_audio.c:63-92) copies from the ring to the device and zero-fills on underrun. |
| Second producer, NES only | `pc_nes_fixnes.c:208` calls `AIInitDMA(fixnes_audio_buf, ...)` from the game thread while the NES runs, so the SPSC ring has two producers then. |

Device format: `SDL_OpenAudioDevice(NULL, 0, &want, &have, 0)` (pc_audio.c:108) with `freq 32000, AUDIO_S16SYS, channels 2, samples 512`. Because `allowed_changes` is 0, SDL converts internally and the callback always sees 32 kHz s16 interleaved L,R. One device period is 512 frames, about 16 ms. The device opens in `AIInit` (pc_audio.c:96-115), is unpaused in `AIStartDMA` (147-149) and closed in `pc_audio_shutdown` (202-213).

### 4.2 Ring buffer (verbatim)

```c
#define PC_AUDIO_SAMPLE_RATE 32000
#define RING_BUF_SAMPLES (32768) /* ~512ms at 32kHz stereo */
#define RING_BUF_MASK    (RING_BUF_SAMPLES - 1)
#define AUDIO_PRODUCE_THRESHOLD 4480
static s16 ring_buffer[RING_BUF_SAMPLES];
static SDL_atomic_t ring_write_pos; /* written by audio producer thread */
static SDL_atomic_t ring_read_pos;  /* written by SDL audio callback */
static SDL_AudioDeviceID audio_device = 0;

static void pc_audio_callback(void* userdata, Uint8* stream, int len) {
    s16* out = (s16*)stream;
    int total_samples = len / sizeof(s16);
    u32 wp = (u32)SDL_AtomicGet(&ring_write_pos);
    SDL_MemoryBarrierAcquire();
    u32 rp = (u32)SDL_AtomicGet(&ring_read_pos);
    u32 used = wp - rp;
    if (used > RING_BUF_SAMPLES) { rp = wp - RING_BUF_SAMPLES; rp &= ~1u; used = wp - rp; }
    int avail = (int)used;
    avail &= ~1; /* whole stereo frames only */
    int copy = (avail < total_samples) ? avail : total_samples;
    copy &= ~1;
    for (int i = 0; i < copy; i++) {
        out[i] = ring_buffer[(rp + i) & RING_BUF_MASK];
    }
    if (copy < total_samples) {
        memset(&out[copy], 0, (total_samples - copy) * sizeof(s16));
    }
    SDL_MemoryBarrierRelease();
    SDL_AtomicSet(&ring_read_pos, (int)(rp + copy));
}

void AIInitDMA(u32 addr, u32 size) {      /* the producer side */
    s16* src = (s16*)(uintptr_t)addr;
    u32 n_samples = size / sizeof(s16);
    n_samples &= ~1u;
    u32 wp = (u32)SDL_AtomicGet(&ring_write_pos);
    u32 rp = (u32)SDL_AtomicGet(&ring_read_pos);
    SDL_MemoryBarrierAcquire();
    u32 used = wp - rp;
    u32 free = RING_BUF_SAMPLES - used;
    if (n_samples > free) n_samples = free & ~1u;
    int vol = g_pc_settings.master_volume;   /* master volume applied here (0-100) */
    if (vol < 0) vol = 0; if (vol > 100) vol = 100;
    for (u32 i = 0; i < n_samples; i++) {
        int s = ((int)src[i] * vol) / 100;
        if (s >  32767) s =  32767;
        if (s < -32768) s = -32768;
        ring_buffer[(wp + i) & RING_BUF_MASK] = (s16)s;
    }
    SDL_MemoryBarrierRelease();
    SDL_AtomicSet(&ring_write_pos, (int)(wp + n_samples));
}
```

Public helpers (`pc/include/pc_platform.h:122-130`): `pc_audio_get_buffer_fill()`, `pc_audio_is_active()`, `pc_audio_set_paused(int)` (unused), `pc_audio_shutdown()`, `pc_audio_start_producer_thread()`, `pc_audio_mq_init/shutdown()`.

### 4.3 Can we mix our own PCM? Yes. Three options

**(a) Separate SDL audio device (recommended; already implemented in `pc/src/pc_access_audio.c`).** Call `SDL_OpenAudioDevice(NULL, 0, &want, &have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE)` with its own callback, for example 44.1 or 48 kHz float stereo with 256-512 frames. The Windows shared-mode mixer combines it with the game stream.
- Pros: no edits to `pc_audio.c`; works before game audio starts and while game audio is paused or reconfigured; has its own sample rate and volume; unaffected by `master_volume` (you can apply it yourself).
- Cons: a second device thread, and two independent streams. If the user switches the default output device, both follow SDL's default-device handling.

**(b) Consumer-side mix hook in `pc_audio_callback` (single stream).** Add to the end of the callback (sketch):

```c
/* pc_audio.c */
typedef void (*PCAudioMixHook)(s16* stereo, int frames, int rate);
static PCAudioMixHook s_mix_hook = NULL;
void pc_audio_set_mix_hook(PCAudioMixHook fn) {
    if (audio_device) SDL_LockAudioDevice(audio_device);
    s_mix_hook = fn;
    if (audio_device) SDL_UnlockAudioDevice(audio_device);
}
void pc_audio_lock(void)   { if (audio_device) SDL_LockAudioDevice(audio_device); }
void pc_audio_unlock(void) { if (audio_device) SDL_UnlockAudioDevice(audio_device); }
/* ...at the end of pc_audio_callback, after the memset: */
    if (s_mix_hook) s_mix_hook(out, total_samples / 2, PC_AUDIO_SAMPLE_RATE);  /* add + saturate */
```

Latency is one device period, about 16 ms. It still plays when the game ring underruns. The voice state is read on the SDL thread, so mutate it under `pc_audio_lock()` or a lock-free SPSC command queue.

**(c) Producer-side mix in `AIInitDMA`: not recommended.** It adds the ring latency (70 to 500 ms). It runs on the producer thread, or the game thread during NES, so there would be two writers. It only runs once jaudio is initialized.

**Thread safety in general:**
- Never call game or jaudio functions from an audio callback.
- Voice parameters (frequency, pan, gain, envelope) should be changed under `SDL_LockAudioDevice(dev)` (cheap, called at 60 Hz) or passed through an atomic or SPSC queue.
- Reading `g_pc_settings.*` ints from audio threads without locks is already done (`master_volume` in `AIInitDMA`) and is acceptable for plain ints.
- Equal-power pan: `gl = cos((pan+1)*pi/4)`, `gr = sin((pan+1)*pi/4)` with pan in [-1, +1].
- Stereo cannot represent front and back. Use pitch, a low-pass "muffle" (pc_access_audio.c has a `muffle` parameter) or distinct timbres, or the optional Steam Audio HRTF path.

### 4.4 Game SFX API (`include/audio.h`, implemented in `src/audio.c`)

These must be called on the game thread. Most useful functions:

```c
extern void sAdo_SysTrgStart(u16 id);                              /* non-positional UI one-shot: Na_SysTrgStart(id) */
extern void sAdo_OngenTrgStart(u16 id, const xyz_t* pos);          /* positional one-shot (world pos) */
extern void sAdo_OngenTrgStartSpeed(f32 speed, u16 s1, const xyz_t* pos);
extern void sAdo_OngenPos(u32 p1, u8 p2, const xyz_t* pos);        /* positional LOOP ("level") source update, per frame */
extern void sAdo_SysLevStart(u8 id);  extern void sAdo_SysLevStop(u8 id);   /* looping system sounds */
extern void sAdo_PlyWalkSe(u16 walk, const xyz_t* pos);            /* footstep SE */
extern void sAdo_BgmStart(u8 id); extern void sAdo_BgmStop(u16 id);
extern void sAdo_BGMVolume(f32 f, u16 volume);                     /* duck BGM (e.g. while speaking) */
extern void sAdo_SetVoiceMode(u8 mode);                            /* VOICE_MODE_ANIMALESE 0 / CLICK 1 / SILENT 2 */
extern void sAdo_Pause(u8 mode);
extern void sAdo_Calc_MicPosition_forTrig(f32* fcalc, u16* scalc, const xyz_t* pos); /* distance + angle vs camera mic */
```

Positional SFX depend on the play scene. `sAdo_Calc_MicPosition_common` (`src/audio.c:16-35`) calls `Camera2_getMicPos_p((GAME_PLAY*)gamePT)`, so `sAdo_OngenTrgStart`, `sAdo_OngenPos` and `sAdo_PlyWalkSe` are only valid while `gamePT` is the play scene. `Na_OngenTrgStart` also returns early when `sou_scene_mode == 0` (`game64.c_inc:3214-3260`). Attenuation follows `distance2vol(d) = 1.15 - 1.15/540^2 * d^2` and is silent beyond `SOU_ONGEN_AREA1 = 540` world units. One tile is 40 units (`mFI_UNIT_BASE_SIZE 40`, `include/m_field_info.h:15`), so about 13.5 tiles. Pan comes from `angle2pan(angle, dist)`.

**Custom pan, pitch and volume without a camera.** `include/jaudio_NES/game64_cpp.h` declares, with C linkage (inside `extern "C"`), even though `game64.c` is compiled as C++:

```c
extern void Sou_TrgStart(u16 id, f32 volume, f32 optVolume, f32 freqScale, u8 pan, u8 reverb, f32 distance);
extern u8   angle2pan(u16 angle, f32 dist);
extern f32  distance2vol(f32 distance);
extern void Sou_PosTrgStart(u16 num, u16 angle, f32 distance, u8 reverb, f32 optVolume);
```

`Na_SysTrgStart` itself calls `Sou_TrgStart(id, 1.0, 1.0, 1.0, pan=0x3f, reverb=0, 0.0)` (`game64.c_inc:1929-1971`). You can call `Sou_TrgStart` directly:
- pan is 0..127 with 0x3F/0x40 at center (N64 convention: 0 left, 127 right).
- `freqScale` is a pitch multiplier.
- volume 1.0 is normal, up to about 1.5.

Limits:
- Only **6** one-shot trigger slots exist (`SOU_TRG_SE sou_trg_se[6];`, game64.c_inc:360). They are filled per game frame and flushed in `Na_GameFrame`; extra triggers are dropped.
- IDs with the `MONO` flag (0x1000) go to a single shared subtrack (`NA_SUBTRACK14`) and replace each other.

Use game SFX for semantic UI feedback and your own synth for continuous radar or beacons.

Flags (`include/audio_defs.h:15-18`): `MONO(id) = id|0x1000`, `SE_DIST_REVERB(id) = id|0x2000`, `SE_ECHO(id) = id|0x4000`, `SE_SINGLETON(id) = id|0x8000`.

### 4.5 Useful sound IDs (from `include/audio_defs.h` plus usage)

| ID | Enum | Observed use, so likely meaning |
|---|---|---|
| 0x0001 | `NA_SE_CURSOL` | Cursor move in menus and choice windows (32 call sites, e.g. `m_choice_sound.c_inc:9-11`, m_address/m_bank/m_calendar/m_map/m_select/m_tag) |
| 0x0002 | `NA_SE_MENU_EXIT` | Menu close or back (19 sites) |
| 0x1003 | `MONO(NA_SE_3)` | Warning or error window ("can't do that"); `mTG_open_warning_window` (`m_tag_ovl.c:2874`), `mED_open_warning_window` (`m_editor_ovl.c:60`) |
| 0x8004 | `SE_SINGLETON(NA_SE_ZOOMUP)` | Mailbox or window zoom-in |
| 0x8005 / 0x8015 | `SE_SINGLETON(NA_SE_ZOOMDOWN_SHORT / _LONG)` | Window close (choice) |
| 0x100A | `MONO(NA_SE_A)` | Invalid action buzz (nothing marked, can't place) (`m_tag_ovl.c:3442,3517,7212,...`) |
| 0x000B | `NA_SE_PAGE_OKURI` | Message page advance |
| 0x000C | `NA_SE_SENTAKU_OPEN` | Choice window opens |
| 0x000D | `NA_SE_SENTAKU_KETTEI` | Choice confirmed |
| 0x000E-0x0013 | `NA_SE_TUMBLE_GRASS/SOIL/STONE/WOOD/BUSH/SNOW` | Trip or tumble |
| 0x0016 / 0x0017 | `NA_SE_LIGHT_ON / OFF` | Light switch |
| 0x0030 | `NA_SE_MENU_PAUSE` | Inventory (pause) menu opens (`m_inventory_ovl.c:2122`) |
| 0x0031 | `NA_SE_31` | Inventory sub-transition (open copy mail) |
| 0x0033 | `NA_SE_33` | Pick up an item with the hand cursor (`mTG_set_catch_se`) |
| 0x0035 | `NA_SE_35` | Address book or diary action |
| 0x0037 | (0x37) | Editor mode or shift toggle (`m_editor_ovl.c:494-499`) |
| 0x0040 | `NA_SE_ITEM_GET` | Item obtained |
| 0x1042-0x104F | `NA_SE_NOTE_G_LOW ... NA_SE_NOTE_E`, `NA_SE_NOTE_RANDOM` | Musical notes (town tune), MONO. Good pitched earcons (13 pitches). |
| 0x004C | `NA_SE_COIN` | Coin or Bells |
| 0x0050 / 0x1050 | `NA_SE_REGISTER` / `SE_REGISTER` | Cash register (buy or sell); 0x1050 is also message SE #0 |
| 0x1052 | `MONO(NA_SE_52)` | Hand release, for example a sale |
| 0x0054 | `NA_SE_KOKORO_TOGURU` | Emotion or heart (special repeat handling) |
| 0x0057 | `NA_SE_ITEM_HORIDASHI` | Dig up an item |
| 0x005A | `NA_SE_TOOL_FURI` | Tool swing |
| 0x005C / 0x005D | `NA_SE_AMI_HIT / NA_SE_TOOL_GET` | Net hit / tool get |
| 0x005E | `NA_SE_5E` | Equip a tool (`m_tag_ovl.c:7237`) |
| 0x005F | `NA_SE_5F` | Open a board or letter (`m_tag_ovl.c:2935`) |
| 0x0060 | `NA_SE_60` | Hand cursor put back or empty (`m_hand_ovl.c:269,308,468`) |
| 0x0074-0x0076 | `NA_SE_TOOL_BROKEN1-3` | Tool breaks |
| 0x0113 | `NA_SE_EAT` | Eat |
| 0x011C | `NA_SE_WEAR` | Change clothes |
| 0x011E / 0x0120 / 0x0121 | `NA_SE_SCOOP1 / SCOOP_UMERU / SCOOP_HIT` | Shovel dig / fill / hit |
| 0x012E-0x0131, 0x0427, 0x0428 | (message SE table) | `mMsg_se_num` (`m_msg_sound.c_inc:250-252`), message control-code SEs |
| 0x0134 / 0x0135 | `NA_SE_TREE_TOUCH / TREE_YURASU` | Touch or shake a tree |
| 0x014A | `NA_SE_SOUND_KNOCK` | Knock |
| 0x015F | `NA_SE_ZASSOU_NUKU` | Pull a weed |
| 0x040D / 0x040E | `NA_SE_CAMERA_MOVE1/2` | Camera move |
| 0x041C | `NA_SE_41C` | Hand places an item (`m_hand_ovl.c:224,271,477`) |
| 0x0426 | `NA_SE_426` | Invalid value (price below 0 or above 99999) |
| 0x042A / 0x042B | `NA_SE_JUMP / NA_SE_LANDING` | Jump / land |
| 0x042C-0x042F | `NA_SE_FTR_DOOR_OPEN/CLOSE`, `NA_SE_DRAWER_OPEN/CLOSE` | Furniture doors and drawers |
| 0x0435 | `NA_SE_435` | Delete or throw away (`m_tag_ovl.c:3440,3552`) |
| 0x0445 / 0x0109 / 0x010A | `NA_SE_ROD_STROKE_SMALL / ROD_STROKE / ROD_BACK` | Fishing rod |
| 0x4200+n | `NA_SE_FOOTSTEP_BEGIN=SE_ECHO(0x200)`: GRASS 0x4201, SOIL 0x4202, STONE 0x4203, WOOD 0x4204, BUSH 0x4205, SNOW 0x4206, (7) 0x4207, SAND 0x4208, WAVE 0x4209, PLUSSBRIDGE 0x420A | Footsteps by surface (use `sAdo_PlyWalkSe`) |
| 0x42E6 | `NA_SE_FLOOR_SE_START` | Base for floor sounds |

Many IDs are unnamed (`NA_SE_xx`). Verify by ear before you rely on them.

---

## 5. PC pause menu and settings menu

### 5.1 Pause menu (`pc/src/pc_pause_menu.c`, 253 lines; header `pc/include/pc_pause_menu.h`)

Globals:
- `int g_pc_paused` (15)
- `int g_pc_title_main_menu_visible` (19, set each frame by the title actor while its menu shows)
- `int g_pc_nes_active` (20, set by `famicom_emu.c:142/214`)
- `int g_pc_pause_input_drain` (23)

Pause is blocked while the title main menu is visible or the NES is active.

```c
typedef enum { PAGE_MAIN = 0, PAGE_SETTINGS = 1, PAGE_CONFIRM_QUIT = 2 } PauseMenuPage;  /* 26-30 */
#define MAIN_ITEM_COUNT     3
#define CONFIRM_ITEM_COUNT  2
static PauseMenuPage cur_page = PAGE_MAIN;          /* 35 */
static int main_sel = 0;    /* 0=Resume, 1=Settings, 2=Quit Game */   /* 36 */
static int confirm_sel = 0; /* 0=No (default), 1=Yes */               /* 37 */
typedef enum { ACT_NONE = 0, ACT_UP, ACT_DOWN, ACT_LEFT, ACT_RIGHT, ACT_CONFIRM, ACT_CANCEL } MenuAction; /* 80-88 */
```

Function by function:
- `pc_pause_menu_toggle()` (39-49) opens the menu and resets to PAGE_MAIN with selection 0. On close it sets `g_pc_pause_input_drain = 1`.
- `handle_action(act)` (90-134): on PAGE_SETTINGS it forwards to `pc_settings_menu_nav_*`, `_confirm` and `_cancel`; a return of 0 goes back to PAGE_MAIN. On the main and confirm pages, Up/Left decrement and Down/Right increment (wrapping). Confirm activates the item: Resume, Settings (which calls `pc_settings_menu_enter()`), or Quit (which opens the confirm page). Confirm "Yes" sets `g_pc_running = 0`. Cancel goes back, or closes the menu.
- Input mapping: `translate_key` (136-152, keycodes), `translate_pad_button` (D-pad, A = confirm, B/Back/Start = cancel), and `translate_pad_axis` (left stick with latch, press 18000, release 12000).
- `pc_pause_menu_handle_event` (190-206) ignores key repeats.
- Drawing (`pc_pause_menu_draw`, 233-253) is called from `graph.c:389`. Texts: "- Paused -", items "Resume", "Settings", "Quit Game"; the confirm page shows "- Quit Game -", "Are you sure you want to quit?" with "No" / "Yes".

**Narration hooks.** The state is static, so add for example:

```c
/* pc_pause_menu.c (sketch) */
int pc_pause_menu_focus(int* page, int* sel) { if (!g_pc_paused) return 0; *page = cur_page; *sel = (cur_page==PAGE_MAIN)?main_sel:confirm_sel; return 1; }
```

Then in `pc_access_frame()`, compare against last frame's values and speak "Paused. Resume, 1 of 3" and so on. Alternatively, call `pc_access_speak()` directly inside `handle_action` and `pc_pause_menu_toggle`. On PAGE_SETTINGS, delegate to the settings description in 5.3.

### 5.2 Settings menu (`pc/src/pc_settings_menu.c`, 993 lines; header `pc/include/pc_settings_menu.h`)

It is shared by the pause menu, which is driven by SDL events, and the title-screen Options menu (`src/actor/ac_animal_logo.c:338-425`, `aAL_pc_game_start_wait`), which polls the pad with cooldowns. Title state lives in `ANIMAL_LOGO_ACTOR` fields `pc_menu_sel` (0 = Start Game, 1 = Options, 2 = Quit Game), `pc_options_open`, `pc_cursor_cooldown` (`include/ac_animal_logo.h:65-68`). Labels are `{ "Start Game", "Options", "Quit Game" }` (ac_animal_logo.c:797). `g_pc_title_main_menu_visible == 1` while that menu is drawn. Neither host owns the settings state, so **put the narration inside pc_settings_menu.c, or poll a description function**, so that both hosts get it.

Verbatim structure:

```c
enum {                                   /* 17-33 */
    ITEM_DISPLAY, ITEM_VSYNC, ITEM_MAX_FPS, ITEM_MSAA, ITEM_TEXTURE_FILTERING, ITEM_RES, ITEM_TEXTURES,
    ITEM_RESETTI, ITEM_SHOP_VISITOR, ITEM_BORDERLESS_ACRES, ITEM_NES_ASPECT,
    ITEM_MASTER_VOLUME, ITEM_STICK_DEADZONE, ITEM_CSTICK_DEADZONE, ITEM_BINDINGS,
};
typedef struct { const char* label; int id; int restart; } Item;            /* 37-41 */
static const Item tab_video_items[] = {                                      /* 43-51 */
    { "Display", ITEM_DISPLAY, 0 }, { "VSync", ITEM_VSYNC, 0 }, { "Max FPS", ITEM_MAX_FPS, 0 },
    { "MSAA", ITEM_MSAA, 1 }, { "Texture filter", ITEM_TEXTURE_FILTERING, 0 },
    { "Resolution", ITEM_RES, 0 }, { "Textures", ITEM_TEXTURES, 1 },
};
static const Item tab_gameplay_items[] = {                                   /* 53-58 */
    { "Resetti", ITEM_RESETTI, 0 }, { "Shop upgrade", ITEM_SHOP_VISITOR, 0 },
    { "Borderless acres", ITEM_BORDERLESS_ACRES, 0 }, { "NES aspect", ITEM_NES_ASPECT, 0 },
};
static const Item tab_audio_items[]    = { { "Master volume", ITEM_MASTER_VOLUME, 0 } };          /* 60-62 */
static const Item tab_controls_items[] = { { "Stick deadzone", ITEM_STICK_DEADZONE, 0 },
    { "C-stick deadzone", ITEM_CSTICK_DEADZONE, 0 }, { "Keybindings", ITEM_BINDINGS, 0 } };       /* 64-68 */
typedef struct { const char* name; const Item* items; int count; } Tab;                          /* 70-74 */
#define TAB_ITEMS(a) (a), (int)(sizeof(a) / sizeof((a)[0]))
static const Tab s_tabs[] = {                                                                     /* 77-82 */
    { "Video",    TAB_ITEMS(tab_video_items) },
    { "Audio",    TAB_ITEMS(tab_audio_items) },
    { "Controls", TAB_ITEMS(tab_controls_items) },
    { "Gameplay", TAB_ITEMS(tab_gameplay_items) },
};
typedef enum { SUB_SETTINGS = 0, SUB_CONFIRM_RES = 1, SUB_CONFIRM_BACK = 2, SUB_BINDINGS = 3 } SubPage;  /* 86-91 */
static int     s_active = 0;
static SubPage s_sub    = SUB_SETTINGS;
static int     s_tab    = 0;
static int     s_sel    = -1; /* start on the tab row */
static PCSettings s_pending;  static int s_pending_dirty = 0;     /* edits only committed on Apply */
#define RES_CONFIRM_MS 15000u
static int s_res_old_w, s_res_old_h; static Uint32 s_res_deadline; static int s_res_sel = 1;   /* 0 Keep, 1 Revert */
static int s_back_sel = 0;    /* 0 = Keep editing, 1 = Discard */
/* bindings page */
typedef struct { const char* label; int kb_off; int pad_off; const char* pad_fixed; } BindRow; /* 113-118 */
static const BindRow s_bind_rows[] = { A, B, X, Y, Start, Z, L, R, Stick Up/Down/Left/Right ("L-Stick"),
    C-Stick Up/Down/Left/Right ("R-Stick"), D-Pad Up/Down/Left/Right };   /* 123-144, 20 rows */
#define BIND_VISIBLE 9
#define BIND_IDX_DEFAULTS BIND_ROW_COUNT       /* "Restore Defaults" row */
#define BIND_IDX_BACK     (BIND_ROW_COUNT + 1) /* "Back" row */
static int s_bind_sel, s_bind_col /*0 kb,1 pad*/, s_bind_scroll, s_capture, s_capture_grace;
```

Cursor model (SUB_SETTINGS):
- `s_sel == -1` is the tab row; Left/Right switch tabs (clamped, no wrap).
- `0..count-1` are items; Left/Right call `item_cycle(id, dir)`, and Confirm calls `item_cycle(id,+1)` or opens Keybindings.
- `count` is "Apply" (`idx_apply()`) and `count+1` is "Back" (`idx_back()`).
- Up and Down clamp. Moving up from item 0 goes to the tab row.

Other rules:
- Confirm on Back while dirty, or Cancel while dirty, opens SUB_CONFIRM_BACK.
- Apply with a resolution change opens SUB_CONFIRM_RES with a 15 s auto-revert, handled by `pc_settings_menu_tick()`.
- The bindings page uses Up/Down for rows, Left/Right for the keyboard or gamepad column, and Confirm to arm capture (`s_capture = 1`; the next raw SDL event is routed by pc_main to `pc_settings_menu_handle_capture_event`). Captured bindings are saved immediately with `pc_keybindings_save()`.

Public API (`pc_settings_menu.h`): `pc_settings_menu_enter()` (snapshot; tab 0; `s_sel = -1`), `pc_settings_menu_active()`, `pc_settings_menu_nav_up/down/left/right()`, `pc_settings_menu_confirm()`, `pc_settings_menu_cancel()` (each returns 0 when the host should close), `pc_settings_menu_tick()`, `pc_settings_menu_capture_active()`, `pc_settings_menu_handle_capture_event()`, `pc_settings_menu_capture_blocking()`, `pc_settings_menu_draw(game, dim)`.

Value strings come from `item_format(id, buf, n)` (344-405) and look like `"< Windowed >"`, `"< On >"`, `"< 60 >"`, `"< Uncapped >"`, `"< 4x >"`, `"< 1280x720 >"`, `"< On Demand >"`, `"< Enabled >"`, `"< Singleplayer >"`, `"< 4:3 >"`, `"< 100% >"`, `"Edit..."`. Strip `"< "` and `" >"` before speaking. `item_changed(id)` (407-428) means the value differs from the live setting (drawn amber). Restart-needed items set `s_pending_restart`, which shows the banner "Restart the game to apply all changes".

Other strings: "- Settings -", "Apply", "Back", "- Keep this resolution? -", "%dx%d", "Reverting in %d...", "Keep"/"Revert", "- Discard changes? -", "You have unapplied changes.", "Keep editing"/"Discard", "- Keybindings -", "Action/Keyboard/Gamepad", "<press key>", "<press btn>", "Restore Defaults", "Press a key or mouse button (Esc cancels)", "Press a controller button (Del clears, Esc cancels)", "Confirm to rebind". Binding names come from `pc_input_code_name()` (SDL scancode names like "Left Shift", "Space") and `pc_pad_code_name()` ("A", "LT", "RB", "D-Up", ...).

### 5.3 Narration API to add to pc_settings_menu.c (sketch)

```c
/* Returns 1 and a speakable string for the focused element; 0 when inactive. */
int pc_settings_menu_describe(char* buf, size_t n) {
    char v[64];
    if (!s_active) return 0;
    switch (s_sub) {
    case SUB_SETTINGS:
        if (s_sel == -1) { snprintf(buf, n, "%s tab, %d of %d", s_tabs[s_tab].name, s_tab + 1, TAB_COUNT); }
        else if (s_sel < cur_item_count()) {
            const Item* it = &s_tabs[s_tab].items[s_sel];
            item_format(it->id, v, sizeof v);              /* then strip "< " / " >" */
            snprintf(buf, n, "%s, %s%s%s, %d of %d", it->label, v,
                     item_changed(it->id) ? ", changed" : "", it->restart ? ", needs restart" : "",
                     s_sel + 1, cur_item_count() + 2);
        } else if (s_sel == idx_apply()) snprintf(buf, n, s_pending_dirty ? "Apply" : "Apply, no changes");
        else snprintf(buf, n, "Back");
        break;
    case SUB_CONFIRM_RES:  snprintf(buf, n, "Keep this resolution? %dx%d. %s", g_pc_settings.window_width,
                                    g_pc_settings.window_height, s_res_sel ? "Revert" : "Keep"); break;
    case SUB_CONFIRM_BACK: snprintf(buf, n, "Discard changes? %s", s_back_sel ? "Discard" : "Keep editing"); break;
    case SUB_BINDINGS: /* row label + column + pc_input_code_name()/pc_pad_code_name(); "press a key" while s_capture */ break;
    }
    return 1;
}
```

In `pc_access_frame()`, store the previous string and speak only when it changes, using interrupt mode for navigation. On the first frame after `pc_settings_menu_active()` becomes 1, prefix the text with "Settings.". Bindings capture timing (`s_capture`, `s_capture_grace`) is visible through `pc_settings_menu_capture_active()` and `pc_settings_menu_capture_blocking()`.

### 5.4 settings.ini format and API (`pc/src/pc_settings.c`, `pc/include/pc_settings.h`)

```c
typedef struct {            /* pc_settings.h:8-24 */
    int window_width;  int window_height;
    int fullscreen;       /* 0=windowed, 1=fullscreen, 2=borderless */
    int vsync;            /* 0=off, 1=on */
    int max_fps;          /* 0=uncapped, otherwise frame limiter target */
    int msaa;             /* 0=off, 2/4/8=samples */
    int texture_filtering;
    int preload_textures; /* 0/1/2 */
    int disable_resetti;  int disable_shop_visitor_req;  int borderless_acres;  int nes_aspect;
    int master_volume;    /* Applied at the PC audio output, 0-100 (default 100) */
    int stick_deadzone;   int cstick_deadzone;   /* percent 0-40 (default 12) */
} PCSettings;
extern PCSettings g_pc_settings;
void pc_settings_load(void);   /* main() before platform init */
void pc_settings_save(void);   /* rewrites the whole file */
void pc_settings_apply(void);  /* frame limit, borderless acres, window mode, vsync */
void pc_settings_cycle_resolution(int* width, int* height, int dir);
```

- File: `"settings.ini"`, **relative to the current working directory** (`fopen(SETTINGS_FILE)`, pc_settings.c:25), not to the exe directory. The README says "next to the executable", which only holds when the game is started from its own folder. `keybindings.ini` works the same way.
- Load (360-398): if the file is missing, `DEFAULT_SETTINGS` (27-72) is written. Otherwise it reads line by line (`fgets`, 256-char lines) and skips `#`, `;`, blank and `[section]` lines. **Sections are ignored, so keys share one flat namespace.** Each line is split at `=` and both sides trimmed, then passed to `apply_setting(key, value)` (87-124), which parses with `atoi` and range-checks every key. Unknown keys are silently ignored.
- Save (160-213) prints every section and key with comments: `[Graphics] [Enhancements] [Gameplay] [Audio] [Input]`.
- Apply (306-358) runs `apply_frame_limit_setting` and `apply_borderless_acres_setting`, then the window or fullscreen change.
- The settings menu calls `g_pc_settings = s_pending; pc_settings_apply(); pc_settings_save();` on Apply (`apply_pending`, pc_settings_menu.c:486-510).

### 5.5 Adding an "Accessibility" section and tab (checklist with exact places)

1. `pc_settings.h:8-24`: add fields such as `int access_enabled; int access_speech; /*0 auto,1 screen reader only,2 SAPI,3 off*/ int access_speech_rate; int access_cue_volume; int access_radar; int access_hrtf; int access_verbosity; ...`.
2. `pc_settings.c:7-23`: add defaults to the `g_pc_settings` initializer.
3. `pc_settings.c:27-72`: append an `[Accessibility]` block to `DEFAULT_SETTINGS`, used on first run.
4. `pc_settings.c:87-124`: `apply_setting` gets `else if (strcmp(key, "access_enabled") == 0) { if (val==0||val==1) g_pc_settings.access_enabled = val; }` and so on. Use globally unique key names, because sections are not namespaces.
5. `pc_settings.c:160-213`: `pc_settings_save` gets `fprintf(f, "\n[Accessibility]\n# ...\naccess_enabled = %d\n", ...)`.
6. `pc_settings.c:306` (`pc_settings_apply`): call `pc_access_settings_changed()` to re-pick the speech backend, set the cue volume, and so on.
7. `pc_settings_menu.c`:
   - add `ITEM_ACCESS_*` to the enum (17-33);
   - add `static const Item tab_access_items[] = {...};`;
   - add `{ "Access", TAB_ITEMS(tab_access_items) }` to `s_tabs` (77-82). Keep the tab name short: the row is centred on 320 virtual pixels with 18 px gaps, and "Accessibility" may overflow;
   - add cases to `recompute_dirty` (244-261), `item_cycle` (271-342), `item_format` (344-405) and `item_changed` (407-428);
   - if a setting needs a restart, add it to `item_differs_from_startup` (433-439) and set `restart = 1`.
   - Apply/Back are anchored to the tallest tab (`max_items`), so a long tab moves them down. About 8-9 rows fit (`y0 = 78`, `line_h = 15`, and the screen is 240 tall).
8. Font: only the game-font ASCII subset renders (`glyph_ok`, pc_settings_menu.c:217-228). Avoid `* + / ; \ [ ] ^ ~ #` in labels. Speech is not affected.

---

## 6. Logging and diagnostics

- `int g_pc_verbose` (pc_main.c:26; `extern` in pc_platform.h:69) is set by `--verbose` or `-v`.
- `pc_main.c:336-347`: unless verbose or `--profile`, `freopen("NUL","w",stdout)` and the same for stderr, so `printf` output is discarded. In verbose mode stdout and stderr are unbuffered.
- The exe is linked with `-mwindows` unless configured with `-DPC_CONSOLE=ON` (CMakeLists.txt:13, 513-515), so there is no console window. Started from an MSYS2/mintty shell, output still appears through the inherited pipes. Started from cmd or Explorer, it does not, unless redirected (`AnimalCrossing.exe --verbose > log.txt 2>&1`).
- `PC_DIAG(limit, fmt, ...)` (`pc/include/pc_diag.h`) is a rate-limited `printf("[PC] " fmt)`. **It compiles away unless `PC_VERBOSE_DIAG` is defined**, and nothing defines it. Avoid it for access logs.
- `OSReport` and `OSVReport` (pc_os.c:304-316) `vprintf` only when `g_pc_verbose`.
- Existing convention: `printf("[TAG] ...")` (`[AUDIO]`, `[Settings]`, `[PAUSE]`, `[STUTTER]`, `[access]`).
- **Recommended for the access layer:** a `pc_access_log(fmt, ...)` that always appends to `access_log.txt` (flushed each line; open it relative to the exe directory with `GetModuleFileNameW`, not the CWD), echoes to stdout when `g_pc_verbose`, and optionally calls `OutputDebugStringA` (visible in DebugView). Blind testers can then send the file. Log the backend chosen, the DLL load result, and every spoken string when `access_debug = 1`.

---

## 7. CMake, linking, DLLs, toolchain

### 7.1 Toolchain (already installed; nothing to install for building)

- MSYS2 at `C:/msys64` with packages `mingw-w64-i686-gcc-16.2.0-6`, `mingw-w64-i686-cmake-4.4.4-3`, `mingw-w64-i686-ninja-1.13.2-1` and `mingw-w64-i686-SDL2-2.32.10-1` (real SDL2, not sdl2-compat). The docs say GCC 15.x; the installed version is 16.2.0.
- The existing build directory `pc/build32` was configured with **Ninja**: `CMAKE_C_COMPILER=C:/msys64/mingw32/bin/cc.exe`, `SDL2_DIR=C:/msys64/mingw32/lib/cmake/SDL2`, linked against `libSDL2.dll.a` with `SDL2.dll` copied post-build. `bin/` is empty, so it has not been built yet.
- **Build command:** run `export PATH=/c/msys64/mingw32/bin:$PATH` (or `$env:PATH = "C:\msys64\mingw32\bin;" + $env:PATH` in PowerShell), then `cmake --build C:/Users/<user>/ACGC-PC-Port/pc/build32 -j`.
- **Do not run `build_pc.sh` as-is.** It requires `MSYSTEM=MINGW32` and runs `cmake .. -G "MinGW Makefiles"` when `Makefile` is missing. The directory has a Ninja cache, so CMake would fail with a generator mismatch. Either use `cmake --build` or delete `pc/build32` first.
- Flags: `-O2 -fno-strict-aliasing -fwrapv` (CMakeLists.txt:48-52). The documentation's "-O0" note is outdated. The defines are `TARGET_PC VERSION=0 F3DEX_GBI_2 NDEBUG BUGFIXES _LANGUAGE_C PC_ENHANCEMENTS KEYBOARD_TYPING` (34-43), and C11 / C++17.
- The build must be 32-bit (`pc_platform.h:5-9` has `#error` otherwise). Any DLL you load must be **x86 (PE32)**.

### 7.2 Adding source files

- `PC_SOURCES` is an explicit list (CMakeLists.txt:268-301). The glob added at **381-382** now picks up `src/pc_access*.c` automatically. For other names, add `${CMAKE_CURRENT_SOURCE_DIR}/src/<file>.c` to the list. Files in `PC_SOURCES` get `-Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-comment -Wno-unused-function -Wno-builtin-declaration-mismatch` (391-403).
- Headers in `pc/include` are already on the include path (68). PC code includes `pc_platform.h`, which pulls in SDL, glad, the C std headers and, on Windows, `windows.h` with `WIN32_LEAN_AND_MEAN`, `NOMINMAX` and `#undef near/far`. Including decomp headers (`m_*.h`, `audio.h`, `game.h`) from PC files is fine and already done (pc_pause_menu.c, pc_settings.c).
- Glob caveat: `CONFIGURE_DEPENDS` makes Ninja re-check the glob on every build, so new files are found without a manual reconfigure.

### 7.3 Link libraries

- Explicit libraries: `glad SDL2::SDL2` (425) and `opengl32 winmm imm32 version setupapi` (432).
- **CMake's MinGW default standard libraries already add** `-lkernel32 -luser32 -lgdi32 -lwinspool -lshell32 -lole32 -loleaut32 -luuid -lcomdlg32 -ladvapi32` (CMakeCache `CMAKE_C_STANDARD_LIBRARIES`; `-lole32` and `-luuid` are visible in build.ninja). COM functions (`CoInitializeEx`, `CoCreateInstance`) therefore link with no change.
- The MinGW runtime is linked statically: `-static-libgcc -static-libstdc++` plus a stripped `libwinpthread` (495-509).

### 7.4 SAPI with MinGW-w64 (verified)

- The headers exist: `C:/msys64/mingw32/include/sapi.h`, which selects `sapi54.h`, `sapi53.h` or `sapi51.h` by `_WIN32_WINNT`, plus `sphelper.h`. C vtable macros (`ISpVoice_Speak`, `ISpVoice_SetRate`, `ISpVoice_SetVolume`, `ISpVoice_Release`) are available with `#define COBJMACROS`.
- `CLSID_SpVoice` and `IID_ISpVoice` are not in `libuuid.a`. They are in **`libsapi.a`** (`C:/msys64/mingw32/lib/libsapi.a`).
- Test, in the scratchpad: `.../scratchpad/research/sapitest/sapitest.c` compiled with `gcc -std=c11 -Wall -Wextra -O2 ... -lole32 -luuid -lsapi` linked cleanly. Without `-lsapi` the linker reported undefined `IID_ISpVoice` and `CLSID_SpVoice`.
- Fix choices: `target_link_libraries(ac_pc ... sapi)`, or define the GUIDs locally (values from sapi51.h:5762 and 19555):

```c
static const GUID kCLSID_SpVoice = {0x96749377,0x3391,0x11d2,{0x9e,0xe3,0x00,0xc0,0x4f,0x79,0x73,0x96}};
static const GUID kIID_ISpVoice  = {0x6c44df74,0x72b9,0x4992,{0xa1,0xec,0xef,0x99,0x6e,0x04,0x22,0xd4}};
```

Minimal SAPI use (sketch; best run on a dedicated speech thread):

```c
#define COBJMACROS
#include <windows.h>
#include <sapi.h>
CoInitializeEx(NULL, COINIT_MULTITHREADED);          /* on your own thread */
ISpVoice* v = NULL;
CoCreateInstance(&kCLSID_SpVoice, NULL, CLSCTX_ALL, &kIID_ISpVoice, (void**)&v);
ISpVoice_SetRate(v, rate /* -10..10 */); ISpVoice_SetVolume(v, vol /* 0..100 */);
ISpVoice_Speak(v, wtext, SPF_ASYNC | SPF_IS_NOT_XML | (interrupt ? SPF_PURGEBEFORESPEAK : 0), NULL);
```

COM apartment: SDL2 is believed to `CoInitializeEx(APARTMENTTHREADED)` the main thread during `SDL_Init(SDL_INIT_GAMECONTROLLER)` (its DirectInput joystick init calls `WIN_CoInitialize`). That makes the main thread STA, and a second `CoInitializeEx` with MTA on it would return `RPC_E_CHANGED_MODE`. On the main thread, use `COINIT_APARTMENTTHREADED` and accept `S_FALSE`, or, more robustly, own a worker thread with MTA. `SPF_ASYNC` already speaks on SAPI's own thread. Text must be UTF-16: use `MultiByteToWideChar(CP_UTF8, ...)`. The app manifest sets `activeCodePage` to UTF-8 (`pc/res/app.manifest`).

### 7.5 NVDA controller client (if not going through Prism)

- Not present on this machine. NVDA 2026.2 is installed at `C:/Program Files/NVDA` and ships `nvdaHelperLocal/Remote` DLLs, but not the controller client. Download it from NV Access, from the release folder's `nvda_<version>_controllerClient.zip` (verify the URL). Older zips contain `nvdaControllerClient32.dll` and `nvdaControllerClient64.dll`. Newer ones (2024.1 and later) use per-architecture folders with `x86/nvdaControllerClient.dll`. **Try both names.** The license is LGPL-2.1 (stardew-access ships `LICENSE-NVDA`).
- Exports (undecorated names; `__stdcall` on x86; MIDL RPC client; return `error_status_t`, an `unsigned long`, 0 = success):

```c
typedef unsigned long (__stdcall *PFN_nvdaController_testIfRunning)(void);
typedef unsigned long (__stdcall *PFN_nvdaController_speakText)(const wchar_t* text);
typedef unsigned long (__stdcall *PFN_nvdaController_cancelSpeech)(void);
typedef unsigned long (__stdcall *PFN_nvdaController_brailleMessage)(const wchar_t* message);
/* GetProcAddress(h, "nvdaController_testIfRunning") etc. testIfRunning()==0 ⇒ NVDA is running */
```

- Load it safely from the exe directory, not the CWD:

```c
static HMODULE load_beside_exe(const wchar_t* name) {
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return NULL;
    wchar_t* slash = wcsrchr(path, L'\\');
    if (!slash || (size_t)(slash - path) + 1 + wcslen(name) >= MAX_PATH) return NULL;
    wcscpy(slash + 1, name);
    return LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
}
```

- RPC calls are short, but they block. To avoid frame hitches, move speech to a worker thread (`SDL_CreateThread` with a mutex and condition-variable queue). That thread must not call SDL video functions. The current `pc_access_speech.c` calls Prism on the game thread.
- JAWS (optional): the COM ProgID `FreedomSci.JawsApi` through `IDispatch`, method `SayString(text, flush)`. Prism and Tolk already cover it.

### 7.6 Post-build copy of extra files into `bin/` (existing patterns)

Shaders (CMakeLists.txt:444-451):

```cmake
add_custom_command(TARGET ac_pc POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/bin/shaders"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/default.vert"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/default.frag"
        "${CMAKE_BINARY_DIR}/bin/shaders/"
    COMMENT "Copying shader files to bin/shaders/"
)
```

SDL2.dll (453-468) uses `find_file(SDL2_DLL_PATH SDL2.dll PATHS ...)` and then `copy_if_different`. The accessibility DLLs block is at 472-493 (see 0.1).

Template for more optional files, such as an NVDA client, earcon WAVs or docs:

```cmake
set(PC_ACCESS_OPTIONAL "${CMAKE_CURRENT_SOURCE_DIR}/lib/nvda/nvdaControllerClient32.dll")
if(WIN32 AND EXISTS "${PC_ACCESS_OPTIONAL}")
    add_custom_command(TARGET ac_pc POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PC_ACCESS_OPTIONAL}" "${CMAKE_BINARY_DIR}/bin/"
        COMMENT "Copying NVDA controller client to bin/")
    install(FILES "${PC_ACCESS_OPTIONAL}" DESTINATION bin)
endif()
# a whole folder:
# COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/access_sounds" "${CMAKE_BINARY_DIR}/bin/access_sounds"
```

Note that `copy_if_different` of a missing file fails the build, so guard optional files with `if(EXISTS)`. `build_pc.sh` creates `bin/rom`, `bin/texture_pack` and `bin/save`. The disc image goes in `pc/build32/bin/rom/`; an untracked `Animal Crossing (USA).iso` already sits in the repo root and could be moved or copied there. Disc search order: `rom/`, then `orig/`, then the CWD (see pc_disc.c).

---

## 8. Other gotchas for the access layer

### 8.1 Window title updates cause screen reader chatter (high priority)

`pc_vi.c:119-134` calls `SDL_SetWindowTitle("Animal Crossing - %.1f FPS")` every 60 frames, and `pc_main.c:126` changes the title on F3. The SDL window is the focus object, and NVDA typically announces name changes of the focused object, so users may hear the FPS every second. When accessibility is on, skip the FPS title update, for example `if (!g_pc_settings.access_enabled)` around that block.

### 8.2 Game text encoding

Game text uses the AC font charset, not ASCII or UTF-8. `pc_typing.c:37-97` (`pc_utf8_to_game_code`) maps UTF-8 to game codes, and the `CHAR_*` defines are in `include/m_font.h`. Build the reverse table for speech.

### 8.3 Settings menu blocks the title demo

`m_titledemo.c:229-241` stops the title demo while `pc_settings_menu_active()`. You can reuse this to "hold" other systems.

### 8.4 Pause cannot open while...

Pause is blocked while `g_pc_title_main_menu_visible` (set every frame in `aAL_actor_draw`, ac_animal_logo.c:875-879) or `g_pc_nes_active`. Narrate a refusal if Esc does nothing.

### 8.5 Speech and cue timing relative to SFX

Your hook in poll events runs before `graph_audio_gameframe` in the same `graph_main`. A `sAdo_SysTrgStart` issued there is emitted by that frame's `Na_GameFrame`; the producer adds about 70 ms of ring latency on top. The separate cue device has about 10-20 ms latency.

### 8.6 Focus loss

SDL clears its keyboard state when the window loses focus. Gamepad events are ignored in the background (`SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS` is not set). The game keeps running unfocused, with no auto-pause. Consider auto-pausing or announcing when focus is regained (`SDL_WINDOWEVENT_FOCUS_GAINED/LOST`, which are not handled today).

### 8.7 Speedhack

F3 multiplies `dt` by 10 (graph.c:481-486). Timers in your code should use real time (`SDL_GetTicks`, `SDL_GetPerformanceCounter`), not game frames, unless you intend them to scale.

### 8.8 Time sources

`OSGetTime()` (pc_os.c:26-33) is based on the performance counter at `GC_TIMER_CLOCK` (40.5 MHz) ticks. `pc_frame_counter` (`u32`, pc_vi.c:12) counts presented frames. `graph->dt` and `graph->dt_num_60fps_frames` hold the per-frame delta.

---

## 9. Concrete hook list (file:line), summary

1. `pc/src/pc_main.c:385`: after `pc_platform_init();`, call `pc_access_init()`. `pc_main.c:134` (`pc_platform_shutdown`): call `pc_access_shutdown()` first.
2. `pc/src/pc_main.c:181-185`: inside `case SDL_KEYDOWN`, after the capture check, `if (pc_access_handle_event(&event)) break;`. Add `case SDL_KEYUP:` and `SDL_CONTROLLERBUTTONUP:` cases. Do the same for `case SDL_CONTROLLERBUTTONDOWN` (208-212). Optionally handle `SDL_WINDOWEVENT_FOCUS_*` (173-177).
3. `pc/src/pc_main.c:236-237`: after the event loop, `pc_access_frame();`. The alternative or addition is `src/graph.c:389` after `pc_pause_menu_draw(game);` (has the `GAME*`).
4. `pc/src/pc_pad.c:57`: `keys = pc_access_filter_keys(keys);` (masking). `pc_pad.c:172-174`: `pc_access_apply_virtual_pad(&status[0]);`.
5. `pc/src/pc_audio.c:86-91`: optional mix hook, if not using the separate device.
6. `pc/src/pc_pause_menu.c`: add `pc_pause_menu_focus()` or speak inside `handle_action` (90) and `pc_pause_menu_toggle` (39).
7. `pc/src/pc_settings_menu.c`: add `pc_settings_menu_describe()` (5.3), an Access tab (5.5), and speak on enter (516).
8. `pc/include/pc_settings.h:8-24` and `pc/src/pc_settings.c:7, 27, 87, 160, 306`: add the accessibility settings.
9. `pc/src/pc_vi.c:119-134`: suppress FPS title updates when access is enabled.
10. `pc/CMakeLists.txt`: sources are already globbed (381-382). Add `sapi` to `target_link_libraries` (432) if you use SAPI GUID symbols, add optional DLL copies like 472-493, and optionally add `PC_ACCESS` to `add_compile_definitions` (34-43).
