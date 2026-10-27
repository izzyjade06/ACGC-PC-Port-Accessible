# Completeness critique: gaps, contradictions and blocking questions

Scope: all 14 research reports in this folder (msg-text, submenu-core, submenu-other, world-grid, actors, player,
gamestate, pc-layer, mechanics, scenes-flow, sda-arch, sda-world, audio-engine, steam-audio), checked against the bar
"a blind player can do everything a sighted player can". Every answer below was checked in the source at
`C:/Users/<user>/ACGC-PC-Port` (paths relative to it). No repo file was modified.

Note on concurrent work: while this review ran, another agent started implementing the layer. It added
`pc/include/pc_access_internal.h` (the module contract, hotkey list, PCAFrame snapshot), `pc/src/pc_access_core.c`,
`pc/src/pc_access_script.c`, and hooks in `src/graph.c:391` (`pc_access_frame(game)` after `game_main`),
`pc/src/pc_pad.c` (keyboard layer, `pc_access_filter_pad`, `pc_access_on_rumble` in `PADControlMotor`) and
`pc/src/pc_main.c`. Where that contract already settles something the reports disagreed on, this file says so.

Contents
1. Coverage matrix (the bar vs the reports)
2. Gaps: features/flows not covered or too shallow, each with the answer (G1-G20)
3. Contradictions between reports, with the resolution (C1-C16)
4. Blocking open questions, with answers (Q1-Q14)
5. Things that still need an in-game test

---------------------------------------------------------------------------------------------------

## 1. Coverage matrix

| Bar item | Covered by | Status |
|---|---|---|
| Boot: Nintendo logo, title, PC title menu | scenes-flow 4.3-4.4, pc-layer 5.2 | OK |
| Save select (scene 27 villager), K.K. setup (19), RTC/error (28) | scenes-flow 5, msg-text | OK (dialogue + choice) |
| New character: Rover, clock, name, gender, town name | scenes-flow 6.1, submenu-core 7, submenu-other 3/6 | OK |
| Arrival, house choice, down payment, part-time job | scenes-flow 6.3-6.4, gamestate 10 | OK; house entry rule wrong in two reports (C1) |
| Talking, choices | msg-text | OK |
| Buying at Nook's | none | **GAP G1** |
| Selling at Nook's | submenu-core 3.3/8 (SELL mode) | OK |
| Paying the loan, bank, sending/storing letters | submenu-other 11/12/21, submenu-core 8 | OK |
| Writing/reading letters, address book, mailbox | submenu-other 3/7/8/18 | OK |
| Museum donations | submenu-core 8 (CURATOR) | OK |
| Museum exhibits (finding/reading them) | world-grid 5.3 (fossil room only) | **GAP G4** |
| Catalog ordering | submenu-other 10 | OK |
| Fishing, bugs, digging, trees, rocks, money rock, balloons | mechanics, player 12-13 | OK; bite-cue source caveat (G12) |
| Errands, favours, deliveries, contests | gamestate 10, submenu-core 8 | OK |
| Events/holidays | gamestate 8, mechanics 12 | Mostly OK; visual-only event props (G15) |
| Decorating: drop, use, grab, push/pull, rotate, layers | player 10.5/13.9, world-grid 5.3 | **Too shallow, G5** |
| Wallpaper/carpet | submenu-core 3.3 (ROOM_WALL/CARPET) | OK |
| HRA score | submenu-other 23 (one line) | **Too shallow, G6** |
| Clothing, umbrellas | submenu-core 2.3/4.2 | OK |
| Patterns (list, editor, Able Sisters) | submenu-other 17 | Editor **too shallow, G7** |
| Town tune | submenu-other 14 | OK; note-value ambiguity (Q6) |
| Bulletin board | submenu-other 13 | OK |
| Gyroids (storage, message, save) | submenu-other 16, scenes-flow 7.1 | OK |
| Island (GBA-less) | mechanics 11, world-grid 4.4 | OK (verified bypass, G-none) |
| NES games incl. the memory-card game list | mechanics 14, scenes-flow 9.4 | OK; card-game choice list (G13) |
| Saving/quitting, Resetti | scenes-flow 6.5/7 | OK; Resetti phrase help (G9) |
| PC pause / settings / keybinding menus | pc-layer 5 | OK (needs accessors) |
| Signboards (design signs) | world-grid 2.4 (id range only) | **GAP G8** |
| Police lost and found | none | **GAP G3** |
| Redd's tent | none | **GAP G2** |
| Game stereo panning actually working | audio-engine TL;DR (flagged) | **Blocking bug, Q1** |

---------------------------------------------------------------------------------------------------

## 2. Gaps (with concrete answers)

### G1. Buying at Nook's: identifying goods, prices, sold-out spots, and the buy trigger

Nobody covered how a sighted player buys. The goods are real item ids in the shop room's FG layer. You face a goods
unit and press **A**. Nook then offers it with its price.

* Trigger: `aNSC_message_ctrl_talk_request_normal_day` (`src/actor/npc/ac_npc_shop_common.c:1166-1209`). It runs
  when `player->a_btn_pressed`. It converts `player->forward_ut_pos` to a unit (`mFI_Wpos2UtNum`) and calls
  `CLIP(shop_design_clip)->unitNum2ItemNo_proc(ux, uz)`. If the result is not `EMPTY_NO`/`RSV_NO`, it requests a
  SPEAK demo. The talk-info proc depends on the item: furniture → `aNSC_set_talk_info_sell_item`, carpet/wallpaper →
  `aNSC_set_talk_info_show_item`, clothing → `aNSC_set_talk_info_show_cloth`, everything else → `..._sell_item`. On
  lottery days (`aNSC_message_ctrl_talk_request_fukubiki_day`, :1211) any goods unit starts the lottery talk.
* Item at a shop unit (read-only, safe to call): `aSD_UnitNum2ItemNo` (`src/actor/ac_shop_design.c:314-358`), reached
  through `Common_Get(clip).shop_design_clip->unitNum2ItemNo_proc(ux, uz)` (`include/ac_shop_design.h:16-20`,
  `include/m_clip.h:65`). It returns `RSV_NO` for `RSV_SHOP_FE0D..RSV_SHOP_SOLD_SIGNBOARD`. For `RSV_FE1F` it
  resolves the furniture through `my_room_clip->unitNum2ftrItemNoftrId_proc`. The clip is non-NULL only inside a Nook
  shop scene.
* Sold out: FG `RSV_SHOP_SOLD_PAPER..RSV_SHOP_SOLD_SIGNBOARD` (0xFE0E-0xFE18, `include/m_name_table.h:3949-3959`)
  → speak "sold out" (a sighted player sees the empty spot). Placeholders `RSV_SHOP_PAPER..` (0xFE00-0xFE0C) are
  slot markers that are never shown.
* Price: `mSP_ItemNo2ItemPrice(item)` (`include/m_shop.h`). That is what Nook quotes (the sell value is that / 4,
  `SELL_BUY_RATIO`). Name: `mIN_copy_name_str`.
* Goods on tables: `ac_shop_goods.c:478-526` draws layer 0 and, in mode 1, layer 1
  (`mFI_BkNum2UtFGTop_layer(bx,bz,mCoBG_LAYER1)`). The lookup proc reads layer 0 only, and the game buys only what
  the lookup returns. Read layer 1 for description only.
* Facing rule: `forward_ut_pos` is 20 units ahead (`Player_actor_check_forward`). Stand within 20 units of the
  shared edge, facing the unit straight on (C9). Shelves are raised, so walking into them does this naturally.
* Clothing on mannequins: the shirt id is on the FG unit (cloth range). Buying turns the mannequin naked and writes
  `RSV_NO` (`aSD_ReportGoodsSales`, :360+).
* Recommendation: in shop scenes (`CLIP(shop_design_clip) != NULL`), the tile reader and tracker should name a unit
  as "<item>, <price> Bells" or "sold out". The buy dialogue itself is read by the message layer.

### G2. Redd's tent (Crazy Redd)

The same pattern applies with another clip: `CLIP(broker_design_clip)->get_no_proc(ux, uz)`
(`include/ac_broker_design.h:10-16`). The trigger is A with `player->forward_ut_pos`
(`src/actor/npc/event/ac_ev_broker2_move.c_inc:264-276`). Redd's price is `mSP_ItemNo2ItemPrice(item) * 4`
(`aEBR2_PRICE_MULT`, `include/ac_ev_broker2.h:12`; used at `ac_ev_broker2_move.c_inc:37,442`). Walking onto
`EXIT_DOOR1` in front of Redd ends the visit (:258).

### G3. Police station lost and found

The floor units hold placeholders `RSV_POLICE_ITEM_0..` (0xF128.., `ITEM_IS_RSVPOLICE`, `include/m_name_table.h:231,
3901+`). Facing one and pressing A makes the officer offer `Save_Get(police_box).keep_items[rsv - RSV_POLICE_ITEM_0]`
(`src/actor/npc/ac_npc_police2_move.c_inc:292-314`; `PoliceBox_c` has 20 slots, `include/m_police_box.h`).
**0xF128 is also `DUMMY_BOAT`**, so the classifier must be scene-aware: `SCENE_POLICE_BOX` → lost-and-found item name.
Leave via `EXIT_DOOR1` (:329).

### G4. Museum exhibits (where they are and how to read them)

Only the fossil room is in FG. The other rooms draw exhibits from static tables, and A only works inside small
position and facing windows. Reading is a normal message, but a blind player cannot find the spots without these:

* Paintings: `aMP_art_data_table[15]` (`src/actor/ac_museum_picture.c:69-83`) stores unit (x,z) per painting. The talk
  point is `((x&15)*40+60, (z&15)*40+40)`, within 33 units (`aMP_CheckTalkAbleDist`, :137-144). The facing must be
  **north within ±22.5°** (`direct_table` index `(rot>>12)&15` ∈ {7,8} for `mRmTp_DIRECT_SOUTH`, :119-135).
  Donor: `mMmd_ArtInfo(i)`.
* Fish: 5 info signs `kanban_pos[5]` = (260,300) (460,300) (260,540) (460,540) (500,60). The trigger is |dx|,|dz| < 20
  and facing within ±0x3000 (±67.5°) of north (`src/actor/ac_museum_fish.c:654-667,759-765`). Tanks are at
  `suisou_pos[5]` (:115-121).
* Insects: 6 signs (140,60) (420,60) (220,300) (380,300) (180,540) (340,540), same 20-unit box, ±67.5° of north
  (`src/actor/ac_museum_insect.c:734-745,811-818`).
* Fossils: FG units from `mMmd_museum_fossil_data` (`src/game/m_museum_display.c:240-273`). Donated pieces are real
  `FTR_DIN_*` ids, the rest `*_DUMMY`.
* Recommendation: put these coordinates in the static per-scene POI table (sda-world 12.2 step 5) and use them as
  auto-walk targets with the facing listed above.

### G5. Decorating (drop, use, grab, push, pull, rotate, stack)

The reports name the player states but not the inputs or rules. From `src/actor/ac_my_room_move.c_inc` and
`ac_my_room_action.c_inc`:

* **Tap A vs hold A** (`ac_my_room_move.c_inc:1016-1060`): A while touching the centre of a furniture side starts
  `mPlib_request_main_hold_type1` (state HOLD). If A is released before `switch_timer` reaches **14** frames, the
  furniture is *used*: open/close, switch on, play music, sit, diary → calendar (`aMR_CheckDiaryOnMe` →
  `mSM_OVL_CALENDAR`), etc. Many uses need the **front** side (`contact->contact_direction == aMR_CONTACT_DIR_FRONT`,
  e.g. stereo :1091-1110, aerobics radio :1085). Holding A for 14 or more frames grabs it for moving.
* While holding: stick toward the furniture = push, away = pull. **Full stick sideways = rotate 90°**
  (`aMR_DecideKurukuruDirect`, `ac_my_room_action.c:538-562`, `rotateDt[direct].left/right` +
  `aMR_JudgeStickFull`; only when `my_room->allow_rotation_flag`). Left → `aFTR_STATE_WAIT_LROTATE` (+90°), right →
  `..RROTATE` (−90°). If blocked, `aMR_SetBubu` plays the "can't" buzz. An access layer can play its own cue there too.
* Furniture actor states: `aFTR_STATE_*` (`include/ac_furniture.h:21-38`). Shapes: `aFTR_SHAPE_TYPEA` 1x1,
  `TYPEB_0/90/180/270` 2x1 by orientation, `TYPEC` 2x2 (:58-63). The actor list is the static
  `l_aMR_work.ftr_actor_list` (`src/actor/ac_my_room.c:137-143`), so there is no public pointer. Read the result
  from FG instead. The layer-0 unit holds the furniture id with **rotation in the low 2 bits**:
  `FTR_GET_ROTATION(item)` → `mRmTp_DIRECT_SOUTH/EAST/NORTH/WEST` (`include/m_room_type.h:64-69,97`). Occupied units
  come from `mRmTp_GetFurnitureData` / `mRmTp_MakeFtrNoTable` (world-grid 5.3). Live: `my_room_clip->unitNum2ftrItemNoftrId_proc`.
* Dropping from the pockets (popup "Drop", `mTG_room_put_proc`, `src/game/m_tag_ovl.c:4007-4045`) calls
  `aMR_CLIP->judge_breed_new_ftr_proc` (`aMR_JudgeBreedNewFurniture`, `ac_my_room_move.c_inc:1893+`). It places the
  piece in front of the player and **rotates it to face the player** (angle = player yaw + 180°, :1936-1945).
  Failures open warning 9 (`PUT_MAX_FURNITURE`, ftrID −1) or 10 (`PUT_FURNITURE`). The judge only computes; nothing
  is written until `reserve_ftr_proc`. That makes it usable as a "where would this go" preview (verify no side
  effects in `aMR_SearchReserveRam` before relying on it).
* Items on tables are layer 1 (`mFI_GetUnitFG2`, world-grid 5.3).
* Sitting/bed: walk into it (player 10.5). `main_data.sitdown.ftrID` mapping: see Q8.

### G6. HRA score

The score is not stored. It is computed once per game start and delivered **only as a letter**:
`mMkRm_MarkRoom` (`src/game/m_mark_room.c:135-174`, called from `m_start_data_init.c:423,448,522`) →
`mMkRm_MarkRoomOvl` (`src/game/m_mark_room_ovl.c:3647-3684`) → `mMkRm_SendMarkLetter`. The house flags are
`hra_member`, `house_updated`, `hra_reward0/1`, plus `hra_mark_time` and `hra_mark_info` (`include/m_home_h.h:145-161`).
Parity: the letter is readable through BOARD, so no extra feature is needed. An optional "estimate my score" key would
need a `#ifdef TARGET_PC` copy of `mMkRm_MarkRoomOvl` without the `mMkRm_SendMarkLetter` call (it is otherwise pure:
it reads `homes[].floors[].layer_main/secondary` and wall/floor). That reveals more than a sighted player sees, so
put it behind `access_spoilers`.

### G7. Pattern editor (`m_design_ovl`) field meanings

The report left the key fields unnamed. From `src/game/m_design_ovl.c`:

* `cursor_x`, `cursor_y`: 0..31 pixel cursor. Pixel value = nibble at `mDE_POS2TEXEL(x,y)` in `work_texture`
  (x odd = low nibble).
* `_6A4`: **current pen colour index 1..15** (wrapped at :1887-1894; used by pen/fill at :948,969,1158).
* `_6A5`: palette cursor 0..15 in `mode == mDE_MODE_PALLET` (stick up/down, SE 0x459, :1968-2000).
* `mode` (`mDE_MODE_MAIN/PALLET/GRID/TOOL`), `main_mode_act` (`mDE_MAIN_MODE_PEN/NURI(fill)/WAKU(shapes)/MARK
  (stamps)/UNDO`).
* `_69F`: tool row 0..4. `_69E`: tool column. `_6A0.._6A3`: the tool chosen in rows 0..3
  (`mDE_mode_tool_check`, :1492-1545). In MAIN mode D-left/right cycles `_69E`.
* `palette_no` + `rgb8_pal[16]` give the colours. Speak the nearest colour name.
* Narration: "x 12, y 7: red (colour 3); pen: red"; row read-out "row 7: 4 red, 2 white, …"; announce `_6A4`
  changes. Not fully equivalent to sight, but implementable.

### G8. Design signboards

Signboard FG ids are `SIGNBOARD_START (0x0900) + design_no`, plus `SIGNBOARD` (+32) for a blank board
(`include/m_name_table.h:835-869`). `aSIGN_change_my_original` writes `SIGNBOARD_START + design_no`
(`src/actor/ac_sign.c:598-605`). With 8 designs per player (`SIGNBOARD0_PLR0..SIGNBOARD7_PLR3`), the pattern name is
`Save_Get(private_data[design_no/8]).my_org[design_no%8].name`. That lets the reader say "signboard: <pattern name>
by <player>" instead of a picture.

### G9. Mr. Resetti "Say it!" phrase

The typed phrase must match a 16-byte ROM string exactly: `mString_Load_StringFromRom(word, 16,
mString_RESETTI_GOOD_WORD_START + actor->reply_idx)` vs `actor->reply` (`mem_cmp`,
`src/actor/npc/ac_npc_majin3_talk.c_inc:1-11`). The LEDIT is opened at :68-76 (`mLE_TYPE_RESET`, buffer
`actor->reply`). A typo or NG word replays the scolding (msgs 0x23EC/0x23EF/0x23EE, :95-104). Add a "spell the expected
phrase" key while `mLE_TYPE_RESET` is open (the phrase is also in his preceding dialogue, so this is parity, not a
spoiler). It is case-sensitive and space-padded.

### G10. Entering buildings (exact rules per building)

The reports disagree (C1). The verified rules:

* **Villager house: A is required.** `aHUS_check_player` (`src/actor/ac_house_move.c_inc:258-286`) needs
  `player->item_in_front == DUMMY_NPC_HOUSE_000 + (house - NPC_HOUSE_START)` **and** `chkTrigger(BUTTON_A)`. The
  DUMMY id sits on the **anchor** unit (`aHUS_actor_init`, :503-505). The footprint is 3x3 raised +7, except the
  south-middle unit `(ax, az+1)`, which is the door recess (`height_table_ct` row 0 = {7,0,7}, :321-369). The doorstep
  `(ax, az+2)` is `RSV_NO` and walkable (:5-11). Because `item_in_front` probes only 20 units ahead, standing at the
  doorstep centre facing north reads the doorstep itself. **Walk north into the door recess until the wall stops
  you, then press A** (the probe then lands in the anchor unit). Knocking (`mPlayer_INDEX_KNOCK_DOOR`) is inserted
  automatically for other people's houses (`Player_actor_CheckAndRequest_KnockDoor`, `m_player_common.c_inc:6827-6840`).
  If the villager is out or asleep, a "not in right now" / sleeping message plays (:239-243).
* Player house: within 40 of the door point, a side-dependent angle window, and A (`aMHS_check_player_sub`,
  `src/actor/ac_my_house_move.c_inc:161-190`). The intro house choice uses the same check.
* Nook's shops, museum, police, tents, igloo: **no button**. Walk in within the radius and facing window
  (`aSHOP_check_player` `ac_shop_move.c_inc:109-131`: within √550 of (W.x−38, W.z+42), facing 90°-180°; museum
  `ac_museum.c` within √1100 of (W.x, W.z+100), facing 135°-225°). actors.md 7.3 has the full table and is correct
  on which ones need A.
* Post office, Able Sisters, island cottage: A required (actors.md 7.3).
* Indoors, exits and stairs are WARP units entered by walking (world-grid 5.4).

### G11. Game audio is forced to MONO on PC (blocking for every positional cue): see Q1.

### G12. Fishing bite cue source: the rumble hook is not reliable

The concurrent core hooks `pc_access_on_rumble()` in `PADControlMotor`. Two problems:
1. If the player answered **"rumble off"** in the K.K./villager setup, `Save_Get(config.vibration_disabled)` makes
   `mVibInfo_force` call `padmgr_force_stop_ON()` (`src/game/m_vibctl.c:392-405`). That sets
   `rumble.cooldown_frames = 4` (`src/padmgr.c:76-78`), and `padmgr_RumbleControl` then never calls `PADControlMotor`
   (:39). **The bite cue would vanish.**
2. Rumble is shared: tree shakes, digging and others also rumble, and `mVibctl` picks the strongest element.

Use the authoritative signals instead: fish sets `uki->gyo_command = 2` (bite) and `uki->touched_flag = TRUE`
(nibble) at `src/actor/ac_gyo_test.c:589,602` and `ac_gyo_kaseki.c:576,589`, or add the optional one-line hook in
`aUKI_set_proc_bite` (`src/actor/ac_uki_move.c_inc:872`). Keep rumble only as a fallback. Vanilla really has no sound
for nibble or bite (verified: no `sAdo_*` in the touch/bite paths or in `ef_turi_*` effects), so the access cue is
mandatory.

### G13. NES: memory-card game list

Besides the fixed NES furniture, using the generic NES with card games shows a choice list of disk-system titles,
paged through `memory_game_select` (`aMR_GetCardFamicomCount`, `aMR_GetNameString`,
`aMR_ReportDisplayMemoryGameSelectCount`, `src/actor/ac_my_room_msg_ctrl.c_inc:9-46`). Names come from
`my_room->emu_info.famicom_names_p` (16 bytes each, "no game" fallback). It is a normal message/choice, so the dialogue
layer covers it. Two details matter: (a) the exit combo is an **exact** match `now|on == L|R|Z` or `L|R|X|Y`
(`src/famicom_emu.c:96-103`), so no other key may be held, including access-layer virtual buttons; (b) Esc/pause is
blocked while `g_pc_nes_active`.

### G14. Talk/interaction facing windows (needed by auto-walk "arrive and face")

Collected rules, so the follower stops at a spot from which the action works:
* NPC talk: distance ≤ `talk_distance` (55, gyroid 43), |dy| ≤ 33, facing within 12530 (~68.8°) of the NPC
  (`weight_of_talk_position`, `src/game/m_demo.c:730-758`).
* Bulletin and map boards: `item_in_front` == board id **and** facing north within ±45° (`src/game/m_submenu.c:286-310`).
* Generic actors: `Actor_player_look_direction_check(actor, angle, play)` (`src/game/m_actor.c:72-78`), comparing the
  player yaw with `player_angle_y + 0x8000`.
* `item_in_front` targets (houses, shops goods, police items, boards): within 20 units of the shared edge (C9).
* Museum exhibits: G4. Furniture use: front side, tap A (G5).

### G15. Visual-only event props

Event structures appear as STRUCT/DUMMY ids (world-grid 2.6: `FIREWORKS_STALL0/1`, `NEWYEAR_COUNTDOWN0/1`,
`SPORTSFAIR_*`, `FISHCHECK_STAND0/1`, `KOINOBORI_WINDSOCK`, `HTABLE0..2`, `TENT`, `SAKURA_TABLE0/1`, `AEROBICS_RADIO`).
Give the tracker names for them. Describe purely visual moments from data: the New Year countdown from the RTC (the
countdown board just shows the remaining time), fireworks, the meteor shower and cherry blossoms as one-shot
"started" announcements from `mEv_check_status(..., ACTIVE)` edges (gamestate 17.1).

### G16. Turnip price has no hotkey in the current contract

gamestate 17 proposed M = market. The implemented contract (`pc_access_internal.h`) gives M to museum and lists no
turnip key. Add it to the T (time) or N (events) answer when Joan is in town or Nook buys turnips (`Kabu_get_price()`;
never future days unless `access_spoilers`).

### G17. Acre label for the island and borders

`"QABCDEF"[bz]` (the `m_notice.c` style used by several reports) indexes out of range for the island row bz = 8. The
island is always bx 4-5, bz 8: the random-field templates put `ISLAND_LEFT/RIGHT` at columns 4/5
(`src/game/m_random_field_ovl.c:78`). `mISL_BLOCK_X0/X1/Z` = 4/5/8 (`include/m_island.h:23-25`) matches
`mFI_GetIslandBlockNumX`. Label these "island west/east". Use "ocean"/"border" for other out-of-town blocks.

### G18. pc_typing: correct fix for backslash and other symbols

msg-text and submenu-other agree that `* + / ; \` map to symbol glyphs. submenu-other's fix maps `\` to 222 (0xDE),
but msg-text verified that **0xD5-0xFF are blank in the US font**. So `\` must map to −1 (drop it). Keep the other
fixes: `#`→0xD1, `+`→0xB4, `/`→0xAE, `;`→0xD0, `~`→0x2A, `|`→0x97 (¦), `*`→−1 (or 0xC0 ×).

### G19. Typing-mode dead end on editor warnings (verified)

`g_pc_editor_active` is set only in `mED_move_Play` (`src/game/m_editor_ovl.c:1815-1820`) and cleared only in
`mED_move_End` (:1886). While a WORD_OVER/PW_CHK warning is on top, the keyboard is still suppressed in `PADRead`
(`pc/src/pc_pad.c:66`), so A/B/Start cannot dismiss it. Fix: clear the flag in `mED_move_Wait`, or have the access
layer speak "Press Tab, then Space".

### G20. FPS window-title chatter and focus loss

`pc/src/pc_vi.c:119-134` retitles the window every 60 frames. NVDA announces this as a name change. Skip it when
`access_speech` is on. pc-layer 8.1/8.6 lists this, but nothing is scheduled. Without the fix, the whole layer is
unusable in practice.

---------------------------------------------------------------------------------------------------

## 3. Contradictions between reports (resolved)

**C1. How villager houses are entered.** world-grid 4.3: "walk north into the door unit" (no button). actors 7.3/5.7:
"stand at (W.x, W.z+80) [the doorstep centre], face north, press A". sda-world 12.4/12.11: "door units are walked onto".
**Resolution (G10):** A is required (actors is right about that). The standing spot is the door recess (ax, az+1)
pressed against the wall, not the doorstep. From the doorstep centre the 20-unit probe returns the doorstep itself.

**C2. Outdoor doors as WARP tiles.** sda-world 12 (Doors row and 12.11) treats outdoor building doors as FG
`NAME_TYPE_WARP` units. world-grid 2.6/5.4 and actors 7.1/7.3 say structures are actors with approach checks.
**Resolution:** WARP units exist only indoors (`DOOR0/1`, `EXIT_DOOR`, `EXIT_DOOR1`). Outdoors, use the per-building
approach rules (G10).

**C3. Buried pitfall seeds: visible hazard or not.** world-grid 2.5: "sighted players see a faint crack — treat as
visible hazard". mechanics 4.1: identical to every other crack. **Resolution:** `src/bg_item/bg_item_data.c_inc` maps
0x002A-0x005B (`BURIED_PITFALL_HOLE*` and `_RSV*`) to `bIT_DRAW_TYPE_CRACK00_G`, the same crack as buried items. In
vanilla mode, announce "crack"; reveal "pitfall" only with `access_spoilers`.

**C4. Pitfall seeds block walking.** sda-world 12.9 says pitfall seeds and holes are FG columns that block.
**Resolution:** only holes (`ITEM_IS_HOLE`, `HOLE_SHINE`, `RSV_HOLE`) are columns
(`m_collision_bg_column.c_inc:136-284`, world-grid 3.5). Pitfall seeds are walkable, which is how you fall in.

**C5. Charset glyphs.** submenu-other 2 (from `m_font.h` names) vs msg-text 2 (checked against the font atlas):
0xA5 is « in submenu-other but **»** in msg-text, 0xA6 the reverse (US text writes «…» as A6…A5); 0x90 "– hyphen" vs
long dash; 0xD5-0xDE listed as “ ” ‘ ’ Œ œ ᵉ… vs blank in the US font; 0xC7 "squirrel" vs dog face. **Resolution:**
use msg-text's `pc_acc_char_utf8` table (glyph-verified). The `m_font.h` names are misleading.

**C6. pc_typing backslash target**: see G18.

**C7. Submenu line numbers.** submenu-other gives `mSM_make_trigger_data` at m_submenu_ovl.c:2204-2239 and
`mSM_return_func` at 2275-2311. **Verified:** 2139 and 2210 (submenu-core is right).

**C8. Build wiring.** msg-text 10.1: "add the new pc_access_*.c files to the explicit list". world-grid/pc-layer: already
globbed. **Verified:** `pc/CMakeLists.txt:381-382` globs `src/pc_access*.c`. Nothing to add.

**C9. Facing-tile definition.** sda-world 12.2 computes the faced unit as `unit + dir4` (always the neighbour). The
game's `item_in_front`/`forward_ut_pos` is position + 20 units, which from a tile centre returns your **own** tile when
facing north/west and the neighbour when facing south/east (player 12/16). **Resolution:** describe the faced thing
with `unit + dir4`, but for actions that use `item_in_front` (houses, boards, shop goods, police items, signs), make the
follower stop within 20 units of the shared edge.

**C10. Per-frame hook location.** Five candidates: msg-text (after `mMsg_Main`, m_play.c:541), submenu reports (after
`mSM_submenu_move`, :523), actors/mechanics/world-grid (after `Game_play_move`, :893), player (after `mCon_main`,
:867), pc-layer (end of `pc_platform_poll_events`), scenes-flow (graph.c after `game_main`). **Resolution:** graph.c
after `game_main` (already implemented, `src/graph.c:391`). It runs every game frame, including pause and the NES, and
after all play updates, so one-frame flags (`touched_flag`) are still set. The `pc_platform_poll_events` variant
misses frames whose display is skipped (`skip_frame`), which matters for one-frame flags. Keyboard events still go
through `pc_main.c`.

**C11. Hotkey maps.** gamestate 17 (R weather, F favours, P profile, M market, V villagers), sda-arch 11.6 (R repeat,
F facing, P pockets, C re-read), sda-world 12 (C position, V where-am-I, M step mode), pc-layer 2.4 (C coordinates).
**Resolution:** the implemented contract (`pc/include/pc_access_internal.h`, `PCAAction`) settles it: R repeat,
C re-read context, T time+weather, B bells, G location, LAlt+G coords, H held, P pockets, V villagers, N events, U mail,
M museum, O quests, F/LAlt+F facing/standing, LAlt+N scan, PgUp/PgDn tracker, Home read, End go, F5-F12 toggles.
Missing: turnips (G16).

**C12. "Game-ready" gate.** gamestate 1.3 `acc_game_ready()` excludes scenes 15/16/19/27/28/33/34 (title, train,
player select, save). scenes-flow requires narrating exactly those. **Resolution:** that gate is for status hotkeys
(time/bells) only. Scene, dialogue and menu narration must run in every play scene.

**C13. Steam Audio processing rate.** steam-audio 16.2 option A says to upsample each voice from 32 kHz to 48 kHz
(frame 840). audio-engine says voices exist only inside rspsim at the internal 48 kHz-nominal rate, 200 samples per
update, 4 updates per 560-sample 32 kHz output frame. **Verified** (`memory.c:970-975`: 48000/60 = 800 per frame,
200 per update; `rspsim.c:389` resamples to `JAC_FRAMESAMPLES>>2` = 140). **Resolution:** tap at `DMEM_TEMP` per update
and run `IPLAudioSettings{48000, 200}` with the default HRTF. The effective rate is 45714 Hz, about a 5% spectral
shift. audio-engine's "pass 45714 if accepted" fails, because the default HRTF only accepts 24/44.1/48 kHz (steam-audio
TL;DR 1). Only a SOFA HRTF could run at exactly 45714.

**C14. Stereo assumption.** mechanics 16.4, actors and sda-world all assume the game's own positional SFX are panned.
audio-engine says PC output is forced mono. **Verified bug** (Q1). Fix it before relying on game panning.

**C15. Direction enums with different zero points (trap).**
| Enum / value | 0 | order | file |
|---|---|---|---|
| Actor yaw (s16) | south (+Z) | S 0, E 0x4000, N 0x8000, W 0xC000 | m_actor.c:57-61 |
| `dir4 = ((u16)(yaw+0x2000))>>14` | S | S,E,N,W | world-grid 6.3 |
| `mSc_DIRECT_*` | SOUTH | S,SE,E,NE,N,NW,W,SW | include/m_scene.h:15-26 |
| `mDemo_DIRECT_*` | **NORTH** | N,NE,E,SE,S,SW,W,NW | include/m_demo.h:38-45 |
| `mRmTp_DIRECT_*` / `FTR_GET_ROTATION` | SOUTH | S,E,N,W (object faces that way) | include/m_room_type.h:64-69 |
| `mFI_MOVEDIR_*` | NONE | RIGHT(E)=1, LEFT(W)=2, UP(N)=3, DOWN(S)=4 | include/m_field_info.h:144-150 |
| `aMR_CONTACT_DIR_*` | BACK | BACK, RIGHT, FRONT, LEFT (relative to the furniture) | include/ac_my_room.h:37-42 |
| main-stick `atans_table(x,y)` | stick right | 0x4000 = up | player 1 |
| JUT sub-stick angle `atan2(x,-y)` | stick **down** | 0x4000 right, ±0x8000 up | JUTGamePad.cpp:315-327 |
| Stardew FacingDirection | north | N,E,S,W | sda-world 13 |
| Audio mic azimuth | south | same as yaw | audio-engine 3.1 |

The reports agree on the yaw convention. The only trap is `mDemo_DIRECT_*` (north-first) vs `mSc_DIRECT_*`
(south-first), plus museum exhibit "direct" values naming the exhibit's facing (the player must face the opposite way,
G4).

**C16. NPC house anchor vs `home_info`.** world-grid and actors agree: `home_info.ut_z` = anchor + 1 (the door
recess). It is not a contradiction, but note that `npclist[i].house_position` is the NW corner of that recess unit,
not its centre (add 20,20).

---------------------------------------------------------------------------------------------------

## 4. Blocking open questions (answered)

**Q1. Does game stereo work on PC?** No. `OSGetSoundMode()` returns 0 (`pc/src/pc_stubs.c:59`). `sAdo_SetOutMode`
(`src/audio.c:143-151`) then always calls `Na_SetOutMode(1)` → `NA_COMMAND_AUDIO_SET_SOUND_MODE(3)` = `SOUND_OUTPUT_MONO`
(`game64.c_inc:3263-3276`, `audiocommon.h:280-284`). Every voice then gets 0.707/0.707 (`channel.c:91-97`), and
`pan_kochou` returns the pan unchanged. It runs **every boot**, because the scene-27 villager calls it in its ct
(`src/actor/npc/ac_npc_p_sel2.c:139`; also `ac_npc_p_sel.c:108`, `ac_npc_restart.c:121`, `ac_npc_rtc.c:116`). The
engine default before that is stereo (`system.c:1527`). **Fix:** return 1 from `OSGetSoundMode`. The K.K./villager
sound option then works: config STEREO → stereo with ×1.6 pan width, HEADPHONES → `SOUND_OUTPUT_HEADSET`. Quirk:
config MONO maps to `Na_SetOutMode(0)` (stereo) in this decomp, :146-147. The stub also corrupts the save: on a new
game the K.K. setup writes `config.sound_mode = Config_SOUND_MODE_MONO` whenever `OSGetSoundMode() == OS_SOUND_MODE_MONO`
(`src/actor/npc/ac_npc_p_sel.c:102-106`), so existing saves say "mono". This is harmless after the fix, because
config MONO already maps to stereo output through the quirk above. Only HEADPHONES changes the result (narrower pan,
Haas). This is the single biggest audio win for blind players, and the HRTF plan depends on it too.

**Q2. When to speak a new dialogue page (msg-text Q2)?** Poll after `game_main`. Actors set free/item strings in the same
proc that requests the window or calls `mMsg_ChangeMsgData`, so by end of frame both are set. Speak on the frame the
load is detected, with lookahead expansion. Then re-verify against the expanded buffer when the segment finishes, as
msg-text 10.2 designs.

**Q3. Which hook runs where**: see C10. Keys go through `pc_main.c`. Pad injection goes through `PADRead` (called twice
per frame, so the filter must be idempotent, as implemented).

**Q4. How does a blind player buy, use the lost and found, and use Redd's tent?** G1/G3/G2.

**Q5. How are furniture use and moving distinguished?** G5 (tap < 14 frames vs hold).

**Q6. Town tune values 14/15.** `note_moji[14]` uses `mMS_FRAME_REST` with the "z" texture. `note_moji[15]` uses
`mMS_FRAME_OFF` with the 8th-note/tie texture (`src/game/m_mscore_ovl.c:103-120`). "Clear all" sets every note to
**14** (:299), and `Na_MelodyVoice` plays `{13 (random), 14 × 15}` as a one-note blip (`melody.c:740-745`). So
**14 = rest (silence)** and **15 = hold/tie (extend the previous note)**. The `// hold`, `// off` comments on
`single_se` (:145-146) are unreliable. Both play no SE when selected. Confirm by ear.

**Q7. Aerobics (radio exercise) stick codes.** The sub-stick angle is `atan2(x, −y)`: 0 = down, +0x4000 = right,
±0x8000 = up (`JUTGamePad.cpp:315-327`). `Player_actor_CheckController_forRadio_exercise`
(`m_player_controller.c_inc:181-223`) maps down→6, down-right→7, right→1, up-right→4, up→3, up-left→5, left→2,
down-left→8, centred→0 (the sub-stick must exceed 0.6). Keyboard: arrows = C-stick. Note that on PC the C-stick
left/right also nudges the camera ±16.1° in every scene (`m_camera2.c:503-517`), so auto-walk must keep reading
`play->camera.direction.y` (player 9.2).

**Q8. `main_data.sitdown.ftrID` (and `hold.ftr_no`) → furniture name.** It indexes the static `l_aMR_work.ftr_actor_list`.
Resolve it with the clip: `aMR_CLIP->ftrId2wpos_proc(&pos, ftrID)` (`aMR_ftrID2Wpos`, `ac_my_room_move.c_inc:3148-3163`)
→ `mFI_Wpos2UtNum(&ux,&uz,pos)` → `aMR_CLIP->unitNum2ftrItemNoftrId_proc(&item, NULL, ux, uz, layer)` →
`mIN_copy_name_str`. Or add a `#ifdef TARGET_PC` getter returning `ftr_actor_list[id].name` and use
`mRmTp_FtrIdx2FtrItemNo(idx, 0)` (`include/m_room_type.h:181`).

**Q9. Is the island reachable without a GBA?** Yes. `#ifdef TARGET_PC` in `aSEN_pl_ride_on_check2_talk_proc` skips the AGB
chain (`src/actor/npc/ac_npc_sendo_move.c_inc:542-551`). The island name LEDIT is at :509-515.

**Q10. Rumble-based bite cue**: no, see G12.

**Q11. Pattern editor fields**: G7. **Signboard names**: G8. **Resetti phrase**: G9.

**Q12. Can the HRA score be spoken?** G6.

**Q13. Museum exhibit positions**: G4.

**Q14. Where to put the turnip price**: G16.

---------------------------------------------------------------------------------------------------

## 5. Still needs an in-game test (could not be settled from source)

1. Town tune 14/15 semantics by ear (Q6). Strongly indicated, not heard.
2. `aMR_JudgeBreedNewFurniture` as a side-effect-free drop preview (G5). The code path only computes up to
   `reserve_ftr_proc`, but `aMR_SearchReserveRam`/`aMR_SearchFreeFurnitureActorNumber` were not read line by line.
3. Whether Windows activates the system-menu loop on a plain LAlt or F10 tap in this SDL build (pc-layer 2.4). The
   implemented keymap uses LAlt chords and F10 (cue volume down).
4. HRTF at 48000 nominal over a 45714 Hz effective stream (C13): perceptual impact of the ~5% shift.
5. Exact standing spot for police and lost-and-found items, and shop goods on low tables, with the 20-unit
   `forward_ut_pos` probe (C9). This is geometry, verify with the follower.
6. NVDA "speak typed characters" behaviour with SDL text input enabled (pc-layer 2.4). Documentation only.
