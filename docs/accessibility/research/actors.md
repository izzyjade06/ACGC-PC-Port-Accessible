# Actor System Research: Animal Crossing GC PC Port (for the screen-reader layer)

Repo: `C:/Users/<user>/ACGC-PC-Port`. All paths below are relative to the repo root.
Line numbers are from the tree as it was when this report was written.

The verbatim long enum (`enum actor_profile_table`) is in **Appendix A** at the end of the file.
The numeric profile table (id, part, default npc_id, profile symbol, file:line) is in **Section 3.4**.

---

## 0. TL;DR: what to use

| Need | API / data (file:line) |
|---|---|
| Are we in gameplay? | `gamePT` (`include/game.h:79`) and `gamePT->exec == play_main` (`src/game/m_play.c:466` sets it; `play_main` is declared in `include/m_play.h`) |
| Play struct | `GAME_PLAY* play = (GAME_PLAY*)gamePT;` (`include/m_play.h:78`) |
| All live actors | `play->actor_info.list[part].actor`, then follow `->next_actor` (`include/m_actor.h:1159-1167`) |
| Player actor | `GET_PLAYER_ACTOR(play)` = `get_player_actor_withoutCheck` (`include/m_player_lib.h:193`, `src/game/m_player_lib.c:1300`): returns `play->actor_info.list[ACTOR_PART_PLAYER].actor` |
| Find an actor by profile | `Actor_info_name_search(&play->actor_info, mAc_PROFILE_xxx, ACTOR_PART_xxx)` (`src/game/m_actor.c:908`) |
| Find an actor by npc_id / FG name | `Actor_info_fgName_search(&play->actor_info, npc_id, part)` (`src/game/m_actor.c:930`) |
| Distance or angle to the player (free) | `actor->player_distance_xz`, `actor->player_distance_y`, `actor->player_angle_y`. These are recomputed every frame in `Actor_info_call_actor` (`src/game/m_actor.c:490-496`) |
| NPC display name | `mNpc_GetNpcWorldName(u8* dst8, ACTOR* actor)` (`src/game/m_npc.c:3921`): villagers, special NPCs, event and mask NPCs, Wisp |
| Name from an id only | `mNpc_GetActorWorldName(u8* dst8, mActor_name_t npc_id)` (`src/game/m_npc.c:3897`) |
| Villager name from save | `mNpc_GetNpcWorldNameAnm(u8* dst8, AnmPersonalID_c*)` (`src/game/m_npc.c:3850`) |
| Personality | `mNpc_GetNpcLooks(ACTOR*)` (`src/game/m_npc.c:4045`) or `animal->id.looks`; enum `mNpc_LOOKS_*` (`include/m_npc_personal_id.h`) |
| Species | No game API. Use the `npc_draw_data_tbl` skeleton per villager index (Section 5.6 has the table) |
| Is someone talking to the player? | `mDemo_Get_talk_actor()` (`src/game/m_demo.c:36`), `mDemo_IS_ACTOR_TALKING(actor)` (`include/m_demo.h:211`), and on an NPC `((NPC_ACTOR*)a)->condition_info.talk_condition != aNPC_TALK_TYPE_NONE` |
| Villager house | `Save_Get(animals[i]).home_info` (`include/m_npc.h:142`) or `Common_Get(npclist[i]).house_position` (`include/m_npc.h:268`) |
| Bugs | Not in the actor lists. They are 9 embedded slots in the `mAc_PROFILE_INSECT` CONTROL actor: `((aINS_CTRL_ACTOR*)ctrl)->insect_actor[0..8]` with `exist_flag` (`include/ac_insect_h.h:175-238`). Ants are real BG actors (`mAc_PROFILE_ANT`). Bee swarms are real BG actors (`mAc_PROFILE_BEE`). |
| Fish shadows | Not in the actor lists. They are 2 embedded slots in the `mAc_PROFILE_GYOEI` CONTROL actor: `((GYOEI_ACTOR*)ctrl)->ctrl[0..1]` with `exist` (`include/ac_gyoei.h:113-161`) |
| Bobber, nibble, bite | `mAc_PROFILE_UKI` BG actor (`include/ac_uki.h:29`). Nibble and bite fire in `aUKI_touch_vib_proc` and `aUKI_bite_vib_proc` (`src/actor/ac_uki_move.c_inc:191,214`) |
| Buildings | ITEM-part actors whose `npc_id` is a `NAME_TYPE_STRUCT` id (0x5xxx). The data is a `STRUCTURE_ACTOR` (`include/ac_structure.h:198`) |
| Per-frame hook point | `src/game/m_play.c:893-897`, between `Game_play_move(game);` and `Game_play_draw(play);` inside `play_main`. All actors have moved; nothing has been drawn yet. |

Existing accessibility API that is already in the tree (do not duplicate it): `pc/include/pc_access.h`.
It provides `pc_access_speak(utf8, interrupt)`, `pc_access_speakf`, `pc_access_cue(PC_ACCESS_CUE_BITE / _NIBBLE / _ALERT / ...)`, and `pc_access_beacon(dx, dz, base_freq, wave)`.

---

## 1. Reaching game state from the PC layer

### 1.1 `gamePT` and the play struct

```c
/* include/game.h:16 */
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
extern GAME* gamePT;             /* include/game.h:79 */
```

`gamePT` points at whichever scene class is running. Title, player select and other scenes are not `GAME_PLAY`, so guard every access:

```c
#include "m_play.h"     /* declares play_main(GAME*) */
static GAME_PLAY* acc_play(void) {
    if (gamePT == NULL || gamePT->exec != play_main) return NULL;
    return (GAME_PLAY*)gamePT;
}
```

```c
/* include/m_play.h:77  -- sizeof == 0x2600, partially decompiled */
struct game_play_s {
    /* 0x0000 */ GAME game;
    /* 0x00E0 */ s16 scene_id;
    /* 0x00E4 */ mFI_block_tbl_c block_table;       /* .block_x / .block_z = acre the player is in */
    /* 0x00F4 */ mFI_block_tbl_c last_block_table;
    /* 0x0104 */ u8 _0104[0x010C - 0x0104];
    /* 0x010C */ Scene_Word_u* current_scene_data;
    /* 0x0110 */ Object_Exchange_c object_exchange;
    /* 0x1A68 */ View view;
    /* 0x1B88 */ Camera2 camera;
    /* 0x1CC0 */ Kankyo kankyo;
    /* 0x1D90 */ Global_light global_light;
    /* 0x1DA0 */ pause_t pause;
    /* 0x1DA8 */ Actor_info actor_info;               /* <-- ALL ACTORS */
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
    /* 0x20D3 */ u8 fb_wipe_mode;          /* != WIPE_MODE_NONE while a scene transition wipe runs */
    /* 0x20D8 */ fbdemo_wipe fbdemo_wipe;
    /* 0x2318 */ fbdemo_fade color_fade;
    /* 0x2328 */ CollisionCheck_c collision_check;
    /* 0x23F8 */ DRAW_CHK_PROC draw_chk_proc;
    /* 0x23FC */ rgba8888 fade_color_value;
    /* 0x2400 */ Scene_data_status_c* scene_data_status;
    /* 0x2404 */ u8 _2400[0x2600 - 0x2404];
};
```

### 1.2 Common data accessors (save and runtime globals)

From `include/m_common_data.h`:

```c
#define Common_Get(name) (common_data.name)                       /* :341 */
#define Common_GetPointer(name) (&common_data.name)               /* :342 */
#define Save_Get(name) (Common_Get(save.save.name))               /* :345 */
#define Save_GetPointer(name) (Common_GetPointer(save.save.name)) /* :346 */
#define CLIP(n) (Common_Get(clip).n)                              /* :381 */
```

Relevant fields:

* `/* 0x017438 */ Animal_c animals[ANIMAL_NUM_MAX];` (`:97`): the 15 villager slots, read through `Save_Get(animals[i])`.
* `/* 0x022540 */ Island_c island;` (`:151`): `Save_Get(island).animal` is the islander.
* `/* 0x009CE8 */ mHm_hs_c homes[PLAYER_NUM];` (`:94`): player houses. `.ownerID.player_name` is a `u8[8]`.
* `/* 0x02600C */ Clip_c clip;` (`:197`): pointers to actor clips (insect, gyo, npc, structure, sign, and so on). Section 1.3 lists them.
* `/* 0x026164 */ mNpc_NpcList_c npclist[ANIMAL_NUM_MAX + 1];` (`:210`), parallel to `animals[]`.
* `/* 0x0264E4 */ mNpc_NpcList_c island_npclist[1];` (`:211`)
* `/* 0x02651C */ mActor_name_t house_owner_name;` (`:212`): whose house interior you are in.
* `/* 0x0266A8 */ mNPS_schedule_c npc_schedule[SCHEDULE_NUM];` (`:232`)
* `/* 0x0267A8 */ mNpc_walk_c npc_walk;` (`:233`)
* `u8 player_no` (`:194`), `Private_c* now_private` (`:199`).

### 1.3 Clip table (`include/m_clip.h:50`, sizeof 0x104)

The clips relevant to actors are listed here. Each pointer is NULL while its owning control actor does not exist, for example indoors. Always NULL-check.

```c
    /* 0x040 */ aNPC_Clip_c* npc_clip;
    /* 0x07C */ aINS_Clip_c* insect_clip;      /* also aINS_CLIP macro */
    /* 0x08C */ aSTR_Clip_c* structure_clip;
    /* 0x094 */ aTOL_Clip_c* tools_clip;
    /* 0x0A0 */ mDemo_Clip_c* demo_clip;
    /* 0x0AC */ aGYO_Clip_c* gyo_clip;
    /* 0x0E8 */ SIGN_ACTOR* sign_control_actor;
    /* 0x0F0 */ aEvMgr_Clip_c* event_manager_clip;
```

---

## 2. The actor system core

### 2.1 Lists, parts, lifecycle (`src/game/m_actor.c`, `include/m_actor.h`)

```c
/* include/m_actor.h:777  (VERBATIM) */
enum actor_part {
    ACTOR_PART_FG,
    ACTOR_PART_ITEM,
    ACTOR_PART_UNUSED,
    ACTOR_PART_PLAYER,
    ACTOR_PART_NPC,
    ACTOR_PART_BG,
    ACTOR_PART_EFFECT,
    ACTOR_PART_CONTROL,

    ACTOR_PART_NUM
};
```

Numeric values: FG=0, ITEM=1, UNUSED=2, PLAYER=3, NPC=4, BG=5, EFFECT=6, CONTROL=7, NUM=8.

What each part holds in practice. This was derived from every `ACTOR_PROFILE` in `src/` (Section 3.4).

| Part | Contents |
|---|---|
| FG (0) | Field drawer (`FIELD_DRAW`), room or indoor managers (`MY_INDOOR`, `SHOP_INDOOR`, `ARRANGE_ROOM`, `KAMAKURA_INDOOR`, `HOUSE_CLOCK`, `GARAGARA`). Nothing to announce. |
| ITEM (1) | **Buildings and structures** (House, MyHouse, Shop, Conveni, Super, Depart, Post Office, Station, Police Box, Museum, Needlework shop, Dump, Shrine, tents, event stalls, Train0/1, Bridge, Lighthouse, Windmill, Flag, Boat, Cottage, Reserve signs), **Mailbox**, **Nameplate** (villager house sign), `AC_SIGN` (draws all player signboards), `BGITEM` (draws all FG items), `BIRTH_CONTROL`, `EVENT_MANAGER`, `MBG`, `TRAIN_WINDOW`, `ROOM_SUNSHINE_MINSECT`. |
| UNUSED (2) | Empty. |
| PLAYER (3) | The single `PLAYER_ACTOR`. |
| NPC (4) | **Every character**: villagers (`NORMAL_NPC`), Tom Nook variants, Pelly, Phyllis, Pete, Copper, Booker, Porter, K.K., Blathers, Mabel and Sable, Kapp'n, Tortimer, Resetti, all `ac_ev_*` visitors, event villagers (fireworks, races and so on). All of them start with `NPC_ACTOR` (Section 5). |
| BG (5) | Gyroids at the houses (`HANIWA`), **bee swarm** (`BEE`), **ants** (`ANT`), house cockroaches (`HOUSE_GOKI`), snowball (`SNOWMAN`), built snowman (`PSNOWMAN`), bobber (`UKI`), caught-fish display (`GYO_RELEASE`), fish splash (`GYO_KAGE`), player-released balloon (`BALLOON`), tools held in hand (`T_*`), `MURAL`, `MUSEUM_*` exhibits, `HANDOVERITEM`, `AIRPLANE`, `BALL`, and others. |
| EFFECT (6) | Lighting and sunshine effects, `EFFECTBG`. Ignore. |
| CONTROL (7) | Managers: `NPC` (AI control), `INSECT` (**holds the 9 bug slots**), `GYOEI` (**holds the 2 fish-shadow slots**), `STRUCTURE`, `TOOLS`, `SET_MANAGER`, `SET_NPC_MANAGER`, `WEATHER`, `QUEST_MANAGER`, `FUUSEN` (**present balloon**, which is a CONTROL actor), and event controls. |

```c
/* include/m_actor.h:1159 (VERBATIM) */
typedef struct actor_list_s {
    /* 0x00 */ int num_actors;
    /* 0x04 */ ACTOR* actor;
} Actor_list;

typedef struct actor_info_s {
    /* 0x00 */ int total_num;
    /* 0x04 */ Actor_list list[ACTOR_PART_NUM];
} Actor_info;

typedef struct actor_data_s {
    /* 0x00 */ s16 profile;
    /* 0x02 */ s_xyz position;
    /* 0x08 */ s_xyz rotation;
    /* 0x0E */ s16 arg;
} Actor_data;
```

**List semantics** (`src/game/m_actor.c:556-593`):

* `Actor_info_part_new` inserts at the head (`list[part].actor = actor; actor->next_actor = old_head`). Lists are therefore newest-first and the order is not stable. Sort them yourself.
* The links are doubly linked through `prev_actor` and `next_actor`. `num_actors` is the count per part. `total_num` is capped: `Actor_info_make_actor` refuses to create an actor when `total_num > mAc_MAX_ACTORS` (200) (`:740`).
* Each frame, `Actor_info_call_actor` (`:440-516`) walks all parts in order 0 to 7.
  * An actor with `ct_proc != NULL` is still being constructed (it is waiting on its data bank). Skip it.
  * An actor with `mv_proc == NULL` is pending deletion (`Actor_delete` just NULLs mv_proc and dw_proc). It is freed when it is not drawn. Skip it.
  * Otherwise the function updates `last_world_position`, `player_distance_xz`, `player_distance_y`, `player_distance` (squared 3D) and `player_angle_y`, then calls `mv_proc` if the actor is not culled or if it is an NPC.
* **Culling deletes actors** (`Actor_delete_check`, `:322-339`). If an actor with a valid `npc_id` and `block_x/z >= 0` is culled off screen and lives in an acre other than the player's (or more than one acre away when `g_mPlib_wade_disabled`, the PC borderless-scroll mode), it is deleted.
  * In practice, actors exist only for the player's current acre plus whatever is visible on screen. **Do not expect town-wide actor lists.** For town-wide data use save data: `Save_Get(animals)`, `npclist`, and the FG grid (Section 8).
* **Stale pointers**: actor memory comes from `zelda_malloc` or from fixed pools (the NPC clip has 9 "keep" slots, the structure clip has 32 on PC), so a freed slot is quickly reused for another actor.
  * Never keep an `ACTOR*` across frames without revalidating it. Revalidate by walking the list and comparing pointers, plus `id` and `npc_id`.
  * Key tracked objects by stable ids instead (Section 10.3).

Iteration template:

```c
GAME_PLAY* play = acc_play();
if (play) {
    Actor_info* ai = &play->actor_info;
    for (int part = 0; part < ACTOR_PART_NUM; part++) {
        for (ACTOR* a = ai->list[part].actor; a != NULL; a = a->next_actor) {
            if (a->ct_proc != NULL || a->mv_proc == NULL) continue; /* constructing / dying */
            /* a->id = mAc_PROFILE_*, a->npc_id = item/npc/structure id, a->world.position */
        }
    }
}
```

### 2.2 ACTOR base struct (VERBATIM, `include/m_actor.h:1104-1155`)

```c
/* sizeof(struct actor_s) == 0x174 */
struct actor_s {
    /* 0x000 */ s16 id; /* unique actor type ID */
    /* 0x002 */ u8 part;
    /* 0x003 */ u8 restore_fg; /* restores 'fgdata' according to restore_fgdata_all */
    /* 0x004 */ s16 scene_id;
    /* 0x006 */ mActor_name_t npc_id;
    /* 0x008 */ s8 block_x;
    /* 0x009 */ s8 block_z;
    /* 0x00A */ s16 move_actor_list_idx;          /* used in aBC_setupCommonMvActor */
    /* 0x00C */ PositionAngle home;               /* Home position & rotation */
    /* 0x020 */ u32 state_bitfield;               /* bitfield of current actor state */
    /* 0x024 */ s16 actor_specific;               /* actor specific temp data */
    /* 0x026 */ s16 data_bank_id;                 /* data bank id actor is in */
    /* 0x028 */ PositionAngle world;              /* World position & rotation */
    /* 0x03C */ xyz_t last_world_position;        /* previous actor world position */
    /* 0x048 */ PositionAngle eye;                /* actor "eyes" (head/lookat) world position & rotation */
    /* 0x05C */ xyz_t scale;                      /* actor size */
    /* 0x068 */ xyz_t position_speed;             /* actor movement velocity (see Actor_position_speed_set) */
    /* 0x074 */ f32 speed;                        /* movement speed */
    /* 0x078 */ f32 gravity;                      /* gravity acting on actor */
    /* 0x07C */ f32 max_velocity_y;               /* maximum y velocity possible due to gravity, usually -20.0f */
    /* 0x080 */ f32 ground_y;                     /* vertical position of ground underneath actor */
    /* 0x084 */ mCoBG_Check_c bg_collision_check; /* background object collision info with actor */
    /* 0x0B4 */ u8 unknown_b4;                    /* some sort of flag */
    /* 0x0B5 */ u8 drawn;               /* was drawn flag, TRUE = actor was drawn, FALSE = actor was not drawn */
    /* 0x0B6 */ s16 player_angle_y;     /* Y angle (yaw) between actor and player actor */
    /* 0x0B8 */ f32 player_distance;    /* distance between actor and player actor (squared magnitude) */
    /* 0x0BC */ f32 player_distance_xz; /* distance between actor and player actor on XZ plane (magnitude) */
    /* 0x0C0 */ f32 player_distance_y;  /* distance between actor and player actor on Y plane */
    /* 0x0C4 */ Status_c status_data;   /* collider info, lots of leftover stuff from OoT */
    /* 0x0DC */ Shape_Info shape_info;
    /* 0x124 */ xyz_t camera_position; /* camera position relative to actor position */
    /* 0x130 */ f32 camera_w;          /* camera projection W value */
    /* 0x134 */ f32 cull_width;
    /* 0x138 */ f32 cull_height;
    /* 0x13C */ f32 cull_distance;
    /* 0x140 */ f32 cull_radius;
    /* 0x144 */ f32 talk_distance;     /* maximum distance for talking to be triggered, default seems to be 55.0f */
    /* 0x148 */ u8 cull_while_talking; /* flag to disable actor drawing while talking */
    /* 0x149 */ u8 skip_drawing;       /* manual "do not draw" override flag only used by player umbrella actor */
    /* 0x14C */ ACTOR* parent_actor;
    /* 0x150 */ ACTOR* child_actor;
    /* 0x154 */ ACTOR* prev_actor;
    /* 0x158 */ ACTOR* next_actor;
    /* 0x15C */ mActor_proc ct_proc;  /* constructor */
    /* 0x160 */ mActor_proc dt_proc;  /* destructor */
    /* 0x164 */ mActor_proc mv_proc;  /* move */
    /* 0x168 */ mActor_proc dw_proc;  /* draw */
    /* 0x16C */ mActor_proc sv_proc;  /* save */
    /* 0x170 */ ACTOR_DLFTBL* dlftbl; /* display list function table */
};
```

Supporting types:

```c
typedef u16 mActor_name_t;                         /* include/m_actor_type.h:10 */
typedef struct xyz_s { f32 x, y, z; } xyz_t;       /* include/libu64/u64types.h */
typedef struct s_xyz_s { s16 x, y, z; } s_xyz;
typedef struct { xyz_t position; s_xyz angle; } PositionAngle;  /* include/m_lib.h:85 */
```

`Shape_Info` (VERBATIM, `include/m_actor.h:1068`). `shape_info.rotation.y` is the visual facing:

```c
/* sizeof(Shape_Info) == 0x48 */
typedef struct actor_shape_info_s {
    /* 0x00 */ s_xyz rotation;
    /* 0x06 */ s16 unk_6;
    /* 0x08 */ f32 ofs_y;
    /* 0x0C */ mActor_shadow_proc shadow_proc;
    /* 0x10 */ f32 shadow_size_x;
    /* 0x14 */ f32 shadow_size_z;
    /* 0x18 */ f32 shadow_size_change_rate;
    /* 0x1C */ f32 shadow_alpha_change_rate;
    /* 0x20 */ int unk_20;
    /* 0x24 */ xyz_t* shadow_position;
    /* 0x28 */ int move_bg_idx;
    /* 0x2C */ u8 draw_shadow; /* TRUE = shadow is drawn, FALSE = shadow is not drawn */
    /* 0x2D */ u8 unk_2D;
    /* 0x2E */ u8
        force_shadow_position; /* TRUE = shadow's position is forcefully updated, FALSE = non-forcefully updated */
    /* 0x2F */ u8 unused_2F[0x48 - 0x2F];
} Shape_Info;
```

`ACTOR_PROFILE` (VERBATIM, `include/m_actor.h:1051`):

```c
/* sizeof(ACTOR_PROFILE) == 0x24 */
struct actor_profile_s {
    /* 0x00 */ s16 id;                  /* unique actor type ID */
    /* 0x02 */ u8 part;                 /* actor type, seemingly called 'part' */
    /* 0x04 */ u32 initial_flags_state; /* initial actor flag state */
    /* 0x08 */ mActor_name_t npc_id;    /* "world" npc id/name */
    /* 0x0A */ s16 obj_bank_id;         /* used with object exchange */
    /* 0x0C */ size_t class_size;       /* sizeof(ZZZ_ACTOR) */
    /* 0x10 */ mActor_proc ct_proc;     /* constructor */
    /* 0x14 */ mActor_proc dt_proc;     /* destructor */
    /* 0x18 */ mActor_proc mv_proc;     /* move */
    /* 0x1C */ mActor_proc dw_proc;     /* draw */
    /* 0x20 */ mActor_proc sv_proc;     /* save */
};
```

The profile `npc_id` is only a default and a documentation hint. The real `actor->npc_id` is whatever the spawner passed to `Actor_info_make_actor(..., name_id, arg, npc_info_idx, bank)` (`src/game/m_actor.c:728`).

`ACTOR_DLFTBL` (`include/m_actor_dlftbls.h:11`): `actor_dlftbls[profile_id].num_actors` is a cheap "how many of this profile exist" counter (`s8`).

```c
typedef struct actor_dlftbl_s {
    /* 0x00 */ u32 rom_start;
    /* 0x04 */ u32 rom_end;
    /* 0x08 */ u8* ram_start;
    /* 0x0C */ u8* ram_end;
    /* 0x10 */ u8* alloc_buf;
    /* 0x14 */ ACTOR_PROFILE* profile; // profile for the actor
    /* 0x18 */ int unk;
    /* 0x1C */ u16 flags;
    /* 0x1E */ s8 num_actors; // number of this type of actor that currently exist
    /* 0x1F */ s8 unk2;
} ACTOR_DLFTBL;
extern ACTOR_DLFTBL actor_dlftbls[];   /* src/game/m_actor_dlftbls.c:256, indexed by mAc_PROFILE_* */
```

State flags (VERBATIM, `include/m_actor.h:21-38`):

```c
#define mAc_MAX_ACTORS 200
#define ACTOR_STATE_NONE 0
#define ACTOR_STATE_0 (1 << 0)
#define ACTOR_STATE_2 (1 << 2)
#define ACTOR_STATE_NO_MOVE_WHILE_CULLED (1 << 4)
#define ACTOR_STATE_NO_DRAW_WHILE_CULLED (1 << 5)
#define ACTOR_STATE_NO_CULL (1 << 6)        /* set each frame by Actor_cull_check when ON SCREEN */
#define ACTOR_STATE_INVISIBLE (1 << 7)
#define ACTOR_STATE_TA_SET (1 << 11)
#define ACTOR_STATE_LIGHTING (1 << 22) // does lighting NOT affect this actor?
#define ACTOR_STATE_24 (1 << 24)
#define ACTOR_STATE_25 (1 << 25)
#define ACTOR_STATE_26 (1 << 26)
#define ACTOR_STATE_27 (1 << 27)
#define ACTOR_STATE_28 (1 << 28)
#define ACTOR_STATE_CAN_MOVE_IN_DEMO_SCENES (1 << 29)
#define ACTOR_STATE_IN_DEMO (1 << 30)
```

Useful facts:

* `ACTOR_STATE_NO_CULL` means the actor is currently inside the camera frustum (`Actor_cull_check`, `src/game/m_actor.c:314`).
* `drawn` is TRUE if the actor was drawn last frame.

### 2.3 Search and helper functions (`include/m_actor.h:1176-1212`)

```c
extern ACTOR* Actor_info_name_search(Actor_info* actor_info, s16 name, int part);          /* by profile id */
extern ACTOR* Actor_info_name_search_sub(ACTOR* actor, s16 name);
extern ACTOR* Actor_info_fgName_search(Actor_info* actor_info, mActor_name_t fgName, int part); /* by npc_id */
extern ACTOR* Actor_info_fgName_search_sub(ACTOR* actor, mActor_name_t fgName);
extern int Actor_player_look_direction_check(ACTOR* actor, s16 angle, GAME_PLAY* play);  /* is player facing actor within +-angle */
extern void Actor_delete(ACTOR* actor);
```

### 2.4 World coordinates, acres and angles

* **Units**: 1 grid unit = 40 world units (`mFI_UNIT_BASE_SIZE 40`, `include/m_field_info.h:15`). 1 acre ("block") = 16 x 16 units = 640 world units (`mFI_BK_WORLDSIZE_X_F`).
* **Blocks**: `BLOCK_X_NUM 7`, `BLOCK_Z_NUM 10`. The playable FG area is `FG_BLOCK_X_NUM 5` x `FG_BLOCK_Z_NUM 6` (`include/m_field_make.h:17-22`). Full-map block coordinates include a 1-block border, so FG block `(bx-1, bz-1)` corresponds to full block `(bx, bz)`. `actor->block_x/z` and `Anmhome_c.block_x/z` use **full** block coordinates.
* `mFI_Wpos2BlockNum(&bx,&bz,wpos)`, `mFI_Wpos2BkandUtNuminBlock(&bx,&bz,&ux,&uz,wpos)`, `mFI_BkandUtNum2CenterWpos(&wpos,bx,bz,ux,uz)` (`include/m_field_info.h:231-243`).
* Acre letter and number as the in-game map shows them: `mFI_ROW_TO_CHARSTR(row) ((row) + 'A')`, `mFI_COL_TO_CHARSTR(col) ((col) + '0')` (`include/m_field_info.h:46-47`). Verify the exact row and column base against the map UI before relying on it.
* **Axes**: +X = east, +Z = south. The camera looks north (toward -Z), so "screen up" = north.
* **Angles** are s16 binary angles: 0x0000 = facing +Z (south), 0x4000 = +X (east), 0x8000 = -Z (north), 0xC000 = -X (west). This follows from `position_speed.x = speed*sin_s(angle.y); .z = speed*cos_s(angle.y)` (`src/game/m_actor.c:60-61`) and from `search_position_angleY(pos,target) = atans_table(dz, dx)` (`src/game/m_lib.c:435`).
* `actor->player_angle_y` is the angle **from the actor to the player**. The direction from the player to the actor is `player_angle_y + 0x8000`.
* For stereo panning: `dx = actor.x - player.x`, so a positive `dx` is to the right (east). A negative `dz` is ahead (north).

---

## 3. Profile IDs (`enum actor_profile_table`)

### 3.1 Where the IDs come from

* `include/m_actor.h:790-1039`. The full verbatim enum is in Appendix A. It has 246 entries plus `mAc_PROFILE_NUM` = 246.
* `actor_dlftbls[]` (`src/game/m_actor_dlftbls.c:256`) maps each id to its `ACTOR_PROFILE` through `MAKE_ACTOR_DLF(Name)`.
* id 185 (`mAc_PROFILE_185`) is `MAKE_ACTOR_NULL()`.
* `mAc_PROFILE_NPC2` (34) points at `Npc2_Profile`, whose `.id` field is (by a bug) `mAc_PROFILE_NPC` (32). So the NPC2 control actor has `actor->id == 32`, but `actor->dlftbl == &actor_dlftbls[34]`.

### 3.2 NPC vs NPC2 control

* `mAc_PROFILE_NPC` (32, `src/actor/npc/ac_npc.c:72`) is the outdoor and field NPC AI control.
* `mAc_PROFILE_NPC2` (34, `src/actor/npc/ac_npc2.c:99`, compiled with `#define aNPC_NPC2`) is used in indoor scenes. Examples include `src/data/scene/broker_shop.c`, `museum_*.c`, `NEEDLEWORK.c`, `kamakura.c`, `lighthouse.c` and `buggy.c`.
* `NPC_ACTOR` has the same layout under both, **but the `aNPC_THINK_*`, `aNPC_ACT_*` and `aNPC_ACTION_TYPE_*` enum values differ** (`include/ac_npc.h:199-226, 527-687`).
* If you read `npc->action.idx`, check which control exists: `actor_dlftbls[mAc_PROFILE_NPC2].num_actors > 0` means NPC2 numbering. A better option is to avoid those enums and use the talk and demo APIs.

### 3.3 Numeric values (quick list)

```
0 PLAYER            1 BGITEM            2 SAMPLE            3 FIELDM_DRAW       4 FIELD_DRAW
5 AIRPLANE          6 ROOM_SUNSHINE     7 LAMP_LIGHT        8 EV_ANGLER         9 BALL
10 HANIWA           11 MY_ROOM          12 MBG              13 T_TAMA           14 BOXMANAGER
15 BOXMOVE          16 BOXTRICK01       17 ARRANGE_ROOM     18 ARRANGE_FURNITURE 19 TRAINDOOR
20 T_KEITAI         21 HALLOWEEN_NPC    22 EV_PUMPKIN       23 RIDE_OFF_DEMO    24 NPC_MAMEDANUKI
25 HANABI_NPC0      26 HANABI_NPC1      27 SNOWMAN          28 NPC_POST_GIRL    29 NPC_ENGINEER
30 NPC_MAJIN3       31 NPC_SLEEP_OBABA  32 NPC             33 EFFECT_CONTROL   34 NPC2
35 KAMAKURA_NPC0    36 NPC_POST_MAN     37 SHOP_DESIGN      38 QUEST_MANAGER    39 MAILBOX
40 HOUSE            41 SHOP_LEVEL       42 SHOP             43 MYHOUSE          44 EV_ARTIST
45 EV_BROKER        46 EV_DESIGNER      47 T_UMBRELLA       48 NPC_SHOP_MASTER  49 BIRTH_CONTROL
50 SHOP_MANEKIN     51 SHOP_INDOOR      52 EVENT_MANAGER    53 SHOP_GOODS       54 BRSHOP
55 WEATHER          56 POST_OFFICE      57 NPC_GUIDE        58 NPC_GUIDE2       59 INSECT
60 STATION          61 EV_CARPETPEDDLER 62 EV_KABUPEDDLER   63 RESERVE          64 HANDOVERITEM
65 NPC_CONV_MASTER  66 NPC_SUPER_MASTER 67 NPC_DEPART_MASTER 68 TOOLS           69 STRUCTURE
70 EV_GYPSY         71 NPC_POLICE       72 TRAIN0           73 TRAIN1           74 NPC_STATION_MASTER
75 EV_SANTA         76 NPC_POLICE2      77 POLICE_BOX       78 BGPOLICEITEM     79 BGCHERRYITEM
80 BGWINTERITEM     81 BGXMASITEM       82 BGPOSTITEM       83 FALLS            84 FALLSESW
85 EV_BROKER2       86 BROKER_DESIGN    87 T_UTIWA          88 PSNOWMAN         89 MY_INDOOR
90 NPC_RCN_GUIDE    91 INTRO_DEMO       92 SHRINE           93 BUGGY            94 T_HANABI
95 CONVENI          96 SUPER            97 DEPART           98 HANAMI_NPC0      99 S_CAR
100 HANAMI_NPC1     101 NPC_P_SEL       102 NPC_P_SEL2      103 NPC_RCN_GUIDE2  104 TRAIN_WINDOW
105 NPC_MAJIN4      106 KAMAKURA        107 GYOEI           108 NPC_MAJIN       109 T_NPCSAO
110 EV_SONCHO       111 UKI             112 NPC_MAJIN2      113 NORMAL_NPC      114 SET_MANAGER
115 SET_NPC_MANAGER 116 NPC_SHOP_MASTERSP 117 ROOM_SUNSHINE_POSTHOUSE 118 ROOM_SUNSHINE_POLICE 119 EFFECTBG
120 EV_CHERRY_MANAGER 121 EV_YOMISE     122 TOKYOSO_NPC0    123 TOKYOSO_NPC1    124 GOZA
125 RADIO           126 YATAI           127 TOKYOSO_CONTROL 128 SHOP_UMBRELLA   129 GYO_RELEASE
130 TUKIMI          131 KAMAKURA_INDOOR 132 EV_MIKO         133 GYO_KAGE        134 MIKUJI
135 HOUSE_GOKI      136 T_CRACKER       137 NPC_NEEDLEWORK  138 T_PISTOL        139 T_FLAG
140 T_TUMBLER       141 TUKIMI_NPC0     142 TUKIMI_NPC1     143 NEEDLEWORK_SHOP 144 COUNTDOWN_NPC0
145 COUNTDOWN_NPC1  146 TURI_NPC0       147 TAISOU_NPC0     148 COUNT           149 GARAGARA
150 TAMAIRE_NPC0    151 TAMAIRE_NPC1    152 HATUMODE_NPC0   153 NPC_TOTAKEKE    154 COUNT02
155 HATUMODE_CONTROL 156 TAMA          157 KAGO            158 TURI            159 HOUSE_CLOCK
160 TUNAHIKI_CONTROL 161 TUNAHIKI_NPC0  162 TUNAHIKI_NPC1   163 KOINOBORI       164 BEE
165 NAMEPLATE       166 DUMP            167 ROPE            168 EV_DOZAEMON     169 WINDMILL
170 LOTUS           171 ANIMAL_LOGO     172 MIKANBOX        173 DOUZOU          174 NPC_RTC
175 TOUDAI          176 NPC_RESTART     177 NPC_MAJIN5      178 FUUSEN          179 EV_DOKUTU
180 DUMMY           181 NPC_CURATOR     182 MUSEUM          183 EV_GHOST        184 MUSEUM_PICTURE
185 (NULL)          186 MUSEUM_FISH     187 MUSEUM_INSECT   188 BRIDGE_A        189 ROOM_SUNSHINE_MUSEUM
190 NEEDLEWORK_INDOOR 191 ROOM_SUNSHINE_MINSECT 192 MUSEUM_FOSSIL 193 MURAL      194 AC_SIGN
195 ANT             196 NPC_SENDO       197 FLAG            198 PRESENT_DEMO    199 PRESENT_NPC
200 BOAT            201 BOAT_DEMO       202 COTTAGE_MY      203 COTTAGE_NPC     204 EV_SONCHO2
205 NPC_MASK_CAT    206 NPC_MASK_CAT2   207 RESET_DEMO      208 GO_HOME_NPC     209 MISIN
210 LIGHTHOUSE_SWITCH 211 MUSEUM_INDOOR 212 T_ANRIUM1      213 T_BISCUS1       214 T_BISCUS2
215 T_HASU1         216 T_HAT1          217 T_ZINNIA1       218 T_BISCUS3       219 T_BISCUS4
220 T_ZINNIA2       221 T_HAT2          222 T_HAT3          223 T_REI1          224 T_REI2
225 NPC_SHASHO      226 T_BAG1          227 T_BAG2          228 EV_CASTAWAY     229 T_COBRA1
230 BALLOON         231 NPC_SONCHO      232 APRILFOOL_CONTROL 233 EV_MAJIN      234 HARVEST_NPC0
235 HARVEST_NPC1    236 GROUNDHOG_CONTROL 237 EV_SPEECH_SONCHO 238 GROUNDHOG_NPC0 239 EV_TURKEY
240 GHOG            241 HTABLE          242 NPC_HEM         243 TENT            244 PTERMINAL
245 MSCORE_CONTROL  246 = mAc_PROFILE_NUM
```

### 3.4 Full profile table: id, part, profile default `npc_id`, profile symbol, definition

Generated by scanning every `ACTOR_PROFILE X = {...}` in `src/`.

* "Dummy_Profile" rows for 59 and 107 are the internal fake profiles used to init embedded insect and fish slots (they are never linked into a list).
* id 34 (NPC2) shows up as "32" because of the bug described in 3.1.

| id | name | part | default npc_id | profile | defined at |
|---|---|---|---|---|---|
| 0 | PLAYER | PLAYER | EMPTY_NO | Player_Profile | src/game/m_player_call.c:24 |
| 1 | BGITEM | ITEM | EMPTY_NO | BgItem_Profile | src/bg_item/bg_item.c:169 |
| 2 | SAMPLE | BG | MISC_ACTOR_SAMPLE | Sample_Profile | src/actor/ac_sample.c:182 |
| 3 | FIELDM_DRAW | BG | EMPTY_NO | Fieldm_Draw_Profile | src/actor/ac_fieldm_draw.c:11 |
| 4 | FIELD_DRAW | FG | EMPTY_NO | Field_Draw_Profile | src/actor/ac_field_draw.c:17 |
| 5 | AIRPLANE | BG | ETC_AIRPLANE | Airplane_Profile | src/actor/ac_airplane.c:24 |
| 6 | ROOM_SUNSHINE | EFFECT | EMPTY_NO | Room_Sunshine_Profile | src/effect/ef_room_sunshine.c:30 |
| 7 | LAMP_LIGHT | EFFECT | EMPTY_NO | Lamp_Light_Profile | src/effect/ef_lamp_light.c:11 |
| 8 | EV_ANGLER | NPC | SP_NPC_ANGLER | Ev_Angler_Profile | src/actor/npc/event/ac_ev_angler.c:40 |
| 9 | BALL | BG | ETC_BALL | Ball_Profile | src/actor/ac_ball.c:31 |
| 10 | HANIWA | BG | ACTOR_PROP_HANIWA0 | Haniwa_Profile | src/actor/ac_haniwa.c:35 |
| 11 | MY_ROOM | BG | ETC_MY_ROOM | My_Room_Profile | src/actor/ac_my_room.c:119 |
| 12 | MBG | ITEM | ETC_MBG | Mbg_Profile | src/actor/ac_mbg.c:37 |
| 13 | T_TAMA | BG | EMPTY_NO | T_Tama_Profile | src/actor/tool/ac_t_tama.c:11 |
| 14 | BOXMANAGER | BG | ETC_BOXMANAGER | BoxManager_Profile | src/actor/ac_boxManager.c:11 |
| 15 | BOXMOVE | BG | EMPTY_NO | BoxMove_Profile | src/actor/ac_boxMove.c:11 |
| 16 | BOXTRICK01 | BG | ETC_BOXTRICK | BoxTrick01_Profile | src/actor/ac_boxTrick01.c:15 |
| 17 | ARRANGE_ROOM | FG | ETC_ARRANGE_ROOM | Arrange_Room_Profile | src/actor/ac_arrange_room.c:19 |
| 18 | ARRANGE_FURNITURE | BG | ETC_ARRANGE_FURNITURE | Arrange_Furniture_Profile | src/actor/ac_arrange_ftr.c:11 |
| 19 | TRAINDOOR | BG | TRAIN_DOOR | TrainDoor_Profile | src/actor/ac_train_door.c:12 |
| 20 | T_KEITAI | BG | EMPTY_NO | T_Keitai_Profile | src/actor/tool/ac_t_keitai.c:23 |
| 21 | HALLOWEEN_NPC | NPC | EMPTY_NO | Halloween_Npc_Profile | src/actor/npc/ac_halloween_npc.c:74 |
| 22 | EV_PUMPKIN | NPC | EMPTY_NO | Ev_Pumpkin_Profile | src/actor/npc/event/ac_ev_pumpkin.c:46 |
| 23 | RIDE_OFF_DEMO | CONTROL | EMPTY_NO | Ride_Off_Demo_Profile | src/actor/ac_ride_off_demo.c:14 |
| 24 | NPC_MAMEDANUKI | NPC | SP_NPC_MAMEDANUKI0 | Npc_Mamedanuki_Profile | src/actor/npc/ac_npc_mamedanuki.c:45 |
| 25 | HANABI_NPC0 | NPC | EMPTY_NO | Hanabi_Npc0_Profile | src/actor/npc/ac_hanabi_npc0.c:21 |
| 26 | HANABI_NPC1 | NPC | EMPTY_NO | Hanabi_Npc1_Profile | src/actor/npc/ac_hanabi_npc1.c:22 |
| 27 | SNOWMAN | BG | ETC_SNOWMAN_BALL_A | Snowman_Profile | src/actor/ac_snowman.c:25 |
| 28 | NPC_POST_GIRL | NPC | SP_NPC_POST_GIRL | Npc_Post_Girl_Profile | src/actor/npc/ac_npc_post_girl.c:26 |
| 29 | NPC_ENGINEER | NPC | EMPTY_NO | Npc_Engineer_Profile | src/actor/npc/ac_npc_engineer.c:10 |
| 30 | NPC_MAJIN3 | NPC | SP_NPC_MAJIN3 | Npc_Majin3_Profile | src/actor/npc/ac_npc_majin3.c:48 |
| 31 | NPC_SLEEP_OBABA | NPC | SP_NPC_SLEEP_OBABA | Npc_Sleep_Obaba_Profile | src/actor/npc/ac_npc_sleep_obaba.c:20 |
| 32 | NPC | CONTROL | EMPTY_NO | Npc_Profile | src/actor/npc/ac_npc.c:72 |
| 32 | NPC | CONTROL | EMPTY_NO | Npc2_Profile | src/actor/npc/ac_npc2.c:99 |
| 33 | EFFECT_CONTROL | CONTROL | EMPTY_NO | Effect_Control_Profile | src/effect/ef_effect_control.c:154 |
| 35 | KAMAKURA_NPC0 | NPC | EMPTY_NO | Kamakura_Npc0_Profile | src/actor/npc/ac_kamakura_npc0.c:41 |
| 36 | NPC_POST_MAN | NPC | SP_NPC_POST_MAN | Npc_Post_Man_Profile | src/actor/npc/ac_npc_post_man.c:36 |
| 37 | SHOP_DESIGN | CONTROL | EMPTY_NO | Shop_Design_Profile | src/actor/ac_shop_design.c:11 |
| 38 | QUEST_MANAGER | CONTROL | EMPTY_NO | Quest_Manager_Profile | src/actor/ac_quest_manager.c:1498 |
| 39 | MAILBOX | ITEM | ACTOR_PROP_MAILBOX0 | MailBox_Profile | src/actor/ac_mailbox.c:38 |
| 40 | HOUSE | ITEM | NPC_HOUSE_START | House_Profile | src/actor/ac_house.c:53 |
| 41 | SHOP_LEVEL | CONTROL | EMPTY_NO | Shop_Level_Profile | src/actor/ac_shop_level.c:15 |
| 42 | SHOP | ITEM | SHOP0 | Shop_Profile | src/actor/ac_shop.c:33 |
| 43 | MYHOUSE | ITEM | HOUSE0 | MyHouse_Profile | src/actor/ac_my_house.c:34 |
| 44 | EV_ARTIST | NPC | SP_NPC_ARTIST | Ev_Artist_Profile | src/actor/npc/event/ac_ev_artist.c:38 |
| 45 | EV_BROKER | NPC | SP_NPC_BROKER | Ev_Broker_Profile | src/actor/npc/event/ac_ev_broker.c:24 |
| 46 | EV_DESIGNER | NPC | SP_NPC_DESIGNER | Ev_Designer_Profile | src/actor/npc/event/ac_ev_designer.c:26 |
| 47 | T_UMBRELLA | BG | EMPTY_NO | T_Umbrella_Profile | src/actor/tool/ac_t_umbrella.c:22 |
| 48 | NPC_SHOP_MASTER | NPC | SP_NPC_SHOP_MASTER | Npc_Shop_Master_Profile | src/actor/npc/ac_npc_shop_master.c:34 |
| 49 | BIRTH_CONTROL | ITEM | EMPTY_NO | Birth_Control_Profile | src/actor/ac_birth_control.c:12 |
| 50 | SHOP_MANEKIN | CONTROL | EMPTY_NO | Shop_Manekin_Profile | src/actor/ac_shop_manekin.c:15 |
| 51 | SHOP_INDOOR | FG | EMPTY_NO | Shop_Indoor_Profile | src/actor/ac_shop_indoor.c:121 |
| 52 | EVENT_MANAGER | ITEM | EMPTY_NO | Event_Manager_Profile | src/actor/ac_event_manager.c:4820 |
| 53 | SHOP_GOODS | CONTROL | EMPTY_NO | Shop_Goods_Profile | src/actor/ac_shop_goods.c:16 |
| 54 | BRSHOP | ITEM | 0x5826 | BrShop_Profile | src/actor/ac_br_shop.c:14 |
| 55 | WEATHER | CONTROL | EMPTY_NO | Weather_Profile | src/actor/ac_weather.c:33 |
| 56 | POST_OFFICE | ITEM | POST_OFFICE | Post_Office_Profile | src/actor/ac_post_office.c:30 |
| 57 | NPC_GUIDE | NPC | SP_NPC_GUIDE | Npc_Guide_Profile | src/actor/npc/ac_npc_guide.c:67 |
| 58 | NPC_GUIDE2 | NPC | SP_NPC_GUIDE2 | Npc_Guide2_Profile | src/actor/npc/ac_npc_guide2.c:62 |
| 59 | INSECT | CONTROL | EMPTY_NO | Insect_Profile | src/actor/ac_insect.c:32 |
| 59 | INSECT | BG | EMPTY_NO | Dummy_Profile | src/actor/ac_insect_clip.c_inc:203 |
| 60 | STATION | ITEM | TRAIN_STATION | Station_Profile | src/actor/ac_station.c:34 |
| 61 | EV_CARPETPEDDLER | NPC | SP_NPC_CARPETPEDDLER | Ev_CarpetPeddler_Profile | src/actor/npc/event/ac_ev_carpetPeddler.c:26 |
| 62 | EV_KABUPEDDLER | NPC | SP_NPC_KABUPEDDLER | Ev_KabuPeddler_Profile | src/actor/npc/event/ac_ev_kabuPeddler.c:29 |
| 63 | RESERVE | ITEM | SIGN00 | Reserve_Profile | src/actor/ac_reserve.c:14 |
| 64 | HANDOVERITEM | BG | EMPTY_NO | HandOverItem_Profile | src/actor/ac_handOverItem.c:25 |
| 65 | NPC_CONV_MASTER | NPC | SP_NPC_CONV_MASTER | Npc_Conv_Master_Profile | src/actor/npc/ac_npc_conv_master.c:34 |
| 66 | NPC_SUPER_MASTER | NPC | SP_NPC_SUPER_MASTER | Npc_Super_Master_Profile | src/actor/npc/ac_npc_super_master.c:34 |
| 67 | NPC_DEPART_MASTER | NPC | SP_NPC_DEPART_MASTER | Npc_Depart_Master_Profile | src/actor/npc/ac_npc_depart_master.c:34 |
| 68 | TOOLS | CONTROL | EMPTY_NO | Tools_Profile | src/actor/ac_tools.c:13 |
| 69 | STRUCTURE | CONTROL | EMPTY_NO | Structure_Profile | src/actor/ac_structure.c:12 |
| 70 | EV_GYPSY | NPC | SP_NPC_GYPSY | Ev_Gypsy_Profile | src/actor/npc/event/ac_ev_gypsy.c:35 |
| 71 | NPC_POLICE | NPC | SP_NPC_POLICE | Npc_Police_Profile | src/actor/npc/ac_npc_police.c:32 |
| 72 | TRAIN0 | ITEM | TRAIN0 | Train0_Profile | src/actor/ac_train0.c:16 |
| 73 | TRAIN1 | ITEM | TRAIN1 | Train1_Profile | src/actor/ac_train1.c:19 |
| 74 | NPC_STATION_MASTER | NPC | SP_NPC_STATION_MASTER | Npc_Station_Master_Profile | src/actor/npc/ac_npc_station_master.c:55 |
| 75 | EV_SANTA | NPC | SP_NPC_SANTA | Ev_Santa_Profile | src/actor/npc/event/ac_ev_santa.c:73 |
| 76 | NPC_POLICE2 | NPC | SP_NPC_POLICE2 | Npc_Police2_Profile | src/actor/npc/ac_npc_police2.c:34 |
| 77 | POLICE_BOX | ITEM | POLICE_STATION | Police_Box_Profile | src/actor/ac_police_box.c:20 |
| 78 | BGPOLICEITEM | ITEM | EMPTY_NO | BgPoliceItem_Profile | src/bg_item/bg_police_item.c:33 |
| 79 | BGCHERRYITEM | ITEM | EMPTY_NO | BgCherryItem_Profile | src/bg_item/bg_cherry_item.c:170 |
| 80 | BGWINTERITEM | ITEM | EMPTY_NO | BgWinterItem_Profile | src/bg_item/bg_winter_item.c:170 |
| 81 | BGXMASITEM | ITEM | EMPTY_NO | BgXmasItem_Profile | src/bg_item/bg_xmas_item.c:178 |
| 82 | BGPOSTITEM | ITEM | EMPTY_NO | BgPostItem_Profile | src/bg_item/bg_post_item.c:12 |
| 83 | FALLS | ITEM | WATERFALL_SOUTH | FallS_Profile | src/actor/ac_fallS.c:18 |
| 84 | FALLSESW | ITEM | WATERFALL_EAST | FallSESW_Profile | src/actor/ac_fallSESW.c:18 |
| 85 | EV_BROKER2 | NPC | SP_NPC_EV_BROKER2 | Ev_Broker2_Profile | src/actor/npc/event/ac_ev_broker2.c:50 |
| 86 | BROKER_DESIGN | BG | EMPTY_NO | Broker_Design_Profile | src/actor/ac_broker_design.c:14 |
| 87 | T_UTIWA | BG | EMPTY_NO | T_Utiwa_Profile | src/actor/tool/ac_t_utiwa.c:12 |
| 88 | PSNOWMAN | BG | SNOWMAN0 | Psnowman_Profile | src/actor/ac_psnowman.c:21 |
| 89 | MY_INDOOR | FG | EMPTY_NO | My_Indoor_Profile | src/actor/ac_my_indoor.c:148 |
| 90 | NPC_RCN_GUIDE | NPC | SP_NPC_RCN_GUIDE | Npc_Rcn_Guide_Profile | src/actor/npc/ac_npc_rcn_guide.c:72 |
| 91 | INTRO_DEMO | CONTROL | EMPTY_NO | Intro_Demo_Profile | src/actor/ac_intro_demo.c:35 |
| 92 | SHRINE | ITEM | WISHING_WELL | Shrine_Profile | src/actor/ac_shrine.c:13 |
| 93 | BUGGY | ITEM | FORTUNE_TENT | Buggy_Profile | src/actor/ac_buggy.c:32 |
| 94 | T_HANABI | BG | EMPTY_NO | T_Hanabi_Profile | src/actor/tool/ac_t_hanabi.c:12 |
| 95 | CONVENI | ITEM | SHOP1 | Conveni_Profile | src/actor/ac_conveni.c:33 |
| 96 | SUPER | ITEM | SHOP2 | Super_Profile | src/actor/ac_super.c:33 |
| 97 | DEPART | ITEM | SHOP3 | Depart_Profile | src/actor/ac_depart.c:33 |
| 98 | HANAMI_NPC0 | NPC | EMPTY_NO | Hanami_Npc0_Profile | src/actor/npc/ac_hanami_npc0.c:21 |
| 99 | S_CAR | ITEM | DESIGNER_CAR | S_Car_Profile | src/actor/ac_s_car.c:16 |
| 100 | HANAMI_NPC1 | NPC | EMPTY_NO | Hanami_Npc1_Profile | src/actor/npc/ac_hanami_npc1.c:20 |
| 101 | NPC_P_SEL | NPC | SP_NPC_P_SEL | Npc_P_Sel_Profile | src/actor/npc/ac_npc_p_sel.c:44 |
| 102 | NPC_P_SEL2 | NPC | SP_NPC_P_SEL2 | Npc_P_Sel2_Profile | src/actor/npc/ac_npc_p_sel2.c:58 |
| 103 | NPC_RCN_GUIDE2 | NPC | SP_NPC_RCN_GUIDE2 | Npc_Rcn_Guide2_Profile | src/actor/npc/ac_npc_rcn_guide2.c:149 |
| 104 | TRAIN_WINDOW | ITEM | ETC_TRAIN_WINDOW | Train_Window_Profile | src/actor/ac_train_window.c:174 |
| 105 | NPC_MAJIN4 | NPC | SP_NPC_MAJIN4 | Npc_Majin4_Profile | src/actor/npc/ac_npc_majin4.c:40 |
| 106 | KAMAKURA | ITEM | KAMAKURA | Kamakura_Profile | src/actor/ac_kamakura.c:34 |
| 107 | GYOEI | CONTROL | EMPTY_NO | Gyoei_Profile | src/actor/ac_gyoei.c:18 |
| 107 | GYOEI | BG | EMPTY_NO | Dummy_Profile | src/actor/ac_gyoei_clip.c_inc:48 |
| 108 | NPC_MAJIN | NPC | SP_NPC_MAJIN | Npc_Majin_Profile | src/actor/npc/ac_npc_majin.c:32 |
| 109 | T_NPCSAO | BG | EMPTY_NO | T_NpcSao_Profile | src/actor/tool/ac_t_npc_sao.c:9 |
| 110 | EV_SONCHO | NPC | SP_NPC_EV_SONCHO | Ev_Soncho_Profile | src/actor/npc/event/ac_ev_soncho.c:21 |
| 111 | UKI | BG | ETC_UKI | Uki_Profile | src/actor/ac_uki.c:35 |
| 112 | NPC_MAJIN2 | NPC | SP_NPC_MAJIN2 | Npc_Majin2_Profile | src/actor/npc/ac_npc_majin2.c:38 |
| 113 | NORMAL_NPC | NPC | EMPTY_NO | Normal_Npc_Profile | src/actor/npc/ac_normal_npc.c:13 |
| 114 | SET_MANAGER | CONTROL | EMPTY_NO | Set_Manager_Profile | src/actor/ac_set_manager.c:269 |
| 115 | SET_NPC_MANAGER | CONTROL | EMPTY_NO | Set_Npc_Manager_Profile | src/actor/ac_set_npc_manager.c:16 |
| 116 | NPC_SHOP_MASTERSP | NPC | SP_NPC_SHOP_MASTERSP | Npc_Shop_Mastersp_Profile | src/actor/npc/ac_npc_shop_mastersp.c:70 |
| 117 | ROOM_SUNSHINE_POSTHOUSE | EFFECT | EMPTY_NO | Room_Sunshine_Posthouse_Profile | src/effect/ef_room_sunshine_posthouse.c:19 |
| 118 | ROOM_SUNSHINE_POLICE | EFFECT | EMPTY_NO | Room_Sunshine_Police_Profile | src/effect/ef_room_sunshine_police.c:18 |
| 119 | EFFECTBG | EFFECT | EMPTY_NO | Effectbg_Profile | src/actor/ac_effectbg.c:560 |
| 120 | EV_CHERRY_MANAGER | CONTROL | EMPTY_NO | Ev_Cherry_Manager_Profile | src/ev_cherry_manager.c:9 |
| 121 | EV_YOMISE | NPC | SP_NPC_EV_YOMISE | Ev_Yomise_Profile | src/actor/npc/event/ac_ev_yomise.c:27 |
| 122 | TOKYOSO_NPC0 | NPC | SP_NPC_EV_TOKYOSO_0 | Tokyoso_Npc0_Profile | src/actor/npc/ac_tokyoso_npc0.c:69 |
| 123 | TOKYOSO_NPC1 | NPC | SP_NPC_EV_TOKYOSO_1 | Tokyoso_Npc1_Profile | src/actor/npc/ac_tokyoso_npc1.c:69 |
| 124 | GOZA | ITEM | SAKURA_TABLE0 | Goza_Profile | src/actor/ac_goza.c:26 |
| 125 | RADIO | ITEM | AEROBICS_RADIO | Radio_Profile | src/actor/ac_radio.c:16 |
| 126 | YATAI | ITEM | FIREWORKS_STALL0 | Yatai_Profile | src/actor/ac_yatai.c:15 |
| 127 | TOKYOSO_CONTROL | CONTROL | EMPTY_NO | Tokyoso_Control_Profile | src/actor/ac_tokyoso_control.c:30 |
| 128 | SHOP_UMBRELLA | BG | EMPTY_NO | Shop_Umbrella_Profile | src/actor/ac_shop_umbrella.c:155 |
| 129 | GYO_RELEASE | BG | EMPTY_NO | Gyo_Release_Profile | src/actor/ac_gyo_release.c:17 |
| 130 | TUKIMI | ITEM | NEWYEAR_SHRINE0 | Tukimi_Profile | src/actor/ac_tukimi.c:15 |
| 131 | KAMAKURA_INDOOR | FG | EMPTY_NO | Kamakura_Indoor_Profile | src/actor/ac_kamakura_indoor.c:16 |
| 132 | EV_MIKO | NPC | SP_NPC_EV_MIKO | Ev_Miko_Profile | src/actor/npc/event/ac_ev_miko.c:35 |
| 133 | GYO_KAGE | BG | EMPTY_NO | Gyo_Kage_Profile | src/actor/ac_gyo_kage.c:15 |
| 134 | MIKUJI | ITEM | NEWYEAR_TABLE | Mikuji_Profile | src/actor/ac_mikuji.c:16 |
| 135 | HOUSE_GOKI | BG | EMPTY_NO | House_Goki_Profile | src/actor/ac_house_goki.c:26 |
| 136 | T_CRACKER | BG | EMPTY_NO | T_Cracker_Profile | src/actor/tool/ac_t_cracker.c:12 |
| 137 | NPC_NEEDLEWORK | NPC | SP_NPC_NEEDLEWORK0 | Npc_Needlework_Profile | src/actor/npc/ac_npc_needlework.c:178 |
| 138 | T_PISTOL | BG | EMPTY_NO | T_Pistol_Profile | src/actor/tool/ac_t_pistol.c:12 |
| 139 | T_FLAG | BG | EMPTY_NO | T_Flag_Profile | src/actor/tool/ac_t_flag.c:10 |
| 140 | T_TUMBLER | BG | EMPTY_NO | T_Tumbler_Profile | src/actor/tool/ac_t_tumbler.c:7 |
| 141 | TUKIMI_NPC0 | NPC | EMPTY_NO | Tukimi_Npc0_Profile | src/actor/npc/ac_tukimi_npc0.c:31 |
| 142 | TUKIMI_NPC1 | NPC | EMPTY_NO | Tukimi_Npc1_Profile | src/actor/npc/ac_tukimi_npc1.c:32 |
| 143 | NEEDLEWORK_SHOP | ITEM | NEEDLEWORK_SHOP | Needlework_Shop_Profile | src/actor/ac_needlework_shop.c:30 |
| 144 | COUNTDOWN_NPC0 | NPC | EMPTY_NO | Countdown_Npc0_Profile | src/actor/npc/ac_countdown_npc0.c:37 |
| 145 | COUNTDOWN_NPC1 | NPC | EMPTY_NO | Countdown_Npc1_Profile | src/actor/npc/ac_countdown_npc1.c:51 |
| 146 | TURI_NPC0 | NPC | EMPTY_NO | Turi_Npc0_Profile | src/actor/npc/ac_turi_npc0.c:21 |
| 147 | TAISOU_NPC0 | NPC | EMPTY_NO | Taisou_Npc0_Profile | src/actor/npc/ac_taisou_npc0.c:109 |
| 148 | COUNT | ITEM | NEWYEAR_COUNTDOWN0 | Count_Profile | src/actor/ac_countdown.c:22 |
| 149 | GARAGARA | FG | EMPTY_NO | Garagara_Profile | src/actor/ac_garagara.c:33 |
| 150 | TAMAIRE_NPC0 | NPC | SP_NPC_EV_TAMAIRE_0 | Tamaire_Npc0_Profile | src/actor/npc/ac_tamaire_npc0.c:18 |
| 151 | TAMAIRE_NPC1 | NPC | SP_NPC_EV_TAMAIRE_1 | Tamaire_Npc1_Profile | src/actor/npc/ac_tamaire_npc1.c:66 |
| 152 | HATUMODE_NPC0 | NPC | SP_NPC_EV_HATUMODE_0 | Hatumode_Npc0_Profile | src/actor/npc/ac_hatumode_npc0.c:14 |
| 153 | NPC_TOTAKEKE | NPC | SP_NPC_TOTAKEKE | Npc_Totakeke_Profile | src/actor/npc/ac_npc_totakeke.c:45 |
| 154 | COUNT02 | ITEM | NEWYEAR_COUNTDOWN1 | Count02_Profile | src/actor/ac_count02.c:21 |
| 155 | HATUMODE_CONTROL | CONTROL | EMPTY_NO | Hatumode_Control_Profile | src/actor/ac_hatumode_control.c:15 |
| 156 | TAMA | ITEM | SPORTSFAIR_BALLS_RED | Tama_Profile | src/actor/ac_tama.c:15 |
| 157 | KAGO | ITEM | SPORTSFAIR_BASKET_RED | Kago_Profile | src/actor/ac_kago.c:15 |
| 158 | TURI | ITEM | FISHCHECK_STAND0 | Turi_Profile | src/actor/ac_turi.c:29 |
| 159 | HOUSE_CLOCK | FG | EMPTY_NO | House_Clock_Profile | src/actor/ac_house_clock.c:154 |
| 160 | TUNAHIKI_CONTROL | CONTROL | EMPTY_NO | Tunahiki_Control_Profile | src/actor/ac_tunahiki_control.c:20 |
| 161 | TUNAHIKI_NPC0 | NPC | SP_NPC_EV_TUNAHIKI_0 | Tunahiki_Npc0_Profile | src/actor/npc/ac_tunahiki_npc0.c:69 |
| 162 | TUNAHIKI_NPC1 | NPC | SP_NPC_EV_TUNAHIKI_1 | Tunahiki_Npc1_Profile | src/actor/npc/ac_tunahiki_npc1.c:69 |
| 163 | KOINOBORI | ITEM | KOINOBORI_WINDSOCK | Koinobori_Profile | src/actor/ac_koinobori.c:19 |
| 164 | BEE | BG | EMPTY_NO | Bee_Profile | src/actor/ac_bee.c:27 |
| 165 | NAMEPLATE | ITEM | ACTOR_PROP_VILLAGER_SIGNBOARD | Nameplate_Profile | src/actor/ac_nameplate.c:12 |
| 166 | DUMP | ITEM | DUMP | Dump_Profile | src/actor/ac_dump.c:20 |
| 167 | ROPE | BG | EMPTY_NO | Rope_Profile | src/actor/ac_rope.c:13 |
| 168 | EV_DOZAEMON | NPC | SP_NPC_EV_DOZAEMON | Ev_Dozaemon_Profile | src/actor/npc/event/ac_ev_dozaemon.c:24 |
| 169 | WINDMILL | ITEM | WINDMILL0 | Windmill_Profile | src/actor/ac_windmill.c:14 |
| 170 | LOTUS | ITEM | LOTUS | Lotus_Profile | src/actor/ac_lotus.c:21 |
| 171 | ANIMAL_LOGO | BG | EMPTY_NO | Animal_Logo_Profile | src/actor/ac_animal_logo.c:69 |
| 172 | MIKANBOX | ITEM | MIKANBOX | Mikanbox_Profile | src/actor/ac_mikanbox.c:28 |
| 173 | DOUZOU | ITEM | DOUZOU | Douzou_Profile | src/actor/ac_douzou.c:14 |
| 174 | NPC_RTC | NPC | SP_NPC_RTC | Npc_Rtc_Profile | src/actor/npc/ac_npc_rtc.c:49 |
| 175 | TOUDAI | ITEM | TOUDAI | Toudai_Profile | src/actor/ac_toudai.c:17 |
| 176 | NPC_RESTART | NPC | SP_NPC_RESTART | Npc_Restart_Profile | src/actor/npc/ac_npc_restart.c:50 |
| 177 | NPC_MAJIN5 | NPC | SP_NPC_MAJIN5 | Npc_Majin5_Profile | src/actor/npc/ac_npc_majin5.c:45 |
| 178 | FUUSEN | CONTROL | EMPTY_NO | Fuusen_Profile | src/actor/ac_fuusen.c:18 |
| 179 | EV_DOKUTU | NPC | SP_NPC_EV_DOKUTU | Ev_Dokutu_Profile | src/actor/npc/event/ac_ev_dokutu.c:14 |
| 180 | DUMMY | CONTROL | EMPTY_NO | Dummy_Profile | src/actor/ac_dummy.c:10 |
| 181 | NPC_CURATOR | NPC | SP_NPC_CURATOR | Npc_Curator_Profile | src/actor/npc/ac_npc_curator.c:61 |
| 182 | MUSEUM | ITEM | MUSEUM | Museum_Profile | src/actor/ac_museum.c:20 |
| 183 | EV_GHOST | NPC | SP_NPC_EV_GHOST | Ev_Ghost_Profile | src/actor/npc/event/ac_ev_ghost.c:80 |
| 184 | MUSEUM_PICTURE | BG | EMPTY_NO | Museum_Picture_Profile | src/actor/ac_museum_picture.c:30 |
| 186 | MUSEUM_FISH | BG | EMPTY_NO | Museum_Fish_Profile | src/actor/ac_museum_fish.c:101 |
| 187 | MUSEUM_INSECT | BG | EMPTY_NO | Museum_Insect_Profile | src/actor/ac_museum_insect.c:86 |
| 188 | BRIDGE_A | ITEM | BRIDGE_A0 | Bridge_A_Profile | src/actor/ac_bridge_a.c:17 |
| 189 | ROOM_SUNSHINE_MUSEUM | EFFECT | EMPTY_NO | Room_Sunshine_Museum_Profile | src/effect/ef_room_sunshine_museum.c:26 |
| 190 | NEEDLEWORK_INDOOR | BG | EMPTY_NO | Needlework_Indoor_Profile | src/actor/ac_needlework_indoor.c:15 |
| 191 | ROOM_SUNSHINE_MINSECT | ITEM | EMPTY_NO | Room_Sunshine_Minsect_Profile | src/effect/ef_room_sunshine_minsect.c:33 |
| 192 | MUSEUM_FOSSIL | BG | EMPTY_NO | Museum_Fossil_Profile | src/actor/ac_museum_fossil.c:29 |
| 193 | MURAL | BG | EMPTY_NO | Mural_Profile | src/actor/ac_mural.c:13 |
| 194 | AC_SIGN | ITEM | EMPTY_NO | Ac_Sign_Profile | src/actor/ac_sign.c:44 |
| 195 | ANT | BG | EMPTY_NO | Ant_Profile | src/actor/ac_ant.c:21 |
| 196 | NPC_SENDO | NPC | SP_NPC_SENDO | Npc_Sendo_Profile | src/actor/npc/ac_npc_sendo.c:19 |
| 197 | FLAG | ITEM | FLAG | Flag_Profile | src/actor/ac_flag.c:32 |
| 198 | PRESENT_DEMO | CONTROL | EMPTY_NO | Present_Demo_Profile | src/actor/ac_present_demo.c:13 |
| 199 | PRESENT_NPC | NPC | EMPTY_NO | Present_Npc_Profile | src/actor/npc/ac_present_npc.c:34 |
| 200 | BOAT | ITEM | BOAT | Boat_Profile | src/actor/ac_boat.c:46 |
| 201 | BOAT_DEMO | CONTROL | EMPTY_NO | Boat_Demo_Profile | src/actor/ac_boat_demo.c:20 |
| 202 | COTTAGE_MY | ITEM | COTTAGE_MY | Cottage_My_Profile | src/actor/ac_cottage.c:46 |
| 203 | COTTAGE_NPC | ITEM | COTTAGE_NPC | Cottage_Npc_Profile | src/actor/ac_cottage.c:62 |
| 204 | EV_SONCHO2 | NPC | SP_NPC_EV_SONCHO2 | Ev_Soncho2_Profile | src/actor/npc/event/ac_ev_soncho2.c:30 |
| 205 | NPC_MASK_CAT | NPC | SP_NPC_MASK_CAT | Npc_Mask_Cat_Profile | src/actor/npc/ac_npc_mask_cat.c:38 |
| 206 | NPC_MASK_CAT2 | NPC | SP_NPC_MASK_CAT2 | Npc_Mask_Cat2_Profile | src/actor/npc/ac_npc_mask_cat2.c:96 |
| 207 | RESET_DEMO | CONTROL | EMPTY_NO | Reset_Demo_Profile | src/actor/ac_reset_demo.c:19 |
| 208 | GO_HOME_NPC | NPC | EMPTY_NO | Go_Home_Npc_Profile | src/actor/npc/ac_go_home_npc.c:14 |
| 209 | MISIN | BG | EMPTY_NO | Misin_Profile | src/actor/ac_misin.c:14 |
| 210 | LIGHTHOUSE_SWITCH | BG | EMPTY_NO | Lighthouse_Switch_Profile | src/actor/ac_lighthouse_switch.c:16 |
| 211 | MUSEUM_INDOOR | CONTROL | EMPTY_NO | Museum_Indoor_Profile | src/actor/ac_museum_indoor.c:15 |
| 212 | T_ANRIUM1 | BG | EMPTY_NO | T_Anrium1_Profile | src/actor/tool/ac_t_anrium1.c:14 |
| 213 | T_BISCUS1 | BG | EMPTY_NO | T_Biscus1_Profile | src/actor/tool/ac_t_biscus1.c:14 |
| 214 | T_BISCUS2 | BG | EMPTY_NO | T_Biscus2_Profile | src/actor/tool/ac_t_biscus2.c:14 |
| 215 | T_HASU1 | BG | EMPTY_NO | T_Hasu1_Profile | src/actor/tool/ac_t_hasu1.c:14 |
| 216 | T_HAT1 | BG | EMPTY_NO | T_Hat1_Profile | src/actor/tool/ac_t_hat1.c:14 |
| 217 | T_ZINNIA1 | BG | EMPTY_NO | T_Zinnia1_Profile | src/actor/tool/ac_t_zinnia1.c:13 |
| 218 | T_BISCUS3 | BG | EMPTY_NO | T_Biscus3_Profile | src/actor/tool/ac_t_biscus3.c:14 |
| 219 | T_BISCUS4 | BG | EMPTY_NO | T_Biscus4_Profile | src/actor/tool/ac_t_biscus4.c:14 |
| 220 | T_ZINNIA2 | BG | EMPTY_NO | T_Zinnia2_Profile | src/actor/tool/ac_t_zinnia2.c:13 |
| 221 | T_HAT2 | BG | EMPTY_NO | T_Hat2_Profile | src/actor/tool/ac_t_hat2.c:14 |
| 222 | T_HAT3 | BG | EMPTY_NO | T_Hat3_Profile | src/actor/tool/ac_t_hat3.c:14 |
| 223 | T_REI1 | BG | EMPTY_NO | T_Rei1_Profile | src/actor/tool/ac_t_rei1.c:13 |
| 224 | T_REI2 | BG | EMPTY_NO | T_Rei2_Profile | src/actor/tool/ac_t_rei2.c:13 |
| 225 | NPC_SHASHO | NPC | SP_NPC_SASHO | Npc_Shasho_Profile | src/actor/npc/ac_npc_shasho.c:59 |
| 226 | T_BAG1 | BG | EMPTY_NO | T_Bag1_Profile | src/actor/tool/ac_t_bag1.c:14 |
| 227 | T_BAG2 | BG | EMPTY_NO | T_Bag2_Profile | src/actor/tool/ac_t_bag2.c:14 |
| 228 | EV_CASTAWAY | NPC | EMPTY_NO | Ev_Castaway_Profile | src/actor/npc/event/ac_ev_castaway.c:12 |
| 229 | T_COBRA1 | BG | EMPTY_NO | T_Cobra1_Profile | src/actor/tool/ac_t_cobra1.c:14 |
| 230 | BALLOON | BG | ITM_BALLOON_START | Balloon_Profile | src/actor/ac_balloon.c:225 |
| 231 | NPC_SONCHO | NPC | SP_NPC_SONCHO | Npc_Soncho_Profile | src/actor/npc/ac_npc_soncho.c:33 |
| 232 | APRILFOOL_CONTROL | CONTROL | EMPTY_NO | Aprilfool_Control_Profile | src/actor/ac_aprilfool_control.c:11 |
| 233 | EV_MAJIN | NPC | SP_NPC_EV_MAJIN | Ev_Majin_Profile | src/actor/npc/event/ac_ev_majin.c:21 |
| 234 | HARVEST_NPC0 | NPC | EMPTY_NO | Harvest_Npc0_Profile | src/actor/npc/ac_harvest_npc0.c:46 |
| 235 | HARVEST_NPC1 | NPC | EMPTY_NO | Harvest_Npc1_Profile | src/actor/npc/ac_harvest_npc1.c:40 |
| 236 | GROUNDHOG_CONTROL | CONTROL | EMPTY_NO | Groundhog_Control_Profile | src/actor/ac_groundhog_control.c:11 |
| 237 | EV_SPEECH_SONCHO | NPC | SP_NPC_EV_SPEECH_SONCHO | Ev_Speech_Soncho_Profile | src/actor/npc/event/ac_ev_speech_soncho.c:24 |
| 238 | GROUNDHOG_NPC0 | NPC | EMPTY_NO | Groundhog_Npc0_Profile | src/actor/npc/ac_groundhog_npc0.c:24 |
| 239 | EV_TURKEY | NPC | SP_NPC_TURKEY | Ev_Turkey_Profile | src/actor/npc/event/ac_ev_turkey.c:38 |
| 240 | GHOG | ITEM | GHOG | Ghog_Profile | src/actor/ac_ghog.c:31 |
| 241 | HTABLE | ITEM | HTABLE0 | Htable_Profile | src/actor/ac_htable.c:91 |
| 242 | NPC_HEM | NPC | SP_NPC_HEM | Npc_Hem_Profile | src/actor/npc/ac_npc_hem.c:55 |
| 243 | TENT | ITEM | TENT | Tent_Profile | src/actor/ac_tent.c:16 |
| 244 | PTERMINAL | BG | EMPTY_NO | Pterminal_Profile | src/actor/ac_pterminal.c:32 |
| 245 | MSCORE_CONTROL | CONTROL | EMPTY_NO | Mscore_Control_Profile | src/actor/ac_mscore_control.c:35 |
| 34 | NPC2 | CONTROL | EMPTY_NO | Npc2_Profile (.id field = 32, bug) | src/actor/npc/ac_npc2.c:99 |
| 185 | (NULL entry) | - | - | MAKE_ACTOR_NULL() | src/game/m_actor_dlftbls.c:442 |

---

## 4. Name ids (`mActor_name_t`) and the name table

Defined in `include/m_name_table.h`.

```c
/* include/m_name_table.h:19 */
enum {
  NAME_TYPE_ITEM0,  /* 0x0 Scenery items (trees, flowers, rocks, ...) */
  NAME_TYPE_FTR0,   /* 0x1 Furniture 0 */
  NAME_TYPE_ITEM1,  /* 0x2 Obtainable items */
  NAME_TYPE_FTR1,   /* 0x3 Furniture 1 */
  NAME_TYPE_WARP,   /* 0x4 Loading zones (DOOR0 0x4000, EXIT_DOOR 0x4080...) */
  NAME_TYPE_STRUCT, /* 0x5 Structures (NPC_HOUSE 0x50xx, STRUCTURE_START 0x5800+) */
  NAME_TYPE_PAD6,
  NAME_TYPE_PAD7,
  NAME_TYPE_ITEM2,  /* 0x8 Misc items / ETC actors (ETC_START 0x8000) */
  NAME_TYPE_ACTOR,  /* 0x9 Actors (MISC_ACTOR_START 0x9000) */
  NAME_TYPE_PROPS,  /* 0xA Props (ACTOR_PROP_START 0xA000: mailboxes, gyroids, snowmen) */
  NAME_TYPE_PADB,
  NAME_TYPE_PADC,
  NAME_TYPE_SPNPC,  /* 0xD Special NPCs (SP_NPC_START 0xD000) */
  NAME_TYPE_NPC,    /* 0xE Villager NPCs (NPC_START 0xE000) */
  NAME_TYPE_PAD15,  /* 0xF dummies (DUMMY_START 0xF000), RSV_NO 0xFFFF */
  NAME_TYPE_NUM
};
#define ITEM_NAME_GET_TYPE(n) (((n) & 0xF000) >> 12)     /* :205 */
#define ITEM_NAME_GET_CAT(n) (((n) & 0x0F00) >> 8)
#define ITEM_NAME_GET_INDEX(n) ((mActor_name_t)(n) & 0xFF)
#define NPC_HOUSE_ID_TO_NPC_ID(house) (house + 0x9000)   /* 0x50xx -> 0xE0xx (u16 wrap) */
#define NPC_ID_TO_NPC_HOUSE_ID(npc) (npc - 0x9000)
#define EMPTY_NO 0x0000                                   /* :563 */
#define RSV_NO 0xFFFF   /* reserved space, can't interact but no collision */   /* :4105 */
/* include/m_npc.h:23 */
#define mNpc_GET_IDX(npc_id) ((npc_id) & 0x0FFF)
#define mNpc_GET_TYPE(npc_id) ((npc_id) & 0xF000)
#define mNpc_IS_SPECIAL(npc_id) (mNpc_GET_TYPE(npc_id) == 0xD000)
```

Key ranges:

* `NPC_START 0xE000`. Villagers run 0xE000-0xE0EB (`NPC_NUM 236`), plus test villagers 0xE0EC and 0xE0ED (`include/m_name_table.h:3333-3607`).
* `SP_NPC_START 0xD000`. Special NPCs run from 0xD000 to `SP_NPC_EV_SUMMERCAMP_0` 0xD08F (`:3187-3331`).
* `ACTOR_PROP_START 0xA000` (`:3166-3185`):
  * `ACTOR_PROP_MAILBOX0..3` = A000-A003
  * `ACTOR_PROP_HANIWA0..3` = A004-A007 (the gyroids at the player houses)
  * `SNOWMAN0..8` = A008-A010
  * `TRAIN_DOOR` = A011
  * `ACTOR_PROP_VILLAGER_SIGNBOARD` = A012
* `ETC_START 0x8000` (`:3139-3161`): `ETC_AIRPLANE`, `ETC_BALL`, ..., `ETC_SNOWMAN_BALL_A/B` (0x800D/E), `ETC_UKI` (0x8012), and so on.
* `NPC_HOUSE_START 0x5000` .. `NPC_HOUSE_END 0x50EE` (`:3047-3050`). House id = `0x5000 + (villager_id - 0xE000)`.
* `STRUCTURE_START 0x5800` .. `STRUCTURE_END 0x5853` (`:3052-3137`). Full list in Section 7.2.
* `DUMMY_START 0xF000` (`:3609` onwards). These are "door / anchor" placeholder FG items:
  * `DUMMY_MAILBOX0..3` F001-F004
  * `DUMMY_NPC_HOUSE_000..` F005-F0F2
  * `DUMMY_HOUSE0..3` F0F3-F0F6
  * `DUMMY_SHOP0..3` F0F7-F0FA
  * `DUMMY_HANIWA0..3` F0FB-F0FE
  * `DUMMY_POST_OFFICE` F0FF (`DUMMY_NEEDLEWORK_SHOP` shares the value F0FF)
  * `DUMMY_STATION` F100
  * `DUMMY_POLICE_STATION` F101
  * `DUMMY_RESERVE` F102
  * `DUMMY_SHRINE` F103
  * `DUMMY_BROKER_SHOP` F104
  * `DUMMY_BUGGY` F105
  * `DUMMY_CAR` F106
  * `DUMMY_KAMAKURA` F107
  * ...
  * `DUMMY_MUSEUM` F120
  * `DUMMY_BRIDGE` F121
  * `DUMMY_FLAG` F122
  * `DUMMY_COTTAGE_MY` F123
  * `DUMMY_COTTAGE_NPC` F124
  * `DUMMY_GHOG` F125
  * `DUMMY_HTABLE` F126
  * `DUMMY_TENT` F127
  * `DUMMY_BOAT` F128
* Item ranges used by bugs and fish:
  * `ITM_INSECT_START 0x2D00`. `ITM_INSECT00..39` = 0x2D00-0x2D27. `ITM_SPIRIT0..4` = 0x2D28-0x2D2C (`:2722-2769`).
  * `ITM_FISH_START 0x2300`. `ITM_FISH_END` = +40 (`:2114-2155`).
* `#define ITEM_IS_INSECT(n)`, `ITEM_IS_FISH(n)`, `IS_ITEM_TREE(item)`, `IS_ITEM_ROCK(item)`, `IS_ITEM_FLOWER(item)`, `IS_ITEM_HANIWA(item)` (town gyroid furniture), `ITEM_IS_SIGNBOARD(item)`, `ITEM_IS_PLAYER_HOUSE`, `ITEM_IS_NPC_HOUSE`, `ITEM_IS_DUMMY_NPC_HOUSE` (`:219-558`).

Item-name strings: `mIN_copy_name_str(u8* str16, mActor_name_t item_no)` (`include/m_item_name.h:43`, `mIN_ITEM_NAME_LEN 16`) and `mIN_get_item_article(item_no)`.

### 4.1 Game text encoding (IMPORTANT for every name below)

All names come back as fixed-length byte arrays: `ANIMAL_NAME_LEN` = `PLAYER_NAME_LEN` = 8, and item names are 16. They are padded with `CHAR_SPACE` (32) and are **not** NUL-terminated. They use the game font encoding in `include/m_font.h:14-280`.

* The encoding matches ASCII for `0-9` (48-57), `A-Z` (65-90), `a-z` (97-122), space 32, `!` 33, `"` 34, `%` 37, `&` 38, `'` 39, `(` 40, `)` 41, `,` 44, `-` 45, `.` 46, `:` 58, `<` 60, `=` 61, `>` 62, `?` 63, `@` 64 and `_` 95.
* It differs at:
  * 0-31: accented capitals, inverted punctuation
  * 35 á, 36 â, 42 `~` (not `*`), 43 heart, 47 music note (not `/`), 59 droplet (not `;`)
  * 91 ã, 92 annoyed-face symbol, 93 ä, 94 å, 96 ç
  * 123-126 è é ê ë
  * 127 control code, 128 message tag
  * 129-255: more accents and symbols. Examples: 174 `/`, 180 `+`, 208 `;`, 209 `#`, 222 `\`, 205 newline.
* Build a 256-entry lookup table to UTF-8 from the `CHAR_*` defines, then right-trim spaces. A shared text-conversion helper is presumably specified by the dialogue/text research. Reuse it.

---

## 5. NPCs

### 5.1 NPC actor struct (`include/ac_npc.h:971`), VERBATIM

Every ACTOR_PART_NPC actor starts with `NPC_ACTOR`. This was checked across 58 NPC actor headers. Shop masters use `NPC_SHOP_COMMON_ACTOR`, whose first member is `NPC_ACTOR npc_class` (`include/ac_npc_shop_common.h:228`). `NPC_HEM_ACTOR` and `NPC_HARVEST_NPC0_ACTOR` also start with `NPC_ACTOR actor`. Villagers are `NORMAL_NPC_ACTOR { NPC_ACTOR npc_class; }` (`include/ac_normal_npc.h`).

```c
struct npc_actor_s {
    ACTOR actor_class;
    s_xyz _174;
    NpcActorInfo_c npc_info;
    aNPC_draw_info_c draw;
    aNPC_think_info_c think;
    aNPC_schedule_info_c schedule;
    aNPC_action_c action;
    aNPC_request_c request;
    f32 eye_y;
    aNPC_condition_info_c condition_info;
    aNPC_uzai_c uzai;
#ifdef TARGET_PC
    f32 uzai_step_accum;
    f32 fatigue_accum;
#endif
    aNPC_hand_c left_hand;
    aNPC_hand_c right_hand;
    aNPC_head_c head;
    xyz_t feet[aNPC_FOOT_NUM];
    mActor_proc move_proc;
    mActor_proc draw_proc;
    ACTOR* palActor;
    f32 palActorIgnoreTimer;
    aNPC_movement_c movement;
    aNPC_collision_c collision;
    aNPC_talk_info_c talk_info;
    aNPC_accessory_c accessory;
    f32 act_react_tool_timer;
    int _98C;
    int _990;
};
```

Sub-structs that matter for accessibility, VERBATIM:

```c
/* include/ac_npc.h:357 */
typedef struct npc_info_s {
    Animal_c* animal;            /* non-NULL for villagers (incl. event/mask villagers & islander) */
    mNpc_NpcList_c* list;        /* -> Common_Get(npclist[i]) (NULL for mask NPCs / specials) */
    mNPS_schedule_c* schedule;
    mNpc_EventNpc_c* event;
    mNpc_MaskNpc_c* mask;
    mActor_name_t npc_name;
} NpcActorInfo_c;

/* include/ac_npc.h:474 */
typedef struct npc_think_info_s {
    /* 0x00 */ int idx;              /* aNPC_THINK_* (enum differs under aNPC_NPC2!) */
    /* 0x04 */ u8 end_flag;
    /* 0x05 */ u8 force_call_flag;   /* villager is calling out to the player (aNPC_FORCE_CALL_*) */
    /* 0x06 */ f32 force_call_timer;
    /* 0x08 */ int force_call_msg_no;
    /* 0x0C */ u8 force_call_camera_type;
    /* 0x10 */ aNPC_THINK_PROC think_proc;
    /* 0x14 */ u32 interrupt_flags;
} aNPC_think_info_c;

/* include/ac_npc.h:693 */
typedef struct npc_action_s {
    u8 priority;
    u8 idx;          /* aNPC_ACT_* (enum differs under aNPC_NPC2!) */
    u8 step;
    u8 type;
    u8 prev_idx;
    u8 prev_step;
    f32 act_timer;
    u8 feel;
    u8 act_obj;      /* aNPC_ACT_OBJ_* (PLAYER=1, ANY_NPC=2, ..., INSECT=7, FISH=8) */
    u16 act_obj_id;
    s16 move_x;
    s16 move_z;
    aNPC_ACTION_PROC act_proc;
} aNPC_action_c;

/* include/ac_npc.h:749 */
typedef struct npc_condition_s {
    u8 hide_flg;          /* TRUE => NPC is "inside"/hidden, not visible, skip in tracker */
    u8 hide_request;
    u8 action;
    u8 talk_condition;    /* aNPC_TALK_TYPE_NONE(0)/START(1)/CONTINUE(2) */
    u8 greeting_flag;
    u8 entrance_flag;     /* aNPC_ENTRANCE_TYPE_NONE/NEARBY/AT (near a house door) */
    u16 fatigue;
    f32 feel_tim;
    int _0C;
    u32 demo_flg;
    u32 talk_demo_flg_save;
    u32 trans_demo_flg_save;
    u8 appear_flag;
    u8 appear_rotation;
    u8 pitfall_flag;      /* fell in a pitfall */
    u32 actor_state_save;
    int _24;
    int _28;
    int _2C;
    s8* friendship;       /* -> memory.friendship for current player (villagers) */
    int over_friendship;
    mActor_name_t* under_fg_p;
    int ut_x;
    int ut_z;
} aNPC_condition_info_c;

/* include/ac_npc.h:923 */
typedef struct npc_actor_talk_info_s {
    aNPC_TALK_REQUEST_PROC talk_request_proc;
    aNPC_TALK_INIT_PROC talk_init_proc;
    aNPC_TALK_END_CHECK_PROC talk_end_check_proc;
    u8 type;
    u8 default_act;
    u8 demo_code;
    u8 turn;
    s16 default_animation;
    s16 default_turn_animation;
    s16 melody_inst;
    s16 npc_voice_id;
    u8 feel;
    u8 memory;
    f32 kutipaku_timer; // frames of mouth movement animation
} aNPC_talk_info_c;
```

Think and action enums for the field `NPC` control (non-NPC2), from `include/ac_npc.h:199-213, 527-554`:

* `aNPC_THINK_*`: WAIT=0, WANDER=1, WALK_WANDER=2, GO_HOME=3, INTO_HOUSE=4, LEAVE_HOUSE=5, IN_BLOCK=6, PITFALL=7, SLEEP=8, SPECIAL=9.
* `aNPC_ACT_*`: WAIT=0, WALK=1, RUN=2, TURN=3, TURN2=4, CHASE_INSECT=5, CHASE_GYOEI=6, GREETING=7, TALK=8, INTO_HOUSE=9, LEAVE_HOUSE=10, UMB_OPEN=11, UMB_CLOSE=12, ENSOU=13 (playing an instrument), TALK2=14, REACT_TOOL=15, CLAP=16, TRANS=17, GET=18, CHANGE_CLOTH=19, PITFALL=20, REVIVE=21, SPECIAL=22.

Under NPC2 (indoor scenes), from `include/ac_npc.h:215-225, 618-637`:

* Think: WAIT=0, HIDE=1, WANDER=2, OUT_OF_ROOM=3, EXIT_WAIT=4, INTO_ROOM=5, SPECIAL=6.
* Act: WAIT=0, WALK=1, RUN=2, TURN=3, TURN2=4, TALK=5, KEITAI_ON=6, KEITAI_OFF=7, ENSOU=8, WAIT_E=9, TRANS=10, GET=11, CONTRACT=12, NOT_CONTRACT=13, NOT_CONTRACT2=14, CHANGE_CLOTH=15, SPECIAL=16.

Talk enum (`include/ac_npc.h:900`): `aNPC_TALK_TYPE_NONE`=0, `START`=1, `CONTINUE`=2. `talk_condition` is set to START in `src/actor/npc/ac_npc_talk.c_inc:518`, cleared to NONE at `:527`, and set to CONTINUE in `ac_npc_act_talk.c_inc:139/169`.

### 5.2 Villager save data (`include/m_npc.h`, `include/m_npc_personal_id.h`), VERBATIM

```c
/* include/m_npc_personal_id.h */
enum {
  mNpc_LOOKS_GIRL, // 'normal'
  mNpc_LOOKS_KO_GIRL, // 'peppy'
  mNpc_LOOKS_BOY, // 'lazy'
  mNpc_LOOKS_SPORT_MAN, // 'jock'
  mNpc_LOOKS_GRIM_MAN, // 'cranky'
  mNpc_LOOKS_NANIWA_LADY, // 'snooty'
  mNpc_LOOKS_UNSET,

  mNpc_LOOKS_NUM = mNpc_LOOKS_UNSET
};

/* sizeof(AnmPersonalID_c) == 0xE */
typedef struct animal_personal_id_s {
  /* 0x00 */ mActor_name_t npc_id; /* id */
  /* 0x02 */ u16 land_id; /* town id */
  /* 0x04 */ u8 land_name[LAND_NAME_SIZE]; /* town name */
  /* 0x0C */ u8 name_id; /* lower byte of the id */
  /* 0x0D */ u8 looks; /* internal name for personality */
} AnmPersonalID_c;

/* include/m_npc.h:141 */
/* sizeof(Anmhome_c) == 5 */
typedef struct animal_home_s {
    /* 0x00 */ u8 type_unused;
    /* 0x01 */ u8 block_x;     /* acre x position */
    /* 0x02 */ u8 block_z;     /* acre y position */
    /* 0x03 */ u8 ut_x;        /* unit x position */
    /* 0x04 */ u8 ut_z;        /* unit z position */
} Anmhome_c;

/* include/m_npc.h:200 */
/* sizeof(Animal_c) == 0x988 */
typedef struct animal_s {
    /* 0x000 */ AnmPersonalID_c id;                     /* this villager's ID */
    /* 0x010 */ Anmmem_c memories[ANIMAL_MEMORY_NUM];   /* memories of players who've spoken to this villager */
    /* 0x898 */ Anmhome_c home_info;                    /* home position info */
    /* 0x89D */ u8 catchphrase[ANIMAL_CATCHPHRASE_LEN]; /* may be called 'word_ending' */
    /* 0x8A8 */ mQst_contest_c contest_quest;           /* current contest quest information */
    /* 0x8D0 */ u8 parent_name[PLAYER_NAME_LEN];
    /* 0x8D8 */ anmuni_u anmuni;
    /* 0x8E0 */ u16 previous_land_id;
    /* 0x8E2 */ u8 mood;
    /* 0x8E3 */ u8 mood_time;
    /* 0x8E4 */ mActor_name_t cloth;  /* shirt the villager is wearing */
    /* 0x8E6 */ u16 remove_info;
    /* 0x8E8 */ u8 is_home;           /* TRUE when the villager is home, otherwise FALSE */
    /* 0x8E9 */ u8 moved_in;
    /* 0x8EA */ u8 removing; /* TRUE when the villager is leaving town, FALSE otherwise */
    /* 0x8EB */ u8 cloth_original_id;
    /* 0x8EC */ u8 umbrella_id;
    /* 0x8ED */ u8 unk_8ED;
    /* 0x8EE */ mActor_name_t present_cloth;
    /* 0x8F0 */ u8 animal_relations[ANIMAL_NUM_MAX];
    /* 0x900 */ AnmHPMail_c hp_mail[ANIMAL_HP_MAIL_NUM];
    /* 0x000 */ u8 unused[24];
} Animal_c;

/* include/m_npc.h:268 */
typedef struct npc_list_s {
    mActor_name_t name;
    mActor_name_t field_name;
    xyz_t house_position;   /* world pos of the house's FRONT-CENTER unit corner (see 5.7) */
    xyz_t position;         /* last-known world position of the villager (updated while out & on save) */
    u8 appear_flag;
    mNpc_NpcConversation_c conversation_flags;
    mQst_base_c quest_info;
    mNpc_NpcHouseData_c house_data;
    mActor_name_t reward_furniture;
} mNpc_NpcList_c;

/* include/m_npc.h:280 */
typedef struct event_npc_s {
    mActor_name_t event_id;   /* event NPC id */
    mActor_name_t texture_id; /* real NPC id which is used for texture data */
    mActor_name_t npc_id;     /* non-texture NPC id used for other NPC data */
    mActor_name_t cloth_id;   /* cloth texture id */
    u8 exists;
    u8 in_use;
    u16 _A;
} mNpc_EventNpc_c;

/* include/m_npc.h:290 */
typedef struct mask_npc_s {
    mActor_name_t mask_id;  /* 'mask' actor id */
    mActor_name_t npc_id;   /* NPC actor id whose data will be used */
    mActor_name_t cloth_id; /* cloth actor id */
    u8 exists;
    u8 in_use;
    Animal_c animal_data;   /* animal data is copied if the mask npc is a standard villager NPC */
} mNpc_MaskNpc_c;
```

Constants: `ANIMAL_NUM_MAX 15`, `ANIMAL_NAME_LEN 8`, `mNpc_ISLANDER_NO 15`, `mNpc_EVENT_NPC_NUM 5`, `mNpc_MASK_NPC_NUM 3` (`include/m_npc.h:27-39`).

An empty villager slot is detected with `mNpc_CheckFreeAnimalPersonalID(&animal->id)` (returns TRUE when free), or with `ITEM_NAME_GET_TYPE(animal->id.npc_id) != NAME_TYPE_NPC`.

How `npc_info` is wired up: `mNpc_SetNpcinfo(ACTOR*, s8 npc_info_idx)` (`src/game/m_npc.c:2838`) is called from `Actor_info_make_actor`.

* `idx` 0-14 sets `animal = &Save_Get(animals[idx])` and `list = &Common_Get(npclist[idx])`.
* `idx == -15` means the islander.
* SPNPC event ids are resolved to their real villager through `mNpc_GetSameEventNpc`.
* Mask NPCs use `mask->animal_data`.
* Otherwise `animal` is NULL.

### 5.3 Getting names (functions in `src/game/m_npc.c`)

```c
extern void mNpc_GetNpcWorldName(u8* dst, ACTOR* actor);        /* :3921  BEST: give it any actor */
extern void mNpc_GetActorWorldName(u8* dst, mActor_name_t npc_id);  /* :3897  villager or special id */
extern u8*  mNpc_GetNpcWorldNameP(mActor_name_t npc_id);       /* :3907  returns static buffer */
extern void mNpc_GetNpcWorldNameAnm(u8* dst, AnmPersonalID_c* anm_id);  /* :3850 */
extern void mNpc_GetNpcWorldNameTableNo(u8* dst, mActor_name_t npc_id); /* :3805 villager only */
extern void mNpc_LoadNpcNameString(u8* dst, u8 name_id);       /* :3774 ARAM table RESOURCE_NPC_NAME_STR_TABLE */
extern void mNpc_GetAnimalPlateName(u8* dst, xyz_t wpos);      /* :4013 name of villager whose nameplate is at wpos */
extern int  mNpc_GetNpcLooks(ACTOR* actor);                    /* :4045 personality (BOY if not a villager) */
extern int  mNpc_GetNpcSex(ACTOR* actor);                      /* :4098 mPr_SEX_MALE=0/FEMALE=1/OTHER=2 */
extern int  mNpc_GetLooks2Sex(int looks);                      /* :4076 */
extern u8*  mNpc_GetWordEnding(ACTOR* actor);                  /* catchphrase */
extern Animal_c* mNpc_GetAnimalInfoP(mActor_name_t npc_id);    /* :945  villager in town by id, or NULL */
extern int  mNpc_SearchAnimalinfo(Animal_c* animal, mActor_name_t npc_id, int count); /* :930 index or -1 */
extern mNpc_EventNpc_c* mNpc_GetSameEventNpc(mActor_name_t event_id); /* :2148 */
extern mNpc_MaskNpc_c*  mNpc_GetSameMaskNpc(mActor_name_t mask_id);   /* :2241 */
extern u8   mNpc_GetLooks(mActor_name_t npc_id);               /* :2256 default looks from npc_looks_table */
```

`mNpc_GetNpcWorldName` logic (`:3921-3975`):

1. If the actor is in the NPC part:
   * If `npc_info.animal` is set, the name comes from `animal->id`. This covers villagers, event villagers, mask villagers and the islander.
   * Otherwise it resolves the event NPC, then the mask NPC, then falls back to the actor's own `npc_id`.
2. `SP_NPC_EV_GHOST` (Wisp) shows "??????" (string 0x6D7) unless `actor->actor_specific == 1`.
3. For non-NPC actors it uses `mNpc_GetActorWorldName(actor->npc_id)`. That only works for ids in the special table.
4. Unknown ids yield the untranslated Japanese placeholder `l_no_name_npc_name` = `{0xD4,0x8E,0xA6,0x90,0x85,0x42}`. Detect this and substitute your own English fallback.

There is a 1-entry name cache (`l_npc_name_cache`, `:3821`), so calling these functions has no gameplay side effects. Still, cache names per `npc_id` in the accessibility layer rather than calling them for every NPC every frame.

Special-NPC name table: `l_sp_actor_name[]` (`src/game/m_npc.c:32-153`) maps id to `{sex, ROM string no, sound}`.

| ids | Character | String no |
|---|---|---|
| SHOP_MASTER D008, SHOP_MASTERSP D01E, SHOP_MASTERSP_2..4 D03A-D03C, CONV_MASTER D009, SUPER_MASTER D00A, DEPART_MASTER D00B, RCN_GUIDE D014-D017, RCN_GUIDE2 D019-D01C | Tom Nook | 0x205 |
| BROKER D001, EV_BROKER2 D013, EV_YOMISE D02C, EV_YOMISE2 D039 | Redd | 0x206 |
| GYPSY D00C, EV_MIKO D03D | Katrina | 0x207 |
| CARPETPEDDLER D006 | Saharah | 0x208 |
| ARTIST D000 | Wendell | 0x209 |
| SANTA D00F | Jingle | 0x20A |
| DESIGNER D002 | Gracie | 0x20B |
| KABUPEDDLER D007 | Joan | 0x20C |
| POST_GIRL D003 | Pelly | 0x20D |
| POST_GIRL2 D012 | Phyllis | 0x20E |
| POST_MAN D011 | Pete | 0x20F |
| POLICE D00D, EV_TAISOU_0 D04E | Copper | 0x210 |
| POLICE2 D010 | Booker | 0x6D9 |
| STATION_MASTER D00E | Porter | 0x211 |
| HALLOWEEN D025 | Jack | 0x212 |
| ACTOR_PROP_HANIWA0..3 A004-A007 | Gyroid | 0x213 |
| P_SEL D018, TOTAKEKE D05D, RTC D066 | K.K. Slider | 0x214 |
| GUIDE D004, GUIDE2 D005 | Rover | 0x215 |
| ANGLER D01D | Chip | 0x216 |
| MAMEDANUKI0 D026 | Timmy | 0x217 |
| MAMEDANUKI1 D037 | Tommy | 0x218 |
| MAJIN D03E, MAJIN2 D065, MAJIN3 D068, MAJIN4 D069, MAJIN5 D06B, MAJIN_D07C, MAJIN_D07D, MAJIN_D080, EV_MAJIN D081 | Mr. Resetti | 0x4E0 |
| MAJIN_BROTHER D07E | Don Resetti | 0x6D8 |
| EV_DOZAEMON D064 | Gulliver | 0x4E1 |
| ETC_SNOWMAN_BALL_A/B, SNOWMAN0..8 | Snowman | 0x4E2 |
| EV_SONCHO D06E, EV_SONCHO2 D074, SONCHO_D078, SONCHO_D079, SONCHO D07F, EV_SPEECH_SONCHO D087 | Tortimer | 0x4E3 |
| CURATOR D06D | Blathers | 0x4E4 |
| NEEDLEWORK0 D070 | Mabel | 0x4E5 |
| NEEDLEWORK1 D071 | Sable | 0x4E6 |
| SENDO D072 | Kapp'n | 0x4E7 |
| EV_GHOST D06F | Wisp | 0x4E8 |
| MASK_CAT D075, MASK_CAT2 D076 | Blanca | 0x4E9 |
| TURKEY D08D | Franklin | 0x6DA |
| HEM D08E | Farley | 0x6DB |

**Not in that table**, so they fall back to the garbage placeholder. Provide English fallbacks for these:

* `SP_NPC_P_SEL2` D01F (player-select narrator; invisible model)
* `SP_NPC_SLEEP_OBABA` D038 (intro-demo character, appears in `src/data/field/mvactor/start_demo*.c`)
* `SP_NPC_ENGINEER` D067 (train engineer, `ac_train0_move.c_inc`)
* `SP_NPC_RESTART` D06A (save/restart narrator, `src/game/m_scene.c:354`)
* `SP_NPC_EV_DOKUTU` D06C (unidentified event)
* `SP_NPC_PRESENT_NPC` D073 (a villager visiting with a present; may resolve via npc_info)
* `SP_NPC_GO_HONE_NPC` D077
* `SP_NPC_SASHO` D07A (conductor, `ac_npc_shasho.c`)
* `SP_NPC_CASTAWAY` D07B
* `SP_NPC_EV_SUMMERCAMP_0` D08F

Event-villager ids (D020-D024 Halloween, D027-D02B fireworks, D02D-D031 foot race, D032-D036 cherry blossom, D03F-D043 moon viewing, D044-D048 countdown, D049-D04D fishing tourney, D04F-D052 aerobics, D053-D057 ball toss, D058-D05C New Year shrine, D05E igloo, D05F-D063 tug of war, D082-D086 harvest, D088-D08C groundhog) are registered event NPCs. Their real villager is `mNpc_GetSameEventNpc(id)->npc_id`, and `mNpc_GetNpcWorldName` already resolves them. Caveat: on Halloween the costumed villagers are meant to be anonymous in-game. Consider announcing "costumed villager" rather than the name.

Which actor profile each SP id spawns as: `event_npc_profile_table[]` in `src/actor/npc/ac_npc_ctrl.c_inc:295`. Indexed by `id - SP_NPC_START`, it is used by `aNPC_setupActor_proc` (`:292`). Villagers (`NAME_TYPE_NPC`) always spawn as `mAc_PROFILE_NORMAL_NPC` (113).

Dynamic id substitutions at spawn (`ac_npc_ctrl.c_inc:468-499`):

* `SP_NPC_POST_GIRL` becomes `SP_NPC_POST_GIRL2` (Phyllis) when `Common_Get(post_girl_npc_type) == 1`. This is the night shift.
* Shop masters become `RCN_GUIDE2+n` during the first-job tutorial.
* Shop masters become `SHOP_MASTERSP*` on raffle (fukubiki) days.

### 5.4 Villager vs special classification (recommended)

```c
typedef enum { ACC_NPC_VILLAGER, ACC_NPC_SPECIAL, ACC_NPC_EVENT_VILLAGER } AccNpcKind;

static AccNpcKind acc_npc_kind(ACTOR* a) {
    NPC_ACTOR* n = (NPC_ACTOR*)a;                 /* only if a->part == ACTOR_PART_NPC */
    int t = ITEM_NAME_GET_TYPE(a->npc_id);
    if (t == NAME_TYPE_NPC) return ACC_NPC_VILLAGER;                 /* 0xE0xx, profile NORMAL_NPC */
    if (n->npc_info.animal != NULL) return ACC_NPC_EVENT_VILLAGER;   /* SPNPC id but backed by Animal_c */
    return ACC_NPC_SPECIAL;                                          /* Nook, Pelly, K.K., visitors... */
}
```

"Real" villager id: `n->npc_info.animal ? n->npc_info.animal->id.npc_id : a->npc_id`.

To find a villager's slot index i: `mNpc_SearchAnimalinfo(Save_Get(animals), id, ANIMAL_NUM_MAX)`. Alternatively use pointer arithmetic: `n->npc_info.animal - Save_Get(animals)` when the pointer falls within that array.

### 5.5 Personality names

`looks` values:

* 0 = Normal (`GIRL`)
* 1 = Peppy (`KO_GIRL`)
* 2 = Lazy (`BOY`)
* 3 = Jock (`SPORT_MAN`)
* 4 = Cranky (`GRIM_MAN`)
* 5 = Snooty (`NANIWA_LADY`)
* 6 = unset

The default per villager is `npc_looks_table[NPC_NUM+2]` (`src/game/m_name_table.c:25`). The live value is `animal->id.looks`.

Sex comes from personality: GIRL, KO_GIRL and NANIWA_LADY are female; BOY, SPORT_MAN and GRIM_MAN are male (`mNpc_GetLooks2Sex`).

### 5.6 Species (no game API, so derive it)

`npc_draw_data_tbl[]` (`src/data/npc/npc_draw_data.c:5304`) has one entry per character.

* The index for villager `id` is `id - 0xE000`.
* The index for special `id` is `238 + (id - 0xD000)`.
* Event NPCs resolve through their texture id (`aNPC_get_draw_data_idx`, `src/actor/npc/ac_npc_ctrl.c_inc:154`).
* Each entry's `model_skeleton` is `&cKF_bs_r_<species>_1`.

Extracted mapping for villager index (`id - 0xE000`), verified against the names in `m_name_table.h` (Alfonso 60 = alligator, Biskit 63 = dog, Octavian 134 = octopus, Ankha 234 = cat):

```
  0- 12 cat        13- 17 anteater(ant)  18- 26 bear(bea)     27- 36 bird(brd)
 37- 38 bull(bul)  39- 46 chicken(chn)   47- 55 cub(cbr)      56- 59 cow
 60- 62 alligator(crd) 63- 69 dog        70- 75 duck(duk)     76- 78 elephant(elp)
 79- 90 frog(flg)  91- 96 goat(goa)      97-100 gorilla(gor) 101-103 hippo(hip)
104-110 horse(hrs) 111-116 kangaroo(kgr) 117-121 koala(kal)  122-124 lion(lon)
125-133 mouse(mus) 134 octopus(oct)      135-138 ostrich(ost) 139-143 eagle(pbr)
144-150 penguin(pgn) 151-160 pig         161-169 rabbit(rbt) 170-172 rhino(rhn)
173 sheep(shp)     174-181 squirrel(squ) 182-184 tiger(tig)  185-187 wolf(wol)
-- late additions (not grouped) --
188 duck 189 duck 190 wolf 191 rhino 192 bull 193 bull 194 hippo 195 elephant 196 dog 197 dog
198 hippo 199 hippo 200 hippo 201 squirrel 202 squirrel 203 elephant 204 elephant 205 alligator
206 rabbit 207 sheep 208 sheep 209 wolf 210 duck 211 duck 212 sheep 213 sheep 214 sheep 215 dog
216 duck 217 rabbit 218 squirrel 219 frog 220 lion 221 penguin 222 elephant 223 bird 224 wolf
225 mouse 226 horse 227 chicken 228 koala 229 gorilla 230 tiger 231 cub 232 cub 233 pig
234 cat 235 cat 236 chicken(test0) 237 chicken(test1)
```

Special characters' skeletons, for reference: 238 Wendell = walrus (wls), 239 Redd = fox, 240 Gracie = giraffe (grf), 241 Pelly = pelican (pga), 242/243 Rover = cat (xct), 244 Saharah = camel (cml), 245 Joan = boar (boa), 246-249 Nook = raccoon (rcn, rcc, rcs, rcd), 250 Katrina = panther (bpt), 252 Porter = monkey (mnk), 256 Phyllis (pgb), 347 Blathers = owl, 348 Tortimer = turtle (ttl), 349 Wisp = ghost (gst), 350/351 Mabel and Sable = hedgehog (hgh/hgs), 380 Farley (hem).

Recommendation: hard-code a `static const char* k_villager_species[238]` from the ranges above.

### 5.7 Villager house location

Per villager in town (`Save_Get(animals[i]).home_info`), established by `mNpc_BuildHouseBeforeFieldct` (`src/game/m_npc.c:2648`) and its callers (`:2749-2754`, `:3731`):

* `home_info.block_x/z` are **full** block coordinates (FG block + 1). `0xFF` means homeless.
* The house is a 3x3 footprint centred on the **anchor** unit `(ut_x, ut_z - 1)`.
  * `home_info.ut_x` = anchor x.
  * `home_info.ut_z` = anchor z + 1, the front (south) row of the house.
  * The nameplate (`ACTOR_PROP_VILLAGER_SIGNBOARD`) is at `(ut_x - 1, ut_z)`. That is why `mNpc_GetAnimalPlateName` does `ut_x++`.
* World centre of the house anchor:

  ```
  hx = home.block_x*640 + home.ut_x*40 + 20
  hz = home.block_z*640 + (home.ut_z-1)*40 + 20
  ```

* The door is on the south face. The doorstep where the player must stand facing north (angle about 0x8000) is anchor + 2 units in +z = `(hx, hz + 80)`. The house actor reserves this unit (`change_FGUnit`, `src/actor/ac_house_move.c_inc:5-11`: `pos.z += 2 * mFI_UT_WORLDSIZE_Z_F`).
* The exit spawn point after leaving is `(home.x, home.z + 60)` (`aHUS_rewrite_out_data`, `:205-231`).
* `Common_Get(npclist[i]).house_position` = `block*640 + ut*40` of `(ut_x, ut_z)`. That is the **corner** of the front-centre unit (`mNpc_SetNpcList`, `src/game/m_npc.c:2799-2834`; `mFI_UtNum2PosXZInBk` multiplies by 40 without adding a half unit).
* Islander: `Save_Get(island).animal.home_info` points at `COTTAGE_NPC` on the island (`src/game/m_npc.c:5130-5150`).

To enter: the player faces the anchor, `player->item_in_front == DUMMY_NPC_HOUSE_000 + (house_id - NPC_HOUSE_START)` (`include/m_player.h:2306`; check at `src/actor/ac_house_move.c_inc:258-288`), and presses A.

### 5.8 Is the villager at home, asleep, or out? Where is an absent villager?

* `Save_Get(animals[i]).is_home` is TRUE when at home.
* Schedule: `mNPS_get_schedule_area(&animal->id)->current_type` (`include/m_npc_schedule.h`). On an actor, use `npc->npc_info.schedule->current_type`.
  * Values (`include/m_npc_schedule_h.h`): `mNPS_SCHED_FIELD`=0 (in home acre), `IN_HOUSE`=1, `SLEEP`=2, `STAND`=3, `WANDER`=4 (around town), `WALK_WANDER`=5, `SPECIAL`=6.
* `Common_Get(npclist[i]).position` is the last-known world position. It is updated by `mNpc_RenewalSetNpc` on save (`src/game/m_npc.c:2987`), by the NPC save proc (`src/actor/npc/ac_npc_save.c_inc:72-89`), and by the set-NPC manager for off-screen walks (`src/actor/ac_set_npc_manager.c:618, 976`). Use `mFI_Wpos2BlockNum` on it to say "Bob is probably in acre C-3".
* Walking villagers: `Common_Get(npc_walk).info[]` (`include/m_npc_walk.h`). `mNpcW_info_c { AnmPersonalID_c id; int idx; u8 status; u8 goal_type; u8 goal_block_x, goal_block_z; ... }`.
  * status: NONE=0, WALKING=1, STAY_IN_BLOCK=2, ARRIVE=3.
  * goal_type: SHRINE=0, HOME=1, ALONE=2, MY_HOME=3.
* The house actor's knock message (`aHUS_set_talk_info_check_player`, `src/actor/ac_house_move.c_inc:234`) uses arg0_f==2 for "sleeping" and otherwise "not in right now".

### 5.9 Is this NPC visible, and is it talking?

* **Hidden NPCs remain in the actor list.** For example, a villager whose schedule is IN_HOUSE has its actor in the field with `condition_info.hide_flg == TRUE` (`src/actor/npc/ac_npc_move.c_inc:717-731`, `ac_npc_schedule.c_inc:9-15`). The tracker must skip `hide_flg == TRUE`. Also skip `actor_class.state_bitfield & ACTOR_STATE_INVISIBLE`.
* Talking to the player:
  * Global: `ACTOR* mDemo_Get_talk_actor(void)` (`src/game/m_demo.c:36`) returns the actor in the current talk demo, or NULL.
  * `int mDemo_Get_Talk_Actors(ACTOR** speaker, ACTOR** listener)` (`:80`).
  * `mDemo_Check(int type, ACTOR*)` (`:1009`), with the macro `mDemo_IS_ACTOR_TALKING(a)` (`include/m_demo.h:211`) for type `mDemo_TYPE_TALK` (7) or `mDemo_TYPE_SPEAK` (8).
  * Per NPC: `npc->condition_info.talk_condition != aNPC_TALK_TYPE_NONE`.
  * Hook idea: when `mDemo_Get_talk_actor()` changes from NULL to an NPC actor, speak `"<Name>, <species>, <personality>"` before the dialogue text.
* Calling out to the player: `npc->think.force_call_flag` (`aNPC_FORCE_CALL_NONE`=0, `REQUEST`, `SET`, `START`). This is a villager running up to talk. Announce it.
* Talk range: `actor->talk_distance` (default 55.0f from `Actor_ct`, `src/game/m_actor.c:168`; the gyroid uses 43). The player must face the NPC.
* Hand item: `npc->right_hand.item` and `left_hand.item` (an `mActor_name_t`). `item_type` is `aNPC_ITEM_TYPE_*` (UMBRELLA=1, KEITAI=2, ...).

---

## 6. Bugs, fish, bees, balloons

### 6.1 Insect control actor (`src/actor/ac_insect.c`, `include/ac_insect_h.h`)

* Profile `mAc_PROFILE_INSECT` (59), part **CONTROL** (`src/actor/ac_insect.c:32`).
* The controller is created as a ctrl actor for field scenes. `aINS_ctrlActor` is file-static, so find it through the actor list.
* The bugs are **not** actors in the lists. They are 9 embedded `aINS_INSECT_ACTOR` slots, each starting with a `TOOLS_ACTOR`, which starts with an `ACTOR`.
  * Slots 0-7 are normal spawns (`aINS_MAKE_NEW`).
  * Slot 8 is reserved for "existing" bugs released from the player's pocket (`aINS_MAKE_EXIST`, `aINS_INIT_RELEASE`) (`src/actor/ac_insect_clip.c_inc:179-199`).

```c
/* include/ac_insect_h.h:13 */
#define aINS_ACTOR_NUM 9
#define aINS_MAX_STRESS_DIST (3 * mFI_UNIT_BASE_SIZE_F)
#define aINS_PATIENCE_STEP 0.5f

/* include/ac_insect_h.h:175  (VERBATIM)  sizeof == 0x288 */
typedef struct insect_actor_s {
    TOOLS_ACTOR tools_actor; /* why tools actor? */
    int exist_flag;
    int type;
    aINS_MOVE_PROC move_proc;
    int action;
    aINS_ACTION_PROC action_proc;
    f32 _1E0;
    f32 _1E4;
    f32 speed_step;
    f32 target_speed;
    f32 patience;
    ClObjPipe_c col_pipe;
    f32 bg_range;
    f32 bg_height;
    int bg_type;
    mActor_name_t item;
    struct {
        u8 destruct : 1;
        u8 bit_1 : 1;
        u8 bit_2 : 1;
        u8 bit_3 : 1;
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

    /* Dynamic for each insect actor type */
    int s32_work0;
    int s32_work1;
    int s32_work2;
    int s32_work3;

    f32 f32_work0;
    f32 f32_work1;
    f32 f32_work2;
    f32 f32_work3;

    int _254;
    f32 _258;
    int alpha0;
    int alpha1;
    int alpha2;
    s16 ut_x;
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

/* include/ac_tools.h:82 */
typedef struct tools_s {
    /* 0x000 */ ACTOR actor_class;
    /* 0x174 */ int tool_name;
    /* 0x178 */ MtxF matrix_work;
    /* 0x1B8 */ int init_matrix;
    /* 0x1BC */ int unk1BC;
    /* 0x1C0 */ int work0;
    /* 0x1C4 */ int work1;
    /* 0x1C8 */ int work2;
} TOOLS_ACTOR;
```

Insect type enum (VERBATIM, `include/ac_insect_h.h:17`):

```c
enum insect_type {
    aINS_INSECT_TYPE_COMMON_BUTTERFLY,   /* 0 */
    aINS_INSECT_TYPE_YELLOW_BUTTERFLY,   /* 1 */
    aINS_INSECT_TYPE_TIGER_BUTTERFLY,    /* 2 */
    aINS_INSECT_TYPE_PURPLE_BUTTERFLY,   /* 3 */
    aINS_INSECT_TYPE_ROBUST_CICADA,      /* 4 */
    aINS_INSECT_TYPE_WALKER_CICADA,      /* 5 */
    aINS_INSECT_TYPE_EVENING_CICADA,     /* 6 */
    aINS_INSECT_TYPE_BROWN_CICADA,       /* 7 */
    aINS_INSECT_TYPE_BEE,                /* 8 */
    aINS_INSECT_TYPE_COMMON_DRAGONFLY,   /* 9 */
    aINS_INSECT_TYPE_RED_DRAGONFLY,      /* 10 */
    aINS_INSECT_TYPE_DARNER_DRAGONFLY,   /* 11 */
    aINS_INSECT_TYPE_BANDED_DRAGONFLY,   /* 12 */
    aINS_INSECT_TYPE_LONG_LOCUST,        /* 13 */
    aINS_INSECT_TYPE_MIGRATORY_LOCUST,   /* 14 */
    aINS_INSECT_TYPE_CRICKET,            /* 15 */
    aINS_INSECT_TYPE_GRASSHOPPER,        /* 16 */
    aINS_INSECT_TYPE_BELL_CRICKET,       /* 17 */
    aINS_INSECT_TYPE_PINE_CRICKET,       /* 18 */
    aINS_INSECT_TYPE_DRONE_BEETLE,       /* 19 */
    aINS_INSECT_TYPE_DYNASTID_BEETLE,    /* 20 */
    aINS_INSECT_TYPE_FLAT_STAG_BEETLE,   /* 21 */
    aINS_INSECT_TYPE_JEWEL_BEETLE,       /* 22 */
    aINS_INSECT_TYPE_LONGHORN_BEETLE,    /* 23 */
    aINS_INSECT_TYPE_LADYBUG,            /* 24 */
    aINS_INSECT_TYPE_SPOTTED_LADYBUG,    /* 25 */
    aINS_INSECT_TYPE_MANTIS,             /* 26 */
    aINS_INSECT_TYPE_FIREFLY,            /* 27 */
    aINS_INSECT_TYPE_COCKROACH,          /* 28 */
    aINS_INSECT_TYPE_SAW_STAG_BEETLE,    /* 29 */
    aINS_INSECT_TYPE_MOUNTAIN_BEETLE,    /* 30 */
    aINS_INSECT_TYPE_GIANT_BEETLE,       /* 31 */
    aINS_INSECT_TYPE_SNAIL,              /* 32 */
    aINS_INSECT_TYPE_MOLE_CRICKET,       /* 33 */
    aINS_INSECT_TYPE_POND_SKATER,        /* 34 */
    aINS_INSECT_TYPE_BAGWORM,            /* 35 */
    aINS_INSECT_TYPE_PILL_BUG,           /* 36 */
    aINS_INSECT_TYPE_SPIDER,             /* 37 */
    aINS_INSECT_TYPE_ANT,                /* 38 */
    aINS_INSECT_TYPE_MOSQUITO,           /* 39 */
    aINS_INSECT_TYPE_NUM,                /* 40 */

    aINS_INSECT_TYPE_SPIRIT = aINS_INSECT_TYPE_NUM, /* 40  Wisp's spirit (hitodama) */
    aINS_INSECT_TYPE_NONE,               /* 41 */
    aINS_INSECT_TYPE_EXTENDED_NUM
};
```

* Item id: each type's init sets `insect->item = ITM_INSECT00 + type` (for example `src/actor/ac_ins_chou.c:45-51`, `ac_ins_batta.c:36-51`). The spirit is in the `ITM_SPIRIT*` range. For a localized name use `mIN_copy_name_str(buf16, insect->item)`, or `ITM_INSECT_START + type` for types 0-39.
* Behaviour program per type is `aINS_program_type[]` (`src/actor/ac_insect_data.c_inc:538`):
  * CHOU (butterflies 0-3)
  * SEMI (cicadas 4-7 **and bee 8**)
  * TONBO (9-12)
  * BATTA (13-18)
  * KABUTO (19-23, 29-31)
  * TENTOU (24-26, 32)
  * HOTARU (27)
  * GOKI (28)
  * KERA (33)
  * AMENBO (34)
  * MINO (35, 37)
  * DANGO (36, 38)
  * KA (39)
  * HITODAMA (40)
* Fleeing: every program's `action` enum begins with `AVOID` = 0 (scared away, flying or running off) and `LET_ESCAPE` = 1 (released by the player). The exception is TENTOU (ladybug/mantis/snail program, `src/actor/ac_ins_tentou.c:16`): AVOID=0, AVOID_MAIMAI=1, LET_ESCAPE=2, LET_ESCAPE_MAIMAI=3, MOVE=4, WAIT=5. The other states, per file:
  * chou (`ac_ins_chou.c:9`): AVOID, LET_ESCAPE, FLY, LANDING, HOVER, REST
  * batta (`:9`): AVOID, LET_ESCAPE, CHANGE_DIRECTION, WAIT, JUMP, DROWN
  * tonbo (`:15`): AVOID, LET_ESCAPE, FLY, ONIYANMA_FLY, WAIT, TOUCH_WATER, TOUCH_WATER_REVERSE, HOVER_WAIT_ON_WATER, FLY_ON_NOTICE, REST_ON_NOTICE
  * semi (`:16`): AVOID, LET_ESCAPE, WAIT
  * kabuto (`:20`): AVOID, LET_ESCAPE, WAIT
  * goki (`:16`): AVOID, LET_ESCAPE, WAIT_ON_FLOWER, MOVE_ON_FLOWER, WAIT_ON_TREE, MOVE_ON_TREE, WAIT_ON_ITEM, MOVE_ON_ITEM
  * hotaru (`:26`): AVOID, LET_ESCAPE, FLY
  * hitodama (`:8`): AVOID, LET_ESCAPE, FLY
  * amenbo (`:8`): WAIT, LET_ESCAPE, MOVE, REST. This one starts with WAIT, not AVOID.
  * ka (`:8`): AVOID, LET_ESCAPE, FLY, SEARCH, ATTACK_WAIT, ATTACK. The mosquito bites the player.
  * dango (`:9`): AVOID, LET_ESCAPE, STOP, HIDE, APPEAR, DIVE, DROWN, RETIRE
  * kera (`:23`): AVOID, LET_ESCAPE, HIDE, APPEAR, DIVE, DROWN, DUG
  * mino (`:28`): AVOID, LET_ESCAPE, HIDE, APPEAR, APPEAR_STOP, WAIT, DISAPPEAR, DIVE, DROWN, FALL
* `patience` runs from 0 to 100 and rises with "stress" when the player, NPCs or BG actors come close and move fast (`aINS_calc_patience`, `src/actor/ac_insect_move.c_inc:181-197`). Butterflies flee at patience > 90 (`ac_ins_chou.c:436-444`). It is a good "you are spooking it" meter: beep pitch could follow patience.
* Catch range (`aINS_get_catch_range`, `ac_insect_move.c_inc:310-345`): 24 units for common and yellow butterflies, 8 by default. Cicadas, beetles and the bee need the player within 90 degrees of the insect's facing. The cockroach needs `flag == 4`.
* Life: despawned when off screen and more than 600 units away in another acre, or when `life_time` runs out (216000 frames). The slot clears through `aINS_destruct` (sets `exist_flag = FALSE`).
* Net-caught bug: `(ACTOR*)mPlib_Get_item_net_catch_label() == (ACTOR*)insect` (`include/m_player_lib.h:143`).
* An embedded slot's `actor_class.part` stays 0 and `actor_class.id == mAc_PROFILE_INSECT`. Do not pass it to `mNpc_*` functions.

Enumeration:

```c
#include "ac_insect_h.h"
ACTOR* c = Actor_info_name_search(&play->actor_info, mAc_PROFILE_INSECT, ACTOR_PART_CONTROL);
if (c && c->ct_proc == NULL) {
    aINS_CTRL_ACTOR* ctrl = (aINS_CTRL_ACTOR*)c;
    for (int i = 0; i < aINS_ACTOR_NUM; i++) {
        aINS_INSECT_ACTOR* ins = &ctrl->insect_actor[i];
        if (ins->exist_flag != TRUE) continue;
        ACTOR* ia = &ins->tools_actor.actor_class;
        /* ins->type, ins->item, ia->world.position, ins->action (0=fleeing for most),
           ins->patience, ia->player_distance_xz (set by aINS_set_player_info) */
    }
}
```

Built-in helper: `CLIP(insect_clip)->search_near_insect_proc(x, z, game)` returns the nearest insect or ant to an xz point. It may return an ANT actor.

### 6.2 Ants, house cockroaches, bee swarm

* **Ant**: `mAc_PROFILE_ANT` (195), part **BG**, `ANT_ACTOR { ACTOR actor_class; aANT_ACT_PROC act_proc; int action; f32 alpha; ACTOR* insect_actor; f32 disappear_counter; mActor_name_t* below_fg_p; }` (`include/ac_ant.h`). It appears on candy (`ITM_FOOD_CANDY`) or spoiled turnips (`ITM_KABU_SPOILED`) (`src/actor/ac_ant.c:39`). Catchable; treat it as a bug of type ANT (38).
* **House cockroach**: `mAc_PROFILE_HOUSE_GOKI` (135), part BG, inside the player's house (`src/actor/ac_house_goki.c:26`).
* **Bee swarm (wasps)**: `mAc_PROFILE_BEE` (164), part **BG** (`src/actor/ac_bee.c:27`). It spawns when the player shakes a bee tree (`IS_ITEM_BEE_TREE`).
  * Action enum (`ac_bee.c:11`): `aBEE_ACT_APPEAR`=0, `FLY`=1, `CAUGHT`=2, `ATTACK_WAIT`=3, `ATTACK`=4, `DISAPPEAR`=5.
  * Struct (`include/ac_bee.h`): `{ ACTOR actor_class; mActor_proc action_proc; int action; ... f32 speed; ... ACTOR* insect_actor; f32 disappear_timer; }`.
  * Recommend an urgent ALERT cue plus "Bees!" with direction on spawn, and continuous panning while action is FLY or ATTACK_WAIT.

### 6.3 Fish shadows (`src/actor/ac_gyoei*.c*`, `include/ac_gyoei.h`)

* Profile `mAc_PROFILE_GYOEI` (107), part **CONTROL** (`src/actor/ac_gyoei.c:18`).
* There are **only 2 shadows at a time** (`aGYO_MAX_GYOEI 2`). They are embedded `aGYO_CTRL_ACTOR` slots, not list actors.
* `CLIP(gyo_clip)` is set while the controller exists (`ac_gyoei_clip.c_inc:252`).

```c
/* include/ac_gyoei.h:10 */
#define aGYO_MAX_GYOEI 2
#define aGYO_EXIST_MAX 4

/* include/ac_gyoei.h:112  (VERBATIM) sizeof == 0x254 */
struct gyo_ctrl_actor_s {
    /* 0x000 */ TOOLS_ACTOR tools_class;
    /* 0x1CC */ ACTOR* linked_actor; /* Generally UKI_ACTOR */
    /* 0x1D0 */ int exist;
    /* 0x1D4 */ int draw_type;
    /* 0x1D8 */ int gyo_type;
    /* 0x1DC */ s16 size_type;
    /* 0x1E0 */ int action;
    /* 0x1E4 */ aGYO_ACT_PROC act_proc;
    /* 0x1E8 */ int anim_frame;
    /* 0x1EC */ f32 speed_step;
    /* 0x1F0 */ f32 speed;
    /* 0x1F4 */ f32 range;
    /* 0x1F8 */ int _1F8;
    /* 0x1FC */ ClObjPipe_c col_pipe;
    /* 0x218 */ int work0;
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
    /* 0x23E */ s16 touch_counter;
    /* 0x240 */ u16 gyo_flags;
    /* 0x242 */ u8 swim_flag;
    /* 0x243 */ u8 escape_flag;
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

Fish type (VERBATIM, `include/ac_gyoei.h:37`). The fish item is `ITM_FISH_START + gyo_type` (`aGTT_fish_make_actor`, `src/actor/ac_gyo_test.c:169-182`), and `mNT_FishIdx2FishItemNo(idx)` (`src/game/m_name_table.c:203`) does the same thing.

```c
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
    /* non-fish fish */
    aGYO_TYPE_WHALE = aGYO_TYPE_NUM, /* 40 */
    aGYO_TYPE_EMPTY_CAN,         /* 41 */
    aGYO_TYPE_BOOT,              /* 42 */
    aGYO_TYPE_OLD_TIRE,          /* 43 */
    aGYO_TYPE_SALMON2,           /* 44 (converted to SALMON on setup) */
    aGYO_TYPE_EXTENDED_NUM
};
#define aGYO_IS_FISH_TRASH(type) ((type) >= aGYO_TYPE_EMPTY_CAN && (type) <= aGYO_TYPE_OLD_TIRE)

enum {   /* shadow size */
    aGYO_SIZE_XXS, aGYO_SIZE_XS, aGYO_SIZE_S, aGYO_SIZE_M, aGYO_SIZE_L, aGYO_SIZE_XL, aGYO_SIZE_XXL,
    aGYO_SIZE_WHALE, aGYO_SIZE_NUM
};
```

* `size_type` is set from `gyoei_type[gyo_type].size` in `aGTT_actor_init` (`src/actor/ac_gyo_test.c:75`), using the table `src/actor/ac_gyoei_type.c_inc:8-55`. That table also has `search_area` and `bite_time` per type. In-game the player sees only the shadow size, so announce **size** by default ("large fish shadow") and offer species only as an optional cheat.
* About 1 in 20 bites becomes trash (can, boot or tire) by `gomi[size_type]`, if the player has a free pocket slot (`ac_gyo_test.c:589-598`). This rewrites `gyo_type`.
* Behaviour programs:
  * `aGTT_*` (`ac_gyo_test.c:7-18`) is used for most fish. Actions: SWIM=0, WAIT=1, ESCAPE=2, NEAR=3 (approaching the bobber), TOUCH=4 (nibbling), BITE=5, COMEBACK=6 (reeled in).
  * `aGKK_*` (`ac_gyo_kaseki.c:7-20`) is used for COELACANTH, JELLYFISH, SEA_BASS, RED_SNAPPER, BARRED_KNIFEJAW, WHALE and SALMON2 (`ac_gyoei_clip.c_inc:105-122`). Actions: SWIM=0, SWIM2=1, SWIM3=2, SWIM4=3, WAIT=4, WAIT_MONSTER=5, ESCAPE=6, NEAR=7, TOUCH=8, BITE=9, COMEBACK=10.
  * Decide which enum applies with `ctrl->tools_class.actor_class.mv_proc` (cannot compare static functions directly). A cleaner test is the gyo_type list above.
* `escape_flag` is TRUE when the fish has been spooked. It is set by `aGYO_ballcheck`, which runs when the player's footsteps or a ball land within 150 (normal) or 30 units, and by `aGYO_hitcheck` for bobber splashes (`ac_gyoei_clip.c_inc:142-206`).
* `gyo_flags` bits:
  * 0x1: another fish is biting
  * 0x2: this fish is approaching (set in `aGTT_near_init`, `:794`)
  * 0x4: cast fish
  * 0x8: hooked, waiting for a data swap
  * 0x10: caught
  * 0x20: destroy request
  * 0x100: out of range
  * 0x200: catching
* Despawn: off screen and more than 600 units away in another acre (`aGYO_cull_check`, `ac_gyoei_move.c_inc:31-45`).

Enumeration:

```c
#include "ac_gyoei.h"
ACTOR* c = Actor_info_name_search(&play->actor_info, mAc_PROFILE_GYOEI, ACTOR_PART_CONTROL);
if (c && c->ct_proc == NULL) {
    GYOEI_ACTOR* g = (GYOEI_ACTOR*)c;
    for (int i = 0; i < aGYO_MAX_GYOEI; i++) {
        aGYO_CTRL_ACTOR* f = &g->ctrl[i];
        if (f->exist != TRUE) continue;
        ACTOR* fa = (ACTOR*)f;   /* fa->world.position (y = water surface) */
        /* f->size_type, f->gyo_type, f->action, f->escape_flag, f->gyo_flags */
    }
}
```

### 6.4 Bobber, nibble and bite (fishing cues)

* `UKI_ACTOR` (`include/ac_uki.h:29`). Profile `mAc_PROFILE_UKI` (111), part **BG**, npc_id `ETC_UKI` (`src/actor/ac_uki.c:35`).
* Find it with `Actor_info_name_search(&play->actor_info, mAc_PROFILE_UKI, ACTOR_PART_BG)`.

```c
enum { aUKI_STATUS_0, aUKI_STATUS_CARRY, aUKI_STATUS_READY, aUKI_STATUS_CAST,
       aUKI_STATUS_FLOAT, aUKI_STATUS_VIB, aUKI_STATUS_COMEBACK, aUKI_STATUS_CATCH, aUKI_STATUS_NUM };
/* relevant UKI_ACTOR fields */
    /* 0x174 */ ACTOR* child_actor;   /* the fish ctrl slot that is interacting */
    /* 0x238 */ int status;           /* aUKI_STATUS_* */
    /* 0x260 */ u8 touched_flag;      /* nibble happened (cleared next frame by uki move) */
    /* 0x262 */ s16 frame_timer;      /* frames left in current phase (bite window) */
    /* 0x288 */ int gyo_command;      /* 0 none, 1 fish touching, 2 fish biting */
    /* 0x28C */ int gyo_status;       /* 0 idle,1 waiting(float),2 touch,3 bite-anim,4 hooked/pulling,5 hit (caught),6 catch,7 get,8 release */
    /* 0x290 */ int gyo_type;         /* fish type once a fish engages (-1 otherwise) */
```

* Bite (press A now): `uki->status` changes to `aUKI_STATUS_VIB` (5) and `gyo_status == 4` (`src/actor/ac_uki_move.c_inc:700-735`). The bite timing window is `aUKI_set_proc_bite`, which uses `timer[size]*2` frames with `{26,39,39,39,52,65,78,78}` (`:892-905`).
* Exact event points with zero polling ambiguity are the rumble calls. Two one-line `#ifdef TARGET_PC` hooks would go:
  * In `aUKI_touch_vib_proc` (`ac_uki_move.c_inc:191`): nibble, so call `pc_access_cue(PC_ACCESS_CUE_NIBBLE, pan)`.
  * In `aUKI_bite_vib_proc` (`:214`): bite, so call `pc_access_cue(PC_ACCESS_CUE_BITE, pan)`.
* For polling instead: watch for `status` changing to VIB, and for `touched_flag` changing from 0 to 1.
  * The fish control is a CONTROL actor and runs after the bobber (BG part). So `touched_flag`, set by the fish at frame N, is still TRUE at the end of frame N, when the per-frame hook runs. The bobber clears it at frame N+1.

### 6.5 Present balloon and released balloon

* **Present balloon ("fuusen")**: `mAc_PROFILE_FUUSEN` (178), part **CONTROL** (`src/actor/ac_fuusen.c:18`). It floats about 110 units above ground.
  * `FUUSEN_ACTOR { ACTOR actor_class; int action; mActor_proc action_proc; char* segment_p; int type_idx; f32 escape_timer; ... }` (`include/ac_fuusen.h`).
  * `action`: `aFSN_ACTION_BIRTH`=0, `MOVING`=1, `WOOD_STOP`=2 (snagged on a tree), `ESCAPE`=3 (flying away, about to vanish).
  * Shoot it with the slingshot to drop a present. Announce "Balloon present" with direction, and track it in "Points of interest".
* **Released balloon**: `mAc_PROFILE_BALLOON` (230), part BG, default npc_id `ITM_BALLOON_START` (`src/actor/ac_balloon.c:225`). The player let go of a held balloon. `main_mode` is HIDE=0 or FLY=1. Ignore it or announce "your balloon floated away".

---

## 7. Structures (buildings), doors and props

### 7.1 Structure actor

* Spawning: the per-block birth-control actor (`mAc_PROFILE_BIRTH_CONTROL`, `src/actor/ac_birth_control.c:122-180`) scans the block's FG grid. For every `NAME_TYPE_STRUCT` id it calls `CLIP(structure_clip)->setup_actor_proc(game, structure_name, -1, x, z)` at the unit centre.
* `aSTR_setupActor_proc` (`src/actor/ac_structure_clip.c_inc:17-131`) picks the profile from the name and spawns it with `npc_id = structure_name` and `block_x/z` set.
* It then writes `RSV_NO` into the FG anchor cell while the actor exists. Some structure actors then write their `DUMMY_*` door id there (house `ac_house_move.c_inc:503-504`; shop `ac_shop_move.c_inc:332`; post office `:290`; police `:136`; station `ac_station_move.c_inc:34`; museum `ac_museum.c:249`; my house `ac_my_house_move.c_inc:480`).
* The id is restored on deletion (`restore_fgdata`, `src/game/m_actor.c:783-839`, which `restore_flag[ITEM]=TRUE` enables).
* Every structure is part **ITEM** and uses `STRUCTURE_ACTOR`:

```c
/* include/ac_structure.h:197 (VERBATIM) sizeof == 0x2DC */
struct actor_structure_s {
    /* 0x000 */ ACTOR actor_class;
    /* 0x174 */ int keyframe_state;
    /* 0x178 */ cKF_SkeletonInfo_R_c keyframe;
    /* 0x1E8 */ int keyframe_saved_keyframe;
    /* 0x1EC */ s_xyz work_area[15];
    /* 0x246 */ s_xyz morph_area[15];
    /* 0x2A0 */ aSTR_MOVE_PROC action_proc;
    /* 0x2A4 */ int _2A4;
    /* 0x2A8 */ int structure_type; /* aSTR_TYPE_* */
    /* 0x2AC */ int structure_pal;  /* aSTR_PAL_* */
    /* 0x2B0 */ int request_type;
    /* 0x2B4 */ int action;
    /* general purpose members with unique usage between structure actors */
    /* 0x2B8 */ int arg0;
    /* 0x2BC */ int arg1;
    /* 0x2C0 */ int arg2;
    /* 0x2C4 */ int arg3;
    /* general purpose float members with unique usage between structure actors*/
    /* 0x2C8 */ f32 arg0_f;
    /* 0x2CC */ f32 arg1_f;
    /* 0x2D0 */ f32 arg2_f;
    /* 0x2D4 */ f32 arg3_f;
    /* 0x2D8 */ u32 season;
};
#ifdef TARGET_PC
#define aSTR_ACTOR_TBL_COUNT 32     /* pool of structure actors */
#else
#define aSTR_ACTOR_TBL_COUNT 9
#endif
```

`enum structure_type` (`include/ac_structure.h:21`):

| Value | Type | Value | Type |
|---|---|---|---|
| 0-4 | HOUSE1..HOUSE5 | 5 | MYHOME |
| 8-11 | SHOP1..SHOP4 | 12 | POST_OFFICE |
| 13-15 | STATION1..3 | 16, 17 | TRAIN0, TRAIN1 |
| 18 | POLICE_BOX | 19 | FALLS |
| 20 | FALLSESW | 21 | RESERVE |
| 22 | SHRINE | 23 | BRSHOP |
| 24 | BUGGY | 25 | S_CAR |
| 26 | KAMAKURA (also the camping tent) | 27 | GOZA |
| 28 | RADIO | 29 | YATAI |
| 30 | TUKIMI | 31 | TUKIMI2 |
| 32 | MIKUJI | 33 | COUNT |
| 34 | COUNT02 | 35 | SPORTSFAIR_A |
| 36 | SPORTSFAIR_B | 37 | TURI |
| 38 | TURI2 | 39 | KOINOBORI |
| 40 | DUMP | 41 | WINDMILL |
| 42 | LOTUS | 43 | MIKANBOX |
| 44 | DOUZOU | 45 | TOUDAI |
| 46 | GHOG | 47 | HTABLE |
| 48 | MUSEUM | 49 | BRIDGE_A |
| 51 | NEEDLEWORK_SHOP | 52 | FLAG |
| 53 | BOAT | 54 | COTTAGE_MY |
| 55 | COTTAGE_NPC | | |

### 7.2 Structure ids, names and profiles

From `include/m_name_table.h:3047-3137` and `setupInfo_table` (`ac_structure_clip.c_inc:18-109`). Suggested English names:

| npc_id | Constant | Profile | Suggested name |
|---|---|---|---|
| 0x5000+i (i = villager idx) | NPC house | HOUSE (40) | "<villager>'s house" (villager id = npc_id + 0x9000) |
| 0x5800-0x5803 | HOUSE0..3 | MYHOUSE (43) | "<player>'s house" (from `Save_Get(homes[npc_id-0x5800]).ownerID.player_name`, or "Empty house" if `mPr_NullCheckPersonalID`) |
| 0x5804 | SHOP0 | SHOP (42) | Nook's Cranny |
| 0x5805 | SHOP1 | CONVENI (95) | Nook 'n' Go |
| 0x5806 | SHOP2 | SUPER (96) | Nookway |
| 0x5807 | SHOP3 | DEPART (97) | Nookington's |
| 0x5808 | POST_OFFICE | POST_OFFICE (56) | Post office |
| 0x5809 | TRAIN_STATION | STATION (60) | Train station |
| 0x580A, 0x580B | TRAIN0, TRAIN1 | TRAIN0/1 (72/73) | Train (spawned by `m_train_control.c:443,461`) |
| 0x580C | POLICE_STATION | POLICE_BOX (77) | Police station |
| 0x580D-0x580F | WATERFALL_S/E/W | FALLS/FALLSESW | Waterfall |
| 0x5810-0x5824 | SIGN00..SIGN20 | RESERVE (63) | "Reserved lot" sign (new-resident plot; message `MSG_11053 + arg0`, `ac_reserve_move.c_inc:12-21`) |
| 0x5825 | WISHING_WELL | SHRINE (92) | Wishing well |
| 0x5826 | BROKER_TENT | BRSHOP (54) | Redd's tent |
| 0x5827 | FORTUNE_TENT | BUGGY (93) | Katrina's tent |
| 0x5828 | DESIGNER_CAR | S_CAR (99) | Gracie's car |
| 0x5829 | KAMAKURA | KAMAKURA (106) | Igloo |
| 0x582A, 0x582B | SAKURA_TABLE0/1 | GOZA (124) | Cherry-blossom picnic mat |
| 0x582C | AEROBICS_RADIO | RADIO (125) | Aerobics radio |
| 0x582D, 0x582E | FIREWORKS_STALL0/1 | YATAI (126) | Redd's fireworks stall |
| 0x582F, 0x5830 | NEWYEAR_SHRINE0/1 | TUKIMI (130) | Moon-viewing / New Year table |
| 0x5831 | NEWYEAR_TABLE | MIKUJI (134) | Fortune (omikuji) table |
| 0x5832, 0x5833 | NEWYEAR_COUNTDOWN0/1 | COUNT/COUNT02 (148/154) | Countdown board |
| 0x5834-0x5837 | SPORTSFAIR_BALLS/BASKET | TAMA/KAGO (156/157) | Sports-fair balls / basket |
| 0x5838, 0x5839 | FISHCHECK_STAND0/1 | TURI (158) | Fishing-tourney stand |
| 0x583A | KOINOBORI_WINDSOCK | KOINOBORI (163) | Carp streamer |
| 0x583B | DUMP | DUMP (166) | Dump |
| 0x583C-0x5840 | WINDMILL0..4 | WINDMILL (169) | Windmill |
| 0x5841 | LOTUS | LOTUS (170) | Lotus pond |
| 0x5842 | MIKANBOX | MIKANBOX (172) | Orange crate |
| 0x5843 | DOUZOU | DOUZOU (173) | Station statue |
| 0x5844 | TOUDAI | TOUDAI (175) | Lighthouse |
| 0x5845 | GHOG | GHOG (240) | Groundhog Day stand |
| 0x5846-0x5848 | HTABLE0..2 | HTABLE (241) | Harvest Festival table |
| 0x5849 | TENT | TENT (243) | Camping tent |
| 0x584A | MUSEUM | MUSEUM (182) | Museum |
| 0x584B, 0x584C | BRIDGE_A0/1 | BRIDGE_A (188) | Bridge |
| 0x584D | NEEDLEWORK_SHOP | NEEDLEWORK_SHOP (143) | Able Sisters |
| 0x584E | FLAG | FLAG (197) | Town flag |
| 0x584F | BOAT | BOAT (200) | Kapp'n's boat |
| 0x5850 | COTTAGE_MY | COTTAGE_MY (202) | Your island cottage |
| 0x5851 | COTTAGE_NPC | COTTAGE_NPC (203) | Islander's cottage |
| 0x5852 | PORT_SIGN | RESERVE | Dock sign |

`STRUCTURE_ACTOR.actor_class.world.position` is the anchor unit centre (Y from `mCoBG_GetBgY_OnlyCenter_FromWpos2`).

* My house shifts `world.position` by `aMHS_posX_table[side]` and +20 z (`src/actor/ac_my_house.c:166-172`).
* The house actor stores villager info:
  * `aHUS_GET_LOOKS(h) = h->arg0`
  * `aHUS_GET_ANIMAL_P(h) = (Animal_c*)h->arg1`
  * `aHUS_GET_ANIMAL_IDX(h) = h->arg2`
  * light percentage = `arg1_f` (`src/actor/ac_house.c:36-44`)
  * `arg0_f == 2.0f` means sleeping, used for the knock message.

### 7.3 Door and entrance points (for "go to door" and auto-walk)

All are relative to the structure's `actor_class.world.position` (W) unless noted. "Face" is `player.shape_info.rotation.y`, using the convention 0 = south, 0x4000 = east, 0x8000 = north, 0xC000 = west.

| Building | Enter condition (source) | Exit spawn (source) |
|---|---|---|
| NPC house | Stand at about (W.x, W.z + 80), face north, `item_in_front == DUMMY_NPC_HOUSE_xxx`, press A (`ac_house_move.c_inc:258-288`) | home + (0, +60) (`:221-223`) |
| Player house (HOUSE0-3) | Within 40 of the door point (arg0_f, arg1_f), with `dz + dx*(side?-1:1) < 40`; the angle window depends on side (`aMHS_check_player_sub`, `ac_my_house_move.c_inc:161-190`). `arg0_f = W.x + posX[side]`, `arg1_f = W.z + 20` after the shift (`ac_my_house.c:169-172`) | W + (±48.29, +48.29) (`:129-155`) |
| Nook's Cranny (SHOP) | Within sqrt(550) of (W.x-38, W.z+42), facing 90-180 degrees, i.e. between east and north (`ac_shop_move.c_inc:110-135`) | W.z + 68.29 (`:79`) |
| Nook 'n' Go (CONVENI) | Within sqrt(260) of (W.x-14, W.z+76), facing 90-180 degrees (`ac_conveni_move.c_inc:67-74`); auto-door at (W.x-25, W.z+82.5) | (W.x-42, W.z+98.57) |
| Nookway / Nookington's (SUPER/DEPART) | Within sqrt(240) of (W.x-38, W.z+96), facing 90-180 degrees (`ac_super_move.c_inc:67-74`, `ac_depart_move.c_inc:67-74`) | (W.x-62, W.z+118.57) |
| Post office | Within sqrt(360) of (W.x-40, W.z+50), facing 0x4000-0x8000, A pressed (`ac_post_office_move.c_inc:80-99`) | W.z + 64 (`:61`) |
| Police station | Within sqrt(1100) of (W.x+24, W.z+40), facing 0x8000-0xC000 (`ac_police_box_move.c_inc:75-95`) | (home.x+60, home.z+60) (`:53-54`) |
| Museum | Within sqrt(1100) of (W.x, W.z+100), facing 135-225 degrees (`ac_museum.c:195-215`) | home.z + 120 (`:166`) |
| Able Sisters | Within sqrt(360) of (W.x-40, W.z+50), facing 0x4000-0x8000, A pressed (`ac_needlework_shop_move.c_inc:89-94`) | (W.x-64, W.z+64) (`:60-61`) |
| Redd's tent (BRSHOP) | Within sqrt(800) of (W.x, W.z+60), facing 0x6000-0xA000 (`ac_br_shop_move.c_inc:123-128`) | W.z + 100 (`:95`) |
| Katrina's tent (BUGGY) | Within sqrt(480) of (W.x, W.z+60), facing 135-225 degrees (`ac_buggy_move.c_inc:159-165`) | W.z + 100 |
| Igloo (KAMAKURA) | Within sqrt(1600) of (W.x, W.z+40), facing 135-225 degrees (`ac_kamakura_move.c_inc:137-142`) | W.z + 86 |
| Camping tent (TENT) | Within sqrt(1600) of (W.x, W.z+40), facing 0x6000-0xA000 (`ac_tent.c:156-161`) | W.z + 86 |
| Island cottage | Within 40 of (W.x+20, W.z+20), facing between -180 and -90 degrees, A pressed (`ac_cottage.c:337-347`) | (W.x+48.29, W.z+48.29) |

The pattern: doors are on the south face. Some buildings (shops, post office, Able Sisters) have the door left of centre and require facing northeast. The others need a north facing.

A generic "door finder" is to scan the FG units around the player for `DUMMY_*` ids. While a structure actor is alive, the anchor cell holds its DUMMY id. Then aim for the tabulated approach point.

### 7.4 Props and small interactables

* **Mailbox**: `mAc_PROFILE_MAILBOX` (39), part ITEM, npc_id `ACTOR_PROP_MAILBOX0+n` (`src/actor/ac_mailbox.c:38`). `MAILBOX_ACTOR.arrange_idx` = house index; the owner is `mHS_get_pl_no(arrange_idx)`.
  * `req` is `aMBX_REQUEST_NONE`, `DELIVERY` (Pete delivering) or `OPEN`.
  * Mail is in `Save_Get(homes[i]).mailbox[HOME_MAILBOX_SIZE]` (`include/m_home_h.h:172`).
* **Gyroid at each house (save point)**: `mAc_PROFILE_HANIWA` (10), part **BG**, npc_id `ACTOR_PROP_HANIWA0+house_idx` (`src/actor/ac_haniwa.c:35-71`). `HANIWA_ACTOR` starts with `CMN_ACTOR` (`include/ac_common.h:20`), which starts with `ACTOR`. `house_idx = npc_id - ACTOR_PROP_HANIWA0`. `talk_distance = 43`. Name is "Gyroid" (string 0x213).
  * Town gyroids placed as furniture are FG items (`IS_ITEM_HANIWA`), drawn by BGITEM. They are not actors. Name them with `mIN_copy_name_str`.
* **Villager nameplate**: `mAc_PROFILE_NAMEPLATE` (165), part ITEM, npc_id `ACTOR_PROP_VILLAGER_SIGNBOARD` (`src/actor/ac_nameplate.c:12`). `mNpc_GetAnimalPlateName(dst, actor->world.position)` returns the owner's name.
* **Player signboards**: these are FG items `SIGNBOARD0_PLR0..SIGNBOARD` (0x0900-0x0920, `ITEM_IS_SIGNBOARD`). All of them are drawn by one `AC_SIGN` actor (`mAc_PROFILE_AC_SIGN` 194, ITEM; `CLIP(sign_control_actor)`; struct `SIGN_ACTOR`, `include/ac_sign.h`). The FG cells keep their ids, so scan the FG grid.
* **Reserve signs**: STRUCT SIGN00-20 (RESERVE profile). See 7.2.
* **Snowball (rollable)**: `mAc_PROFILE_SNOWMAN` (27), BG, npc_id `ETC_SNOWMAN_BALL_A/B`. `SNOWMAN_ACTOR.normalized_scale` is 0..1, the ball size (`include/ac_snowman.h`).
* **Built snowman**: `mAc_PROFILE_PSNOWMAN` (88), BG, npc_id `SNOWMAN0..8`. Name "Snowman".
* **Dump**: a structure (DUMP 0x583B, profile DUMP 166). `DUMP_ACTOR` is a padded `STRUCTURE_ACTOR` (`include/ac_dump.h`).
* **Train door**: `mAc_PROFILE_TRAINDOOR` (19), BG, `TRAIN_DOOR` A011.

### 7.5 Birth control and FG id replacement

`aBC_setupActor` (`src/actor/ac_birth_control.c:122-180`) spawns actors from FG items:

* `NAME_TYPE_ITEM2` (0x8xxx) uses `move_obj_profile_table[id-ETC_START]` (`src/game/m_name_table.c:7`).
* `NAME_TYPE_PROPS` (0xAxxx) uses `props_profile_table[id-ACTOR_PROP_START]` (`:18`): `{MAILBOX x4, HANIWA x4, PSNOWMAN x9, TRAINDOOR, NAMEPLATE}`. Each spawned actor gets `restore_fg = TRUE`, and the FG cell becomes `RSV_NO` (or `EMPTY_NO` for snowmen).
* `NAME_TYPE_STRUCT` uses the structure clip, as in 7.1.

Consequence: while these actors are alive, the FG grid **does not** show their ids. A combined "things around me" view must merge the actor lists (for the current blocks) with an FG scan (for everything else). Use `mFI_BkNumtoUtFGTop(bx,bz)` (`src/game/m_field_info.c:1186`, which returns the 16x16 `mActor_name_t` array for block (bx,bz) in full block coordinates) and `mFI_GetUnitFG(wpos)` (`:1261`).

---

## 8. Town-wide (save-data) sources for far-away targets

Actors only exist near the player, so far targets need save data:

* **Villager houses**: `Save_Get(animals[0..14]).home_info` (Section 5.7). Always valid.
* **Villager last-known position**: `Common_Get(npclist[i]).position` (Section 5.8).
* **Player houses**: always at fixed STRUCT ids HOUSE0-3 in the FG data. The 4 houses share one plot in the player-house acre.
* **Every other structure**: scan the FG blocks for `ITEM_NAME_GET_TYPE(id) == NAME_TYPE_STRUCT`. Use `Save_Get(fg[fg_bz][fg_bx]).items[ut_z][ut_x]` (FG block coordinates, 5x6), or `mFI_BkNumtoUtFGTop`. For blocks where the structure actor is alive, the anchor holds `RSV_NO` or a `DUMMY_*` id instead, so merge with live actors. Cache the positions when first seen; buildings do not move, except event structures that appear on event days.
* For the island, the equivalent data is `Save_Get(island).fgblock[...]` (see `mNpc_...island...` around `src/game/m_npc.c:5130`).

---

## 9. Per-frame hook point, and how actors update

* Recommended single per-frame entry: in `play_main` (`src/game/m_play.c:858`), between `Game_play_move(game);` (`:893`) and `Game_play_draw(play);` (`:897`):

  ```c
  #ifdef TARGET_PC
      pc_access_play_update(play);   /* poll actors, fire cues, handle hotkeys */
  #endif
  ```

  At that point every actor's `mv_proc` has run, including the per-frame `player_distance` and `player_angle` refresh in `Actor_info_call_actor` (`src/game/m_actor.c:440`), and nothing has been drawn yet.
* Actor creation and deletion happen inside `Actor_info_call_actor` and birth control. Detect appear and disappear events by diffing the tracker list from one frame to the next, keyed as in 10.3.
* `Actor_info_ct` (`m_actor.c:341`, called from `play_init` at `m_play.c:489`) and `Actor_info_dt` (`:426`, called from `play_cleanup` at `m_play.c:377`) bracket a scene. Reset the tracker's caches on scene change: detect it with a change in `play->scene_id`, or with the `gamePT` pointer changing.
* PC frame-rate note: logic in fish and some NPC code runs at 60 Hz ticks using `graph->dt_num_60fps_frames` (`src/actor/ac_gyoei_move.c_inc:73-110`). For "edge" signals such as touched_flag, poll every rendered frame, not on a timer.

---

## 10. Recommended object-tracker data model

Stardew Access (`C:/Users/<user>/stardew-access/stardew-access/Features/ObjectTracker.cs`, categories in `Utils/Category.cs:44-77`) uses Category, then Object group (name), then instances, sorted by proximity. It has keys to cycle category, group and instance, to read direction and distance, and to auto-walk. Mirror that design.

### 10.1 Categories and data sources

| Category | Source | Filter | Name | Extra info to speak |
|---|---|---|---|---|
| Villagers | `list[ACTOR_PART_NPC]` where `ITEM_NAME_GET_TYPE(npc_id)==NAME_TYPE_NPC` or `npc_info.animal != NULL` | skip `condition_info.hide_flg`, `ACTOR_STATE_INVISIBLE`, ct/mv checks | `mNpc_GetNpcWorldName` | species (5.6), personality (5.5), "talking" (5.9), "calling you" (`think.force_call_flag`) |
| Villagers (not in range) | `Save_Get(animals[i])` and `Common_Get(npclist[i])` | non-free slot | `mNpc_GetNpcWorldNameAnm(&animal->id)` | schedule (5.8), approximate acre from `npclist[i].position`, house acre |
| Special characters | `list[ACTOR_PART_NPC]` with `npc_info.animal == NULL` | same | `mNpc_GetNpcWorldName`, with an English fallback table for unknown ids (5.3) | role ("shopkeeper", "police") from profile |
| Buildings and doors | `list[ACTOR_PART_ITEM]` with `NAME_TYPE_STRUCT` npc_id, merged with the FG scan and cache (Section 8) | exclude WATERFALL, BRIDGE and SIGN unless the user wants them | table 7.2 (+ owner name for houses) | door approach point (7.3); "closed" via shop hours |
| Mailboxes and gyroids | `list[ACTOR_PART_ITEM]` MAILBOX, `list[ACTOR_PART_BG]` HANIWA, NAMEPLATE | | "Mailbox (<player>)", "Gyroid (save)", "<villager> nameplate" | new mail flag |
| Bugs | INSECT ctrl slots (6.1), ANT, HOUSE_GOKI | `exist_flag == TRUE` | `mIN_copy_name_str(ins->item)` or the enum table | "fleeing" if `action == 0` (except amenbo; tentou uses 0/1), patience % ; on a tree, flower or ground (`program`) |
| Fish | GYOEI ctrl slots (6.3) | `exist == TRUE` | "fish shadow, size <XXS..XXL/whale>"; species optional | "spooked" if `escape_flag`; "approaching bait" if action NEAR or TOUCH |
| Danger | BEE actors, mosquito (insect type 39 in ATTACK) | | "Bee swarm" | urgent cue |
| Items on ground | FG grid scan of nearby units: `ITEM_NAME_GET_TYPE` in {ITEM1, FTR0, FTR1} plus fruit, shells, fossils | not RSV_NO or EMPTY_NO | `mIN_copy_name_str(id)` | |
| Trees | FG `IS_ITEM_TREE` / `IS_ITEM_PALM_TREE` / `IS_ITEM_TREE_STUMP` / `IS_ITEM_BEE_TREE` | | "tree", "fruit tree", "stump" | fruit type |
| Rocks | FG `IS_ITEM_ROCK` / `IS_ITEM_STONE_TC` (money rock) | | "rock" | |
| Signs | FG `ITEM_IS_SIGNBOARD`, RESERVE structs | | "Signboard" | |
| Points of interest | FUUSEN (present balloon), the BOAT and dock, the wishing well, the station and so on; event structures (7.2) on event days; the bobber when fishing | | | |

The FG-grid categories (items, trees, rocks, flowers, buried items, holes) are covered in detail by the field and FG research. This report covers only the actor-based ones.

### 10.2 Suggested C model

```c
typedef enum {
    ACC_CAT_VILLAGERS, ACC_CAT_SPECIAL_NPCS, ACC_CAT_BUILDINGS, ACC_CAT_PROPS,
    ACC_CAT_BUGS, ACC_CAT_FISH, ACC_CAT_DANGER, ACC_CAT_ITEMS, ACC_CAT_TREES,
    ACC_CAT_ROCKS, ACC_CAT_SIGNS, ACC_CAT_POI, ACC_CAT_NUM
} AccCategory;

typedef enum { ACC_SRC_ACTOR, ACC_SRC_INSECT_SLOT, ACC_SRC_FISH_SLOT, ACC_SRC_FG, ACC_SRC_SAVE } AccSource;

typedef struct {
    u32         key;          /* stable id, see 10.3 */
    AccCategory cat;
    AccSource   src;
    s16         profile;      /* mAc_PROFILE_* or -1 */
    mActor_name_t name_id;    /* npc_id / item id / structure id */
    xyz_t       pos;          /* world position (centre / door point) */
    xyz_t       approach;     /* where to walk to interact (door step etc.), == pos if none */
    s16         approach_face;/* required facing (0x8000 north etc.), -1 if any */
    f32         dist_xz;      /* from player, refreshed each frame */
    char        name[48];     /* UTF-8, cached */
    char        detail[64];   /* UTF-8, cached ("peppy cat", "large shadow", "fleeing") */
    u8          flags;        /* TALKING, FLEEING, HIDDEN, NEW ... */
    void*       live;         /* ACTOR* / slot pointer valid THIS FRAME ONLY */
} AccObject;
```

Each frame:

1. Rebuild the list from the sources.
2. Match each object against last frame's list by `key`, to detect appeared, disappeared and state changes (for example fleeing or talking).
3. Recompute `dist_xz` from the player position (`GET_PLAYER_ACTOR(play)->actor_class.world.position`).
4. Sort by distance inside each category, or by name to give a stable cycling order.

### 10.3 Stable keys (never use pointers)

* Villager: `(0x1 << 28) | real_villager_npc_id`, where the real id is `npc_info.animal->id.npc_id` when the animal pointer is set.
* Special NPC: `(0x2 << 28) | (a->id << 16) | a->npc_id`. Several Resetti or Nook ids can share a profile, but only one is alive at a time.
* Structure: `(0x3 << 28) | structure_npc_id`, plus the anchor unit for duplicates such as bridges and windmills: `| (ut index in town)`.
* Insect slot: `(0x4 << 28) | (slot << 8) | type`. A new spawn in the same slot with a different type gives a new key. For same-type respawns, also compare `home` position, which is set on spawn (`aINS_setupActor`, `ac_insect_clip.c_inc:224-226`).
* Fish slot: `(0x5 << 28) | (slot << 8) | size_type`, plus the `home` position.
* FG object: `(0x6 << 28) | (global_ut_z << 12) | global_ut_x` (+ item id when the item matters).

### 10.4 Names and announcements

* Cache UTF-8 names in an `npc_id`-keyed table that is filled the first time an id is seen. The ROM, ARAM and mString loads are cheap on PC, but caching avoids repeated work.
* Villager phrasing: `"<Name>, <personality> <species>"`, for example "Bob, lazy cat".
* Special NPC phrasing: `"<Name>"`, plus a role taken from the profile or building ("Tom Nook, shopkeeper").
* Building phrasing: `"<name>, door <dir> <dist>"`, using the approach point from 7.3.
* Bug phrasing: `"<bug name>"` (+ "on tree" for cicada, beetle and bagworm programs; "fleeing" when `action == AVOID`).
* Fish phrasing: `"<size> fish shadow"` ("tiny", "small", "medium", "large", "very large", "huge", "whale"). For `aGYO_SIZE_*` 0..7 a mapping could be: XXS tiny, XS small, S small, M medium, L large, XL very large, XXL huge, WHALE whale.
* Direction words: compute `dx`, `dz` from the player and map them to 8-way compass words (north = -z). Distance can be spoken in "steps" by dividing by 40 (grid units).

### 10.5 Event-driven announcements (polling diff)

* A new bee actor, or a mosquito switching to the ATTACK action: alert.
* `mDemo_Get_talk_actor()` changes to non-NULL: announce the speaker name before the dialogue starts.
* An NPC's `think.force_call_flag` changes to non-zero: "<Name> wants to talk to you" with direction.
* An insect's action changes to 0 (AVOID) near the player: "<bug> got away" or a falling tone.
* A fish slot's `escape_flag` changes to TRUE: "fish spooked".
* `uki.status` changes to VIB: BITE cue. `touched_flag` changing from 0 to 1: NIBBLE cue (6.4).
* A FUUSEN actor appears: "Balloon present overhead". `action == WOOD_STOP`: "balloon stuck in a tree".

---

## 11. Pitfalls checklist

1. Always check `gamePT->exec == play_main` before treating `gamePT` as `GAME_PLAY*`.
2. Skip actors with `ct_proc != NULL` (not constructed) or `mv_proc == NULL` (dying).
3. NPC actors for villagers who are indoors still exist with `hide_flg == TRUE`. Filter them out.
4. Bugs and fish are embedded slots in CONTROL actors, not list entries. Their `part` field is 0. The present balloon is a CONTROL actor.
5. The NPC2 control (indoors) changes the numeric meaning of `think.idx` and `action.idx`.
6. `mNpc_GetActorWorldName` returns an untranslated placeholder for ids missing from `l_sp_actor_name`. Keep an English fallback.
7. All game strings are fixed-width, space-padded, font-encoded (Section 4.1). Convert and trim.
8. Structure and prop FG cells are replaced by `RSV_NO` or `DUMMY_*` while their actor exists (7.5).
9. Actors far from the player are deleted, so use save data for town-wide navigation (Section 8).
10. Pointers are reused quickly (pools). Key by ids and re-resolve every frame.
11. `Actor_info_name_search` returns the first match in a newest-first list. For multiple instances, iterate.
12. Calling game functions (`mNpc_*`, `mIN_*`) from the per-frame hook is safe: same thread, between move and draw. Do not call them from an audio or speech thread.

---

## Appendix A: `enum actor_profile_table` VERBATIM (`include/m_actor.h:790-1039`)

Values start at 0 for `mAc_PROFILE_PLAYER` and increase by 1 per line; `mAc_PROFILE_NUM` = 246. Section 3.3 has the numeric list.

```c
enum actor_profile_table {
    mAc_PROFILE_PLAYER,
    mAc_PROFILE_BGITEM,
    mAc_PROFILE_SAMPLE,
    mAc_PROFILE_FIELDM_DRAW,
    mAc_PROFILE_FIELD_DRAW,
    mAc_PROFILE_AIRPLANE,
    mAc_PROFILE_ROOM_SUNSHINE,
    mAc_PROFILE_LAMP_LIGHT,
    mAc_PROFILE_EV_ANGLER,
    mAc_PROFILE_BALL,
    mAc_PROFILE_HANIWA,
    mAc_PROFILE_MY_ROOM,
    mAc_PROFILE_MBG,
    mAc_PROFILE_T_TAMA,
    mAc_PROFILE_BOXMANAGER,
    mAc_PROFILE_BOXMOVE,
    mAc_PROFILE_BOXTRICK01,
    mAc_PROFILE_ARRANGE_ROOM,
    mAc_PROFILE_ARRANGE_FURNITURE,
    mAc_PROFILE_TRAINDOOR,
    mAc_PROFILE_T_KEITAI,
    mAc_PROFILE_HALLOWEEN_NPC,
    mAc_PROFILE_EV_PUMPKIN,
    mAc_PROFILE_RIDE_OFF_DEMO,
    mAc_PROFILE_NPC_MAMEDANUKI,
    mAc_PROFILE_HANABI_NPC0,
    mAc_PROFILE_HANABI_NPC1,
    mAc_PROFILE_SNOWMAN,
    mAc_PROFILE_NPC_POST_GIRL,
    mAc_PROFILE_NPC_ENGINEER,
    mAc_PROFILE_NPC_MAJIN3,
    mAc_PROFILE_NPC_SLEEP_OBABA,
    mAc_PROFILE_NPC,
    mAc_PROFILE_EFFECT_CONTROL,
    mAc_PROFILE_NPC2,
    mAc_PROFILE_KAMAKURA_NPC0,
    mAc_PROFILE_NPC_POST_MAN,
    mAc_PROFILE_SHOP_DESIGN,
    mAc_PROFILE_QUEST_MANAGER,
    mAc_PROFILE_MAILBOX,
    mAc_PROFILE_HOUSE,
    mAc_PROFILE_SHOP_LEVEL,
    mAc_PROFILE_SHOP,
    mAc_PROFILE_MYHOUSE,
    mAc_PROFILE_EV_ARTIST,
    mAc_PROFILE_EV_BROKER,
    mAc_PROFILE_EV_DESIGNER,
    mAc_PROFILE_T_UMBRELLA,
    mAc_PROFILE_NPC_SHOP_MASTER,
    mAc_PROFILE_BIRTH_CONTROL,
    mAc_PROFILE_SHOP_MANEKIN,
    mAc_PROFILE_SHOP_INDOOR,
    mAc_PROFILE_EVENT_MANAGER,
    mAc_PROFILE_SHOP_GOODS,
    mAc_PROFILE_BRSHOP,
    mAc_PROFILE_WEATHER,
    mAc_PROFILE_POST_OFFICE,
    mAc_PROFILE_NPC_GUIDE,
    mAc_PROFILE_NPC_GUIDE2,
    mAc_PROFILE_INSECT,
    mAc_PROFILE_STATION,
    mAc_PROFILE_EV_CARPETPEDDLER,
    mAc_PROFILE_EV_KABUPEDDLER,
    mAc_PROFILE_RESERVE,
    mAc_PROFILE_HANDOVERITEM,
    mAc_PROFILE_NPC_CONV_MASTER,
    mAc_PROFILE_NPC_SUPER_MASTER,
    mAc_PROFILE_NPC_DEPART_MASTER,
    mAc_PROFILE_TOOLS,
    mAc_PROFILE_STRUCTURE,
    mAc_PROFILE_EV_GYPSY,
    mAc_PROFILE_NPC_POLICE,
    mAc_PROFILE_TRAIN0,
    mAc_PROFILE_TRAIN1,
    mAc_PROFILE_NPC_STATION_MASTER,
    mAc_PROFILE_EV_SANTA,
    mAc_PROFILE_NPC_POLICE2,
    mAc_PROFILE_POLICE_BOX,
    mAc_PROFILE_BGPOLICEITEM,
    mAc_PROFILE_BGCHERRYITEM,
    mAc_PROFILE_BGWINTERITEM,
    mAc_PROFILE_BGXMASITEM,
    mAc_PROFILE_BGPOSTITEM,
    mAc_PROFILE_FALLS,
    mAc_PROFILE_FALLSESW,
    mAc_PROFILE_EV_BROKER2,
    mAc_PROFILE_BROKER_DESIGN,
    mAc_PROFILE_T_UTIWA,
    mAc_PROFILE_PSNOWMAN,
    mAc_PROFILE_MY_INDOOR,
    mAc_PROFILE_NPC_RCN_GUIDE,
    mAc_PROFILE_INTRO_DEMO,
    mAc_PROFILE_SHRINE,
    mAc_PROFILE_BUGGY,
    mAc_PROFILE_T_HANABI,
    mAc_PROFILE_CONVENI,
    mAc_PROFILE_SUPER,
    mAc_PROFILE_DEPART,
    mAc_PROFILE_HANAMI_NPC0,
    mAc_PROFILE_S_CAR,
    mAc_PROFILE_HANAMI_NPC1,
    mAc_PROFILE_NPC_P_SEL,
    mAc_PROFILE_NPC_P_SEL2,
    mAc_PROFILE_NPC_RCN_GUIDE2,
    mAc_PROFILE_TRAIN_WINDOW,
    mAc_PROFILE_NPC_MAJIN4,
    mAc_PROFILE_KAMAKURA,
    mAc_PROFILE_GYOEI,
    mAc_PROFILE_NPC_MAJIN,
    mAc_PROFILE_T_NPCSAO,
    mAc_PROFILE_EV_SONCHO,
    mAc_PROFILE_UKI,
    mAc_PROFILE_NPC_MAJIN2,
    mAc_PROFILE_NORMAL_NPC,
    mAc_PROFILE_SET_MANAGER,
    mAc_PROFILE_SET_NPC_MANAGER,
    mAc_PROFILE_NPC_SHOP_MASTERSP,
    mAc_PROFILE_ROOM_SUNSHINE_POSTHOUSE,
    mAc_PROFILE_ROOM_SUNSHINE_POLICE,
    mAc_PROFILE_EFFECTBG,
    mAc_PROFILE_EV_CHERRY_MANAGER,
    mAc_PROFILE_EV_YOMISE,
    mAc_PROFILE_TOKYOSO_NPC0,
    mAc_PROFILE_TOKYOSO_NPC1,
    mAc_PROFILE_GOZA,
    mAc_PROFILE_RADIO,
    mAc_PROFILE_YATAI,
    mAc_PROFILE_TOKYOSO_CONTROL,
    mAc_PROFILE_SHOP_UMBRELLA,
    mAc_PROFILE_GYO_RELEASE,
    mAc_PROFILE_TUKIMI,
    mAc_PROFILE_KAMAKURA_INDOOR,
    mAc_PROFILE_EV_MIKO,
    mAc_PROFILE_GYO_KAGE,
    mAc_PROFILE_MIKUJI,
    mAc_PROFILE_HOUSE_GOKI,
    mAc_PROFILE_T_CRACKER,
    mAc_PROFILE_NPC_NEEDLEWORK,
    mAc_PROFILE_T_PISTOL,
    mAc_PROFILE_T_FLAG,
    mAc_PROFILE_T_TUMBLER,
    mAc_PROFILE_TUKIMI_NPC0,
    mAc_PROFILE_TUKIMI_NPC1,
    mAc_PROFILE_NEEDLEWORK_SHOP,
    mAc_PROFILE_COUNTDOWN_NPC0,
    mAc_PROFILE_COUNTDOWN_NPC1,
    mAc_PROFILE_TURI_NPC0,
    mAc_PROFILE_TAISOU_NPC0,
    mAc_PROFILE_COUNT,
    mAc_PROFILE_GARAGARA,
    mAc_PROFILE_TAMAIRE_NPC0,
    mAc_PROFILE_TAMAIRE_NPC1,
    mAc_PROFILE_HATUMODE_NPC0,
    mAc_PROFILE_NPC_TOTAKEKE,
    mAc_PROFILE_COUNT02,
    mAc_PROFILE_HATUMODE_CONTROL,
    mAc_PROFILE_TAMA,
    mAc_PROFILE_KAGO,
    mAc_PROFILE_TURI,
    mAc_PROFILE_HOUSE_CLOCK,
    mAc_PROFILE_TUNAHIKI_CONTROL,
    mAc_PROFILE_TUNAHIKI_NPC0,
    mAc_PROFILE_TUNAHIKI_NPC1,
    mAc_PROFILE_KOINOBORI,
    mAc_PROFILE_BEE,
    mAc_PROFILE_NAMEPLATE,
    mAc_PROFILE_DUMP,
    mAc_PROFILE_ROPE,
    mAc_PROFILE_EV_DOZAEMON,
    mAc_PROFILE_WINDMILL,
    mAc_PROFILE_LOTUS,
    mAc_PROFILE_ANIMAL_LOGO,
    mAc_PROFILE_MIKANBOX,
    mAc_PROFILE_DOUZOU,
    mAc_PROFILE_NPC_RTC,
    mAc_PROFILE_TOUDAI,
    mAc_PROFILE_NPC_RESTART,
    mAc_PROFILE_NPC_MAJIN5,
    mAc_PROFILE_FUUSEN,
    mAc_PROFILE_EV_DOKUTU,
    mAc_PROFILE_DUMMY,
    mAc_PROFILE_NPC_CURATOR,
    mAc_PROFILE_MUSEUM,
    mAc_PROFILE_EV_GHOST,
    mAc_PROFILE_MUSEUM_PICTURE,
    mAc_PROFILE_185,
    mAc_PROFILE_MUSEUM_FISH,
    mAc_PROFILE_MUSEUM_INSECT,
    mAc_PROFILE_BRIDGE_A,
    mAc_PROFILE_ROOM_SUNSHINE_MUSEUM,
    mAc_PROFILE_NEEDLEWORK_INDOOR,
    mAc_PROFILE_ROOM_SUNSHINE_MINSECT,
    mAc_PROFILE_MUSEUM_FOSSIL,
    mAc_PROFILE_MURAL,
    mAc_PROFILE_AC_SIGN,
    mAc_PROFILE_ANT,
    mAc_PROFILE_NPC_SENDO,
    mAc_PROFILE_FLAG,
    mAc_PROFILE_PRESENT_DEMO,
    mAc_PROFILE_PRESENT_NPC,
    mAc_PROFILE_BOAT,
    mAc_PROFILE_BOAT_DEMO,
    mAc_PROFILE_COTTAGE_MY,
    mAc_PROFILE_COTTAGE_NPC,
    mAc_PROFILE_EV_SONCHO2,
    mAc_PROFILE_NPC_MASK_CAT,
    mAc_PROFILE_NPC_MASK_CAT2,
    mAc_PROFILE_RESET_DEMO,
    mAc_PROFILE_GO_HOME_NPC,
    mAc_PROFILE_MISIN,
    mAc_PROFILE_LIGHTHOUSE_SWITCH,
    mAc_PROFILE_MUSEUM_INDOOR,
    mAc_PROFILE_T_ANRIUM1,
    mAc_PROFILE_T_BISCUS1,
    mAc_PROFILE_T_BISCUS2,
    mAc_PROFILE_T_HASU1,
    mAc_PROFILE_T_HAT1,
    mAc_PROFILE_T_ZINNIA1,
    mAc_PROFILE_T_BISCUS3,
    mAc_PROFILE_T_BISCUS4,
    mAc_PROFILE_T_ZINNIA2,
    mAc_PROFILE_T_HAT2,
    mAc_PROFILE_T_HAT3,
    mAc_PROFILE_T_REI1,
    mAc_PROFILE_T_REI2,
    mAc_PROFILE_NPC_SHASHO,
    mAc_PROFILE_T_BAG1,
    mAc_PROFILE_T_BAG2,
    mAc_PROFILE_EV_CASTAWAY,
    mAc_PROFILE_T_COBRA1,
    mAc_PROFILE_BALLOON,
    mAc_PROFILE_NPC_SONCHO,
    mAc_PROFILE_APRILFOOL_CONTROL,
    mAc_PROFILE_EV_MAJIN,
    mAc_PROFILE_HARVEST_NPC0,
    mAc_PROFILE_HARVEST_NPC1,
    mAc_PROFILE_GROUNDHOG_CONTROL,
    mAc_PROFILE_EV_SPEECH_SONCHO,
    mAc_PROFILE_GROUNDHOG_NPC0,
    mAc_PROFILE_EV_TURKEY,
    mAc_PROFILE_GHOG,
    mAc_PROFILE_HTABLE,
    mAc_PROFILE_NPC_HEM,
    mAc_PROFILE_TENT,
    mAc_PROFILE_PTERMINAL,
    mAc_PROFILE_MSCORE_CONTROL,

    mAc_PROFILE_NUM
};
```
