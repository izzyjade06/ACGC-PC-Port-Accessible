# Non-gameplay scenes and game flow — accessibility research report

Repo: `C:/Users/<user>/ACGC-PC-Port` (all paths below are relative to it unless absolute).
Scope: boot → title → save/player selection → intro train ride with Rover → arrival → Tom Nook house
selection → part-time job; save & quit; pause; scene/acre transitions and human-readable location
names; initial_menu / memory-card warnings; game-class (dlftbl) detection.

Everything here was read from source; nothing in the repo was modified.

---------------------------------------------------------------------------------------------------

## 0. TL;DR for the implementer

* There are only **two "real" game classes** a player ever sees: `trademark` (Nintendo logo, a
  few seconds) and `play`. **Everything else — the title screen, the "player select" screens,
  the save screen, the train ride, the town, every interior — is a `play` game class with a
  different scene id** (`Save_Get(scene_no)` / `play->scene_id`). `first_game` and `second_game`
  last a few frames; `famicom_emu` is the NES emulator; `prenmi` is the soft-reset fade.
  `select`, `player_select`, `save_menu` are **debug-only** and unreachable in normal play
  (pc/DOCUMENTATION.md's "player_select (scene 19)" is misleading: scene 19 is
  `SCENE_PLAYERSELECT`, a *play* scene, not the `player_select` game class).
* Detect the current game class by comparing `gamePT->cleanup` against the exported
  `xxx_cleanup` functions (all extern), or `gamePT->exec == play_main` for play.
  `gamePT` is `GAME*` (include/game.h:79). It is `NULL` between game classes.
* Every scene change destroys the `GAME_PLAY` and mallocs a new one (`graph_proc`,
  src/graph.c:441-512). Detect "new location" by polling: new `gamePT` pointer OR
  `gamePT->frame_counter` went backwards OR `Save_Get(scene_no)` changed. No hook needed.
* All of the "menus" in the boot flow (player select, options, erase data, set time, save &
  quit) are **NPC dialogues with choice windows** driven by `mDemo`/`mMsg`/`mChoice`. If the
  dialogue/choice layer (separate research) is spoken, these screens are mostly accessible
  automatically. This report adds *context* (which screen, what the choices mean, which NPC)
  and covers the parts that are *not* dialogue: the title menu (PC `Start Game / Options / Quit
  Game`), Nintendo logo, name/town-name editor (`mSM_OVL_LEDIT`), clock editor
  (`mSM_OVL_TIMEIN`), wordless cutscenes (train, Rover's phone call, arrival), the house
  selection walk, PC pause menu (`Resume / Settings / Quit Game`), scene/acre narration.
* Minimal hooks recommended (details in §9):
  1. `src/graph.c` `graph_main()` (PC variant, after `game_main(game)` at ~line 385, next to
     `pc_pause_menu_draw(game)` at line 389): `pc_access_frame(game);`
  2. `pc/src/pc_main.c` `pc_platform_poll_events()` (~line 189, before ESC handling):
     `if (pc_access_handle_event(&event)) break;`
  3. `pc/src/pc_pause_menu.c`: expose `cur_page/main_sel/confirm_sel` (they are `static`) via
     getters, or call a speak hook from `handle_action()`.
  4. Optional: `pc_settings_menu.c` getters (tab/selection/value text) — title "Options" and
     pause "Settings" share it.
  Everything else in this report can be done by polling.

---------------------------------------------------------------------------------------------------

## 1. Game classes ("dlftbls") and how to tell which one is running

### 1.1 `struct game_s` (include/game.h:16-34) — verbatim

```c
/* sizeof(struct game_s) == 0xE0 */
struct game_s {
  /* 0x0000 */ GRAPH* graph;
  /* 0x0004 */ void (*exec)(struct game_s* );
  /* 0x0008 */ void (*cleanup)(struct game_s*);
  /* 0x000C */ void (*next_game_init)(struct game_s*);
  /* 0x0010 */ size_t next_game_class_size;
  /* 0x0014 */ pad_t pads[MAXCONTROLLERS];
  /* 0x0074 */ int pad_initialized;
  /* 0x0078 */ THA tha;
  /* 0x0088 */ GameAlloc gamealloc;
  /* 0x009C */ u8 doing_point;
  /* 0x009D */ u8 doing_point_specific; /* game class specific? */
  /* 0x009E */ u8 disable_display;
  /* 0x009F */ u8 doing;
  /* 0x00A0 */ u32 frame_counter;
  /* 0x00A4 */ int disable_prenmi;
  /* 0x00A8 */ MCON mcon;
};
```

Globals (src/game.c): `GAME* gamePT` (line 26, set in `game_ct` line 217, cleared in `game_dt`
line 249) and `GAME* game_class_p` (line 37, set by graph_proc before `game_ct`, cleared after
free). `game->frame_counter` is reset to 0 in `game_ct` (line 221) and incremented once per frame
in `game_main` (line 164). `game->doing` becomes FALSE when the class wants to end
(`GAME_GOTO_NEXT`), and `next_game_init` then names the next class (`game_get_next_game_init`).

### 1.2 dlftbl list (src/game/m_game_dlftbls.c:22-36) — verbatim

```c
DLFTBL_GAME game_dlftbls[] = {
  DLFTBL_MAKE(first_game, FIRST),            /* 0 */
  DLFTBL_MAKE(select, SELECT),               /* 1 debug scene select */
  DLFTBL_MAKE(play, PLAY),                   /* 2 */
  DLFTBL_MAKE(second_game, SECOND),          /* 3 */
  DLFTBL_NULL(), /* removed & unused _GAME entry */  /* 4 */
  DLFTBL_MAKE(trademark, TRADEMARK),         /* 5 */
  DLFTBL_MAKE(player_select, PLAYER_SELECT), /* 6 debug player select */
  DLFTBL_MAKE(save_menu, SAVE_MENU),         /* 7 debug save menu */
  DLFTBL_MAKE(famicom_emu, FAMICOM_EMU),     /* 8 NES emulator */
  DLFTBL_MAKE(prenmi, PRENMI),               /* 9 soft-reset fade */
#ifdef TARGET_PC
  DLFTBL_MAKE(pc_model_viewer, MODEL_VIEWER),  /* Index 10 */
#endif
};
```

The main loop is `graph_proc()` (src/graph.c:441-512): for each dlftbl it mallocs the class,
`game_ct()` → `init`, loops `graph_main()` while `game->doing`, then picks the next dlftbl from
`game->next_game_init` (`game_get_next_game_dlftbl`, src/graph.c:81-110), `game_dt()`, `free()`.

### 1.3 Real transitions (all `GAME_GOTO_NEXT` call sites)

| From | To | Where |
|---|---|---|
| first_game | second_game | src/first_game.c:16 (immediately in init) |
| second_game | trademark | src/second_game.c:38 (when audio restarted + pad seen / >3 frames) |
| trademark | play (`SCENE_TITLE_DEMO`) | src/game/m_trademark.c:183 |
| play | play (scene change) | src/game/m_play.c:218 `Game_play_change_scene_move_end` |
| play | trademark (back to title / title-demo timeout / game end) | src/game/m_play.c:214 |
| play | famicom_emu (NES) | src/game/m_play.c:210 |
| famicom_emu | play | src/game/m_scene.c:591 `return_emu_game` |
| any | prenmi (reset button) | src/graph.c:437 |
| prenmi | second_game | src/game/m_prenmi.c:13 |
| player_select/select/save_menu | (debug only) | src/player_select.c:120, src/game/m_select.c:25, src/save_menu.c:98 |

### 1.4 Identify the running class (polling)

All `*_cleanup` functions are `extern` and are assigned to `game->cleanup` in each `*_init`:

```c
#include "first_game.h" "second_game.h" "m_trademark.h" "m_play.h" "famicom_emu.h"
#include "m_prenmi.h" "player_select.h" "m_select.h" "save_menu.h"

enum { ACC_GAME_NONE, ACC_GAME_BOOT, ACC_GAME_TRADEMARK, ACC_GAME_PLAY, ACC_GAME_NES,
       ACC_GAME_RESET, ACC_GAME_DEBUG };

static int acc_game_class(void) {
    GAME* g = gamePT;
    if (g == NULL) return ACC_GAME_NONE;
    if (g->exec == play_main || g->cleanup == play_cleanup) return ACC_GAME_PLAY;
    if (g->cleanup == trademark_cleanup)   return ACC_GAME_TRADEMARK;
    if (g->cleanup == famicom_emu_cleanup) return ACC_GAME_NES;      /* also g_pc_nes_active */
    if (g->cleanup == prenmi_cleanup)      return ACC_GAME_RESET;
    if (g->cleanup == first_game_cleanup || g->cleanup == second_game_cleanup) return ACC_GAME_BOOT;
    return ACC_GAME_DEBUG; /* select / player_select / save_menu / pc_model_viewer */
}
```

Note `play_init` sets `game->exec = play_main; game->cleanup = play_cleanup;`
(src/game/m_play.c:466-467). `famicom_emu_main` is also extern. PC flag `g_pc_nes_active`
(pc/src/pc_pause_menu.c:20) is 1 while the emulator runs.

"About to leave this class": `gamePT->doing == FALSE` and `gamePT->next_game_init` tells where
(`trademark_init` → "Returning to title", `famicom_emu_init` → "Starting NES game").

---------------------------------------------------------------------------------------------------

## 2. Scene ids (play scenes) and human names

### 2.1 `enum scene_table` (include/m_scene_table.h:30-85) with numeric values

`Save_Get(scene_no)` (`common_data.save.save.scene_no`, `int`) is the scene being played;
`play->scene_id` (`s16`, GAME_PLAY+0xE0) is set from it in `Gameplay_Scene_Read`
(src/game/m_play.c:958-1023). `Common_Get(last_scene_no)` is the previous scene (set in
`Game_play_change_scene_move_end`, m_play.c:217-221; `-1` after `common_data_reinit`).

| # | enum | Recommended spoken name | Notes |
|---|---|---|---|
| 0 | SCENE_TEST1 | Test field 1 | debug |
| 1 | SCENE_TEST2 | Test field 2 | debug; also placeholder "outside" entry in many interior door tables |
| 2 | SCENE_TEST3 | Test field 3 | debug |
| 3 | SCENE_WATER_TEST | Water test | debug |
| 4 | SCENE_FOOTPRINT_TEST | Footprint test | debug |
| 5 | SCENE_NPC_TEST | NPC test | debug |
| 6 | SCENE_NPC_HOUSE | "<Villager>'s house" | owner = `Common_Get(house_owner_name)` (§7.4) |
| 7 | SCENE_FG | "<Town name>" + acre | outdoors (§7.5) |
| 8 | SCENE_RANDOM_NPC_TEST | Random NPC test | debug |
| 9 | SCENE_SHOP0 | Nook's Cranny | shop level 0 |
| 10 | SCENE_BG_TEST_NO_RIVER | BG test | debug |
| 11 | SCENE_BG_TEST_RIVER | BG test | debug |
| 12 | SCENE_BROKER_SHOP | Crazy Redd's tent | NPC SP_NPC_EV_BROKER2 |
| 13 | SCENE_FIELD_TOOL_INSIDE | Field tool (inside) | debug |
| 14 | SCENE_POST_OFFICE | Post office | SP_NPC_POST_GIRL (Pelly/Phyllis) |
| 15 | SCENE_START_DEMO | Train (intro ride with Rover) | first player of a new town |
| 16 | SCENE_START_DEMO2 | Train (Rover) | new resident in an existing town |
| 17 | SCENE_POLICE_BOX | Police station | SP_NPC_POLICE2 |
| 18 | SCENE_BUGGY | Katrina's tent (fortune teller) | SP_NPC_GYPSY |
| 19 | SCENE_PLAYERSELECT | First-time setup (K.K. Slider) | no save data |
| 20 | SCENE_MY_ROOM_S | House, main floor (small) | |
| 21 | SCENE_MY_ROOM_M | House, main floor (medium) | |
| 22 | SCENE_MY_ROOM_L | House, main floor (large) | |
| 23 | SCENE_CONVENI | Nook 'n' Go | shop level 1 |
| 24 | SCENE_SUPER | Nookway | shop level 2 |
| 25 | SCENE_DEPART | Nookington's, first floor | shop level 3 |
| 26 | SCENE_TEST5 | Test 5 | debug |
| 27 | SCENE_PLAYERSELECT_2 | Start menu (villager) — "who are you?" | save exists |
| 28 | SCENE_PLAYERSELECT_3 | Save data / clock problem (K.K. Slider) | bad save or RTC crash |
| 29 | SCENE_DEPART_2 | Nookington's, second floor | |
| 30 | SCENE_EVENT_ANNOUNCEMENT | Event announcement | black screen + event title message |
| 31 | SCENE_KAMAKURA | Igloo | |
| 32 | SCENE_FIELD_TOOL | Field tool | debug |
| 33 | SCENE_TITLE_DEMO | Title screen | demo town + ANIMAL_LOGO actor |
| 34 | SCENE_PLAYERSELECT_SAVE | Save menu (villager) | after Gyroid "save" |
| 35 | SCENE_MUSEUM_ENTRANCE | Museum entrance hall | |
| 36 | SCENE_MUSEUM_ROOM_PAINTING | Museum, art gallery | |
| 37 | SCENE_MUSEUM_ROOM_FOSSIL | Museum, fossil room | |
| 38 | SCENE_MUSEUM_ROOM_INSECT | Museum, insect room | |
| 39 | SCENE_MUSEUM_ROOM_FISH | Museum, aquarium | |
| 40 | SCENE_MY_ROOM_LL1 | House, main floor (biggest) | has upstairs |
| 41 | SCENE_MY_ROOM_LL2 | House, upstairs | floor no. 1 |
| 42 | SCENE_MY_ROOM_BASEMENT_S | House, basement | floor no. 2 |
| 43 | SCENE_MY_ROOM_BASEMENT_M | House, basement | |
| 44 | SCENE_MY_ROOM_BASEMENT_L | House, basement | |
| 45 | SCENE_MY_ROOM_BASEMENT_LL1 | House, basement | |
| 46 | SCENE_NEEDLEWORK | Able Sisters | |
| 47 | SCENE_COTTAGE_MY | Your island cottage | |
| 48 | SCENE_COTTAGE_NPC | Islander's cottage | name from `Common_Get(island_npclist[0])` |
| 49 | SCENE_START_DEMO3 | Train (travelling, Rover or Blanca) | |
| 50 | SCENE_LIGHTHOUSE | Lighthouse | |
| 51 | SCENE_TENT | Camper's tent | SP_NPC_EV_SUMMERCAMP_0 |
| 52 | SCENE_NUM | | |

Helper macros already exist (include/m_scene_table.h:87-103): `mSc_IS_SCENE_PLAYER_HOUSE_ROOM`,
`mSc_IS_SCENE_PLAYER_ROOM`, `mSc_IS_SCENE_BASEMENT`, `mSc_IS_SCENE_MUSEUM_ROOM`.
Floor helper: `mFI_GetPlayerHouseFloorNo(scene)` / `mFI_GetNowPlayerHouseFloorNo()`
(src/game/m_field_info.c:500-529) returns 0 main floor, 1 upstairs (LL2), 2 basement, -1 other.

**There are no location-name strings in the game for scenes** (the debug `m_select.c` table at
src/game/m_select.c:37+ is half-width katakana). Ship an English name table like the one above.
ROM string table access exists if needed: `mString_Load_StringFromRom(u8* dst, int len, int
str_no)` (include/m_string.h:16); e.g. `0x6CD + slot` = memory-card slot names ("Slot A/B").

### 2.2 Scene → field id (alternative classification)

`mFI_GetFieldId()` (src/game/m_field_info.c:49) returns `g_fdinfo->field_id`;
`mFI_GET_TYPE(id)` = `id & 0xF000`. Field ids (include/m_field_info.h:81-114):
`mFI_FIELD_FG` (outdoor), `mFI_FIELD_ROOM_SHOP0`=0x3001 … `mFI_FIELD_ROOM_TENT`=0x3012,
`mFI_FIELD_NPCROOM0`, `mFI_FIELD_DEMO_STARTDEMO/2/PLAYERSELECT/STARTDEMO3`,
`mFI_FIELD_PLAYER0_ROOM..PLAYER3_ROOM` (`mFI_GET_PLAYER_ROOM_NO(id)` gives which of the four
houses you're in). `Common_Get(field_type)` is `mFI_FIELDTYPE_*`.

---------------------------------------------------------------------------------------------------

## 3. `GAME_PLAY` and the transition machinery

### 3.1 `struct game_play_s` (include/m_play.h:77-125) — verbatim

```c
/* sizeof(struct game_play_s) == 0x2600 */
struct game_play_s {
    /* 0x0000 */ GAME game;
    // TODO: finish
    /* 0x00E0 */ s16 scene_id;
    /* 0x00E4 */ mFI_block_tbl_c block_table;
    /* 0x00F4 */ mFI_block_tbl_c last_block_table;
    /* 0x0104 */ u8 _0104[0x010C - 0x0104];
    /* 0x010C */ Scene_Word_u* current_scene_data;
    /* 0x0110 */ Object_Exchange_c object_exchange;
    /* 0x1A68 */ View view;
    /* 0x1B88 */ Camera2 camera;
    /* 0x1CC0 */ Kankyo kankyo;
    /* 0x1D90 */ Global_light global_light;
    /* 0x1DA0 */ pause_t pause;
    /* 0x1DA8 */ Actor_info actor_info;
    /* 0x1DEC */ Submenu submenu;
    /* 0x1FA4 */ s8 submenu_ground_idx;
    /* 0x1FA8 */ char* submenu_ground_tex[2];
    /* 0x1FB0 */ char* submenu_ground_pallet[2];
    /* 0x1FB8 */ PreRender prerender;
    /* 0x2000 */ Door_info_c door_info;
    /* 0x2008 */ int next_scene_no;
    /* 0x200C */ MtxF projection_matrix;
    /* 0x204C */ MtxF billboard_matrix;
    /* 0x208C */ Mtx* billboard_mtx_p;
    /* 0x2090 */ u32 game_frame;
    /* 0x2094 */ u8 _2094;
    /* 0x2095 */ u8 actor_data_num;
    /* 0x2096 */ u8 ctrl_actor_data_num;
    /* 0x2097 */ u8 obj_bank_data_num;
    /* 0x2098 */ Actor_data* player_data;
    /* 0x209C */ Actor_data* actor_data;
    /* 0x20A0 */ s16* ctrl_actor_data;
    /* 0x20A4 */ s16* obj_bank_data;
    /* 0x20A8 */ int _20A8;
    /* 0x20AC */ Event_c event;
    /* 0x20D0 */ u8 fb_fade_type;
    /* 0x20D1 */ u8 fb_wipe_type;
    /* 0x20D2 */ u8 fb_mode;
    /* 0x20D3 */ u8 fb_wipe_mode;
    /* 0x20D8 */ fbdemo_wipe fbdemo_wipe;
    /* 0x2318 */ fbdemo_fade color_fade;
    /* 0x2328 */ CollisionCheck_c collision_check;
    /* 0x23F8 */ DRAW_CHK_PROC draw_chk_proc; // only used by mikanbox actor
    /* 0x23FC */ rgba8888 fade_color_value;
    /* 0x2400 */ Scene_data_status_c* scene_data_status;
    /* 0x2404 */ u8 _2400[0x2600 - 0x2404];
};
```

Access: `GAME_PLAY* play = (GAME_PLAY*)gamePT;` only when `gamePT->exec == play_main`.

### 3.2 Fade / wipe enums (include/m_play.h:25-72) — verbatim with values

```c
enum {
    FADE_TYPE_NONE,              /* 0 */
    FADE_TYPE_IN,                /* 1  scene fading in (set by play_init) */
    FADE_TYPE_OUT,               /* 2  normal scene change (goto_other_scene) */
    FADE_TYPE_OUT_START_EMU,     /* 3  -> NES emulator */
    FADE_TYPE_OUT_RETURN_TITLE,  /* 4  -> trademark/title (save&quit, return title) */
    FADE_TYPE_OUT_GAME_END_TRAIN,/* 5  -> title after leaving on train w/o travelling */
    FADE_TYPE_OUT_GAME_END,      /* 6 */
    FADE_TYPE_LOCK,              /* 7 */
    FADE_TYPE_SELECT,            /* 8  title "Start Game" -> player select scene */
    FADE_TYPE_DEMO,              /* 9  demo scene changes (save screen, etc.) */
    FADE_TYPE_SELECT_END,        /* 10 title demo timed out -> trademark */
    FADE_TYPE_EVENT,             /* 11 event announcement -> scene */
    FADE_TYPE_OTHER_ROOM,        /* 12 museum rooms / dept. store floors (music continues) */
    FADE_TYPE_OUT_NO_RESTART,    /* 13 */
    FADE_TYPE_NUM
};
enum { WIPE_TYPE_NORMAL, WIPE_TYPE_TRIFORCE, WIPE_TYPE_FADE_WHITE, WIPE_TYPE_FADE_BLACK,
       WIPE_TYPE_CIRCLE_LEFT, WIPE_TYPE_CIRCLE_RIGHT, WIPE_TYPE_EVENT, WIPE_TYPE_NUM };
enum { WIPE_MODE_NONE, WIPE_MODE_CREATE, WIPE_MODE_INIT, WIPE_MODE_MOVE, WIPE_MODE_NUM };
enum { FBDEMO_MODE_NONE, FBDEMO_MODE_CREATE, FBDEMO_MODE_INIT, FBDEMO_MODE_MOVE, FBDEMO_MODE_NUM };
```

How a scene change runs (src/game/m_play.c):
1. Something calls `goto_other_scene(play, &door_data, update_player)` (src/game/m_scene.c:512-547):
   sets `play->fb_fade_type = FADE_TYPE_OUT` (unless already wiping → returns 2), copies the door
   data into `Common_Get(door_data)` with `next_scene_id = target + 1`, sets
   `play->next_scene_no = target`, wipe type, freezes the player (`mPlib_request_main_invade_type1`).
   `goto_next_scene(play, idx, ...)` (m_scene.c:549) uses the scene's own door table
   `play->door_info.door_data_p[idx]`.
2. Each frame `Game_play_fbdemo_wipe_proc` (m_play.c:322) creates/inits/moves the wipe
   (`fbdemo_wipe1` iris, `fbdemo_triforce`, `fbdemo_fade`; src/game/m_fbdemo_*.c — purely visual).
3. When the wipe finishes, `Game_play_fbdemo_wipe_move` (m_play.c:223-320) waits for SFX/BGM to
   fade, then by fade type: `Game_play_change_scene_move_end` (new play with
   `Save_Set(scene_no, play->next_scene_no)`), or trademark, or NES.
4. New `play_init` (m_play.c:404) sets `play->fb_fade_type = FADE_TYPE_IN`; when that wipe
   finishes, `fb_fade_type` returns to `FADE_TYPE_NONE` (the player has control).

Accessibility use:
* "Leaving" cue: `play->fb_fade_type` transitions NONE → OUT/OTHER_ROOM/DEMO/... (you can read
  `play->next_scene_no` to say "Going to the post office").
* "Arrived" cue: new play instance; speak the location name immediately (frame 0–1) or when
  `fb_fade_type` goes IN → NONE (control returned). Recommend: speak at new instance, play a
  short earcon when IN → NONE.
* Door data struct (include/m_scene.h:47-56) — verbatim:

```c
typedef struct door_data_s {
    /* 0x00 */ int next_scene_id;
    /* 0x04 */ u8 exit_orientation;
    /* 0x05 */ u8 exit_type; // 0 = normal, 1 = restart game?
    /* 0x06 */ u16 extra_data;
    /* 0x08 */ s_xyz exit_position;
    /* 0x0E */ mActor_name_t door_actor_name;
    /* 0x10 */ u8 wipe_type;
    /* 0x11 */ u8 pad[3]; // possibly necessary due to struct copy
} Door_data_c;

typedef struct door_info_s {
    /* 0x00 */ u8 num_doors;
    /* 0x04 */ Door_data_c* door_data_p;
} Door_info_c;
```

  `enum { mSc_DIRECT_SOUTH, mSc_DIRECT_SOUTH_EAST, mSc_DIRECT_EAST, mSc_DIRECT_NORTH_EAST,
  mSc_DIRECT_NORTH, mSc_DIRECT_NORTH_WEST, mSc_DIRECT_WEST, mSc_DIRECT_SOUTH_WEST }` (0..7).
  NOTE: `Common_Get(door_data).next_scene_id` is stored **+1** (0 means "no door / fresh start").
  Relevant common data: `door_data` (0x028530), `structure_exit_door_data` (0x028544, where you
  will come out when leaving a building), `event_door_data`, `famicom_emu_exit_door_data`.
* Interior exits: indoor door FG items are `DOOR0 = 0x4000 + n` (index into the scene's door
  table, `Player_actor_set_nextgoto_info_type1`, src/game/m_player_other_func.c_inc:135) and
  `EXIT_DOOR = 0x4080` (leave building → `structure_exit_door_data`). A "list exits" hotkey can
  iterate `play->door_info` (skip entries whose `next_scene_id == SCENE_TEST2`, which are
  placeholders for "outside") plus "exit to town".

### 3.3 Transition struct (include/m_common_data.h) — verbatim

```c
typedef struct transition_s {
    u8 _00; // only set in Global_kankyo_ct?
    u8 fade_rate;
    u8 wipe_rate;
    u8 wipe_type;
} Transition_c;   /* Common_Get(transition), 0xFF = "use default" */
```

---------------------------------------------------------------------------------------------------

## 4. Boot → title (what a new player sees)

### 4.1 Pre-game: initial_menu.c and dvderr (GC only — NOT shown on PC)

`src/static/initial_menu.c` is the GameCube **progressive-scan prompt** shown while the REL loads:
* `menu_step 0` → if B held or progressive mode remembered *and* `VIGetDTVStatus()` → step 1:
  "Display in progressive scan mode? Yes/No" (texture-only text: models `gam_win1_winT_model`,
  `gam_win1_moji_model`, yes/no `gam_win1_moji2/3_model`), D-pad left = Yes, right = No, A
  confirms, 10 s timeout (`INITIAL_MENU_LIMIT_TIME`).
* step 2: confirmation window `gam_win2/3_moji_model` ("progressive on/off") for 3 s.
* The Nintendo logo (`logo_ninT_model`) is drawn during this boot (`step0_make_dl`), plus debug
  text "COPYDATE", "SHOP PROMOTE VERSION" (`JW_JUTReport`) only in test mode.

On PC this never appears: `osCreateThread2`/`osStartThread` are no-ops (pc/src/pc_os.c:197-209 —
"don't actually start threads"), `VIGetDTVStatus()` returns 0 (pc/src/pc_vi.c:147),
`OSGetProgressiveMode()` returns 0 (pc/src/pc_stubs.c:57). `src/static/dvderr.c` ("disc cover
open / no disc / wrong disc / retry / fatal") is drawn only on DVD errors, which the PC disc layer
doesn't produce. **No narration needed.** The only pre-game error on PC is the SDL message box
when the disc image is missing (pc/src/pc_main.c:386-396), which screen readers already read.

The `make_dl_nintendo_logo()` export from initial_menu.c is reused by the trademark scene.

### 4.2 first_game / second_game (src/first_game.c, src/second_game.c)

`first_game_init` → `sys_romcheck()`, ARAM save buffer, `common_data_init()`, → second_game in
the same frame. `second_game` waits for the audio engine restart (`Na_CheckRestartReady`) and
controller 0, 1–4 frames, then → trademark. **On PC the save file is loaded here**:
`pc_save_loaded = pc_save_check_and_load();` (src/second_game.c:95-103;
pc/src/pc_m_card.c:723-778). Silent; optionally speak "Loading" or "Save file found / no save
file" (`extern int pc_save_loaded;`).

### 4.3 Trademark = Nintendo logo (src/game/m_trademark.c)

`GAME_TRADEMARK` (include/m_trademark.h:12-34) — verbatim:

```c
/* sizeof(struct game_trademark_s) == 0x25A70 */
typedef struct game_trademark_s {
  /* 0x000000 */ GAME game;
  /* 0x0000E0 */ View view;
  /* 0x000200 */ xyz_t unused_200; // n64
  /* 0x00020C */ f32 unused_20c; // n64
  /* 0x000210 */ u32 unused_210; // n64
  /* 0x000214 */ int unused_214; // n64
  /* 0x000218 */ int unused_218[15]; // n64
  /* 0x000254 */ int unused_254; // n64
  /* 0x000258 */ int unused_258[38400]; // n64 texture
  /* 0x025A58 */ float alpha;
  /* 0x025A5C */ float logo_timer;
  /* 0x025A5E */ float alpha2;
  /* 0x025A60 */ float move_timer;
  /* 0x025A62 */ s16 unused_25a62; // n64
  /* 0x025A64 */ s16 unused_25a64; // n64
  /* 0x025A66 */ u8 stage;
  /* 0x025A67 */ u8 unused_25a67; // n64
  /* 0x025A68 */ u8 cancel;
  /* 0x025A69 */ u8 check;
  /* 0x025A6C */ int unused_25a6c; // n64
} GAME_TRADEMARK;
```

`stage` state machine (`trademark_move` line 242, `nintendo_logo_move` line 186):
`0` start (title BGM fanfare queued) → `1` wait `move_timer` (16 frames) → `2` logo fades in
(`alpha2`) → `4` logo held `logo_timer` (60 frames); START (`trademark_cancel`, line 222, only in
stage 4 and only if `Common_Get(pad_connected)`) sets `cancel` → `3` fade to black (`alpha`)
→ `5` → `trademark_goto_demo_scene()` (line 109) → play `SCENE_TITLE_DEMO`.

**First boot skips the logo**: `static int mTR_first_flag = TRUE;` (line 35); in init, if set,
`stage = 5` immediately (lines 364-366). It is cleared after the first pass (line 313), so the
logo only appears *between* title-demo loops (after each 60 s demo) and after "return to title".
Each trademark init also runs `common_data_reinit()` (re-reads the save on PC) and
`mEv_SetTitleDemo(mTD_demono_get())` which cycles title demos 1→5.

Narration: when class == trademark and `stage` becomes 2 → say "Nintendo" (optional, quiet).

### 4.4 Title screen = play scene `SCENE_TITLE_DEMO` (33) + ANIMAL_LOGO actor

Scene data src/data/scene/title_demo.c: control actors include `mAc_PROFILE_ANIMAL_LOGO` (index 8);
NPCs walk around a fixed demo town; the player character replays recorded input
(src/game/m_titledemo.c `title_demo_move`, line 230). Title demo number
`mEv_CheckTitleDemo()` (include/m_event.h:56-66): `mEv_TITLEDEMO_STAFFROLL=-9`,
`mEv_TITLEDEMO_LOGO=-1`, `NONE=0`, `START1..START5=1..5`; `mEv_IsTitleDemo()` = >0. Each demo has
a fixed date/weather (`mTM_demotime_set`, m_trademark.c:88-107: Apr 6 1pm cherry blossoms; Jun 16
1pm rain; Aug 1 6am clear; Nov 1 4pm clear; Feb 1 2am snow) — could be spoken as flavour.
Demo length 60 s (`mTD_LENGTH_SECONDS`); then `play->fb_fade_type = FADE_TYPE_SELECT_END` →
trademark → next demo. START is refused in the last 70 frames (`mTD_tdemo_button_ok_check`,
m_titledemo.c:283).

`ANIMAL_LOGO_ACTOR` (include/ac_animal_logo.h:38-73) — verbatim:

```c
struct actor_animal_logo_s {
  ACTOR actor_class;
  int action;
  ANIMAL_LOGO_ACTION_PROC action_proc;
  aAL_SkeletonInfo_c animal;
  aAL_SkeletonInfo_c cros;
  aAL_SkeletonInfo_c sing;
  s_xyz animal_work_area[22];
  s_xyz animal_morph_area[22];
  s_xyz cros_work_area[15];
  s_xyz cros_morph_area[15];
  s_xyz sing_work_area[15];
  s_xyz sing_morph_area[15];
  float back_opacity;
  float copyright_opacity;
  float press_start_opacity;
  float start_opacity_timer;
  float title_timer;
  int titledemo_no;
#ifdef PC_ENHANCEMENTS
  int pc_menu_sel;         /* 0=Start Game, 1=Options */
  int pc_options_open;     /* options sub-menu visible */
  int pc_options_sel;      /* highlighted option (unused for now) */
  float pc_cursor_cooldown;  /* stick debounce timer */
  int pc_unused[2];
#else
  int unused_56C[6];
#endif
};

enum {
  aAL_ACTION_IN,                 /* 0 logo letters animating in */
  aAL_ACTION_BACK_FADE_IN,       /* 1 backdrop fading in */
  aAL_ACTION_START_KEY_CHK_START,/* 2 waiting title_timer(60f) + famicom archive mount */
  aAL_ACTION_GAME_START,         /* 3 MENU ACTIVE ("Press START" on GC; PC menu) */
  aAL_ACTION_FADE_OUT_START,     /* 4 Start Game accepted (SFX 0x44D), 26-frame timer */
  aAL_ACTION_OUT,                /* 5 fading to player-select scene */
  aAL_ACTION_6,                  /* 6 title demo ended (FADE_TYPE_SELECT_END) */
  aAL_ACTION_NUM
};
```

Behaviour (src/actor/ac_animal_logo.c):
* START or A during IN/BACK_FADE_IN skips to START_KEY_CHK_START (`aAL_chk_start_key2`, line 207).
* PC replaces "Press START" with a 3-item menu (`aAL_pc_game_start_wait`, lines 338-427;
  drawn by `aAL_pc_menu_draw`, lines 776-828): `labels[3] = { "Start Game", "Options",
  "Quit Game" }` (line 798). Up/Down (stick or D-pad) move `pc_menu_sel` 0..2 (no wrap, 10-frame
  cooldown); A/START activates: 0 Start Game (only if `mLd_CheckStartFlag()`, wipe finished and
  `mTD_tdemo_button_ok_check()`; otherwise **nothing happens — give an error earcon**),
  1 Options (`pc_options_open = 1; pc_settings_menu_enter();` — the shared PC settings page),
  2 Quit Game (`g_pc_running = 0`).
* The menu is only drawn when `padmgr_isConnectedController(PAD0)` (always TRUE on PC: port 0
  always reports `err = 0`, pc/src/pc_pad.c:172, so keyboard-only works) and action is 3/4/5
  (`aAL_actor_draw`, line 871-885). Global `int g_pc_title_main_menu_visible` (defined
  pc/src/pc_pause_menu.c:19) is 1 exactly while the menu is drawn (reset to 0 each draw and in
  `aAL_actor_dt`). Pause (ESC) is blocked while it is 1.
* Start Game → `aAL_title_game_data_init_start_select` (line 151): PC reloads save
  (`pc_save_reload`), `play->fb_fade_type = FADE_TYPE_SELECT`. When the wipe ends,
  `Common_Get(clip.animal_logo_clip)->data_init_proc` = `title_action_data_init_start_select`
  (src/actor/ac_animal_logo_misc.c:95-118) runs and picks the next scene with
  `decide_next_scene_no()` (lines 33-93):

```c
    if (bad_save == TRUE || Common_Get(time.rtc_crashed) == TRUE) { ... next_scene_no = SCENE_PLAYERSELECT_3; }
    else if (is_first_game == TRUE) { flash_rom_and_player_info_clear(); ... next_scene_no = SCENE_PLAYERSELECT; }
    else { next_scene_no = SCENE_PLAYERSELECT_2; }
```
  (`is_first_game = mFRm_CheckSaveData() == FALSE`; `bad_save` = `Common_Get(save_error_type)` is
  one of the memcard errors in §8.)

How to find the actor (polling, no hook):
```c
ANIMAL_LOGO_ACTOR* logo = (ANIMAL_LOGO_ACTOR*)Actor_info_name_search(&play->actor_info,
                               mAc_PROFILE_ANIMAL_LOGO, ACTOR_PART_BG);   /* NULL if absent */
```
(`Actor_info_name_search` compares `actor->id`; src/game/m_actor.c:895-916; profile part is
`ACTOR_PART_BG` per `Animal_Logo_Profile`, ac_animal_logo.c:69-81.) Alternatively test
`Common_Get(clip.animal_logo_clip) != NULL` (allocated in `aAL_actor_ct`, freed in `aAL_actor_dt`).

**Recommended title narration**
* On entering `SCENE_TITLE_DEMO` the first time (or after trademark): "Animal Crossing. Title
  screen." (don't repeat on every demo loop; key on "last game class was trademark AND we didn't
  just announce title within N seconds").
* When `logo->action` becomes `aAL_ACTION_GAME_START` (or `g_pc_title_main_menu_visible` rises):
  speak the selected item "Start Game, 1 of 3".
* On `pc_menu_sel` change: speak the label. On `pc_options_open` 0→1: hand over to the settings
  menu narration (needs getters in pc_settings_menu.c, §9).
* On A while Start Game is refused: earcon "not yet". On action → `aAL_ACTION_FADE_OUT_START`:
  "Starting game".
* If the demo times out while the user is idle (action 6), stay quiet; the logo returns.
* Hint the user once: "Up and down to choose, Enter or Space to select" (keyboard: Enter=START,
  Space=A, W/S or I/K for up/down — see pc/DOCUMENTATION.md "Input").

---------------------------------------------------------------------------------------------------

## 5. Save-file / player selection screens (all are play scenes with one special NPC)

The NPC for each scene comes from `src/data/field/mvactor/*.c`:
* `player_select.c` → `SP_NPC_P_SEL` (scene 19)
* `player_select2.c` → `SP_NPC_P_SEL2` (scene 27; the villager is chosen by `Scene_player_select`)
* `player_select3.c` → `SP_NPC_RTC` (scene 28)
* `player_select4.c` → `SP_NPC_RESTART` (scene 34; villager chosen by `Scene_player_select`)

`Scene_player_select(scene_no, npc_actor)` (src/game/m_scene.c:241-307) picks a random town
villager who has met a player of this town (else any villager) and registers it as an event NPC
with the given special NPC id; for scene 27 it stores the index in
`Common_Get(player_select_animal_no)`. The player actor is invisible and in demo-wait in these
scenes; the camera is locked; the background is dark (`FIELD_DRAW_TYPE_PLAYER_SELECT`).

All four are standard NPC dialogues. They advance via `mMsg`/`mChoice`; the code reacts to
`mChoice_GET_CHOSENUM()` once the message script sets order value
`mDemo_Get_OrderValue(mDemo_ORDER_NPC0, 9)`. Reading the actual text/choices is the dialogue
layer's job (`mMsg_Get_base_window_p()`, `mMsg_GET_MSG_NUM()`; choices in
`mChoice_Get_base_window_p()->data.strings[i]`, `->data.choice_num`, `->selected_choice_idx`
(include/m_choice.h:47-90)). Find the NPC actor with
`Actor_info_name_search(&play->actor_info, mAc_PROFILE_NPC_P_SEL2 /*etc*/, ACTOR_PART_NPC)`
(profile ids in include/m_actor.h: `mAc_PROFILE_NPC_P_SEL`, `mAc_PROFILE_NPC_P_SEL2`,
`mAc_PROFILE_NPC_RTC`, `mAc_PROFILE_NPC_RESTART`, `mAc_PROFILE_NPC_GUIDE`, `mAc_PROFILE_NPC_GUIDE2`,
`mAc_PROFILE_NPC_RCN_GUIDE`, `mAc_PROFILE_NPC_RCN_GUIDE2`, `mAc_PROFILE_NPC_STATION_MASTER`,
`mAc_PROFILE_INTRO_DEMO` (part CONTROL), `mAc_PROFILE_HANIWA`). Villager name for speech:
`mNpc_GetNpcWorldName(u8* dst /*ANIMAL_NAME_LEN=8*/, ACTOR* actor)` (src/game/m_npc.c:3921).
The talk-state enums below are file-local (`.c`), so copy their numeric values into the access
layer.

### 5.1 Scene 19 `SCENE_PLAYERSELECT` — first-time setup (no save)

NPC: `SP_NPC_P_SEL` (src/actor/npc/ac_npc_p_sel.c + `_talk.c_inc`, `_schedule.c_inc`). It is
**K.K. Slider** (animation `aNPC_ANIM_4HAKU_E1`, guitar synced to staff-roll music via
`sAdos_TTKK_ARM` — "TTKK" = Totakeke). He strums for `strum_timer = 440` frames (~7 s, schedule
line 82) before talking. First message `0x09C7` (no save) / `0x09CA` (talk.c_inc:172-177).

`NPC_P_SEL_ACTOR` (include/ac_npc_p_sel.h:16-26) — verbatim:
```c
/* sizeof(NPC_P_SEL_ACTOR) == 0x9B0 */
struct npc_p_sel_s {
    /* 0x000 */ NPC_ACTOR npc_class;
    /* 0x994 */ int talk_idx;
    /* 0x998 */ int next_talk_idx;
    /* 0x99C */ aNPS_TALK_PROC talk_proc;
    /* 0x9A0 */ int talk_end_flag;
    /* 0x9A4 */ f32 silent_counter;
    /* 0x9A8 */ f32 strum_timer;
    /* 0x9AC */ f32 bgm_stop_timer;
};
```
talk_idx (ac_npc_p_sel.c:16-26): `0 CHK_SETUP_SOUND, 1 SETUP_SOUND, 2 SETUP_VOICE,
3 CONFIRM_INPUT_DATA, 4 CONFIRM_INPUT_DATA2, 5 SETUP_YURE (rumble), 6 WAIT`.
Flow (talk.c_inc:98-170): first choice CHOICE0 → done (WAIT), CHOICE1 → set options:
rumble (CHOICE0 on / CHOICE1 off) → sound (CHOICE0 stereo, 1 mono, 2 headphones) → voice
(CHOICE0 Animalese, 1 "click"/bebebese, 2 silent) → confirm (CHOICE0 yes → confirm2 → done,
else loop). If the player idles in a choice for 600 frames he resumes playing guitar.
After the talk: 150-frame strum + 70-frame fade (`play->fade_color_value.c.a`) →
`aNPS_setup_game_start()` (schedule.c_inc:1-16): `mCD_InitGameStart_bg(0, -1, 0, &chan)`
(**this generates the new random town**: start_cond 0 → `mSDI_StartDataInit(NEW)`,
pc/src/pc_m_card.c:805-905) then `goto_other_scene` → `SCENE_START_DEMO`.

Narration: on scene entry "New game. K.K. Slider is playing guitar." (talk_end_flag==0 and no
message window yet); speak "Setting up the game" when talk starts; let the dialogue layer read
options. After talk ends: "Starting a new town…".

### 5.2 Scene 27 `SCENE_PLAYERSELECT_2` — main "start" menu (save exists)

NPC: `SP_NPC_P_SEL2` = a villager of your town (dialogue per personality: base messages
`MSG_5106/5146/5186/5226/5266/5306` and `MSG_14830..14880` by `mNpc_GetNpcLooks`,
ac_npc_p_sel2.c:145-155). `aNPS2_make_msg(idx)` = `base_message + idx` (idx ≥ 0) or
`base_message2 - 1 - idx` (idx < 0).

`NPC_P_SEL2_ACTOR` (include/ac_npc_p_sel2.h:16-31) — verbatim:
```c
struct npc_p_sel2_s {
    NPC_ACTOR npc_class;
    int talk_idx;
    aNPS2_TALK_PROC talk_proc;
    int talk_end_flag;
    int player_sum;
    int player_no;
    int card_file_idx;
    int base_message;
    int base_message2;
    int card_player_num;
    int card_player_idx;
    int card_player_next_choice_idx;
    int passport_slot;
    u8 start_flag;
};
```
talk_idx values (ac_npc_p_sel2.c:16-48):
```
 0 SETUP_YURE            1 SETUP_SOUND          2 SETUP_VOICE          3 SETUP_VOICE_OK
 4 WHATS_HAPPEN          5 CHK_OPTION           6 CHK_OPTION2
 7 CHK_CLR_VILLAGE_DATA_CARTRIDGE                8 CLR_VILLAGE_DATA_CARTRIDGE
 9 CHK_CLR_PL_DATA      10 CHK_CLR_PL_DATA2    11 CHK_CLR_PL_DATA3    12 CHK_CLR_PL_DATA4
13 CHK_CLR_PASSPORT_FILE 14 CLR_PASSPORT_FILE   15 CLR_PL_DATA
16 TI_MENU_OPEN_MSG_WAIT 17 TI_MENU_OPEN_WAIT   18 TI_MENU_CLOSE_WAIT
19 SELECT_PLAYER        20 SELECT_CARD_PLAYER  21 CHK_FUZAI_PLAYER (player is away)
22 CHK_KITAKU_PLAYER (returning traveller)
23 START_TYPE0 (load player, go home)  24 START_TYPE1 (visitor arriving)
25 START_TYPE2 (visitor)               26 START_TYPE3 (new resident -> START_DEMO2)
27 RETURN_TITLE         28 WAIT
```
Menu tree (all choices are message-script choices; meaning from code):
* `WHATS_HAPPEN` (talk.c_inc:644-720), first greeting `make_msg(0)`:
  * CHOICE0 "Start / play": checks travel passport (`mCD_CheckPassportFile`; on PC −1 unless you
    are mid-trip) → normally `SELECT_PLAYER` (msg 17).
  * CHOICE1 options → `CHK_OPTION` (msg 3).
* `CHK_OPTION` (line 722): 0 sound mode → `SETUP_SOUND` → `SETUP_VOICE` → `SETUP_VOICE_OK`
  (0 done / 1 redo); 1 rumble → `SETUP_YURE`; 2 more → `CHK_OPTION2`; 3 back.
* `CHK_OPTION2` (line 750): 0 erase a player (`CHK_CLR_PL_DATA*`, choice list = player names
  via `aNPS2_set_choice_str2/_str(…,0)`), 1 erase the whole town (`CHK_CLR_VILLAGE_DATA_CARTRIDGE`
  → confirm: CHOICE1 = erase, CHOICE0 = cancel), 2 set the clock → `TI_MENU_*` → opens
  `mSM_OVL_TIMEIN` with `mTI_OVL_OPEN_NORMAL` (line 1265), 3 back.
  PC notes: `mCD_EraseLand_bg`, `mCD_SaveErasePlayer_bg`, `mCD_card_format_bg` are no-op
  successes (pc/src/pc_m_card.c:1318-1343) — erase-town does **not** delete the GCI on PC;
  erase-player only clears RAM until the next save.
* `SELECT_PLAYER` (line 1070, choices set by `aNPS2_set_choice_str(p_sel2, 1)`, line 293):
  choice strings are the existing player names (PLAYER_NAME_LEN=8, game encoding) followed by
  `"I'm new"` (literal ASCII, line 294) when fewer than 4 players. Choosing:
  * an existing player at home → `START_TYPE0` (msg 18) → load → arrive outside your house
    (`aNPS2_make_door_data` type HOME, line 485: `SCENE_FG`, house index
    `mHS_get_arrange_idx(player_no)`, positions `homeX[] = {2128,2352,2128,2352}`,
    `homeZ[] = {1488,1488,1768,1768}`, TRIFORCE wipe). Birthday / Mr. Resetti / lighthouse /
    golden tool demos are queued here via `Common_Set(demo_profiles[1], …)`.
  * a player whose `exists == FALSE` (out travelling) → `CHK_FUZAI_PLAYER` (msg 29):
    CHOICE0 start anyway, CHOICE1 pick again.
  * "I'm new" → `START_TYPE3` (msg 19) → `SCENE_START_DEMO2`.
* Errors → `RETURN_TITLE` → `play->fb_fade_type = FADE_TYPE_OUT_RETURN_TITLE` (line 1233).
* `aNPS2_game_start_wait` (line 1180) sets `Save_Set(cheated_flag, TRUE)` if the clock went
  backwards since last save.

Narration: on entry, "Choose your character. <Villager name> is here." When `talk_idx` changes,
optionally announce the context in plain words, e.g. 19 → "Who's playing?", 5 → "Options",
6 → "More options", 9..12 → "Erase a resident", 7/8 → "Erase town", 16..18 → "Set the clock",
23..26 → "Loading…", 27 → "Returning to title".

### 5.3 Scene 28 `SCENE_PLAYERSELECT_3` — save error / clock reset

NPC `SP_NPC_RTC` (also K.K. Slider: same 4HAKU animation) (src/actor/npc/ac_npc_rtc.c,
`_talk.c.inc`, `_think.c.inc`). `NPC_RTC_ACTOR` (include/ac_npc_rtc.h) — verbatim:
```c
struct actor_npc_rtc_s {
    NPC_ACTOR npc_class;
    int talk_idx;
    int unk998;
    aNRTC_PROC talk_proc;
    int talk_flag;
    int unk9A4;
    int think_idx;
    f32 counter;
    f32 fade_timer;
    f32 bgm_timer;
    f32 first_talk_timer;
};
```
think (ac_npc_rtc.c): `0 START, 1 TITLE, 2 DOOR, 3 CHECK, 4 IPMENU, 5 WAIT`;
talk: `0 BREAK_DATA, 1 BREAK_DATA2, 2 RTC_ERR, 3 TIMER_OPEN_MSG_WAIT, 4 TIMER_OPEN_WAIT,
5 TIMER_CLOSE_WAIT, 6 DELETE_BF, 7 DELETE, 8 FORMAT_CHK, 9 FORMAT, 10 END`.
First message by `Common_Get(save_error_type)` (talk.c.inc:209-249): BAD_RTC 0x09CC,
DATA_CORRUPTED 0x09D1, MEMCARD_INVALID 0x09DA, NO_SPACE 0x09D8, NO_MEMCARD 0x09D4,
TRAVELDATA_CONFLICT 0x09E2, DAMAGED 0x09E4, NO_FILES 0x09E3, FORMAT 0x09E5, NOT_MEMCARD 0x09E6.
RTC error: CHOICE0 → set the clock (TIMEIN overlay, `mTI_OVL_OPEN_INITIAL`), CHOICE1 → title.
Corrupt data: CHOICE0 retry, CHOICE1 delete. On PC this scene should be rare
(`lbRTC_IsAbnormal`/memcard errors rarely occur). Narration: "There is a problem with the save
data or the clock" + dialogue.

### 5.4 Debug-only game class `player_select` (src/player_select.c) — not reachable

For completeness: `GAME_PLAYER_SELECT` (include/player_select.h:20-31) with `player_no`,
`mode`, `player_names[5][18]`, `player_types[5]` (NO_SAVE/UNREGISTERED/HOME/OUT), drawn with
Japanese strings. Only entered from debug flows. Ignore unless debugging.

---------------------------------------------------------------------------------------------------

## 6. Intro: train ride with Rover → arrival → Tom Nook → part-time job

### 6.1 Scene 15 `SCENE_START_DEMO` (new town) — Rover (`SP_NPC_GUIDE`)

Actors (src/data/field/mvactor/start_demo1.c): `SP_NPC_GUIDE` (Rover), `SP_NPC_SLEEP_OBABA`
(sleeping old lady passenger), `ETC_TRAIN_WINDOW`. Player actor invisible, demo-wait. Train SFX
loop `NA_SE_TRAIN_RIDE`, echo while "in the tunnel", sunlight off until Rover sits down.

`NPC_GUIDE_ACTOR` (include/ac_npc_guide.h:16-40) — verbatim:
```c
struct npc_guide_actor_s {
    NPC_ACTOR npc_class;
    int action;
    int next_action;
    aNGD_PROC proc;
    int lock_camera_flag;
#ifdef TARGET_PC
    f32 camera_morph_counter;
#else
    int camera_morph_counter;
#endif
    s16 camera_move;
    s8 camera_move_cnt;
    s8 camera_move_set_counter;
    f32 camera_move_y;
    f32 camera_move_range;
    s16 camera_tilt_cur_angle;
    s16 camera_tilt_goal_angle;
    s16 camera_tilt_add;
    int answer_flags;
    ACTOR* train_door_actor;
    int obj_look_type;
    f32 obj_dist_ground;
    int camera_eyes_flag;
};
```
`action` values (src/actor/npc/ac_npc_guide.c:15-52):
```
 0 ENTER (comes through train door)      1 APPROACH            2 TALK_START_WAIT (msg 0x2AC6)
 3 TIME_CHECK ("is it <date/time>?")      4 SDON_AND_PB_WAIT    5 TIME_MENU_OPEN_WAIT
 6 TIME_MENU_CLOSE_WAIT (TIMEIN overlay)  7 MSG_WIN_OPEN_WAIT   8 CONFIRM_INPUT_DATA
 9 WAIT_PERMISSION (asks to sit)         10 SITDOWN (exits tunnel, sunlight on)
11 PNAME_MENU_OPEN_WAIT                  12 PNAME_MENU_CLOSE_WAIT (LEDIT: player name)
13 SEX_SELECT_WAIT                        14 SEX_SELECT_WAIT2   15 SEX_SELECT_AFTER (msg 0x2AD8)
16 CNAME_MENU_OPEN_WAIT                  17 CNAME_MENU_CLOSE_WAIT (LEDIT: town name)
18 STANDUP_START_WAIT  19 STANDUP  20 MOVE_READY  21 MOVE_TO_AISLE  22 MOVE_TO_DOOR
23 MOVE_TO_DECK        24 KEITAI_ON (phone, msg 0x2AD0)  25 KEITAI_TALK  26 KEITAI_OFF
27 OPEN_DOOR           28 RETURN_APPROACH  29 LAST_TALK_START_WAIT (msg 0x2AD1)
30 SITDOWN2_START_WAIT 31 SITDOWN2  32 LAST_TALK_END_WAIT  33 SCENE_CHANGE_WAIT
```
Key logic (src/actor/npc/ac_npc_guide_move.c_inc):
* `aNGD_time_check` (line 328): CHOICE0 time correct → WAIT_PERMISSION; CHOICE1 → open clock
  editor: `mSM_open_submenu(submenu, mSM_OVL_TIMEIN, mTI_OVL_OPEN_INITIAL, 0)` (line 685);
  afterwards confirmation msg 0x2AE5 (`aNGD_msg_win_open_wait`, line 363).
* After sitting (line 431): name editor `mSM_open_submenu(submenu, mSM_OVL_LEDIT,
  mLE_TYPE_PLAYER_NAME, 0)` (line 688); then msg 0x2ACA "you're a boy/girl?" — `aNGD_sex_select_wait`
  (line 448): CHOICE0 male, CHOICE1 female, CHOICE2 "that's not my name" (re-enter name);
  `aNGD_sex_select_wait2` (line 463) sets `Now_Private->gender` (with "That's right / I'm not a
  boy/girl" order values 1/2).
* Town name editor `mSM_OVL_LEDIT, mLE_TYPE_COUNTRY_NAME` (line 691), confirm msg 0x2AE4,
  CHOICE0 ok → stand up; CHOICE1 re-enter.
* Rover's chit-chat answers set `answer_flags` from displayed message ids 0x2AC9/0x2ACD/0x2ACF/
  0x2AD3 (`aNGD_check_talk_msg_no`, line 205) → decides your face (`aNGD_set_pl_face_type`).
* `aNGD_scene_change_wait_init` (line 768-829): `goto_next_scene(play, 0, 1)` (→ town),
  initialises the town (island, stalk market, post office, town day, first job/intro flags
  `mEv_SetFirstJob(); mEv_SetFirstIntro();`, weather, BGM).

Submenu overlays involved (details in the submenu research; access via `play->submenu`,
include/m_submenu.h:168-191; `play->submenu.open_flag`, `.current_menu_type`
(`mSM_OVL_TIMEIN`=3, `mSM_OVL_LEDIT`=4 — enum in include/m_submenu.h:64-98 starts
`mSM_OVL_NONE, mSM_OVL_INVENTORY, mSM_OVL_HBOARD, mSM_OVL_TIMEIN, mSM_OVL_LEDIT, …`),
`play->submenu.overlay->timeIn_ovl`):
```c
/* include/m_timeIn_ovl.h */
enum { mTI_IDX_HOUR, mTI_IDX_MIN, mTI_IDX_MONTH, mTI_IDX_DAY, mTI_IDX_YEAR, mTI_IDX_OK,
       mTI_IDX_NUM = mTI_IDX_OK };
enum { mTI_OVL_OPEN_NORMAL, mTI_OVL_OPEN_INITIAL, mTI_OVL_OPEN_NUM };
struct timeIn_ovl_s {
    u16 values[mTI_IDX_NUM];
    int sel_idx;
    u16 saved_min;
    u16 input_disabled_flag;
    lbRTC_time_c original_time;
    int init_flag;
#ifdef TARGET_PC
    f32 clock_step_accum;
#endif
};
/* include/m_ledit_ovl.h */
enum { mLE_TYPE_PLAYER_NAME, mLE_TYPE_COUNTRY_NAME, mLE_TYPE_EPHRASE, mLE_TYPE_RESET,
       mLE_TYPE_REQUEST, mLE_TYPE_MYORIGINAL_NAME, mLE_TYPE_ISLAND_NAME, mLE_TYPE_NUM };
```
(`mTI_MAX_YEAR` is 99 on PC.) **PC keyboard typing already exists** for the text editor:
Tab toggles typing mode while `g_pc_editor_active` (pc/src/pc_typing.c:101-104), then
SDL_TEXTINPUT characters are queued (printable ASCII maps 1:1 to game codes,
`pc_utf8_to_game_code`, pc/src/pc_typing.c:37), Backspace/Enter/arrows queued as commands;
consumed in src/game/m_editor_ovl.c:1816-1822. Tell the user "Press Tab to type with the
keyboard" when the name editor opens (`g_pc_editor_active` 0→1), and echo typed characters.

Wordless cutscene beats worth narrating (Stardew Access describes intro states the same way):
action 0 "The train door opens. A cat walks in." · 10 "Rover sits down across from you. The train
leaves the tunnel." · 19–23 "Rover stands up and walks to the door." · 24 "Rover takes a phone
call." (message follows) · 28 "Rover comes back." · 33 "The train arrives at your new town."

### 6.2 Scene 16 `SCENE_START_DEMO2` — new resident in existing town (`SP_NPC_GUIDE2`)

Same structure (`NPC_GUIDE2_ACTOR` identical fields, include/ac_npc_guide2.h). No clock check and
no town name. `action` (src/actor/npc/ac_npc_guide2.c:15-47): `0 ENTER, 1 APPROACH,
2 TALK_START_WAIT, 3 WAIT_PERMISSION, 4 SITDOWN, 5 SDON_AND_PB_WAIT, 6 PNAME_MENU_OPEN_WAIT,
7 PNAME_MENU_CLOSE_WAIT, 8 MSG_WIN_OPEN_WAIT, 9 PNAME_NG (name rejected/duplicate),
10 SEX_SELECT_WAIT, 11 SEX_SELECT_WAIT2, 12 SEX_SELECT_AFTER, 13 STANDUP_START_WAIT, 14 STANDUP,
15 MOVE_READY, 16 MOVE_TO_AISLE, 17 MOVE_TO_DOOR, 18 MOVE_TO_DECK, 19 KEITAI_ON, 20 KEITAI_TALK,
21 KEITAI_OFF, 22 OPEN_DOOR, 23 RETURN_APPROACH, 24 LAST_TALK_START_WAIT, 25 SITDOWN2_START_WAIT,
26 SITDOWN2, 27 LAST_TALK_END_WAIT, 28 SCENE_CHANGE_WAIT`. Name editor at
ac_npc_guide2_move.c_inc:685.

### 6.3 Arrival in town — `SCENE_FG` + INTRO_DEMO actor + Porter + Tom Nook

`INTRO_DEMO_ACTOR` (include/ac_intro_demo.h:35-51) — verbatim:
```c
enum { aID_STATE_INITIAL, aID_STATE_TAKEN_HOUSE, aID_STATE_FREE_HOUSE, aID_STATE_NUM };

struct actor_intro_demo_s {
    ACTOR actor_class;
    int action;
    int next_action;
    aID_ACT_PROC action_proc;
    TRAIN1_ACTOR* train1_actor_p;
    ACTOR* station_master_actor_p; // TODO: correct type
    ACTOR* rcn_guide_actor_p;      // TODO: correct type
    int player_in_house;
    int player_intro_demo_state;
    int house_idx;
    int talk_flag;
    u8 first_field_bgm_state;
    int _1A0;
    int _1A4;
    int _1A8;
};
```
Access without searching: `mDemo_Clip_c* c = Common_Get(clip).demo_clip; if (c && c->type ==
mDemo_CLIP_TYPE_INTRO_DEMO) intro = (INTRO_DEMO_ACTOR*)c->demo_class;` (set in `aID_actor_ct`,
src/actor/ac_intro_demo.c:58-61; include/m_demo.h:89-103: `mDemo_CLIP_TYPE_NONE 0, INTRO_DEMO 1,
RIDE_OFF_DEMO 2, PRESENT_DEMO 3, BOAT_DEMO 4, RESET_DEMO 5`). Flags: `mEv_CheckFirstIntro()`
(TRUE until a house is chosen) and `mEv_CheckFirstJob()` (TRUE during the part-time job).

`action` (ac_intro_demo.c:12-28) and what happens (ac_intro_demo_move.c_inc):
```
 0 FIRST_SET            player placed at station, BGM BGM_INTRO_ARRIVE
 1 TRAIN_BIRTH_WAIT     waiting for TRAIN1 actor
 2 RIDE_TRAIN           train pulling in (train->action == 5 => arrived)
 3 RIDE_OFF_PLAYER      player steps off; Porter (SP_NPC_STATION_MASTER) speaks (msg 0x07DD)
 4 WALK_ONE_UNIT        auto-walk to station exit
 5 GO_OUT_OF_STATION    auto-walk out of station (z >= aID_OUT_OF_STATION_Z_POS)
 6 BIRTH_RCN_GUIDE      Tom Nook spawned (SP_NPC_RCN_GUIDE[_1.._3] by shop level)
 7 FIRST_TALK_END_WAIT  Tom Nook calls/introduces himself
 8 WALK_AFTER_RCN_GUIDE player auto-follows Tom Nook to the house acre
 9 IN_HOUSE             (used when the actor is created inside a house)
10 DECIDE_HOUSE         FREE ROAM: choose one of 4 houses; can't leave acre
11 RETIRE_RCN_GUIDE_WAIT house bought; Tom Nook leaves
12 FIRST_JOB            intro done; part-time job active (actor deletes itself when done)
```
Geometry (useful for guidance): station exit/arrival at world (2180, 820) = acre **A-3**; the four
player houses are in acre **B-3** around (2240,1500..1780). Door-front positions per house index
(same tables in p_sel2/restart/haniwa): `x = {2128, 2352, 2128, 2352}`, `z = {1488, 1488, 1768,
1768}` → index 0 north-west, 1 north-east, 2 south-west, 3 south-east (+z is south toward the
sea). House exit facings: `{SOUTH_EAST, SOUTH_WEST, SOUTH_EAST, SOUTH_WEST}`.

House choice (src/actor/ac_my_house_move.c_inc:195-235 `aMHS_check_player_in_intro_demo`): facing
a house door and pressing A puts the player in demo-wait; `intro->house_idx` and
`intro->player_intro_demo_state` are set: `mPr_NullCheckPersonalID(&homes[i].ownerID)` TRUE →
state **1 (named TAKEN_HOUSE in the enum, but it means the house has NO owner = vacant)**, else
2 (owned by another player). Tom Nook then talks before the door opens
(`aNRG_decide_house_wait`, src/actor/npc/ac_npc_rcn_guide_schedule.c_inc:39-65). Trying to leave
the acre (`GET_PLAYER_ACTOR_NOW()->excute_cancel_wade`) makes Tom Nook stop you (msg 0x07E2).

`NPC_RCN_GUIDE_ACTOR` (include/ac_npc_rcn_guide.h) — verbatim:
```c
/* sizeof(NPC_RCN_GUIDE_ACTOR) == 0x9B4 */
struct npc_rcn_guide_s {
    /* 0x000 */ NPC_ACTOR npc_class;
    /* 0x994 */ int think_idx;
    /* 0x998 */ int next_think_idx;
    /* 0x99C */ aNRG_THINK_PROC think_proc;
    /* 0x9A0 */ int talk_idx;
    /* 0x9A4 */ aNRG_TALK_PROC talk_proc;
    /* 0x9A8 */ u8 talk_proc_idx;
    /* 0x9A9 */ u8 path;
    /* 0x9AA */ u8 melody_copy;
    /* 0x9AC */ int shop_bx;
    /* 0x9B0 */ int shop_bz;
};
```
think_idx (ac_npc_rcn_guide.c:23-43): `0 CALL, 1 APPROACH, 2 INTRODUCE, 3 TURN, 4 TAKE_WITH,
5 EXPLAIN, 6 DECIDE_HOUSE_WAIT, 7 STOP_WADE, 8 BEFORE_OPEN_DOOR_TALK, 9 BEFORE_OPEN_DOOR_TALK2,
10 ENTER_WAIT, 11 RESTART_WAIT, 12 RESTART_TALK, 13 DECIDE_HOUSE, 14 EXIT_TURN, 15 EXIT,
16 WAIT`. Forced talks (ac_npc_rcn_guide_talk.c_inc:87-119, comments from source):
0x07DE step down from station · 0x07DF ask about Rover's call · 0x07E1 show houses · 0x07E2
player tries leaving acre · 0x07E4 player enters empty house · 0x07E3 player enters taken house ·
0x07E5 player exits taken house · 0x07E6 player exits empty house (then **demands the down
payment**: opens the inventory `mSM_OVL_INVENTORY, mSM_IV_OPEN_QUEST` on the 1,000-bell bag
`ITM_MONEY_1000`; if you close without giving, msg 0x07EB and it repeats). Normal talk 0x0820
"about houses". After payment Tom Nook gives the shop address (`aNRG_set_shop_address`) and
leaves; `aID_retire_rcn_guide_wait` (line 165) sets the house (`mHS_set_use`), loan
`mPlayer_DEBT0`, first-job start (`mQst_SetFirstJobStart`), `mEv_UnSetFirstIntro()`.

Narration plan for arrival:
* intro action 2: "The train pulls into the station." 3: "You step off the train." 5→6: "You
  walk out of the station." 8: "Tom Nook leads you to the houses." 10 (first time): "Four houses:
  choose one. Houses are north-west, north-east, south-west and south-east of you. You can't
  leave this area yet." — strongly recommend an **auto-walk / beacon to each house door** here
  (positions above) and announce owner state per house: `Save_Get(homes[i]).ownerID` null →
  "empty", else "<player_name>'s house". 11: "You bought the house. Now go to Tom Nook's store."
* While `mEv_CheckFirstJob()` and the job is `mQst_ERRAND_FIRSTJOB_START`, guidance: the shop's
  acre = `mFI_BlockKind2BkNum(&bx,&bz, mRF_BLOCKKIND_SHOP)` (include/m_field_info.h:262).

### 6.4 Part-time job (Tom Nook in the shop — `SP_NPC_RCN_GUIDE2`)

Objective source: `mQst_errand_c* fj = mQst_GetFirstJobData();` (src/game/m_quest.c:680; searches
`Now_Private->errands`). Quest kinds (include/m_quest.h:127-143) with numeric values:
```
3 mQst_ERRAND_FIRSTJOB_CHANGE_CLOTH    put on the work uniform
4 mQst_ERRAND_FIRSTJOB_PLANT_FLOWER    plant flowers/saplings (progress 1 => started)
5 mQst_ERRAND_FIRSTJOB_DELIVER_FTR     deliver furniture to a villager (fj->recipient)
6 mQst_ERRAND_FIRSTJOB_SEND_LETTER     write & send a letter to a villager
7 mQst_ERRAND_FIRSTJOB_DELIVER_CARPET  deliver carpet
8 mQst_ERRAND_FIRSTJOB_DELIVER_AXE     deliver axe
9 mQst_ERRAND_FIRSTJOB_POST_NOTICE     post on the bulletin board
10 mQst_ERRAND_FIRSTJOB_SEND_LETTER2
11 mQst_ERRAND_FIRSTJOB_DELIVER_AXE2
12 mQst_ERRAND_FIRSTJOB_INTRODUCTIONS  greet every villager (+ Tortimer)
13 mQst_ERRAND_FIRSTJOB_OPEN           (shop "open" step)
14 mQst_ERRAND_FIRSTJOB_START          go see Tom Nook at the shop
```
`fj->base.quest_kind` is a 6-bit field, `fj->base.progress` a 4-bit field (struct `mQst_base_c`,
include/m_quest.h:50-59). Next-job table (src/actor/npc/ac_npc_rcn_guide2_talk.c_inc:492-509):
CHANGE_CLOTH→PLANT_FLOWER→(INTRODUCTIONS if not met everyone)→DELIVER_FTR→SEND_LETTER→OPEN→
DELIVER_CARPET→DELIVER_AXE→POST_NOTICE→…→SEND_LETTER2→DELIVER_AXE2 (see `next_job_no[]`).
`NPC_RCN_GUIDE2_ACTOR` (include/ac_npc_rcn_guide2.h) has `think_idx, next_think_idx, talk_idx,
talk_proc_idx, counter, daily_speak_flag, can_ask_again_flag`. Job ends with
`aID_first_job` (`intro->_1A8`) → `mEv_UnSetFirstJob()`.

Recommend an "objective" hotkey reading `fj->base.quest_kind` + recipient villager name
(`mNpc_GetNpcWorldNameAnm(dst, &fj->recipient)`, include/m_npc.h:420) — quests are researched
elsewhere; this is just the hook for the intro.

### 6.5 Returning player start / other start demos

`START_TYPE0` arrives in front of your house; queued demos via `Common_Get(demo_profiles[1])`:
`mAc_PROFILE_PRESENT_DEMO` (birthday/lighthouse/golden rod/net), `mAc_PROFILE_RESET_DEMO`
(**Mr. Resetti**, when `Common_Get(reset_flag)`, set on PC by pc/src/pc_m_card.c:836-848 if the
last session ended without saving and Settings → Gameplay → Resetti is enabled), visitors get
`mAc_PROFILE_RIDE_OFF_DEMO`. All are dialogue + cutscene; announce "Mr. Resetti appears!" when a
reset demo is present (`Common_Get(clip).demo_clip->type == mDemo_CLIP_TYPE_RESET_DEMO`).

`SCENE_EVENT_ANNOUNCEMENT` (30): `mDemo_TYPE_EVENTMSG` shows an event title message
(`0x1743 + title_no` start, `0x1799 + title_no` conclusion; src/game/m_demo.c:622-692) on a black
screen, then `goto_other_scene` with `FADE_TYPE_EVENT`. Dialogue layer reads it; flow layer says
"Event announcement".

---------------------------------------------------------------------------------------------------

## 7. Saving, quitting, pausing

### 7.1 How saving works in-game (Gyroid in front of your house)

There is no save option in any menu. You talk to **your house's Gyroid (haniwa)**
(src/actor/ac_haniwa_move.c_inc). `HANIWA_ACTOR` (include/ac_haniwa.h) has `house_idx`,
`player_approach_door_stage`, `door_approach_frame` but **no stored action index** (only
`action_proc`). Actions enum (verbatim values): `0 WAIT, 1 DANCE, 2 CHECK_PROCEEDS,
3 TALK_WITH_MASTER, 4 TALK_WITH_MASTER2, 5 TALK_END_WAIT, 6 MENU_OPEN_WAIT, 7 MENU_END_WAIT,
8 TALK_WITH_GUEST, 9 MENU_OPEN_WAIT_FOR_GUEST, 10 MENU_END_WAIT_FOR_GUEST, 11 ROOF_CHECK,
12 SAVE_CHECK, 13 SAVE_END_WAIT, 14 PL_APPROACH_DOOR, 15 DOOR_OPEN_WAIT, 16 DOOR_OPEN_TIMER`.
Owner menu (`aHNW_talk_with_master`, line 270): CHOICE0 save → `SAVE_CHECK` (line 455: CHOICE0
yes / CHOICE1 no), CHOICE1 storage/message menu, CHOICE2 more (roof colour etc.), CHOICE3 bye.
After "yes", the player is **auto-walked to the door** (`aHNW_pl_approach_door`, line 528), the
house actor's `world.angle.z = 1`, and `aMHS_actor_move` (src/actor/ac_my_house_move.c_inc:
436-476) calls `goto_other_scene` → **`SCENE_PLAYERSELECT_SAVE` (34)** with `FADE_TYPE_DEMO`.
(If needed, an optional one-line hook in `aHNW_setupAction` (line 665) can export the action.)

### 7.2 Scene 34 `SCENE_PLAYERSELECT_SAVE` — "Save and quit / continue"

NPC `SP_NPC_RESTART` = a random villager (src/actor/npc/ac_npc_restart*.c). `NPC_RESTART_ACTOR`
(include/ac_npc_restart.h) — verbatim:
```c
struct npc_restart_s {
    NPC_ACTOR npc_class;
    int talk_idx;
    int next_talk_idx;
    aNRST_TALK_PROC talk_proc;
    int talk_end;
    int _9A4;
    int think_idx;
    int card_chan;
    u8 actor_saved;
    u8 auto_nwrite_data_set;
    u8 cheated_flag;
    u8 force_home;
};
```
think_idx (ac_npc_restart.c): `0 START, 1 TITLE (return to title after), 2 DOOR (continue
playing at your door), 3 WAIT`. talk_idx: `0 SELECT, 1 BEFORE_SAVE, 2 SAVE, 3 SELECT2,
4 SELECT3, 5 BEFORE_INIT, 6 INIT, 7 WAIT_END`. Messages by personality
(`aNRST_get_message`, talk.c_inc:1-24): group1 base `{0x30CD,0x30E1,0x30F5,0x3109,0x311D,0x3131}`
+ idx, group2 `{0x2B09,…}`, group3 `{0x3B14,…}`.
* First choice `aNRST_select` (line 81): **CHOICE0 = save and quit (→ title)**,
  **CHOICE1 = save and keep playing (→ door)**. Then BEFORE_SAVE → SAVE (`mCD_SaveHome_bg`,
  PC: writes the GCI, pc/src/pc_m_card.c:911-937) → success msg idx 6 (continue) / 19 (quit).
* After an error, `aNRST_select2` (line 44): 0 retry & quit, 1 retry & continue, 2 **quit without
  saving** (title), 3 **continue without saving** (door). `aNRST_select3` (card broken):
  0 format, 1 back.
* Quit: `aNRST_think_title` → `FADE_TYPE_OUT_RETURN_TITLE` → trademark → title.
  Continue: `aNRST_think_door` → `SCENE_FG` at your door, TRIFORCE wipe.

Narration: on entry "Save menu. <Villager> is here."; when think_idx becomes 1: "Saving, then
returning to title"; 2: "Saving, then continuing". After SAVE result: "Game saved" (talk_idx
→ WAIT_END) or let the dialogue read the error. Also speak "Returning to title screen" on
`FADE_TYPE_OUT_RETURN_TITLE`.

### 7.3 Pause behaviour

* **PC pause menu** (pc/src/pc_pause_menu.c): ESC (or controller Back) toggles
  `int g_pc_paused` (line 15). Blocked while `g_pc_title_main_menu_visible` or
  `g_pc_nes_active`. While paused `Game_play_move` returns immediately
  (src/game/m_play.c:551-558) — the world freezes, but `game_main` still runs and
  `pc_pause_menu_draw()` is called from `graph_main` (src/graph.c:389). Pages (static, not
  externally visible): `PAGE_MAIN=0` items `"Resume", "Settings", "Quit Game"` (line 211),
  `PAGE_SETTINGS=1` (shared settings module), `PAGE_CONFIRM_QUIT=2` title `"- Quit Game -"`,
  text `"Are you sure you want to quit?"`, choices `"No"`, `"Yes"` (lines 226-231).
  State vars `static PauseMenuPage cur_page; static int main_sel; static int confirm_sel;`
  (lines 35-37). Keys: arrows/WASD navigate (wrap), Enter/Space confirm, ESC back.
  Quit = `g_pc_running = 0` — **no save**; next load triggers Mr. Resetti (unless disabled).
  → Need getters (or a speak callback in `handle_action`). Narrate "Paused. Resume, 1 of 3",
  and on Quit Game confirm say "Quit without saving? Unsaved progress will be lost. No."
* **In-game "pause"**: START opens the inventory submenu; the world stops while
  `play->submenu.process_status != mSM_PROCESS_WAIT` (m_play.c:511-546, 587). Handled by the submenu
  layer.
* **`m_pause.c` (zurumode debug pause)**: `pause_t { int enabled; f32 timer; }` (include/m_pause.h);
  `Pause_proc` toggles with controller **2** R + D-Down, frame-steps with Z+R; only active when
  `ZURUMODE2_ENABLED()` (m_play.c:47). Not reachable by normal players — ignore.
* Window close / Quit from title / pause = immediate exit; nothing to narrate besides a
  confirmation.

---------------------------------------------------------------------------------------------------

## 8. Save data, memory card and village generation (m_card / pc_m_card / flashrom)

* PC save file: `save/card_a/<GCI>` (`PC_CARD_A_DIR`, pc/src/pc_m_card.c:50), legacy
  `save/DobutsunomoriP_MURA.gci`, Card B (other town for travel) `save/card_b/`
  (pc/src/pc_card.c:81). Up to 3 `.bak` backups. `int pc_save_loaded` (pc_m_card.c:66) TRUE if a
  save was found at boot.
* "Is there a town?" `mFRm_CheckSaveData()` (include/m_flashrom.h:55).
* Error states `Common_Get(save_error_type)` (include/m_flashrom.h:17-30):
  `mFRm_ERROR_BAD_RTC, _MEMCARD_TRAVELDATA_CONFLICT, _DATA_CORRUPTED, _MEMCARD_NO_FILES,
  _MEMCARD_DAMAGED, _MEMCARD_FORMAT, _MEMCARD_INVALID, _MEMCARD_NO_SPACE, _NOT_MEMCARD,
  _NO_MEMCARD` = 0..9 in that order (`mFRm_ERROR_BAD_RTC == 0`, so a zeroed
  `save_error_type` reads as BAD_RTC; `decide_next_scene_no` does not treat 0 as a bad save and
  uses `Common_Get(time.rtc_crashed)` for clock problems).
* Start conditions `mCD_START_COND_0 (new town), _1 (normal load), _2 (new resident),
  _INCOMING_FOREIGNER, _OUTGOING_FOREIGNER` (include/m_card.h:35-42). PC `mCD_InitGameStart_bg`
  (pc/src/pc_m_card.c:805-905) maps them to `mSDI_StartDataInit` modes
  (`mSDI_INIT_MODE_NEW, _NEW_PLAYER, _FROM, _PAK, _ERR`, include/m_start_data_init.h), arms the
  Resetti reset code and writes the GCI for cond 1.
* Transfer results `mCD_TRANS_ERR_*` (include/m_card.h:86-114) — 0 NONE … 25 BUSY.
* New village generation happens inside `mSDI_StartDataInit(game, player_no, mSDI_INIT_MODE_NEW)`
  → `mSDI_StartInitNew` (src/game/m_start_data_init.c:176/286) (random field, villagers, fruit,
  etc.); the town *name* is entered later on the train (LEDIT country name) and copied to the
  player ID in `aNGD_scene_change_wait_init`.
* `save_check*.c_inc` are save-validity checkers included by src/game/m_flashrom.c:351-357 (no
  UI). `m_cpak.c`/`s_cpak.c` are N64 Controller Pak stubs returning 0/FALSE (no UI).
* Town name: `Save_Get(land_info).name` (u8[LAND_NAME_SIZE=8], game encoding) /
  `mLd_GetLandName()`. Player names: `Save_Get(private_data[i]).player_ID.player_name`
  (u8[PLAYER_NAME_LEN=8]); `Now_Private` = current player. Game text encoding: printable ASCII is
  identical (see pc_typing ascii_map); accented/special chars use `CHAR_*` codes in m_font.h
  (dialogue research has the full table). Trim trailing spaces (0x20) when speaking names.

---------------------------------------------------------------------------------------------------

## 9. Detecting location changes and naming them

### 9.1 New scene (polling recipe)

```c
static GAME*  s_last_game;
static u32    s_last_frame;
static int    s_last_scene = -2;

void pc_access_frame(GAME* game) {          /* called from graph_main after game_main */
    int cls = acc_game_class();
    int new_instance = (gamePT != s_last_game) || (gamePT && gamePT->frame_counter < s_last_frame);
    s_last_game  = gamePT;
    s_last_frame = gamePT ? gamePT->frame_counter : 0;

    if (cls == ACC_GAME_PLAY) {
        GAME_PLAY* play = (GAME_PLAY*)gamePT;
        int scene = play->scene_id;                  /* == Save_Get(scene_no) */
        if (new_instance || scene != s_last_scene) {
            acc_on_scene_enter(play, scene, Common_Get(last_scene_no));
            s_last_scene = scene;
        }
        acc_poll_play(play);                         /* acre, title menu, intro, npc states */
    } else if (new_instance) {
        acc_on_game_class_enter(cls);                /* "Nintendo", "NES game", ... */
    }
}
```
Notes: the first `pc_access_frame` call for a new play runs *after* `play_init` and one
`play_main`, so scene id, field data and scene actors are ready; NPCs spawned by control actors
(event NPCs such as the player-select villager, Tom Nook in the intro) can appear a few frames
later — keep polling with `Actor_info_name_search` instead of caching on frame 0. `gamePT` can be equal to the previous pointer after a
scene change (malloc reuse) — that is why `frame_counter` going backwards is also checked.

### 9.2 Name builder

```c
const char* acc_scene_name(int scene);   /* table from §2.1 */
/* dynamic parts: */
/* SCENE_FG: town name + acre (9.3). */
/* SCENE_NPC_HOUSE: owner = Common_Get(house_owner_name) (mActor_name_t NPC id; set by
   aHUS_rewrite_out_data, src/actor/ac_house_move.c_inc:204-215) ->
   mNpc_GetNpcWorldNameP(id) (src/game/m_npc.c:3907) -> "<name>'s house". RSV_NO = unknown. */
/* Player house rooms: Common_Get(house_owner_name) holds the house index 0..3
   (src/actor/ac_my_house_move.c_inc:153) or use mFI_GET_PLAYER_ROOM_NO(mFI_GetFieldId());
   owner name = Save_Get(homes[idx]).ownerID.player_name; compare with
   mHS_get_arrange_idx(Common_Get(player_no)) to say "your house". Add floor from
   mFI_GetNowPlayerHouseFloorNo(): 0 "main floor", 1 "upstairs", 2 "basement". */
/* SCENE_COTTAGE_NPC: islander = Save_Get(island).animal (name via mNpc_GetNpcWorldNameAnm). */
/* Shops: one store, 4 sizes — name by scene (SHOP0/CONVENI/SUPER/DEPART/DEPART_2), or
   mSP_GetShopLevel(). */
```
Arrival phrasing: if `last_scene_no` is an interior and the new scene is `SCENE_FG`, say
"Left <interior>. <Town>, acre B-3." Interior → interior via `FADE_TYPE_OTHER_ROOM` (museum
rooms, Nookington's floors): just "<room name>".

Suppress normal location narration for scenes 19, 27, 28, 33, 34 (they are menus) and
replace it with the screen intros given in §4–§7. For 15/16/49 say "On the train".

### 9.3 Acre (block) changes outdoors

* Player position: `PLAYER_ACTOR* pl = GET_PLAYER_ACTOR(play);` (macro
  include/m_player_lib.h:193; only valid in play) → `pl->actor_class.world.position` (xyz_t).
* Block from position: `mFI_Wpos2BlockNum(&bx, &bz, pos)` (src/game/m_field_info.c:358-363;
  block = pos / 640, returns FALSE if outside). Unit in block:
  `mFI_Wpos2BkandUtNuminBlock(&bx,&bz,&ux,&uz,pos)` (16×16 units of 40 world units per acre).
  The game also keeps `play->block_table.block_x/block_z` (`mFI_block_tbl_c`, s8) updated for
  the current acre and `play->last_block_table`.
* Constants (include/m_field_make.h:17-27): `BLOCK_X_NUM 7`, `BLOCK_Z_NUM 10`,
  `FG_BLOCK_X_NUM 5`, `FG_BLOCK_Z_NUM 6`, `UT_BASE_NUM 16`; `mFI_UNIT_BASE_SIZE 40`.
  Town acres are bx 1..5, bz 1..6; **name = letter `'A' + (bz-1)` + number `bx`** (e.g. the
  station is A-3; source comment "Walk to A-3", ac_intro_demo_move.c_inc:69; map overlay uses
  `label_info[block_z-1][block_x-1]`, src/game/m_map_ovl.c:779). Row 0/col 0/col 6 are borders;
  the island is bz 8, bx 4–5 (`mISL_BLOCK_Z 8`, `mISL_BLOCK_X0 4`, `mISL_BLOCK_X1 5`,
  include/m_island.h:23-25; `mFI_CheckInIsland()`).
* What's in the acre: `u32 mFI_BkNum2BlockKind(bx, bz)` (m_field_info.c:731) bit flags
  (include/m_random_field_h.h:10-42): `PLAYER (houses) 1<<0, SHOP 1<<1, SHRINE (town square /
  wishing well, Tortimer) 1<<2, POLICE 1<<3, POSTOFFICE 1<<4, STATION 1<<5, CLIFF 1<<6,
  RIVER 1<<7, WATERFALL 1<<8, BRIDGE 1<<9, RAILROAD 1<<10, MARINE (beach) 1<<11, BORDER 1<<12,
  TUNNEL 1<<13, SLOPE 1<<14, POOL (pond) 1<<15, DUMP 1<<16, MUSEUM 1<<17, TAILORS (Able
  Sisters) 1<<19, OCEAN 1<<20, ISLAND 1<<21, OFFING 1<<22, RIVER0..6 1<<23..1<<29, DOCK 1<<30,
  ISLAND_LEFT 1<<31`. Speak e.g. "Acre B-3: player houses." Find a landmark acre with
  `mFI_BlockKind2BkNum(&bx,&bz,kind)`.
* Acre crossing state: `mFI_GetPlayerWade()` → `mFI_WADE_NONE, _START, _INPROGRESS, _END,
  _ERROR` (include/m_field_info.h:125-132; updated by `mFI_SetPlayerWade`,
  m_field_info.c:2057). Announce the new acre on `_END` (camera scroll finished) or simply when
  the block from position changes. `mFI_GetNextBlockNum(&bx,&bz)` gives the destination during a
  wade.
* During the intro house choice, wading is disabled (`mPlib_Set_unable_wade(TRUE)`); Tom Nook
  scolds you instead.

### 9.4 NES emulator (`famicom_emu`)

Entered from a NES furniture item (`goto_emu_game`, src/game/m_scene.c:559; rom id
`Common_Get(current_famicom_rom)`), class `famicom_emu` (src/famicom_emu.c). Exit combo
**L+R+Z** (keyboard Q+E+Z) or L+R+X+Y (line 99). Announce "Playing NES game: <furniture item
name>. Press Q, E and Z together to stop." The internal ROM names (for GBA transfer) are
`"cluclu", "usa_balloon", "donkey", "usa_jr_math", "pinball", "tennis", "usa_golf", NULL,
"usa_baseball", NULL, "usa_donkey3", "donkeyjr", "soccer", "exbike", NULL, "usa_icecl",
"mario", "smario", NULL` indexed by `rom_id-1` (line 219-223). Return goes straight to play
(`return_emu_game`), so `last_scene_no` is NOT updated — treat "previous class was NES" as
"returned from NES game".

### 9.5 Travel / leaving town

`SCENE_START_DEMO3` (49): travel train with Rover or Blanca (`SP_NPC_MASK_CAT2` registered in
`Scene_ct`, src/game/m_scene.c:356-387). Leaving on the train without travel:
`FADE_TYPE_OUT_GAME_END_TRAIN` → title (ac_npc_station_master_schedule.c_inc:371-380). Porter's
talks: 0x07DD/0x0966/0x0965 forced, 0x0831/0x07ED/0x0943/0x095C normal
(ac_npc_station_master_talk.c_inc:11-80).

---------------------------------------------------------------------------------------------------

## 10. Full new-player sequence (summary table)

| # | What happens | Class / scene | Detect | Text source | Narration |
|---|---|---|---|---|---|
| 1 | Boot, save loaded | first/second_game | class BOOT | none | optional "Loading" |
| 2 | (first boot skips) Nintendo logo | trademark | class TRADEMARK, `stage` | texture | "Nintendo" on stage 2 |
| 3 | Title demo + logo animation | play 33 | `scene_id==33`, logo `action` 0–2 | textures | "Animal Crossing title screen" once |
| 4 | Title menu Start/Options/Quit | play 33 | logo `action==3`, `pc_menu_sel` | C strings (ac_animal_logo.c:798) | item + position; Options → settings narration |
| 5 | Fade to selection | play 33→19/27/28 | fb_fade_type 8 | — | "Starting game" |
| 6a | No save: K.K. setup (sound/voice/rumble) | play 19 | NPC_P_SEL `talk_idx` | dialogue+choices | context + dialogue |
| 6b | Save: villager "who are you?" | play 27 | NPC_P_SEL2 `talk_idx` | dialogue; choice = player names + "I'm new" | context + dialogue |
| 6c | Error/clock | play 28 | NPC_RTC | dialogue | context + dialogue |
| 7 | New town generated | (inside 6a end) | — | — | "Creating a new town" |
| 8 | Train with Rover: time check, sit, name, gender, town name, phone call | play 15 (16 for new resident) | NPC_GUIDE(2) `action` | dialogue + TIMEIN + LEDIT overlays | cutscene beats + editors + Tab hint |
| 9 | Arrive, Porter, walk out of station | play 7 + INTRO_DEMO | intro `action` 0–5 | dialogue | beats |
| 10 | Tom Nook, walk to houses | play 7 | intro 6–8, rcn_guide `think_idx` | dialogue | beats |
| 11 | Choose house (free roam in B-3) | play 7 / house rooms | intro 10, `player_intro_demo_state`, scenes 20.. | dialogue | house beacons + owner status |
| 12 | Pay 1,000 bells | play 7 + inventory | rcn_guide talk, submenu inventory | dialogue + inventory | "Give Tom Nook the 1,000-bell bag" |
| 13 | Part-time job | play 9 etc. | `mEv_CheckFirstJob()`, `mQst_GetFirstJobData()` | dialogue | objective hotkey |

---------------------------------------------------------------------------------------------------

## 11. Recommended code organisation for this subsystem

`pc/src/pc_access_flow.c` (C11):
* `void pc_access_flow_frame(GAME* game)` — polling described in §9.1; keeps a small state
  record: last class, last scene, last title action/menu sel, last intro action, last NPC
  talk_idx per special NPC, last acre (bx,bz), last fade type, last `g_pc_paused`, last pause page/sel.
* `static const char* k_scene_names[SCENE_NUM]` (§2.1).
* `acc_poll_title(play)`: find logo actor; announce menu.
* `acc_poll_select_npcs(play)`: NPC_P_SEL / P_SEL2 / RTC / RESTART talk_idx & think_idx context.
* `acc_poll_intro(play)`: Rover/Guide2 `action`, INTRO_DEMO `action`, rcn_guide `think_idx`,
  house beacons (hand positions to the tracking/auto-walk subsystem).
* `acc_poll_acre(play)`: §9.3 (only when `Save_Get(scene_no)==SCENE_FG` and not title demo).
* `acc_poll_pause()`: needs pause-menu getters.
* Hotkeys: "Where am I?" (scene name + acre + `ux,uz` unit + facing), "List exits"
  (door_info + EXIT_DOOR), "Objective" (first job / intro state), "Repeat last".
* Earcons: fade-out start, fade-in complete, refused input on title, acre crossing.

Hook list (all `#ifdef TARGET_PC`):
1. src/graph.c `graph_main()` PC variant after `game_main(game)`: `pc_access_frame(game);`.
2. pc/src/pc_main.c `pc_platform_poll_events()` key handling: route hotkeys first.
3. pc/src/pc_pause_menu.c: `int pc_pause_menu_page(void){return cur_page;}`,
   `int pc_pause_menu_sel(void){return cur_page==PAGE_MAIN?main_sel:confirm_sel;}`.
4. pc/src/pc_settings_menu.c: getters for `s_active, s_sub, s_tab, s_sel`, current label
   (`s_tabs[s_tab].items[s_sel].label`) and value text (`item_format(id, buf, n)`), plus the
   res-confirm and back-confirm subpages (`s_res_sel`, `s_back_sel`), keybinding page
   (`s_bind_sel`, `s_bind_col`, `s_capture`). Alternative generic trick: in
   pc/src/pc_menu_util.c record the string passed to `pc_menu_draw_centered/left` when
   `scale == PC_MENU_SCALE_SELECTED` (and in `pc_menu_draw_two_choice`, the `sel` side) into a
   per-frame "selected item" buffer and speak it when it changes — this covers title menu,
   pause menu, settings, and confirm dialogs with one small hook.
5. Optional: src/actor/ac_haniwa_move.c_inc `aHNW_setupAction` (line 665) export of `action`.

---------------------------------------------------------------------------------------------------

## 12. Stardew Access parallels (C:/Users/<user>/stardew-access)

* `Features/GameStateNarrator.cs` `NarrateCurrentLocation()` — speak location name when
  `Game1.currentLocation` changes → our §9.1/§9.2 (scene id + acre).
* `Patches/TitleMenuPatches/TitleMenuPatch.cs` — speaks hovered title buttons and a one-time
  "click to skip" hint → our title menu (§4.4) and skip hint for logo animation.
* `Patches/MiniGamesPatches/IntroPatch.cs` — speaks a description per intro cutscene state,
  deduplicated by last spoken key → our Rover/arrival cutscene beats keyed on `action`.
* `CharacterCustomizationMenuPatch.cs` — name/farm-name entry narration → our LEDIT
  name/town-name editor + pc_typing Tab mode.
* `GameMenuPatches/ExitPagePatch.cs` — exit/quit confirmation → PC pause menu Quit confirm.

---------------------------------------------------------------------------------------------------

## 13. Key file / line index

| Item | Location |
|---|---|
| `struct game_s`, `gamePT` | include/game.h:16-34, 79; src/game.c:26,37,138-165,216-250 |
| graph loop / dlftbl choose | src/graph.c:81-110, 367-420 (PC graph_main), 441-512 |
| dlftbls | src/game/m_game_dlftbls.c:22-36; include/m_game_dlftbls.h |
| trademark | src/game/m_trademark.c:35 (first flag), 109, 186, 222, 242, 297, 334; include/m_trademark.h |
| title demo logic | src/game/m_titledemo.c:40, 230, 283; include/m_titledemo.h |
| title logo actor | src/actor/ac_animal_logo.c:88,124,151,253,338-427,430,776-828,832-890; include/ac_animal_logo.h |
| next scene after title | src/actor/ac_animal_logo_misc.c:33-118 |
| GAME_PLAY, fade enums | include/m_play.h:25-125 |
| scene change | src/game/m_play.c:217-320 (wipe/scene end), 404-480 (play_init), 549-614 (move), 958-1023 (scene read) |
| goto_other_scene etc. | src/game/m_scene.c:241-307, 322-388, 512-593 |
| scene enum | include/m_scene_table.h:30-103 |
| Door data | include/m_scene.h:47-56, 227-230 |
| common data | include/m_common_data.h:81-394 (Save_t, common_data_t, macros) |
| K.K. setup NPC | src/actor/npc/ac_npc_p_sel.c, ac_npc_p_sel_talk.c_inc, ac_npc_p_sel_schedule.c_inc; include/ac_npc_p_sel.h |
| player select villager | src/actor/npc/ac_npc_p_sel2.c, ac_npc_p_sel2_talk.c_inc (293, 485, 546, 644, 722, 750, 1070, 1180, 1233, 1365); include/ac_npc_p_sel2.h |
| error/clock NPC | src/actor/npc/ac_npc_rtc.c, ac_npc_rtc_talk.c.inc:209-321; include/ac_npc_rtc.h |
| save NPC | src/actor/npc/ac_npc_restart.c, ac_npc_restart_talk.c_inc (44,81,181,264), ac_npc_restart_schedule.c_inc (5,13); include/ac_npc_restart.h |
| Gyroid save | src/actor/ac_haniwa_move.c_inc:270,455,516,528,665; include/ac_haniwa.h |
| house door → save scene | src/actor/ac_my_house_move.c_inc:195-235, 436-476 |
| Rover (new town) | src/actor/npc/ac_npc_guide.c:15-52; ac_npc_guide_move.c_inc:205,328,363,431,448,463,680-692,768-829,878,922; include/ac_npc_guide.h |
| Rover (new resident) | src/actor/npc/ac_npc_guide2.c:15-47; ac_npc_guide2_move.c_inc; include/ac_npc_guide2.h |
| intro demo | src/actor/ac_intro_demo.c:12-96; ac_intro_demo_move.c_inc:1-331; include/ac_intro_demo.h |
| Tom Nook (intro) | src/actor/npc/ac_npc_rcn_guide.c:14-62; _talk.c_inc:87-147; _schedule.c_inc:39-140; include/ac_npc_rcn_guide.h |
| Tom Nook (job) | src/actor/npc/ac_npc_rcn_guide2.c:11-80; _talk.c_inc:300-330,492-509; include/ac_npc_rcn_guide2.h |
| first job quests | include/m_quest.h:50-59,127-143; src/game/m_quest.c:680-870 |
| demo system | include/m_demo.h; src/game/m_demo.c:18 (static demo_data), 245, 622-692 |
| field info / acres | include/m_field_info.h:16-132,184-200; src/game/m_field_info.c:49,358,500-529,731,2057-2103; include/m_random_field_h.h:10-42; include/m_field_make.h:17-27 |
| PC pause menu | pc/src/pc_pause_menu.c (whole file); pc/include/pc_pause_menu.h |
| PC settings menu | pc/src/pc_settings_menu.c:35-110 (items/tabs/state), 344-400 (item_format), 516-700 (API); pc/include/pc_settings_menu.h |
| PC menu draw helpers | pc/src/pc_menu_util.c; pc/include/pc_menu_util.h |
| PC typing (name entry) | pc/src/pc_typing.c; pc/include/pc_typing.h; src/game/m_editor_ovl.c:1816-1886 |
| PC save | pc/src/pc_m_card.c:50-67, 714-778, 805-937, 1283-1343; src/second_game.c:95-103 |
| initial menu (GC only) | src/static/initial_menu.c; include/initial_menu.h; src/static/boot.c:723-771; pc/src/pc_os.c:197-209 |
| NES emulator | src/famicom_emu.c:84-216; src/game/m_scene.c:559-593 |
| zurumode pause | src/game/m_pause.c; include/m_pause.h |
