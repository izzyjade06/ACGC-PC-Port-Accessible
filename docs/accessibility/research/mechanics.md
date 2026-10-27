# Gameplay mechanics that are visual-only: accessibility research report

Scope: fishing (bobber/uki + fish shadows/gyoei), bug catching (insects, net), bees/wasp nest, mosquito,
digging (buried items, fossils, gyroids, cracks, shine spot, pitfalls, holes, planting), tree shaking and
axes, money rock, balloon presents (fuusen), snowmen, weeds/flowers, events (fishing tourney, sports fair,
aerobics/radio exercise, Wisp spirits), beach/island, NES games, soccer ball.

All paths are relative to `C:/Users/<user>/ACGC-PC-Port`. Line numbers were taken from the working tree
at commit `4099d24` (Version 0.9.3). Nothing in the repo was modified.

---------------------------------------------------------------------------------------------------------

## 0. Conventions every section relies on

### 0.1 World coordinates, units, angles

* 1 tile ("unit", `ut`) = **40.0 world units** (`mFI_UNIT_BASE_SIZE`, `include/m_field_info.h:16`).
* 1 acre ("block", `bk`) = 16 x 16 tiles = 640 units (`UT_BASE_NUM 16`, `include/m_field_make.h:25`).
* Field grid: `BLOCK_X_NUM 7`, `BLOCK_Z_NUM 10` (incl. border/sea rows); the save-file fg arrays are
  `FG_BLOCK_X_NUM 5` x `FG_BLOCK_Z_NUM 6` and are indexed `(bx-1) + (bz-1)*5` (`include/m_field_make.h:17-28`,
  `src/game/m_field_info.c:2105-2116`).
* **+X = east, +Z = south** (the balloon spawn table comments confirm "Z:0.8 = row Q, above A"; see
  `src/actor/ac_fuusen.c:345-353`).
* Angles are `s16` binary angles (65536 = 360 deg). Code moves things forward with
  `x += sin_s(a)*d; z += cos_s(a)*d` (e.g. `src/game/m_player_main_ready_rod.c_inc:70-76`), so
  **0 = facing south (+Z), 0x4000 = east (+X), 0x8000 = north, 0xC000 (= -0x4000) = west**.
* `ACTOR::player_angle_y` is the angle **from the actor to the player**; `player_distance_xz` is the flat
  distance (`include/m_actor.h:1130-1133`).

### 0.2 Reaching game state from a per-frame poll

```c
#include "m_common_data.h"   /* Common_Get(), Save_Get(), Now_Private, CLIP() */
#include "m_play.h"          /* GAME_PLAY, play_main */
#include "m_player_lib.h"    /* GET_PLAYER_ACTOR(), mPlib_* */

extern GAME* gamePT;                                   /* include/game.h:79 */
#define Common_Get(name) (common_data.name)            /* include/m_common_data.h:341 */
#define Save_Get(name)   (Common_Get(save.save.name))  /* :345 */
#define Now_Private      (Common_Get(now_private))     /* :355 */
#define CLIP(n)          (Common_Get(clip).n)          /* :381 */
#define GET_PLAYER_ACTOR(play) get_player_actor_withoutCheck(play)   /* include/m_player_lib.h:193 */
```

* Play scene check: `gamePT != NULL && gamePT->exec == play_main` (`include/m_play.h:129`).
  NES emulator uses `famicom_emu_main` instead (section 14).
* Player: `PLAYER_ACTOR* pl = GET_PLAYER_ACTOR((GAME_PLAY*)gamePT);` Current state:
  `pl->now_main_index` (`include/m_player.h` struct, offset 0x0CF8) or `mPlib_get_player_actor_main_index(gamePT)`.
* Actor lists: `((GAME_PLAY*)gamePT)->actor_info.list[part]` (`Actor_list{int num_actors; ACTOR* actor;}`,
  walk via `actor->next_actor`), or `Actor_info_name_search(&play->actor_info, mAc_PROFILE_xxx, ACTOR_PART_xxx)`
  (`include/m_actor.h:1159-1205`). Parts: `FG=0, ITEM=1, UNUSED=2, PLAYER=3, NPC=4, BG=5, EFFECT=6, CONTROL=7`
  (`include/m_actor.h:778-787`).
* **Fish shadows and insects are NOT in the actor lists.** They are "virtual" actors embedded in a single
  control actor (`GYOEI_ACTOR::ctrl[2]`, `aINS_CTRL_ACTOR::insect_actor[9]`), so enumerate them through
  the control actor (sections 1.6 and 2.2).

### 0.3 Update order and tick rate (important for edge detection)

* `play_main` (`src/game/m_play.c:858`) -> `mCon_main` (input read, :868) -> `Game_play_move` (:893) ->
  `Game_play_move_fbdemo_not_move` (:502) -> `Actor_info_call_actor` (:535) -> `mMsg_Main` (:542).
  Actors only run while `play->submenu.process_status == mSM_PROCESS_WAIT` (:524) - nothing moves while
  the inventory/menus are open.
* `Actor_info_call_actor` walks parts in index order, so per frame: **player (3) -> uki/bobber, bee, snowman,
  ball (5) -> gyoei fish + insects (7)**.
* The PC port runs the bobber and fish at a **fixed 60 Hz logic rate** regardless of render FPS:
  `graph_dt_60hz_ticks()` (`src/graph.c:131`, up to 4 ticks per frame) is used by
  `aUKI_actor_move` (`src/actor/ac_uki_move.c_inc:934-1015`) and `aGYO_actor_move`
  (`src/actor/ac_gyoei_move.c_inc:213-266`). All fishing timers below are therefore in **60 Hz ticks**
  (divide by 60 for seconds). Insects use `dt_num_60fps_frames` scaling (also 60 Hz-equivalent frames).
* Recommended poll point: **right after `Game_play_move(game);` in `play_main` (`src/game/m_play.c:893`)**:

  ```c
  #ifdef TARGET_PC
      pc_access_play_update((GAME_PLAY*)game);   /* new, one line */
  #endif
  ```

  At that point all actors have run for the frame, so one-frame flags such as `UKI_ACTOR::touched_flag`
  (set by the fish at the end of the frame, consumed by the bobber next frame) are still visible.

### 0.4 Existing audio and rumble you can reuse

* Positional one-shot SFX: `void sAdo_OngenTrgStart(u16 id, const xyz_t* pos);` looping/positional:
  `void sAdo_OngenPos(u32 owner, u8 id, const xyz_t* pos);` non-positional: `void sAdo_SysTrgStart(u16 id);`
  (`include/audio.h:61-82`, ids in `include/audio_defs.h`). The port mixes jaudio at 32 kHz; for the
  *latency-critical* fishing bite cue use the access layer's own SDL-mixed earcon instead (see 1.9).
* Vanilla fishing sounds: cast lands `NA_SE_10B` (`ac_uki_move.c_inc:598`), reel-in `NA_SE_10C` (:535, :858),
  hooked-fish struggle `NA_SE_24` (only after the hook, `ac_gyo_test.c:636,649`), catch `NA_SE_11A`
  (`ac_gyo_test.c:724`). **There is no sound for a nibble or for the bite** - in vanilla these are purely
  visual (bobber dip/splash) + rumble.
* Rumble: game code calls `mVibctl_simple_entry(...)` and the PC pad layer forwards it to
  `SDL_GameControllerRumble` (`pc/src/pc_pad.c:180`). Rumble already fires on nibble
  (`aUKI_touch_vib_proc`, `ac_uki_move.c_inc:191-212`) and on bite entry/hook (`:214-236`) - a useful
  secondary cue for controller users, but not available on keyboard.

---------------------------------------------------------------------------------------------------------

## 1. Fishing

### 1.1 Actors involved

| Thing | Actor / struct | Where to find it |
|---|---|---|
| Bobber + line state | `UKI_ACTOR` (profile `mAc_PROFILE_UKI`, part BG) | `pl->fishing_rod_actor_p` (PLAYER_ACTOR offset 0x0F30) or `Actor_info_name_search(&play->actor_info, mAc_PROFILE_UKI, ACTOR_PART_BG)` |
| Fish shadows (max 2 live) | `GYOEI_ACTOR` control actor (profile `mAc_PROFILE_GYOEI`, part CONTROL) containing `aGYO_CTRL_ACTOR ctrl[2]` | `Actor_info_name_search(&play->actor_info, mAc_PROFILE_GYOEI, ACTOR_PART_CONTROL)`; the file-static `aGYO_ctrlActor` (`ac_gyoei.c:36`) is not exported |
| Fish currently interacting with the bobber | `aGYO_CTRL_ACTOR*` | `(aGYO_CTRL_ACTOR*)uki->child_actor` (set when the fish starts touching, `ac_gyo_test.c:555`) |
| Fleeing shadow after a scare | `GYO_KAGE_ACTOR` (profile `mAc_PROFILE_GYO_KAGE`, part BG) | actor list BG; spawned by `aGTT_kage_make_actor` (`ac_gyo_test.c:149-167`) |
| Released fish | `mAc_PROFILE_GYO_RELEASE` (part BG) | spawned when a caught fish is let go |

Fish logic programs: `ac_gyo_test.c` ("TEST" = all freshwater/normal fish) and `ac_gyo_kaseki.c` ("KASEKI" =
coelacanth, jellyfish, sea bass, red snapper, barred knifejaw, whale, salmon2->salmon); chosen in
`aGYO_setupActor` (`src/actor/ac_gyoei_clip.c_inc:104-125`). **Their action enums differ**, so detect
fishing moments from the bobber (`UKI_ACTOR`) which is common to both.

### 1.2 Bobber struct and enums (verbatim)

`include/ac_uki.h:12-70`:

```c
enum {
    aUKI_STATUS_0,
    aUKI_STATUS_CARRY,     /* 1: bobber in hand */
    aUKI_STATUS_READY,     /* 2: rod raised, about to cast */
    aUKI_STATUS_CAST,      /* 3: in flight */
    aUKI_STATUS_FLOAT,     /* 4: floating in water (waiting) */
    aUKI_STATUS_VIB,       /* 5: fish HOOKED, struggling */
    aUKI_STATUS_COMEBACK,  /* 6: reeling back (with or without fish) */
    aUKI_STATUS_CATCH,     /* 7: fish landed / in hand */

    aUKI_STATUS_NUM
};

typedef void (*aUKI_SET_VALUE_PROC)(ACTOR* actorx, xyz_t pos, xyz_t pos_speed, int angle_speed_y, int command);
typedef mActor_name_t (*aUKI_GET_FISH_TYPE)(ACTOR* actorx);

/* sizeof(UKI_ACTOR) == 0x2C8 */
typedef struct actor_uki_s {
    /* 0x000 */ ACTOR actor_class;
    /* 0x174 */ ACTOR* child_actor;           /* fish ctrl (aGYO_CTRL_ACTOR*) while nibbling/biting; later the GYO_RELEASE actor */
    /* 0x178 */ ClObjPipe_c col_pipe;
    /* 0x194 */ f32 _194;
    /* 0x198 */ MtxF mtxf;
    /* 0x1D8 */ s16 proc;                     /* aUKI_PROC_* (file-local enum in ac_uki.c) */
    /* 0x1DC */ xyz_t parabola_vec[2];
    /* 0x1F4 */ xyz_t parabola_acc[2];
    /* 0x20C */ f32 range;
    /* 0x210 */ aUKI_SET_VALUE_PROC set_value_proc;
    /* 0x214 */ aUKI_GET_FISH_TYPE get_fish_type_proc;   /* returns ITM_FISHxx / ITM_DUSTx for gyo_type */
    /* 0x218 */ xyz_t right_hand_pos;
    /* 0x224 */ xyz_t position_speed;
    /* 0x230 */ int angle_speed_y;
    /* 0x234 */ int command;                  /* written by player rod code: 1 normal,2 ready,3 cast,4 air,5 get,6 PULL (A pressed),7 force reel,8 force */
    /* 0x238 */ int status;                   /* aUKI_STATUS_* above */
    /* 0x23C */ xyz_t cast_goal_point;
    /* 0x248 */ xyz_t rod_top_position;
    /* 0x254 */ xyz_t left_hand_pos;
    /* 0x260 */ u8 touched_flag;              /* fish sets TRUE on each nibble; bobber clears next frame */
    /* 0x261 */ u8 hit_water_flag;            /* TRUE only on the tick the bobber lands */
    /* 0x262 */ s16 frame_timer;              /* per-proc countdown (see 1.4) */
    /* 0x264 */ s16 cast_timer;               /* 40 at cast; fish ignore bobber until 0 */
    /* 0x266 */ s16 touch_timer;              /* nibble bob sub-state: 2 dip start,3 below,4 resting; 5/6 bite */
    /* 0x268 */ xyz_t uki_pos;
    /* 0x274 */ xyz_t gyo_pos;
    /* 0x280 */ s_xyz uki_angle;
    /* 0x286 */ s16 uki_rot_speed;
    /* 0x288 */ int gyo_command;              /* written by FISH: 0 none, 1 nibbling (touch), 2 BITE */
    /* 0x28C */ int gyo_status;               /* written by BOBBER: see 1.3 */
    /* 0x290 */ int gyo_type;                 /* aGYO_TYPE_* of the fish interacting, -1 none */
    /* 0x294 */ f32 gyo_scale;
    /* 0x298 */ int color[3]; /* rgb */
    /* 0x2A4 */ u8 _2A4[0x10];
    /* 0x2B4 */ u8 coast_flag;
    /* 0x2B5 */ u8 _2B5;
    /* 0x2B8 */ f32 hamon_accum;
    /* 0x2BC */ f32 touch_vib_accum;
    /* 0x2C0 */ f32 logic_accum;              /* PC: 60 Hz tick accumulator */
    /* 0x2C4 */ int logic_ticks;
} UKI_ACTOR;
```

File-local proc enum, must be mirrored in the access code (`src/actor/ac_uki.c:13-27`):

```c
enum {
    aUKI_PROC_CARRY,   /* 0 */
    aUKI_PROC_READY,   /* 1 */
    aUKI_PROC_AIR,     /* 2  cast into nothing (no water) */
    aUKI_PROC_CAST,    /* 3  in flight */
    aUKI_PROC_WAIT,    /* 4  floating, no fish */
    aUKI_PROC_HIT,     /* 5  reeling in (52 ticks) */
    aUKI_PROC_TOUCH,   /* 6  fish NIBBLING */
    aUKI_PROC_BITE,    /* 7  fish BIT - press A now (until fish gives up) / struggle after hook */
    aUKI_PROC_CATCH,   /* 8 */
    aUKI_PROC_GET,     /* 9 */
    aUKI_PROC_FORCE,   /* 10 forced reel (warp/bee/mosquito) */

    aUKI_PROC_NUM
};
```

### 1.3 `gyo_status` (bobber-side fish state) values

Set by bobber `aUKI_set_proc_*` (`ac_uki_move.c_inc:795-905`) and read by the fish:

| value | meaning | set at |
|---|---|---|
| 0 | idle/reset | `aUKI_hit` (miss) :640-642, `aUKI_get` :773-775 |
| 1 | floating, available to fish | `aUKI_set_proc_wait` :837 |
| 2 | fish touching (nibble phase) | `aUKI_set_proc_touch` :869 |
| 3 | **fish bit, waiting for A** | `aUKI_set_proc_bite` :890 |
| 4 | **hooked, struggling** (A was pressed in time) | `aUKI_bite` :727 |
| 5 | struggle finished -> reel in with fish | `aUKI_bite` :714 |
| 6 | fish being lifted (CATCH) | `aUKI_set_proc_catch` :897 |
| 7 | fish in hand (GET) | `aUKI_set_proc_get` :904 |
| 8 | fish released back (spawns GYO_RELEASE) | `aUKI_catch` :757 |

### 1.4 The bobber state machine (exact transitions)

Per tick (`aUKI_actor_move`, `ac_uki_move.c_inc:934-1015`): `Uki_move_proc[proc]` -> `aUKI_BGcheck` ->
`aUKI_set_spd_relations_in_water` -> `aUKI_color`, only while `command != 0`.

1. **CARRY** (`aUKI_carry` :543): follows hand; `command==2` + `frame_timer` (4) expires -> READY.
2. **READY** (`aUKI_set_proc_ready` :803, `frame_timer=32`, status READY): `command==3` -> CAST, `command==4` -> AIR.
3. **CAST** (`aUKI_set_proc_cast` :824): `frame_timer=50`, **`cast_timer=40`**, parabola toward
   `cast_goal_point`, status CAST. `aUKI_cast` (:589): on `bg_collision_check.result.is_in_water`:
   `hit_water_flag=TRUE`, splash, rumble, **status=FLOAT**, `NA_SE_10B`, -> WAIT.
4. **WAIT** (`aUKI_wait` :603, entry `aUKI_set_proc_wait` :833: `frame_timer=12, gyo_status=1, gyo_type=-1, child_actor=NULL`):
   * decrements `cast_timer` each tick;
   * if `cast_timer==0 && gyo_command==1` -> **TOUCH** (fish started nibbling);
   * else if `command==6` (player pressed A): counts `frame_timer` 12 -> **HIT** (reel in, nothing);
   * else drift (`aUKI_coast_wave` -> `aUKI_movement` :332): within 130 units of the player it drifts with
     the water flow at 0.45 u/tick (0.225 while nibbling); farther than 130 units it is pulled toward the
     player at 0.8 u/tick. On WAVE/SAND attributes it stops (`coast_flag`).
5. **TOUCH** (`aUKI_set_proc_touch` :861: `frame_timer=12, gyo_status=2`; `aUKI_touch` :650):
   * `gyo_command==2` -> rumble, **BITE**;
   * `command==6` (A pressed during nibble) -> after 12 ticks **HIT** -> status COMEBACK, and the fish sees
     `uki->status==6` and flees (`ac_gyo_test.c:609-613`) = **"pulled too early"**.
   * Each nibble: fish sets `touched_flag=TRUE`; next tick `aUKI_set_spd_relations_in_water` (:428-434)
     clears it, sets `touch_timer=2`, ripple effect, nibble rumble. Bob sub-state: 2 -> (below water-1.7) 3 ->
     (back up) 4 and stays 4 until the next nibble (:436-456).
6. **BITE** (`aUKI_set_proc_bite` :872-891): splash; `frame_timer = timer[size]*2` with
   `static s16 timer[] = { 26, 39, 39, 39, 52, 65, 78, 78 };` (trash: 26); **`gyo_status=3`**.
   `aUKI_bite` (:675-746) each tick:
   * if `gyo_command != 2` (fish gave up) -> **WAIT** (missed);
   * if `command==6` (A pressed): `gyo_status=4`, `status=VIB` (first tick plays the strong bite rumble),
     bobber is dragged around; `frame_timer` counts down; at 0 -> `gyo_status=5`, **HIT** (with fish).
     There is **no failure path after the hook** - once A registers, the fish is always landed.
   * else (still waiting for A): touch rumble every 10 frames.
7. **HIT** (`aUKI_set_proc_hit` :842: `frame_timer=52`, status COMEBACK, `NA_SE_10C`; also stores
   `play->submenu.water_pos`). `aUKI_hit` (:632): at 0 -> CATCH if `gyo_status==5` else CARRY (empty).
8. **CATCH** (`aUKI_set_proc_catch` :893: `frame_timer=20, gyo_status=6, status=CATCH`) -> `command==5` GET /
   `command==1` released (`gyo_status=8`).
9. **FORCE** (`aUKI_force_command` :519): `command==8` (warp event) or `command==7` (forced reel, e.g. bee or
   mosquito appeared, `m_player_main_relax_rod.c_inc:82-86`).

### 1.5 The player side (who writes `uki->command`)

Player main indexes (value = position in enum at `include/m_player.h:100-223`):

| idx | state | meaning for fishing |
|---|---|---|
| 49 | `mPlayer_INDEX_READY_ROD` | wind-up; decides cast vs air (below) |
| 50 | `mPlayer_INDEX_CAST_ROD` | casting (`main_data.cast_rod.bobber_target_pos`) |
| 51 | `mPlayer_INDEX_AIR_ROD` | **cast failed - no valid water ahead** |
| 52 | `mPlayer_INDEX_RELAX_ROD` | line in water, waiting (A = pull) |
| 53 | `mPlayer_INDEX_COLLECT_ROD` | reeling back empty |
| 54 | `mPlayer_INDEX_VIB_ROD` | **fish hooked** |
| 55 | `mPlayer_INDEX_FLY_ROD` | fish flying out of water |
| 56 | `mPlayer_INDEX_NOTICE_ROD` | holding the fish up ("I caught a ...!") |
| 57 | `mPlayer_INDEX_PUTAWAY_ROD` | putting fish in pocket |

* Relax rod (`src/game/m_player_main_relax_rod.c_inc:44-90`): `status = Player_actor_Item_main()` returns
  `uki->status` (`m_player_item_rod.c_inc:150-165`). `status 3` -> `uki->command=3`; `status 5 (VIB)` ->
  request VIB_ROD; `status 6 (COMEBACK)` -> request COLLECT_ROD; default: **if `Player_actor_CheckController_forRod`
  (`chkTrigger(BUTTON_A)`, `m_player_controller.c_inc:45-58`) -> `uki->command = 6`**. If `bee_flag ||
  mosquito_flag` -> forced reel (`command=7`).
* VIB/FLY/COLLECT keep `command=6` (`m_player_item_rod.c_inc:167-289`); VIB -> FLY when status COMEBACK;
  FLY -> NOTICE when status CATCH.
* Equipped rod: `Now_Private->equipment == ITM_GOLDEN_ROD` selects the gold-rod tables
  (`ac_gyo_test.c:87-95`).
* Helpers: `mPlib_check_player_actor_main_index_catch_fish(game)` = FLY/NOTICE/PUTAWAY
  (`src/game/m_player_lib.c:3747`).

**Cast target** (`src/game/m_player_main_ready_rod.c_inc:45-120`): at anim frame >= 10 the target is
**player position + 100 units (2.5 tiles) along `shape_info.rotation.y`**. Five probe points (target, and
target +/-10 in X and Z) must all be water (`mCoBG_CheckWaterAttribute`), not moving BG, and the water
surface must be < 60 units above the player; otherwise -> AIR_ROD (bobber flops in the air and returns).
The access layer can replicate this read-only check to give a **"can cast here / no water ahead" cue
before the player presses A**.

### 1.6 Fish shadow struct, tables and per-species data (verbatim)

`include/ac_gyoei.h:12-161`:

```c
#define aGYO_MAX_GYOEI 2
#define aGYO_EXIST_MAX 4

enum fish_type {
    aGYO_TYPE_CRUCIAN_CARP,      /* 0 */
    aGYO_TYPE_BROOK_TROUT,       /* 1 */
    aGYO_TYPE_CARP,              /* 2 */
    aGYO_TYPE_KOI,               /* 3 */
    aGYO_TYPE_CATFISH,           /* 4 */
    aGYO_TYPE_SMALL_BASS,        /* 5 */
    aGYO_TYPE_BASS,              /* 6 */
    aGYO_TYPE_LARGE_BASS,        /* 7 */
    aGYO_TYPE_BLUEGILL,          /* 8 */
    aGYO_TYPE_GIANT_CATFISH,     /* 9 */
    aGYO_TYPE_GIANT_SNAKEHEAD,   /* 10 */
    aGYO_TYPE_BARBEL_STEED,      /* 11 */
    aGYO_TYPE_DACE,              /* 12 */
    aGYO_TYPE_PALE_CHUB,         /* 13 */
    aGYO_TYPE_BITTERLING,        /* 14 */
    aGYO_TYPE_LOACH,             /* 15 */
    aGYO_TYPE_POND_SMELT,        /* 16 */
    aGYO_TYPE_SWEETFISH,         /* 17 */
    aGYO_TYPE_CHERRY_SALMON,     /* 18 */
    aGYO_TYPE_LARGE_CHAR,        /* 19 */
    aGYO_TYPE_RAINBOW_TROUT,     /* 20 */
    aGYO_TYPE_STRINGFISH,        /* 21 */
    aGYO_TYPE_SALMON,            /* 22 */
    aGYO_TYPE_GOLDFISH,          /* 23 */
    aGYO_TYPE_PIRANHA,           /* 24 */
    aGYO_TYPE_AROWANA,           /* 25 */
    aGYO_TYPE_EEL,               /* 26 */
    aGYO_TYPE_FRESHWATER_GOBY,   /* 27 */
    aGYO_TYPE_ANGELFISH,         /* 28 */
    aGYO_TYPE_GUPPY,             /* 29 */
    aGYO_TYPE_POPEYED_GOLDFISH,  /* 30 */
    aGYO_TYPE_COELACANTH,        /* 31 */
    aGYO_TYPE_CRAWFISH,          /* 32 */
    aGYO_TYPE_FROG,              /* 33 */
    aGYO_TYPE_KILLIFISH,         /* 34 */
    aGYO_TYPE_JELLYFISH,         /* 35 */
    aGYO_TYPE_SEA_BASS,          /* 36 */
    aGYO_TYPE_RED_SNAPPER,       /* 37 */
    aGYO_TYPE_BARRED_KNIFEJAW,   /* 38 */
    aGYO_TYPE_ARAPAIMA,          /* 39 */
    aGYO_TYPE_NUM,               /* 40 */
    aGYO_TYPE_WHALE = aGYO_TYPE_NUM, /* 40 */
    aGYO_TYPE_EMPTY_CAN,         /* 41 */
    aGYO_TYPE_BOOT,              /* 42 */
    aGYO_TYPE_OLD_TIRE,          /* 43 */
    aGYO_TYPE_SALMON2,           /* 44 */
    aGYO_TYPE_EXTENDED_NUM
};
#define aGYO_IS_FISH_TRASH(type) ((type) >= aGYO_TYPE_EMPTY_CAN && (type) <= aGYO_TYPE_OLD_TIRE)

enum { aGYO_SIZE_XXS, aGYO_SIZE_XS, aGYO_SIZE_S, aGYO_SIZE_M, aGYO_SIZE_L, aGYO_SIZE_XL, aGYO_SIZE_XXL,
       aGYO_SIZE_WHALE, aGYO_SIZE_NUM };

/* sizeof(aGYO_CTRL_ACTOR) == 0x254 */
struct gyo_ctrl_actor_s {
    /* 0x000 */ TOOLS_ACTOR tools_class;   /* tools_class.actor_class is a full ACTOR: world.position, world.angle.y */
    /* 0x1CC */ ACTOR* linked_actor; /* Generally UKI_ACTOR */
    /* 0x1D0 */ int exist;                 /* TRUE while this slot is a live shadow */
    /* 0x1D4 */ int draw_type;             /* 0 shadow, 1 fish model (caught) */
    /* 0x1D8 */ int gyo_type;              /* aGYO_TYPE_* (may switch to trash at bite time) */
    /* 0x1DC */ s16 size_type;             /* aGYO_SIZE_* */
    /* 0x1E0 */ int action;                /* aGTT_ACTION_* or aGKK_ACTION_* depending on program */
    /* 0x1E4 */ aGYO_ACT_PROC act_proc;
    /* 0x1E8 */ int anim_frame;
    /* 0x1EC */ f32 speed_step;
    /* 0x1F0 */ f32 speed;
    /* 0x1F4 */ f32 range;
    /* 0x1F8 */ int _1F8;
    /* 0x1FC */ ClObjPipe_c col_pipe;
    /* 0x218 */ int work0;                 /* action timer; in BITE = remaining bite window (ticks) */
    /* 0x21C */ f32 fwork0;
    /* 0x220 */ f32 fwork1;
    /* 0x224 */ f32 fwork2;
    /* 0x228 */ f32 fwork3;
    /* 0x22C */ s16 swork0;
    /* 0x22E */ s16 swork1;
    /* 0x230 */ s16 swork2;
    /* 0x232 */ s16 swork3;
    /* 0x234 */ s16 swork4;
    /* 0x236 */ s16 move_counter;
    /* 0x238 */ s16 move_angle;
    /* 0x23A */ s16 pattern_subcounter;
    /* 0x23C */ s16 pattern_counter;
    /* 0x23E */ s16 touch_counter;         /* nibble budget, starts 5 */
    /* 0x240 */ u16 gyo_flags;             /* see bit list below */
    /* 0x242 */ u8 swim_flag;
    /* 0x243 */ u8 escape_flag;            /* set by ballcheck/hitcheck -> flee */
    /* 0x244 */ int alpha;
    /* 0x248 */ int col_flags;
    /* 0x24C */ u8* overlay_p;
    /* 0x250 */ f32 draw_accum;
};

/* sizeof(GYOEI_ACTOR) == 0x634 */
struct gyoei_actor_s {
    /* 0x000 */ ACTOR actor_class;
    /* 0x174 */ aGYO_CTRL_ACTOR ctrl[aGYO_MAX_GYOEI];
    /* 0x61C */ u8 exist[aGYO_EXIST_MAX];
    /* 0x620 */ int segment_type[aGYO_EXIST_MAX];
    /* 0x630 */ f32 logic_accum;
};
```

`gyo_flags` bits (derived from `ac_gyo_test.c`, `ac_gyo_kaseki.c`, `ac_gyoei_move.c_inc`, `ac_gyoei_draw.c_inc`):
`0x1` another fish is approaching (this one won't search) | `0x2` **this fish is interested (NEAR/TOUCH/BITE)**,
set in `aGTT_near_init` (`ac_gyo_test.c:795`) / `aGKK_near_init` (`ac_gyo_kaseki.c:749`), cleared in wait_init |
`0x4` caught (data area swapped to fish model) | `0x8` request model swap | `0x10` putting away | `0x20` destroy
request | `0x40` hit wall | `0x80` turning | `0x100` stranded/out-of-water timeout | `0x200` show caught fish.

Per-species table (`src/actor/ac_gyoei_type.c_inc:1-55`):

```c
typedef struct gyoei_type_s {
    short size;          /* aGYO_SIZE_* */
    short search_area;   /* index into aGYO_search_area / aGYO_search_angle */
    int bite_time;       /* index into aGYO_bite_time */
} aGYO_type_c;

static aGYO_type_c gyoei_type[] = {
    { aGYO_SIZE_XS, 3, 4 }, // aGYO_TYPE_CRUCIAN_CARP
    { aGYO_SIZE_S, 3, 2 }, // aGYO_TYPE_BROOK_TROUT
    { aGYO_SIZE_L, 2, 3 }, // aGYO_TYPE_CARP
    { aGYO_SIZE_L, 2, 3 }, // aGYO_TYPE_KOI
    { aGYO_SIZE_L, 3, 4 }, // aGYO_TYPE_CATFISH
    { aGYO_SIZE_XS, 3, 3 }, // aGYO_TYPE_SMALL_BASS
    { aGYO_SIZE_M, 2, 2 }, // aGYO_TYPE_BASS
    { aGYO_SIZE_L, 1, 1 }, // aGYO_TYPE_LARGE_BASS
    { aGYO_SIZE_XS, 4, 4 }, // aGYO_TYPE_BLUEGILL
    { aGYO_SIZE_XL, 2, 4 }, // aGYO_TYPE_GIANT_CATFISH
    { aGYO_SIZE_XL, 2, 1 }, // aGYO_TYPE_GIANT_SNAKEHEAD
    { aGYO_SIZE_L, 2, 3 }, // aGYO_TYPE_BARBEL_STEED
    { aGYO_SIZE_M, 3, 3 }, // aGYO_TYPE_DACE
    { aGYO_SIZE_XS, 3, 3 }, // aGYO_TYPE_PALE_CHUB
    { aGYO_SIZE_XXS, 2, 1 }, // aGYO_TYPE_BITTERLING
    { aGYO_SIZE_XXS, 3, 3 }, // aGYO_TYPE_LOACH
    { aGYO_SIZE_XXS, 3, 3 }, // aGYO_TYPE_POND_SMELT
    { aGYO_SIZE_XS, 2, 1 }, // aGYO_TYPE_SWEETFISH
    { aGYO_SIZE_XS, 1, 1 }, // aGYO_TYPE_CHERRY_SALMON
    { aGYO_SIZE_L, 1, 1 }, // aGYO_TYPE_LARGE_CHAR
    { aGYO_SIZE_M, 2, 2 }, // aGYO_TYPE_RAINBOW_TROUT
    { aGYO_SIZE_XL, 1, 1 }, // aGYO_TYPE_STRINGFISH
    { aGYO_SIZE_L, 2, 1 }, // aGYO_TYPE_SALMON
    { aGYO_SIZE_XXS, 2, 3 }, // aGYO_TYPE_GOLDFISH
    { aGYO_SIZE_XS, 4, 3 }, // aGYO_TYPE_PIRANHA
    { aGYO_SIZE_M, 3, 2 }, // aGYO_TYPE_AROWANA
    { aGYO_SIZE_S, 1, 1 }, // aGYO_TYPE_EEL
    { aGYO_SIZE_XS, 2, 4 }, // aGYO_TYPE_FRESHWATER_GOBY
    { aGYO_SIZE_XS, 2, 2 }, // aGYO_TYPE_ANGELFISH
    { aGYO_SIZE_XXS, 2, 3 }, // aGYO_TYPE_GUPPY
    { aGYO_SIZE_XXS, 2, 3 }, // aGYO_TYPE_POPEYED_GOLDFISH
    { aGYO_SIZE_XL, 2, 0 }, // aGYO_TYPE_COELACANTH
    { aGYO_SIZE_XS, 4, 4 }, // aGYO_TYPE_CRAWFISH
    { aGYO_SIZE_XXS, 4, 3 }, // aGYO_TYPE_FROG
    { aGYO_SIZE_XXS, 2, 2 }, // aGYO_TYPE_KILLIFISH
    { aGYO_SIZE_M, 2, 4 }, // aGYO_TYPE_JELLYFISH
    { aGYO_SIZE_L, 3, 2 }, // aGYO_TYPE_SEA_BASS
    { aGYO_SIZE_L, 2, 1 }, // aGYO_TYPE_RED_SNAPPER
    { aGYO_SIZE_L, 2, 0 }, // aGYO_TYPE_BARRED_KNIFEJAW
    { aGYO_SIZE_XXL, 1, 1 }, // aGYO_TYPE_ARAPAIMA
    { aGYO_SIZE_WHALE, 1, 1 }, // aGYO_TYPE_WHALE
    { aGYO_SIZE_XXS, 1, 3 }, // aGYO_TYPE_EMPTY_CAN
    { aGYO_SIZE_M, 2, 4 }, // aGYO_TYPE_BOOT
    { aGYO_SIZE_L, 2, 4 }, // aGYO_TYPE_OLD_TIRE
    { aGYO_SIZE_L, 2, 1 }, // aGYO_TYPE_SALMON2
};
```

Behaviour tables (`src/actor/ac_gyo_test.c:30-63`; identical copies in `ac_gyo_kaseki.c:35-68`), indexed by
`size_type` (8) or `[rod][search_area|bite_time]`:

```c
static f32 aGTT_speed[8]          = { 1.0f, 1.25f, 1.25f, 1.5f, 1.75f, 2.0f, 2.2f, 2.2f };     /* approach speed */
static f32 aGTT_back_speed[8]     = { -0.38f, -0.4f, -0.42f, -0.42f, -0.45f, -0.5f, -0.7f, -0.7f };
static s16 aGTT_touch_count[8]    = { 19, 19, 19, 19, 20, 22, 24, 24 };                     /* nibble spacing base */
static f32 aGTT_touch_distance[8] = { 12.0f, 13.0f, 15.0f, 15.0f, 20.0f, 25.0f, 30.0f, 30.0f };
static f32 aGYO_shadow_scale[8]   = { 0.3f, 0.4f, 0.5f, 0.5f, 0.6f, 0.8f, 1.2f, 10.0f };
static f32 aGYO_search_area[][5]  = { {40.0f, 40.0f, 40.0f, 50.0f, 60.0f},   // regular rod
                                      {40.0f, 40.0f, 40.0f, 50.0f, 60.0f} }; // gold rod
static f32 aGYO_search_angle[][5] = { {3.0f, 7.0f, 30.0f, 50.0f, 180.0f},    // regular rod (+/- degrees)
                                      {7.5f, 15.0f, 40.0f, 60.0f, 180.0f} }; // gold rod
static f32 aGYO_bite_time[][5]    = { {10.0f, 11.0f, 12.0f, 15.0f, 45.0f},   // regular rod
                                      {11.0f, 12.0f, 13.0f, 18.0f, 60.0f} }; // gold rod
```

Fish action enums (file-local):

```c
/* src/actor/ac_gyo_test.c:7-17 (all "normal" fish) */
enum { aGTT_ACTION_SWIM, aGTT_ACTION_WAIT, aGTT_ACTION_ESCAPE, aGTT_ACTION_NEAR, aGTT_ACTION_TOUCH,
       aGTT_ACTION_BITE, aGTT_ACTION_COMEBACK, aGTT_ACTION_NUM };      /* BITE = 5 */
/* src/actor/ac_gyo_kaseki.c:7-21 (coelacanth, jellyfish, sea bass, snapper, knifejaw, whale, salmon) */
enum { aGKK_ACTION_SWIM, aGKK_ACTION_SWIM2, aGKK_ACTION_SWIM3, aGKK_ACTION_SWIM4, aGKK_ACTION_WAIT,
       aGKK_ACTION_WAIT_MONSTER, aGKK_ACTION_ESCAPE, aGKK_ACTION_NEAR, aGKK_ACTION_TOUCH, aGKK_ACTION_BITE,
       aGKK_ACTION_COMEBACK, aGKK_ACTION_NUM };                          /* BITE = 9 */
```

`aGKK_ACTION_WAIT_MONSTER` has act_proc `none_proc1` (`ac_gyo_kaseki.c:780-783,800-806`): the whale and all
shadows spawned in the **offing (deep sea) acres never move and never bite** - announce them as "distant
shadow, out of reach" or filter them out.

### 1.7 What makes a fish notice, approach, nibble, bite, give up or flee (exact)

From `ac_gyo_test.c` (kaseki equivalent in the same shape):

* **Notice the bobber** (`aGTT_search_Uki` :300-346), checked during SWIM/WAIT/ESCAPE. All of:
  * no other fish approaching (`(gyo_flags & 1) == 0`; `bite_check` in `ac_gyoei_move.c_inc:195-211` sets bit 1
    on every fish while any fish has bit 2 - **only one fish can go for the bobber at a time**);
  * `uki->cast_timer == 0` (i.e. 40 ticks of WAIT after landing, 0.67 s);
  * 3D distance fish->bobber < `aGYO_search_area[rod][search_area]` (40/40/40/50/60 units) and |dy| < 10;
  * bobber within +/- `aGYO_search_angle` of the fish's facing (`shape_info.rotation.y`). For most fish
    (`search_area` 2 or 3) the cone is +/-30 deg or +/-50 deg; picky fish (`search_area` 1: large bass,
    cherry salmon, large char, stringfish, eel, arapaima) need the bobber within **+/-7 deg** of the nose
    (+/-15 deg with the golden rod); `search_area` 4 (bluegill, piranha, crawfish, frog) = any direction, 60 units.
  * Fish face **upstream** (`aGTT_flow_direction`, :286-292, chases `flow + 180 deg`), so in rivers the bobber
    must be placed upstream of the fish, and the current then drifts it toward the fish's nose.
* **Splash scare**: if the bobber lands (`uki->hit_water_flag`, only on the landing tick) within 17 units
  (XXS/XS) or 22 units (others) of a fish, it turns away and ESCAPEs (:323-331).
* **Player scare** (`aGTT_player_near` :348-390): player dashing (`mPlayer_INDEX_DASH`) within 110 units, or an
  axe hit / net stop / shovel hit within 150 units, or `escape_flag` (ball/snowball splash within 150, or a
  hooked fish thrashing within 70/85/100 units by size - `aGYO_ballcheck`/`aGYO_hitcheck`,
  `ac_gyoei_clip.c_inc:150-206`). The fish then becomes a fleeing GYO_KAGE actor and the slot is destroyed.
* **Approach** (NEAR, `aGTT_near` :536-563; init :794: `gyo_flags |= 2`, speed `aGTT_speed[size]`): turns toward
  the bobber; gives up if it gets > search_area away or |dy| > 10; when within `aGTT_touch_distance[size]`
  (12-30 units) and `uki->gyo_status == 1` it sets `uki->gyo_command = 1`, `uki->gyo_type`, `uki->child_actor`
  and goes TOUCH.
* **Nibbles** (TOUCH, `aGTT_touch` :565-614; init :800: `work0=0, touch_counter=5`): whenever `work0` reaches 0
  and the bobber is within touch distance:
  * **bite** if `(1/4 random && aGYO_check_fall) || --touch_counter == 0`, but only when `uki->gyo_status == 2`
    (bobber in TOUCH proc): sets **`uki->gyo_command = 2`** (:589); 1/20 chance (if the player has a free
    pocket slot) to swap the fish for trash by size (`gomi[]` :593: XXS/XS can, S/M/L boot, XL/XXL/W tire);
    then BITE.
  * otherwise a **nibble**: `uki->touched_flag = TRUE`, next contact in
    `work0 = (touch_count[size] + RANDOM2_F(30)) * 2` ticks (fqrand2 is [-0.5,0.5), so 8-68 ticks for small
    fish up to 18-78 for XXL), fish backs off at `aGTT_back_speed`.
  * => **0 to 4 nibbles, then the bite on the 5th contact at the latest.**
* **Bite window** (BITE init :807-811): `work0 = aGYO_bite_time[rod][gyoei_type[type].bite_time] * 2`, counted
  down once per tick in `aGTT_bite` (:681-687) *while `uki->gyo_status != 4`*; at 0 the fish sets
  `uki->gyo_command = 0` and flees as a kage. Note the bite window is evaluated **after** the trash swap.

  | bite_time idx | normal rod | golden rod | species (normal rod window) |
  |---|---|---|---|
  | 0 | 20 ticks = **0.33 s** | 22 = 0.37 s | coelacanth, barred knifejaw |
  | 1 | 22 = **0.37 s** | 24 = 0.40 s | large bass, giant snakehead, bitterling, sweetfish, cherry salmon, large char, stringfish, salmon, eel, red snapper, arapaima |
  | 2 | 24 = **0.40 s** | 26 = 0.43 s | brook trout, bass, rainbow trout, arowana, angelfish, killifish, sea bass |
  | 3 | 30 = **0.50 s** | 36 = 0.60 s | carp, koi, small bass, barbel steed, dace, pale chub, loach, pond smelt, goldfish, piranha, guppy, pop-eyed goldfish, frog, **empty can** |
  | 4 | 90 = **1.50 s** | 120 = 2.00 s | crucian carp, catfish, bluegill, giant catfish, freshwater goby, crawfish, jellyfish, **boot, tire** |

* **Hooked**: when `uki->gyo_status == 4` the fish stays attached, emits `NA_SE_24` positionally, calls
  `hitcheck` (scares other fish), and when `uki->gyo_status == 5` goes COMEBACK (:681-683).
  Struggle duration (bobber `frame_timer`): XXS 52, XS/S/M 78, L 104, XL 130, XXL/whale 156 ticks; trash 26.
  No input is needed during the struggle.
* `aGTT_warp_event` (:216-226): any event warp cancels (fish escapes).

### 1.8 Polling recipe: detecting every key fishing moment

```c
/* mirror of file-local enums */
enum { UKI_PROC_CARRY, UKI_PROC_READY, UKI_PROC_AIR, UKI_PROC_CAST, UKI_PROC_WAIT, UKI_PROC_HIT,
       UKI_PROC_TOUCH, UKI_PROC_BITE, UKI_PROC_CATCH, UKI_PROC_GET, UKI_PROC_FORCE };

PLAYER_ACTOR* pl  = GET_PLAYER_ACTOR(play);
UKI_ACTOR*    uki = (UKI_ACTOR*)pl->fishing_rod_actor_p;      /* NULL when no rod out */
int idx = pl->now_main_index;
```

| Moment | Detection (edge = compare with last frame's snapshot) | Notes |
|---|---|---|
| Rod out | `uki != NULL` and `idx` not a rod state -> rod is equipped (`Now_Private->equipment`) | |
| Cast starts | `idx` becomes 50 (CAST_ROD) | target = `pl->main_data.cast_rod.bobber_target_pos` |
| Cast failed | `idx` becomes 51 (AIR_ROD) | "No water ahead" |
| Bobber landed | `uki->status` 3 -> 4 (FLOAT) / `uki->proc` -> 4 | position `uki->actor_class.world.position` |
| Fish noticed bobber | any `ctrl[i].exist && (ctrl[i].gyo_flags & 2)` rising | fish position = `ctrl[i].tools_class.actor_class.world.position` |
| Nibble | `uki->touched_flag == TRUE` at end-of-frame poll **or** `uki->touch_timer` changes to 2 while `uki->gyo_command == 1` | count nibbles; fish type is `uki->gyo_type` |
| **BITE (press A now)** | `uki->gyo_command == 2` rising (fish sets it at end of frame N; bobber `proc` becomes 7 and `gyo_status` 3 on frame N+1) | remaining window: `((aGYO_CTRL_ACTOR*)uki->child_actor)->work0` ticks |
| Pulled too early | `uki->proc == UKI_PROC_TOUCH` and `uki->command == 6`, then `status` -> 6 with `gyo_status != 5` | fish turns into GYO_KAGE |
| Missed the bite | `uki->proc` 7 -> 4 without ever reaching `status == 5` | "It got away" |
| Hooked | `uki->status` -> 5 (VIB) / `idx` -> 54 | struggle length = `uki->frame_timer` |
| Landed | `uki->status` -> 7 (CATCH) / `idx` -> 56 (NOTICE_ROD) | `uki->get_fish_type_proc((ACTOR*)uki)` -> item id; name via `mIN_copy_name_str(buf, item)` (`include/m_item_name.h:43`) |
| Reeled in empty | `idx` -> 53 (COLLECT_ROD) | |
| Forced reel | `uki->proc == UKI_PROC_FORCE` | bee/mosquito/warp |

### 1.9 Recommended accessibility design (fishing)

**The bite window can be as short as 0.33 s, shorter than screen-reader speech latency.** The bite cue must be
a pre-loaded PCM earcon mixed directly by the access layer's SDL audio (target < 30 ms from detection), never
speech.

1. **Rod-in-hand aim assistant** (READY/idle with rod equipped):
   * Continuously evaluate the cast target (player pos + 100 units * facing) with the same 5-probe water test as
     `ready_rod.c_inc:81-107`. Soft "water" tick when valid, dull thud when not (on demand key, or on facing change).
   * For each live fish shadow compute: distance from predicted landing point `L` to the fish, the angle of `L`
     relative to the fish's facing, and compare with that fish's `search_area`/`search_angle` and the splash
     radius (17/22). Results: **"good spot" chime** (landing in cone, 22..search_area units), "too close, will
     scare" buzz (< 17/22 units), "behind the fish" (outside cone), "out of range". Fish species are hidden in
     the real game, so only size is available; the cone width depends on species - use the widest cone that
     is consistent (most fish 30-50 deg) and say "good spot for most fish".
   * Optional helper key: "Suggest standing spot": for the nearest shadow pick a point 25-35 units in front of
     its nose (upstream), then search the 8 compass facings for a land tile at `L - 100*dir` that passes the
     cast test; speak it and offer auto-walk (shared auto-walk feature).
2. **Fish shadow radar** (always available near water): per shadow a soft positional bubbling loop; pitch
   by size (XXS high ... XXL low), volume by distance; speak on request: "Large shadow, 2 tiles north, 1 east,
   facing west". Size words: XXS tiny, XS very small, S small, M medium, L large, XL very large, XXL huge.
   Skip `WAIT_MONSTER`/whale shadows (unreachable) or label them "far out to sea".
3. **While the line is in the water (RELAX_ROD):**
   * Bobber position beacon: faint positional "float" tick every ~1 s.
   * Fish approaching (`gyo_flags & 2`): a rising soft hum panned at the fish, pitch increasing as
     distance to the bobber shrinks ("fish interested").
   * **Nibble**: short, quiet, low "plip" (e.g. 250 Hz, 40 ms) panned at the bobber; optional spoken count off.
     Teach the user: *do not press on these*.
   * **Bite**: loud, distinctive, high double "TING" (e.g. 1500 Hz + 2000 Hz, 60 ms each, no gap) plus
     optional controller rumble; nothing else plays during the window. Optionally a falling tone whose length
     equals the remaining `work0` so the user hears the window closing.
   * Hooked: "Hooked!" earcon (vanilla struggle SFX also starts); then landed: speak "Caught a <fish>!" (the game's
     own message box will also be read by the text reader - de-duplicate).
   * Missed: "It got away" (soft descending tone). Pulled early: "Too early" tone.
4. **Accessibility assists (config, default OFF; Stardew Access ships comparable fishing difficulty options):**
   * *Bite window multiplier*: on the BITE edge write `fish->work0 = max(fish->work0, configured_ticks)` via
     `(aGYO_CTRL_ACTOR*)uki->child_actor` (safe: the fish only decrements it).
   * *Auto-hook*: when BITE is detected, inject an A trigger into the pad state before the next `mCon_main`
     (pad layer) rather than writing `uki->command` directly; this reproduces exactly what the player code does.
   * *Ignore early presses*: swallow A while `uki->proc == UKI_PROC_TOUCH` to prevent "too early" losses.

### 1.10 Optional code hooks (only if polling proves insufficient)

| Event | File:line | One-liner |
|---|---|---|
| Nibble | `src/actor/ac_uki_move.c_inc:429-434` (inside `if (uki->touched_flag)`) | `pc_access_fish_event(PC_FISH_NIBBLE, uki);` |
| Bite start | `src/actor/ac_uki_move.c_inc:872` (`aUKI_set_proc_bite`) | `pc_access_fish_event(PC_FISH_BITE, uki);` |
| Hook | `src/actor/ac_uki_move.c_inc:729-733` (first tick of VIB) | `pc_access_fish_event(PC_FISH_HOOK, uki);` |
| Bite window known | `src/actor/ac_gyo_test.c:807-811`, `src/actor/ac_gyo_kaseki.c:761-765` | pass `gyo->work0` |

### 1.11 Where fish come from

`aSOG_gyoei_set` (`src/actor/ac_set_ovl_gyoei.c:2160`ff) spawns fish for the block the player is entering
(`set_manager->player_pos.next_bx/bz`) by month/term/time band (`include/ac_set_ovl_gyoei.h:12-57`, spawn areas
pool/waterfall/river mouth/offing/sea/river/pond, plus `aSOG_RANGE_PROC_FISHING_EVENT` and `_ISLAND`). Only two
slots exist (`aGYO_MAX_GYOEI`), slot freed by `aGYO_destruct`. Shadows are destroyed when > 600 units from the
player and in another block (`aGYO_cull_check`, `ac_gyoei_move.c_inc:179-193`). So the radar only ever has 0-2
fish, all in or next to the player's acre.

---------------------------------------------------------------------------------------------------------

## 2. Bug catching

### 2.1 Structs and enums (verbatim, `include/ac_insect_h.h`)

```c
#define aINS_ACTOR_NUM 9                                   /* :13  slot 8 reserved for MAKE_EXIST (held/converted bug) */
#define aINS_MAX_STRESS_DIST (3 * mFI_UNIT_BASE_SIZE_F)    /* :14  120 units */
#define aINS_PATIENCE_STEP 0.5f                            /* :15 */

enum insect_type {                         /* :17-63 ; item id = ITM_INSECT_START (0x2D00) + type */
    aINS_INSECT_TYPE_COMMON_BUTTERFLY,     /* 0 */
    aINS_INSECT_TYPE_YELLOW_BUTTERFLY,     /* 1 */
    aINS_INSECT_TYPE_TIGER_BUTTERFLY,      /* 2 */
    aINS_INSECT_TYPE_PURPLE_BUTTERFLY,     /* 3 */
    aINS_INSECT_TYPE_ROBUST_CICADA,        /* 4 */
    aINS_INSECT_TYPE_WALKER_CICADA,        /* 5 */
    aINS_INSECT_TYPE_EVENING_CICADA,       /* 6 */
    aINS_INSECT_TYPE_BROWN_CICADA,         /* 7 */
    aINS_INSECT_TYPE_BEE,                  /* 8 */
    aINS_INSECT_TYPE_COMMON_DRAGONFLY,     /* 9 */
    aINS_INSECT_TYPE_RED_DRAGONFLY,        /* 10 */
    aINS_INSECT_TYPE_DARNER_DRAGONFLY,     /* 11 */
    aINS_INSECT_TYPE_BANDED_DRAGONFLY,     /* 12 */
    aINS_INSECT_TYPE_LONG_LOCUST,          /* 13 */
    aINS_INSECT_TYPE_MIGRATORY_LOCUST,     /* 14 */
    aINS_INSECT_TYPE_CRICKET,              /* 15 */
    aINS_INSECT_TYPE_GRASSHOPPER,          /* 16 */
    aINS_INSECT_TYPE_BELL_CRICKET,         /* 17 */
    aINS_INSECT_TYPE_PINE_CRICKET,         /* 18 */
    aINS_INSECT_TYPE_DRONE_BEETLE,         /* 19 */
    aINS_INSECT_TYPE_DYNASTID_BEETLE,      /* 20 */
    aINS_INSECT_TYPE_FLAT_STAG_BEETLE,     /* 21 */
    aINS_INSECT_TYPE_JEWEL_BEETLE,         /* 22 */
    aINS_INSECT_TYPE_LONGHORN_BEETLE,      /* 23 */
    aINS_INSECT_TYPE_LADYBUG,              /* 24 */
    aINS_INSECT_TYPE_SPOTTED_LADYBUG,      /* 25 */
    aINS_INSECT_TYPE_MANTIS,               /* 26 */
    aINS_INSECT_TYPE_FIREFLY,              /* 27 */
    aINS_INSECT_TYPE_COCKROACH,            /* 28 */
    aINS_INSECT_TYPE_SAW_STAG_BEETLE,      /* 29 */
    aINS_INSECT_TYPE_MOUNTAIN_BEETLE,      /* 30 */
    aINS_INSECT_TYPE_GIANT_BEETLE,         /* 31 */
    aINS_INSECT_TYPE_SNAIL,                /* 32 */
    aINS_INSECT_TYPE_MOLE_CRICKET,         /* 33 */
    aINS_INSECT_TYPE_POND_SKATER,          /* 34 */
    aINS_INSECT_TYPE_BAGWORM,              /* 35 */
    aINS_INSECT_TYPE_PILL_BUG,             /* 36 */
    aINS_INSECT_TYPE_SPIDER,               /* 37 */
    aINS_INSECT_TYPE_ANT,                  /* 38 */
    aINS_INSECT_TYPE_MOSQUITO,             /* 39 */
    aINS_INSECT_TYPE_NUM,                  /* 40 */
    aINS_INSECT_TYPE_SPIRIT = aINS_INSECT_TYPE_NUM,   /* 40: Wisp's lost spirit (ITM_SPIRIT0..4) */
    aINS_INSECT_TYPE_NONE,
    aINS_INSECT_TYPE_EXTENDED_NUM
};

enum { aINS_PROGRAM_CHOU, aINS_PROGRAM_BATTA, aINS_PROGRAM_TONBO, aINS_PROGRAM_TENTOU, aINS_PROGRAM_HOTARU,
       aINS_PROGRAM_SEMI, aINS_PROGRAM_KABUTO, aINS_PROGRAM_GOKI, aINS_PROGRAM_HITODAMA, aINS_PROGRAM_AMENBO,
       aINS_PROGRAM_KA, aINS_PROGRAM_DANGO, aINS_PROGRAM_KERA, aINS_PROGRAM_MINO, aINS_PROGRAM_NUM };   /* :79-96 */

/* sizeof(aINS_INSECT_ACTOR) == 0x288 */            /* :175-232 */
typedef struct insect_actor_s {
    TOOLS_ACTOR tools_actor;   /* tools_actor.actor_class = ACTOR (world.position, world.angle.y, player_distance_xz...) */
    int exist_flag;
    int type;                  /* insect_type */
    aINS_MOVE_PROC move_proc;
    int action;                /* per-program enum (2.3); 0 is AVOID (fleeing) for most */
    aINS_ACTION_PROC action_proc;
    f32 _1E0;
    f32 _1E4;
    f32 speed_step;
    f32 target_speed;
    f32 patience;              /* 0..100 alertness; flees at >= 90 (see 2.4) */
    ClObjPipe_c col_pipe;
    f32 bg_range;
    f32 bg_height;
    int bg_type;
    mActor_name_t item;
    struct {
        u8 destruct : 1;
        u8 bit_1 : 1;          /* TRUE = not catchable (fleeing/escaped/released) */
        u8 bit_2 : 1;
        u8 bit_3 : 1;          /* life time expired */
        u8 bit_4 : 1;
        u8 bit_5 : 1;
        u8 bit_6 : 1;
        u8 bit_7 : 1;
    } insect_flags;
    f32 life_time;
    f32 alpha_time;
    f32 timer;
    int continue_timer;
    int flag;
    int s32_work0; int s32_work1; int s32_work2; int s32_work3;
    f32 f32_work0; f32 f32_work1; f32 f32_work2; f32 f32_work3;
    int _254;
    f32 _258;
    int alpha0; int alpha1; int alpha2;
    s16 ut_x;                  /* tree/rock unit the bug is attached to (tree insects, bagworm...) */
    s16 ut_z;
    Lights point_light;
    Light_list* light_list;
    int light_flag;
    s16 light_counter;
    s16 light_step;
} aINS_INSECT_ACTOR;

/* sizeof(aINS_CTRL_ACTOR) == 0x183C */
typedef struct insect_ctrl_actor_s {
    ACTOR actor_class;
    aINS_INSECT_ACTOR insect_actor[aINS_ACTOR_NUM];
} aINS_CTRL_ACTOR;

enum { aINS_PL_ACT_NONE, aINS_PL_ACT_REFLECT_AXE, aINS_PL_ACT_REFLECT_SCOOP, aINS_PL_ACT_DIG_SCOOP,
       aINS_PL_ACT_SHAKE_TREE, aINS_PL_ACT_NUM };     /* :251-259 one-frame "player did X at unit" signal */

/* sizeof(aINS_Clip_c) == 0x50 */                    /* :271-288 ; access: aINS_CLIP == Common_Get(clip).insect_clip */
typedef struct ac_insect_clip_s {
    aINS_make_insect_proc make_insect_proc;
    aINS_make_ant_proc make_ant_proc;
    void* unused_08;
    aINS_dt_proc dt_proc;
    aINS_make_actor_proc make_actor_proc;
    aINS_set_pl_act_tim_proc set_pl_act_tim_proc;
    aINS_chk_live_insect_proc chk_live_insect_proc;
    aINS_search_near_insect_proc search_near_insect_proc;   /* (x, z, game) -> nearest insect ACTOR* */
    int pl_action;
    int pl_action_ut_x;
    int pl_action_ut_z;
    aINS_position_move_proc position_move_proc;
    int ant_spawn_pending;
    aINS_Init_c ant_spawn_info;
    s8 ant_bx;
    s8 ant_bz;
} aINS_Clip_c;
```

Find the control actor: `Actor_info_name_search(&play->actor_info, mAc_PROFILE_INSECT, ACTOR_PART_CONTROL)`
(profile part CONTROL, `src/actor/ac_insect.c:32-44`), then iterate `insect_actor[0..8]` with `exist_flag == TRUE`.
Ants are a separate real actor `mAc_PROFILE_ANT` (part BG, `src/actor/ac_ant.c`), spawned via the clip.

Program per type (`src/actor/ac_insect_data.c_inc:538-580`): butterflies -> CHOU; 4 cicadas **and the bee (8)**
-> SEMI; dragonflies -> TONBO; locusts/crickets/grasshopper (13-18) -> BATTA; beetles (19-23, 29-31) -> KABUTO;
ladybugs, mantis, snail -> TENTOU; firefly -> HOTARU; cockroach -> GOKI; mole cricket -> KERA; pond skater ->
AMENBO; bagworm and spider -> MINO; pill bug and ant -> DANGO; mosquito -> KA; spirit -> HITODAMA.

### 2.2 Per-frame insect update (what you can read)

`aINS_actor_move` (`src/actor/ac_insect_move.c_inc:364-400`) for each existing insect: move ->
`aINS_set_player_info` (fills `player_distance_xz`, `player_distance_y`, `player_angle_y`) -> BG check ->
**`aINS_calc_patience`** -> life/alpha timers -> program `mv_proc` -> `aINS_set_catch_range` (registers a net
target with the player) -> cull/despawn (> 600 units and other block, `:254-287`).

### 2.3 Per-program action enums (file-local, verbatim)

```c
/* ac_ins_chou.c:9   */ enum { aICH_ACTION_AVOID, aICH_ACTION_LET_ESCAPE, aICH_ACTION_FLY, aICH_ACTION_LANDING, aICH_ACTION_HOVER, aICH_ACTION_REST, aICH_ACTION_NUM };
/* ac_ins_batta.c:9  */ enum { aIBT_ACTION_AVOID, aIBT_ACTION_LET_ESCAPE, aIBT_ACTION_CHANGE_DIRECTION, aIBT_ACTION_WAIT, aIBT_ACTION_JUMP, aIBT_ACTION_DROWN, aIBT_ACTION_NUM };
/* ac_ins_tonbo.c:15 */ enum { aITB_ACT_AVOID, aITB_ACT_LET_ESCAPE, aITB_ACT_FLY, aITB_ACT_ONIYANMA_FLY, aITB_ACT_WAIT, aITB_ACT_TOUCH_WATER, aITB_ACT_TOUCH_WATER_REVERSE, aITB_ACT_HOVER_WAIT_ON_WATER, aITB_ACT_FLY_ON_NOTICE, aITB_ACT_REST_ON_NOTICE, aITB_ACT_NUM };
/* ac_ins_tentou.c:16*/ enum { aITT_ACT_AVOID, aITT_ACT_AVOID_MAIMAI, aITT_ACT_LET_ESCAPE, aITT_ACT_LET_ESCAPE_MAIMAI, aITT_ACT_MOVE, aITT_ACT_WAIT, aITT_ACT_NUM };
/* ac_ins_hotaru.c:26*/ enum { aIHT_ACT_AVOID, aIHT_ACT_LET_ESCAPE, aIHT_ACT_FLY, aIHT_ACT_NUM };
/* ac_ins_semi.c:16  */ enum { aISM_ACT_AVOID, aISM_ACT_LET_ESCAPE, aISM_ACT_WAIT, aISM_ACT_NUM };
/* ac_ins_kabuto.c:20*/ enum { aIKB_ACTION_AVOID, aIKB_ACTION_LET_ESCAPE, aIKB_ACTION_WAIT, aIKB_ACTION_NUM };
/* ac_ins_goki.c:16  */ enum { aIGK_ACTION_AVOID, aIGK_ACTION_LET_ESCAPE, aIGK_ACTION_WAIT_ON_FLOWER, aIGK_ACTION_MOVE_ON_FLOWER, aIGK_ACTION_WAIT_ON_TREE, aIGK_ACTION_MOVE_ON_TREE, aIGK_ACTION_WAIT_ON_ITEM, aIGK_ACTION_MOVE_ON_ITEM, aIGK_ACTION_NUM };
/* ac_ins_hitodama.c:8*/ enum { aIHD_ACTION_AVOID, aIHD_ACTION_LET_ESCAPE, aIHD_ACTION_FLY, aIHD_ACTION_NUM };
/* ac_ins_amenbo.c:8 */ enum { aIAB_ACTION_WAIT, aIAB_ACTION_LET_ESCAPE, aIAB_ACTION_MOVE, aIAB_ACTION_REST, aIAB_ACTION_NUM };
/* ac_ins_ka.c:8     */ enum { aIKA_ACTION_AVOID, aIKA_ACTION_LET_ESCAPE, aIKA_ACTION_FLY, aIKA_ACTION_SEARCH, aIKA_ACTION_ATTACK_WAIT, aIKA_ACTION_ATTACK, aIKA_ACTION_NUM };
/* ac_ins_dango.c:9  */ enum { aIDG_ACTION_AVOID, aIDG_ACTION_LET_ESCAPE, aIDG_ACTION_STOP, aIDG_ACTION_HIDE, aIDG_ACTION_APPEAR, aIDG_ACTION_DIVE, aIDG_ACTION_DROWN, aIDG_ACTION_RETIRE, aIDG_ACTION_NUM };
/* ac_ins_kera.c:23  */ enum { aIKR_ACT_AVOID, aIKR_ACT_LET_ESCAPE, aIKR_ACT_HIDE, aIKR_ACT_APPEAR, aIKR_ACT_DIVE, aIKR_ACT_DROWN, aIKR_ACT_DUG, aIKR_ACT_NUM };
/* ac_ins_mino.c:28  */ enum { aIMN_ACT_AVOID, aIMN_ACT_LET_ESCAPE, aIMN_ACT_HIDE, aIMN_ACT_APPEAR, aIMN_ACT_APPEAR_STOP, aIMN_ACT_WAIT, aIMN_ACT_DISAPPEAR, aIMN_ACT_DIVE, aIMN_ACT_DROWN, aIMN_ACT_FALL, aIMN_ACT_NUM };
```

Generic rule for polling: `action == 0 (AVOID)` = fleeing (except AMENBO where 0 is WAIT); `insect_flags.bit_1`
= no longer catchable. Use `type` -> program mapping above to interpret other actions when needed.

### 2.4 Alertness model ("patience") - exact formulas

`src/actor/ac_insect_move.c_inc:76-196`:

* Stress radius: `min_dist = 120 + catch_ME_data[type]` (3D distance). `catch_ME_data` = +10 for robust/walker/
  evening cicada and bee (130 units), +20 migratory locust (140), **-20** (100 units) for cricket, grasshopper,
  bell cricket, pine cricket, drone/dynastid/flat stag beetle, ladybugs, mantis; 0 (120) for all others.
* For every actor in parts UNUSED, PLAYER, NPC, BG within `min_dist` (includes villagers walking by!):
  `idx = (int)((min_dist - 40) - max(dist - 40, 0)) / 20` clamped to 4;
  `stress = |xz displacement since last frame| * calc_table[idx]`, `calc_table = { 0.3, 1, 2, 5, 10 }`;
  the maximum over all actors is used.
* `patience += stress * 0.5` per frame when stressed (capped 100); `patience -= 0.5 * dt` when no stress.
* Flee threshold: `patience >= 90` (chou `ac_ins_chou.c:335`, batta `:229`) or `> 90` (semi `:210`, kabuto
  `aIKB_MAX_PATIENCE 90.0f`, goki `aIGK_MAX_PATIENCE`). Some programs also react at lower levels
  (butterfly changes behaviour below 70, `ac_ins_chou.c:398`).
* Instant scares (patience forced to 100): tree shaken (`mPlib_Check_tree_shaken`), axe vibration within 150,
  ball within 60, **missed net swing within 70** (`mPlib_Check_StopNet` with another label,
  `ac_ins_semi.c:141-161`), shovel hit within 30 (60 for TENTOU).
* Player speeds for intuition (max, full stick): walk 4.875, dash (B) 7.5 (`m_player_main_walk.c_inc:160-162`),
  **net-ready creep (hold A) 1.8** (`m_player_main_ready_walk_net.c_inc:84`). Example, butterfly at 60 units:
  walking adds ~12 patience/frame (flees in ~8 frames), creeping ~4.5/frame; standing still recovers 30/s.
  **Keyboard players always move at full stick**, so a "slow walk" modifier (scale stick magnitude, e.g. 0.3)
  in the PC input layer is strongly recommended in addition to the hold-A creep.

### 2.5 Catching with the net

* Insects register a target each frame if not `bit_1` (`aINS_set_catch_range`, `:336-347`): radius
  **24** for common/yellow butterfly, **8** for most others; cicadas, bee and beetles get 24 **only if the bug's
  facing is within 90 deg of the direction to the player** (else 0 = uncatchable from that side,
  `aINS_get_catch_range_sub :289-299`) - i.e. approach tree bugs from the side they face. Cockroach only when
  `flag == 4`.
* Swing resolution (`src/game/m_player_main_swing_net.c_inc:178-276`): after swing anim frame 6 the segment
  `net_top_col_pos -> net_bot_col_pos` (length 50, gold net 60) is tested against each registered sphere; the
  first hit becomes `pl->item_net_catch_label` (the insect actor pointer) and `item_net_catch_insect_idx` (type);
  `Player_actor_sound_AMI_GET`. Reach is roughly 1-1.5 tiles in front of the player.
* Player states: 41 SLIP_NET, 42 READY_NET (A held), 43 READY_WALK_NET (creeping), 44 SWING_NET, 45 PULL_NET,
  46 STOP_NET (swing missed), 47 NOTICE_NET ("I caught a ...!"), 48 PUTAWAY_NET.
  Helper: `mPlib_check_player_actor_main_index_catch_insect(game)` (`m_player_lib.c:3739`).
  Caught label: `mPlib_Get_item_net_catch_label()` (`include/m_player_lib.h:143`).

### 2.6 Hidden / triggered insects

* Mole cricket (KERA): underground, makes `NA_SE_MOLE_CRICKET_HIDE/OUT` sounds; dig the exact tile
  (`aINS_PL_ACT_DIG_SCOOP`, `ac_ins_kera.c:128-133`).
* Pill bug (DANGO): under rocks; hit the rock with shovel or axe (`aINS_PL_ACT_REFLECT_*`, `ac_ins_dango.c:65-67`).
* Bagworm and spider (MINO): drop from a tree when that tree is shaken (`aINS_PL_ACT_SHAKE_TREE`,
  `ac_ins_mino.c:104-106`).
* Firefly (HOTARU), pond skater (AMENBO) near water; spirit (HITODAMA) during the Wisp event (section 12.5).
* Vanilla already emits positional sounds for: cicada cries (`ac_ins_semi.c`), crickets/grasshoppers
  (`ac_ins_batta.c`), cockroach movement, mosquito buzz `NA_SE_KA_BUZZ`, pond skater, beetles, mole cricket.

### 2.7 Recommended accessibility design (bugs)

* **Bug radar**: list/track insects in `insect_actor[]` (name from `ITM_INSECT_START + type`, position, height
  `player_distance_y` -> "on tree", "on flower", "flying", "on water", "underground"). Positional earcon per
  category; speak "Common butterfly, 2 tiles north-east, flying".
* **Nervousness meter** for the tracked/nearest insect: continuous tone whose pitch/tempo follows
  `patience / 90` (calm = slow low ticks, about-to-flee = fast high ticks). This lets a blind player creep:
  stop when it speeds up, move when it calms. Speak "It flew away" on AVOID edge.
* **In-range cue**: while READY_NET, compute whether the insect sphere is within the net's reach in front of
  the player (use `pl->net_top_col_pos/net_bot_col_pos` and the catch radius); play a "lock" chime when a swing
  now would hit. For tree bugs also announce "wrong side, circle to the <dir>" when the facing test fails.
* Result: NOTICE_NET edge -> speak catch name (game message also appears); STOP_NET edge -> "Missed".
* Hidden bug hints: when the mole cricket sound plays, give its tile direction; when standing next to a rock or
  tree, optional hint "you could hit this rock / shake this tree".

---------------------------------------------------------------------------------------------------------

## 3. Bees (wasp nest), stings, and mosquitoes

### 3.1 Which trees have bees, and what shaking triggers

Trees hold hidden content encoded in the fg item id (`include/m_name_table.h:663-707`):
`TREE_BEES 0x005E, TREE_FTR 0x005F, TREE_LIGHTS 0x0060, TREE_PRESENT 0x0061, TREE_BELLS 0x0069,
CEDAR_TREE_BELLS 0x0078, CEDAR_TREE_FTR 0x0079, CEDAR_TREE_BEES 0x007A, GOLD_TREE_BELLS 0x007F,
GOLD_TREE_FTR 0x0080, GOLD_TREE_BEES 0x0081, CEDAR_TREE_LIGHTS 0x0082`. They render like a normal full tree,
so revealing them is a spoiler (see 16.3). `IS_ITEM_BEE_TREE(item)` is at `m_name_table.h:520`.

Shake (`src/game/m_player_main_shake_tree.c_inc`): A facing a shakeable tree with no tool or (PC_ENHANCEMENTS)
with net/rod (`m_player_controller.c_inc:114-134`) -> state 89 SHAKE_TREE with
`pl->main_data.shake_tree.item` = the tree fg id. At anim frame 10 (`:52-80`) the tree drop table runs
(`bg_item_tree_fruit_drop`, `src/bg_item/bg_item_common.c_inc:1110-1135`): bee trees spawn `mAc_PROFILE_BEE`
and drop a HONEYCOMB; `bee_flag` becomes TRUE when bees are born (`:102-122`) -> at frame 30 player goes to
SHOCK (99) facing `bee_angle_y`; otherwise at frame 29.5 `status_for_bee = ATTACK` is set.

### 3.2 Bee actor (verbatim) and logic

`include/ac_bee.h`:

```c
struct bee_actor_s {
    ACTOR actor_class;
    mActor_proc action_proc;
    int action;                  /* aBEE_ACT_* */
    cKF_SkeletonInfo_R_c keyframe;
    s_xyz work[aBEE_JOINT_NUM];
    s_xyz morph[aBEE_JOINT_NUM];
    Mtx mtx[2][aBEE_JOINT_NUM];
    xyz_t size;
    f32 speed;
    f32 start_frame;
    f32 pos_y;
    f32 alpha;
    s16 bobbing_counter;
    s16 add_angle;
    s16 fly_angle[2];
    s16 base_angle;
    f32 catch_delay_frames;      /* 60 at FLY start; net can only catch after it reaches 0 */
    ACTOR* insect_actor;
    f32 disappear_timer;
};
```

`src/actor/ac_bee.c:11-20`: `enum { aBEE_ACT_APPEAR, aBEE_ACT_FLY, aBEE_ACT_CAUGHT, aBEE_ACT_ATTACK_WAIT,
aBEE_ACT_ATTACK, aBEE_ACT_DISAPPEAR, aBEE_ACT_NUM };` Profile part BG.

* Player field `pl->status_for_bee` (`s8` at 0x121F) / `mPlib_Get_status_for_bee()`:
  `mPlayer_STATUS_FOR_BEE_WAIT 0, _ATTACK 1, _ENTER_BUILDING 2` (`include/m_player.h:707-712`).
* FLY (`ac_bee.c:165-214`): swarm chases at speed `2.9 + (180deg - |angle diff|)/30deg`; if status ATTACK and
  within **30 units** -> sting (`mPlib_request_main_stung_bee_type1`, player state 96 STUNG_BEE, then 97
  NOTICE_BEE); if status ENTER_BUILDING (player went indoors) -> DISAPPEAR; if player is in a pitfall ->
  ATTACK_WAIT. After `catch_delay_frames` (60) a **net swing within 40 units catches the swarm** (converted to a
  bee insect, slot 8). Bees emit `NA_SE_B0` positionally while flying (vanilla).
* Axe on a bee tree also spawns bees (`m_player_main_swing_axe.c_inc:114-118`, `bee_counter`).
* Fishing is cancelled when bees appear (`relax_rod.bee_flag`).

**Design**: on bee spawn edge speak immediately "Bees! Run indoors or swing your net", play a loud alarm earcon,
then a positional angry buzz loop at the swarm with a proximity alarm that intensifies under ~60 units; when
`catch_delay_frames` reaches 0 and the swarm is within 40 units, play a "swing now" chime. Announce the
nearest building door direction (shared navigation). Stung -> "You were stung" (villagers comment on swollen face).

### 3.3 Mosquito (ac_ins_ka.c)

Constants (`:19-28`): `aIKA_ATTACK_DIST (40/2 = 20 units)`, `aIKA_ATTACK_TIME 180` frames. SEARCH -> when within
20 units -> ATTACK_WAIT, accumulating `timer`; after 180 frames (3 s) close to the player -> ATTACK ->
`mPlib_request_main_stung_mosquito_type1` (player 107 STUNG_MOSQUITO, 108 NOTICE_MOSQUITO). Moving away > 20
units returns it to SEARCH. Vanilla buzz SFX is positional.
**Design**: "Mosquito on you" warning when it enters ATTACK_WAIT with a countdown tone (180 frames), "swing the
net or move away".

---------------------------------------------------------------------------------------------------------

## 4. Digging: buried items, fossils, gyroids, cracks, shine spot, holes, pitfalls, planting

### 4.1 Data model

* Field items: one `mActor_name_t` (u16) per tile. Read with `mFI_GetUnitFG(wpos)` / `mFI_UtNum2UtFG(ut_x,ut_z)`
  (`include/m_field_info.h`). Whole town (save): `Save_Get(fg[0])` = `mFM_fg_c[FG_BLOCK_Z_NUM*FG_BLOCK_X_NUM]`,
  each `mActor_name_t items[16][16]` (`include/m_field_make.h:179-181`).
* **Buried flag ("deposit") bitmap**: per block 16 `u16` rows, bit `ut_x` set = the item on that tile is
  *buried*. `u16* mFI_GetDepositP(int bx, int bz)` (`src/game/m_field_info.c:2105`), `int mFI_GetBlockDeposit(u16*,
  ut_x, ut_z)` (:2185), `int mFI_UtNum2DepositGet(ut_x, ut_z)` (:2240), `int mFI_Wpos2DepositGet(xyz_t)` (:2260).
  Save copy: `Save_Get(deposit[(bx-1)+(bz-1)*5])`; town-wide iteration example: `mAGrw_SetDebugData`
  (`src/game/m_all_grow.c:96-111`).
* **Every buried item is drawn as the same "crack"** (`bIT_TYPE_CAT_CRACK`, `src/bg_item/bg_item_common.c_inc:2596-2618`)
  - fossils (`ITM_FOSSIL`), gyroids (`HANIWA_START..HANIWA_END`, `IS_ITEM_HANIWA`), bells, anything a player
  buried, and also **buried pitfall seeds** (`BURIED_PITFALL_HOLE00..24` = 0x002A-0x0042, drawn
  `bIT_DRAW_TYPE_CRACK00_G`, `src/bg_item/bg_item_data.c_inc:44-68`). Sighted players cannot tell them apart.
* Other relevant fg ids (`include/m_name_table.h:571-700`): `HOLE00..HOLE24` (0x0011-0x0029, open dug holes,
  `ITEM_IS_HOLE`), `SHINE_SPOT 0x005C` (the glowing "money spot"), `HOLE_SHINE 0x005D` (hole dug at the shine
  spot), `GRASS_A..C` 0x0008-0x000A (weeds), stumps, flowers (`IS_ITEM_FLOWER`), rocks `ROCK_A..E` 0x0063-0x0067,
  money rocks `MONEY_ROCK_A..E` 0x006A-0x006E, `MONEY_FLOWER_SEED 0x006F`.
* Diggable ground: `mCoBG_CheckHole(wpos)`.

### 4.2 What a shovel press will do: `mFI_GetDigStatus`

`include/m_field_info.h:160-169` and `src/game/m_field_info.c:2366-2420`:

```c
enum {
    mFI_DIGSTATUS_MISS,       /* 0 swing in air (not diggable, mCoBG_CheckAirSwing) */
    mFI_DIGSTATUS_CANCEL,     /* 1 default / hole that already has something deposited */
    mFI_DIGSTATUS_FILLIN,     /* 2 open hole -> fill it in */
    mFI_DIGSTATUS_DIG,        /* 3 empty ground -> dig a hole */
    mFI_DIGSTATUS_PUT_ITEM,   /* 4 flower/stump/weed/sapling -> dig it up (becomes item) */
    mFI_DIGSTATUS_GET_ITEM,   /* 5 buried item, buried pitfall, or SHINE_SPOT -> dig it up */
    mFI_DIGSTATUS_NUM
};
```

Order of checks when `mCoBG_CheckHole(wpos)`: hole+deposit -> CANCEL, hole without deposit -> FILLIN, empty ->
DIG (golden shovel: 10% `ITM_MONEY_100`), removable plant/stump -> PUT_ITEM, deposit set and not a hole ->
GET_ITEM, or (no deposit) `BURIED_PITFALL_HOLE*`/`SHINE_SPOT` -> GET_ITEM via `bg_item_fg_sub_dig2take_conv`.
**Side effects**: it writes a static `old_pos` and may call RANDOM for the golden shovel; for a read-only preview,
replicate the logic (fg value + deposit bit + `mCoBG_CheckHole`) instead of calling it.

Which tile the shovel targets: `mPlib_Check_scoop_after` (`src/game/m_player_lib.c:2931`ff) picks the adjacent
unit (of 8) best matching the facing; rocks/trees/stumps produce REFLECT_SCOOP, height differences > 63 units
produce REFLECT or AIR. The player also caches `pl->item_in_front` / `pl->forward_ut_pos`
(PLAYER_ACTOR 0x1394/0x1398) - useful for "what's in front of me".

### 4.3 Player dig states and data

| idx | state | data (`pl->main_data.*`, `include/m_player.h:1657-1693`) |
|---|---|---|
| 58 | DIG_SCOOP | `dig_scoop.target_pos`, `dig_scoop.item` |
| 59 | FILL_SCOOP | `fill_scoop.target_pos` |
| 60 | REFLECT_SCOOP | hit rock/tree/stump (`reflect_actor_p`, can hit snowman/ball) |
| 61 | AIR_SCOOP | swung at nothing |
| 62 | GET_SCOOP | `get_scoop.item` (what was dug up), `success_flag` (FALSE = pockets full, dropped on ground) |
| 63 | PUTAWAY_SCOOP | |
| 64 | PUTIN_SCOOP | burying an item from the inventory into a hole |
| 92-95 | READY/FALL/STRUGGLE/CLIMBUP_PITFALL | section 9 |

`Player_actor_setup_main_Get_scoop` (`src/game/m_player_main_get_scoop.c_inc:15-56`) puts the item in the
pocket (`mPlib_Get_space_putin_item_forTICKET`) or drops it.

### 4.4 Burying / planting rules

`bIT_common_bury_after` (`src/bg_item/bg_item_common.c_inc:588-660`): fruit (apple/cherry/pear/peach/orange/
coconut) -> fruit-tree sapling; bells into `HOLE_SHINE` -> money tree sapling with probability
`50 + money_power*0.5` % (`bIT_common_moneytree_check` :563-572) - else just buried; flower bags -> flowers;
`ITM_SAPLING`/`ITM_CEDAR_SAPLING` -> saplings; `ITM_PITFALL` -> `BURIED_PITFALL_HOLE_START + hole_no`;
**shovel into `HOLE_SHINE` -> golden tree sapling**; anything else is buried (deposit bit set).
`enum { bIT_BURY_ACTION_BURY, bIT_BURY_ACTION_PLANT, bIT_BURY_ACTION_PITFALL }` (:580-586, file-local).

### 4.5 Recommended design (digging)

* **Tile viewer / scanner**: name "crack (something buried)" for deposit tiles and buried pitfalls (same as what a
  sighted player sees); "hole", "glowing spot", "weed", flower names, stump, rock. A distinct short earcon for
  cracks in the radar (cracks are the main digging target).
* **Shovel preview** (on demand or on facing change when holding a shovel): speak/earcon what A will do:
  "dig", "dig up crack", "fill hole", "dig up flower", "hits rock", "nothing to dig".
* Results: GET_SCOOP edge -> "Dug up <item>" (+ "pockets full, it's on the ground" when `!success_flag`).
  FILL_SCOOP -> "Filled hole". PUTIN_SCOOP -> "Buried <item>" / "Planted ...".
* Acre summary key: count cracks / holes / weeds / shine spot in the current acre from fg + deposit.
* Spoiler option (16.3): distinguish fossil / gyroid / pitfall cracks.

---------------------------------------------------------------------------------------------------------

## 5. Trees: shaking, fruit/furniture/bells, axes, stumps

### 5.1 What drops (verbatim table, `src/bg_item/bg_item_common.c_inc:1015-1080`)

```c
typedef struct fruit_drop_s {
    mActor_name_t src_tree_item;
    mActor_name_t dropped_item;
    mActor_name_t dst_tree_item;
    s16 drop_count;
} bIT_fruit_drop_c;

static bIT_fruit_drop_c fg_ytable[] = {
    { TREE_APPLE_FRUIT, ITM_FOOD_APPLE, TREE_APPLE_NOFRUIT_0, 3 },
    { TREE_ORANGE_FRUIT, ITM_FOOD_ORANGE, TREE_ORANGE_NOFRUIT_0, 3 },
    { TREE_PEACH_FRUIT, ITM_FOOD_PEACH, TREE_PEACH_NOFRUIT_0, 3 },
    { TREE_PEAR_FRUIT, ITM_FOOD_PEAR, TREE_PEAR_NOFRUIT_0, 3 },
    { TREE_CHERRY_FRUIT, ITM_FOOD_CHERRY, TREE_CHERRY_NOFRUIT_0, 3 },
    { TREE_1000BELLS, ITM_MONEY_1000, TREE, 3 },
    { TREE_10000BELLS, ITM_MONEY_10000, TREE, 3 },
    { TREE_30000BELLS, ITM_MONEY_30000, TREE, 3 },
    { TREE_100BELLS, ITM_MONEY_100, TREE, 3 },
    { TREE_FTR, FTR_START(FTR_NOG_FAN01), TREE, 1 },        /* random furniture */
    { TREE_BEES, HONEYCOMB, TREE, 1 },                       /* + bee swarm */
    { TREE_PRESENT, ITM_PRESENT, TREE, 1 },
    { TREE_BELLS, ITM_MONEY_100, TREE, 1 },
    { TREE_PALM_FRUIT, ITM_FOOD_COCONUT, TREE_PALM_NOFRUIT_0, 2 },
    { CEDAR_TREE_BELLS, ITM_MONEY_100, CEDAR_TREE, 1 },
    { CEDAR_TREE_FTR, FTR_START(FTR_NOG_FAN01), CEDAR_TREE, 1 },
    { CEDAR_TREE_BEES, HONEYCOMB, CEDAR_TREE, 1 },
    { GOLD_TREE_BELLS, ITM_MONEY_100, GOLD_TREE, 1 },
    { GOLD_TREE_FTR, FTR_START(FTR_NOG_FAN01), GOLD_TREE, 1 },
    { GOLD_TREE_BEES, HONEYCOMB, GOLD_TREE, 1 },
    { GOLD_TREE_SHOVEL, ITM_GOLDEN_SHOVEL, GOLD_TREE, 1 },
};
```

Shaking a plain `TREE/CEDAR_TREE/GOLD_TREE` sends `aINS_PL_ACT_SHAKE_TREE` (bagworms/spiders fall, tree bugs
flee). Fruit trees regrow to `*_FRUIT`. Dropped items land on free tiles around the tree; poll fg changes around
the tree after SHAKE_TREE ends to announce "3 apples fell" (or hook `drop_fruit` :1015).

### 5.2 Axe

* `IS_ITEM_HITTABLE_TREE` / `IS_ITEM_SHAKEABLE_TREE` (`m_name_table.h:517-518`). Hits to fell
  (`tree_cut_tbl`, `bg_item_common.c_inc:2144-2250`; runtime counter `BIT_actor_tree_cutcount_check` :1081): saplings stage S0 = 1 hit, S1 = 2, S2/full = 3; counter kept in
  `bg_item_common_p->block_info_table` (visible blocks only). Felled -> `*_STUMP00x` fg.
  (`m_player_main_swing_axe.c_inc:107-165`).
* Axe wear: `ITM_AXE`, `ITM_AXE_USE_1..7`, `Common_Get(axe_damage)`, breaks with `Player_actor_sound_axe_broken*`
  (:199-215), player state 40 BROKEN_AXE.
* Player states 37 SWING_AXE (`main_data.swing_axe`: `axe_common.target_pos`, `axe_common.item`,
  `tree_ut_x/z`, `bee_flag`), 38 AIR_AXE, 39 REFLECT_AXE (rock: also triggers money rock and pill bug).

**Design**: on SWING_AXE hit announce "chop 1 of 3" (derive from tree stage), "tree felled, stump" when fg
becomes a stump; axe durability on request; warn "this is a fruit tree" before the first chop (sighted players
see fruit).

---------------------------------------------------------------------------------------------------------

## 6. Money rock

* One rock per day is turned into a money rock (`MONEY_ROCK_A..E` instead of `ROCK_A..E`,
  `src/game/m_all_grow_ovl.c:88-145`); it looks identical (spoiler, 16.3).
* Hitting it with shovel (REFLECT_SCOOP) or axe (REFLECT_AXE) calls `Player_actor_Search_STONE_TC`
  (`src/game/m_player_common.c_inc:4347-4357`) -> `bIT_actor_ten_coin_entryR`
  (`src/bg_item/bg_item_common.c_inc:151-262`):
  * first hit: the rock fg becomes `MONEY_FLOWER_SEED`, a session starts with
    `left_frames = 386 + 0.6 * min(money_power,100)` frames (**~6.4-7.4 s**) - money-luck destiny subtracts 100
    power (bug noted in source);
  * each hit drops a bag into a free tile around the rock (`mFI_search_unit_around_high`); **no free tile = no
    money** for that hit;
  * `hit_count` 0-2 -> `ITM_MONEY_100`, 3-5 -> `ITM_MONEY_1000`, 6+ -> `ITM_MONEY_10000` (money luck: 1000 /
    10000 / 30000); SFX 0x426 / 0x447;
  * when `left_frames` reaches 0 the rock reverts.
* Struct (`include/bg_item.h:197-214`):

```c
typedef struct ten_coin_s {
    u8 _00[0x30];
    xyz_t position;          /* rock tile center */
    f32 scale;
    s16 angle;
    mActor_name_t fg_item;
    u16 _44;
    s16 _46;
    s16 _48;
    s16 _4A;
    s16 _4C;                 /* 0 idle, 1 shaking, 2 active */
    s16 _4E;
    s16 _50;
    s16 left_frames;         /* remaining session frames */
    s16 total_frames;
    s16 hit_count;
} bg_item_ten_coin_c;
/* access: Common_Get(clip).bg_item_clip->bg_item_common_p->ten_coin[0..bIT_TEN_COIN_NUM(5)-1] */
```

**Design**: on first hit speak "Money rock! Keep hitting!", play a metronome tick whose rate speeds up as
`left_frames` runs out, a coin chime per bag (pitch rising with `hit_count`), and a pre-warning "clear space
around the rock" if fewer than ~8 free adjacent tiles. End: "Money rock finished: N bells".

---------------------------------------------------------------------------------------------------------

## 7. Balloon presents (fuusen) - no slingshot in this version

* **There is no slingshot item in the GameCube version** (no `slingshot`/`pachinko` symbol anywhere; tools are
  net, axe, shovel, rod, umbrellas, fan, balloons, pinwheel). Presents are obtained by waiting for the balloon to
  snag on a tree and **shaking that tree**.
* Spawner (`src/game/m_fuusen.c`): every 5 minutes at `min % 5 == 3` (outdoors in town), chance
  `Common_Get(balloon_spawn_percent)` grows with town rating/goods power. `Common_Get(balloon_state)`:
  `Balloon_STATE_DEAD, _CHK_SPAWN, _SPAWNED, _LOOK_UP, _PENDING_SPAWN` (`include/m_fuusen.h:12-18`).
* Actor (`include/ac_fuusen.h`, profile `mAc_PROFILE_FUUSEN`, part **CONTROL**):

```c
#define aFSN_ESCAPE_TIMER 1554
enum { aFSN_ACTION_BIRTH, aFSN_ACTION_MOVING, aFSN_ACTION_WOOD_STOP, aFSN_ACTION_ESCAPE, aFSN_ACTION_NUM };
struct fuusen_actor_s {
  ACTOR actor_class;
  int action;
  mActor_proc action_proc;
  char* segment_p;
  int type_idx;
  f32 escape_timer;
  f32 timer;
  int count;
  int look_up_flag;
  int wind_idx;
  s16 fuwafuwa_cycle;
  f32 wind_power;
  f32 y_offset;
  u8 wind_change_flag;
  cKF_SkeletonInfo_R_c keyframe;
  s_xyz work[5];
  s_xyz morph[5];
  int _254;
  Mtx mtx[2][3];
};
```

* Behaviour (`src/actor/ac_fuusen.c`):
  * spawns at a map edge chosen from the wind direction (`aFSN_birth_init` :334-412), drifts with the wind at
    `1 + wind_power*0.5` units/frame (:109-110), ~100 units above ground;
  * **only while it is on the player's screen** (projected x in [-40,360], y in [-40,280], :120-124) it
    checks trees: if within ~15 units (22 for cedar) of a **fruitless full tree** (`TREE`, `*_NOFRUIT_*`,
    `CEDAR_TREE`, `GOLD_TREE`) -> WOOD_STOP; it also steers toward such a tree found 80 units ahead within
    +/-13.7 deg (:199-246);
  * WOOD_STOP (:250-308): stuck for `18000` frames (5 min) then escapes; `mPlib_Check_tree_shaken_big` on that
    tree -> ESCAPE with `count==0` -> drops `ITM_PRESENT` at the tree (`aFSN_escape` :310-332); a small shake
    only wiggles it;
  * timeout/edge escape (no present).
* So a blind player must keep the balloon on screen (stay near it) and wait for it to snag.

**Design**: when a fuusen exists announce "A balloon present is floating by, <dir>"; positional "balloon" loop
(soft wind chime) at its XZ position; when it enters WOOD_STOP speak "The balloon is stuck in a tree at <dir>,
shake that tree" and convert the beacon to a stationary one on the tree; announce remaining time on request
(`escape_timer - 1554`). "Present fell" when ESCAPE with `count==0`.

---------------------------------------------------------------------------------------------------------

## 8. Snowmen (winter, `mEv_EVENT_SNOWMAN_SEASON`)

* Two snowball actors per town, `mAc_PROFILE_SNOWMAN` (part BG), `npc_id == ETC_SNOWMAN_BALL_A` (part 0) or B;
  their rolled distance persists in event common area (`ac_snowman.c:106-147`).
* Struct (`include/ac_snowman.h`):

```c
#define aSMAN_MOVE_DIST_MAX (6400.0f)
#define aSMAN_FLAG_HEAD_JUMP (1 << 0)
#define aSMAN_FLAG_ON_GROUND (1 << 1)   /* fell >= 55 units -> breaks */
#define aSMAN_FLAG_MOVED (1 << 2)
#define aSMAN_FLAG_IN_HOLE (1 << 3)
#define aSMAN_FLAG_4 (1 << 4) // unused?
#define aSMAN_FLAG_COMBINED (1 << 5)
#define aSMAN_FLAG_NO_SPEAK (1 << 6)
#define aSMAN_FLAG_DELETE (1 << 7)
typedef struct snowman_actor_s {
    /* 0x000 */ ACTOR actor_class;
    /* 0x174 */ ClObjPipe_c col_pipe;
    /* 0x190 */ aSMAN_PROC process;
    /* 0x194 */ ACTOR* col_actor;
    /* 0x198 */ xyz_t combine_dist;
    /* 0x1A4 */ xyz_t rev_pos;
    /* 0x1B0 */ xyz_t fg_pos;
    /* 0x1BC */ f32 y_ofs;
    /* 0x1C0 */ f32 fall_height;
    /* 0x1C4 */ f32 base_speed;
    /* 0x1C8 */ f32 accel;
    /* 0x1CC */ f32 roll_speed;
    /* 0x1D0 */ f32 normalized_scale; /* normalized ball scale, [0, 1.0f] = move_dist / 6400 */
    /* 0x1D4 */ f32 body_scale;
    /* 0x1D8 */ f32 move_dist; /* [0, 6400.0f] */
    /* 0x1DC */ f32 impact_speed;
    /* 0x1E0 */ int result;            /* mSN_RESULT_* after combining */
    /* 0x1E4 */ int msg_no;
    /* 0x1E8 */ int snowman_part;
    /* 0x1EC */ s_xyz head_vec;
    /* 0x1F2 */ s_xyz ground_angle;
    /* 0x1F8 */ s16 flags;
    /* 0x1FA */ s16 timer;
    f32 timer_accum;
    f32 ground_effect_accum;
    f32 water_effect_accum;
    u32 water_effect_frame;
    s16 ground_effect_flip;
} SNOWMAN_ACTOR;
```

* Ball radius = `normalized_scale*20 + 10` units (`aSMAN_calc_scale` :827-853).
* Push: walk into a ball with `normalized_scale > 0.2`, within radius+15, moving within 55 deg of the ball
  direction for ~16 ticks -> player state 102 PUSH_SNOWBALL (`aSMAN_Player_push_Request` :872-915); across an
  acre edge 104 WADE_SNOWBALL.
* Combine: two balls of different parts, both > 0.2, collide while one is pushed -> the **pushed ball becomes
  the head** (`ac_snowman.c:685-702`); score (`aSMAN_decide_scale_result` :1217-1233):
  `ratio = head_scale / body_scale; |ratio - 0.85| <= 0.05 PERFECT, <= 0.15 GOOD, <= 0.25 OK, else BAD`
  (`enum { mSN_RESULT_PERFECT, mSN_RESULT_GOOD, mSN_RESULT_OK, mSN_RESULT_BAD }`, `include/m_snowman.h:14-21`).
  PERFECT mails a present.
* Breaks: falling >= 55 units (cliff) (`:1189-1196`, `:549-556`); rolling into water makes it swim; into a hole
  sets IN_HOLE.

**Design**: snowball beacons (two distinct timbres for ball A/B), speak size as "% grown" and diameter in tiles;
while pushing, continuous pitch for size; when both exist speak the head/body ratio and target ("make the head
about 85% of the body; currently 70%: roll the head a little more"); warn "cliff ahead" when pushing toward a
height drop; result announcement after combining.

---------------------------------------------------------------------------------------------------------

## 9. Pitfalls (falling in) and holes

* Walking onto a `BURIED_PITFALL_HOLE*` tile -> 92 READY_PITFALL -> 93 FALL_PITFALL -> 94 STRUGGLE_PITFALL ->
  95 CLIMBUP_PITFALL (`mPlib_check_player_actor_main_index_Pitfall`, `m_player_lib.c:3680`). Player fields
  `pitfall_pos`, `pitfall_flag` (0x11E4/0x11F0).
* Struggle (`src/game/m_player_main_struggle_pitfall.c_inc:36-80`): escape when
  `main_data.struggle_pitfall.button_presses >= 20`; each A press adds 1
  (`Player_actor_CheckController_forStruggle_pitfall`, `m_player_controller.c_inc:137`) plus stick wiggling adds
  `|d stick magnitude|*0.5 + |d angle|*0.00002`.
* NPCs also fall into pitfalls (`ac_npc_act_pitfall.c_inc`).

**Design**: "You fell in a pitfall! Mash A" + a rising tone mapped to `button_presses/20`; "Climbed out".
Optional: keyboard alternative "hold to auto-mash" (input layer).

---------------------------------------------------------------------------------------------------------

## 10. Weeds, flowers, watering, planting

* **No watering can exists** in this version (no item; `mPlayer_ITEM_KIND_*` has no watering can,
  `include/m_player.h:478-566`). Flowers do not need water.
* Weeds `GRASS_A..C` (fg 0x0008-0x000A, `IS_ITEM_GRASS`): pull with A facing them -> state 98 REMOVE_GRASS
  (`main_data.remove_grass.grass_pos`). Weeds hurt town rating; also cleared by digging (PUT_ITEM).
* Flowers `FLOWER_PANSIES0..FLOWER_TULIP2` (white/purple/yellow pansy, yellow/purple/blue cosmos, red/white/yellow
  tulip; `m_name_table.h:791-799`); planted from flower bags via the bury flow (4.4).
* Saplings/fruit planting: 4.4; growth stages S0/S1/S2/full readable from fg ids (`m_name_table.h:712-832`).
**Design**: scanner categories "weed", "flower <colour> <kind>", "sapling (stage)"; acre weed count on request.

---------------------------------------------------------------------------------------------------------

## 11. Beach and island

* Shells: `ITM_SHELL0..7` (`ITM_ETC_START + 20..27`) placed on beach tiles (`mFI_SET_SHELL_NUM 20`,
  `mFI_MAX_SHELLS_PER_BLOCK 4`, `include/m_field_info.h:48-49`, `mFI_SetFirstSetShell`). Normal fg pickups.
* Coconuts: `TREE_PALM_FRUIT` drops 2 `ITM_FOOD_COCONUT` when shaken; burying a coconut plants a palm.
* Island: reachable on PC - Kapp'n's GBA requirement is bypassed under `#ifdef TARGET_PC`
  (`src/actor/npc/ac_npc_sendo_move.c_inc:542-551`). Detect with `mFI_CheckInIsland()` /
  `mFI_CheckInJustIslandOutdoor()`; island fish range `aSOG_RANGE_PROC_ISLAND`; sunburn timers
  (`mPlayer_SUNBURN_TIME_ISLAND`, 5 min); island villager cottage (`ITEM_IS_ISLAND_NPC_HOUSE`).
  The boat ride is a demo (player states 112-117 DEMO_GETON/GETOFF_BOAT).
**Design**: announce boat departure/arrival; scanner works unchanged; sunburn warning optional.

---------------------------------------------------------------------------------------------------------

## 12. Events and mini-events

### 12.1 Checking events

`include/m_event.h`: `int mEv_check_status(int event, s16 status)` with `mEv_STATUS_ACTIVE (1<<0)`, ...,
`mEv_STATUS_EXIST (1<<7)` (:415-422); `int mEv_check_schedule(int event)`; `int mEv_get_event_place(int event, int*
bx, int* bz)` (:674); event ids `mEv_EVENT_*` (:251-383). Example used by the game:
`mEv_check_status(mEv_EVENT_FISHING_TOURNEY_1, mEv_STATUS_ACTIVE)` (`src/actor/ac_set_ovl_gyoei.c:1895`).
**There is no Bug-Off in the GameCube version** (no insect contest event; only villager "catch me a bug" quests,
`mQst_CONTEST_KIND_INSECT`, `include/m_quest.h:64-70`).

### 12.2 Fishing tourney (`mEv_EVENT_FISHING_TOURNEY_1` June, `_2` November)

Chip (`ac_ev_angler`) records the biggest fish; data
`typedef struct fish_event_data_s { int size; PersonalID_c pID; s16 pos[2]; u8 talk_flag; u8 flag; } aEANG_event_data_c;`
(`include/ac_ev_angler.h:13-19`) via `mEv_get_save_area(event, 0)`; fish spawn uses
`aSOG_RANGE_PROC_FISHING_EVENT`. Everything else is dialogue.
**Design**: on entering town on tourney day: "Fishing tourney today. Chip is at <acre>" (event place); after a
catch, remind "talk to Chip to weigh it"; current record on request.

### 12.3 Sports fair: tug-of-war, foot race, ball toss (spectator events)

* Foot race (`mEv_EVENT_SPORTS_FAIR_FOOT_RACE`, `ac_tokyoso_control.c`, part CONTROL): NPC-only. Event struct
  `aEv_tokyoso_c { u8 _00; u8 _01; u16 flags; s16 yasiro_pos[3]; s16 pos_0A[2][2]; s16 angle[2];
  s16 next_angle[2]; u8 lap[2]; u8 goal[2]; }`, `aTKC_LAP_NUM 4`, `aTKC_GOAL_NONE/WON/LOSE`, flags
  `aTKC_FLAG_RACE_ACTIVE (1<<10)` (`include/ac_tokyoso_control.h`). Announce laps and winner.
* Tug-of-war (`ac_tunahiki_control.c`): `aEv_tunahiki_c { f32 rope; f32 rope_base; f32 speed; f32 next_speed;
  s16 npc_state; u16 flag; s16 _14; u16 counter; }` (`include/ac_tunahiki_control.h`). NPC-only; optional rope
  position sonification.
* Ball toss (`ac_kago`, `ac_tama` = baskets and balls, part ITEM): decorative/NPC (`tamaire_npc0/1`). No player
  mechanic.
* All are optional "commentary" features; dialogue is handled by the text reader.

### 12.4 Aerobics / radio exercise (player CAN participate)

* Morning aerobics (`mEv_EVENT_MORNING_AEROBICS`, summer) and `SPORTS_FAIR_AEROBICS`, also indoors with a radio
  playing the exercise tape. Allowed when `Player_actor_Check_AbleRadioExercise` (same block as the radio, empty
  hands; `src/game/m_player_common.c_inc:8221-8233`).
* Input is the **C-stick** (sub stick > 0.6): direction codes (`Player_actor_CheckController_forRadio_exercise`,
  `src/game/m_player_controller.c_inc:181-223`): 0 neutral; angle sectors of 45 deg map
  `~0 deg -> 6, 45 -> 7, 90 -> 1, 135 -> 4, 180 -> 3, -45 -> 8, -90 -> 2, -135 -> 5` (verify which physical
  direction `JW_JUTGamepad_getSubStickAngle()` 0 corresponds to on PC). Codes go into an 8-entry ring buffer
  (`pl->radio_exercise_command_ring_buffer`) and are matched against 18 gesture sequences
  (`m_player_common.c_inc:8289-8306`), e.g. type1 `{6,0,3}` = flick one way, neutral, opposite way;
  type7 = full rotation `{6,8,2,5,3,4,1,7}`. Match -> state 111 RADIO_EXERCISE with
  `main_data.radio_exercise.cmd` (0-17).
* Purely cosmetic (no score). **Design**: announce "Aerobics: flick the right stick" and offer keyboard keys that
  emit the gesture sequences; speak the move performed.

### 12.5 Wisp (ghost) and his spirits (`mEv_EVENT_GHOST`)

* Wisp NPC `ac_ev_ghost.c`; spirits are insects of type `aINS_INSECT_TYPE_SPIRIT` (40, program HITODAMA) caught
  with the net -> `ITM_SPIRIT0..4`.
* Spirit blocks: `mEv_gst_common_c* g = (mEv_gst_common_c*)mEv_get_common_area(mEv_EVENT_GHOST, 55);`
  `g->hitodama_block_data.block_x[5] / block_z[5]` (`0xFF` = free), `mEv_GHOST_HITODAMA_NUM 5`
  (`include/m_event.h:424-439`; used by `ac_insect_clip.c_inc:29-62`).
**Design**: "Wisp's spirits are in acres X, Y..." and the bug radar labels them "spirit"; count collected from
inventory.

### 12.6 Other seasonal things worth an announcement

Snowman season (section 8), Kamakura, fireworks, meteor shower, harvest moon (tukimi), koinobori, Halloween
(Jack), groundhog, cherry blossom petals, Toy Day; list in `include/m_event.h:251-383`. They are dialogue/visual;
a "today's events" key using `mEv_check_status(..., mEv_STATUS_ACTIVE)` covers them.

---------------------------------------------------------------------------------------------------------

## 13. Soccer ball (villager "get my ball" quest, `mQst_CONTEST_KIND_SOCCER`)

`BALL_ACTOR` (`include/ac_ball.h`, profile `mAc_PROFILE_BALL`, part BG): kicked by walking into it; flags
`aBALL_STATE_DEAD/IN_HOLE/PLAYER_HIT_SCOOP/PLAYER_HIT_AXE`, `ball_speed`, `world.position`. It also scares fish
(`ballcheck`) and insects (60 units). **Design**: ball beacon; "ball rolled into water/hole".

---------------------------------------------------------------------------------------------------------

## 14. NES (Famicom) games

* Entered from an NES furniture item; scene exec becomes `famicom_emu_main` (`src/famicom_emu.c:84`), init sets
  `g_pc_nes_active = 1` (`:142`, global defined `pc/src/pc_pause_menu.c:20`), cleared on cleanup (`:214`).
* ROM: `Common_Get(current_famicom_rom)`; names table `"cluclu", "usa_balloon", "donkey", "usa_jr_math",
  "pinball", "tennis", "usa_golf", NULL, "usa_baseball", NULL, "usa_donkey3", "donkeyjr", "soccer", "exbike",
  NULL, "usa_icecl", "mario", "smario"` (`:219-222`, index `rom_id-1`; prefer the furniture item name).
* **Exit combo: L + R + Z, or L + R + X + Y** (`:99`). Failure to load sets
  `my_room_message_control_flags` and returns (player state 106 FAIL_EMU).
* The emulated games themselves are not made accessible. **Design**: on entry speak "Playing <game>. NES games
  are not screen-reader accessible. Press L+R+Z (keyboard: <mapped keys>) to quit"; on return "Back in your room".

---------------------------------------------------------------------------------------------------------

## 15. Consolidated polling checklist (per frame, play scene only)

| Source | Fields | Events derived |
|---|---|---|
| `PLAYER_ACTOR* pl` | `now_main_index` (and previous), `main_data.*` per state, `fishing_rod_actor_p`, `item_net_catch_label`, `status_for_bee`, `item_in_front`, `forward_ut_pos`, `pitfall_flag` | every "player did X" announcement; state edges table in sections 1.5, 2.5, 4.3, 5.2, 9 |
| `UKI_ACTOR* uki` | `proc, status, gyo_command, gyo_status, touched_flag, touch_timer, gyo_type, child_actor, frame_timer, cast_timer, world.position` | cast/land/approach/nibble/bite/hook/miss/catch |
| `GYOEI_ACTOR` (CONTROL) `ctrl[0..1]` | `exist, gyo_type (hidden!), size_type, action, gyo_flags, work0, world.position, world.angle.y, block_x/z` | shadow radar, "fish interested", bite window |
| `aINS_CTRL_ACTOR` (CONTROL) `insect_actor[0..8]` | `exist_flag, type, action, patience, insect_flags.bit_1, world.position, player_distance_*, ut_x/z` | bug radar, nervousness, fled, catchable |
| actor list BG | `mAc_PROFILE_BEE, _SNOWMAN, _BALL, _GYO_KAGE, _ANT` | bees, snowballs, ball, fish fled, ants |
| actor list CONTROL | `mAc_PROFILE_FUUSEN` | balloon present |
| `Common_Get(clip).bg_item_clip->bg_item_common_p->ten_coin[]` | `_4C, left_frames, hit_count, position` | money rock session |
| fg + deposit around player | `mFI_GetUnitFG`, `mFI_UtNum2DepositGet` | cracks, holes, weeds, shine spot, tree changes, drops |
| events | `mEv_check_status(...)`, `mEv_get_event_place` | daily announcements |
| scene | `gamePT->exec`, `g_pc_nes_active` | NES entry/exit |

All file-local enums needed by the access layer (copy them into `pc_access_*.c` with a comment pointing at the
source line): `aUKI_PROC_*` (ac_uki.c:13), `aGTT_ACTION_*` (ac_gyo_test.c:7), `aGKK_ACTION_*`
(ac_gyo_kaseki.c:7), insect program action enums (2.3), `aBEE_ACT_*` (ac_bee.c:11), `bIT_BURY_ACTION_*`
(bg_item_common.c_inc:580).

## 16. Hook points and configuration summary

### 16.1 Required hook (one line)

`src/game/m_play.c:893`, after `Game_play_move(game);` -> `pc_access_play_update(play)`.
(Alternatively the PC main loop can call it after `game->exec` returns, if `gamePT->exec == play_main`.)

### 16.2 Optional precise hooks

Fishing (1.10). Tree drops: start of `drop_fruit` `src/bg_item/bg_item_common.c_inc:1015` (know item + count).
Money drop: `bg_item_common.c_inc:228-261` (bag value). Dug-up item: `Player_actor_setup_main_Get_scoop`
`src/game/m_player_main_get_scoop.c_inc:15`. Bee spawn: `bg_item_common.c_inc:1118-1126`. All are also derivable
by polling; prefer polling.

### 16.3 Spoiler levels (recommended config)

Several things are invisible even to sighted players and revealing them changes difficulty:
hidden tree contents (bees/furniture/bells/present fg ids), the daily money rock, buried pitfall vs item crack,
fish species before catching (`ctrl.gyo_type`), fossil vs gyroid crack. Recommend a setting:
`Vanilla` (only what a sighted player can perceive: size of shadow, "crack", "rock", "tree") as default, and
`Assisted` (reveal) as opt-in. Separately expose difficulty assists (fishing window multiplier, auto-hook,
early-press guard, auto-mash pitfall, slow-walk modifier), each default off, mirroring Stardew Access's
`MaximumFishingDifficulty` style options.

### 16.4 Earcon budget (suggested distinct sounds)

bite (loudest, highest priority, pre-empts all), nibble, fish interested, bobber position, shadow (pitch by size),
cast-ok/cast-blocked/good-spot/too-close, insect category pings + nervousness ticker, net-in-range lock, bees
alarm + buzz loop, mosquito warning, money-rock metronome + coin, balloon chime, snowball A/B, crack ping,
pitfall mash progress, generic success/fail. Mix positionally (stereo pan by relative angle to the camera/player
facing, volume by distance), same approach as Stardew Access Radar (`RadarStereoSound`).
