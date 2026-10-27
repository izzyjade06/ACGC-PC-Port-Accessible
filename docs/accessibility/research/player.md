# Player subsystem — accessibility research report

Repo: `C:/Users/<user>/ACGC-PC-Port` (paths below are relative to it). All line numbers were checked against the
current working tree. Nothing in the repo was modified.

Contents

1. Quick reference (TL;DR)
2. Getting the player actor safely
3. Player struct (`PLAYER_ACTOR`) and `ACTOR` base, verbatim
4. Coordinates, units, angles (which way is 0?)
5. Main action index (`mPlayer_INDEX_*`) with values + classification tables
6. How the state machine changes (timing and change detection)
7. Equipped tool / held item
8. Input pipeline: PADRead → padmgr → game->pads → mcon → player
9. Camera and stick-to-world mapping
10. Movement mechanics (speeds, turning, dead zones, acre "wade", sitting)
11. Injecting synthetic input (auto-walk, grid movement, facing): options and code
12. How the "facing" target is chosen for each action
13. Action results to narrate: detection and hook points
14. Player identity: number, name, gender, clothes, money
15. Suggested per-frame polling loop (pseudo-C)
16. Caveats and open questions

---

## 1. Quick reference (TL;DR)

| Need | How |
|---|---|
| Player actor | `PLAYER_ACTOR* p = get_player_actor_withoutCheck((GAME_PLAY*)gamePT);` (`include/m_player_lib.h:39`, macro `GET_PLAYER_ACTOR_NOW()` at `:194`). This is `play->actor_info.list[ACTOR_PART_PLAYER].actor` (`src/game/m_player_lib.c:1300`). Guard with `gamePT->exec == play_main` and `Common_Get(player_actor_exists)`. |
| World position | `p->actor_class.world.position` (`xyz_t` f32 x,y,z). Feet position. Head is `p->actor_class.eye.position`. |
| Facing (visual) | `p->actor_class.shape_info.rotation.y` (s16). Movement heading is `p->actor_class.world.angle.y`. The tool, pickup and forward-tile code uses `shape_info.rotation.y`. |
| Angle convention | `angle = atan2(dx, dz)` in s16 units. **0 = +Z = south (toward the camera / bottom of the screen)**, 0x4000 = +X = east, 0x8000 (= -0x8000) = -Z = north, 0xC000 (= -0x4000) = -X = west. `x += sin_s(a)`, `z += cos_s(a)`. |
| Tile | 1 unit = 40 world units (`mFI_UT_WORLDSIZE_X_F`). Global unit = `(int)(x/40), (int)(z/40)` (`mFI_Wpos2UtNum`, `src/game/m_field_info.c:305`). Acre = 16x16 units = 640 world units. |
| Current action | `p->now_main_index` (an `mPlayer_INDEX_*` value 0..120, see §5). Also `p->prev_main_index`, `p->changed_main_index` (TRUE on the frame of a change), `p->requested_main_index`. |
| Equipped tool | `Common_Get(now_private)->equipment` (`mActor_name_t`, an ITM_* id; `EMPTY_NO` = nothing). In-hand model kind: `p->item_kind` (s8, `mPlayer_ITEM_KIND_*`, -1 = none or not allowed in this scene). |
| Tile in front | `p->item_in_front` (FG item 20 world units ahead) and `p->forward_ut_pos` (that point). Updated every frame in `Player_actor_check_forward` (`src/game/m_player_other_func.c_inc:205`). |
| Item at feet popup | `mPlib_Get_itemNo_forWindow()` (`src/game/m_player_lib.c:3623`): the item the B button would pick up, only while in WAIT. |
| Pockets full? | `mPlib_Get_space_putin_item() < 0` (`src/game/m_player_lib.c:2662`). |
| Stick to world | `world_yaw = 0xC000 + stick_angle + camera_yaw` (`src/game/m_player_common.c_inc:2261`). `stick_angle = atans_table(stick_x, stick_y)` (0 = right, 0x4000 = up). Camera yaw = `getCamera2AngleY(play)` = `play->camera.direction.y`, normally **0x8000** (looking north). The PC C-stick enhancement can rotate it by ±16.1° (±2930). Movement **is camera-relative**, but the camera is close to fixed. |
| Inverse (auto-walk) | `stick_angle = world_yaw + 0x4000 - camera_yaw`; `stick_x = R*cos`, `stick_y = R*sin` (R≥61 means full tilt, 10..61 is analog). |
| Injection point | Best: filter at the end of `PADRead()` in `pc/src/pc_pad.c:54-175` (PC-only file, GC button format). Alternative: hook right after `mCon_main(game)` in `play_main` (`src/game/m_play.c:867`) to overwrite `game->pads[0]` and `game->mcon` with float precision. |
| Snap facing / position | `p->Set_force_position_angle_proc(gamePT, pos_or_NULL, &s_xyz_angle, flags)` with `mPlayer_FORCE_POSITION_ANGLE_ROTY` (1<<5), or POSX/POSZ (1<<1, 1<<3). The game itself uses this for signs and the museum (`src/actor/ac_sign.c:513`). |
| Messages ("I caught a…!", "I dug up…", "pockets full") | All of these are **normal message windows** started through `mDemo_Request(mDemo_TYPE_REPORT, …)`. A message-window narrator covers them. The item ids are also in player `main_data`, see §13. |

---

## 2. Getting the player actor safely

```c
/* include/m_player_lib.h:39-41, 193-199 */
extern PLAYER_ACTOR* get_player_actor_withoutCheck(GAME_PLAY* play);
extern int mPlib_get_player_actor_main_index(GAME* game);
extern int mPlib_get_player_actor_request_main_index(GAME* game);   /* -1 if no pending request */

#define GET_PLAYER_ACTOR(play) get_player_actor_withoutCheck(play)
#define GET_PLAYER_ACTOR_NOW() get_player_actor_withoutCheck((GAME_PLAY*)gamePT)
#define GET_PLAYER_ACTOR_GAME(game) get_player_actor_withoutCheck((GAME_PLAY*)(game))
#define GET_PLAYER_ACTOR_ACTOR(play) ((ACTOR*)GET_PLAYER_ACTOR(play))
#define GET_PLAYER_ACTOR_NOW_ACTOR() ((ACTOR*)GET_PLAYER_ACTOR_NOW())
#define GET_PLAYER_ACTOR_GAME_ACTOR(game) ((ACTOR*)GET_PLAYER_ACTOR_GAME(game))
```

```c
/* src/game/m_player_lib.c:1300 */
extern PLAYER_ACTOR* get_player_actor_withoutCheck(GAME_PLAY* play) {
    return (PLAYER_ACTOR*)&play->actor_info.list[ACTOR_PART_PLAYER].actor[0];
}
/* :1308 */
extern int mPlib_get_player_actor_main_index(GAME* game) {
    return GET_PLAYER_ACTOR_GAME(game)->now_main_index;
}
```

Notes:
- `gamePT` (`include/game.h:79`, `extern GAME* gamePT;`) is the current game class. It is only a `GAME_PLAY` while the
  **play** scene runs. Title screen boot scenes, player select and the save menu are other classes. `play_init` sets
  `game->exec = play_main` (`src/game/m_play.c:466`), so `gamePT->exec == play_main` is a reliable check
  (`play_main` is declared in `include/m_play.h:129`).
- The title-screen demo also runs inside the play scene with a scripted player. Skip narration when `mEv_IsTitleDemo()`
  is true. `chkButton` and `chkTrigger` return FALSE in the title demo anyway.
- `Common_Get(player_actor_exists)` (s8, `include/m_common_data.h`, field at 0x0285BE) is set TRUE in
  `Player_actor_ct` (`src/game/m_player.c:651`) and FALSE in `Player_actor_dt` (`:668`). During scene transitions the
  player actor is destroyed and created again.
- `ACTOR_PART_PLAYER` = 3 (`include/m_actor.h:777-788`: FG=0, ITEM=1, UNUSED=2, PLAYER=3, NPC=4, BG=5, EFFECT=6,
  CONTROL=7).
- Many `mPlib_*` wrappers check `SubmenuArea_IsPlayer()` (`src/game/m_submenu.c:105`). On the GameCube the player
  code is an overlay that the submenus swap out. On PC everything is linked statically, so the struct fields and
  function pointers stay valid. Reading fields directly is always safe on PC. Calling `*_proc` pointers while a
  submenu is open is also fine on PC, but those wrappers return defaults then.

Recommended helper:

```c
#include "m_play.h"
#include "m_player.h"
#include "m_player_lib.h"
#include "m_common_data.h"
#include "m_event.h"

static PLAYER_ACTOR* acc_player(void) {
    if (gamePT == NULL || gamePT->exec != play_main) return NULL;
    if (!Common_Get(player_actor_exists)) return NULL;
    if (mEv_IsTitleDemo()) return NULL;           /* optional */
    return get_player_actor_withoutCheck((GAME_PLAY*)gamePT);
}
```

---

## 3. Player struct (`PLAYER_ACTOR`) and `ACTOR` base, verbatim

### 3.1 `struct player_actor_s` — `include/m_player.h:2081-2312`

The offset comments are GC offsets. Use field names, not offsets. The build is 32-bit, but the trailing
`sunburn_time_accum` was added for PC.

```c
/* sizeof(struct player_actor_s) == 0x13A8 */
struct player_actor_s {
    /* 0x0000 */ ACTOR actor_class;
    /* 0x0174 */ cKF_SkeletonInfo_R_c keyframe0;
    /* 0x01E4 */ cKF_SkeletonInfo_R_c keyframe1;
    /* 0x0252 */ s_xyz joint_data[mPlayer_JOINT_NUM + 1];
    /* 0x02F4 */ s_xyz morph_data[mPlayer_JOINT_NUM + 1];
    /* 0x0398 */ Mtx work_mtx[2][13];                /* swapped between frames */
    /* 0x0A18 */ cKF_SkeletonInfo_R_c item_keyframe; /* for item animations */
    /* 0x0A88 */ s_xyz item_joint_data[8];
    /* 0x0AB8 */ s_xyz item_morph_data[8];
    /* 0x0AE8 */ Mtx item_work_mtx[2][4]; /* swapped between frames */
    /* 0x0CE8 */ mPlayer_eye_pattern_c eye_pattern_normal;
    /* 0x0CEC */ int blink_count;
    /* 0x0CF0 */ int eye_tex_idx;
    /* 0x0CF4 */ int mouth_tex_idx;
    /* 0x0CF8 */ int now_main_index;
    /* 0x0CFC */ int prev_main_index;
    /* 0x0D00 */ int changed_main_index;
    /* 0x0D04 */ int now_item_main_index;
    /* 0x0D08 */ int requested_main_index;
    /* 0x0D0C */ int requested_main_index_priority;
    /* 0x0D10 */ int requested_main_index_changed;
    /* 0x0D14 */ int settled_requested_main_index_priority;
    /* 0x0D18 */ mPlayer_main_data main_data;                         // TODO: Union of many types...
    /* 0x0D60 */ mPlayer_request_main_data requested_main_index_data; // Union of many types...
    /* 0x0DA8 */ u8 _0DA8[0x0DB4 - 0x0DA8];                           /* unused */
    /* 0x0DB4 */ int animation0_idx;
    /* 0x0DB8 */ int animation1_idx;
    /* 0x0DBC */ int part_table_idx;
    /* 0x0DC0 */ int _0DC0;
    /* 0x0DC4 */ int item_shape_addr[2];
    /* 0x0DCC */ int item_anim_addr[2];
    /* 0x0DD4 */ int item_shape_segaddr[2];
    /* 0x0DDC */ int item_anim_segaddr[2];
    /* 0x0DE4 */ int item_shape_type[2];
    /* 0x0DEC */ int item_animation_idx[2];
    /* 0x0DF4 */ int item_bank_idx;
    /* 0x0DF8 */ f32 item_scale;
    /* 0x0DFC */ xyz_t shape_angle_delta;
    /* 0x0E08 */ xyz_t world_angle_delta;
    /* 0x0E14 */ s_xyz old_shape_angle;
    /* 0x0E1A */ s_xyz old_world_angle;
    /* 0x0E20 */ xyz_t shadow_pos;
    /* 0x0E2C */ xyz_t axe_pos;
    /* 0x0E38 */ xyz_t net_pos;
    /* 0x0E44 */ xyz_t net_top_col_pos;
    /* 0x0E50 */ xyz_t net_bot_col_pos;
    /* 0x0E5C */ s_xyz net_angle;
    /* 0x0E64 */ ACTOR* umbrella_actor;
    /* 0x0E68 */ int umbrella_state;
    /* 0x0E6C */ s8 unable_hand_item_in_demo;
    /* 0x0E6D */ s8 able_hand_all_item_in_demo;
    /* 0x0E70 */ u32 item_net_catch_label;
    /* 0x0E74 */ s8 item_net_catch_type;
    /* 0x0E75 */ s8 item_net_has_catch;
    /* 0x0E78 */ u32 item_net_catch_label_request_table[mPlayer_NET_CATCH_TABLE_COUNT];
    /* 0x0E98 */ s8 item_net_catch_type_request_table[mPlayer_NET_CATCH_TABLE_COUNT];
    /* 0x0EA0 */ xyz_t item_net_catch_pos_request_table[mPlayer_NET_CATCH_TABLE_COUNT];
    /* 0x0F00 */ f32 item_net_catch_radius_request_table[mPlayer_NET_CATCH_TABLE_COUNT];
    /* 0x0F20 */ int item_net_catch_request_use_count;
    /* 0x0F24 */ u32 item_net_catch_label_request_force;
    /* 0x0F28 */ s8 item_net_catch_type_request_force;
    /* 0x0F2C */ int item_net_catch_insect_idx;
#if VERSION >= VER_GAFU01_00
    /* 0x0F30 */ xyz_t item_net_catch_correct_pos;
    /* 0x0F3C */ int item_net_catch_correct_pos_set;
#endif
    /* 0x0F30 */ ACTOR* fishing_rod_actor_p;
    /* 0x0F34 */ xyz_t item_rod_top_pos;
    /* 0x0F40 */ xyz_t item_rod_virtual_top_pos;
    /* 0x0F4C */ int item_rod_top_pos_set;
    /* 0x0F50 */ s16 item_rod_angle_z;
    /* 0x0F54 */ ClObjTris_c item_axe_tris;
    /* 0x0F68 */ ClObjTrisElem_c item_axe_tris_elem_tbl[1];
    /* 0x0FAC */ ClObjTris_c item_net_tris;
    /* 0x0FC0 */ ClObjTrisElem_c item_net_tris_elem_tbl[1];
    /* 0x1004 */ xyz_t scoop_pos;
    /* 0x1010 */ ClObjPipe_c col_pipe;
    /* 0x102C */ xyz_t head_pos;
    /* 0x1038 */ xyz_t feel_pos;
    /* 0x1044 */ xyz_t right_hand_pos;
    /* 0x1050 */ xyz_t right_hand_move;
    /* 0x105C */ xyz_t left_hand_pos;
    /* 0x1068 */ MtxF right_hand_mtx;
    /* 0x10A8 */ MtxF left_hand_mtx;
    /* 0x10E8 */ xyz_t right_foot_pos;
    /* 0x10F4 */ xyz_t left_foot_pos;
    /* 0x1100 */ s_xyz right_foot_angle;
    /* 0x1106 */ s_xyz left_foot_angle;
    /* 0x110C */ int draw_effect_idx; // subtract 1 for the effect id
    /* 0x1110 */ s8 part_table[mPlayer_JOINT_NUM + 1];
    /* 0x112B */ s8 item_kind;
    /* 0x112C */ int item_matrix_set;
    /* 0x1130 */ xyz_t net_start_pos;
    /* 0x113C */ xyz_t net_end_pos;
    /* 0x1148 */ xyz_t other_item_start_pos;
    /* 0x1154 */ xyz_t other_item_end_pos;
    /* 0x1160 */ f32 other_item_move_dist;
    /* 0x1164 */ s_xyz windmill_param;
    /* 0x116A */ s_xyz windmill_angle;
    /* 0x1170 */ int balloon_start_pos_set_flag;
    /* 0x1174 */ ACTOR* balloon_actor;
    /* 0x1178 */ s16 balloon_lean_angle;
    /* 0x117A */ s_xyz balloon_angle;
    /* 0x1180 */ f32 balloon_add_rot_z;
    /* 0x1184 */ f32 balloon_anim_max_frame;
    /* 0x1188 */ f32 balloon_anim_speed;
    /* 0x118C */ int balloon_stop_movement_flag;
    /* 0x1190 */ s16 ballon_add_rot_x;
    /* 0x1192 */ s16 balloon_add_rot_x_counter;
    /* 0x1194 */ f32 balloon_current_frame;
    /* 0x1198 */ s8 address_able_display;
    /* 0x119A */ s_xyz head_angle;
    /* 0x11A0 */ xyz_t force_position;
    /* 0x11AC */ s_xyz force_angle;
    /* 0x11B2 */ u8 force_position_angle_flag;
    /* 0x11B4 */ f32 shake_tree_timer[3];
    /* 0x11C0 */ int shake_tree_ut_x[3];
    /* 0x11CC */ int shake_tree_ut_z[3];
    /* 0x11D8 */ int shake_tree_little[3];
    /* 0x11E4 */ xyz_t pitfall_pos;
    /* 0x11F0 */ int pitfall_flag;
    /* 0x11F4 */ f32 ripple_timer;
    /* 0x11F8 */ s8 ripple_foot_idx; // == 0: left, != 0: right
    /* 0x11F9 */ s8 bgm_volume_mode;
    /* 0x11FC */ int crash_snowball_for_wade;
    /* 0x1200 */ xyz_t snowball_dist;
    /* 0x120C */ int request_wade_dir;
    /* 0x1210 */ u16 cancel_wade_timer;
    /* 0x1214 */ int excute_cancel_wade;
    /* 0x1218 */ f32 geton_boat_wade_border_start;
    /* 0x121C */ u16 player_frame_counter;
    /* 0x121E */ s8 bee_chase_bgm_flag;
    /* 0x121F */ s8 status_for_bee;
    /* 0x1220 */ u32 able_force_speak_label;
    /* 0x1224 */ int player_sunburn_rankup;
    /* 0x1228 */ int player_sunburn_rankdown;
    /* 0x122C */ s8 radio_exercise_command_ring_buffer[mPlayer_RADIO_EXERCISE_COMMAND_RING_BUFFER_SIZE];
    /* 0x1234 */ s8 radio_exercise_ring_buffer_cmd_timer;
    /* 0x1238 */ int radio_exercise_command_ring_buffer_index;
    /* 0x123C */ int radio_exercise_continue_cmd_idx;
    /* 0x1240 */ f32 radio_exercise_cmd_timer;
    /* 0x1244 */ u32 old_sound_frame_counter;
    /* 0x1248 */ s16 boat_angleZ;
    /* 0x124C */ int change_color_request;
    /* 0x1250 */ int change_color_flag;
    /* 0x1254 */ f32 change_color_timer;
    /* 0x1258 */ int change_color_rgb[3];
    /* 0x1264 */ int change_color_near;
    /* 0x1268 */ int change_color_far;
    /* 0x126C */ int refuse_pickup_knife_fork_flag;
    /* 0x1270 */ int (*request_main_invade_all_proc)(GAME*, int);
    /* 0x1274 */ int (*request_main_refuse_all_proc)(GAME*, int);
    /* 0x1278 */ int (*request_main_return_demo_all_proc)(GAME*, int, f32, int);
    /* 0x127C */ int (*request_main_wait_all_proc)(GAME*, f32, f32, int, int);
    /* 0x1280 */ int (*request_main_talk_all_proc)(GAME*, ACTOR*, int, f32, int, int);
    /* 0x1284 */ int (*request_main_hold_all_proc)(GAME*, int, int, const xyz_t*, f32, int, int);
    /* 0x1288 */ int (*request_main_recieve_wait_all_proc)(GAME*, ACTOR*, int, int, mActor_name_t, int, int);
    /* 0x128C */ int (*request_main_give_all_proc)(GAME*, ACTOR*, int, int, mActor_name_t, int, int, int, int);
    /* 0x1290 */ int (*request_main_sitdown_all_proc)(GAME*, int, const xyz_t*, int, int);
    /* 0x1294 */ int (*request_main_close_furniture_all_proc)(GAME*, int);
    /* 0x1298 */ int (*request_main_lie_bed_all_proc)(GAME*, int, const xyz_t*, int, int, int);
    /* 0x129C */ int (*request_main_hide_all_proc)(GAME*, int);
    /* 0x12A0 */ int (*request_main_groundhog_proc)(GAME*, int);
    /* 0x12A4 */ int (*request_main_door_all_proc)(GAME*, const xyz_t*, s16, int, void*, int);
    /* 0x12A8 */ int (*request_main_outdoor_all_proc)(GAME*, int, int, int);
    /* 0x12AC */ int (*request_main_wash_car_all_proc)(GAME*, const xyz_t*, const xyz_t*, s16, ACTOR*, int);
    /* 0x12B0 */ int (*request_main_rotate_octagon_all_proc)(GAME*, ACTOR*, int, int, const xyz_t*, s16, int);
    /* 0x12B4 */ int (*request_main_throw_money_all_proc)(GAME*, const xyz_t*, s16, int);
    /* 0x12B8 */ int (*request_main_pray_all_proc)(GAME*, const xyz_t*, s16, int);
    /* 0x12BC */ int (*request_main_mail_jump_all_proc)(GAME*, const xyz_t*, s16, int);
    /* 0x12C0 */ int (*request_main_demo_wait_all_proc)(GAME*, int, void*, int);
    /* 0x12C4 */ int (*request_main_demo_walk_all_proc)(GAME*, f32, f32, f32, int, int);
    /* 0x12C8 */ int (*request_main_demo_geton_train_all_proc)(GAME*, const xyz_t*, s16, int);
    /* 0x12CC */ int (*request_main_demo_getoff_train_all_proc)(GAME*, const xyz_t*, s16, int);
    /* 0x12D0 */ int (*request_main_demo_standing_train_all_proc)(GAME*, int);
    /* 0x12D4 */ int (*request_main_stung_bee_all_proc)(GAME*, int);
    /* 0x12D8 */ int (*request_main_shock_all_proc)(GAME*, f32, s16, s8, int, int);
    /* 0x12DC */ int (*request_main_change_cloth_forNPC_proc)(GAME*, mActor_name_t, u16, int);
    /* 0x12E0 */ int (*request_main_push_snowball_all_proc)(GAME*, void*, int, int);
    /* 0x12E4 */ int (*request_main_stung_mosquito_all_proc)(GAME*, void*, int);
    /* 0x12E8 */ int (*request_main_switch_on_lighthouse_all_proc)(GAME*, const xyz_t*, s16, int);
    /* 0x12EC */ int (*request_main_demo_geton_boat_all_proc)(GAME*, const xyz_t*, s16, int);
    /* 0x12F0 */ int (*request_main_demo_getoff_boat_standup_all_proc)(GAME*, const xyz_t*, s16, int);
    /* 0x12F4 */ int (*request_main_demo_get_golden_item2_all_proc)(GAME*, int, int);
    /* 0x12F8 */ int (*request_main_demo_get_golden_axe_wait_all_proc)(GAME*, int);
    /* 0x12FC */ int (*check_request_main_priority_proc)(GAME*, int);
    /* 0x1300 */ void* (*get_door_label_proc)(GAME*);
    /* 0x1304 */ int (*Set_Item_net_catch_request_table_proc)(ACTOR*, GAME*, u32, s8, const xyz_t*, f32);
    /* 0x1308 */ f32 (*Get_Item_net_catch_swing_timer_proc)(ACTOR*, GAME*);
    /* 0x130C */ int (*Set_Item_net_catch_request_force_proc)(ACTOR*, GAME*, u32, s8);
    /* 0x1310 */ void (*Set_force_position_angle_proc)(GAME*, const xyz_t*, const s_xyz*, u8);
    /* 0x1314 */ u8 (*Get_force_position_angle_proc)(GAME*, xyz_t*, s_xyz*);
    /* 0x1318 */ int (*Get_WadeEndPos_proc)(GAME*, xyz_t*);
    /* 0x131C */ int (*Check_Label_main_push_snowball_proc)(GAME*, void*);
    /* 0x1320 */ int (*SetParam_for_push_snowball_proc)(GAME*, const xyz_t*, s16, f32);
    /* 0x1324 */ int (*able_submenu_request_main_index_proc)(GAME*);
    /* 0x1328 */ int (*check_able_change_camera_normal_index_proc)(ACTOR*);
    /* 0x132C */ int (*Check_able_force_speak_label_proc)(GAME*, void*);
    /* 0x1330 */ int (*check_cancel_request_change_proc_index_proc)(int);
    /* 0x1334 */ u32 (*Get_item_net_catch_label_proc)(ACTOR*);
    /* 0x1338 */ int (*Change_item_net_catch_label_proc)(ACTOR*, u32, s8);
    /* 0x133C */ int (*Check_StopNet_proc)(ACTOR*, xyz_t*);
    /* 0x1340 */ int (*Check_HitAxe_proc)(ACTOR*, xyz_t*);
    /* 0x1344 */ int (*Check_VibUnit_OneFrame_proc)(ACTOR*, const xyz_t*);
    /* 0x1348 */ int (*Check_HitScoop_proc)(ACTOR*, xyz_t*);
    /* 0x134C */ int (*Check_DigScoop_proc)(ACTOR*, xyz_t*);
    /* 0x1350 */ int (*check_request_change_item_proc)(GAME*);
    /* 0x1354 */ int (*Check_RotateOctagon_proc)(GAME*);
    /* 0x1358 */ int (*Check_end_stung_bee_proc)(ACTOR*);
    /* 0x135C */ int (*Get_status_for_bee_proc)(ACTOR*);
    /* 0x1360 */ int (*Set_ScrollDemo_forWade_snowball_proc)(ACTOR*, int, const xyz_t*);
    /* 0x1364 */ int (*Check_tree_shaken_proc)(ACTOR*, const xyz_t*);
    /* 0x1368 */ int (*Check_tree_shaken_little_proc)(ACTOR*, const xyz_t*);
    /* 0x136C */ int (*Check_tree_shaken_big_proc)(ACTOR*, const xyz_t*);
    /* 0x1370 */ int (*Check_Label_main_wade_snowball_proc)(GAME*, void*);
    /* 0x1374 */ int (*GetSnowballPos_forWadeSnowball_proc)(ACTOR*, xyz_t*);
    /* 0x1378 */ int (*CheckCondition_forWadeSnowball_proc)(GAME*, const xyz_t*, s16);
    /* 0x137C */ mActor_name_t (*Get_itemNo_forWindow_proc)(ACTOR*);
    /* 0x1380 */ int (*check_cancel_event_without_priority_proc)(GAME*);
    /* 0x1384 */ int (*CheckScene_AbleSubmenu_proc)();
    /* 0x1388 */ int (*Check_stung_mosquito_proc)(GAME*, void*);
    /* 0x138C */ int a_btn_pressed;
    /* 0x1390 */ int a_btn_triggers_submenu;
    /* 0x1394 */ mActor_name_t item_in_front; /* item directly in front of the player */
    /* 0x1398 */ xyz_t forward_ut_pos;        /* wpos of unit in front of player */
    /* 0x13A4 */ s8 update_scene_bg_mode;
#ifdef TARGET_PC
    f32 sunburn_time_accum;
#endif
};
```

The function pointers are assigned in `Player_actor_init_value` (`src/game/m_player.c:509ff`), for example
`Set_force_position_angle_proc` at `:575` and `Get_itemNo_forWindow_proc` at `:599`. The `requested_main_index_data`
union (`mPlayer_request_main_data`) is defined at `include/m_player.h:1400-1487`. The `main_data` union
(`mPlayer_main_data`) is at `:1978-2059`. Per-state members are in §5.3.

Fields most useful for accessibility:

| Field | Meaning |
|---|---|
| `actor_class.world.position` | feet position (f32) |
| `actor_class.world.angle.y` | movement heading (s16) |
| `actor_class.shape_info.rotation.y` | visual facing (s16). The tool, pickup and forward-tile code uses this. |
| `actor_class.speed` | current planar speed (≥0). Displacement per 60 fps frame is `0.5*speed` (see §10). |
| `actor_class.bg_collision_check.result` | `on_ground`, `hit_wall` (bitmask), `hit_wall_count`, `unit_attribute` (ground type), `is_in_water` (see §3.3) |
| `now_main_index` / `prev_main_index` / `changed_main_index` | state machine |
| `requested_main_index`, `requested_main_index_priority`, `requested_main_index_changed` | pending request (applied next frame) |
| `main_data.*` | per-state data: picked item, dig target, tree item, and so on (§5.3) |
| `item_kind` | in-hand tool model kind (s8, -1 = none) |
| `now_item_main_index` | `mPlayer_ITEM_MAIN_*` (e.g. ROD_VIB) |
| `item_in_front`, `forward_ut_pos` | FG item 20 units ahead and that position |
| `a_btn_pressed` | TRUE on frames where A was triggered |
| `fishing_rod_actor_p` | `UKI_ACTOR*` (bobber): `status`, `gyo_type`, `get_fish_type_proc` |
| `item_net_catch_label`, `item_net_catch_insect_idx`, `item_net_catch_type` | net catch (label = `aINS_INSECT_ACTOR*` when type==0) |
| `pitfall_flag`, `pitfall_pos` | pitfall that was triggered |
| `status_for_bee` | `mPlayer_STATUS_FOR_BEE_*` |
| `force_position`, `force_angle`, `force_position_angle_flag` | the force/snap mechanism (§11.4) |
| `shake_tree_timer[3]`, `shake_tree_ut_x/z[3]`, `shake_tree_little[3]` | trees recently shaken or brushed |

### 3.2 `ACTOR` base — `include/m_actor.h:1105-1155`

```c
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
/* include/m_lib.h:85-88 */
typedef struct { xyz_t position; s_xyz angle; } PositionAngle;
/* include/m_actor.h:1068ff: Shape_Info begins with */
    /* 0x00 */ s_xyz rotation;   /* <- shape_info.rotation.y is the visual facing */
```

`player_angle_y` and `player_distance_xz` are maintained by the engine on **every** actor relative to the player.
They are handy for NPC and object narration.

### 3.3 BG collision result (wall bump cues) — `include/m_collision_bg.h:193-261`

```c
#define mCoBG_DIDNT_HIT_WALL 0
#define mCoBG_HIT_WALL (1 << 0)       /* in contact with *any* wall        */
#define mCoBG_HIT_WALL_FRONT (1 << 1) /* in contact with wall to the front */
#define mCoBG_HIT_WALL_RIGHT (1 << 2) /* in contact with wall to the right */
#define mCoBG_HIT_WALL_LEFT (1 << 3)  /* in contact with wall to the left  */
#define mCoBG_HIT_WALL_BACK (1 << 4)  /* in contact with wall to the back  */

typedef struct collision_bg_check_result_s {
    u32 on_ground : 1;
    u32 hit_attribute_wall : 5;
    u32 hit_wall : 5; // 2 bits in prev byte
    u32 hit_wall_count : 3;
    u32 jump_flag : 1;
    u32 unit_attribute : 6; // 1 bit in prev byte
    u32 is_on_move_bg_obj : 1;
    u32 is_in_water : 1;
    u32 unk_flag1 : 1;
    u32 unk_flag2 : 1;
    u32 unk_flag3 : 1;
    u32 unk_flag4 : 1;
    u32 unk_flag5 : 1;
    u32 unk_flag6 : 4;
} mCoBG_CheckResult_c;

typedef struct collision_bg_check_s {
    mCoBG_Collision_u collision_units[5];
    mCoBG_CheckResult_c result;
    f32 wall_top_y;
    f32 wall_bottom_y;
    f32 ground_y;
    mCoBG_WallInfo_c wall_info[2];
    s16 in_front_wall_angle_y;
} mCoBG_Check_c;
```

Wall-bump cue: when `now_main_index` is WALK, RUN or DASH, the stick is held, `result.hit_wall & mCoBG_HIT_WALL`
is set and `actor_class.speed` stays near 0, the player is pushing into a wall.

---

## 4. Coordinates, units, angles

- `mFI_UNIT_BASE_SIZE 40` (`include/m_field_info.h:16`). 1 tile ("unit", "ut") = 40x40 world units.
  `mFI_UT_WORLDSIZE_HALF_X_F` = 20.
- Block (acre) = `UT_BASE_NUM` 16 units (`include/m_field_make.h:25`) = 640 world units. Town FG blocks are
  `FG_BLOCK_X_NUM` 5 x `FG_BLOCK_Z_NUM` 6 inside a 7x10 block grid (the border blocks are the edges).
- World to unit: `mFI_Wpos2UtNum(int* ut_x, int* ut_z, xyz_t wpos)` (`src/game/m_field_info.c:305`) = `(int)(x/40)`,
  `(int)(z/40)`. It returns FALSE if out of the field.
- Unit to centre: `mFI_UtNum2CenterWpos(xyz_t*, ut_x, ut_z)` (`:317`) = `ut*40 + 20`.
- Block: `mFI_Wpos2BlockNum(&bx,&bz,wpos)` (`:358`) and
  `mFI_Wpos2BkandUtNuminBlock(&bx,&bz,&ux,&uz,wpos)` (`:365`), which gives the unit within the block (0..15).
- FG item at a position: `mFI_GetUnitFG(xyz_t)` returns `mActor_name_t*` (NULL if outside).
- Y is up. **+Z is south (toward the camera, bottom of the screen); -Z is north. +X is east (screen right).** The town
  map, train tracks, river and beach follow the usual AC layout: north at the top, ocean at the bottom (south).
  `mFI_MOVEDIR_UP` means -Z.

### Angle convention (verified)

`atans_table(f32 x, f32 y)` (`src/system/sys_math_atan.c:101`) is `atan2(y, x)` in s16 units, so 0 is the +x axis and
0x4000 is +y. The game always calls it as `atans_table(dz, dx)` for yaw, for example
`Player_actor_Movement_axe_common` in `m_player_main_swing_axe.c_inc` and `Player_actor_SetPlayerAngle_forUki` in
`m_player_common.c_inc:1498`. Therefore:

```
yaw = atans_table(dz, dx)       (s16)
0x0000 = +Z = SOUTH (facing the camera)
0x4000 = +X = EAST
0x8000 = -Z = NORTH (facing away from camera)   (s16 -32768)
0xC000 = -X = WEST                                (s16 -16384)
direction vector: dx = sin_s(yaw), dz = cos_s(yaw)
```

Cross-checks in the code:
- `Player_actor_Get_Angle_fromDirection` (`m_player_common.c_inc:2209`): `mFI_MOVEDIR_RIGHT`→+90°,
  `LEFT`→-90°, `UP`→-180°, `DOWN`→0°.
- In `Player_actor_setup_main_Notice_net` the player is turned to rotation 0 to show the caught bug to the camera
  (`m_player_main_notice_net.c_inc` around line 80: `actor->shape_info.rotation.y = 0;`).
- `Actor_position_speed_set` (`src/game/m_actor.c:57`): `position_speed.x = speed*sin_s(angle.y)`,
  `.z = speed*cos_s(angle.y)`.

8-way naming helper:

```c
static const char* acc_dir8(s16 yaw) {
    static const char* n[8] = {"south","southeast","east","northeast","north","northwest","west","southwest"};
    return n[(((u16)yaw + 0x1000) >> 13) & 7];
}
```

Bearing from the player to a target (for beacons): `s16 b = atans_table(tz - pz, tx - px);`
`s16 rel = (s16)(b - p->actor_class.shape_info.rotation.y);`. Here rel > 0 means the target is counter-clockwise when
seen from above. Because +Z is toward the viewer (south) and +X is east, counter-clockwise from above means **to the
player's left**. For screen-space panning, use the world X difference directly: camera yaw is about 0x8000, so screen
right = +X.

Other angle macros (`include/m_lib.h:46-51`): `DEG2SHORT_ANGLE(deg)` = `(s16)(deg*65536/360)`, `DEG2SHORT_ANGLE2`
(int version), `SHORT2DEG_ANGLE(s)`.

---

## 5. Main action index (`mPlayer_INDEX_*`) with values

### 5.1 Verbatim enum — `include/m_player.h:100-224`

```c
enum {
    mPlayer_INDEX_DMA,                     /*   0 */
    mPlayer_INDEX_INTRO,                   /*   1 */
    mPlayer_INDEX_REFUSE,                  /*   2 */
    mPlayer_INDEX_REFUSE_PICKUP,           /*   3 */
    mPlayer_INDEX_RETURN_DEMO,             /*   4 */
    mPlayer_INDEX_RETURN_OUTDOOR,          /*   5 */
    mPlayer_INDEX_RETURN_OUTDOOR2,         /*   6 */
    mPlayer_INDEX_WAIT,                    /*   7 */
    mPlayer_INDEX_WALK,                    /*   8 */
    mPlayer_INDEX_RUN,                     /*   9 */
    mPlayer_INDEX_DASH,                    /*  10 */
    mPlayer_INDEX_TUMBLE,                  /*  11 */
    mPlayer_INDEX_TUMBLE_GETUP,            /*  12 */
    mPlayer_INDEX_TURN_DASH,               /*  13 */
    mPlayer_INDEX_FALL,                    /*  14 */
    mPlayer_INDEX_WADE,                    /*  15 */
    mPlayer_INDEX_DOOR,                    /*  16 */
    mPlayer_INDEX_OUTDOOR,                 /*  17 */
    mPlayer_INDEX_INVADE,                  /*  18 */
    mPlayer_INDEX_HOLD,                    /*  19 */
    mPlayer_INDEX_PUSH,                    /*  20 */
    mPlayer_INDEX_PULL,                    /*  21 */
    mPlayer_INDEX_ROTATE_FURNITURE,        /*  22 */
    mPlayer_INDEX_OPEN_FURNITURE,          /*  23 */
    mPlayer_INDEX_WAIT_OPEN_FURNITURE,     /*  24 */
    mPlayer_INDEX_CLOSE_FURNITURE,         /*  25 */
    mPlayer_INDEX_LIE_BED,                 /*  26 */
    mPlayer_INDEX_WAIT_BED,                /*  27 */
    mPlayer_INDEX_ROLL_BED,                /*  28 */
    mPlayer_INDEX_STANDUP_BED,             /*  29 */
    mPlayer_INDEX_PICKUP,                  /*  30 */
    mPlayer_INDEX_PICKUP_JUMP,             /*  31 */
    mPlayer_INDEX_PICKUP_FURNITURE,        /*  32 */
    mPlayer_INDEX_PICKUP_EXCHANGE,         /*  33 */
    mPlayer_INDEX_SITDOWN,                 /*  34 */
    mPlayer_INDEX_SITDOWN_WAIT,            /*  35 */
    mPlayer_INDEX_STANDUP,                 /*  36 */
    mPlayer_INDEX_SWING_AXE,               /*  37 */
    mPlayer_INDEX_AIR_AXE,                 /*  38 */
    mPlayer_INDEX_REFLECT_AXE,             /*  39 */
    mPlayer_INDEX_BROKEN_AXE,              /*  40 */
    mPlayer_INDEX_SLIP_NET,                /*  41 */
    mPlayer_INDEX_READY_NET,               /*  42 */
    mPlayer_INDEX_READY_WALK_NET,          /*  43 */
    mPlayer_INDEX_SWING_NET,               /*  44 */
    mPlayer_INDEX_PULL_NET,                /*  45 */
    mPlayer_INDEX_STOP_NET,                /*  46 */
    mPlayer_INDEX_NOTICE_NET,              /*  47 */
    mPlayer_INDEX_PUTAWAY_NET,             /*  48 */
    mPlayer_INDEX_READY_ROD,               /*  49 */
    mPlayer_INDEX_CAST_ROD,                /*  50 */
    mPlayer_INDEX_AIR_ROD,                 /*  51 */
    mPlayer_INDEX_RELAX_ROD,               /*  52 */
    mPlayer_INDEX_COLLECT_ROD,             /*  53 */
    mPlayer_INDEX_VIB_ROD,                 /*  54 */
    mPlayer_INDEX_FLY_ROD,                 /*  55 */
    mPlayer_INDEX_NOTICE_ROD,              /*  56 */
    mPlayer_INDEX_PUTAWAY_ROD,             /*  57 */
    mPlayer_INDEX_DIG_SCOOP,               /*  58 */
    mPlayer_INDEX_FILL_SCOOP,              /*  59 */
    mPlayer_INDEX_REFLECT_SCOOP,           /*  60 */
    mPlayer_INDEX_AIR_SCOOP,               /*  61 */
    mPlayer_INDEX_GET_SCOOP,               /*  62 */
    mPlayer_INDEX_PUTAWAY_SCOOP,           /*  63 */
    mPlayer_INDEX_PUTIN_SCOOP,             /*  64 */
    mPlayer_INDEX_TALK,                    /*  65 */
    mPlayer_INDEX_RECIEVE_WAIT,            /*  66 */
    mPlayer_INDEX_RECIEVE_STRETCH,         /*  67 */
    mPlayer_INDEX_RECIEVE,                 /*  68 */
    mPlayer_INDEX_RECIEVE_PUTAWAY,         /*  69 */
    mPlayer_INDEX_GIVE,                    /*  70 */
    mPlayer_INDEX_GIVE_WAIT,               /*  71 */
    mPlayer_INDEX_TAKEOUT_ITEM,            /*  72 */
    mPlayer_INDEX_PUTIN_ITEM,              /*  73 */
    mPlayer_INDEX_DEMO_WAIT,               /*  74 */
    mPlayer_INDEX_DEMO_WALK,               /*  75 */
    mPlayer_INDEX_DEMO_GETON_TRAIN,        /*  76 */
    mPlayer_INDEX_DEMO_GETON_TRAIN_WAIT,   /*  77 */
    mPlayer_INDEX_DEMO_GETOFF_TRAIN,       /*  78 */
    mPlayer_INDEX_DEMO_STANDING_TRAIN,     /*  79 */
    mPlayer_INDEX_DEMO_WADE,               /*  80 */
    mPlayer_INDEX_HIDE,                    /*  81 */
    mPlayer_INDEX_GROUNDHOG,               /*  82 */
    mPlayer_INDEX_RELEASE_CREATURE,        /*  83 */
    mPlayer_INDEX_WASH_CAR,                /*  84 */
    mPlayer_INDEX_TIRED,                   /*  85 */
    mPlayer_INDEX_ROTATE_OCTAGON,          /*  86 */
    mPlayer_INDEX_THROW_MONEY,             /*  87 */
    mPlayer_INDEX_PRAY,                    /*  88 */
    mPlayer_INDEX_SHAKE_TREE,              /*  89 */
    mPlayer_INDEX_MAIL_JUMP,               /*  90 */
    mPlayer_INDEX_MAIL_LAND,               /*  91 */
    mPlayer_INDEX_READY_PITFALL,           /*  92 */
    mPlayer_INDEX_FALL_PITFALL,            /*  93 */
    mPlayer_INDEX_STRUGGLE_PITFALL,        /*  94 */
    mPlayer_INDEX_CLIMBUP_PITFALL,         /*  95 */
    mPlayer_INDEX_STUNG_BEE,               /*  96 */
    mPlayer_INDEX_NOTICE_BEE,              /*  97 */
    mPlayer_INDEX_REMOVE_GRASS,            /*  98 */
    mPlayer_INDEX_SHOCK,                   /*  99 */
    mPlayer_INDEX_KNOCK_DOOR,              /* 100 */
    mPlayer_INDEX_CHANGE_CLOTH,            /* 101 */
    mPlayer_INDEX_PUSH_SNOWBALL,           /* 102 */
    mPlayer_INDEX_ROTATE_UMBRELLA,         /* 103 */
    mPlayer_INDEX_WADE_SNOWBALL,           /* 104 */
    mPlayer_INDEX_COMPLETE_PAYMENT,        /* 105 */
    mPlayer_INDEX_FAIL_EMU,                /* 106 */
    mPlayer_INDEX_STUNG_MOSQUITO,          /* 107 */
    mPlayer_INDEX_NOTICE_MOSQUITO,         /* 108 */
    mPlayer_INDEX_SWING_FAN,               /* 109 */
    mPlayer_INDEX_SWITCH_ON_LIGHTHOUSE,    /* 110 */
    mPlayer_INDEX_RADIO_EXERCISE,          /* 111 */
    mPlayer_INDEX_DEMO_GETON_BOAT,         /* 112 */
    mPlayer_INDEX_DEMO_GETON_BOAT_SITDOWN, /* 113 */
    mPlayer_INDEX_DEMO_GETON_BOAT_WAIT,    /* 114 */
    mPlayer_INDEX_DEMO_GETON_BOAT_WADE,    /* 115 */
    mPlayer_INDEX_DEMO_GETOFF_BOAT_STANDUP,/* 116 */
    mPlayer_INDEX_DEMO_GETOFF_BOAT,        /* 117 */
    mPlayer_INDEX_DEMO_GET_GOLDEN_ITEM,    /* 118 */
    mPlayer_INDEX_DEMO_GET_GOLDEN_ITEM2,   /* 119 */
    mPlayer_INDEX_DEMO_GET_GOLDEN_AXE_WAIT,/* 120 */

    mPlayer_INDEX_NUM                      /* 121 */
};
#define mPlayer_MAIN_INDEX_VALID(idx) ((idx) >= 0 && (idx) < mPlayer_INDEX_NUM)
```

(The value comments were added by me. They were computed by a script that parsed the header and checked against the
setup and main proc tables at `src/game/m_player.c:1177` and `:1595`.)

Speakable names for narration: WAIT "standing", WALK "walking", RUN "running", DASH "dashing", TUMBLE "tripped",
FALL "falling", WADE "crossing to next area", DOOR "entering", OUTDOOR "exiting", HOLD "holding furniture",
PUSH or PULL "moving furniture", SITDOWN, SITDOWN_WAIT "sitting", STANDUP, LIE_BED, WAIT_BED "in bed", PICKUP,
SWING_AXE "chopping", AIR_AXE "swung at nothing", REFLECT_AXE "axe bounced", BROKEN_AXE "axe broke",
READY_NET "net ready (holding A)", SWING_NET, PULL_NET "caught something", STOP_NET "missed or hit",
NOTICE_NET "showing catch", READY_ROD, CAST_ROD, AIR_ROD "can't fish here", RELAX_ROD "waiting for a bite",
VIB_ROD "fish on!", FLY_ROD "reeling in", COLLECT_ROD "reeled in, nothing", NOTICE_ROD "showing fish",
DIG_SCOOP "digging", FILL_SCOOP "filling hole", REFLECT_SCOOP "shovel hit something hard", AIR_SCOOP "can't dig here",
GET_SCOOP "dug something up", PUTIN_SCOOP "burying", TALK "talking", RECIEVE* "receiving item", GIVE* "giving item",
SHAKE_TREE, READY/FALL/STRUGGLE/CLIMBUP_PITFALL "fell in a pitfall", STUNG_BEE "stung", NOTICE_BEE,
REMOVE_GRASS "pulling weeds", SHOCK "startled", KNOCK_DOOR.

### 5.2 Classification tables (computed from the tables in `m_player_common.c_inc`)

**`Player_actor_Check_is_demo_mode`** (`m_player_common.c_inc:3039`, static). TRUE means a cutscene/demo state where
the player has no control. TRUE for: 4 RETURN_DEMO, 65 TALK, 66–71 RECIEVE_*/GIVE*, 73 PUTIN_ITEM, 74–80 DEMO_*,
84 WASH_CAR, 85 TIRED, 86 ROTATE_OCTAGON, 87 THROW_MONEY, 88 PRAY, 101 CHANGE_CLOTH, 105 COMPLETE_PAYMENT,
106 FAIL_EMU, 112–120 DEMO_* (boat, golden items). Everything else is FALSE.

**Free-movement states** (where stick input moves the player): 7 WAIT, 8 WALK, 9 RUN, 10 DASH, 13 TURN_DASH, plus 43
READY_WALK_NET (walking with the net held). The PC tool-switch code uses `WAIT..DASH` (7..10) as "free movement"
(`src/game/m_player.c:1554-1593`). The pitfall table below is the engine's own list of "walking around" states.

**Pitfall-trigger states** (`Player_actor_check_pitfall`, `m_player_common.c_inc:6563`): 7 WAIT, 8 WALK, 9 RUN,
10 DASH, 13 TURN_DASH, 41 SLIP_NET, 42 READY_NET, 43 READY_WALK_NET, 102 PUSH_SNOWBALL.

**Address-able display** (`Player_actor_Set_address_able_display`, `:155`, stored in `p->address_able_display`,
`mPlib_Get_address_able_display()`). `mPlayer_ADDRESSABLE_TRUE` (0) means the player is idle or acting and can be
talked to: 7 WAIT, 37 SWING_AXE, 38 AIR_AXE, 39 REFLECT_AXE, 41 SLIP_NET, 44 SWING_NET, 46 STOP_NET, 51 AIR_ROD,
58–62 scoop actions, 89 SHAKE_TREE, 90/91 MAIL_JUMP/LAND, 103 ROTATE_UMBRELLA, 109 SWING_FAN, 111 RADIO_EXERCISE.
Other values: 1 FALSE_MOVEMENT, 2 FALSE_TALKING (TALK, RECIEVE*, GIVE*, DEMO*, furniture open/close, notice
net/rod…), 3 FALSE_READY_NET.

**Can tools be shown** (`Player_actor_CheckPlayer_AbleLoadItem`, `:2905`, values `mPlayer_ABLE_ITEM_*`): NONE in DMA,
INTRO, RETURN_OUTDOOR, DOOR, OUTDOOR, furniture/bed/sit states, train demos, HIDE, WASH_CAR, TIRED, octagon,
money/pray, KNOCK_DOOR, payment, lighthouse, radio exercise. CAN_USE_UMBRELLA in talk/give/receive/demo-walk/boat.
CAN_USE_ALL elsewhere.

```c
/* include/m_player.h:75-82, 722-729, 707-713, 731-744, 675-681 */
enum { mPlayer_ADDRESSABLE_TRUE, mPlayer_ADDRESSABLE_FALSE_MOVEMENT, mPlayer_ADDRESSABLE_FALSE_TALKING,
       mPlayer_ADDRESSABLE_FALSE_READY_NET, mPlayer_ADDRESSABLE_NUM };
enum { mPlayer_ABLE_ITEM_CAN_USE_ALL, mPlayer_ABLE_ITEM_CAN_USE_UMBRELLA, mPlayer_ABLE_ITEM_RESTRICTED,
       mPlayer_ABLE_ITEM_NONE, mPlayer_ABLE_ITEM_NUM };
enum { mPlayer_STATUS_FOR_BEE_WAIT, mPlayer_STATUS_FOR_BEE_ATTACK, mPlayer_STATUS_FOR_BEE_ENTER_BUILDING,
       mPlayer_STATUS_FOR_BEE_NUM };
enum { mPlayer_AXE_HIT_NONE, mPlayer_AXE_HIT_REFLECT, mPlayer_AXE_HIT_TREE, mPlayer_AXE_HIT_NUM };
enum { mPlayer_AXE_BREAK_FROM_SWING, mPlayer_AXE_BREAK_FROM_REFLECT, mPlayer_AXE_BREAK_FROM_NUM };
enum { mPlayer_CREATURE_INSECT, mPlayer_CREATURE_GYOEI, mPlayer_CREATURE_BALLOON, mPlayer_CREATURE_NUM };
```

Public helper predicates (`src/game/m_player_lib.c:3656-3754`): `mPlib_check_player_actor_main_index_Furniture_Move`
(PUSH/PULL), `_RecieveMove`, `_Pitfall` (92–95), `_OutDoorMove`, `_OutDoorMove2`, `_AllWade` (WADE, DEMO_WADE,
WADE_SNOWBALL, DEMO_GETON_BOAT_WADE), `_catch_insect` (SWING_NET with catch, PULL_NET, NOTICE_NET, PUTAWAY_NET),
`_catch_fish` (FLY_ROD, NOTICE_ROD, PUTAWAY_ROD).

### 5.3 Which `main_data` member is valid for which index (verbatim structs)

`p->main_data` is a union; only the member that matches `now_main_index` is valid. Key members
(`include/m_player.h:1491-1976`):

```c
typedef struct player_main_door_s { u32 label; } mPlayer_main_door_c;                 /* DOOR: label = ACTOR* of building */
typedef struct player_main_outdoor_s { int is_demo; } mPlayer_main_outdoor_c;         /* OUTDOOR */
typedef struct player_main_hold_s { int ftr_no; s16 angle_y; xyz_t player_pos; int flags; } mPlayer_main_hold_c; /* HOLD */
typedef struct player_main_push_s { int ftr_no; } mPlayer_main_push_c;                /* PUSH */
typedef struct player_main_pull_s { int ftr_no; xyz_t start_pos; xyz_t ofs; f32 timer; } mPlayer_main_pull_c;   /* PULL */
typedef struct player_main_sitdown_s { int ftrID; } mPlayer_main_sitdown_c;           /* SITDOWN */
typedef struct player_main_sitdown_wait_s { int ftrID; } mPlayer_main_sitdown_wait_c; /* SITDOWN_WAIT */
typedef struct player_main_wade_s {                                                    /* WADE (acre scroll) */
    int dir;            /* mFI_MOVEDIR_* */
    xyz_t start_pos;
    xyz_t end_pos;
    f32 timer;
} mPlayer_main_wade_c;

typedef struct player_main_pickup_s {                                                  /* PICKUP */
    xyz_t target_pos;
    xyz_t item_pos;
    xyz_t item_offset;
    f32 scale;
    f32 timer;
    mActor_name_t item;
    int exchange_flag;   /* TRUE = pockets were full -> PICKUP_EXCHANGE follows */
    int signboard_flag;
} mPlayer_main_pickup_c;

typedef struct player_main_pickup_jump_s {                                             /* PICKUP_JUMP (from furniture/table) */
    xyz_t target_pos; xyz_t item_pos; xyz_t item_offset; f32 scale;
    mActor_name_t item; int ftr_flag; int exchange_flag;
} mPlayer_main_pickup_jump_c;

typedef struct player_main_pickup_furniture_s {                                        /* PICKUP_FURNITURE */
    xyz_t target_pos; xyz_t item_pos; xyz_t item_offset; f32 scale;
    mActor_name_t item; int exchange_flag;
} mPlayer_main_pickup_furniture_c;

typedef struct player_main_pickup_exchange_s {                                         /* PICKUP_EXCHANGE */
    xyz_t target_pos; mActor_name_t item; int msg_mode; int submenu_flag;
} mPlayer_main_pickup_exchange_c;

typedef struct player_main_axe_common_s {
    /* 0x00 */ xyz_t target_pos;
    /* 0x0C */ mActor_name_t item;         /* FG item hit (tree / rock / EMPTY_NO) */
    /* 0x0E */ u16 axe_damage_no;          /* axe item id after this hit (EMPTY_NO = breaks) */
} mPlayer_main_axe_common_c;

typedef struct player_main_swing_axe_s {                                               /* SWING_AXE (tree) */
    /* 0x00 */ mPlayer_main_axe_common_c axe_common;
    /* 0x10 */ int tree_ut_x;
    /* 0x14 */ int tree_ut_z;
    /* 0x18 */ int bee_flag;
    /* 0x1C */ s16 bee_angle_y;
    /* 0x20 */ f32 bee_counter;
} mPlayer_main_swing_axe_c;

typedef struct player_main_reflect_axe_s {                                             /* REFLECT_AXE (rock/wall/actor) */
    /* 0x00 */ mPlayer_main_axe_common_c axe_common;
    /* 0x10 */ ACTOR* reflect_actor_p;
} mPlayer_main_reflect_axe_c;

typedef struct player_main_broken_axe_s {                                              /* BROKEN_AXE */
    mPlayer_main_axe_u axe;
    int break_type; /* mPlayer_AXE_BREAK_FROM_* */
    f32 _28;
    int _2C;
} mPlayer_main_broken_axe_c;

typedef struct player_main_dig_scoop_s { xyz_t target_pos; mActor_name_t item; } mPlayer_main_dig_scoop_c;       /* DIG_SCOOP */
typedef struct player_main_fill_scoop_s { xyz_t target_pos; } mPlayer_main_fill_scoop_c;                         /* FILL_SCOOP */
typedef struct player_main_reflect_scoop_s { xyz_t target_pos; mActor_name_t item; ACTOR* reflect_actor_p; } mPlayer_main_reflect_scoop_c; /* REFLECT_SCOOP */
typedef struct player_main_get_scoop_s {                                                                          /* GET_SCOOP */
    xyz_t target_pos;
    mActor_name_t item;
    f32 scale;
    int success_flag;    /* TRUE = went into pockets; FALSE = pockets full */
    f32 timer;
    int msg_mode;
    int submenu_flag;
} mPlayer_main_get_scoop_c;
typedef struct player_main_putaway_scoop_s { xyz_t target_pos; mActor_name_t item; f32 scale; int submenu_flag; } mPlayer_main_putaway_scoop_c;
typedef struct player_main_putin_scoop_s { xyz_t target_pos; mActor_name_t item; int get_gold_scoop_flag; } mPlayer_main_putin_scoop_c; /* PUTIN_SCOOP (bury) */

typedef struct player_main_talk_s {                                                    /* TALK */
    ACTOR* talk_actor_p;
    int turn_flag;
    int feel_type;
} mPlayer_main_talk_c;

typedef struct player_main_release_creature_s {                                        /* RELEASE_CREATURE */
    int type;            /* mPlayer_CREATURE_* */
    int golden_scoop_flag;
    ACTOR* release_actor_p;
    f32 timer;
    int actor_birth_flag;
} mPlayer_main_release_creature_c;

typedef struct player_main_pull_net_s { f32 timer; int already_collected; } mPlayer_main_pull_net_c;   /* PULL_NET */
typedef struct player_main_notice_net_s {                                              /* NOTICE_NET */
    int state;
    int not_full_pocket;    /* TRUE = bug went into pockets */
    int exchange_flag;
    int already_collected;  /* TRUE = not a new encyclopedia entry */
    int end_effect_flag;
} mPlayer_main_notice_net_c;

typedef struct player_main_cast_rod_s { xyz_t bobber_target_pos; } mPlayer_main_cast_rod_c;           /* CAST_ROD */
typedef struct player_main_relax_rod_s { int bee_flag; int mosquito_flag; } mPlayer_main_relax_rod_c; /* RELAX_ROD */
typedef struct player_main_notice_rod_s {                                              /* NOTICE_ROD */
    f32 timer;
    int state;
    int not_full_pocket;    /* TRUE = fish went into pockets */
    s16 angle_y;
    int exchange_flag;
    int already_collected;
    int end_effect_flag;
} mPlayer_main_notice_rod_c;

typedef struct player_main_shake_tree_s {                                              /* SHAKE_TREE */
    xyz_t target_pos;
    mActor_name_t item;     /* tree FG item, e.g. TREE_APPLE_FRUIT, TREE_BEES, TREE_1000BELLS */
    int tree_ut_x;
    int tree_ut_z;
    int bee_flag;           /* TRUE once bees spawned */
    s16 bee_angle_y;
    f32 bee_spawn_timer;
} mPlayer_main_shake_tree_c;

typedef struct player_main_struggle_pitfall_s {                                        /* STRUGGLE_PITFALL */
    f32 button_presses;     /* escapes when >= 20.0f */
    f32 target_anim_speed;
} mPlayer_main_struggle_pitfall_c;
typedef struct player_main_stung_bee_s { f32 timer; } mPlayer_main_stung_bee_c;
typedef struct player_main_notice_bee_s { f32 timer; int msg_mode; } mPlayer_main_notice_bee_c;
typedef struct player_main_remove_grass_s { xyz_t grass_pos; xyz_t target_pos; } mPlayer_main_remove_grass_c;
typedef struct player_main_shock_s { f32 start_time; s16 target_angle_y; f32 timer; f32 end_time;
                                     s8 bee_chase_bgm_flag; int axe_flag; int bgm_stop_flag; } mPlayer_main_shock_c;
typedef struct player_main_change_netcloth_s { ACTOR* talk_actor; int turn_flag; int prev_main_index;
                                               mActor_name_t cloth_item; u16 cloth_idx; } mPlayer_main_change_cloth_c;
typedef struct player_main_demo_get_golden_item_s { f32 timer; int msg_mode; int type; } mPlayer_main_demo_get_golden_item_c;
```

Request data (`requested_main_index_data`) is valid while `requested_main_index_changed` is TRUE. Examples:
`requested_main_index_data.door` (`mPlayer_request_door_c { s16 angle_y; xyz_t player_pos; int type; u32 label; }`,
`include/m_player.h:887`) and `.pickup` (`{ int inv_slot; mActor_name_t item; xyz_t target_pos; xyz_t item_pos; int flag; }`,
`:1068`). You can use these to announce an action one frame before it starts.

---

## 6. How the state machine changes (timing and change detection)

Per-frame player update (`Player_actor_move`, `src/game/m_player.c:1595-1734`):

```c
Player_actor_move_other_func1(actorx, game);   /* m_player_other_func.c_inc:239 -> applies pending request */
idx = player->now_main_index;
(*proc[idx])(actorx, game);                    /* the per-state main proc */
Player_actor_move_other_func2(actorx, game);   /* :256 -> check_forward, pitfall, shake trees, ... */
#ifdef PC_ENHANCEMENTS
Player_actor_check_and_switch_tool(game);      /* D-pad tool cycling */
#endif
```

- A state requests the next state with `Player_actor_request_main_index(game, idx, priority)`
  (`m_player_common.c_inc:7`). That sets `requested_main_index`, `requested_main_index_priority` and
  `requested_main_index_changed = TRUE`. A request goes through only if its priority is higher than the pending one:
  `Player_actor_check_request_main_able` (`:4319`).
- Next frame, `move_other_func1` → `Player_actor_change_proc_index` → `Player_actor_change_main_index`
  (`src/game/m_player.c:1177-1324`) runs `settle_main` (the exit handler of the old state) and then the setup proc of
  the new state. The setup proc ends in `Player_actor_setup_main_Base2` (`m_player_common.c_inc:1449`):
  `prev_main_index = now_main_index; now_main_index = new; requested_main_index_changed = FALSE;`.
  `changed_main_index` is TRUE only on that frame (`m_player.c:1326`).
- So **at most one index change happens per frame**, at the start of the player's update, and every state lasts at
  least one frame. Polling `now_main_index` once per frame after the actors update catches every transition
  (`prev_main_index` gives the old one). The setup proc has already filled `main_data` on that frame (for example
  `main_data.pickup.item`).
- Actors (including the player) update only when `play->submenu.process_status == mSM_PROCESS_WAIT` and no
  screen-transition wipe is moving (`play->fb_mode != FBDEMO_MODE_MOVE`). See `Game_play_move` /
  `Game_play_move_fbdemo_not_move` in `src/game/m_play.c:502-600`. The order is: `mSM_submenu_ctrl`, `mDemo_Main`,
  `mEv_run`, `mSM_submenu_move`, `CollisionCheck_OC`, **`Actor_info_call_actor`** (player plus all actors),
  `mMsg_Main`, then the camera (`Game_play_camera_proc`), then `watch_my_step_move`.
- With PC variable frame rate (`graph->dt_num_60fps_frames`, `include/graph.h:94`), every game frame still runs one
  player update. Timers are scaled by dt.
- Debug mirror: at the end of `move_other_func2` the game writes `SETREG(PLAYERREG, 87..93, …)` (main index, priority,
  angle, shape angle, pos x/y/z; `m_player_other_func.c_inc:274-280`). This is not needed if you read the struct.

Optional single hook (only if polling is somehow insufficient): in `Player_actor_move` right after
`(*proc[idx])(actorx, game);` add `#ifdef TARGET_PC pc_access_on_player_moved(actorx, game); #endif`.

---

## 7. Equipped tool / held item

- Saved equipment (the tool slot of the inventory): `Common_Get(now_private)->equipment`
  (`include/m_private.h:210`, `mActor_name_t`). Read and written by `Player_actor_Get_ItemNoSubmenu` and
  `Player_actor_Set_ItemNoSubmenu` (`src/game/m_player_item_common.c_inc:1-13`). ITM ids include `ITM_AXE`,
  `ITM_AXE_USE_1..7` (wear levels), `ITM_GOLDEN_AXE`, `ITM_NET`, `ITM_GOLDEN_NET`, `ITM_ROD`, `ITM_SHOVEL`, umbrellas,
  balloons, pinwheels and fans. Get the name with `mIN_copy_name_str(u8* str16, item)`
  (`include/m_item_name.h:43`, `mIN_ITEM_NAME_LEN 16`, game charset).
- ITM to kind: `s8 mPlib_Get_ItemNoToItemKind(mActor_name_t)` (`src/game/m_player_lib.c:1454`).
- What is actually in hand right now: `p->item_kind` (`mPlib_Check_now_handin_item_kind()`, `:3377`;
  `mPlib_Check_now_handin_item()` = `item_kind >= 0`, `:3381`). It is -1 when the scene does not allow tools (indoors)
  or the state does not show items (see the AbleLoadItem table).
- Item main sub-state: `p->now_item_main_index` (`mPlayer_ITEM_MAIN_*`, `include/m_player.h:445-472`).

```c
/* include/m_player.h:477-589 (abridged values: AXE=0, AXE_USE_1..7 = 1..7, GOLD_AXE=8, NET=9, GOLD_NET=10,
   UMBRELLA00..31 = 11..42, ORG_UMBRELLA00..07 = 43..50, ROD=51, GOLD_ROD=52, SHOVEL=53, GOLD_SHOVEL=54,
   balloons 55..62, pinwheels 63..70, fans 71..78, NUM=79) */
#define mPlayer_ITEM_KIND_NONE -1
#define mPlayer_ITEM_IS_AXE(kind) mPlayer_ITEM_KIND_CHECK(kind, mPlayer_ITEM_KIND_AXE, mPlayer_ITEM_KIND_GOLD_AXE)
#define mPlayer_ITEM_IS_NET(kind) mPlayer_ITEM_KIND_CHECK(kind, mPlayer_ITEM_KIND_NET, mPlayer_ITEM_KIND_GOLD_NET)
#define mPlayer_ITEM_IS_ROD(kind) mPlayer_ITEM_KIND_CHECK(kind, mPlayer_ITEM_KIND_ROD, mPlayer_ITEM_KIND_GOLD_ROD)
#define mPlayer_ITEM_IS_SHOVEL(kind) mPlayer_ITEM_KIND_CHECK(kind, mPlayer_ITEM_KIND_SHOVEL, mPlayer_ITEM_KIND_GOLD_SHOVEL)
#define mPlayer_ITEM_IS_UMBRELLA(kind) mPlayer_ITEM_KIND_CHECK(kind, mPlayer_ITEM_KIND_UMBRELLA00, mPlayer_ITEM_KIND_ORG_UMBRELLA07)
#define mPlayer_ITEM_IS_BALLOON(kind) ...
#define mPlayer_ITEM_IS_WINDMILL(kind) ...
#define mPlayer_ITEM_IS_FAN(kind) ...
#define mPlayer_ITEM_IS_NOT_TOOL(kind) (UMBRELLA||BALLOON||WINDMILL||FAN)

enum {
    mPlayer_ITEM_MAIN_NONE, mPlayer_ITEM_MAIN_AXE_NORMAL, mPlayer_ITEM_MAIN_NET_NORMAL, mPlayer_ITEM_MAIN_NET_SWING,
    mPlayer_ITEM_MAIN_NET_STOP, mPlayer_ITEM_MAIN_TUMBLE, mPlayer_ITEM_MAIN_TUBMLE_GETUP, mPlayer_ITEM_MAIN_NET_PULL,
    mPlayer_ITEM_MAIN_NET_PUTAWAY, mPlayer_ITEM_MAIN_NET_COMPLETE_COLLECTION, mPlayer_ITEM_MAIN_UMBRELLA_NORMAL,
    mPlayer_ITEM_MAIN_ROD_NORMAL, mPlayer_ITEM_MAIN_ROD_READY, mPlayer_ITEM_MAIN_ROD_CAST, mPlayer_ITEM_MAIN_ROD_AIR,
    mPlayer_ITEM_MAIN_ROD_RELAX, mPlayer_ITEM_MAIN_ROD_COLLECT, mPlayer_ITEM_MAIN_ROD_VIB, mPlayer_ITEM_MAIN_ROD_FLY,
    mPlayer_ITEM_MAIN_ROD_PUTAWAY, mPlayer_ITEM_MAIN_SCOOP_NORMAL, mPlayer_ITEM_MAIN_BALLOON_NORMAL,
    mPlayer_ITEM_MAIN_WINDMILL_NORMAL, mPlayer_ITEM_MAIN_FAN_NORMAL, mPlayer_ITEM_MAIN_NUM,
};
```

- PC enhancement, D-pad tool switching (outdoors only, free-movement states only;
  `src/game/m_player.c:1456-1593`): D-Left / D-Right cycles tools from the pockets into equipment
  (`TrySwitchToolSlot`, `:1474`). D-Down puts the equipped tool away (`TryPutawayTool`, `:1530`; plays SE 0x100A if
  the pockets are full). The resulting states are TAKEOUT_ITEM (72) and PUTIN_ITEM (73). Narrate by watching
  `equipment` change. Note that the default keyboard map puts the D-pad on **I J K L** (`pc/DOCUMENTATION.md`, Input).
- Axe wear: each hit raises `Common_Get(axe_damage)`. At 9 the axe item is downgraded
  (`Player_actor_GetitemNo_forDamageAxe`, `m_player_common.c_inc:3446`) and applied at animation frame 15
  (`Player_actor_ChangeItemNo_axe_common`, `m_player_main_swing_axe.c_inc:189`). When it reaches `EMPTY_NO` the axe
  breaks (BROKEN_AXE 40).

---

## 8. Input pipeline: PADRead → padmgr → game->pads → mcon → player

### 8.1 Data flow per frame

1. `graph_main` (`src/graph.c:~334` (AUS) / `:372` (US/PC)) → `game_get_controller(game)` (`src/game.c:113`) →
   `padmgr_RequestPadData(game->pads, 1)` (`src/padmgr.c:390`).
2. On PC, `padmgr_RequestPadData` polls once per frame (guarded by `pc_frame_counter`) through `padmgr_UpdatePC()`
   (`src/padmgr.c:317-387`):
   - `JW_JUTGamePad_read();` (JSystem pad; it **also calls `PADRead`**, `src/static/JSystem/JUtility/JUTGamePad.cpp:82`)
   - `PADRead(pad_status);` → `pc/src/pc_pad.c:54-175` builds GC-format `PADStatus` from the keyboard (keybindings.ini)
     and the SDL gamepad.
   - Conversion from GC to N64 button bits into `this->cur_pads[i]` (`:333-356`). The C-stick becomes the
     C-Up/Down/Left/Right buttons when |substick| ≥ 29.
   - Pause and input-drain suppression zero everything while `g_pc_paused` is set (`:358-380`).
   - `padmgr_HandleDoneReadPadMsg()` (`:118-170`) computes `now`, `last`, `on` (newly pressed) and `off` and calls
     `pad_correct_stick` (`src/static/libu64/pad.c:17`, which only fills `off.stick_*` = raw*60/72; the game uses `now`).
   - `padmgr_RequestPadData_NonLock(pad, 1)` copies into `game->pads[]`.
3. `play_main` (`src/game/m_play.c:~857`) → `mCon_main(game)` (`:867`) → `mCon_calc(&game->mcon, pads[0].now.stick_x,
   pads[0].now.stick_y)` (`src/game/m_controller.c:26-78`).
4. Player code reads `gamePT->mcon.*` through `Player_actor_GetController_*` (`src/game/m_player_controller.c_inc:146-179`)
   and buttons through `chkButton`/`chkTrigger` (`src/game/m_controller.c:86-132`, which read
   `gamePT->pads[0].now.button` and `.on.button`).

### 8.2 Structs, verbatim

```c
/* include/libultra/osContPad.h (TARGET_PC branch) */
typedef struct {
    /* 0x00 */ u16 button;
    /* 0x02 */ s8 stick_x;
    /* 0x03 */ s8 stick_y;
    /* 0x04 */ u8 errno;
} OSContPad;

/* include/libu64/pad.h:11-17 */
typedef struct {
  /* 0x00 */ OSContPad now;
  /* 0x06 */ OSContPad last;
  /* 0x0C */ OSContPad on;
  /* 0x12 */ OSContPad off;
} pad_t;

/* include/game.h:17-34 (GAME = struct game_s; GAME_PLAY starts with it) */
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

/* include/m_controller.h:13-37 */
typedef struct controller_s {
  /* 0x00 */ f32 move_pX;
  /* 0x04 */ f32 move_pY;
  /* 0x08 */ f32 move_pR;
  /* 0x0C */ s16 move_angle;
  /* 0x10 */ f32 last_move_pX;
  /* 0x14 */ f32 last_move_pY;
  /* 0x18 */ f32 last_move_pR;
  /* 0x1C */ s16 last_move_angle;
  /* 0x20 */ f32 adjusted_pX;
  /* 0x24 */ f32 adjusted_pY;
  /* 0x28 */ f32 adjusted_pR;
  /* 0x2C */ f32 last_adjusted_pX;
  /* 0x30 */ f32 last_adjusted_pY;
  /* 0x34 */ f32 last_adjusted_pR;
} MCON;
#define STICK_MIN 9.899495f
#define STICK_MAX 61.0f
#define STICK_UNCORRECTED_SCALE (1.0f / STICK_MAX)
#define STICK_CORRECTED_SCALE (1.0f / (STICK_MAX - STICK_MIN))

/* include/dolphin/pad.h */
typedef struct PADStatus {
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
#define PAD_BUTTON_LEFT  0x0001   #define PAD_BUTTON_RIGHT 0x0002   #define PAD_BUTTON_DOWN 0x0004
#define PAD_BUTTON_UP    0x0008   #define PAD_TRIGGER_Z    0x0010   #define PAD_TRIGGER_R   0x0020
#define PAD_TRIGGER_L    0x0040   #define PAD_BUTTON_A     0x0100   #define PAD_BUTTON_B    0x0200
#define PAD_BUTTON_X     0x0400   #define PAD_BUTTON_Y     0x0800   #define PAD_BUTTON_START 0x1000

/* include/types.h:113-129 (N64-style, what the game logic tests) */
#define BUTTON_CRIGHT 0x0001  #define BUTTON_CLEFT 0x0002  #define BUTTON_CDOWN 0x0004  #define BUTTON_CUP 0x0008
#define BUTTON_R 0x0010       #define BUTTON_L 0x0020      #define BUTTON_X 0x0040      #define BUTTON_Y 0x0080
#define BUTTON_DRIGHT 0x0100  #define BUTTON_DLEFT 0x0200  #define BUTTON_DDOWN 0x0400  #define BUTTON_DUP 0x0800
#define BUTTON_START 0x1000   #define BUTTON_Z 0x2000      #define BUTTON_B 0x4000      #define BUTTON_A 0x8000
```

`mCon_calc` (`src/game/m_controller.c:26-66`):
`t = |stick|`. If `t ≤ 9.9`, everything is 0 (dead zone). Otherwise `move_angle = atans_table(stick_x, stick_y)` (0 =
right, 0x4000 = up). The stick is clamped to radius 61. `move_pX = stick_x/61` (but 0 if |stick_x| ≤ 9.9, per axis),
`move_pY` likewise, and `move_pR = t/61` (1.0 at t ≥ 61). The `adjusted_*` values rescale (t-9.9)/(61-9.9).
Keyboard WASD gives ±80 per axis (`pc/src/pc_pad.c:9`), which means full tilt.

### 8.3 What the player reads (`src/game/m_player_controller.c_inc`)

| Function (line) | Source |
|---|---|
| `Player_actor_CheckController_forPickup` (1) | `chkTrigger(BUTTON_B)` (**B picks up**) |
| `..._forAxe` (15), `..._forRod` (45), `..._forScoop` (60), `..._forUmbrella` (75) | `chkTrigger(BUTTON_A)` if the matching tool kind is in hand |
| `..._forNet` (30) | `chkButton(BUTTON_A)` (**hold** A readies the net, release swings) |
| `..._forFan` (90) | trigger or hold A |
| `..._forShake_tree` (114) | `chkTrigger(BUTTON_A)` when no tool or a non-tool item is in hand (PC_ENHANCEMENTS: also with net or rod) |
| `..._forStruggle_pitfall` (137) | A trigger = 1.0 |
| `..._forDush` (141) | `mPlib_CheckButtonOnly_forDush()` = **B or L or R held** (`m_player_lib.c:3770`) |
| `GetController_move_percentX/Y/R`, `move_angle`, `old_move_angle`, `recognize_percentR` (146-179) | `gamePT->mcon.*` |
| `..._forRadio_exercise` (181) | `JW_JUTGamepad_getSubStickValue/Angle` (C-stick through JSystem) |

Talking, doors, mailbox, signs, the shop and so on: NPCs and objects check `chkTrigger(BUTTON_A)` themselves
(for example `m_demo.c:825`, `ac_mailbox_move.c_inc:34` uses `player->a_btn_pressed`).

### 8.4 Title-demo controller override (not usable in normal play)

`mPlayer_Controller_Data_c` (`include/m_player.h:2067-2074`) and `mPlib_SetData1_controller_data_for_title_demo(btn_a,
btn_b, stick_x, stick_y)` (`include/m_player_lib.h:168`) drive the player only when `mEv_IsTitleDemo()` is true.

```c
typedef struct controller_data_s {
    MCON mcon;
    s8 trigger_btn_a;
    s8 btn_a;
    s8 trigger_btn_b;
    s8 btn_b;
    mActor_name_t equipped_item;
} mPlayer_Controller_Data_c;
```

---

## 9. Camera and stick-to-world mapping

### 9.1 The formula

```c
/* src/game/m_player_common.c_inc:2261 */
static s16 Player_actor_Get_ControllerAngle(GAME* game) {
    GAME_PLAY* play = (GAME_PLAY*)game;
    int angle = DEG2SHORT_ANGLE2(270.0f) + (s16)Player_actor_GetController_move_angle() + (s16)getCamera2AngleY(play);
    return angle;
}
/* src/game/m_camera2.c:572 */
extern s16 getCamera2AngleY(GAME_PLAY* play) { return play->camera.direction.y; }
```

`world_yaw = 0xC000 + stick_angle + camera_yaw` (mod 65536).

`camera.direction.y` is the yaw of the camera's look direction (center minus eye) in the same atan2(dx,dz) convention.
`Camera2_DirectionCalc` (`m_camera2.c:37`) computes `atans_table(eye-center z, x) + 0x8000`. The goal direction
table for every camera mode is `{ pitch -135°, yaw -180°, 0 }` (`Camera2_Get_GoalDistanceAndDirection`,
`m_camera2.c:456-534`), so **the default camera yaw is 0x8000 (the camera looks north)**. Check, with yaw 0x8000:
stick up (0x4000) gives 0xC000+0x4000+0x8000 = 0x8000 = north (screen up). Stick right (0) gives 0x4000 = east.
Stick down (0xC000) gives 0 = south.

### 9.2 When the yaw is not 0x8000

- **PC_ENHANCEMENTS C-stick camera** (`m_camera2.c:501-521`): in camera NORMAL mode, *in every scene* (not only
  indoors as on GC), `dir->y += add_directionY_array[camera->indoor_direction_addition_idx]`, where
  `add_directionY_array = { -2930 (-16.1°), 0, +2930 (+16.1° ) }` (`:444`). The index is changed by C-Left/C-Right in
  `Player_actor_Set_Indoor_Camera_Index` (`m_player_common.c_inc:8619`; index 0..2, default 1). C-Up/C-Down changes
  `indoor_distance_addition_idx` (zoom) and the pitch. Entering a wade resets both indices to 1
  (`m_camera2.c:996-1001`).
- The yaw interpolates smoothly when it changes (`Camera2_MoveDirectionAngleXYZ` / `_VParam`, morph_counter 80).
  Always read the current `play->camera.direction.y` each frame.
- Talk, door and demo camera modes can differ, but the player cannot move freely in those modes.
- `Camera2_Normal_Swing` (`:425`) adjusts only the pitch (`dir->x`), never the yaw.
- Camera struct and mode enum:

```c
/* include/m_camera2.h:12-28 */
enum { CAMERA2_PROCESS_STOP, CAMERA2_PROCESS_NORMAL, CAMERA2_PROCESS_WADE, CAMERA2_PROCESS_TALK, CAMERA2_PROCESS_DEMO,
       CAMERA2_PROCESS_ITEM, CAMERA2_PROCESS_LOCK, CAMERA2_PROCESS_DOOR, CAMERA2_PROCESS_SIMPLE, CAMERA2_PROCESS_CUST_TALK,
       CAMERA2_PROCESS_INTER, CAMERA2_PROCESS_STAFF_ROLL, CAMERA2_PROCESS_INTER2, CAMERA2_PROCESS_NUM };
/* include/m_camera2.h:298-327 */
typedef struct camera_s {
    CameraLookat lookat;
    CameraPerspective perspective;
    s_xyz direction;          /* camera orientation */
    s_xyz direction_velocity; /* camera orentation rate of change */
    xyz_t movement_velocity; /* camera world position velocity */
    f32 focus_distance;          /* distance to the camera focal point/subject */
    f32 focus_distance_velocity; /* rate of change of the camera focus */
    int indoor_distance_addition_idx;  /* index of indoor distance adjustment LUT value to apply */
    int indoor_direction_addition_idx; /* index of indoor direction adjustment LUT value to apply */
    int now_main_index;                /* current main index type */
    int last_main_index;               /* previous main index type */
    int requested_main_index;          /* requested main index type */
    int requested_main_index_priority; /* requested main index priority value */
    int requested_main_index_flag;     /* TRUE/FALSE requested main index has been set */
    CameraMainData main_data;       /* current main index data */
    CameraRequestData request_data; /* requested index data */
    xyz_t mic_pos; /* mic position */
    u32 flags;     /* camera flags */
    xyz_t offset_eye;
    xyz_t offset_center;
} Camera2;
```

Accessibility suggestion: either compensate for the camera yaw in the stick math (§11.2), or force
`play->camera.indoor_direction_addition_idx = 1` while assisted movement is on, so the camera stays aligned to the
compass. With yaw 0x8000, keyboard up is north. Some vanilla code ignores the camera (see §10.4), so keeping yaw at
0x8000 avoids small mismatches.

Two places use the raw stick **without** the camera:
`Player_actor_Get_DiffWorldAngleToControllerAngle` (`m_player_common.c_inc:2268`, used for turn-dash) uses
`0x4000 + move_angle`. With yaw 0x8000 that is identical to the full formula. The wade trigger also uses raw axes
(§10.4).

---

## 10. Movement mechanics

All of the following is in `src/game/m_player_main_walk.c_inc` (`Player_actor_Movement_Walk`, `:131-221`).
RUN and DASH reuse it (`m_player_main_run.c_inc:57`).

- Target heading `angle = Player_actor_Get_ControllerAngle(game)`. The facing eases toward it:
  `add_calc_short_angle2(&target, angle, CALC_EASE(mod), 2500, 50)`, so at most **2500 (~13.7°) per frame**.
  `mod` = 0.5 at full tilt and 0.01..0.5 by `move_pR`. Then `world.angle.y = shape_info.rotation.y = target`.
- Speed target `movePR * 4.875` (walk) or `movePR * 7.5` (dash button held), divided by the slope factor and
  multiplied by `cos(heading error)`. **If the heading error is ≥ 90°, the target speed is 0, so the player turns in
  place first.** Acceleration is +0.609 per frame and braking -0.32625 per frame (dt-scaled).
- Displacement: `Actor_position_move` (`src/game/m_actor.c:46`) moves by `0.5 * dt * position_speed` per frame.
  Full walk is 4.875, which gives **2.44 world units per 60 fps frame, about 16.4 frames (0.27 s) per tile**. Full
  dash is 7.5, which gives 3.75 units/frame (about 10.7 frames per tile).
- WAIT→WALK when `move_percentX || move_percentY` is non-zero (`m_player_main_wait.c_inc:97`). Careful: both axes
  must exceed 9.9 individually to count. WALK→RUN when the animation speed is high
  (`m_player_main_walk.c_inc:265`). RUN→DASH at speed ≥ 4.875 (`m_player_main_run.c_inc:105`). WALK→WAIT when speed
  is 0 and there is no stick (`:272`).
- DASH: with the bad-luck fortune (`destiny.type == 3`) the player can TUMBLE at random
  (`m_player_main_dash.c_inc:194-197`). A ≥ 18204 (~100°) reversal triggers TURN_DASH (`:184`).
- Collision correction (`Player_actor_Excute_Corect_forStand`) and BG checks run every state. Walls stop motion and
  slide.

### 10.4 Acre transitions ("wade") — `m_player_common.c_inc:3671-3723, 1586-1677`

- Vanilla: when standing within 18 units of an acre border, with the stick pushed toward it
  (`move_percentX > 0.65` for east, `< -0.65` west, `move_percentY > 0.65` north, `< -0.65` south — **raw stick axes,
  not camera-rotated**) and facing within 40° of that direction, a SCROLL demo starts and the state becomes WADE (15).
  The player auto-walks to `main_data.wade.end_pos` in the next acre while the camera scrolls. Auto-walk code must
  keep the stick within these constraints at borders, or the player will just stop at the edge.
- PC setting **`borderless_acres`** (`pc/src/pc_settings.c:143-150`) sets `g_mPlib_wade_disabled = 1`. Acre crossing
  is then seamless with no WADE demo: `Player_actor_Set_ScrollDemo_forWade` only swaps the active block when the
  position changes block, and `now_main_index` stays WALK. Recommend enabling this for blind players. Detect it with
  `mPlib_IsWadeDisabled()`.
- `mPlib_Get_unable_wade()` / `Common_Get(unable_wade)`: when set (during events), the border cannot be crossed.

### 10.5 Furniture interactions need stick pushes (indoors)

- **Sitting**: walk into the front of a chair. The stick must point within 15° of the chair normal with
  `gamePT->mcon.move_pR > 0.6` for more than 14 frames (`src/actor/ac_my_room_action.c_inc:766-821`). It reads
  `gamePT->mcon.move_angle` and the camera yaw directly. Leaving: push the stick.
- **Hold, push or pull furniture**: press A while touching furniture (HOLD 19), then the stick pushes (PUSH 20) or
  pulls (PULL 21) while A is held (`ac_my_room_move.c_inc:1015-1040`).
- Bed: walking into a bed requests LIE_BED (26) through `mPlib_request_main_lie_bed_type1`
  (`ac_my_room_action.c_inc:1108`).

These are further reasons to inject input at the pad level instead of manipulating state directly.

---

## 11. Injecting synthetic input (auto-walk, grid movement, facing)

### 11.1 Option A (recommended): filter in `PADRead` (PC-only file)

`pc/src/pc_pad.c:54-175`. At the end, before `return PAD_CHAN0_BIT;`, add:

```c
#ifdef PC_ACCESS
    pc_access_pad_filter(&status[0]);   /* may override stickX/stickY/button; GC bit format */
#endif
```

- GC format: `button` uses `PAD_BUTTON_A` (0x0100), `PAD_BUTTON_B` (0x0200), `PAD_TRIGGER_R` (0x0020, also dash),
  `PAD_BUTTON_START` (0x1000), D-pad bits 0x0001–0x0008, and so on. `stickX`/`stickY` are s8 (+Y = up).
  `substickX`/`substickY` are converted into C-buttons when |v| ≥ 29.
- `PADRead` is called **twice per frame**: once by `JW_JUTGamePad_read()` and once by `padmgr_UpdatePC()`
  (`src/padmgr.c:321-322`). The filter must be a pure function of state computed elsewhere (in the per-frame
  accessibility update), so both calls return the same values.
- A one-frame `on` trigger happens when a button bit appears on one frame and disappears on the next (padmgr XORs
  last and now). Hold the bit for net and pull actions.
- It runs before the pause suppression (`g_pc_paused`) and covers every scene: menus, title, player select.
- Typing mode (`g_pc_typing_mode && g_pc_editor_active`) suppresses keyboard mapping. Respect it.
- s8 quantization: with radius 80 the heading error is under 0.7°. That is fine because walking eases anyway.

### 11.2 Stick vector for a desired world heading

```c
#include <math.h>
/* world_yaw: s16 (0=S, 0x4000=E, 0x8000=N, 0xC000=W). mag: 0..127 (>=61 = full speed; ~25-35 = slow walk) */
static void acc_yaw_to_stick(s16 world_yaw, s16 cam_yaw, int mag, s8* sx, s8* sy) {
    s16 phi = (s16)(world_yaw + 0x4000 - cam_yaw);          /* inverse of 0xC000 + phi + cam */
    float r = (float)phi * (6.28318530718f / 65536.0f);
    int x = (int)lroundf(cosf(r) * mag), y = (int)lroundf(sinf(r) * mag);
    if (x > 127) x = 127; if (x < -128) x = -128; if (y > 127) y = 127; if (y < -128) y = -128;
    *sx = (s8)x; *sy = (s8)y;
}
/* cam_yaw = getCamera2AngleY((GAME_PLAY*)gamePT)  (normally (s16)0x8000) */
```

Keep both components above 9.9 or exactly 0, so the per-axis dead zone does not swallow a small component.
`move_pX`/`move_pY` are zeroed per axis below 9.9. This matters for the WAIT→WALK test (§10) and for the wade test
(each axis must exceed 0.65*61 ≈ 39.7 toward the border).

### 11.3 Option B: hook after `mCon_main` in `play_main` (float precision, play scene only)

`src/game/m_play.c:867`:

```c
    mCon_main(game);
#ifdef TARGET_PC
    pc_access_post_controller(game);   /* may: game->pads[0].now.button |= BUTTON_A; game->pads[0].on.button |= BUTTON_A;
                                          mCon_calc(&game->mcon, fx, fy);  (fx,fy floats)  or set mcon fields directly */
#endif
```

This writes the N64 bits (`BUTTON_A` 0x8000, …) into `game->pads[0].now/on`. It affects only the play scene (submenus
and messages run inside play too). The player reads `gamePT->mcon` in Game_play_move after this hook. Code that reads
JUTGamePad directly (C-stick radio exercise) does not see the injection.

### 11.4 Snapping facing and position: `Set_force_position_angle_proc`

```c
/* include/m_player.h:30-37 */
#define mPlayer_FORCE_POSITION_ANGLE_NONE 0
#define mPlayer_FORCE_POSITION_ANGLE_POSX (1 << 1)
#define mPlayer_FORCE_POSITION_ANGLE_POSY (1 << 2)
#define mPlayer_FORCE_POSITION_ANGLE_POSZ (1 << 3)
#define mPlayer_FORCE_POSITION_ANGLE_ROTX (1 << 4)
#define mPlayer_FORCE_POSITION_ANGLE_ROTY (1 << 5)
#define mPlayer_FORCE_POSITION_ANGLE_ROTZ (1 << 6)
```

Implementation: `m_player_common.c_inc:2591-2674`. The setter stores values and ORs the flags into
`force_position_angle_flag`. **`Player_actor_Reinput_force_position_angle`** (`:2670`) is called by nearly every main
proc right after movement (all states except demo_get_golden_item2, the demo boat states and wash_car). It copies the
forced pos/angle into `world.position`, `world.angle` and `shape_info.rotation` and then clears the flags. Vanilla
uses it to turn the player toward a sign (`src/actor/ac_sign.c:513`) or a museum exhibit
(`ac_museum_fossil.c:89`).

```c
/* face exactly north, instantly (call while now_main_index is WAIT/WALK/RUN/DASH) */
PLAYER_ACTOR* p = acc_player();
s_xyz a = p->actor_class.shape_info.rotation; a.y = (s16)0x8000;
p->Set_force_position_angle_proc(gamePT, NULL, &a, mPlayer_FORCE_POSITION_ANGLE_ROTY);

/* snap to the centre of the current tile (grid movement end) */
xyz_t c; mFI_UtNum2CenterWpos(&c, ux, uz);
p->Set_force_position_angle_proc(gamePT, &c, NULL, mPlayer_FORCE_POSITION_ANGLE_POSX | mPlayer_FORCE_POSITION_ANGLE_POSZ);
```

If the force is set after the player's update for this frame, it is consumed next frame. Check that
`force_position_angle_flag` is 0 a frame later; otherwise clear it yourself so it cannot fire in a later state.
Teleporting into another tile skips collision, so only snap within the tile you are already in. To move to a
neighbouring tile, walk there with the stick.

### 11.5 Option C (not recommended for general use): engine auto-walk `DEMO_WALK`

`mPlib_request_main_demo_walk_type1(GAME*, f32 goal_x, f32 goal_z, f32 speed, int wait_flag)`
(`m_player_lib.c:2339`, priority 19) walks in a straight line to (x,z) through mDemo order values
(`mPlib_Set_goal_player_demo_walk`, `:2634`). It is a cutscene state: there is no obstacle avoidance, items and
pitfalls are ignored, and talk/A logic is disabled. Use it only for scripted short moves, if at all.

### 11.6 Auto-walk / grid-step algorithm sketch (stick-based, physically correct)

```
per frame (accessibility update, after game_main):
  p = acc_player(); if !p or not free-movement state -> clear injection; return
  target = centre of goal tile (or next waypoint from your own A* over walkable tiles)
  d = target - p->world.position (xz); dist = |d|
  if dist < 1.5: inject stick 0; optional ROTY/POS snap; announce "arrived"; done
  yaw = atans_table(d.z, d.x)
  mag = dist > 20 ? 80 : clamp(dist*3, 25, 80)          // slow down near the end
  acc_yaw_to_stick(yaw, getCamera2AngleY(play), mag, &sx, &sy)  -> stored for pc_access_pad_filter
  stuck detection: if |pos - last_pos| < 0.05 for 20 frames while injecting -> blocked (wall/NPC): stop + cue
  cancel if the user touches the stick/any button, or now_main_index changes to a non-movement state
  pause during WADE (15): the game drives the player; resume once back in WAIT/WALK
```

Stardew Access's `GridMovement.cs` (`C:/Users/<user>/stardew-access/stardew-access/Features/GridMovement.cs`)
teleports one tile per step after a pathfinding check. In AC, collision is continuous, so stick-walking plus a final
in-tile snap is safer. The "face first, then step" behaviour (`HandlePlayerDirection`) maps to the ROTY force.

---

## 12. How the "facing" target is chosen for each action

Different actions use different selection rules. All of them use `shape_info.rotation.y`.

| Action | Function (file:line) | Rule |
|---|---|---|
| Generic forward tile (doors, NPC shop checks) | `Player_actor_check_forward` (`m_player_other_func.c_inc:205-237`) | `pos = world.position + 20 * (sins(rot), coss(rot))/32767` (the constant `0.00061037019 * sins()` equals 20 units); `item_in_front = *mFI_GetUnitFG(pos)`, `forward_ut_pos = pos` (y = ground height). From a tile centre this lands exactly on the tile edge, so it is asymmetric (facing north or west returns your own tile). Use with care. |
| Door warp tiles | `Player_actor_check_nextgoto` (`:173`) | If `item_in_front` is `NAME_TYPE_WARP` (`(item>>12)==4`; `DOOR_START 0x4000`…`EXIT_DOOR 0x4080`, `EXIT_DOOR1 0x4081`), walking into it starts an EXITSCENE demo automatically. No button is needed. |
| Pickup (B) | `Player_actor_Search_putin_item` (`m_player_common.c_inc:7292`) via `Player_actor_CheckItem_fromPosition` (`:7249`) | Probe points 35 units ahead (signboards only), then 20, then 10 units ahead. The unit FG there must be ITEM1 (or furniture in the FG field), grass (pull weeds) or a signboard, must not be "deposited" (buried, `mFI_Wpos2DepositGet`), and the item's drawn position must be within 15 units (xz) and 15 (y). Indoors, the my_room clip is checked first (`:7509`). |
| Item-at-feet window | `Player_actor_Get_itemNo_forWindow` (`:7328`) → public `mPlib_Get_itemNo_forWindow()` (`m_player_lib.c:3623`) | Same search as pickup, only in WAIT, grass excluded. The engine uses it for the "watch my step" item-name popup (`src/game/m_watch_my_step.c:87`). **Narrate when it changes.** |
| Shovel (A) | `mPlib_Check_scoop_after(GAME*, xyz_t* pos, mActor_name_t* item, ACTOR** reflect, int gold)` (**public**, `m_player_lib.c:2931-3326`) | Of the 8 units around the player's unit, pick the one whose centre bearing is closest to the facing. A diagonal is used only if it is closer than 63.2 units and both orthogonal neighbours are not walls; otherwise the best orthogonal is used. Returns the next index: `mPlayer_INDEX_DIG_SCOOP`, `FILL_SCOOP`, `REFLECT_SCOOP` (tree, stump, rock, reserve, NPC-adjacent, snowman/ball, height ≥ 63), `AIR_SCOOP` (outside the field, cliff below, NPC within 39 units), `GET_SCOOP` (buried item), or -1 (not an FG field). `*pos` = target tile centre, `*item` = FG/dig item. Uses `mFI_GetDigStatus` (`m_field_info.c:2366`): `mFI_DIGSTATUS_MISS 0, CANCEL 1, FILLIN 2, DIG 3, PUT_ITEM 4, GET_ITEM 5`. **Side effect:** a DIG result updates a static `old_pos`, and with `gold=TRUE` it also uses the RNG. For previews pass `gold=FALSE`. |
| Axe (A) | `Player_actor_Check_axe_after` (`m_player_common.c_inc:3173-3444`, static) | First, if the axe collision triangle hit an object last frame (a 35-unit fan of ±8° ahead at y+31; `item_axe_tris`), the result is REFLECT on that actor. Otherwise it looks at the 4 or 8 neighbouring units for collidable trees and rocks within 60 units (1.5 tiles), \|dy\| < 20, bearing ≤ 75°, preferring orthogonal ones. Tree → `mPlayer_AXE_HIT_TREE`; rock → REFLECT. Otherwise, a ≥31-unit-high ledge → REFLECT. Otherwise NONE (AIR_AXE). |
| Shake tree (A, no tool) | `Player_actor_Get_shake_tree_position_and_itemNo` (`:6158-6245`, static) | Of the 8 units around the player's unit centre, choose collidable trees with \|dy\| ≤ 10 and distance from the player < 40 units, with the smallest bearing difference < 45°. Returns the tree FG item and centre. |
| Fishing cast (A with rod) | `Player_actor_request_proc_index_fromReady_rod` (`m_player_main_ready_rod.c_inc:44-120`) | Cast point = 100 units ahead (2.5 tiles). All 5 samples (centre, ±10, ±10) must be water attribute, with no moving BG, and the water surface less than 60 above the player. Otherwise AIR_ROD. |
| Net | swing collision `item_net_tris` (`Player_actor_SetPosition_OBJtoLine_forItem`, `:2071`) | Insects register catch requests; hit or miss is resolved in SWING_NET. |
| Talk (A) | `weight_of_talk_position` (`src/game/m_demo.c:730-758`) | Each NPC requests a TALK demo every frame. It is eligible if `actor->player_distance_xz <= actor->talk_distance` (default 55, `m_actor.c:168`), \|dy\| ≤ 33, and the player's facing is within 12530 (~68.8°) of the direction to the NPC. On A, the request with the best weight wins (`m_demo.c:825`). |
| Sign, mailbox and similar | Each actor checks `item_in_front` or `a_btn_pressed`, and the angle (`Actor_player_look_direction_check`, `m_actor.c:72`). | |

Previews from the accessibility layer:
- Public now: `mPlib_Check_scoop_after` (shovel preview, use gold=FALSE), `mPlib_Get_itemNo_forWindow` (pickup
  preview in WAIT), `mPlib_Get_space_putin_item` (free slot or -1), `p->item_in_front` and `p->forward_ut_pos`.
- Static (axe and shake tree): either reimplement them (short, pure, shown above), or add tiny TARGET_PC exported
  wrappers at the end of `src/game/m_player.c`, which `#include`s `m_player_common.c_inc`. For example:
  `int pc_access_preview_axe(xyz_t* pos, mActor_name_t* item) { ACTOR* r; return Player_actor_Check_axe_after(GET_PLAYER_ACTOR_NOW_ACTOR(), pos, item, &r); }`
  and `mActor_name_t pc_access_preview_shake(xyz_t* pos) { return Player_actor_Get_shake_tree_position_and_itemNo(GET_PLAYER_ACTOR_NOW_ACTOR(), pos); }`.
  Both are read-only. `Check_axe_after` reads the collision result from the previous frame.

---

## 13. Action results to narrate: detection and hook points

General recipe: poll each frame. On `now_main_index != last_index`, handle the entry of the new state using
`main_data`. Some results need a later frame or a field check. Message windows are separate (another subsystem);
the message ids below help correlate them.

### 13.1 Picked up X / pockets full

- PICKUP (30) entry: `main_data.pickup.item` (`mPlayer_main_pickup_c`). The setup
  (`m_player_main_pickup.c_inc:20-94`) has already put the item into the pockets, or into the wallet: the
  PC_ENHANCEMENTS bells go straight to the wallet with SE_REGISTER (`:55-68`). `exchange_flag == TRUE` means the
  pockets were full outdoors. PICKUP_EXCHANGE (33) follows with message 0x17B2 (FG) or 0x17B3
  (`m_player_main_pickup_exchange.c_inc:80-99`), asking to swap.
- Signboard: `main_data.pickup.signboard_flag`.
- PICKUP_JUMP (31; from furniture or a table indoors): `main_data.pickup_jump.item`. PICKUP_FURNITURE (32):
  `main_data.pickup_furniture.item` (already converted to an ITEM1 id).
- REMOVE_GRASS (98): pulled a weed (`main_data.remove_grass.grass_pos`).
- Refused (pockets full, indoors, or knife and fork): REFUSE_PICKUP (3) with message 0x17AD (field_type 0) /
  0x17AE, or 0x3B59 for the knife and fork (`m_player_main_refuse_pickup.c_inc:10-27`).
- Proactive "pockets full": `mPlib_Get_space_putin_item() < 0`.

### 13.2 Dug up X / dug a hole / filled / buried / hit something

- DIG_SCOOP (58): `main_data.dig_scoop.target_pos`, `.item` (FG at the target; a tree stump uses a longer animation
  `mPlayer_ANIM_DIG_KABU1`). The hole appears at animation frame 20 (+20 for a stump)
  (`Player_actor_Put_Hole_Dig_scoop`, `m_player_main_dig_scoop.c_inc:105-139`). If `item` is neither `EMPTY_NO` nor
  `SHINE_SPOT`, the item flies out (`fly_entry_proc`).
- GET_SCOOP (62), dug up a buried item: `main_data.get_scoop.item`. `success_flag` TRUE means it went into the
  pockets (`m_player_main_get_scoop.c_inc:16-57`). After `timer ≥ 86` frames a REPORT message 0x17AF starts with the
  item name ("I dug up …!", `Player_actor_Get_scoop_demo_ct`, `:159`). If the pockets are full, message 0x17B3 with a
  choice follows (`:205-218`), and the item is dropped on the ground in `settle` if not swapped (`:59-72`).
  PUTAWAY_SCOOP (63) follows on success.
- FILL_SCOOP (59): filled a hole (`main_data.fill_scoop.target_pos`).
- PUTIN_SCOOP (64): buried an item (`main_data.putin_scoop.item`), started from the submenu.
- REFLECT_SCOOP (60): the shovel bounced. `main_data.reflect_scoop.item` = FG hit (rock, tree, stump, money rock).
  `reflect_actor_p` = snowman, ball, etc. Money rock: `Player_actor_Search_STONE_TC`
  (`m_player_main_reflect_scoop.c_inc:98`) spawns a coin.
- AIR_SCOOP (61): nothing diggable (e.g. too close to an NPC, a cliff, outside the field).

### 13.3 Axe: chopped, tree fell, hit rock, axe broke

- SWING_AXE (37): hit a tree. `main_data.swing_axe.axe_common.target_pos`, `.item` (tree FG), `tree_ut_x/z`. At
  animation frame 15 (`Player_actor_CutTree_Swing_axe`, `m_player_main_swing_axe.c_inc:134`) the tree may be cut:
  `tree_cutcount_check_proc` ≤ 0 converts it to a stump with `mFI_SetFG_common(stump, target_pos)`. Detect it by
  polling `*mFI_GetUnitFG(target_pos)` becoming `IS_ITEM_TREE_STUMP`. Each hit also shakes fruit or bells loose
  (`item_tree_fruit_drop_proc`, `:107-131`). A bee tree sets `bee_counter`; then SHOCK (99) and the bees appear.
- AIR_AXE (38): missed (nothing in front).
- REFLECT_AXE (39): `main_data.reflect_axe.axe_common.item` = rock FG (`IS_ITEM_ROCK`). A money rock gives a coin
  (`m_player_main_reflect_axe.c_inc:118`). `reflect_actor_p` = the actor hit (NPC, house, …). `item == EMPTY_NO` with
  a NULL actor means a ledge or wall.
- BROKEN_AXE (40): the axe broke. `main_data.broken_axe.break_type` (`mPlayer_AXE_BREAK_FROM_*`). `equipment`
  becomes `EMPTY_NO`. The wear sounds play at `ITM_AXE_USE_2` and `ITM_AXE_USE_5` (`:189-218`).

### 13.4 Tree shaken: item fell, bees

- SHAKE_TREE (89): `main_data.shake_tree.item` (tree FG), `.target_pos`, `.tree_ut_x/z`. At animation frame 10
  (`Player_actor_SetEffect_Shake_tree`, `m_player_main_shake_tree.c_inc:52-83`):
  `item_tree_fruit_drop_proc(item, ut_x, ut_z, &drop_pos)` (`:72`) for non-bee trees, or `bee_spawn_timer = 5` for a
  bee tree. That is skipped if the tree was shaken recently (the `shake_tree_timer` table, 84 frames).
- What drops is fixed by the tree FG id (`drop_fruit`, `src/bg_item/bg_item_common.c_inc:1015-1077`):
  TREE_APPLE/ORANGE/PEACH/PEAR/CHERRY_FRUIT → 3 fruit (the tree becomes *_NOFRUIT_0); TREE_1000/10000/30000/100BELLS →
  3 money bags; TREE_FTR / CEDAR_TREE_FTR / GOLD_TREE_FTR → 1 random furniture; TREE_BEES / CEDAR / GOLD → honeycomb
  plus a bee actor; TREE_PRESENT → present; TREE_BELLS → 100 bells (1000 with money luck); TREE_PALM_FRUIT → 2
  coconuts; GOLD_TREE_SHOVEL → golden shovel. After the drop the tree FG changes to the "dst" item.
- **Polling**: remember `main_data.shake_tree.item` on entry. A few frames later, compare
  `*mFI_GetUnitFG(target_pos)`. If it changed, the drop table tells you what fell (furniture is random; poll the
  neighbouring FG tiles about 1 s later). Plain TREE, CEDAR or GOLD trees drop nothing (they only notify insects).
- **Hook alternative** (exact): in `fruit_set` (`bg_item_common.c_inc:814`) or right after the call at
  `m_player_main_shake_tree.c_inc:72`, add `#ifdef TARGET_PC pc_access_on_tree_drop(item, &drop_pos); #endif`.
  Careful: `drop_pos` is uninitialised for trees with nothing to drop. In the bee case it is set to (-1,-1,-1) when
  nothing spawned.
- Bees: `main_data.shake_tree.bee_flag` becomes TRUE when they spawn. At frame ≥ 30 the state goes to SHOCK (99),
  then the bees chase (`Common_Get(player_bee_chase_flag)`). If stung, STUNG_BEE (96), then
  `Common_Get(player_bee_swell_flag)=TRUE` (`m_player_main_stung_bee.c_inc:79`), then NOTICE_BEE (97) with message
  0x17B4 (`m_player_main_notice_bee.c_inc:72`). Catching bees with the net goes through the normal net flow.
- Brushing past a tree (a small shake) is tracked in `shake_tree_little[]` (`Player_actor_check_little_shake_tree`,
  `:6367`).

### 13.5 Caught fish / bug ("I caught a …!")

These are **regular message windows**: REPORT demos with normal `mMsg` text, green window colour 185/245/80 and a
fanfare.

- Fish: CAST_ROD (50) → RELAX_ROD (52, waiting; `fishing_rod_actor_p->status`: `aUKI_STATUS_FLOAT 4`, `VIB 5` = bite,
  `COMEBACK 6`, `CATCH 7`; `include/ac_uki.h`). In RELAX, pressing A sets `uki->command = 6` (reel in). On status 5
  the state goes to VIB_ROD (54). VIB → FLY_ROD (55) when `uki->status == 6`, and FLY → NOTICE_ROD (56) on 7. An
  empty or failed reel goes COLLECT_ROD (53) → wait. Caught fish id:
  `((UKI_ACTOR*)p->fishing_rod_actor_p)->get_fish_type_proc(&uki->actor_class)` (ITM_FISH*). `uki->gyo_type` is the
  fish type index. NOTICE_ROD setup (`m_player_main_notice_rod.c_inc:15-49`) puts the fish in the pockets
  (`main_data.notice_rod.not_full_pocket`) and sets `already_collected`. After 42 frames it starts message
  `Player_actor_Get_sakana_msg_num(type)` (`:140`: `type < 0x20 ? 0x1327+type : 0x2FA9+type`), or 0x1349 + 0x134A
  if already collected. Pockets full gives 0x1348 with a choice (release goes to RELEASE_CREATURE 83). Then
  PUTAWAY_ROD (57).
- Bug: SWING_NET (44) → PULL_NET (45, caught) or STOP_NET (46, missed or hit something;
  `m_player_main_swing_net.c_inc:323-340`). In PULL_NET after 50 frames the message is
  `Player_actor_Get_mushi_msg_num(idx)` (`m_player_main_pull_net.c_inc:94`: `idx < 0x20 ? 0xA2C+idx : 0x2FA1+idx`), or
  0xA4E if already collected. Insect item: `((aINS_INSECT_ACTOR*)p->item_net_catch_label)->item` when
  `item_net_catch_type == 0`; otherwise a bee is `ITM_INSECT08` (spirit / other cases at
  `m_player_main_notice_net.c_inc:38-44`). NOTICE_NET (47) puts it in the pockets (`not_full_pocket`). Full gives
  0xA4D with a choice. Then PUTAWAY_NET (48).
- Fishing audio cue suggestion: beep on the RELAX→VIB transition (bite), because the player must press A at that
  moment, and also on `uki->status` changes.

### 13.6 Fell in a pitfall

`Player_actor_check_pitfall` (`m_player_common.c_inc:6563-6731`): in walking states, if the player is within 19 units
of a unit centre whose FG is `ITEM_IS_BURIED_PITFALL_HOLE`, the game requests READY_PITFALL (92), sets
`p->pitfall_flag` and `p->pitfall_pos`. Sequence: READY → FALL_PITFALL (93) → STRUGGLE_PITFALL (94) → CLIMBUP_PITFALL
(95). In STRUGGLE the player escapes when `main_data.struggle_pitfall.button_presses ≥ 20.0`
(`m_player_main_struggle_pitfall.c_inc:34-87`). Each A press adds 1.0, stick changes add `|ΔpR|*0.5`, and stick
rotation adds `|Δangle|*0.00002`. Narrate "Fell in a pitfall! Mash A or wiggle the stick" and progress =
`button_presses/20`.

### 13.7 Doors and scene transitions

- Outdoor buildings: the building actor calls `mPlib_request_main_door_type1(game, &pos, angle, type, actor)`
  (e.g. `ac_shop_move.c_inc:253`, `ac_museum.c:242`, `m_demo.c:537`). The state becomes DOOR (16) and
  `main_data.door.label` = the building `ACTOR*` (its `id` is the profile, e.g. `mAc_PROFILE_SHOP`). Setup:
  `m_player_main_door.c_inc:20-35`. The scene then changes (another subsystem: `play->fb_wipe_mode`,
  `Save_Get(scene_no)`, `Common_Get(door_data)`).
- Indoor exits and warp tiles: walking into an `item_in_front` warp (`NAME_TYPE_WARP`) calls
  `Player_actor_check_nextgoto` (`m_player_other_func.c_inc:173-203`) → `mDemo_Request(mDemo_TYPE_EXITSCENE, …)` →
  `goto_next_scene(play, item_in_front - DOOR_START, TRUE)` / `goto_other_scene(...)` (`:124-154`).
- Arrival: after a scene load the player starts in DMA (0) → INTRO (1) or OUTDOOR (17, walking out of a door;
  `main_data.outdoor.is_demo`). See `m_player_main_dma.c_inc:38-42`. `Common_Get(player_actor_exists)` goes FALSE then
  TRUE. Announce the new location when the state reaches WAIT after a scene change.
- KNOCK_DOOR (100): knocking on a house door before entering.
- WADE (15): acre scroll (§10.4); `main_data.wade.dir` (`mFI_MOVEDIR_RIGHT 1, LEFT 2, UP 3 (north), DOWN 4 (south)`).

### 13.8 Talking start / end

- Start: `now_main_index` becomes TALK (65) (`m_player_main_talk.c_inc:18-34`). `main_data.talk.talk_actor_p` is the
  NPC `ACTOR*` (use its `npc_id` for the name). It is requested by the NPC through `mPlib_request_main_talk_type1`
  (`m_player_lib.c:2172`, priority 19).
- During the talk, RECIEVE_* (66–69, getting an item; `main_data.recieve*.item`), GIVE / GIVE_WAIT (70–71) and
  CHANGE_CLOTH (101) can happen.
- End: `mPlib_request_main_talk_end_type1` (`:2158`) → RETURN_DEMO (4) → WAIT (7). Or DEMO_WAIT (74) if the event
  continues.
- `Player_actor_Check_is_demo_mode` is TRUE for all of these (§5.2).

### 13.9 Sitting, lying, furniture

SITDOWN (34) → SITDOWN_WAIT (35) (`main_data.sitdown(.wait).ftrID` = furniture index passed by `ac_my_room_action`;
`ftr_actor->name`) → STANDUP (36). Bed: LIE_BED (26) → WAIT_BED (27) → ROLL_BED (28) → STANDUP_BED (29). Furniture:
HOLD (19, `main_data.hold.ftr_no`), PUSH (20), PULL (21), ROTATE_FURNITURE (22), OPEN / WAIT_OPEN / CLOSE_FURNITURE
(23–25; wardrobes and dressers).

### 13.10 Other notable events

TUMBLE (11) / TUMBLE_GETUP (12): tripped while dashing (bad luck). FALL (14): walked off a ledge
(`!on_ground`). SHOCK (99): startled. STUNG_MOSQUITO (107) / NOTICE_MOSQUITO (108). MAIL_JUMP / MAIL_LAND (90/91):
mailbox. RELEASE_CREATURE (83): let a fish or bug go. DEMO_GET_GOLDEN_ITEM (118/119). COMPLETE_PAYMENT (105):
mortgage paid. TIRED (85). PRAY / THROW_MONEY (88/87): shrine at New Year. RADIO_EXERCISE (111).

### 13.11 Minimal decomp hook points, only if polling is not enough

1. `src/game/m_player.c:1595` `Player_actor_move` — after the main proc: a per-player-update callback (optional).
2. `src/game/m_player_main_shake_tree.c_inc:72` (and the `swing_axe` equivalent at `:116`): what dropped and where.
3. `src/bg_item/bg_item_common.c_inc:814` `fruit_set`: covers every fruit or bag drop (item, count).
4. `src/game/m_play.c:867`: input override after `mCon_main` (if Option B is chosen).
5. Exported preview wrappers at the end of `src/game/m_player.c` (axe and shake-tree target, §12).

Everything else (state, items, targets, messages) can be polled.

---

## 14. Player identity: number, name, gender, clothes, money

```c
/* include/m_common_data.h (common_data_t) */
    /* 0x026003 */ u8 player_no;              /* 0..3 resident, 4 = foreigner (mPr_FOREIGNER) */
    /* 0x02613C */ Private_c* now_private;    /* active player's save record */
    /* 0x0285BE */ s8 player_actor_exists;
    /* 0x0285C1 */ s8 axe_damage;
    /* 0x028838 */ s8 player_bee_swell_flag;
    /* 0x028839 */ s8 player_bee_chase_flag;
#define Common_Get(name) (common_data.name)          /* :341 */
#define Save_Get(name) (Common_Get(save.save.name))  /* :345 */
#define Now_Private (Common_Get(now_private))        /* :355 */
/* Save_t: Private_c private_data[PLAYER_NUM] at save offset 0x20 (:90) */
```

```c
/* include/m_private.h:39-63 */
enum { mPr_PLAYER_0, mPr_PLAYER_1, mPr_PLAYER_2, mPr_PLAYER_3, mPr_FOREIGNER, mPr_PLAYER_NUM };
enum { mPr_ITEM_COND_NORMAL, mPr_ITEM_COND_PRESENT, mPr_ITEM_COND_QUEST, mPr_ITEM_COND_NUM };
enum { mPr_SEX_MALE, mPr_SEX_FEMALE, mPr_SEX_OTHER, mPr_SEX_NUM = mPr_SEX_OTHER };
#define mPr_POCKETS_SLOT_COUNT 15
/* include/m_private.h:114-123 */
enum { mPr_DESTINY_NORMAL, mPr_DESTINY_POPULAR, mPr_DESTINY_UNPOPULAR, mPr_DESTINY_BAD_LUCK,
       mPr_DESTINY_MONEY_LUCK, mPr_DESTINY_GOODS_LUCK, mPr_DESTINY_NUM };

/* include/m_private.h:190-264 (key fields) */
struct private_s {
    /* 0x0000 */ PersonalID_c player_ID;      /* player's id info */
    /* 0x0014 */ s8 gender;                   /* gender/sex of player */
    /* 0x0015 */ s8 face;                     /* face type of player */
    ...
    /* 0x0068 */ struct {
        /* 0x0068 */ mActor_name_t pockets[mPr_POCKETS_SLOT_COUNT]; /* items in inventory */
        /* 0x0086 */ u8 lotto_ticket_expiry_month;
        /* 0x0087 */ u8 lotto_ticket_mail_storage;
        /* 0x0088 */ u32 item_conditions; /* bitfield (15 values), 2 bits per pocket slot */
        /* 0x008C */ u32 wallet;
        /* 0x0090 */ u32 loan;
    } inventory;
    ...
    /* 0x04A4 */ mActor_name_t equipment; /* equipped item */
    ...
    /* 0x1084 */ mActor_name_t backgound_texture;       /* inventory background shirt item id */
    /* 0x1086 */ u8 exists;                             /* 0/1 if player exists or not */
    /* 0x1088 */ mPr_cloth_c cloth;
    /* 0x109A */ mPr_destiny_c destiny;   /* player fortune, seemingly called destiny */
    /* 0x10A4 */ mPr_birthday_c birthday; /* player birthday */
    /* 0x122C */ u32 bank_account;
    /* 0x23C4 */ mPr_sunburn_c sunburn;              /* sunburn state */
    /* 0x23DA */ u8 golden_items_collected;
    ...
};
/* include/m_private_h.h */
typedef struct private_cloth_s { u16 idx; mActor_name_t item; } mPr_cloth_c;   /* item = ITM_CLOTH… shirt id */
/* include/m_personal_id.h:17-25 */
#define PLAYER_NAME_LEN 8
typedef struct personal_id_s {
  /* 0x00 */ u8 player_name[PLAYER_NAME_LEN];   /* game charset, space (CHAR_SPACE 32) padded */
  /* 0x08 */ u8 land_name[LAND_NAME_SIZE];
  /* 0x10 */ u16 player_id;
  /* 0x12 */ u16 land_id;
} PersonalID_c;
#define mPr_GET_ITEM_COND(all_cond, slot_no) (((all_cond) >> (((u32)(slot_no)) << 1)) & mPr_ITEM_COND_NUM)
```

- Name: `Now_Private->player_ID.player_name` (8 bytes, the game's own 8-bit charset, trailing spaces). Converting it
  to UTF-8 needs the font charset table (message/font subsystem). `mPr_GetPlayerName(u8* buf, int player_no)`
  (`src/game/m_private.c:60`).
- Town: `Now_Private->player_ID.land_name`.
- Gender: `Now_Private->gender` (0 male, 1 female).
- Shirt: `Now_Private->cloth.item` (name via `mIN_copy_name_str`).
- Wallet: `Now_Private->inventory.wallet`. Pockets: `.pockets[15]` with conditions (present or quest). Mail:
  `Now_Private->mail[10]`.
- Fortune: `Now_Private->destiny.type`. Sunburn: `Now_Private->sunburn.rank` (0..8).
- Item names: `mIN_copy_name_str(u8 str[16], item)` plus `mIN_get_item_article(item)`.

---

## 15. Suggested per-frame polling loop (pseudo-C)

```c
typedef struct { int idx; mActor_name_t equip; mActor_name_t win_item; int pockets_full;
                 int scene; s16 tree_item; xyz_t tree_pos; int tree_wait; } AccPlayerState;
static AccPlayerState S = { -1 };

void pc_access_player_update(void) {           /* call once per frame after game_main() */
    PLAYER_ACTOR* p = acc_player();
    if (!p) { S.idx = -1; return; }
    GAME_PLAY* play = (GAME_PLAY*)gamePT;
    if (play->submenu.process_status != mSM_PROCESS_WAIT) return;   /* actors frozen */

    int idx = p->now_main_index;
    if (idx != S.idx) {
        int prev = S.idx; S.idx = idx;
        switch (idx) {
        case mPlayer_INDEX_PICKUP:        say_item("Picked up", p->main_data.pickup.item);
                                          if (p->main_data.pickup.exchange_flag) say("Pockets full"); break;
        case mPlayer_INDEX_PICKUP_JUMP:   say_item("Picked up", p->main_data.pickup_jump.item); break;
        case mPlayer_INDEX_REFUSE_PICKUP: say("Pockets full"); break;
        case mPlayer_INDEX_GET_SCOOP:     say_item("Dug up", p->main_data.get_scoop.item); break;
        case mPlayer_INDEX_DIG_SCOOP:     say("Digging"); break;
        case mPlayer_INDEX_FILL_SCOOP:    say("Filled hole"); break;
        case mPlayer_INDEX_AIR_SCOOP:     cue(FAIL); break;
        case mPlayer_INDEX_REFLECT_SCOOP: say_fg("Shovel hit", p->main_data.reflect_scoop.item); break;
        case mPlayer_INDEX_SWING_AXE:     S.tree_pos = p->main_data.swing_axe.axe_common.target_pos; break;
        case mPlayer_INDEX_REFLECT_AXE:   say_fg("Axe hit", p->main_data.reflect_axe.axe_common.item); break;
        case mPlayer_INDEX_BROKEN_AXE:    say("Your axe broke"); break;
        case mPlayer_INDEX_SHAKE_TREE:    S.tree_item = p->main_data.shake_tree.item;
                                          S.tree_pos = p->main_data.shake_tree.target_pos; S.tree_wait = 20; break;
        case mPlayer_INDEX_VIB_ROD:       cue(BITE); say("Bite! Press A"); break;
        case mPlayer_INDEX_COLLECT_ROD:   if (prev == mPlayer_INDEX_RELAX_ROD) say("Reeled in"); break;
        case mPlayer_INDEX_AIR_ROD:       say("No water there"); break;
        case mPlayer_INDEX_STOP_NET:      cue(FAIL); break;
        case mPlayer_INDEX_READY_PITFALL: say("Fell in a pitfall! Press A repeatedly"); break;
        case mPlayer_INDEX_STUNG_BEE:     say("Stung by bees"); break;
        case mPlayer_INDEX_SHOCK:         if (prev == mPlayer_INDEX_SHAKE_TREE) say("Bees!"); break;
        case mPlayer_INDEX_TUMBLE:        say("Tripped"); break;
        case mPlayer_INDEX_TALK:          /* announce p->main_data.talk.talk_actor_p->npc_id name */ break;
        case mPlayer_INDEX_SITDOWN:       say("Sitting"); break;
        case mPlayer_INDEX_LIE_BED:       say("In bed"); break;
        case mPlayer_INDEX_DOOR:          /* building from ((ACTOR*)p->main_data.door.label)->id */ break;
        }
    }
    /* tree drop polling */
    if (S.tree_wait > 0 && --S.tree_wait == 0) {
        mActor_name_t* fg = mFI_GetUnitFG(S.tree_pos);
        if (fg && *fg != S.tree_item) say_drop_for_tree(S.tree_item);   /* use drop_fruit table */
    }
    /* struggle progress */
    if (idx == mPlayer_INDEX_STRUGGLE_PITFALL) progress_cue(p->main_data.struggle_pitfall.button_presses / 20.0f);
    /* equipment change */
    if (Now_Private->equipment != S.equip) { S.equip = Now_Private->equipment; say_item("Holding", S.equip); }
    /* item at feet (WAIT only) */
    mActor_name_t w = mPlib_Get_itemNo_forWindow();
    if (w != S.win_item) { S.win_item = w; if (w != EMPTY_NO) say_item("In front:", w); }
    /* wall bump */
    if ((idx == mPlayer_INDEX_WALK || idx == mPlayer_INDEX_RUN || idx == mPlayer_INDEX_DASH) &&
        (p->actor_class.bg_collision_check.result.hit_wall & mCoBG_HIT_WALL) && p->actor_class.speed < 0.5f)
        cue_rate_limited(WALL);
}
```

---

## 16. Caveats and open questions

- **Exact-centre asymmetry** of `item_in_front` (§12): `forward_ut_pos` lies exactly on the tile border when the
  player stands at a tile centre. Use your own "tile ahead" computation (centre + 40 * cardinal of the facing), or the
  scoop selector, for consistent "facing tile" announcements.
- **Dead zone per axis**: `move_pX`/`move_pY` are 0 below 9.9 per axis even when the radius is above 9.9. Injected
  diagonals must keep both components above 10.
- **Two `PADRead` calls per frame**: the filter must be stable within a frame.
- **Camera yaw**: normally 0x8000, but the PC C-stick enhancement changes it in all scenes (±2930). The wade trigger
  ignores the camera and uses raw stick axes.
- **Borderless acres** (`g_mPlib_wade_disabled`) removes WADE. Recommend turning it on for blind players.
  Events temporarily force it off (`src/game/m_event.c:225`, `ac_boat_demo_move.c_inc:154`).
- **Variable frame rate**: timers in `main_data` are in 60 fps frames scaled by dt. Animation-frame-based checks use
  `Player_actor_Check_AnimationFrame` (dt-aware).
- Calling the static functions (axe and shake previews) needs exported wrappers in `m_player.c` (a decomp file
  change), or a reimplementation.
- `mPlib_Check_scoop_after` preview has a small side effect (`old_pos` in `mFI_GetDigStatus`). Use `gold=FALSE`, or
  reimplement.
- To be confirmed in-game: the exact UTF-8 mapping of the game charset for player and item names (font subsystem),
  and how the furniture index in `main_data.sitdown.ftrID` maps to an item name (my_room subsystem).
- An accessibility header already exists in the tree (`pc/include/pc_access.h`, with speech and audio-cue APIs:
  `pc_access_speak`, `pc_access_cue(PC_ACCESS_CUE_WALL…)`, `pc_access_beacon(dx,dz,…)`), along with
  `pc/src/pc_access_speech.c` and `pc_access_audio.c`. They are untracked files from another workstream. Player code
  should call those.
