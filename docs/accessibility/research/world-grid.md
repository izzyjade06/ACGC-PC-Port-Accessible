# Town / World Spatial Model (ACGC PC port) — research for the blind-accessibility layer

Repo: `C:/Users/<user>/ACGC-PC-Port` (USA build: `VERSION=0` = `VER_GAFE01_00`, `BUGFIXES` and `TARGET_PC` defined — see `pc/CMakeLists.txt:34-43`).
All paths below are relative to the repo root. Line numbers are from the current tree.

`pc/CMakeLists.txt:381` already globs `pc/src/pc_access*.c` into the build, and `pc/include/pc_access.h` exists (speech + audio cues). New spatial code can simply be another `pc/src/pc_access_world.c` (or similar) that includes game headers such as `m_common_data.h`, `m_field_info.h`, `m_name_table.h`, `m_collision_bg.h`, `m_player_lib.h`, `m_scene_table.h`, `m_random_field.h`, `m_room_type.h`, `m_item_name.h`, `m_island.h`, `m_npc.h`, `m_house.h` (see `pc/src/pc_m_card.c:6-25` for an existing PC file including many game headers).

---------------------------------------------------------------------------------------------------

## 0. TL;DR — the facts an implementer needs most

* **Unit (tile) = 40×40 world units.** **Block (acre) = 16×16 units = 640×640 world units.**
* World X grows **east**, world Z grows **south** (toward the camera). **North = −Z.** Actor yaw `shape_info.rotation.y` (s16): `0x0000`=facing south(+Z), `0x4000`=east(+X), `0x8000`=north(−Z), `0xC000`=west(−X).
* Global unit coords: `ux = (int)(x/40)`, `uz = (int)(z/40)`; block = `ux>>4, uz>>4`; unit-in-block = `ux&15, uz&15`.
* The outdoor field (`SCENE_FG`) is **7×10 blocks** (bx 0..6, bz 0..9). The playable town is **bx 1..5 × bz 1..6** = map labels **A–F (rows, bz 1..6)** × **1–5 (columns, bx 1..5)** → label = `'A'+bz-1`, `'0'+bx` (game itself uses `"QABCDEF"[bz]` and `bx+'0'`, `src/game/m_notice.c:261-279`). bz 7 is ocean, **bz 8 is the island row** (two island acres), bz 0 / bx 0 / bx 6 / bz 9 are borders/offing.
* **Foreground (FG) item layer**: one `u16 mActor_name_t` per unit. Read with `mFI_UtNum2UtFG(ux,uz)` (global units) or `mFI_GetUnitFG(wpos)`; town data lives in `Save_Get(fg)[bz-1][bx-1].items[uz&15][ux&15]`.
* **Buried flag** is *not* in the u16; it is a separate bitfield: `u16 deposit[16]` per acre (row = uz&15, bit = ux&15). Read with `mFI_UtNum2DepositGet(ux,uz)` / `mFI_Wpos2DepositGet(wpos)`. If set, the FG value is the buried item, and the game draws only a *crack* there.
* **Terrain/collision**: one 32-bit `mCoBG_Collision_u` per unit (5 corner/center heights ×10 world units + 6-bit attribute). Read with `mFI_UtNum2UtCol(ux,uz)->data.unit_attribute` etc. **Always use the `.data` bitfields, never `.raw` bit tricks** (PC is little-endian; the decomp's raw-u32 tricks are invalid — see the `#ifdef TARGET_PC` fix in `src/game/m_collision_bg_info.c_inc:429-441`).
* Acre kind (what's in an acre) = `mRF_BLOCKKIND_*` bitfield: `mFI_BkNum2BlockKind(bx,bz)` (current field only) or the always-valid town array `g_block_kind_p[bz*7+bx]`; find an acre by kind with `mFI_BlockKind2BkNum(&bx,&bz,kind)`.
* Current scene: `Save_Get(scene_no)` (enum `SCENE_*`). Indoors: `Common_Get(field_type) != mFI_FIELDTYPE2_FG` or `Common_Get(field_draw_type) == FIELD_DRAW_TYPE_INDOORS`. Every indoor room is a **1×1-block field** with the **same 40-unit grid** (units 0..15).
* Player: `PLAYER_ACTOR* p = GET_PLAYER_ACTOR_NOW();` position `p->actor_class.world.position`, yaw `p->actor_class.shape_info.rotation.y`, and the game already computes **`p->item_in_front`** and **`p->forward_ut_pos`** every frame (`src/game/m_player_other_func.c_inc:205-235`).
* Item names: `mIN_copy_name_str(u8 dst[16], item)` (game charset, space padded) handles ITEM1 / furniture / signboards. **Scenery (trees, rocks, flowers, weeds, holes…), structures, NPC houses need our own name table** (Section 2.4).
* Avoid calling game functions that touch the RNG / statics (e.g. `mFI_GetDigStatus`, `mFI_GetWaveUtinBlock`, `bg_item_fg_sub_dig2take_conv` for `SHINE_SPOT`, `mFI_GetItemTable`). Section 6.7.
* **PC port default: `borderless_acres = 1`** (`pc/src/pc_settings.c:18,60,143-149` → `g_mPlib_wade_disabled`). Acre "wade" transitions don't happen; the player walks continuously across acres and actors in the 3×3 acres around the player are spawned (`src/actor/ac_birth_control.c:65-75, 435`).

---------------------------------------------------------------------------------------------------

## 1. Coordinate systems

### 1.1 Constants (verbatim)

`include/m_field_make.h:19-40`
```c
#define BLOCK_X_NUM 7
#define BLOCK_Z_NUM 10
#define BLOCK_TOTAL_NUM (BLOCK_X_NUM * BLOCK_Z_NUM)

#define FG_BLOCK_X_NUM (BLOCK_X_NUM - 2) /* 5 */
#define FG_BLOCK_Z_NUM (BLOCK_Z_NUM - 4) /* 6 */
#define FG_BLOCK_TOTAL_NUM (FG_BLOCK_X_NUM * FG_BLOCK_Z_NUM)

#define UT_BASE_NUM 16
#define UT_X_NUM UT_BASE_NUM /* Spaces per block (acre) in x direction */
#define UT_Z_NUM UT_BASE_NUM /* Spaces per block (acre) in z direction */
#define UT_TOTAL_NUM (UT_X_NUM * UT_Z_NUM)

#define IDX_2_UT_X(idx) ((idx) & (UT_X_NUM - 1))
#define IDX_2_UT_Z(idx) (((idx) / UT_X_NUM) & (UT_Z_NUM - 1))

#define FGIDX_2_BLOCK_X(idx) ((idx) % FG_BLOCK_X_NUM + 1)
#define FGIDX_2_BLOCK_Z(idx) ((idx) / FG_BLOCK_X_NUM + 1)
#define FGBLOCKXZ_2_FGIDX(x, z) ((z) * FG_BLOCK_X_NUM + (x))

#define BLOCKXZ_2_BLOCKIDX(x, z) ((z) * BLOCK_X_NUM + (x))
#define UNITXZ_2_UNIT(x, z) ((z) * UT_X_NUM + (x))

#define mFM_VISIBLE_BLOCK_NUM 4 /* number of visible blocks (nearest to the Player) */
```

`include/m_field_info.h:15-49`
```c
/* acre unit world size */
#define mFI_UNIT_BASE_SIZE 40
#define mFI_UNIT_BASE_SIZE_F ((f32)mFI_UNIT_BASE_SIZE)
#define mFI_UT_WORLDSIZE_X mFI_UNIT_BASE_SIZE
#define mFI_UT_WORLDSIZE_Z mFI_UNIT_BASE_SIZE
#define mFI_UT_WORLDSIZE_X_F ((f32)mFI_UT_WORLDSIZE_X)
#define mFI_UT_WORLDSIZE_Z_F ((f32)mFI_UT_WORLDSIZE_Z)
#define mFI_UT_WORLDSIZE_HALF_X_F (mFI_UT_WORLDSIZE_X_F / 2.0f)
#define mFI_UT_WORLDSIZE_HALF_Z_F (mFI_UT_WORLDSIZE_X_F / 2.0f)
#define mFI_BK_WORLDSIZE_BASE (mFI_UNIT_BASE_SIZE * UT_BASE_NUM)      /* 640 */
...
#define mFI_POS2UT(pos) ((int)((pos) / mFI_UNIT_BASE_SIZE_F))
#define mFI_BK_UT_2_POS(bk, ut) (((bk) * UT_BASE_NUM + (ut)) * mFI_UNIT_BASE_SIZE_F)
#define mFI_ROW_TO_CHARSTR(row) ((row) + 'A')
#define mFI_COL_TO_CHARSTR(col) ((col) + '0')
```

### 1.2 Axes, origin, heights

* World origin (0,0,0) is the **north-west corner of block (0,0)** (the top-left border acre). Outdoor world extent: X ∈ [0, 4480), Z ∈ [0, 6400). Indoors X,Z ∈ [0, 640) (one block).
* Y is up. Ground height of a unit = `collision.center * 10 + blockBaseHeight`, where `blockBaseHeight = combi.height * 120` (`mFI_UtNum2BaseHeight`, `src/game/m_field_info.c:649-660`). Typical outdoor ground is `center=4` (40 units) on the lowest tier, 160 on tier 2, 280 on tier 3. Water/river beds are `center=0`.
* "Cliff tier" (layer) of a position: `mCoBG_GetLayer(&pos)` → `mCoBG_LAYER0/1/2` (`src/game/m_collision_bg_info.c_inc:1136-1154`: <100 → 0, <220 → 1 (only if the town has 3 tiers, `mRF_CheckFieldStep3()`), else 2).
* Yaw/facing: the game's own "in front" probe (`src/game/m_player_other_func.c_inc:205-235`):
  ```c
  pos.x = actor->world.position.x + 0.00061037019f * sins(rot);   /* 0.00061037 * 32767 = 20 world units */
  pos.z = actor->world.position.z + 0.00061037019f * coss(rot);
  ```
  so `rot=0` → +Z (south). 8-way compass from yaw: `dir8 = ((u16)(rot + 0x1000)) >> 13` → 0=S,1=SE,2=E,3=NE,4=N,5=NW,6=W,7=SW (this matches `mSc_DIRECT_*` in `include/m_scene.h:17-28` and the angle table in `src/game/m_scene.c:391-400`).

### 1.3 Town block grid (SCENE_FG, 7×10)

```
          bx: 0        1     2     3     4     5        6
bz 0     border   (top cliff border row, no FG)            border
bz 1     tunnel |  A-1   A-2   A-3   A-4   A-5  | tunnel    <- railroad row (station A-3, shop/post/dump also on rails)
bz 2     border |  B-1   B-2   B-3*  B-4   B-5  | border    * player houses acre is always (3,2) = B-3
bz 3            |  C-1   ...                    |
bz 4            |  D-1   ...                    |
bz 5            |  E-1   ...                    |
bz 6            |  F-1   F-2   F-3   F-4   F-5  |           <- beach row (sandy beach acres, dock/port, tailor's)
bz 7     ocean (no FG, l_fg_outer_fill = RSV_NO)
bz 8     ocean ... island acres at 2 consecutive bx (mFI_GetIslandBlockNumX) ... ocean   (mISL_BLOCK_Z = 8)
bz 9     offing/ocean
```
Evidence: `mFM_SetFgUtPtoSaveData` (`src/game/m_field_make.c:161-184`) maps blocks `bx 1..5, bz 1..6` to `Save_Get(fg[bz-1][bx-1])`, island blocks to `Save_Get(island.fgblock[0][0|1])`, everything else to the shared static `l_fg_outer_fill` (all `RSV_NO`). Station (3,1) and player houses (3,2) are hard-coded in `mFI_SetTreasure` (`src/game/m_field_info.c:3400-3405`) and `mCoBG_CheckAcceptDesignSign` (`src/game/m_collision_bg_info.c_inc:692-693`). Sandy beach acres = `{1..5, 6}` + island (`src/game/m_field_info.c:3029-3030`).

Global unit ranges: town `ux 16..95, uz 16..111`; island `uz 128..143`; whole field `ux 0..111, uz 0..159`.

### 1.4 Conversion functions (all extern, `include/m_field_info.h`; impl `src/game/m_field_info.c`)

| Function | Line | What it does |
|---|---|---|
| `int mFI_WposX2UtNumX(f32 x)` / `mFI_WposZ2UtNumZ(f32 z)` | 297/301 | `(int)(x/40)` |
| `int mFI_Wpos2UtNum(int* ux,int* uz, xyz_t wpos)` | 305 | global unit; returns FALSE if outside field (x<0 or x>maxX*640 …) |
| `int mFI_Wpos2UtNum_inBlock(int* ux,int* uz, xyz_t)` | 338 | unit within block (`&0xF`) |
| `int mFI_Wpos2BlockNum(int* bx,int* bz, xyz_t)` | 358 | block; returns `mFI_BlockCheck` |
| `int mFI_Wpos2BkandUtNuminBlock(int*bx,int*bz,int*ux,int*uz, xyz_t)` | 365 | both in one call |
| `int mFI_UtNum2CenterWpos(xyz_t* out, int ux,int uz)` | 317 | center of global unit (y untouched!) |
| `int mFI_Wpos2UtCenterWpos(xyz_t* out, xyz_t src)` | 327 | snap to unit center, keeps y |
| `void mFI_BkandUtNum2Wpos(xyz_t*, int bx,int bz,int ux,int uz)` | 471 | NW corner of unit, y=0 |
| `void mFI_BkandUtNum2CenterWpos(xyz_t*, bx,bz,ux,uz)` | 485 | center of unit, y=0 |
| `int mFI_BkNum2WposXZ(f32*x,f32*z,int bx,int bz)` | 453 | NW corner of block |
| `void mFI_UtNum2PosXZInBk(f32*x,f32*z,int ux,int uz)` | 466 | unit NW corner offset inside block |
| `int mFI_WpostoLposInBK(xyz_t* lpos, xyz_t wpos)` / `mFI_LposInBKtoWpos` | 406/417 | world <-> block-local |
| `int mFI_BlockCheck(int bx,int bz)` | 267 | in range and not `BG_TYPE_292` (null acre) |
| `int mFI_UtNumCheck(int ux,int uz,int bxmax,int bzmax)` | 278 | range test |
| `u8 mFI_GetBlockXMax()/ZMax()` | 87/97 | 7/10 outdoors, 1/1 indoors, 0 if no field |
| `int mFI_GetBlockNum(bx,bz)` | 257 | `bx + bz*bxmax` (index into `g_fdinfo->block_info`) |
| `f32 mFI_GetBlockWidth()/Height()` | 107/182 | room size in world units (indoors) — see §5.4 |
| `f32 mFI_UtNum2BaseHeight(ux,uz)` / `mFI_BkNum2BaseHeight(bx,bz)` | 649/662 | block base Y (`height*120`), 10000.0f if invalid |
| `int mFI_ScrollCheck(xyz_t, u8 dir)` | 425 | is the neighbor block (mFI_MOVEDIR_*) valid |

Unit center in world: `x = ux*40 + 20`, `z = uz*40 + 20`. Y for a point: `mCoBG_GetBgY_OnlyCenter_FromWpos(pos, 0.0f)` (current height, incl. structure raises) or `mCoBG_GetBgY_OnlyCenter_FromWpos2(pos, 0.0f)` (original "keep" height) — `src/game/m_collision_bg_info.c_inc:46-79`.

Static (not callable) helpers worth re-implementing: `mFI_UtNum2BlockNum` (`m_field_info.c:377`, just `>>4` with negative handling) and `mFI_GetUtNumInBK` (`:392`, `&0xF`).

### 1.5 Indoors

Every room scene is a 1×1-block field (`src/data/field/field_data.c`, e.g. lines 345-357 for `SCENE_MY_ROOM_S`), so `mFI_GetBlockXMax()==1`, units 0..15, same 40-unit size. `mFI_UtNum2UtFG`, `mFI_UtNum2UtCol`, `mFI_Wpos2UtNum` all work unchanged. Details in §5.4.

### 1.6 Field info root struct (how everything hangs off a global)

`include/m_field_make.h` (verbatim excerpts):
```c
typedef struct block_combination_s {
    /* 0x00 */ u16 combination_type : 14; /* acre type index */
    /* 0x00 */ u16 height : 2;            /* 0, 1, 2, or 3 (unused) */
} mFM_combination_c;

typedef struct fg_items_s {
    /* 0x000 */ mActor_name_t items[UT_Z_NUM][UT_X_NUM];
} mFM_fg_c;

typedef struct block_combo_s {
    /* 0x00 */ mActor_name_t bg_id;
    /* 0x02 */ mActor_name_t fg_id;
    /* 0x05 */ u8 type;
} mFM_combo_info_c;

typedef struct field_bg_sound_source_s {
    s16 kind;
    xyz_t pos;
} mFM_bg_sound_source_c;

typedef struct field_bg_info_s {
    mFM_combination_c bg_id;
    Gfx* opaque_gfx;
    Gfx* translucent_gfx;
    EVW_ANIME_DATA* animation;
    s8 animation_count;
    u8 block_type;
    u32 block_kind;
    int rom_start_addr;
    int rom_size;
    mCoBG_Collision_u collision[UT_Z_NUM][UT_X_NUM];
    u8 keep_h[UT_Z_NUM][UT_X_NUM]; // base height?
    mFM_bg_sound_source_c sound_source[mFM_SOUND_SOURCE_NUM];
} mFM_bg_info_c;

typedef struct field_fg_move_actor_s {
    mActor_name_t name_id;
    u8 ut_x;
    u8 ut_z;
    s8 npc_info_idx;
    s16 arg;
} mFM_move_actor_c;

typedef struct field_fg_info_s {
    mActor_name_t fg_id;
    mActor_name_t* items_p;
    u16* deposit_p;
    mFM_move_actor_c move_actors[mFM_MOVE_ACTOR_NUM];
    u16 move_actor_bit_data;
    u8 haniwa_step[mFM_HANIWA_STEP_NUM];
} mFM_fg_info_c;

typedef struct field_block_info_s {
    mFM_bg_info_c bg_info;
    mFM_fg_info_c fg_info;
} mFM_block_info_c;

typedef struct field_info_s {
    mActor_name_t field_id;
    u32 _04; // only set, never read?
    mFM_field_draw_info_c bg_draw_info[mFM_VISIBLE_BLOCK_NUM];
    u8* bg_display_list_p[mFM_VISIBLE_BLOCK_NUM];
    mFM_field_pal_c field_palette;
    mFM_block_info_c* block_info;
    mActor_name_t** fg2_p;
    int last_bg_idx[mFM_VISIBLE_BLOCK_NUM];
    u16 bg_max;
    u8 bg_num;
    u8 update_fg;
    u8 born_item;
    u8 born_actor;
    u8 block_x_max;
    u8 block_z_max;
} mFM_fdinfo_c;

extern u8* g_block_type_p;     /* [BLOCK_TOTAL_NUM], town-level, always valid (from Save combi_table) */
extern int* g_block_kind_p;    /* [BLOCK_TOTAL_NUM], town-level, always valid */
extern mFM_fdinfo_c* g_fdinfo; /* current scene's field; NULL between scenes */
```
* `g_fdinfo` is created by `mFM_FieldInit` → `mFM_MakeField` (`src/game/m_field_make.c:1216`, `:729`) for **every** scene, freed in `mFM_Field_dt`. Guard every use with `mFI_CheckFieldData()` (`m_field_info.c:30`).
* **All** blocks of the current field have full collision data (copied from static BG data at field init, `mFM_SetBG` `:257-272`), so collision for any town unit is queryable at any time while outdoors — not just visible acres.
* `g_block_type_p / g_block_kind_p` point at static arrays filled from `Save_Get(combi_table)` (`m_field_make.c:1381-1432`), valid indoors too.

Save/common data (`include/m_common_data.h:81-160, 186-255`):
```c
/* inside struct Save_s (Save_Get(x) == common_data.save.save.x) */
/* 0x000014 */ int scene_no;
/* 0x009120 */ mLd_land_info_c land_info;                            /* town name & id */
/* 0x009CE8 */ mHm_hs_c homes[PLAYER_NUM];                              /* player house data */
/* 0x0137A8 */ mFM_fg_c fg[FG_BLOCK_Z_NUM][FG_BLOCK_X_NUM];             /* fg items */
/* 0x0173A8 */ mFM_combination_c combi_table[BLOCK_Z_NUM][BLOCK_X_NUM]; /* acre 'combination' data */
/* 0x017438 */ Animal_c animals[ANIMAL_NUM_MAX];                        /* villagers in town */
/* 0x020688 */ mActor_name_t fruit;  /* town fruit type */
/* 0x02068A */ u8 house_arrangement; /* 2 bits for each player for the # of house they own */
/* 0x020F1C */ u16 deposit[FG_BLOCK_X_NUM * FG_BLOCK_Z_NUM][UT_Z_NUM]; /* buried flags */
/* ... island (Island_c) also lives in Save: Save_Get(island) */
/* inside common_data_t (Common_Get(x)) */
/* 0x026001 */ u8 field_type;        /* mFI_FIELDTYPE2_* */
/* 0x026002 */ u8 field_draw_type;   /* FIELD_DRAW_TYPE_* */
/* 0x026003 */ u8 player_no;
/* 0x026004 */ int last_scene_no;
/* 0x02600C */ Clip_c clip;           /* clip.my_room_clip, clip.structure_clip, ... */
/* 0x02651C */ mActor_name_t house_owner_name;
/* 0x028530 */ Door_data_c door_data;
/* 0x028544 */ Door_data_c structure_exit_door_data; /* where you reappear outside */
/* 0x028590 */ u8 remove_cut_tree_info_bitfield;
/* 0x0285BE */ s8 player_actor_exists;
#define Common_Get(name) (common_data.name)
#define Save_Get(name) (Common_Get(save.save.name))
```
The PC save loader byte-swaps the GCI into native order, so all Save data in memory is host-endian (`pc/src/pc_save_bswap.c`). FG template data loaded from ARAM is swapped at load (`src/game/m_field_make.c:16-30, 528-530`).

`GAME_PLAY` (`include/m_play.h:78-125`) relevant fields: `s16 scene_id; mFI_block_tbl_c block_table; mFI_block_tbl_c last_block_table; Actor_info actor_info; Door_info_c door_info; int next_scene_no; u8 fb_wipe_mode;`. `gamePT` (`include/game.h:79`) is the current `GAME*`; it is a `GAME_PLAY` only while `gamePT->exec == play_main`.

---------------------------------------------------------------------------------------------------

## 2. The item / foreground (FG) layer

### 2.1 Where FG is stored

| Context | Storage | Set up in |
|---|---|---|
| Town acre (bx 1..5, bz 1..6) | `Save_Get(fg[bz-1][bx-1]).items[16][16]` | `mFM_SetFgUtPtoSaveData` `src/game/m_field_make.c:161` |
| Island acres (bz 8) | `Save_Get(island.fgblock[0][0 or 1])` (`include/m_island.h:84`) | same |
| Border/ocean acres | shared static `l_fg_outer_fill` (all `RSV_NO`) — **read only!** | same |
| Player house floor | `Save_Get(homes[owner]).floors[floor].layer_main` (+ layers 1-3 via `g_fdinfo->fg2_p[]`) | `mFM_SetFgUtPtoHomeInfo` `:186`, `:833-851` |
| Island cottage | `Save_Get(island).cottage.room.layer_main` | `:199` |
| Other rooms (shops, museum, NPC houses, police, post…) | `zelda_malloc`'d 16×16 filled from FG template data (`RESOURCE_FGDATA` / `FGNPCDATA`) | `:813-831`, `mFM_SetFG :274` |
| NPC house second layer | malloc'd `fg2_p[0]` | `:852-858`, `mFM_SetFG2 :311` |

Pointer per block: `g_fdinfo->block_info[bx + bz*bxmax].fg_info.items_p` (row-major `[uz][ux]`).

### 2.2 Reading functions (extern; `src/game/m_field_info.c`)

| Function | Line | Notes |
|---|---|---|
| `mActor_name_t* mFI_UtNum2UtFG(int ux,int uz)` | 1212 | global units; NULL if out of range / no items |
| `mActor_name_t* mFI_GetUnitFG(xyz_t wpos)` | 1261 | world pos |
| `mActor_name_t* mFI_GetUnitFG2(xyz_t wpos)` | 1272 | **layer 1** (items placed on top of furniture) — rooms only (needs `fg2_p`, bx=bz=0) |
| `mActor_name_t* mFI_BkNumtoUtFGTop(int bx,int bz)` | 1186 | pointer to the block's 256 items |
| `mActor_name_t* mFI_BkNum2UtFGTop_layer(int bx,int bz,int layer)` | 1198 | rooms: layer 0..3 (`mHm_LAYER_NUM`=4) |
| `int mFI_GetBlockUtNum2FG(mActor_name_t* out,int bx,int bz,int ux,int uz)` | 1283 | block-local, writes RSV_NO on failure |
| `int mFI_SearchFGInBlock(int*ux,int*uz, mActor_name_t item,int bx,int bz)` | 1809 | first unit holding exact item |
| `int mFI_GetItemNumOnBlock(bx,bz,min,max)` | 1701 | count items in range in a block |
| `int mFI_GetItemNumOnBlockInField(bx,bz,min,max)` | 1719 | same but from Save fg (works indoors) |
| `int mFI_GetItemNumField(min,max)` | 1767 | whole current field |
| `int mFI_CheckFGExist(mActor_name_t* list,int n)` | 1832 | any of list exists |
| `int mFI_search_unit_around(xyz_t* wpos, mActor_name_t item)` | 1630 | 3×3 search; moves `*wpos` to hit |
| `u16* mFI_GetDepositP(int bx,int bz)` | 2105 | buried bitfield for a block (works indoors: falls back to Save) |
| `int mFI_UtNum2DepositGet(int ux,int uz)` | 2240 | buried? (global units) |
| `int mFI_Wpos2DepositGet(xyz_t wpos)` | 2260 | buried? (world pos) |
| `int mFI_GetBlockDeposit(u16* deposit_p,int ux,int uz)` | 2185 | buried? (block-local) |
| `int mFI_CheckItemNoHole(mActor_name_t)` | 2268 | `HOLE00..HOLE24 || HOLE_SHINE` |
| `int mFI_CheckFGNpcOn(mActor_name_t)` | 2778 | "an NPC may stand here": EMPTY, saplings, flowers, weeds, any FTR/ITEM1/WARP/ITEM2 |
| `int mFI_FGisUpDate()` | 1573 | `g_fdinfo->update_fg` (set by `mFI_SetFG_common(...,TRUE)`, cleared each frame by bg_item's `mFI_GetItemTable`) — transient, don't rely on it |

Deposit layout: `deposit[ut_z] >> ut_x & 1` (`mFI_GetLineDeposit`, `:2144`). Town: `Save_Get(deposit[(bx-1)+(bz-1)*5])`; island: `Save_Get(island).deposit[0|1]`.

### 2.3 How a u16 `mActor_name_t` is encoded

`include/m_name_table.h:19-58, 204-206` (verbatim):
```c
enum {
  NAME_TYPE_ITEM0,  /* Scenery items */        // 0x0xxx
  NAME_TYPE_FTR0,   /* Furniture 0 */          // 0x1xxx
  NAME_TYPE_ITEM1,  /* Obtainable items */     // 0x2xxx
  NAME_TYPE_FTR1,   /* Furniture 1 */          // 0x3xxx
  NAME_TYPE_WARP,   /* Loading zones */        // 0x4xxx
  NAME_TYPE_STRUCT, /* Structures */           // 0x5xxx
  NAME_TYPE_PAD6,   /* Unused? */
  NAME_TYPE_PAD7,   /* Unused? */
  NAME_TYPE_ITEM2,  /* Misc items */           // 0x8xxx
  NAME_TYPE_ACTOR,  /* Actors */               // 0x9xxx
  NAME_TYPE_PROPS,  /* Props */                // 0xAxxx
  NAME_TYPE_PADB,   /* Unused? */
  NAME_TYPE_PADC,   /* Unused? */
  NAME_TYPE_SPNPC,  /* Special NPCs */         // 0xDxxx
  NAME_TYPE_NPC,    /* Villager NPCs */        // 0xExxx
  NAME_TYPE_PAD15,  /* Unused? */              // 0xFxxx (DUMMY_*, RSV_*)
  NAME_TYPE_NUM
};
#define ITEM0_CAT_OBJ 0      /* 0x00xx */
#define ITEM0_CAT_PLANT 8    /* 0x08xx trees/flowers */
#define ITEM0_CAT_SIGN 9     /* 0x09xx player signboards */
enum { ITEM1_CAT_PAPER, ITEM1_CAT_MONEY, ITEM1_CAT_TOOL, ITEM1_CAT_FISH, ITEM1_CAT_CLOTH, ITEM1_CAT_ETC,
       ITEM1_CAT_CARPET, ITEM1_CAT_WALL, ITEM1_CAT_FRUIT, ITEM1_CAT_PLANT, ITEM1_CAT_MINIDISK,
       ITEM1_CAT_DUMMY /* diaries */, ITEM1_CAT_TICKET, ITEM1_CAT_INSECT, ITEM1_CAT_HUKUBUKURO, ITEM1_CAT_KABU,
       ITEM1_CAT_NUM };
#define ITEM_NAME_GET_TYPE(n) (((n) & 0xF000) >> 12)
#define ITEM_NAME_GET_CAT(n) (((n) & 0x0F00) >> 8)
#define ITEM_NAME_GET_INDEX(n) ((mActor_name_t)(n) & 0xFF)
```

ITEM1 category bases (`include/m_name_table.h:1939-2781`): paper `0x2000` (4 stack sizes × 64), money `0x2100` (`ITM_MONEY_1000`=0x2100, `_10000`=0x2101, `_30000`=0x2102, `_100`=0x2103), tools `0x2200` (`ITM_NET`=0x2200, `ITM_AXE`=0x2201, `ITM_SHOVEL`=0x2202, `ITM_ROD`=0x2203, umbrellas 0x2204..), fish `0x2300` (40), clothes `0x2400` (255), etc `0x2500` (see below), carpets `0x2600`, wallpaper `0x2700`, fruit `0x2800` (`APPLE 0x2800, CHERRY, PEAR, PEACH, ORANGE, MUSHROOM, CANDY, COCONUT 0x2807`), plants `0x2900` (`ITM_SAPLING`, `ITM_CEDAR_SAPLING`, flower bags 0x2902-0x290A), music `0x2A00`, diaries `0x2B00`, tickets `0x2C00`, insects `0x2D00` (+spirits 0x2D28-0x2D2C), fukubukuro `0x2E00`, turnips `0x2F00`.

`ITM_ETC_START 0x2500` notable: `ITM_DUST0_EMPTY_CAN 0x250E`, `ITM_DUST1_BOOT 0x250F`, `ITM_DUST2_OLD_TIRE 0x2510`, **`ITM_FOSSIL 0x2511`** (unidentified fossil), `ITM_PITFALL 0x2512`, `ITM_FORTUNE_SLIP 0x2513`, **shells `ITM_SHELL0..7` = 0x2514..0x251B**, `ITM_PRESENT 0x251C`, `ITM_TOWN_MAP 0x251D`, `ITM_SIGNBOARD 0x251E`.

Furniture: `FTR0_START 0x1000`, `FTR1_START 0x3000`; each furniture has 4 consecutive IDs for its rotation: low 2 bits = `mRmTp_DIRECT_SOUTH/EAST/NORTH/WEST` (`FTR_GET_ROTATION(f) ((f)&3)`, `include/m_room_type.h:117-120`). Furniture index ↔ item: `mRmTp_FtrItemNo2FtrIdx` / `mRmTp_FtrIdx2FtrItemNo` (`src/game/m_room_type.c:2476, 2488`). Gyroids: `HANIWA_START..HANIWA_END` (FTR range, `IS_ITEM_HANIWA`); fossils as furniture `FTR_DINO_START..FTR_DINO_END`.

### 2.4 Complete ITEM0 (scenery) table — needs an accessibility-side name table

`include/m_name_table.h:563-869` (values computed):

| Value | Name | Meaning / category | Blocks walking? |
|---|---|---|---|
| 0x0000 | `EMPTY_NO` | nothing | no |
| 0x0001-0x0004 | `TREE_STUMP001..004` | tree stump (001 = from smallest tree … 004 = from full tree; `bg_item_fg_sub` `src/game/m_name_table.c:211`) | yes (column r=10/18) |
| 0x0005, 0x0006 | `FENCE0`, `FENCE1` | fence | yes (height +40, see §3.6) |
| 0x0007, 0x000B | `MESSAGE_BOARD0/1` | town bulletin board | yes (height) |
| 0x0008-0x000A | `GRASS_A..C` | weeds | no |
| 0x000C, 0x000D | `MAP_BOARD0/1` | town map board | yes (height +70) |
| 0x000E, 0x000F | `MUSIC_BOARD0/1` | town tune board | yes (height +70) |
| 0x0010 | `WOOD_FENCE` | wooden fence | yes (height) |
| 0x0011-0x0029 | `HOLE00..HOLE24` | dug hole (25 terrain-fit shapes) | yes (column when on ground) |
| 0x002A-0x0042 | `BURIED_PITFALL_HOLE00..24` | **buried pitfall seed (trap!)** — not flagged in deposit | no |
| 0x0043-0x005B | `BURIED_PITFALL_HOLE_RSV00..24` | reserved pitfall variant | no |
| 0x005C | `SHINE_SPOT` | glowing "money spot" (dig → bells) | no |
| 0x005D | `HOLE_SHINE` | hole dug at a shine spot | yes |
| 0x005E | `TREE_BEES` | grown tree with beehive | yes |
| 0x005F | `TREE_FTR` | grown tree hiding furniture | yes |
| 0x0060 | `TREE_LIGHTS` | festive (Christmas) lit tree | yes |
| 0x0061 | `TREE_PRESENT` | tree with present | yes |
| 0x0062 | `HONEYCOMB` | honeycomb | no |
| 0x0063-0x0067 | `ROCK_A..E` | rock (5 looks) | yes (column) |
| 0x0068 | `FLOWER_SEED` | planted flower seed | no |
| 0x0069 | `TREE_BELLS` | tree hiding bells | yes |
| 0x006A-0x006E | `MONEY_ROCK_A..E` | today's money rock (hit with shovel/axe → bells) | yes |
| 0x006F | `MONEY_FLOWER_SEED` | counted as a money rock by `IS_ITEM_ROCK` / `mNT_ItIsStoneCoin10` | yes |
| 0x0070-0x0073 | `TREE_PALM_STUMP001..004` | palm stump | yes |
| 0x0074-0x0077 | `CEDAR_TREE_STUMP001..004` | cedar stump | yes |
| 0x0078/79/7A | `CEDAR_TREE_BELLS/FTR/BEES` | cedar variants | yes |
| 0x007B-0x007E | `GOLD_TREE_STUMP001..004` | golden tree stump | yes |
| 0x007F/80/81 | `GOLD_TREE_BELLS/FTR/BEES` | golden tree variants | yes |
| 0x0082 | `CEDAR_TREE_LIGHTS` | festive cedar | yes |

`ENV_START 0x0800` plants (`include/m_name_table.h:710-832`):

| Range | Tree | Stages |
|---|---|---|
| 0x0800-0x0804 | normal tree | `TREE_SAPLING, TREE_S0, TREE_S1, TREE_S2, TREE` (full) |
| 0x0805-0x080C | apple | `SAPLING, S0, S1, S2, NOFRUIT_0, NOFRUIT_1, NOFRUIT_2, FRUIT` |
| 0x080D-0x0814 | orange | same layout |
| 0x0815-0x081C | peach | same |
| 0x081D-0x0824 | pear | same |
| 0x0825-0x082C | cherry | same |
| 0x082D-0x0831 | money tree 1,000 | `SAPLING, S0, S1, S2, (full w/ bells)` |
| 0x0832-0x0836 | money tree 10,000 | same |
| 0x0837-0x083B | money tree 30,000 | same |
| 0x083C-0x0844 | flower leaves (unused stage) `FLOWER_LEAVES_*` | pansies ×3, cosmos ×3, tulips ×3 |
| 0x0845-0x084D | **flowers** `FLOWER_PANSIES0(white),1(purple),2(yellow), COSMOS0(yellow),1(purple),2(blue), TULIP0(red),1(white),2(yellow)` | |
| 0x084E | `DEAD_SAPLING` | |
| 0x084F-0x0853 | money tree 100 | |
| 0x0854-0x085B | palm (`TREE_PALM_SAPLING..TREE_PALM_FRUIT`, coconuts) | |
| 0x085C | `DEAD_PALM_SAPLING` | |
| 0x085D-0x0861 | cedar `CEDAR_TREE_SAPLING..CEDAR_TREE` | |
| 0x0862 | `DEAD_CEDAR_SAPLING` | |
| 0x0863-0x0868 | golden tree `GOLD_TREE_SAPLING, S0, S1, S2, GOLD_TREE_SHOVEL (full w/ golden shovel), GOLD_TREE` | |
| 0x0869 | `DEAD_GOLD_SAPLING` | |
| 0x0900-0x0920 | `SIGNBOARD0_PLR0 … SIGNBOARD7_PLR3, SIGNBOARD` | player-placed design signboard | yes (column) |

Ready-made classification macros (`include/m_name_table.h:250-558`): `IS_ITEM_FLOWER`, `IS_ITEM_GROWN_FLOWER`, `IS_ITEM_ALIVE_TREE`, `IS_ITEM_DEAD_SAPLING`, `IS_ITEM_TREE`, `IS_ITEM_GROWN_TREE`, `IS_ITEM_SMALL_TREE` (S0), `IS_ITEM_MED_TREE` (S1), `IS_ITEM_LARGE_TREE` (S2), `IS_ITEM_FULL_TREE`, `IS_ITEM_SHAKEABLE_TREE`, `IS_ITEM_HITTABLE_TREE`, `IS_ITEM_BEE_TREE`, `IS_ITEM_XMAS_TREE`, `IS_ITEM_PALM_TREE`, `IS_ITEM_TREE_STUMP`, `IS_ITEM_STONE` (plain rock), `IS_ITEM_STONE_TC` (money rock), `IS_ITEM_ROCK`, `IS_ITEM_GRASS` (weeds), `IS_ITEM_HANIWA`, `ITEM_IS_HOLE`, `ITEM_IS_BURIED_PITFALL_HOLE`, `ITEM_IS_PLAYER_HOUSE`, `ITEM_IS_NPC_HOUSE`, `ITEM_IS_DUMMY_NPC_HOUSE`, `ITEM_IS_SIGNBOARD`, `ITEM_IS_SIGN` (`DUMMY_RESERVE`||signboard), `ITEM_IS_DUMMY_MAILBOX`, `ITEM_IS_FTR`, `ITEM_IS_ITEM1`, `ITEM_IS_FISH/INSECT/CLOTH/PAPER`, `IS_ITEM_DIARY`, `ITEM_IS_TOOL`, `ITEM_IS_UMBRELLA`, `ITEM_IS_FLOWER_BAG`.
Tree helpers: `int FGTreeType_check(mActor_name_t)` → `mNT_TREE_TYPE_NORMAL/PALM/CEDAR/GOLD` (`src/game/m_name_table.c:357`); `mNT_ItIsStump` (`:378`); fruit tree "has fruit" = `TREE_<FRUIT>_FRUIT` or `TREE_PALM_FRUIT`; `*_NOFRUIT_0..2` = full-grown, fruit regrowing.

### 2.5 Buried things, digging

* Buried = `deposit` bit set + FG holds the item (`ITM_FOSSIL`, gyroid FTR, any item the player buried, treasure). Placement: `mMsm_DepositItemBlock` (`src/game/m_museum.c:432-466`) sets `*fg = item; deposit[ut_z] |= 1<<ut_x`. The renderer shows a **crack** instead of the item (`src/bg_item/bg_item_common.c_inc:2585-2620`), so a sighted player knows "something is buried here" but not what → announce "buried object (crack)" without identity (optionally identify fossils, since they have a distinctive star crack in the real game? — not modeled; treat all cracks alike).
* Buried pitfall: FG = `BURIED_PITFALL_HOLE_START + hole_shape` with **no** deposit bit (`m_museum.c:448-455`). Stepping on it triggers the fall. Worth a hazard warning (sighted players see a faint crack — game draws pitfalls via bg_item; treat as visible hazard).
* `SHINE_SPOT` = glowing spot (dig for bells). `HOLE_SHINE` = the hole after digging it.
* What digging at a unit would do (read-only re-implementation of `mFI_GetDigStatus`, `m_field_info.c:2366-2416`, without its RNG): diggable ground = `mCoBG_CheckHole(wpos)` (attributes HOLE, GRASS0-2, SOIL0-2, SAND, 25, 26, 36, 43-46, 59-62, or slope 63 with all 4 sub-areas diggable; `src/game/m_collision_bg_info.c_inc:467-580`). Then: hole+buried → "get item"; hole → "fill hole"; empty → "dig hole"; flower/weed/stump/sapling → "dig up"; buried item / pitfall / shine → "get".
* Buried-able (can bury here): `mFI_CheckItemNoHole` etc.; placeable = `mCoBG_CheckPlace(wpos)`.

### 2.6 Structures, actor-backed items, placeholders (very important for the scanner)

FG values of type STRUCT/ITEM2/PROPS are **actor spawn markers**. When the acre is loaded (current acre + neighbors in borderless mode) `aBC_setupActor` (`src/actor/ac_birth_control.c:123-185`) spawns the actor and **overwrites the anchor unit**:
* `NAME_TYPE_ITEM2` (0x8xxx, e.g. `ETC_AIRPLANE` 0x8000, `ETC_BALL` 0x8001, snowman balls) → anchor becomes `EMPTY_NO`.
* `NAME_TYPE_PROPS` (0xAxxx: `ACTOR_PROP_MAILBOX0..3` 0xA000-03, `ACTOR_PROP_HANIWA0..3` 0xA004-07 = house gyroids, `SNOWMAN0..8` 0xA008-10, `TRAIN_DOOR` 0xA011, `ACTOR_PROP_VILLAGER_SIGNBOARD` 0xA012) → anchor becomes `RSV_NO` (snowmen → EMPTY).
* `NAME_TYPE_STRUCT` → `structure_clip->setup_actor_proc` (`src/actor/ac_structure_clip.c_inc:100-135`) writes `RSV_NO`, then the actor's init writes a **DUMMY_*** placeholder (table below).
* On actor deletion / scene exit `restore_fgdata` (`src/game/m_actor.c:783-839`) writes the original name back (structures are `ACTOR_PART_ITEM`, which has `restore_flag=TRUE`).

So at any moment the anchor of a building may read as its STRUCT id (acre not spawned), `RSV_NO` (momentarily) or `DUMMY_*` (spawned). A scanner must map both.

Structure ids (`include/m_name_table.h:3040-3137`, verbatim names; values `STRUCTURE_START 0x5800 + n`):
```
DOOR0 0x4000, DOOR1 0x4001 (indoor stairs / door N -> door_info[n]);  EXIT_DOOR 0x4080 (exit to outside), EXIT_DOOR1 0x4081
NPC_HOUSE_START 0x5000 .. NPC_HOUSE_END 0x50EE   (house of villager NPC_START + (id-0x5000), i.e. 0xE000+idx)
HOUSE0..3 0x5800-03 (player houses)  SHOP0..3 0x5804-07 (Nook's: Cranny, Nook 'n' Go, Nookway, Nookington's)
POST_OFFICE 0x5808  TRAIN_STATION 0x5809  TRAIN0/1 0x580A/B  POLICE_STATION 0x580C
WATERFALL_SOUTH/EAST/WEST 0x580D-0F  SIGN00..SIGN20 0x5810-24 (reserved-lot signs, mNT_IS_RESERVE)
WISHING_WELL 0x5825  BROKER_TENT 0x5826 (Redd)  FORTUNE_TENT 0x5827 (Katrina, actor "buggy")  DESIGNER_CAR 0x5828 (Gracie)
KAMAKURA 0x5829  SAKURA_TABLE0/1 0x582A/B  AEROBICS_RADIO 0x582C  FIREWORKS_STALL0/1 0x582D/E
NEWYEAR_SHRINE0/1 0x582F/30  NEWYEAR_TABLE 0x5831  NEWYEAR_COUNTDOWN0/1 0x5832/33
SPORTSFAIR_BALLS_RED/WHITE 0x5834/35  SPORTSFAIR_BASKET_RED/WHITE 0x5836/37  FISHCHECK_STAND0/1 0x5838/39
KOINOBORI_WINDSOCK 0x583A  DUMP 0x583B  WINDMILL0..4 0x583C-40  LOTUS 0x5841  MIKANBOX 0x5842
DOUZOU 0x5843 (statue)  TOUDAI 0x5844 (lighthouse)  GHOG 0x5845 (groundhog)  HTABLE0..2 0x5846-48  TENT 0x5849
MUSEUM 0x584A  BRIDGE_A0/A1 0x584B/4C  NEEDLEWORK_SHOP 0x584D  FLAG 0x584E  BOAT 0x584F
COTTAGE_MY 0x5850  COTTAGE_NPC 0x5851  PORT_SIGN 0x5852   (STRUCTURE_END 0x5853)
```
Placeholders written by spawned actors (grep of `mFI_SetFG_common(DUMMY_…` in `src/actor/`):

| Structure | Placeholder | Writer |
|---|---|---|
| NPC house 0x50nn | `DUMMY_NPC_HOUSE_000 + nn` (0xF005+nn) | `src/actor/ac_house_move.c_inc:503` |
| HOUSE0..3 | `DUMMY_HOUSE0 + idx` (0xF0F3-F6) | `ac_my_house_move.c_inc:480` |
| SHOP0/1/2/3 | `DUMMY_SHOP0`(0xF0F7)/`SHOP1`/`SHOP2`/`SHOP3` | `ac_shop/conveni/super/depart_move.c_inc` |
| POST_OFFICE | `DUMMY_POST_OFFICE` 0xF0FF (**same value as `DUMMY_NEEDLEWORK_SHOP`**) | `ac_post_office_move.c_inc:290` |
| NEEDLEWORK_SHOP | `DUMMY_NEEDLEWORK_SHOP` 0xF0FF | `ac_needlework_shop_move.c_inc:298` |
| TRAIN_STATION | `DUMMY_STATION` 0xF100 | `ac_station_move.c_inc:34` |
| POLICE_STATION | `DUMMY_POLICE_STATION` 0xF101 | `ac_police_box_move.c_inc:136` |
| reserved lot sign | `DUMMY_RESERVE` 0xF102 (also a column obstacle) | `ac_reserve_move.c_inc:68` |
| WISHING_WELL | `DUMMY_SHRINE` 0xF103 | `ac_shrine_move.c_inc:388` |
| BROKER_TENT | `DUMMY_BROKER_SHOP` 0xF104 | `ac_br_shop_move.c_inc:290` |
| FORTUNE_TENT | `DUMMY_BUGGY` 0xF105 | `ac_buggy_move.c_inc:325` |
| DESIGNER_CAR | `DUMMY_CAR` 0xF106 | `ac_s_car_move.c_inc:75` |
| KAMAKURA | `DUMMY_KAMAKURA` 0xF107 | |
| DUMP | `DUMMY_DUMP` 0xF115 | `ac_dump.c:140` |
| MUSEUM | `DUMMY_MUSEUM` 0xF120 | `ac_museum.c:249` |
| BRIDGE_A* | `DUMMY_BRIDGE` 0xF121 | `ac_bridge_a.c:167` |
| FLAG | `DUMMY_FLAG` 0xF122 (column obstacle) | `ac_flag.c:371` |
| COTTAGE_MY / NPC | `DUMMY_COTTAGE_MY` 0xF123 / `DUMMY_COTTAGE_NPC` 0xF124 | |
| BOAT | `DUMMY_BOAT` 0xF128 (same value as `RSV_POLICE_ITEM_0`) | `ac_boat_move.c_inc:613` |
| DOUZOU | `DUMMY_DOUZOU` 0xF11D | |
| house mailboxes (prop) | `DUMMY_MAILBOX0..3` 0xF001-04 (column obstacle) | `ac_mailbox_move.c_inc:206` |
| others | `DUMMY_GOZA, RADIO, YATAI/TUKIMI(0xF10A), MIKUJI, COUNT, COUNT02, TAMA, TURI, KOINOBORI, WINDMILL, LOTUS, MIKANBOX, NAMEPLATE, GHOG, HTABLE, TENT` | |

Reserved values (`include/m_name_table.h:3929-4103`): `RSV_HOLE 0xFE19`, `RSV_TREE 0xFE1A` (column obstacle), `RSV_DOOR 0xFE1B` (door area indoors), `RSV_BRIDGE0/1 0xFE1D/E`, `RSV_FE1C`, `RSV_FE1F`, `RSV_SIGNBOARD 0xFE30` (column obstacle), `RSV_SHOP_* 0xFE00-0xFE18` (shop goods slots), `RSV_CLOTH* 0xFE20-27`, `RSV_ISLAND_FTR0..15 0xFEB3-C2`, **`RSV_WALL_NO 0xFFFE` (indoor wall unit)**, **`RSV_NO 0xFFFF` ("reserved space, can't interact but no collision")**. `RSV_NO` is used for building footprints *and* for the walkable doorstep in front of NPC houses (`ac_house_move.c_inc:5-36`), so it is NOT a walkability signal by itself.

### 2.7 Suggested classifier (pseudo-C, read-only)

```c
typedef enum { K_EMPTY, K_WEED, K_FLOWER, K_SAPLING, K_TREE, K_FRUIT_TREE, K_MONEY_TREE, K_STUMP, K_ROCK, K_MONEY_ROCK,
  K_HOLE, K_PITFALL, K_SHINE, K_FENCE, K_BOARD, K_SIGN, K_ITEM, K_FURNITURE_LEAF, K_SHELL, K_FOSSIL, K_TRASH,
  K_MONEY, K_BUILDING, K_NPC_HOUSE, K_PLAYER_HOUSE, K_MAILBOX, K_GYROID, K_SNOWMAN, K_DOOR, K_EXIT, K_WALL,
  K_RESERVED, K_OTHER } AccKind;

AccKind acc_classify(mActor_name_t it, int buried) {
  if (buried) return K_ITEM; /* say "buried object" */
  if (it == EMPTY_NO) return K_EMPTY;
  if (it == RSV_WALL_NO) return K_WALL;
  if (it == RSV_NO || it == RSV_DOOR) return K_RESERVED;
  switch (ITEM_NAME_GET_TYPE(it)) {
  case NAME_TYPE_ITEM0:
    if (IS_ITEM_GRASS(it)) return K_WEED;
    if (IS_ITEM_FLOWER(it)) return K_FLOWER;
    if (IS_ITEM_TREE_STUMP(it)) return K_STUMP;
    if (IS_ITEM_STONE_TC(it)) return K_MONEY_ROCK;
    if (IS_ITEM_STONE(it)) return K_ROCK;
    if (ITEM_IS_HOLE(it) || it == HOLE_SHINE) return K_HOLE;
    if (ITEM_IS_BURIED_PITFALL_HOLE(it) || ITEM_IS_BURIED_PITFALL_HOLE_RSV(it)) return K_PITFALL;
    if (it == SHINE_SPOT) return K_SHINE;
    if (it == FENCE0 || it == FENCE1 || it == WOOD_FENCE) return K_FENCE;
    if (it == MESSAGE_BOARD0 || it == MESSAGE_BOARD1 || (it >= MAP_BOARD0 && it <= MUSIC_BOARD1)) return K_BOARD;
    if (ITEM_IS_SIGNBOARD(it)) return K_SIGN;
    if (IS_ITEM_TREE(it) || IS_ITEM_GROWN_TREE(it)) { /* sapling = *_SAPLING ids / dead saplings */ ... }
    return K_OTHER;
  case NAME_TYPE_FTR0: case NAME_TYPE_FTR1: return IS_ITEM_HANIWA(it) ? K_GYROID : K_FURNITURE_LEAF;
  case NAME_TYPE_ITEM1:
    if (it >= ITM_SHELL0 && it <= ITM_SHELL7) return K_SHELL;
    if (it == ITM_FOSSIL) return K_FOSSIL;
    if (it >= ITM_DUST0_EMPTY_CAN && it <= ITM_DUST2_OLD_TIRE) return K_TRASH;
    if (ITEM_NAME_GET_CAT(it) == ITEM1_CAT_MONEY) return K_MONEY;
    return K_ITEM;
  case NAME_TYPE_WARP: return (it >= EXIT_DOOR) ? K_EXIT : K_DOOR;
  case NAME_TYPE_STRUCT:
    if (ITEM_IS_NPC_HOUSE(it)) return K_NPC_HOUSE;
    if (ITEM_IS_PLAYER_HOUSE(it)) return K_PLAYER_HOUSE;
    return K_BUILDING;
  case NAME_TYPE_PROPS:
    if (it <= ACTOR_PROP_MAILBOX3) return K_MAILBOX;
    if (it <= ACTOR_PROP_HANIWA3) return K_GYROID;
    if (it >= SNOWMAN0 && it <= SNOWMAN8) return K_SNOWMAN;
    return K_OTHER;
  case NAME_TYPE_PAD15: /* 0xFxxx */
    if (ITEM_IS_DUMMY_MAILBOX(it)) return K_MAILBOX;
    if (ITEM_IS_DUMMY_NPC_HOUSE(it)) return K_NPC_HOUSE;
    if (it >= DUMMY_HOUSE0 && it <= DUMMY_HOUSE3) return K_PLAYER_HOUSE;
    if (it >= DUMMY_SHOP0 && it <= DUMMY_BOAT) return K_BUILDING;
    return K_RESERVED;
  }
  return K_OTHER;
}
```

---------------------------------------------------------------------------------------------------

## 3. Collision / terrain

### 3.1 Per-unit collision word (verbatim, `include/m_collision_bg.h:179-195`)

```c
/* sizeof(mCoBG_CollisionData_c) == 4*/
typedef struct collision_bg_data_s {
    /* 1------- -------- -------- -------- */ u32 slate_flag : 1; /* collision shape */
    /* -11111-- -------- -------- -------- */ u32 center : 5;
    /* ------11 111----- -------- -------- */ u32 top_left : 5;
    /* -------- ---11111 -------- -------- */ u32 bot_left : 5;
    /* -------- -------- 11111--- -------- */ u32 bot_right : 5;
    /* -------- -------- -----111 11------ */ u32 top_right : 5;
    /* -------- -------- -------- --111111 */ u32 unit_attribute : 6; /* background_attribute type */
} mCoBG_CollisionData_c;

/* sizeof (mCoBG_Collision_u) == 4 */
typedef union collision_bg_u {
    mCoBG_CollisionData_c data;
    u32 raw;
} mCoBG_Collision_u;

#define mCoBG_HEIGHT_MAX 31
```
* Corner meaning: **top = north (−Z), left = west (−X)**: `top_left`=NW, `top_right`=NE, `bot_left`=SW, `bot_right`=SE (verified by `mCoBG_SearchWallFlag`, `src/game/m_collision_bg_wall.c_inc:76-133`, which compares this unit's `leftUp/rightUp` against the north neighbor's `leftDown/rightDown`).
* Height (world Y) of a corner = `corner * 10 + mFI_UtNum2BaseHeight(ux,uz)` (`src/game/m_collision_bg.c:141-163`).
* `slate_flag=1` = the unit is split diagonally (cliff/riverbank corner): a diagonal wall is always generated inside it.
* BG collision data is compiled from C initializers (`src/data/field/bg/acre/bg_data.c`, e.g. line 697), so the bitfields are correct on PC. **Only use `.data.*` fields.**
* `keep_h[uz][ux]` = original `center` before any structure/fence raise (`mFM_BgUtDataSet`, `src/game/m_field_make.c:121-135`); `mFI_UtNum2UtKeepH(ux,uz)` (`m_field_info.c:892`, returns 31 if invalid). A unit whose `center != keep_h` has been raised/lowered by an actor (building, fence, board, bridge).
* Out-of-range units return the static `l_edge_ut = {0, 31,31,31,31,31, GRASS0}` (`m_field_info.c:13`) — 310 units high, i.e. a wall.

Access: `mCoBG_Collision_u* mFI_UtNum2UtCol(int ux,int uz)` (`m_field_info.c:842`), `mFI_GetUnitCol(xyz_t)` (`:881`), `mFI_GetBkNum2ColTop(bx,bz)` (`:830`, 256 entries), `int mCoBG_UtNum2BgAttr(ux,uz)` (`src/game/m_collision_bg_info.c_inc:341`), `u32 mCoBG_Wpos2BgAttribute_Original(xyz_t)` (`:377`).

### 3.2 Attribute enum with values (verbatim + meaning) — `include/m_collision_bg.h:49-120`

```c
enum background_attribute {
    mCoBG_ATTRIBUTE_GRASS0,     //  0 grass (plants grow fully)
    mCoBG_ATTRIBUTE_GRASS1,     //  1 grass (plants grow to stage 2)
    mCoBG_ATTRIBUTE_GRASS2,     //  2 worn grass (saplings stay saplings)
    mCoBG_ATTRIBUTE_GRASS3,     //  3 grass near edges (plants die)
    mCoBG_ATTRIBUTE_SOIL0,      //  4 dirt
    mCoBG_ATTRIBUTE_SOIL1,      //  5 dirt
    mCoBG_ATTRIBUTE_SOIL2,      //  6 dirt path (worn)
    mCoBG_ATTRIBUTE_STONE,      //  7 stone / pavement / rail bed / stone bridge surface
    mCoBG_ATTRIBUTE_FLOOR,      //  8 indoor floor
    mCoBG_ATTRIBUTE_BUSH,       //  9 bushy ground (walkable, bush footsteps)
    mCoBG_ATTRIBUTE_HOLE,       // 10 diggable spot (reported as GRASS2/FLOOR by Wpos2Attribute)
    mCoBG_ATTRIBUTE_WAVE,       // 11 wet sand where waves wash in (walkable; shells spawn here)
    mCoBG_ATTRIBUTE_WATER,      // 12 still water (pond / lake)
    mCoBG_ATTRIBUTE_WATERFALL,  // 13
    mCoBG_ATTRIBUTE_RIVER_N,    // 14 river flowing north
    mCoBG_ATTRIBUTE_RIVER_NW,   // 15
    mCoBG_ATTRIBUTE_RIVER_W,    // 16
    mCoBG_ATTRIBUTE_RIVER_SW,   // 17
    mCoBG_ATTRIBUTE_RIVER_S,    // 18
    mCoBG_ATTRIBUTE_RIVER_SE,   // 19
    mCoBG_ATTRIBUTE_RIVER_E,    // 20
    mCoBG_ATTRIBUTE_RIVER_NE,   // 21
    mCoBG_ATTRIBUTE_SAND,       // 22 beach sand
    mCoBG_ATTRIBUTE_WOOD,       // 23 wood (deck, dock, raised fence/board top)
    mCoBG_ATTRIBUTE_SEA,        // 24 ocean
    mCoBG_ATTRIBUTE_25, // wave_se2
    mCoBG_ATTRIBUTE_26, // wave_sw2
    mCoBG_ATTRIBUTE_27, // wood bridge nw
    mCoBG_ATTRIBUTE_28, // wood bridge sw
    mCoBG_ATTRIBUTE_29, // wood bridge se
    mCoBG_ATTRIBUTE_30, // wood bridge ne
    mCoBG_ATTRIBUTE_31, // wood bridge center
    mCoBG_ATTRIBUTE_32, // stone bridge n
    mCoBG_ATTRIBUTE_33, // stone bridge e
    mCoBG_ATTRIBUTE_34, // stone bridge w
    mCoBG_ATTRIBUTE_35, // stone bridge s
    mCoBG_ATTRIBUTE_36, // wave_s
    mCoBG_ATTRIBUTE_37, // wave_se
    mCoBG_ATTRIBUTE_38, // wave_sw
    mCoBG_ATTRIBUTE_39, // river bank nw
    mCoBG_ATTRIBUTE_40, // river bank sw
    mCoBG_ATTRIBUTE_41, // river bank se
    mCoBG_ATTRIBUTE_42, // river bank ne
    mCoBG_ATTRIBUTE_43, // grass 3 north (river)
    mCoBG_ATTRIBUTE_44, // grass 3 east (river)
    mCoBG_ATTRIBUTE_45, // grass 3 west (river)
    mCoBG_ATTRIBUTE_46, // grass 3 south (river)
    mCoBG_ATTRIBUTE_47, // grass 4 north (cliff)
    mCoBG_ATTRIBUTE_48, // grass 4 east (cliff)
    mCoBG_ATTRIBUTE_49, // grass 4 west (cliff)
    mCoBG_ATTRIBUTE_50, // grass 4 south (cliff)
    mCoBG_ATTRIBUTE_51, // grass 4 tunnel left upper
    mCoBG_ATTRIBUTE_52, // grass 4 tunnel left lower
    mCoBG_ATTRIBUTE_53, // grass 4 tunnel right lower
    mCoBG_ATTRIBUTE_54, // grass 4 tunnel right upper
    mCoBG_ATTRIBUTE_55, // grass 3 north west (cliff)
    mCoBG_ATTRIBUTE_56, // grass 3 south west (cliff)
    mCoBG_ATTRIBUTE_57, // grass 3 south east (cliff)
    mCoBG_ATTRIBUTE_58, // grass 3 north east (cliff)
    mCoBG_ATTRIBUTE_59, // grass 3 north west (river bank)
    mCoBG_ATTRIBUTE_60, // grass 3 south west (river bank)
    mCoBG_ATTRIBUTE_61, // grass 3 south east (river bank)
    mCoBG_ATTRIBUTE_62, // grass 3 north east (river bank)
    mCoBG_ATTRIBUTE_63, // slate (slope)  -- surface attribute resolved per sub-triangle
    mCoBG_ATTRIBUTE_NONE = 100
};
```
Observed in data (dumped from `bg_data.c`): river acres = `RIVER_*` at center 0 flanked by 44/45 (bank units at ground height, forbid wall toward water) and slate 39-42 diagonal bank corners; stone bridge = two rows of 32 (north rail) / 35 (south rail) at heights 5-6-5 spanning the river; railroad acre = STONE units at height 5-6 above ground 4 (blocked by height), with a WOOD row along the tracks; cliffs = upper tier (center 16) with 47-50 at the top edge, ramps of decreasing heights (15…5) forming slopes; beach = SAND / WAVE / 36-38 / SEA.

### 3.3 Static per-attribute behaviour table (copy into the a11y code; it's `static` in the game)

`src/game/m_collision_bg_info.c_inc:188-253` — `l_attribute_action_info[64]`; bit4 = NPC may walk (`mCoBG_ATR_NPC`), bit3 = items may be placed (`mCoBG_ATR_PLACE`), bits0-2 = plant growth (`mCoBG_PLANT0..4`, 7 = `mCoBG_KILL_PLANT`):

| attr | NPC | PLACE | plant | | attr | NPC | PLACE | plant |
|---|---|---|---|---|---|---|---|---|
| 0 GRASS0 | Y | Y | 4 | | 32-35 stone bridge | Y | Y | kill |
| 1 GRASS1 | Y | Y | 2 | | 36 wave_s | n | Y | 0 |
| 2 GRASS2 | Y | Y | 0 | | 37,38 wave diag | n | n | 0 |
| 3 GRASS3 | Y | Y | kill | | 39-42 bank diag | n | n | kill |
| 4 SOIL0 | Y | Y | 4 | | 43-46 grass3 river edge | Y | Y | 0 |
| 5 SOIL1 | Y | Y | 2 | | 47-54 cliff edge / tunnel | Y | Y | kill |
| 6 SOIL2 | Y | Y | 0 | | 55-58 cliff diag | n | n | kill |
| 7 STONE | Y | Y | kill | | 59-61 bank corner | Y | Y | 0 |
| 8 FLOOR | Y | Y | kill | | 62 bank corner NE | Y | **n** | kill |
| 9 BUSH | Y | Y | kill | | 63 slope | Y | Y | 0 |
| 10 HOLE | Y | Y | 0 | | | | | |
| 11 WAVE | n | n | 0 | | | | | |
| 12-21 water/falls/river | n | n | kill | | | | | |
| 22 SAND | Y | Y | kill | | | | | |
| 23 WOOD | Y | Y | kill | | | | | |
| 24 SEA | n | n | kill | | | | | |
| 25,26 wave 2 | n | Y | 0 | | | | | |
| 27-30 wood bridge corners | n | n | kill | | | | | |
| 31 wood bridge center | Y | Y | kill | | | | | |

Public wrappers: `mCoBG_CheckPlace(xyz_t)` (`:259`), `mCoBG_CheckPlant(xyz_t)` (`:301`), `mCoBG_Wpos2CheckNpc(xyz_t)` (`:316`), `mCoBG_Unit2CheckNpc(ux,uz)` (`:309`), `mCoBG_Attr2CheckPlaceNpc(attr)` (`:335`).

### 3.4 Attribute / water / special helpers (all extern)

| Function | File:line | Meaning |
|---|---|---|
| `u32 mCoBG_Wpos2Attribute(xyz_t, s8* cant_dig)` | `src/game/m_collision_bg.c:1517` | resolved attribute at a point (slopes, bridge corners, banks resolve per sub-triangle; HOLE→GRASS2; indoors GRASS→FLOOR) |
| `int mCoBG_CheckWaterAttribute(u32)` | `m_collision_bg_water.c_inc:105` | SEA or WATER..RIVER_NE |
| `int mCoBG_CheckWaterAttribute_OutOfSea(u32)` | `:117` | river/pond/waterfall only |
| `int mCoBG_CheckWaveAttr(u32)` | `:167` | WAVE, 36, 25, 26 |
| `int mCoBG_GetWaterFlow(xyz_t* flow, u32)` | `:135` | flow vector of river attr |
| `f32 mCoBG_GetWaterHeight_File(xyz_t, char*, int)` / macro `mCoBG_GetWaterHeight` | `:35` | water surface Y |
| `int mCoBG_CheckCliffAttr(u32)` | `m_collision_bg_info.c_inc:1088` | 47-58 |
| `int mCoBG_CheckHole(xyz_t)` | `:540` | diggable here |
| `int mCoBG_CheckSandHole_ClData(col)` / `mCoBG_CheckSandUt_ForFish(&pos)` | `:512/:494` | sand units |
| `int mCoBG_CheckGrassX(&pos)` | `:650` | GRASS3/47-54 |
| `int mCoBG_CheckWave(&pos)` | `:672` | wave units |
| `int mCoBG_CheckAirSwing(xyz_t)` | `:607` | net/rod "swing over water" spots: water, sea, 37,38, banks 39-62 except 47-54 |
| `int mCoBG_CheckUtFlat(&pos)` | `:1120` | all 5 heights equal |
| `int mCoBG_GetLayer(&pos)` / `mCoBG_Height2GetLayer(f32)` | `:1152/:1136` | cliff tier 0/1/2 |
| `int mCoBG_SearchWaterLimitDistN(xyz_t* out, xyz_t pos, s16 angle, f32 dist, int steps)` | `:747` | march along `angle` up to `dist` to find a fully-water point (good for "water ahead / cast here") |
| `int mCoBG_ExistHeightGap_KeepAndNow(xyz_t)` | `:739` | unit raised by something (incl. FG columns) |
| `f32 mCoBG_GetBgY_OnlyCenter_FromWpos(xyz_t,f32)` / `…FromWpos2` | `:46/:73` | current / original center Y |
| `f32 mCoBG_GetBgY_AngleS_FromWpos(s_xyz*, xyz_t, f32)` | `:21` | exact ground Y incl. columns & move-BG |
| `f32 mCoBG_UtNum2UtCenterY(ux,uz)` / `_Keep` | `:351/:366` | center Y from unit numbers |
| `int mCoBG_WoodSoundEffect(&pos)` | `:1072` | on wooden surface |

Sound sources per block (river / ocean / pond positions — perfect for ambient spatial audio): `mFM_bg_sound_source_c* mFI_GetSoundSourcePBlockNum(bx,bz)` (`m_field_info.c:917`) → 6 entries `{kind, pos}` with `kind ∈ mFI_SOUND_SOURCE_NONE/RIVER/OCEAN/POND` (`include/m_field_info.h:208-215`). Pond unit in a block: `mRF_SearchPond(&ux,&uz,bx,bz)` (`src/game/m_random_field.c:144`). Wave unit search: `mFI_GetWaveUtinBlock` (**uses RANDOM — don't call**).

### 3.5 How blocking actually works (so a walkability grid can mirror it)

The player collides with `mCoBG_BgCheckControll(NULL, actor, 18.0f /*radius*/, 0.0f, TRUE /*attr_wall*/, FALSE, 1 /*PLAYER*/)` (`src/game/m_player_common.c_inc:2579`). Three sources of walls:

1. **Edge walls** (`mCoBG_MakeUnitVector`, `src/game/m_collision_bg_wall.c_inc:502-560`; `mCoBG_SearchWallFlag :76`): between every pair of 4-neighbor units whose two shared corner heights differ, a vertical wall is built with top = higher side. It blocks if `actor_y + 3 <= wall_top` (`src/game/m_collision_bg.c:543-635`), i.e. it always blocks stepping **up**; stepping **down** is only prevented where an attribute wall exists (cliff tops 47-58, banks 43-46/59-62, bridge rails 32-35, wave 36). For an accessible auto-walk grid, treat **any edge height mismatch as impassable in both directions** (absolute heights incl. block base).
2. **Slate walls**: a unit with `slate_flag` gets an internal diagonal wall (`…_wall.c_inc:379-442`). Treat slate units as not walkable (conservative).
3. **Attribute ("forbid") walls** for attributes 27..62 (only when on ground with attr_wall, which is the player's case) — `mCoBG_forbid_vector_idx` (`src/game/m_collision_bg.c:93-99`) indexes `mCoBG_make_vector_table` (`:82-91`): 0=wall on **north** edge, 1=**east** edge (named WALL_RIGHT), 2=**west** edge, 3=**south** edge, 4-7=diagonal. Decoded per attribute:

| attr | forbidden edge(s) | | attr | forbidden edge(s) |
|---|---|---|---|---|
| 27,28,29,30 wood bridge corners | diagonal (4,5,6,7) | | 47 cliff N | N |
| 31 wood bridge center | none | | 48 cliff E | E |
| 32 stone bridge n | N | | 49 cliff W | W |
| 33 stone bridge e | E | | 50 cliff S | S |
| 34 stone bridge w | W | | 51 tunnel LU | N + W |
| 35 stone bridge s | S | | 52 tunnel LL | S + W |
| 36 wave_s | S | | 53 tunnel RL | S + E |
| 37 wave_se | diag (6) | | 54 tunnel RU | N + E |
| 38 wave_sw | diag (5) | | 55-58 cliff diag corners | diag (4,5,6,7) |
| 39-42 river bank diag | diag (4,5,6,7) | | 59 bank NW | N + W |
| 43 river edge N | N | | 60 bank SW | S + W |
| 44 river edge E | E | | 61 bank SE | S + E |
| 45 river edge W | W | | 62 bank NE | N + E |
| 46 river edge S | S | | | |

   (Verified against the bridge acre: unit attr 44 has the river to its east; 45 has it to its west; 32 sits on the north side of the bridge with the river north of it.)

4. **FG "column" obstacles** (`mCoBG_MakeOneColumnCollisionData`, `src/game/m_collision_bg_column.c_inc:136-284`), cylinders centred on the unit (radius 19 unless noted):
   * holes: `ITEM_IS_HOLE || HOLE_SHINE || RSV_HOLE` (only while on ground)
   * `IS_ITEM_SMALL_TREE / MED / LARGE / FULL_TREE || RSV_TREE` (saplings and dead saplings are **not** columns → walkable)
   * `IS_ITEM_TREE_STUMP` (r=10 for *_STUMP001, else 18)
   * `IS_ITEM_ROCK` (rocks + money rocks + 0x006F)
   * `DUMMY_MAILBOX0..3` (r=15)
   * `ITEM_IS_SIGN` (`DUMMY_RESERVE`, signboards 0x0900-0x0920)
   * `RSV_SIGNBOARD` (r=10)
   * `DUMMY_KOINOBORI`, `DUMMY_FLAG`
   With player radius 18, two columns in diagonal neighbor units leave no gap (56.6 − 38 < 36) → forbid diagonal moves if either orthogonal neighbor is a column; straight passage between columns two units apart is fine (80 − 38 ≥ 36).
5. **Height-raised FG** (applied by bg_item, `src/bg_item/bg_item_common.c_inc:2505-2512` using `obj_hight_table_item0_nogrow`, `src/game/m_name_table.c:345-355`): `FENCE0/1, MESSAGE_BOARD0/1, WOOD_FENCE` → +4 (40 units, WOOD); `MAP_BOARD0/1, MUSIC_BOARD0/1` → +7. These show up as edge walls once applied.
6. **Buildings** raise their footprint via `mCoBG_SetPluss5PointOffset_file` when their actor is constructed (`src/game/m_collision_bg_rewrite.c_inc:97-157`). The raise persists until the field is rebuilt (house dt does **not** undo it: `src/actor/ac_house.c:244-247`). **Caveat:** in acres whose structure actor hasn't been spawned since the scene loaded, the footprint is *not* raised yet. Footprints seen in code:
   * NPC house: 3×3 centred on anchor (`addX {-40,0,40}`, `addZ {+40,0,-40}`), +7 everywhere except the **south-middle unit (anchor_x, anchor_z+1) = door**, `src/actor/ac_house_move.c_inc:322-369`. Doorstep (anchor_x, anchor_z+2) set to RSV_NO but walkable. Exit position = anchor center + 60 in Z.
   * Police box: 3×3 centred, `src/actor/ac_police_box_move.c_inc:3-37`.
   * Shop: 4×4, x ∈ {−2,−1,0,+1}, z ∈ {+2,+1,0,−1} units from anchor, corners skipped, `src/actor/ac_shop_move.c_inc:17-60`. Post office similar 4×4 (`ac_post_office_move.c_inc:116-160`).
   * Player house: 4×4, x ∈ {−1..+2} (left houses) or {−2..+1} (right houses), z ∈ {−1..+2}, `src/actor/ac_my_house_move.c_inc:320-356`.
   Recommendation: fall back to "anchor ±1 (3×3) blocked except (ax, az+1)" for unspawned structure anchors; rely on collision heights near the player (actors spawned there).
7. **Moving BG** (furniture indoors, boats, some objects) — `mCoBG_RegistMoveBg` (`src/game/m_collision_bg_move.c_inc:109`), sizes `mCoBG_mBgDataA/B/C` (20/60/40 extents). Not in the unit grid; indoors use furniture occupancy (§5.4) instead.
8. Actors (NPCs, the player) — dynamic, ignore for planning; re-plan when stuck.

### 3.6 Using the game's own line test (optional, exact)

`int mCoBG_LineCheck_RemoveFg(xyz_t* rev, xyz_t start, xyz_t end, mCoBG_COLUMN_CHECK_ITEM_TYPE_PROC skip_proc /*NULL*/, int flags /*mCoBG_LINE_CHECK_WALL*/)` (`src/game/m_collision_bg_line.c_inc:535-593`) returns `mCoBG_LINE_CHECK_WALL` if the segment hits a unit wall or FG column (3×3 units around the start; no attribute walls). Set `start.y/end.y` to ground+10 at each unit center. Also `mCoBG_VirtualBGCheck(...)` (`src/game/m_collision_bg.c:1954-1967`) runs a full actor collision on a static virtual actor (attr walls included when you pass `ground_flag=TRUE, attr_wall=TRUE`) — compare `end` vs. returned `rev_pos` to see if the move was blocked. Both only touch collision statics (no RNG); call them from the main thread between frames. The table-based grid (§6.4) is cheaper and deterministic.

---------------------------------------------------------------------------------------------------

## 4. Acre (block) types and where structures are

### 4.1 Block type enum (index = value)

`include/m_field_make.h:54-166`; values printed:
```
0 BORDER_CLIFF_TOP  1 BORDER_CLIFF_RIVER  2 BORDER_CLIFF_LEFT  3 _3  4 BORDER_CLIFF_RIGHT  5 BORDER_CLIFF_CORNER_TOP_LEFT
6 _6  7 TRACKS  8 BORDER_CLIFF_CORNER_TOP_RIGHT  9 BORDER_CLIFF_LEFT_TUNNEL  10 BORDER_CLIFF_RIGHT_TUNNEL
11 TRACKS_STATION  12 TRACKS_DUMP  13 TRACKS_RIVER  14 PLAYER_HOUSE  15 CLIFF_HORIZONTAL  16 CLIFF_BOTTOM_RIGHT_CORNER
17 CLIFF_VERTICAL_RIGHT  18 CLIFF_TOP_RIGHT_CORNER  19 CLIFF_TOP_LEFT_CORNER  20 CLIFF_VERTICAL_LEFT  21 CLIFF_BOTTOM_LEFT_CORNER
22 WATERFALL_STRAIGHT_CLIFF_HORIZONTAL  23 WATERFALL_STRAIGHT_CLIFF_BOTTOM_RIGHT_CORNER  24 RIVER_STRAIGHT_CLIFF_VERTICAL_RIGHT
25 RIVER_STRAIGHT_CLIFF_TOP_RIGHT_CORNER  26 WATERFALL_STRAIGHT_CLIFF_TOP_LEFT_CORNER  27 RIVER_STRAIGHT_CLIFF_VERTICAL_LEFT
28 RIVER_STRAIGHT_CLIFF_BOTTOM_LEFT_CORNER  29 RIVER_STRAIGHT_CLIFF_HORIZONTAL  30 WATERFALL_EAST_CLIFF_BOTTOM_RIGHT_CORNER
31 WATERFALL_EAST_CLIFF_VERTICAL_RIGHT  32 RIVER_EAST_CLIFF_TOP_RIGHT_CORNER  33 RIVER_EAST_CLIFF_TOP_LEFT_CORNER
34 RIVER_WEST_CLIFF_HORIZONTAL  35 RIVER_WEST_CLIFF_TOP_RIGHT_CORNER  36 RIVER_WEST_CLIFF_TOP_LEFT_CORNER
37 WATERFALL_WEST_CLIFF_VERTICAL_LEFT  38 WATERFALL_WEST_CLIFF_BOTTOM_LEFT_CORNER  39 FLAT (grass)
40 RIVER_SOUTH  41 RIVER_EAST  42 RIVER_WEST  43 RIVER_SOUTH_EAST  44 RIVER_EAST_SOUTH  45 RIVER_SOUTH_WEST  46 RIVER_WEST_SOUTH
47 RIVER_SOUTH_BRIDGE  48 RIVER_EAST_BRIDGE  49 RIVER_WEST_BRIDGE  50 RIVER_SOUTH_EAST_BRIDGE  51 RIVER_EAST_SOUTH_BRIDGE
52 RIVER_SOUTH_WEST_BRIDGE  53 RIVER_WEST_SOUTH_BRIDGE  54 SLOPE_HORIZONTAL  55 SLOPE_BOTTOM_RIGHT_CORNER  56 SLOPE_VERTICAL_RIGHT
57 SLOPE_TOP_RIGHT_CORNER  58 SLOPE_TOP_LEFT_CORNER  59 SLOPE_VERTICAL_LEFT  60 SLOPE_BOTTOM_LEFT_CORNER
61 BORDER_CLIFF_LEFT_TRANSITION  62 BORDER_CLIFF_RIGHT_TRANSITION  63 BEACH  64 BEACH_RIVER  65 TRACKS_SHOP  66 SHRINE
67 TRACKS_POST_OFFICE  68 POLICE_BOX  69 POOL_SOUTH  70 POOL_EAST  71 POOL_WEST  72 POOL_SOUTH_EAST  73 POOL_EAST_SOUTH
74 POOL_SOUTH_WEST  75 POOL_WEST_SOUTH  76 TRACKS6  77 TRACKS7  78 TRACKS8  79 TRACKS9  80 BORDER_CLIFF_OCEAN_LEFT
81 BORDER_CLIFF_OCEAN_RIGHT  82 BEACH_RIVER_BRIDGE  83 OCEAN  84 MUSEUM  85 NEEDLEWORK  86 TRACKS_RIVER_BRIDGE
87 RIVER_STRAIGHT_CLIFF_HORIZONTAL_BRIDGE  88 RIVER_STRAIGHT_CLIFF_VERTICAL_RIGHT_BRIDGE  89 RIVER_STRAIGHT_CLIFF_TOP_RIGHT_CORNER_BRIDGE
90 RIVER_EAST_CLIFF_TOP_RIGHT_CORNER_BRIDGE  91 RIVER_EAST_CLIFF_TOP_LEFT_CORNER_BRIDGE  92 RIVER_STRAIGHT_CLIFF_VERTICAL_LEFT_BRIDGE
93 RIVER_STRAIGHT_CLIFF_BOTTOM_LEFT_CORNER_BRIDGE  94 OCEAN_2  95 OCEAN_3  96 OCEAN_4  97 OCEAN_5  98 ISLAND_LEFT  99 ISLAND_RIGHT
100 PORT  101 SEA_EXCEPTIONAL  102 OCEAN_6  103 OCEAN_7  104 OCEAN_8  105 RIVER_WEST_CLIFF_HORIZONTAL_BRIDGE
106 RIVER_WEST_CLIFF_TOP_RIGHT_CORNER_BRIDGE  107 RIVER_WEST_CLIFF_TOP_LEFT_CORNER_BRIDGE   (mFM_BLOCK_TYPE_NUM 108, NONE 255)
```
(all prefixed `mFM_BLOCK_TYPE_`). Get it with `u8 mFI_BkNum2BlockType(bx,bz)` (`src/game/m_field_info.c:673`, from `g_block_type_p`, default 39 if no field). Pool index: `mFI_GetPuleIdx()` = type−69.

### 4.2 Block kind bitfield (verbatim, `include/m_random_field_h.h:10-41`)

```c
#define mRF_BLOCKKIND_NONE (0 << 0)
#define mRF_BLOCKKIND_PLAYER (1 << 0)
#define mRF_BLOCKKIND_SHOP (1 << 1)
#define mRF_BLOCKKIND_SHRINE (1 << 2)
#define mRF_BLOCKKIND_POLICE (1 << 3)
#define mRF_BLOCKKIND_POSTOFFICE (1 << 4)
#define mRF_BLOCKKIND_STATION (1 << 5)
#define mRF_BLOCKKIND_CLIFF (1 << 6)
#define mRF_BLOCKKIND_RIVER (1 << 7)
#define mRF_BLOCKKIND_WATERFALL (1 << 8)
#define mRF_BLOCKKIND_BRIDGE (1 << 9)
#define mRF_BLOCKKIND_RAILROAD (1 << 10)
#define mRF_BLOCKKIND_MARINE (1 << 11)
#define mRF_BLOCKKIND_BORDER (1 << 12)
#define mRF_BLOCKKIND_TUNNEL (1 << 13)
#define mRF_BLOCKKIND_SLOPE (1 << 14)
#define mRF_BLOCKKIND_POOL (1 << 15)
#define mRF_BLOCKKIND_DUMP (1 << 16)
#define mRF_BLOCKKIND_MUSEUM (1 << 17)
#define mRF_BLOCKKIND_18 (1 << 18)
#define mRF_BLOCKKIND_TAILORS (1 << 19)
#define mRF_BLOCKKIND_OCEAN (1 << 20)
#define mRF_BLOCKKIND_ISLAND (1 << 21)
#define mRF_BLOCKKIND_OFFING (1 << 22)
#define mRF_BLOCKKIND_RIVER0 (1 << 23)
... RIVER1..RIVER6 (1<<24 .. 1<<29)
#define mRF_BLOCKKIND_DOCK (1 << 30)
#define mRF_BLOCKKIND_ISLAND_LEFT (1 << 31)
```
Type→kind table: `mRF_block_info[]` (`src/game/m_random_field.c:13-122`), accessor `u32 mRF_Type2BlockInfo(u8 type)` (`:124`). Highlights: 11 STATION|RAILROAD, 12 RAILROAD|DUMP, 14 PLAYER, 63 MARINE (beach), 65 SHOP|RAILROAD, 66 SHRINE (wishing well), 67 POSTOFFICE|RAILROAD, 68 POLICE, 69-75 RIVER|POOL, 83/94-97/102-104 MARINE|OCEAN|OFFING, 84 MUSEUM, 85 MARINE|TAILORS (Able Sisters on the beach), 98/99 ISLAND(|ISLAND_LEFT), 100 MARINE|DOCK (port, beach row), river/bridge/waterfall/cliff/slope blocks have the obvious bits.

Accessors (`src/game/m_field_info.c`):
| Function | Line | Notes |
|---|---|---|
| `u32 mFI_BkNum2BlockKind(bx,bz)` | 731 | from `g_fdinfo` — **current field only** (outdoors) |
| `int mFI_CheckBlockKind(bx,bz,kind)` / `_OR` | 743/755 | all bits / any bit |
| `int mFI_BlockKind2BkNum(int*bx,int*bz,u32 kind)` | 767 | first block (row-major) with all bits; uses `g_block_kind_p` → **works indoors** |
| `void mFI_GetSpecialBlockNum(int* xy_pairs, u32* kinds, int n)` | 795 | batch version |
| `void mFI_GetIslandBlockNumX(int out[2])` | 805 | island bx pair |
| `u32 mFI_CheckPlayerBlockInfo()` | 1182 | kind of the block the player is in (updated by `mFI_FieldMove`) |
| `int mFI_CheckInIsland()` | 1163 | player block has OCEAN bit, or in island cottages |
| `int mFI_CheckInJustIslandOutdoor()` | 1174 | `SCENE_FG` && ISLAND bit |

The map screen uses exactly this to label acres (`src/game/m_map_ovl.c:803-848`): SHOP→shop, POLICE, POSTOFFICE, SHRINE, STATION, DUMP→"junk", MUSEUM, TAILORS→needle, DOCK→port; villager houses label their acre with resident names (`:740-800`).

### 4.3 Locating structures, doors, homes

* **Block of a facility:** `mFI_BlockKind2BkNum(&bx,&bz, mRF_BLOCKKIND_SHOP)` (or POSTOFFICE, POLICE, MUSEUM, TAILORS, DUMP, SHRINE, STATION, DOCK, POOL, PLAYER).
* **Anchor unit inside the block:** scan `mFI_BkNumtoUtFGTop(bx,bz)` (outdoors) or `Save_Get(fg[bz-1][bx-1])` for the STRUCT id **or** its DUMMY placeholder (§2.6). e.g. shop: `SHOP0..SHOP3` or `DUMMY_SHOP0..3`; museum: `MUSEUM`/`DUMMY_MUSEUM`; wishing well: `WISHING_WELL`/`DUMMY_SHRINE` (game does this in `mFI_SetOyasiroPos`, `m_field_info.c:3359`).
* **Live actor:** `Actor_info_fgName_search(&play->actor_info, name, ACTOR_PART_ITEM)` (`src/game/m_actor.c:930`) returns the spawned structure (`actor->npc_id == structure name`, `actor->home.position` = anchor center).
* **Police officer stand position:** `mFM_GetPolicePos(&bx,&bz,&ux,&uz)` (`src/game/m_field_make.c:400`) = police box anchor + 2 in X.
* **Villager homes** (works anywhere): `Animal_c* a = &Save_Get(animals[i])` (`include/m_npc.h:200-215`): `a->id.npc_id` (0xE0xx), `a->home_info.block_x/block_z/ut_x/ut_z` (`Anmhome_c`, `include/m_npc.h:142-148`; 0xFF = none). **`home_info.ut_z` is the anchor ut_z + 1 = the door unit** (`src/game/m_npc.c:2749-2753`). `Common_Get(npclist[i]).house_position` = NW corner of that door unit (`m_npc.c:2811-2816`); door center = `+20,+20`. House anchor id = `0x5000 + (npc_id & 0xFFF)` (`NPC_ID_TO_NPC_HOUSE_ID`, `include/m_name_table.h:209-210`). NPC name: `mNpc_GetNpcWorldNameP(npc_id)` / `mNpc_GetNpcWorldNameTableNo(dst, npc_id)` (`include/m_npc.h:418-423`, 8-char game-charset).
* **Player houses** in block (3,2): `HOUSE0..3` (0=top-left, 1=top-right, 2=bottom-left, 3=bottom-right; `include/m_house.h:24-31`). Owner: `mHS_get_pl_no(house_no)` (`src/game/m_house.c:39`), name `Save_Get(private_data[pl].player_ID.player_name)` (8 chars). Player's own house: `mHS_get_arrange_idx(Common_Get(player_no))`.
* **Which building am I inside?** `Common_Get(structure_exit_door_data).door_actor_name` = structure/NPC-house id of the building entered (`ac_house_move.c_inc:204-230`), `Common_Get(house_owner_name)` = owner (NPC id for villager houses, house index for player rooms), `exit_position` = where you'll come out.
* **Entering a building:** walk north into the door unit `(ax, az+1)` from `(ax, az+2)` (house actors detect the player at the door; `aHUS_open_door_wait`, `ac_house_move.c_inc:438`).

### 4.4 Island specifics

`Island_c` (`include/m_island.h:79-96`): `fgblock[1][2]` items, `deposit[2][16]`, `bg_data[2]`, `cottage`, `animal` (islander). Island acres are at `bz = mISL_BLOCK_Z (8)`, `bx = island_x_blocks[0..1]`. Reached by Kapp'n's boat from the dock (DOCK kind, beach row). Island indoor scenes: `SCENE_COTTAGE_MY`, `SCENE_COTTAGE_NPC`.

---------------------------------------------------------------------------------------------------

## 5. Scenes

### 5.1 Scene enum (verbatim, `include/m_scene_table.h:30-88`) with meaning

```c
enum scene_table {
    SCENE_TEST1,             // 0  debug
    SCENE_TEST2,             // 1  debug
    SCENE_TEST3,             // 2
    SCENE_WATER_TEST,        // 3
    SCENE_FOOTPRINT_TEST,    // 4
    SCENE_NPC_TEST,          // 5
    SCENE_NPC_HOUSE, /* npc house interior */            // 6
    SCENE_FG,        /* outdoors/FG */                   // 7  the town (+ island row)
    SCENE_RANDOM_NPC_TEST,   // 8
    SCENE_SHOP0, /* nook's cranny */                     // 9
    SCENE_BG_TEST_NO_RIVER,  // 10
    SCENE_BG_TEST_RIVER,     // 11
    SCENE_BROKER_SHOP, /* crazy redd's tent */           // 12
    SCENE_FIELD_TOOL_INSIDE, // 13
    SCENE_POST_OFFICE, /* post office */                 // 14
    SCENE_START_DEMO,  /* after player select */         // 15 train intro (draw type TRAIN)
    SCENE_START_DEMO2, /*  */                            // 16 train
    SCENE_POLICE_BOX,        // 17
    SCENE_BUGGY,             // 18 Katrina's fortune tent (FORTUNE_TENT -> profile BUGGY)
    SCENE_PLAYERSELECT,      // 19
    SCENE_MY_ROOM_S,         // 20 player house, small
    SCENE_MY_ROOM_M,         // 21
    SCENE_MY_ROOM_L,         // 22
    SCENE_CONVENI, /* nook 'n' go */                     // 23
    SCENE_SUPER,   /* nookway */                         // 24
    SCENE_DEPART,  /* nookington's 1st floor */          // 25
    SCENE_TEST5,             // 26
    SCENE_PLAYERSELECT_2,    // 27
    SCENE_PLAYERSELECT_3,    // 28
    SCENE_DEPART_2, /* nookington's 2nd floor */         // 29
    SCENE_EVENT_ANNOUNCEMENT,// 30
    SCENE_KAMAKURA,          // 31 snow igloo
    SCENE_FIELD_TOOL,        // 32
    SCENE_TITLE_DEMO, /* title screen demo */            // 33
    SCENE_PLAYERSELECT_SAVE, // 34
    SCENE_MUSEUM_ENTRANCE,   // 35
    SCENE_MUSEUM_ROOM_PAINTING, // 36
    SCENE_MUSEUM_ROOM_FOSSIL,   // 37
    SCENE_MUSEUM_ROOM_INSECT,   // 38
    SCENE_MUSEUM_ROOM_FISH,     // 39
    SCENE_MY_ROOM_LL1,       // 40 largest main floor
    SCENE_MY_ROOM_LL2,       // 41 upstairs
    SCENE_MY_ROOM_BASEMENT_S,   // 42
    SCENE_MY_ROOM_BASEMENT_M,   // 43
    SCENE_MY_ROOM_BASEMENT_L,   // 44
    SCENE_MY_ROOM_BASEMENT_LL1, // 45
    SCENE_NEEDLEWORK, /* able sister's */                // 46
    SCENE_COTTAGE_MY,        // 47 island cottage (player)
    SCENE_COTTAGE_NPC,       // 48 islander's cottage
    SCENE_START_DEMO3,       // 49 train
    SCENE_LIGHTHOUSE,        // 50
    SCENE_TENT,              // 51 camping tent
    SCENE_NUM
};
```
Helper macros (same file): `mSc_IS_SCENE_PLAYER_HOUSE_ROOM(s)`, `mSc_IS_SCENE_PLAYER_ROOM(s)` (+cottage), `mSc_IS_SCENE_BASEMENT(s)`, `mSc_IS_SCENE_MUSEUM_ROOM(s)`.
Scene word data lives in `src/data/scene/*.c` (e.g. `player_room_s.c`); `SCENE_FG` uses `test_fd_npc_land_info` (`src/data/scene/test_fd_npc_land.c`). Per-scene field-construct params (dumped): all rooms are `FIELD_DRAW_TYPE_INDOORS`; `START_DEMO*` are `FIELD_DRAW_TYPE_TRAIN`; player-select scenes `FIELD_DRAW_TYPE_PLAYER_SELECT`; town/test fields `OUTDOORS`. Room types: player rooms + museum + needlework = `mSc_ROOM_TYPE_MY_ROOM`; NPC houses + lighthouse = `NPC_ROOM`; shops/police/post/tent/broker/buggy/kamakura = `MISC_ROOM`.

### 5.2 Current scene / indoors tests

* `Save_Get(scene_no)` — canonical current scene (also `((GAME_PLAY*)gamePT)->scene_id`); previous: `Common_Get(last_scene_no)`.
* `Common_Get(field_draw_type)` — `FIELD_DRAW_TYPE_OUTDOORS/INDOORS/TRAIN/PLAYER_SELECT` (`include/m_scene_table.h:11-17`; set in `Scene_Proc_Field_ct`, `src/game/m_scene.c:470-499`, PC fix for LE packing at `:471-488`).
* `Common_Get(field_type)` — `mFI_FIELDTYPE2_FG / PLAYER_ROOM / NPC_ROOM / ROOM` (`include/m_field_info.h:66-73`), set by `set_field_type` (`src/game/m_field_make.c:1135-1157`).
* `mFI_GetFieldId()` (`m_field_info.c:49`) → field id (enum below); `mFI_GET_TYPE(id)`; `mFI_CheckShop()`; `mFI_IS_PLAYER_ROOM(id)`; `mFI_GET_PLAYER_ROOM_NO(id)`; `mFI_GetNowPlayerHouseFloorNo()` (0 main, 1 upstairs, 2 basement; `:500-529`).
* Scene change: watch `Save_Get(scene_no)` and the `g_fdinfo` pointer; during transitions `play->fb_wipe_mode != WIPE_MODE_NONE` and `g_fdinfo` may be NULL. `goto_other_scene` (`src/game/m_scene.c:512`) is the single choke point for door transitions (good hook if ever needed).

Field id enum (verbatim, `include/m_field_info.h:75-120`):
```c
#define mFI_TO_FIELD_ID(type, index) (((type) << 12) | (index))
#define mFI_GET_TYPE(field_id) ((field_id) & 0xF000)
enum field_room {
    mFI_FIELD_FG = mFI_TO_FIELD_ID(mFI_FIELDTYPE_FG, 0),
    mFI_FIELD_ROOM0 = mFI_TO_FIELD_ID(mFI_FIELDTYPE_ROOM, 0),
    mFI_FIELD_ROOM_SHOP0,           /* 0x3001 */
    mFI_FIELD_ROOM_BROKER_SHOP,     /* 0x3002 */
    mFI_FIELD_ROOM_POST_OFFICE,     /* 0x3003 */
    mFI_FIELD_ROOM_POLICE_BOX,      /* 0x3004 */
    mFI_FIELD_ROOM_BUGGY,           /* 0x3005 */
    mFI_FIELD_ROOM_SHOP1,           /* 0x3006 */
    mFI_FIELD_ROOM_SHOP2,           /* 0x3007 */
    mFI_FIELD_ROOM_SHOP3_1,         /* 0x3008 */
    mFI_FIELD_ROOM_SHOP3_2,         /* 0x3009 */
    mFI_FIELD_ROOM_KAMAKURA,        /* 0x300A */
    mFI_FIELD_ROOM_MUSEUM_ENTRANCE, /* 0x300B */
    mFI_FIELD_ROOM_MUSEUM_PAINTING, /* 0x300C */
    mFI_FIELD_ROOM_MUSEUM_FOSSIL,   /* 0x300D */
    mFI_FIELD_ROOM_MUSEUM_INSECT,   /* 0x300E */
    mFI_FIELD_ROOM_MUSEUM_FISH,     /* 0x300F */
    mFI_FIELD_ROOM_NEEDLEWORK,      /* 0x3010 */
    mFI_FIELD_ROOM_LIGHTHOUSE,      /* 0x3011 */
    mFI_FIELD_ROOM_TENT,            /* 0x3012 */
    mFI_FIELD_NPCROOM0 = mFI_TO_FIELD_ID(mFI_FIELDTYPE_NPC_ROOM, 0),   /* 0x4000 */
    mFI_FIELD_NPCROOM_FIELD_TOOL_INSIDE,
    mFI_FIELD_DEMO_STARTDEMO = mFI_TO_FIELD_ID(mFI_FIELDTYPE_DEMO, 0), /* 0x5000 */
    mFI_FIELD_DEMO_STARTDEMO2, mFI_FIELD_DEMO_PLAYERSELECT, mFI_FIELD_DEMO_STARTDEMO3,
    mFI_FIELD_PLAYER0_ROOM = mFI_TO_FIELD_ID(mFI_FIELDTYPE_PLAYER_ROOM, 0), /* 0x6000 (+ house owner idx) */
    mFI_FIELD_PLAYER1_ROOM, mFI_FIELD_PLAYER2_ROOM, mFI_FIELD_PLAYER3_ROOM,
};
```

### 5.3 Indoor room layout

**Grid.** One block, units 0..15, 40 world units each. Room bounds: `mFI_GetBlockWidth()/Height()` (`m_field_info.c:107-255`), e.g. police 400×400, Nook's Cranny 320×320, Nookington's 480×560, museum rooms 560-640, player rooms by size `{240,320,400,400}` × `{280,360,440,440}`, upstairs 320×360, basement/cottage 400×440. These include the wall ring; **the authoritative layout is the FG layer**: `RSV_WALL_NO` = wall unit, `EMPTY_NO` = floor, `DOOR0/DOOR1` (0x4000/0x4001) = stairs/inner door (index into `play->door_info.door_data_p`), `EXIT_DOOR` (0x4080) = exit outside, `RSV_DOOR` = reserved door area. Default player-room templates (`src/game/m_home.c:17-215`), decoded (`W` wall, `.` floor, `D` DOOR0, `d` DOOR1, `r` RSV_DOOR, `X` EXIT_DOOR):
```
small (l_proom_s_tmp)       medium (l_proom_m_tmp)     large (l_proom_l_tmp)         upstairs (l_player_room_2_utinfo)
W W W W W W                 W W W W W W W W            W W W W W W W W W W           W W W W W W W W
W . . . . W                 W . . . . . . W            W . . . . . . . . W           W . . . . . . W
W . . . . W                 W . . . . . . W            W . . . . . . . . W           W . . . . . . W
W . . . . W                 W . . . . . . W            W . . . . . . . . W           W . . . . . . W
W . . . . W W               W . . . . . . W            W . . . . . . . . W           W . . . . . . W
W W r r W W D               W . . . . . . W            W . . . . . . . . W           W . . . . . . W
. W r r W W W               W . . . . . . W            W . . . . . . . . W           W . . . . . . W
. W X X W                   W W W r r W W D            W . . . . . . . . W           D W W r r W W W
. W W W W                   W W W r r W W W            W . . . . . . . . W           W W W r r W
                            . . W X X W                W d W W r r W W D W           . . W W W W
                            . . W W W W                W W W W r r W W W W
                                                       . . . W X X W
                                                       . . . W W W W
```
(basement and cottage are 8×8 interiors with walls at x=0/9; see `m_home.c:50-82, 182-215`). Player spawns e.g. at (120,0,150) in the small room (`src/data/scene/player_room_s.c:20-26`). Small-room door list = 1 entry → basement (`:62-74`).

**Layers (rooms).** `mHm_lyr_c` (`include/m_home_h.h:120-124`): `items[16][16]` + `u64 ftr_switch` + `haniwa_step[8]`; `mHm_flr_c` = `layer_main` (floor furniture/items), `layer_secondary` (items **on top of** furniture = "layer 1", read via `mFI_GetUnitFG2(wpos)` or `mFI_BkNum2UtFGTop_layer(0,0,1)`), `layer_storage1/2`, `wall_floor`. NPC rooms have only layer 0/1.

**Furniture placement.** A furniture item is stored **once, at its anchor unit**, value = furniture id with rotation in the low 2 bits. Footprint comes from the furniture profile:
* `int mRmTp_ItemNo2FtrSize(mActor_name_t)` (`src/game/m_room_type.c:407`) → `mRmTp_FTRSIZE_1x1 / 1x2 / 2x2` (uses `aMR_GetFurnitureUnit`, `src/actor/ac_my_room.c:2172`, static table — callable anytime).
* `int mRmTp_GetFurnitureData(ftr, ux, uz, mRmTp_FtrPlaceInfoOne_t out[4])` (`:430`) → occupied units: 1x1 `{(0,0)}`; 1x2 south `{(0,0),(+1,0)}`, east `{(0,0),(0,−1)}`, north `{(0,0),(−1,0)}`, west `{(0,0),(0,+1)}`; 2x2 `{(0,0),(1,0),(1,1),(0,1)}` (anchor = NW unit; the model is centred on the 2×2) — tables at `:27-73`.
* `void mRmTp_MakeFtrNoTable(mActor_name_t dst[256], const mActor_name_t* src)` (`:450`) expands a layer into a full occupancy grid (every occupied unit holds the furniture id) — ideal for a room map / pathfinding.
* Live occupancy (handles furniture being pushed): `aMR_Clip_c* c = Common_Get(clip).my_room_clip; if (c) c->unitNum2ftrItemNoftrId_proc(&item, &ftr_id, ux, uz, layer)` (`include/ac_my_room.h:114-142`; impl `src/actor/ac_my_room_move.c_inc:3165-3200`, returns FALSE / `RSV_NO` if free). `c->ftrId2wpos_proc(&pos, ftr_id)` gives the furniture actor position. The my_room actor exists in player rooms, NPC rooms, shops, museum, tent, kamakura, lighthouse, broker shop (`mAc_PROFILE_MY_ROOM` in those scene files).
* Facing: `FTR_GET_ROTATION(item)` → `mRmTp_DIRECT_SOUTH(0)/EAST(1)/NORTH(2)/WEST(3)` (`include/m_room_type.h:65-73`).
* Items dropped indoors become furniture-ish ids via `mRmTp_Item1ItemNo2FtrItemNo_AtPlayerRoom` (clothes→mannequin, fish/insects→models, umbrellas, balloons, diaries, fans, pinwheels, tools) (`m_room_type.c:1915`); `mRmTp_FtrItemNo2Item1ItemNo` reverses (`:1956`). Gyroids are FTR `HANIWA_*`.
* Walls and doors also have collision height (room BG, e.g. walls at center 16 vs floor 0 in `BG_TYPE_ROOM01`), so edge-mismatch logic works indoors too; furniture is move-BG (not in unit collision) → combine with the occupancy grid.

**Museum fossil room:** fossils are written into FG at fixed units (`mMmd_museum_fossil_data`, `src/game/m_museum_display.c:240-273`) — donated ones as real `FTR_DIN_*` ids, others as `*_DUMMY` placeholders. Donation status per item: `mMmd_GetDisplayInfo(item)` → `mMmd_DISPLAY_CANNOT_DONATE / CAN_DONATE / ALREADY_DONATED` (`:92`).

**Shops:** FG contains `RSV_SHOP_*` slots; actual goods come from `Save_Get(shop)` (separate subsystem).

### 5.4 Doors / exits

* `play->door_info` (`Door_info_c {u8 num_doors; Door_data_c* door_data_p;}`) is set from the scene data (`src/game/m_scene.c:448-453`).
```c
typedef struct door_data_s {            /* include/m_scene.h:44-53 */
    /* 0x00 */ int next_scene_id;
    /* 0x04 */ u8 exit_orientation;      /* mSc_DIRECT_* */
    /* 0x05 */ u8 exit_type;
    /* 0x06 */ u16 extra_data;
    /* 0x08 */ s_xyz exit_position;
    /* 0x0E */ mActor_name_t door_actor_name;
    /* 0x10 */ u8 wipe_type;
    /* 0x11 */ u8 pad[3];
} Door_data_c;
```
* Walking onto a WARP unit triggers the transition (`Player_actor_check_nextgoto`, `src/game/m_player_other_func.c_inc:173-203`): `EXIT_DOOR..EXIT_DOOR1-1` → `Common_Get(structure_exit_door_data)` (back outside), `DOOR_START..EXIT_DOOR-1` → `door_info.door_data_p[item - DOOR_START]` (stairs etc.; in player rooms only when the unit is not flat — the stair ramp). Some shop NPCs react to `EXIT_DOOR1` in front of the player.
* So: "where are the exits?" = scan the room FG for `ITEM_NAME_GET_TYPE(it)==NAME_TYPE_WARP`; name them with `door_data_p[n].next_scene_id` (upstairs/basement/next museum room) or "exit".

---------------------------------------------------------------------------------------------------

## 6. Recommended APIs / recipes for the accessibility layer

### 6.1 Preconditions per frame
```c
static int acc_world_ready(void) {
    if (gamePT == NULL || gamePT->exec != play_main) return 0;          /* only in gameplay */
    if (!mFI_CheckFieldData()) return 0;                               /* g_fdinfo valid */
    if (!Common_Get(player_actor_exists)) return 0;
    if (((GAME_PLAY*)gamePT)->fb_wipe_mode != WIPE_MODE_NONE) return 0; /* scene fading */
    return GET_PLAYER_ACTOR_NOW() != NULL;
}
```
Call the per-frame poll from the main thread (e.g. right after `Game_play_move` in `play_main`, `src/game/m_play.c:892-894`, or wherever the a11y frame hook lives). `mFI_FieldMove` runs inside `Actor_info_call_actor` (`src/game/m_actor.c:446`), so after the move step the player-block kind and visible acres are current.

### 6.2 Describe the tile the player stands on
```c
xyz_t p = GET_PLAYER_ACTOR_NOW()->actor_class.world.position;
int ux, uz; mFI_Wpos2UtNum(&ux, &uz, p);
int bx = ux >> 4, bz = uz >> 4;
mActor_name_t* it = mFI_UtNum2UtFG(ux, uz);          /* may be NULL */
int buried = mFI_UtNum2DepositGet(ux, uz);
u32 attr_raw = mFI_UtNum2UtCol(ux, uz)->data.unit_attribute;
u32 attr = mCoBG_Wpos2Attribute(p, NULL);            /* resolved: bridge plank vs water, slope sub-area, etc. */
int tier = mCoBG_GetLayer(&p);
/* speak: acre label ("C-3"), ground name(attr), item name/kind, "buried object" if buried, "upper level" if tier>0,
   "on bridge" if attr_raw in 27..35, "beach"/"shore" for SAND/WAVE, "dirt path" SOIL2, etc. */
```
Acre label: `char row = (bz>=1 && bz<=6) ? 'A'+bz-1 : '?'; char col = '0'+bx;` plus kind words from `mFI_BkNum2BlockKind(bx,bz)` / `mFI_BkNum2BlockType(bx,bz)` ("river", "waterfall", "bridge", "cliff", "slope", "beach", "station", "Nook's", "post office", "police", "museum", "Able Sisters", "dump", "wishing well", "dock", "lake/pool", "island", "ocean"). Announce on acre change (borderless mode gives no wade event; compare bx/bz each frame).

### 6.3 Facing tile
* Cheap & matches the game's A-button target: `p->item_in_front` and `p->forward_ut_pos` (20 units ahead; updated in `Player_actor_check_forward`). Note 20 units ahead can still be the same unit when standing in the far half of a unit.
* Tile-accurate alternative: `dir4 = ((u16)(rot + 0x2000)) >> 14` → 0=S(+z),1=E(+x),2=N(−z),3=W(−x); faced unit = `(ux+dx[dir4], uz+dz[dir4])`, then the same lookups as 6.2. Use 8-way for diagonals.

### 6.4 Walkability for pathfinding (auto-walk) — recommended grid rules
```c
typedef struct { int h[4]; /* NW,NE,SW,SE absolute */ u8 attr, slate; int valid; } AccUt;

static void acc_ut(int ux, int uz, AccUt* o) {
    int bxmax = mFI_GetBlockXMax(), bzmax = mFI_GetBlockZMax();
    o->valid = mFI_UtNumCheck(ux, uz, bxmax, bzmax) && mFI_BlockCheck(ux >> 4, uz >> 4);
    if (!o->valid) return;
    mCoBG_Collision_u* c = mFI_UtNum2UtCol(ux, uz);
    int base = (int)mFI_UtNum2BaseHeight(ux, uz);
    o->h[0] = c->data.top_left * 10 + base;  o->h[1] = c->data.top_right * 10 + base;
    o->h[2] = c->data.bot_left * 10 + base;  o->h[3] = c->data.bot_right * 10 + base;
    o->attr = c->data.unit_attribute;        o->slate = c->data.slate_flag;
}

static int acc_unit_blocked(int ux, int uz) {       /* static obstacle in the unit itself */
    AccUt u; acc_ut(ux, uz, &u);
    if (!u.valid || u.slate) return 1;
    if (mCoBG_CheckWaterAttribute(u.attr)) return 1;              /* 12-21, 24 */
    switch (u.attr) { case 27: case 28: case 29: case 30: case 37: case 38:
                      case 39: case 40: case 41: case 42: case 55: case 56: case 57: case 58: return 1; } /* diagonal */
    mActor_name_t* it = mFI_UtNum2UtFG(ux, uz);
    if (it) { mActor_name_t i = *it;
        if (IS_ITEM_HITTABLE_TREE(i) || i == RSV_TREE || IS_ITEM_TREE_STUMP(i) || IS_ITEM_ROCK(i) ||
            ITEM_IS_HOLE(i) || i == HOLE_SHINE || i == RSV_HOLE || ITEM_IS_SIGN(i) || i == RSV_SIGNBOARD ||
            ITEM_IS_DUMMY_MAILBOX(i) || i == DUMMY_KOINOBORI || i == DUMMY_FLAG ||
            i == FENCE0 || i == FENCE1 || i == WOOD_FENCE || i == MESSAGE_BOARD0 || i == MESSAGE_BOARD1 ||
            (i >= MAP_BOARD0 && i <= MUSIC_BOARD1) || i == RSV_WALL_NO) return 1;
        /* unspawned structures: treat anchor 3x3 as blocked except (ax, az+1) — done by a pre-pass */
    }
    /* indoors: also block units occupied by furniture (mRmTp_MakeFtrNoTable on layer 0, or my_room clip) */
    return 0;
}

/* forbidden edges by attribute, bit0=N bit1=E bit2=S bit3=W */
static u8 acc_forbid(u8 a) {
    switch (a) { case 32: case 43: case 47: return 1; case 33: case 44: case 48: return 2;
                 case 35: case 36: case 46: case 50: return 4; case 34: case 45: case 49: return 8;
                 case 51: case 59: return 1|8; case 52: case 60: return 4|8; case 53: case 61: return 4|2;
                 case 54: case 62: return 1|2; }
    return 0;
}

static int acc_can_step(int ax, int az, int dx, int dz) {   /* 4-neighbour move */
    int bx = ax + dx, bz = az + dz; AccUt A, B; acc_ut(ax, az, &A); acc_ut(bx, bz, &B);
    if (!B.valid || acc_unit_blocked(bx, bz)) return 0;
    u8 fa = acc_forbid(A.attr), fb = acc_forbid(B.attr);
    if (dx == 1)  return !(fa & 2) && !(fb & 8) && A.h[1] == B.h[0] && A.h[3] == B.h[2];
    if (dx == -1) return !(fa & 8) && !(fb & 2) && A.h[0] == B.h[1] && A.h[2] == B.h[3];
    if (dz == 1)  return !(fa & 4) && !(fb & 1) && A.h[2] == B.h[0] && A.h[3] == B.h[1];
    /* dz == -1 */ return !(fa & 1) && !(fb & 4) && A.h[0] == B.h[2] && A.h[1] == B.h[3];
}
/* diagonal: allowed only if both orthogonal L-paths are legal (avoids squeezing between columns). */
```
* Grid size: whole field 112×160 units outdoors (A* over ~18k nodes is trivial), 16×16 indoors.
* Ramps/slopes work automatically (shared edges match); bridges work (planks are walkable, rails forbid sideways); river banks/cliff tops block correctly.
* Targets: unit centers. Re-plan when the player hasn't advanced for N frames (NPCs, moving objects, unspawned buildings).
* For doors, end the path at the door unit (outdoors `(ax, az+1)` approached from the south; indoors the WARP unit).
* Optional verification of a single edge: `mCoBG_LineCheck_RemoveFg(&rev, a_center, b_center, NULL, mCoBG_LINE_CHECK_WALL)`.

### 6.5 Scanning nearby (radar / object tracker / tile viewer)
```c
for (int dz = -R; dz <= R; dz++) for (int dx = -R; dx <= R; dx++) {
    int x = ux + dx, z = uz + dz;
    mActor_name_t* it = mFI_UtNum2UtFG(x, z); if (!it) continue;
    int buried = mFI_UtNum2DepositGet(x, z);
    AccKind k = acc_classify(*it, buried);               /* §2.7 */
    if (k == K_EMPTY || k == K_RESERVED) continue;
    /* distance/bearing from player to unit center (x*40+20, z*40+20); pan = east-west offset; pitch = north/south */
}
```
* Whole-town object lists (for an object tracker): iterate `Save_Get(fg)[bz][bx]` + `Save_Get(deposit)` (doesn't depend on loaded acres; but spawned acres show DUMMY/RSV at structure anchors).
* Counting helpers: `mFI_GetItemNumOnBlock(bx,bz,min,max)` (e.g. weeds `GRASS_A..GRASS_C` per acre).
* Terrain features near the player: scan collision attrs for water (`mCoBG_CheckWaterAttribute`), shore (`mCoBG_CheckWaveAttr`), cliff edges (`mCoBG_CheckCliffAttr`), bridges (27-35), and use `mFI_GetSoundSourcePBlockNum` for river/ocean/pond beacons.
* Tile viewer cursor (Stardew Access "TileViewer"): keep a virtual cursor `(cx, cz)` in global units, move with arrow keys, speak 6.2-style info; "walk to cursor" = 6.4.

### 6.6 Naming things
* `void mIN_copy_name_str(u8 dst[16], mActor_name_t item)` (`src/game/m_item_name.c:476`) — ITEM1, FTR (converted via `mRmTp_FtrItemNo2Item1ItemNo`, so mannequins/fish models read as the clothing/fish), signboards; EMPTY → spaces; unknown → "unknown". 16 bytes, **game charset**, padded with `CHAR_SPACE` (32); printable ASCII 0x20-0x7E map 1:1 (`include/m_font.h:46,62,79,111`: `CHAR_SPACE 32`, `CHAR_ZERO 48`, `CHAR_A 65`, `CHAR_a 97`), extended glyphs need the font mapping table (handled by the text subsystem). Trim trailing spaces.
* `int mIN_get_item_article(mActor_name_t)` (`:550`) → `mIN_ARTICLE_NONE/A/AN/THE/SOME` (`include/m_item_name.h:34-42`).
* `mNT_check_unknown(item)` (`src/game/m_name_table.c:403`) guards invalid ids.
* ITEM0 scenery, STRUCT/DUMMY buildings, WARP doors, RSV/props → own English table (§2.4/§2.6). Tree naming: species via the ENV range table, size via `IS_ITEM_SMALL/MED/LARGE/FULL_TREE`, fruit via `*_FRUIT` / `*_NOFRUIT_*`, extras via `TREE_BEES/FTR/BELLS/LIGHTS/PRESENT` (+cedar/gold variants).
* Villager names: `mNpc_GetNpcWorldNameP(npc_id)`; town name `mLd_GetLandName()` (`include/m_land.h:30`) / `Save_Get(land_info.name)` (8 chars); player names `Save_Get(private_data[i].player_ID.player_name)`.

### 6.7 Do-not-call list (side effects)
* `mFI_GetDigStatus` (RNG + static `old_pos`), `mFI_GetWaveUtinBlock` (RNG), `bg_item_fg_sub_dig2take_conv` with `SHINE_SPOT` (RNG), `mFI_GetOtherFruit` (RNG), `mFI_SetTreasure` (writes), `mFI_GetItemTable` (clears `update_fg`/`born_item`), any `mFI_*Set*`, `*DepositON/OFF`, `mCoBG_Set*`/`*Pluss*` (modify collision), `mFI_ClearHoleBlock/Beecomb`, `mFI_SetFGStructure_common`, `mFI_search_unit_around` is fine (only writes its argument).
* Never write into `items_p` of border blocks — it is a shared static (`l_fg_outer_fill`).
* `mFI_ItemisBorn()/mFI_ActorisBorn()` dereference `g_fdinfo` without a NULL check.

### 6.8 Change detection (polling)
* Keep a snapshot (or hash) of the FG + deposit of the 3×3 acres around the player each frame; diff to announce "weed pulled", "item dropped", "hole dug", "tree fell" etc. Writes go through `mFI_UtNumtoFGSet_common`/`mFI_SetFG_common` (`m_field_info.c:1323,1387`) — if a single hook is preferred over polling, a `#ifdef TARGET_PC` call there gives every FG change (unit + new value), but beware actor spawn/restore writes (STRUCT↔DUMMY/RSV_NO swaps, §2.6) which should be filtered out.
* Scene change: `Save_Get(scene_no)` / `g_fdinfo` pointer change → re-announce location (scene name + for rooms the owner via `Common_Get(house_owner_name)`).
* Acre change: compare `(bx,bz)` from player position (borderless mode has no wade); `mFI_GetPlayerWade()` (`m_field_info.c:2087`) still reports wade states when borderless is off.

---------------------------------------------------------------------------------------------------

## 7. Quick file index

| Topic | File (lines) |
|---|---|
| Field info API | `include/m_field_info.h`, `src/game/m_field_info.c` (coords 297-490, heights 649-683, kinds 731-828, collision 830-915, FG 1186-1410, deposit 2105-2276, dig 2366-2416, structures 2637-2743, shells 2981-3302, FieldMove 3306) |
| Field construction | `include/m_field_make.h`, `src/game/m_field_make.c` (FG pointers 161-209, SetBG/SetFG 257-341, MakeField 729-880, deposit 665-725, set_field_type 1135, FieldInit 1216, block kind arrays 1381-1432) |
| Field data per scene | `src/data/field/field_data.c` |
| BG collision data | `src/data/field/bg/acre/bg_data.c` (+ per-acre dirs) |
| Collision | `include/m_collision_bg.h`; `src/game/m_collision_bg.c` (unit info 133-230, wall checks 543-635, Wpos2Attribute 1517-1607, BgCheckControll 1899-1921, VirtualBGCheck 1954); `m_collision_bg_info.c_inc` (attr table 188-253, helpers 255-1154); `m_collision_bg_wall.c_inc` (walls 1-560); `m_collision_bg_column.c_inc` (FG columns 136-305); `m_collision_bg_rewrite.c_inc` (offset writers); `m_collision_bg_water.c_inc`; `m_collision_bg_line.c_inc` (line check 535) |
| Item ids | `include/m_name_table.h` (types 19-58, macros 204-558, ITEM0 563-869, ITEM1 1939-2781, doors/structs 3040-3137, ETC/props/SPNPC 3139-3200, NPC 3333-3607, DUMMY/RSV 3609-4103) |
| Item helpers | `src/game/m_name_table.c` (211-430) |
| Item names | `include/m_item_name.h`, `src/game/m_item_name.c` (476-600) |
| Random field / kinds | `include/m_random_field.h`, `include/m_random_field_h.h`, `src/game/m_random_field.c` (13-160) |
| Scenes | `include/m_scene_table.h`, `include/m_scene.h`, `src/game/m_scene.c`, `src/data/scene/*.c` |
| Rooms / furniture | `include/m_room_type.h`, `src/game/m_room_type.c` (27-480, 1915-1990, 2476-2500), `include/ac_my_room.h` (114-142, 300), `src/actor/ac_my_room.c` (695-812, 2172), `src/actor/ac_my_room_move.c_inc` (3148-3200), `include/m_home_h.h`, `src/game/m_home.c` (templates 17-215) |
| Houses | `include/m_house.h`, `src/game/m_house.c`; NPC homes `include/m_npc.h` (142-215, 255-275), `src/game/m_npc.c` (2720-2830) |
| Structure actors | `src/actor/ac_structure_clip.c_inc` (31-135), `src/actor/ac_birth_control.c` (89-185), `src/actor/ac_house*.c*`, `ac_shop_move.c_inc`, `ac_my_house_move.c_inc`, `ac_police_box_move.c_inc`, `ac_post_office_move.c_inc` |
| FG restore | `src/game/m_actor.c` (783-839) |
| Player forward/doors | `include/m_player.h` (2306-2307), `src/game/m_player_other_func.c_inc` (124-235) |
| Island | `include/m_island.h`, `src/game/m_island.c` |
| Museum | `include/m_museum_display.h`, `src/game/m_museum_display.c` |
| Map screen labels | `src/game/m_map_ovl.c` (740-870) |
| Borderless setting | `pc/src/pc_settings.c` (18, 60, 113, 143-149), `src/game/m_player_lib.c:15` |
