# Submenu framework, Inventory, Hand, Tag (action popup), Warning and TimeIn — accessibility research

Repo: `C:/Users/<user>/ACGC-PC-Port` (all paths below relative to it). Build defines in `pc/CMakeLists.txt:35-41`:
`TARGET_PC`, `BUGFIXES`, `PC_ENHANCEMENTS` are all ON (matters for a few `#ifdef` branches noted below).

Nothing in the repo was modified. Every struct/enum below is pasted verbatim from the headers unless marked "summary";
trailing `// N meaning` value/meaning comments inside enums and `/* ... */` field notes in a few structs were added by
me for readability (the original code has no such comments except where it already did).

---------------------------------------------------------------------------------------------------

## 0. TL;DR for the implementer

* The submenu system lives only inside the gameplay scene. `GAME_PLAY` is the scene struct; it embeds
  `Submenu submenu` (`include/m_play.h:93`). Detect gameplay with `gamePT != NULL && gamePT->exec == play_main`
  (`src/game/m_play.c:466` assigns `game->exec = play_main;`, `play_main` is `extern` in `include/m_play.h:130`).
* `Submenu* sm = &((GAME_PLAY*)gamePT)->submenu;`
  * A submenu is up when `sm->process_status == mSM_PROCESS_PLAY` (3) and `sm->overlay != NULL`.
  * The FOCUSED overlay is `sm->current_menu_type` (an `mSM_OVL_*` value). `sm->menu_type` is the *requested*
    one (differs from `current_menu_type` for one frame during transitions).
  * `Submenu_Overlay_c* ov = sm->overlay;` holds pointers to every sub-overlay (`ov->inventory_ovl`, `ov->tag_ovl`,
    `ov->hand_ovl`, `ov->warning_ovl`, `ov->timeIn_ovl`, ...). They are NULL until constructed and are only
    destructed when the WHOLE submenu stack closes (so `warning_ovl` stays non-NULL after the warning closes —
    always key off `current_menu_type`).
  * Per-overlay parameters: `ov->menu_info[mSM_OVL_x]` (`mSM_MenuInfo_c`): `data0` = "open mode" (e.g.
    `mSM_IV_OPEN_SELL`), `data1..3` extra args, `proc_status` (`mSM_OVL_PROC_*`), `pre_menu_type`/`next_menu_type`
    (stack links).
* The inventory "cursor" is NOT in the inventory struct — it is the **tag overlay**:
  `mTG_tag_c* cur = &ov->tag_ovl->tags[0];` → `cur->table` (`mTG_TABLE_*`), `cur->tag_col`, `cur->tag_row`.
  Slot index = `tag_col + tag_row * col_num(table)` (ITEM: 5 cols → 0..14, MAIL: 2 cols → 0..9, COLLECT: 8 cols).
  The game regenerates the item-name popup text into `cur->str0/str1/str2` every time the cursor moves.
* Action popup ("Grab / Drop / Quit"): `ov->tag_ovl->sel_tag_idx >= 1` → `tags[sel_tag_idx].type` is an
  `mTG_TYPE_*`, `tags[sel_tag_idx].tag_row` is the highlighted option. The option strings live in a `static`
  table in `src/game/m_tag_ovl.c` (`mTG_label_table`, line 1064) → add a 6-line `#ifdef TARGET_PC` accessor, or
  hard-code the copy given in §3.4.
* Held item ("hand"): `ov->hand_ovl->info.item` (+ `.item_cond`, `.mail`, `.hold_tbl`, `.hold_idx`, `.act`).
* Inventory contents: `Now_Private->inventory.pockets[15]`, `.item_conditions` (2 bits/slot), `.wallet`;
  `Now_Private->mail[10]`, `Now_Private->equipment` (tool in hand), `Now_Private->cloth.item` (shirt),
  `Now_Private->backgound_texture` (inventory background shirt). `Now_Private` = `common_data.now_private`.
* Item names: `mIN_copy_name_str(u8 dst[16], mActor_name_t item)` (`include/m_item_name.h:43`) → 16 bytes in the
  GAME CHARSET padded with `CHAR_SPACE` (32). Convert to UTF-8 (see §4.5). Category: `ITEM_NAME_GET_TYPE/CAT`
  macros + `mNT_get_itemTableNo()` (finer `mNT_ITEM_TYPE_*`).
* Warnings: when `current_menu_type == mSM_OVL_WARNING`, the message id is `ov->menu_info[mSM_OVL_WARNING].data0`
  (`mWR_WARNING_*`). Texts are static in `m_warning_ovl.c` — full English sentences reproduced in §6.

---------------------------------------------------------------------------------------------------

## 1. The submenu system

### 1.1 Where it is driven

`src/game/m_play.c`
* `:441` `mSM_submenu_ct(&play->submenu);` (scene init)
* `:509` `mSM_submenu_ctrl(play);` — every play frame (`Game_play_move_fbdemo_not_move`), checks Start/Y/X
  buttons + "A on message/map board", and starts opening when `submenu->menu_type != mSM_OVL_NONE`.
* `:523` `mSM_submenu_move(&play->submenu);` — runs the submenu state machine (and the overlays).
* While `play->submenu.process_status != mSM_PROCESS_WAIT`, actors / message system are NOT updated
  (`:511-544`), i.e. the world is frozen while a submenu is open.
* `:841` `mSM_submenu_draw(&play->submenu, (GAME*)play);`
* `:733/739/778/790` prerender handshake: play draw sets `submenu.mode = mSM_MODE_PRERENDER_DONE` after
  capturing the background framebuffer.

**Best polling point:** right after `mSM_submenu_move()` (m_play.c:523), or anywhere after `game_main()` in the PC
frame loop (state is stable at end of frame). A single `#ifdef TARGET_PC pc_access_submenu_poll(play); #endif`
after line 523 is ideal (also gets called while paused? no: `Game_play_move` returns early if `g_pc_paused`).

### 1.2 `Submenu` struct and enums — `include/m_submenu.h`

```c
#define mSM_MAP_BUTTON BUTTON_X
#define mSM_INV_BUTTON_0 BUTTON_START
#define mSM_INV_BUTTON_1 BUTTON_Y

enum {
    mSM_MODE_IDLE,
    mSM_MODE_PRERENDER_INIT,
    mSM_MODE_PRERENDER_WAIT,
    mSM_MODE_PRERENDER_DONE,
    mSM_MODE_OTHER,

    mSM_MODE_NUM
};

enum {
    mSM_PROCESS_WAIT,     /* 0: nothing open (idle)                         */
    mSM_PROCESS_PREWAIT,  /* 1: open requested, waiting for prerender       */
    mSM_PROCESS_LINKWAIT, /* 2: about to link/construct                      */
    mSM_PROCESS_PLAY,     /* 3: submenu running (overlay valid)              */
    mSM_PROCESS_END,      /* 4: last overlay closed this frame, tearing down */

    mSM_PROCESS_NUM
};
```
(comments added by me; enum verbatim lines 31-39)

```c
enum submenu_overlay {
    mSM_OVL_NONE,          // 0
    mSM_OVL_INVENTORY,     // 1  pockets / letters / collection pages
    mSM_OVL_HBOARD,        // 2  gyroid (haniwa) message board
    mSM_OVL_TIMEIN,        // 3  clock set
    mSM_OVL_LEDIT,         // 4  one-line text edit (names, catchphrase...)
    mSM_OVL_MAP,           // 5
    mSM_OVL_NOTICE,        // 6  town bulletin board
    mSM_OVL_REPAY,         // 7  loan repay (post office)
    mSM_OVL_MSCORE,        // 8  town tune editor
    mSM_OVL_BIRTHDAY,      // 9
    mSM_OVL_EDITOR,        // 10 keyboard text editor
    mSM_OVL_MAILBOX,       // 11
    mSM_OVL_BOARD,         // 12 letter read/write
    mSM_OVL_ADDRESS,       // 13 letter address book
    mSM_OVL_HANIWA,        // 14 gyroid item storage (sell via gyroid)
    mSM_OVL_EDITENDCHK,    // 15 "done editing?" check
    mSM_OVL_WARNING,       // 16 warning popup
    mSM_OVL_CPMAIL,        // 17 memory-card letter storage
    mSM_OVL_CPWARNING,     // 18 memory-card warning
    mSM_OVL_CPEDIT,        // 19
    mSM_OVL_CATALOG,       // 20 Nook catalog
    mSM_OVL_MUSIC,         // 21 music box (stereo)
    mSM_OVL_BANK,          // 22
    mSM_OVL_NEEDLEWORK,    // 23 Able Sisters designs
    mSM_OVL_CPORIGINAL,    // 24 memory-card designs
    mSM_OVL_DESIGN,        // 25 pattern editor
    mSM_OVL_GBA,           // 26
    mSM_OVL_DIARY,         // 27
    mSM_OVL_CALENDAR,      // 28
    mSM_OVL_PASSWORDMAKE,  // 29
    mSM_OVL_PASSWORDCHK,   // 30

    mSM_OVL_NUM            // 31
};

enum {
    mSM_IV_OPEN_NORMAL,         // 0  Start/Y inventory
    mSM_IV_OPEN_MAILBOX,        // 1  mailbox (opens MAILBOX overlay on top)
    mSM_IV_OPEN_HANIWA_ENTRUST, // 2  gyroid storage: entrust (opens HANIWA on top)
    mSM_IV_OPEN_HANIWA_TAKE,    // 3  gyroid storage: take (opens HANIWA on top)
    mSM_IV_OPEN_QUEST,          // 4  villager asks for a specific quest item (data1 = slot)
    mSM_IV_OPEN_SELL,           // 5  shop: sell
    mSM_IV_OPEN_GIVE,           // 6  give an item (artist, pumpkin/halloween events)
    mSM_IV_OPEN_SEND_MAIL,      // 7  post office: choose a letter to send
    mSM_IV_OPEN_TAKE,           // 8  villager asks for any item (data1: 0 any,1 fish,2 insect)
    mSM_IV_OPEN_PUTIN_FTR,      // 9  put item into furniture (dresser/closet)
    mSM_IV_OPEN_MINIDISK,       // 10 put music into the stereo
    mSM_IV_OPEN_SHRINE,         // 11 shrine
    mSM_IV_OPEN_12,             // 12 unused
    mSM_IV_OPEN_EXCHANGE,       // 13 picked something up with full pockets: swap
    mSM_IV_OPEN_CPMAIL,         // 14 post office: memory-card letter storage (CPMAIL on top)
    mSM_IV_OPEN_CURATOR,        // 15 museum donation (Blathers)
    mSM_IV_OPEN_PASSWORD,       // 16 Nook password item (data1 = selectable bitfield)

    mSM_IV_OPEN_NUM
};

enum {
    mSM_IV_ITEM_NORMAL,
    mSM_IV_ITEM_PUT_AWAY,
    mSM_IV_ITEM_WAIT,

    mSM_IV_ITEM_NUM
};

enum {
    mSM_HANIWA_OPEN_ENTRUST,
    mSM_HANIWA_OPEN_TAKE,

    mSM_HANIWA_OPEN_NUM
};

enum {
    mSM_BD_OPEN_WRITE,
    mSM_BD_OPEN_READ,
    mSM_BD_OPEN_REWRITE,
    mSM_BD_OPEN_WRITE_ISLAND,
    mSM_BD_OPEN_READ_ISLAND,

    mSM_BD_OPEN_NUM
};

typedef struct submenu_item_s {
    mActor_name_t item;
    u8 slot_no;
} Submenu_Item_c;

/* sizeof (struct submenu_s) == 0x1B8 */
struct submenu_s {
    /* 0x000 */ int mode;
    /* 0x004 */ int menu_type;
    /* 0x008 */ int current_menu_type;

    /* 0x00C */ int process_status;

    /* 0x010 */ int param0;
    /* 0x014 */ int param1;
    /* 0x018 */ void* param2;
    /* 0x01C */ int param3;

    /* 0x020 */ int wait_timer;

    /* 0x024 */ char* overlay_address;
    /* 0x028 */ char* next_overlay_address;
    /* 0x02C */ Submenu_Overlay_c* overlay;
    /* 0x030 */ SUBMENU_PROC move_proc;
    /* 0x034 */ SUBMENU_GAME_PROC draw_proc;

    /* 0x038 */ Mail_c mail;   /* selected mail */
    /* 0x162 */ u8 open_flag;  // only set to 0 or 1, checked at least once in aQMgr_actor_move_talk_sub_hand_item_wait
    /* 0x163 */ u8 after_mode; /* relates to code which runs after the submenu process */
    /* 0x164 */ u8 unk_164;    // only set to 0 in mSM_move_LINKWait in AC
    /* 0x165 */ u8 start_refuse;       /* when set to TRUE, the START button input will be ignored */
    /* 0x166 */ u8 start_refuse_timer; /* timer for when to disable the start button ignore flag */
    /* 0x168 */ xyz_t water_pos;       /* calculated to the nearest water position to the player for releasing fish */
    /* 0x174 */ Submenu_Item_c*
        item_p;               /* pointer to a 'Submenu_Item_c' array, seemingly only points to Submenu::items */
    /* 0x178 */ s16 item_num; /* number of items in the item array */
    /* 0x17A */ s16 selected_item_num; /* number of selected items in the item array */
    /* 0x17C */ Submenu_Item_c
        items[mPr_POCKETS_SLOT_COUNT]; /* item buffer, entries are only set when an item is selected by the player */
};
```
(Offsets are GameCube-era; PC is also 32-bit, but don't rely on offsets — include the headers.)

Open API (`m_submenu.c:194-208`): `mSM_open_submenu(sm, type, arg0, arg1)` / `_new(..., void* arg2)` /
`_new2(..., arg2, int arg3)` just store `menu_type/param0..3`. Params are copied to
`ov->menu_info[type].data0..data3` by `mSM_set_new_start_data` (`m_submenu_ovl.c:2066-2125`).

### 1.3 Lifecycle (state machine) — `src/game/m_submenu.c`

1. Something calls `mSM_open_submenu*` → `sm->menu_type = X` (process still WAIT).
2. `mSM_submenu_ctrl` (`:253-319`) — if `process_status==WAIT`, no fade/wipe, then: Start/Y → opens
   `mSM_OVL_INVENTORY` (param0 = `mSM_IV_OPEN_NORMAL`); X (when `map_flag`) → `mSM_OVL_MAP` param0=1; "A" while
   facing a message board/map board → `NOTICE` / `MAP` param0=0. Then if `menu_type != NONE`:
   `process_status = PREWAIT; mode = PRERENDER_INIT`.
3. `mSM_move_PREWait` (`:337`) → when `mode >= PRERENDER_DONE` → `LINKWAIT`.
4. `mSM_move_LINKWait` (`:343-382`): `move_proc = mSM_menu_ovl_init`, `process_status = PLAY`,
   `open_flag = TRUE`, `after_mode = 7`, clears `mail`, `item_p = items`, `item_num = 15`, every
   `items[i] = {EMPTY_NO, 15}`.
5. `mSM_move_Play` → `move_proc(sm)`. First call is `mSM_menu_ovl_init` (`m_submenu_ovl.c:2401-2443`):
   `sm->overlay = &ovl_base` (static), `bzero`, `current_menu_type = NONE`, then `mSM_set_proc` constructs the
   overlay for `sm->menu_type` (+ tag/hand/haniwaPortrait helpers per flag table, §1.5), and from then on
   `move_proc = mSM_menu_ovl_move`.
6. Every frame `mSM_menu_ovl_move` (`m_submenu_ovl.c:2384-2394`): builds `menu_control.trigger` (§1.6),
   if `sm->menu_type != sm->current_menu_type` → `mSM_set_proc` (push a new overlay on top), then
   `menu_control.menu_move_func(sm)` (the focused overlay's move).
7. Closing: an overlay sets its `menu_info.proc_status` to MOVE with `next_proc_status = END`
   (via `ov->move_chg_base_proc(menu_info, mSM_MOVE_OUT_*)`), slides out, then its END handler calls
   `ov->move_End_proc` = `mSM_return_func` (`m_submenu_ovl.c:2210-2246`):
   * if `menu_info->pre_menu_type != NONE` → pop: `sm->menu_type = pre_menu_type` and
     `mSM_set_before_menu_proc` re-installs the previous overlay's move/draw func and sets
     `current_menu_type` back.
   * else (bottom of stack) → destruct ALL loaded overlays (`dt_proc` for each in `segment.dlftbl_loaded_tbl`),
     `process_status = END`.
8. `mSM_move_End` (`m_submenu.c:388-416`) → `process_status = WAIT`, `menu_type = NONE`, `open_flag = FALSE`,
   `wait_timer = 2`, `start_refuse_timer = 1`.

**Detecting "menu opened/closed":**
```c
static int s_prev_open, s_prev_focus;
int open  = (sm->process_status == mSM_PROCESS_PLAY && sm->overlay != NULL);
int focus = open ? sm->current_menu_type : mSM_OVL_NONE;   /* NONE on the very first PLAY frame until set */
if (focus != s_prev_focus) { /* announce focus change: opened / returned to / closed */ }
```
`current_menu_type` is valid after the first PLAY frame (mSM_menu_ovl_init runs in move). The submenu stack
can be walked with `ov->menu_info[t].pre_menu_type` (down) / `.next_menu_type` (up).

### 1.4 `Submenu_Overlay_c` — `include/m_submenu_ovl.h`

```c
enum {
    mSM_OVL_PROC_MOVE,  // 0 sliding in/out (position animating)
    mSM_OVL_PROC_PLAY,  // 1 interactive
    mSM_OVL_PROC_WAIT,  // 2 another overlay is on top (this one paused)
    mSM_OVL_PROC_OBEY,  // 3 slaved to the overlay on top (follows its position)
    mSM_OVL_PROC_END,   // 4 closing; next move calls move_End_proc

    mSM_OVL_PROC_NUM
};

#define mSM_OVL_FLAG_NONE (0)
#define mSM_OVL_FLAG_0 (1 << 0)
#define mSM_OVL_FLAG_USE_ITEM (1 << 1)
#define mSM_OVL_FLAG_USE_TAG (1 << 2)
#define mSM_OVL_FLAG_USE_HAND (1 << 3)
#define mSM_OVL_FLAG_USE_HANIWA_PORTRAIT (1 << 4)

typedef struct submenu_menu_info_s {
    int menu_type;
    int proc_status;

    int pre_menu_type;
    SUBMENU_PROC pre_move_func;
    SUBMENU_GAME_PROC pre_draw_func;

    int next_menu_type;

    f32 position[2];
    f32 speed[2];

    char* _28;
    int open_flag;

    int next_proc_status;
    s16 move_drt;
    s16 move_flag;

    int data0;
    int data1;
    void* data2;
    int data3;
} mSM_MenuInfo_c;

typedef struct submenu_control_s {
    SUBMENU_PROC menu_move_func;
    SUBMENU_GAME_PROC menu_draw_func;

    mSM_HAND_MOVE_FUNC hand_move_func;
    mSM_HAND_DRAW_FUNC hand_draw_func;

    mSM_TAG_MOVE_FUNC tag_move_func;
    mSM_TAG_DRAW_FUNC tag_draw_func;

    int stick_release;
    u32 trigger;
    u32 last_trigger;
    s16 repeat_timer;
    s16 texture_movement_angle;
    f32 texture_pos[2];
    int animation_flag;
} mSM_Control_c;

/* sizeof(struct submenu_overlay_s) == 0xA04 */
struct submenu_overlay_s {
    /* TODO: finish */
    /* 0x000 */ mSM_Segment_c segment;
    /* 0x054 */ mSM_MenuInfo_c menu_info[mSM_OVL_NUM];
    /* 0x90C */ mSM_Control_c menu_control;
    /* 0x940 */ mSM_RETURN_FUNC_PROC return_func_proc;
    /* 0x944 */ mSM_MOVE_MOVE_PROC move_Move_proc;
    /* 0x948 */ mSM_MOVE_END_PROC move_End_proc;
    /* 0x94C */ mSM_MOVE_CHG_BASE_PROC move_chg_base_proc;
    /* 0x950 */ mSM_SET_CHAR_MATRIX_PROC set_char_matrix_proc;
    /* 0x954 */ mSM_CBUF_COPY_PROC cbuf_copy_proc;
    /* 0x958 */ mSM_SET_DRAWMODE_PROC set_drawMode_proc;
    /* 0x95C */ mSM_DRAW_ITEM_PROC draw_item_proc;
    /* 0x960 */ mSM_DRAW_MAIL_PROC draw_mail_proc;
    /* 0x964 */ mSM_SETUP_VIEW_PROC setup_view_proc;
    /* 0x968 */ void* unused_func_968;
    /* 0x96C */ mSM_CHANGE_VIEW_PROC change_view_proc;
    /* 0x970 */ void* _970;
    /* 0x974 */ void* _974;
    /* 0x978 */ void* _978;
    /* 0x97C */ mTG_Ovl_c* tag_ovl;
    /* 0x980 */ mHD_Ovl_c* hand_ovl;
    /* 0x984 */ mHP_Ovl_c* hanwiaPortrait_ovl;
    /* 0x988 */ mIV_Ovl_c* inventory_ovl;
    /* 0x98C */ mED_Ovl_c* editor_ovl;
    /* 0x990 */ mBD_Ovl_c* board_ovl;
    /* 0x994 */ mAD_Ovl_c* address_ovl;
    /* 0x998 */ mMB_Ovl_c* mailbox_ovl;
    /* 0x99C */ mHW_Ovl_c* haniwa_ovl;
    /* 0x9A0 */ mTI_Ovl_c* timeIn_ovl;
    /* 0x9A4 */ mEE_Ovl_c* editEndChk_ovl;
    /* 0x9A8 */ mWR_Ovl_c* warning_ovl;
    /* 0x9AC */ mRP_Ovl_c* repay_ovl;
    /* 0x9B0 */ mMS_Ovl_c* mscore_ovl;
    /* 0x9B4 */ mMP_Ovl_c* map_ovl;
    /* 0x9B8 */ mNT_Ovl_c* notice_ovl;
    /* 0x9BC */ mBR_Ovl_c* birthday_ovl;
    /* 0x9C0 */ mCM_Ovl_c* cpmail_ovl;
    /* 0x9C4 */ mCW_Ovl_c* cpwarning_ovl;
    /* 0x9C8 */ mCE_Ovl_c* cpedit_ovl;
    /* 0x9CC */ mCL_Ovl_c* catalog_ovl;
    /* 0x9D0 */ mMU_Ovl_c* music_ovl;
    /* 0x9D4 */ mBN_Ovl_c* bank_ovl;
    /* 0x9D8 */ mNW_Ovl_c* needlework_ovl;
    /* 0x9DC */ mCO_Ovl_c* cporiginal_ovl;
    /* 0x9E0 */ mDE_Ovl_c* design_ovl;
    /* 0x9E4 */ mGB_Ovl_c* gba_ovl;
    /* 0x9E8 */ mDI_Ovl_c* diary_ovl;
    /* 0x9EC */ mCD_Ovl_c* calendar_ovl;
    /* 0x9F0 */ mPM_Ovl_c* passwordMake_ovl;
    /* 0x9F4 */ mPC_Ovl_c* passwordChk_ovl;
    /* 0x9F8 */ u8 hboard_exists;
    /* 0x9F9 */ u8 le_exists;
    /* 0x9FA */ u8 _9FA;
    /* 0x9FB */ u8 _9FB;
    /* 0x9FC */ int _9FC;
    /* 0xA00 */ Mtx* projection_matrix;
};
```
* `ovl_base` is `static` in `src/game/m_submenu_ovl.c:44`; reach it only via `sm->overlay`.
* Each sub-overlay is also a file-static singleton (`inv_ovl_data` m_inventory_ovl.c:68, `tag_ovl_data`
  m_tag_ovl.c:49, `hand_ovl_data` m_hand_ovl.c:16, `wr_ovl_data` m_warning_ovl.c:474, `ti_ovl_data`
  m_timeIn_ovl.c:7) — always go through `ov->xxx_ovl` and NULL-check.

### 1.5 Program table and helper flags — `src/game/m_submenu_ovl.c`

* `mSM_program_dlftbl[]` (`:1617-1928`) indexed by `mSM_OVL_*` (entry 0 duplicates inventory). Each has
  `ct_proc/dt_proc/set_proc` (e.g. `mIV_inventory_ovl_construct/destruct/set_proc`).
* Helper overlays loaded alongside (`mSM_set_other_seg`, `:1989-2037`), `flg_table[current_menu_type]`:
  * INVENTORY (1): USE_ITEM|USE_TAG|USE_HAND
  * HBOARD (2): HANIWA_PORTRAIT
  * MAILBOX (11): ITEM|TAG|HAND
  * HANIWA (14): ITEM|TAG|HAND|HANIWA_PORTRAIT
  * CPMAIL (17): ITEM|TAG|HAND
  * CPEDIT (19): TAG|HAND
  * CATALOG (20): TAG|HAND
  * MUSIC (21): ITEM|TAG|HAND
  * NEEDLEWORK (23): TAG|HAND
  * everything else: none
  → The tag (cursor/action popup) + hand system is SHARED by inventory, mailbox, haniwa, cpmail, cpedit,
  catalog, music, needlework (and cporiginal/gba via needlework). One generic cursor reader covers all.

### 1.6 Menu input (`mSM_make_trigger_data`, `m_submenu_ovl.c:2139-2174`)
`ov->menu_control.trigger` = new presses + held C-stick bits, with auto-repeat (25 ticks initial, then every 3).
Main stick (move_pR > 0.5) is folded into C-stick bits; with `PC_ENHANCEMENTS` the D-pad is folded in too.
Keyboard defaults (`pc/src/pc_keybindings.c:6-31`): A=Space, B=LShift, X=X, Y=Y, Start=Enter, L=Q, R=E,
stick=WASD, C-stick=arrows, D-pad=IJKL. So arrows/WASD/IJKL all move the inventory cursor.

Inventory/tag button meanings (`mTG_move_base`, m_tag_ovl.c:7687-7703):
* B / Start / Y: cancel → close inventory if hand empty, else return held item (`mTG_move_cancel` :7489)
* A: decide → open action popup for the slot, or drop the held item here (`mTG_move_decide` :7544)
* L: quick grab / quick drop without popup (`mTG_move_catch` :7617) — NORMAL/EXCHANGE inventory, mailbox, etc.
* R: switch page Inventory → Fish → Insects → Inventory (`mTG_move_change` :7641; NORMAL mode, empty hand)
* X: toggle multi-select mark on the slot (`mTG_mark_proc` :7455)
* directions: move cursor (`mTG_move_move` :7676 → `mTG_move_cursol_base` :6564)

---------------------------------------------------------------------------------------------------

## 2. Inventory screen

### 2.1 Player inventory storage — `include/m_private.h`

```c
#define mPr_WALLET_MAX 99999
#define mPr_POCKETS_SLOT_COUNT 15
#define mPr_INVENTORY_MAIL_COUNT 10

enum {
    mPr_ITEM_COND_NORMAL,   // 0
    mPr_ITEM_COND_PRESENT,  // 1 wrapped present
    mPr_ITEM_COND_QUEST,    // 2 someone else's belonging (delivery quest)

    mPr_ITEM_COND_NUM
};

#define mPr_GET_ITEM_COND(all_cond, slot_no) (((all_cond) >> (((u32)(slot_no)) << 1)) & mPr_ITEM_COND_NUM)
#define mPr_SET_ITEM_COND(all_cond, slot_no, cond) \
    (((all_cond) & ~((u32)mPr_ITEM_COND_NUM << ((u32)(slot_no) << 1))) | ((u32)(cond) << ((u32)(slot_no) << 1)))

struct private_s {
    /* 0x0000 */ PersonalID_c player_ID;      /* player's id info */
    ...
    /* 0x0068 */ struct {
        /* 0x0068 */ mActor_name_t pockets[mPr_POCKETS_SLOT_COUNT]; /* items in inventory */
        /* 0x0086 */ u8 lotto_ticket_expiry_month;
        /* 0x0087 */ u8 lotto_ticket_mail_storage;
        /* 0x0088 */ u32 item_conditions; /* bitfield (15 values), 2 bits per pocket slot */
        /* 0x008C */ u32 wallet;
        /* 0x0090 */ u32 loan;
    } inventory;

    /* 0x0094 */ mQst_delivery_c deliveries[mPr_DELIVERY_QUEST_NUM]; /* delivery quests */
    /* 0x02EC */ mQst_errand_c errands[mPr_ERRAND_QUEST_NUM];        /* errand quests */

    /* 0x04A4 */ mActor_name_t equipment; /* equipped item */

    /* 0x04A6 */ Mail_hs_c saved_mail_header;
    /* 0x04E0 */ Mail_c mail[mPr_INVENTORY_MAIL_COUNT]; /* letters in inventory */
    /* 0x1084 */ mActor_name_t backgound_texture;       /* inventory background shirt item id */
    ...
    /* 0x1088 */ mPr_cloth_c cloth;          /* typedef struct { u16 idx; mActor_name_t item; } mPr_cloth_c; */
    ...
    /* 0x1108 */ u32 furniture_collected_bitfield[43];   /* also tracks fish/insect "caught" */
    ...
    /* 0x122C */ u32 bank_account;
    /* 0x1240 */ mNW_original_design_c my_org[mPr_ORIGINAL_DESIGN_COUNT]; /* Able Sisters' designs */
    ...
};
```
Accessors (`include/m_common_data.h:341-379`):
```c
#define Common_Get(name) (common_data.name)
#define Save_Get(name) (Common_Get(save.save.name))
#define Now_Private (Common_Get(now_private))          /* Private_c* */
#define NowPrivate_GetItemCond(i) mPr_GET_ITEM_COND(Now_Private->inventory.item_conditions, i)
```
`Common_Get(field_type)` (`m_common_data.h:192`, values `mFI_FIELDTYPE2_FG=0, PLAYER_ROOM=1, NPC_ROOM=2, ROOM=3`,
`include/m_field_info.h:67-72`) decides which action set the popup offers (outdoors vs your house vs others).

Useful helpers: `mPr_GetPossessionItemIdx(Now_Private, EMPTY_NO)` → first free slot or -1;
`mPr_GetPossessionItemSum(Now_Private, EMPTY_NO)` → number of free slots; `mMl_check_not_used_mail(Mail_c*)`
→ TRUE when a letter slot is empty; `mMl_count_use_mail_space(Now_Private->mail, 10)`.

### 2.2 `mIV_Ovl_c` — `include/m_inventory_ovl.h`

```c
#define mIV_PLAYER_JOINT_NUM (mPlayer_JOINT_NUM + 1)
#define mIV_ITEM_JOINT_NUM 8
#define mIV_PLAYER_EFFECT_NUM 20
#define mIV_COLLECT_NUM 40
#define mIV_ITEM_COLUMNS 5
#define mIV_ITEM_ROWS 3
#define mIV_MAIL_COLUMNS 2
#define mIV_MAIL_ROWS 5

enum {
    mIV_ITEM_SCALE_TYPE_NONE,
    mIV_ITEM_SCALE_TYPE_SHRINK,
    mIV_ITEM_SCALE_TYPE_GROW,
    mIV_ITEM_SCALE_TYPE_GROW_FAST,
    mIV_ITEM_SCALE_TYPE_GROW_FASTEST,
    mIV_ITEM_SCALE_TYPE_PRESENT,

    mIV_ITEM_SCALE_TYPE_NUM
};

enum {
    mIV_PAGE_FISH_COLLECTION,   // 0
    mIV_PAGE_INVENTORY,         // 1
    mIV_PAGE_INSECT_COLLECTION, // 2

    mIV_PAGE_NUM
};

enum {
    mIV_ANIM_WALK,
    mIV_ANIM_CATCH,
    mIV_ANIM_CHANGE,
    mIV_ANIM_EAT,

    mIV_ANIM_NUM
};

typedef mActor_name_t (*mIV_SET_COLLECT_ITEMNO_PROC)(int, int);

/* sizeof (struct inventory_ovl_s) == 0x5EC */
struct inventory_ovl_s {
    cKF_SkeletonInfo_R_c player_main_keyframe;
    cKF_SkeletonInfo_R_c player_com_keyframe;
    s_xyz player_work[mIV_PLAYER_JOINT_NUM];
    s_xyz player_morph[mIV_PLAYER_JOINT_NUM];

    cKF_SkeletonInfo_R_c item_keyframe;
    s_xyz item_work[mIV_ITEM_JOINT_NUM];
    s_xyz item_morph[mIV_ITEM_JOINT_NUM];

    MtxF item_mtx;
    MtxF food_mtx;

    u8 _374[0x3BC - 0x374];

    u16 selectable_item_bitfield;   /* bit i = pocket slot i can be chosen in this mode */
    u16 selectable_mail_bitfield;   /* bit i = letter slot i can be chosen */

    u32 disp_money;                 /* animated wallet display value */
    int disp_money_chg_step;

    xyz_t shovel_pos;
    xyz_t release_pos;
    u8 shovel_flag;                 /* TRUE: "Bury"/"Plant" via shovel available */
    u8 release_flag;                /* TRUE: water nearby → fish get "Release" */

    u8 food_idx;
    u8 item_scale_type[mPr_POCKETS_SLOT_COUNT];
    u8 page_order[mIV_PAGE_NUM];    /* page_order[0] = page currently in front */
    u8 next_page_id;
    s16 page_move_timer;            /* != 0 while the page flip animation runs (40 → 0) */
    s16 remove_timer;               /* != 0 while throw-away/present-open animation runs */
    mIV_pl_eff_c pl_eff[mIV_PLAYER_EFFECT_NUM];
    mIV_SET_COLLECT_ITEMNO_PROC set_collect_itemNo_proc;
    u16 item_mark_bitfield;         /* X-button multi-select on pockets */
    u16 mail_mark_bitfield2;        /* X-button multi-select on letters */
    s16 mail_mark_flag;
    u8 _5E6[2];
    u16 mail_mark_bitfield;
    u8 original_flag;
    u8 wc_flag;
};
```
(comments on fields are mine; struct verbatim.)

### 2.3 Screen layout (inventory page) and the cursor tables

Cursor tables (`mTG_table_data`, `src/game/m_tag_ovl.c:124-152`) — `{col_num,row_num,col_x[],row_y[]}`, screen
coords are 2D with origin at the menu centre (+y up). Inventory page uses:

| table (value) | cols×rows | x positions | y positions | meaning / data source |
|---|---|---|---|---|
| `mTG_TABLE_ITEM` (0) | 5×3 | -77,-53,-29,-5,19 | -10,-34,-58 | pockets, `Now_Private->inventory.pockets[col+row*5]` (lower-left grid) |
| `mTG_TABLE_MAIL` (1) | 2×5 | 55,79 | 38,14,-10,-34,-58 | letters, `Now_Private->mail[col+row*2]` (right column pair) |
| `mTG_TABLE_MONEY` (2) | 1×1 | 19 | 18 | wallet (above right end of item grid) |
| `mTG_TABLE_PLAYER` (3) | 1×1 | -59 | 63 | player figure (top-left). Popup shows `Now_Private->equipment`. Dropping a shirt here = wear, fruit = eat, tool = equip |
| `mTG_TABLE_BG` (4) | 1×1 | 19 | -90 | inventory background (below col 4). Only reachable while holding a shirt; sets `Now_Private->backgound_texture` |
| `mTG_TABLE_COLLECT` (7) | 8×5 | -89..81 | 42..-54 | fish / insect collection page (40 cells) |
| `mTG_TABLE_WCHANGE` (8) | 1×3 | 105 | 37,0,-37 | page tabs at the far right: row 0 = Fish page, row 1 = Inventory, row 2 = Insects (row == `mIV_PAGE_*`) |
| `mTG_TABLE_INVENTORY_WC_ORG` (19) | 1×1 | -105 | 0 | far-left tab: opens Able Sisters design list (`mSM_OVL_NEEDLEWORK`, `mNW_OPEN_INV`) |

Full table enum (`include/m_tag_ovl.h:148-178`):
```c
enum {
    mTG_TABLE_ITEM,             // 0
    mTG_TABLE_MAIL,             // 1
    mTG_TABLE_MONEY,            // 2
    mTG_TABLE_PLAYER,           // 3
    mTG_TABLE_BG,               // 4
    mTG_TABLE_MBOX,             // 5  mailbox contents (2x5)  Common_Get(now_home)->mailbox[idx]
    mTG_TABLE_HANIWA,           // 6  gyroid storage (4x1)    Save_Get(homes[data1]).haniwa.items[idx].item
    mTG_TABLE_COLLECT,          // 7
    mTG_TABLE_WCHANGE,          // 8
    mTG_TABLE_CPMAIL,           // 9  memory-card letters (4x5)
    mTG_TABLE_CPMAIL_WC,        // 10 memory-card folder tabs (1x8)
    mTG_TABLE_CPMAIL_TI,        // 11 folder title (1x1)
    mTG_TABLE_CPEDIT,           // 12
    mTG_TABLE_CPEDIT_END,       // 13
    mTG_TABLE_CATALOG,          // 14 catalog list (1x7)
    mTG_TABLE_CATALOG_WC,       // 15 catalog tabs (1x9)
    mTG_TABLE_MUSIC_MAIN,       // 16 music box (11x5)
    mTG_TABLE_NEEDLEWORK,       // 17 designs (2x4)
    mTG_TABLE_CPORIGINAL,       // 18 (3x4)
    mTG_TABLE_INVENTORY_WC_ORG, // 19
    mTG_TABLE_CPORIGINAL_NW,    // 20 (2x4)
    mTG_TABLE_CPORIGINAL_WC,    // 21 (1x8)
    mTG_TABLE_CPORIGINAL_TI,    // 22
    mTG_TABLE_GBA,              // 23 (4x2)
    mTG_TABLE_GBA_NW,           // 24 (2x4)
    mTG_TABLE_CARD,             // 25
    mTG_TABLE_CARD_NW,          // 26 (2x4)

    mTG_TABLE_NUM
};
```

**Slot index** (`mTG_get_table_idx`, m_tag_ovl.c:1448-1456): `idx = tag->tag_col + tag->tag_row * mTG_table_data[tag->table].col_num`.
`mTG_table_data` is static; hard-code col counts: ITEM 5, MAIL 2, MONEY/PLAYER/BG/WCHANGE/WC_ORG 1, MBOX 2,
HANIWA 4, COLLECT 8, CPMAIL 4, CATALOG 1, MUSIC_MAIN 11, NEEDLEWORK 2, CPORIGINAL 3 (others in the table above).
Or use the exported function pointer: `ov->tag_ovl->get_table_idx_proc(tag)` (= `mTG_get_table_idx`).

**Cursor movement between tables** (only in `mSM_IV_OPEN_NORMAL`/`EXCHANGE` or needlework-INV;
`mTG_move_cursol_between_table_inventory`, m_tag_ovl.c:6543-6562; directional helpers 6043-6251). Within a table
it just clamps (`mTG_move_cursol_base_left/right/upper/lower` 5949-5999). At an edge:
* ITEM: ←(col 0) → WC_ORG tab (only if hand empty). →(col 4) → MAIL col 0, row+2 (if held item may go on a
  letter). ↑(row 0): holding money → MONEY; holding shirt/fruit/tool/turnips → PLAYER; else col<2 → PLAYER,
  col≥2 → MONEY (each only if allowed by `mTG_move_check_hand_item`). ↓(row 2, col 4) → BG (only while holding a shirt).
* MAIL: ←(col 0, not holding a letter): row<2 & MONEY allowed → MONEY, else ITEM col 4 row-2 (≥0). →(col 1,
  hand empty) → WCHANGE row (row+1)>>1.
* MONEY: ← PLAYER, → MAIL row 1, ↓ ITEM col 4.
* PLAYER: → MONEY, ↓ ITEM, ← WC_ORG (hand empty).
* WCHANGE: ← (inventory page) MAIL col 1 / (collection page) COLLECT col 7; → (inventory page) WC_ORG (wraps) /
  COLLECT. WC_ORG: → ITEM row 0, ← WCHANGE row 1 (wrap).
* COLLECT: ← from col 0 / → from col 7 → WCHANGE.
* In all other open modes the cursor is confined to its starting table (ITEM, or MAIL for SEND_MAIL).
When a move succeeds the game calls `mTG_init_tag_data_item_win` and plays `NA_SE_CURSOL` (m_tag_ovl.c:7680-7683).

**Initial cursor**: `mIV_move_Play` first frame (m_inventory_ovl.c:1242-1300) puts the cursor on the first
selectable slot (`selectable_item_bitfield`, or `selectable_mail_bitfield` for SEND_MAIL) via
`tag_ovl->chg_tag_func_proc(sm, mTG_TABLE_ITEM|MAIL, mTG_TYPE_NONE, idx, 0, 0)` and sets
`menu_info->open_flag = TRUE`. QUEST mode immediately also opens the `mTG_TYPE_QUEST_ITEM` popup on `data1`'s slot.

### 2.4 Inventory overlay state machine
`mIV_inventory_ovl_move` (m_inventory_ovl.c:1403-1479) dispatches on `menu_info[mSM_OVL_INVENTORY].proc_status`:
MOVE (slide), PLAY (`mIV_move_Play` :1237 → page flip or `menu_control.tag_move_func` = `mTG_move_func`),
WAIT (`mIV_move_Wait` :1331, another overlay on top), OBEY (`mIV_move_Obey` :1374, e.g. mailbox/haniwa/cpmail on
top drive it), END (`mIV_move_End` → `move_End_proc`).

Page flipping: `mTG_select_tag_decide_wchange` (m_tag_ovl.c:7014-7026) sets `inv_ovl->next_page_id = tag_row`,
`page_move_timer = 40`, `NA_SE_41C`. At timer 20 `page_order[]` rotates; current page = `inv_ovl->page_order[0]`.
R button: `mTG_move_change` (7641-7674) cycles Inventory→Fish→Insect→Inventory.

### 2.5 Collection pages
`mIV_set_collect_itemNo(int idx, int page)` (m_inventory_ovl.c:113-133) — static, but exported through
`inv_ovl->set_collect_itemNo_proc(idx, page)`. Returns the fish/insect item if caught, else `EMPTY_NO`.
Order tables `mIV_fish_collect_list` / `mIV_insect_collect_list` (m_inventory_ovl.c:74-94, 8 per row × 5 rows):
fish: Crucian Carp, Brook Trout, Carp, Koi, Barbel Steed, Dace, Catfish, Giant Catfish / Pale Chub, Bitterling,
Loach, Bluegill, Small Bass, Bass, Large Bass, Giant Snakehead / Eel, Freshwater Goby, Pond Smelt, Sweetfish,
Cherry Salmon, Rainbow Trout, Large Char, Stringfish / Salmon, Goldfish, Popeyed Goldfish, Guppy, Angelfish,
Piranha, Arowana, Coelacanth / Crawfish, Frog, Killifish, Jellyfish, Sea Bass, Red Snapper, Barred Knifejaw, Arapaima.
insects: Common/Yellow/Tiger/Purple Butterfly, Brown/Robust/Walker/Evening Cicada / Red/Common/Darner/Banded
Dragonfly, Cricket, Grasshopper, Pine Cricket, Bell Cricket / Ladybug, Spotted Ladybug, Mantis, Long Locust,
Migratory Locust, Cockroach, Bee, Firefly / Drone Beetle, Longhorn Beetle, Jewel Beetle, Dynastid Beetle, Flat
Stag Beetle, Saw Stag Beetle, Mountain Beetle, Giant Beetle / Pond Skater, Ant, Pill Bug, Mosquito, Mole Cricket,
Spider, Snail, Bagworm. Also `mSM_COLLECT_FISH_GET(idx)` / `mSM_COLLECT_INSECT_GET(idx)` (m_submenu.c:21-103).
A on a collection cell does nothing (`mTG_select_tag_decide_collect` returns NONE).

### 2.6 What a cursor position means (data lookup)
Mirror of `mTG_init_tag_data_set_itemNo` (m_tag_ovl.c:2027-2055):
```c
switch (ov->tag_ovl->tags[0].table) {
case mTG_TABLE_ITEM:    item = Now_Private->inventory.pockets[idx];
                        cond = mPr_GET_ITEM_COND(Now_Private->inventory.item_conditions, idx); break;
case mTG_TABLE_PLAYER:  item = Now_Private->equipment; break;
case mTG_TABLE_HANIWA:  item = Save_Get(homes[ov->menu_info[mSM_OVL_HANIWA].data1]).haniwa.items[idx].item; break;
case mTG_TABLE_COLLECT: item = inv->set_collect_itemNo_proc(idx, inv->page_order[0]); break;
case mTG_TABLE_MAIL: case mTG_TABLE_MBOX: case mTG_TABLE_CPMAIL:
                        mail = ov->tag_ovl->get_mail_pointer_proc(sm, NULL); break; /* Now_Private->mail[idx],
                           Common_Get(now_home)->mailbox[idx], or cpmail_ovl->card_mail->mail[page][idx] */
default:                item = EMPTY_NO;  /* MONEY, BG, WCHANGE, WC_ORG: no popup; speak your own text */
}
```
For MONEY speak `Now_Private->inventory.wallet` (or `inv->disp_money`); BG → name of
`Now_Private->backgound_texture`; WCHANGE → "Fish page / Items page / Insect page" by `tag_row`; WC_ORG → "Designs".
Worn shirt (not a cursor target but worth an info hotkey): `Now_Private->cloth.item`.
Unselectable (dimmed) in the current mode: `!(inv->selectable_item_bitfield & (1<<idx))` (mail:
`selectable_mail_bitfield`) — A gives the error buzzer (`mTG_check_move_proc` m_tag_ovl.c:7427-7453; also
`mNT_check_unknown(item)` items can't be selected). Marked (X): `inv->item_mark_bitfield & (1<<idx)` /
`inv->mail_mark_bitfield2 & (1<<idx)`.

### 2.7 The game's own popup text (free, game-accurate)
`mTG_init_tag_data_item_win` (m_tag_ovl.c:2179-2212) runs whenever the cursor moves/after a drop and writes
into `tags[0]`:
* clears `str0/str1/str2` to spaces (35 bytes each, `mTG_TAG_SEL_STRING_LEN`), sets `arrow_dir`:
  `arrow_dir == 0` → no popup (empty slot / money / etc.).
* item (`mTG_init_tag_data_item_win_sub_mail_item` 1878-2002): `str0` = "Present" if cond == PRESENT;
  own umbrella design (`ITM_MY_ORG_UMBRELLA0..7`) → `Now_Private->my_org[n].name`; else `mIN_copy_name_str`.
  Quest items (cond QUEST): `str2_type = mTG_QSTR_TYPE_ITEM`, `str2 = "Delivery for"`, `str0 = <recipient>`,
  `str1 = "from" + <sender>` (from `mQst_GetToFromName`).
* letters: `str2` = "Letter to" (or "fortune" for omikuji), `str0` = recipient name, `str1` = "from" + sender
  (`str_title1 = "from\xD3"`), names wrapped in a 6-byte colour control sequence (§4.5).
* catalog tabs / folder names / design names for other tables.
Draw order for 3-line popups: `str2, str0, str1` (omikuji: `str0, str2, str1`) (`mTG_set_questItemInfo` 8591).
So a reader can simply speak `tags[0].str*` after decoding — but compute it yourself for the extra info
(quantity, category, price, slot number).

---------------------------------------------------------------------------------------------------

## 3. Tag overlay (cursor + action popup)

### 3.1 Structs — `include/m_tag_ovl.h`

```c
#define mTG_TAG_NUM 4
#define mTG_TAG_STR_LEN 16
#define mTG_TAG_SEL_STRING_LEN 35

#define mTG_RETURN_CLOSE 0
#define mTG_RETURN_KEEP 1

/* sizeof(mTG_tag_c) == 0xB4 */
typedef struct tag_s {
    u8 type;          /* mTG_TYPE_*; tags[0] is always mTG_TYPE_NONE (= the item-name cursor popup) */
    u8 arrow_dir;     /* tags[0]: 0 = no name popup shown */
    u8 str2_type;     /* mTG_QSTR_TYPE_* (local enum in m_tag_ovl.c:32-47) */
    u8 flags;
    f32 _04[2];
    f32 base_pos[2];
    f32 body_scale[2];
    f32 arrow_scale[2];
    f32 body_ofs[2];
    f32 text_ofs[2];
    f32 _34;
    int table;        /* mTG_TABLE_* */
    int tag_col;      /* tags[0]: cursor column. HANIWA_PRICE: selected digit */
    int tag_row;      /* tags[0]: cursor row.  tags[1..3]: highlighted option index */
    f32 scale;        /* open animation 0..1; select input only accepted at 1.0 */
    u8 str0[mTG_TAG_SEL_STRING_LEN];
    u8 str1[mTG_TAG_SEL_STRING_LEN];
    u8 str2[mTG_TAG_SEL_STRING_LEN];
    u8 _B1[0xB4 - 0xB1];
} mTG_tag_c;

/* sizeof(mTG_Ovl_c) == 0x3C8 */
struct tag_ovl_s {
    /* 0x000 */ int sel_tag_idx;   /* -1 inactive, 0 = cursor mode, 1..3 = depth of open action popups */
    /* 0x004 */ int ret_tag_idx;   /* < sel_tag_idx while popups are closing (animating back) */
    /* 0x008 */ mTG_tag_c tags[mTG_TAG_NUM];
    /* 0x2D8 */ mTG_SET_HAND_POS_PROC set_hand_pos_proc;
    /* 0x2DC */ mTG_EXCHANGE_PROC exchange_proc;
    /* 0x2E0 */ mTG_INIT_TAG_DATA_ITEM_WIN_PROC init_tag_data_item_win_proc;
    /* 0x2E4 */ mTG_CHG_TAG_FUNC_PROC chg_tag_func_proc;
    /* 0x2E8 */ mTG_GET_MAIL_POINTER_PROC get_mail_pointer_proc;
    /* 0x2EC */ mTG_GET_TABLE_IDX_PROC get_table_idx_proc;
    /* 0x2F0 */ s16 item_name_wait_time;
    /* 0x2F4 */ mTG_cpmail_mark_pos_c _2F4[4];
    /* 0x324 */ mTG_cpmail_mark_c cpmail_mark[1];
    /* 0x370 */ f32 _370;
    /* 0x374 */ u16 nw_gba_flags;
    /* 0x376 */ u16 _02;
    /* 0x378 */ mTG_cporiginal_mark_entry_c original_entries[mTG_ORG_TYPE_NUM];
    /* 0x390 */ mTG_mark_original_c original_mark;
    f32 item_name_wait_accum;
};
```
(field comments mine). Local (in m_tag_ovl.c, not exported):
```c
typedef struct tag_word_s {
    u8 str[mTG_TAG_STR_LEN];
    mSM_MOVE_PROC move_proc;
} mTG_tag_word_c;

typedef struct tag_data_s {
    mTG_tag_word_c** words; /* array of words for each line */
    int lines;              /* # of lines */
} mTG_tag_data_c;
```

### 3.2 `mTG_TYPE_*` (popup kinds) with values — `include/m_tag_ovl.h:65-146`
```
0 NONE                  1 FIELD_DEFAULT         2 FIELD_DEFAULT_BURY    3 FIELD_LETTER
4 FIELD_LETTER_BURY     5 FIELD_HUKUBUKURO      6 FIELD_HUKUBUKURO_BURY 7 FIELD_RELEASE
8 CATCH_ITEM            9 FIELD_PLANT           10 FIELD_PLANT_JOB      11 PRESENT_ITEM
12 ROOM_DEFAULT         13 ROOM_WALL            14 ROOM_CARPET          15 ROOM_LETTER
16 ROOM_HUKUBUKURO      17 OTHER_LETTER         18 OTHER_HUKUBUKURO     19 DEF_RMAIL
20 ROOM_RMAIL           21 DEF_RMAIL_PRE        22 DEF_SMAIL            23 ROOM_SMAIL
24 DEF_SMAIL_PRE        25 DUMP_MAIL            26 MONEY_SACK           27 QUEST_ITEM
28 SELL_ITEM            29 GIVE_ITEM            30 SEND_MAIL            31 FIELD_TICKET
32 FIELD_TICKET_BURY    33 ROOM_TICKET          34 CATCH_TICKET         35 PUTIN_ITEM
36 SHRINE_ITEM          37 HANIWA_ITEM          38 HANIWA_PUT_ITEM      39 HANIWA_PRICE
40 HANIWA_GET_ITEM      41 ORDER_ITEM           42 CP_DELETE            43 CP_DELETE2
44 FIELD_MAIL_MARK      45 DUMP_MAIL_MARK_CONF  46 FIELD_MAIL_MARK2     47 CPACK_MAIL_MARK
48 SELL_ALL_ITEM        49 MUSIC_SELECT         50 MUSIC_SELECT_MANY    51 FIELD_WISP
52 CATCH_WISP           53 TAG_HAND_OVER_CURATOR 54 TAG_NW_SELECT       55 TAG_NW_MY_ROOM
56 TAG_NW_OT_ROOM       57 TAG_NW_UG_ROOM       58 TAG_NW_MR_SEL_STICK  59 TAG_NW_OR_SEL_STICK
60 TAG_NW_SEL_PUT       61 TAG_NW_SEL_STK_PATTERN 62 TAG_REMOVE         63 TAG_PUT_ALL
64 TAG_PUT_CHK          65 FIELD_LETTERS        66 FIELD_LETTERS_BURY   67 ROOM_LETTERS
68 OTHER_LETTERS        69 CHANGE_ORIGINAL      70 TAISOU_CARD          71 DUMP_ITEM
72 FIELD_SIGN           73 FIELD_BALLOON        74 TAG_NW_SELECT_CHANGE 75 TAG_NW_SELECT_PUT
76 (76, unused)         77 TAG_PASSWORD_ITEM    78 NUM
```
(all prefixed `mTG_TYPE_`).

### 3.3 Popup life-cycle and how options are chosen
* Opening: A on a slot → `mTG_move_decide` (m_tag_ovl.c:7544-7615) → `decide_proc[tag->table]` returns a
  type → `mTG_chg_tag_func(sm, table, type, 0, x, y)` (2497-2511) → `sel_tag_idx++` (max 3),
  `ret_tag_idx = sel_tag_idx`, `mTG_init_tag_data` (2455-2495) sets `tags[sel].type/table/tag_col=0/tag_row=0/scale=0`.
  SFX `NA_SE_32`. Nested popups (e.g. "Throw Away" → "Yes/Quit") use `mTG_chg_tag_func2` (2513) → sel 2, 3.
* Choosing the type for a pocket item: `mTG_select_tag_decide_item` (6794-6840): by open mode:
  NORMAL → `mTG_select_tag_decide_item_normal` (6620-6792); SELL → SELL_ITEM (or SELL_ALL_ITEM if the slot is
  X-marked); GIVE → GIVE_ITEM; TAKE → QUEST_ITEM; SHRINE → SHRINE_ITEM; PUTIN_FTR/MINIDISK → PUTIN_ITEM;
  CURATOR → TAG_HAND_OVER_CURATOR; PASSWORD → TAG_PASSWORD_ITEM; other overlays (mailbox/haniwa…) → CATCH_ITEM.
  `decide_item_normal` logic: X-marked → TAG_PUT_ALL; cond PRESENT → PRESENT_ITEM; cond QUEST → CATCH_ITEM;
  signboard outdoors → FIELD_SIGN; exercise card / knife&fork → TAISOU_CARD; furniture → per-field "CLOTH"
  column (outdoors FIELD_DEFAULT, own room ROOM_DEFAULT, other rooms CATCH_ITEM); wisps → FIELD_RELEASE outdoors;
  stationery stack>1 → FIELD/ROOM/OTHER_LETTERS else *_LETTER; balloon → FIELD_BALLOON / ROOM_DEFAULT /
  CATCH_ITEM; otherwise table by `ITEM1_CAT_*` and field type:
  * outdoors (`tag_type_field`): PAPER→FIELD_LETTER, FISH→CATCH_ITEM, PLANT→FIELD_PLANT, TICKET→FIELD_TICKET,
    INSECT→FIELD_RELEASE, HUKUBUKURO→FIELD_HUKUBUKURO, others→FIELD_DEFAULT.
  * own room: PAPER→ROOM_LETTER, CARPET→ROOM_CARPET, WALL→ROOM_WALL, TICKET→ROOM_TICKET, others→ROOM_DEFAULT
    (basement: carpet/wall → ROOM_DEFAULT).
  * other rooms: PAPER→OTHER_LETTER, TICKET→CATCH_TICKET, HUKUBUKURO→OTHER_HUKUBUKURO, others→CATCH_ITEM.
  Then: fish + `inv->release_flag` → FIELD_RELEASE; holding a shovel and `inv->shovel_flag` (standing next to a
  dug hole) → *_BURY variants; first-job tutorial: FIELD_PLANT → FIELD_PLANT_JOB.
* Letters: `mTG_select_tag_decide_mail` (6842-6949) → SEND_MAIL in SEND_MAIL mode; else DEF/ROOM_RMAIL(_PRE) /
  DEF/ROOM_SMAIL(_PRE) by present/received; X-marked → FIELD_MAIL_MARK etc.
* Wallet: `mTG_select_tag_decide_money` (6951-6973) → MONEY_SACK and REWRITES the shared label entry:
  wallet ≥30000 → `100,1000,10000,30000,Quit`; ≥10000 → `100,1000,10000,Quit`; ≥1000 → `100,1000,Quit`;
  ≥100 → `100,Quit`; <100 → no popup.
* Player figure: `mTG_select_tag_decide_player` (6975) → own-design umbrella: TAG_REMOVE, else CATCH_ITEM.
* Navigating a popup: `mTG_select_tag_base` (7955-7987), only once `tag->scale >= 1.0`:
  * B/Start/Y → close this popup (`mTG_return_tag_init(prev type, KEEP)`, `MONO(NA_SE_3)`); in QUEST mode
    closes the whole inventory.
  * A → `mTG_label_table[tag->type].words[tag->tag_row]->move_proc(sm, menu_info)`  ← **line 7969 (hook point)**
  * C-down/C-up (any direction source) → `tag_row` ±1 clamped to `[0, lines-1]`, `NA_SE_CURSOL`. No wrap.
  * `mTG_TYPE_HANIWA_PRICE` uses `mTG_mv_priceSet` (5351) instead (digit editor; `tag_col` = digit,
    value in `ov->haniwa_ovl->price`).
* Closing: `mTG_return_tag_init(sm, type, CLOSE|KEEP)` (1208-1235) sets `ret_tag_idx` (special: -1 when
  returning to 0); `mTG_return_tag_func` (1282-1313) shrinks the popups over several frames, then sets
  `sel_tag_idx = ret_tag_idx` and, if back at 0, re-runs `mTG_init_tag_data_item_win`.
  → while `sel_tag_idx > ret_tag_idx` the popup is "closing"; the effective level is `max(ret_tag_idx,0)`.
* Rendering of option text: `mTG_set_select` (8620-8650): highlighted option `i == tag->tag_row`.
  Extra prompt lines drawn above the options (`mTG_set_character` 8652-8743):
  DUMP_MAIL / DUMP_ITEM / DUMP_MAIL_MARK_CONF → "Throw it out?"; TAG_PUT_CHK → "You'll lose" / "that design.";
  CP_DELETE2 → "??????" / "??????" (untranslated placeholders in the US build).

### 3.4 Option strings per popup type (verbatim from `src/game/m_tag_ovl.c:223-1143`; each word is
16 chars space-padded; action function in brackets)

Words: Open[present_open] · Give[give] · Take it[get] · Yes[dump_item] · Erect[field_put] · Yes[dump_mail] ·
Sell[sell] · Sell All[sell_all] · Send[send] · Rewrite[rewrite] · Put on Wall[cover] · Put Away[putin] ·
Plant[plant] · Drop[field_put] · Throw Away[next_open] · Give Away[free] · Grab[catch] · Write Letter[write] ·
Set Price[priceset] · Present[present] · Display[show] · Quit[cancel] · Drop[room_put] · Spread on Floor[carpet] ·
Read[read] · Give[take] · 100/1000/10000/30000[m100..m30000] · "Price: ......." + "Bells" (price editor) ·
Give[putin] · Grab All[catch] · Grab One[1catch] · Grab[1catch] · Order[order] · Bury[bury] · Release[release] ·
Let Go[fly] · Open[hukubukuro_open] · "????"[next_open] · Yes[cp_data_delete] · No[cancel] · Throw All Away ·
Yes[dump_mail_mark_exe] · Copy All · Swap[cpmail_change] · Listen · Take out · Take out all · Give[give] (curator) ·
Use / Drop / Swap (needlework select) · Use on Clothes · Use on Umbrella · Use on Walls · Use on Floor · Grab ·
Use · Use · Drop · Drop as Umbrella · Drop as Clothes · Basic Paste · Mix it up · Remove · Drop All ·
That's Fine · Never mind · Swap[change_original] · Give[password_item].

Per type (index → lines):
```
1  FIELD_DEFAULT           Grab | Drop | Quit
2  FIELD_DEFAULT_BURY      Grab | Drop | Bury | Quit
3  FIELD_LETTER            Grab | Write Letter | Drop | Quit
4  FIELD_LETTER_BURY       Grab | Write Letter | Drop | Bury | Quit
5  FIELD_HUKUBUKURO        Grab | Open | Drop | Quit
6  FIELD_HUKUBUKURO_BURY   Grab | Open | Drop | Bury | Quit
7  FIELD_RELEASE           Grab | Release | Quit
8  CATCH_ITEM              Grab | Quit
9  FIELD_PLANT             Grab | Drop | Plant | Quit
10 FIELD_PLANT_JOB         Grab | Plant | Quit
11 PRESENT_ITEM            Grab | Open | Quit
12 ROOM_DEFAULT            Grab | Drop | Quit
13 ROOM_WALL               Grab | Drop | Put on Wall | Quit
14 ROOM_CARPET             Grab | Drop | Spread on Floor | Quit
15 ROOM_LETTER             Grab | Write Letter | Drop | Quit
16 ROOM_HUKUBUKURO         Grab | Open | Drop | Quit
17 OTHER_LETTER            Grab | Write Letter | Quit
18 OTHER_HUKUBUKURO        Grab | Open | Quit
19 DEF_RMAIL               Read | Grab | Throw Away | Quit
20 ROOM_RMAIL              Read | Grab | Quit
21 DEF_RMAIL_PRE           Read | Grab | Present | Quit
22 DEF_SMAIL               Rewrite | Grab | Throw Away | Quit
23 ROOM_SMAIL              Rewrite | Grab | Quit
24 DEF_SMAIL_PRE           Rewrite | Grab | Present | Quit
25 DUMP_MAIL               (prompt "Throw it out?") Yes | Quit
26 MONEY_SACK              dynamic, see 3.3 (100 | 1000 | 10000 | 30000 | Quit)
27 QUEST_ITEM              Give | Quit
28 SELL_ITEM               Sell | Quit
29 GIVE_ITEM               Give | Quit
30 SEND_MAIL               Send | Quit
31 FIELD_TICKET            Grab All | Grab One | Drop | Quit
32 FIELD_TICKET_BURY       Grab All | Grab One | Drop | Bury | Quit
33 ROOM_TICKET             Grab All | Grab One | Drop | Quit
34 CATCH_TICKET            Grab All | Grab One | Quit
35 PUTIN_ITEM              Put Away | Quit
36 SHRINE_ITEM             Give | Quit
37 HANIWA_ITEM             Grab | Give Away | Set Price | Display | Quit
38 HANIWA_PUT_ITEM         Give Away | Set Price | Display
39 HANIWA_PRICE            "Price: <digits>" "Bells" (digit editor)
40 HANIWA_GET_ITEM         Take it | Quit
41 ORDER_ITEM              Order | Quit
42 CP_DELETE               Quit | ????
43 CP_DELETE2              (prompt "??????/??????") No | Yes
44 FIELD_MAIL_MARK         Throw All Away | Quit
45 DUMP_MAIL_MARK_CONF     (prompt "Throw it out?") Yes | Quit
46 FIELD_MAIL_MARK2        Copy All | Throw All Away | Quit
47 CPACK_MAIL_MARK         Swap | Throw All Away | Quit
48 SELL_ALL_ITEM           Sell All | Quit
49 MUSIC_SELECT            Listen | Take out | Quit
50 MUSIC_SELECT_MANY       Take out all | Quit
51 FIELD_WISP              Grab All | Grab | Release | Quit
52 CATCH_WISP              Grab All | Grab | Quit
53 TAG_HAND_OVER_CURATOR   Give | Quit
54 TAG_NW_SELECT           Use | Quit
55 TAG_NW_MY_ROOM          Grab | Use | Drop | Quit
56 TAG_NW_OT_ROOM          Grab | Use | Quit
57 TAG_NW_UG_ROOM          Grab | Use | Drop | Quit
58 TAG_NW_MR_SEL_STICK     Use on Clothes | Use on Umbrella | Use on Walls | Use on Floor | Quit
59 TAG_NW_OR_SEL_STICK     Use on Clothes | Use on Umbrella | Quit
60 TAG_NW_SEL_PUT          Drop as Clothes | Drop as Umbrella | Quit
61 TAG_NW_SEL_STK_PATTERN  Basic Paste | Mix it up | Quit
62 TAG_REMOVE              Remove | Quit
63 TAG_PUT_ALL             Drop All | Quit
64 TAG_PUT_CHK             (prompt "You'll lose that design.") That's Fine | Never mind
65 FIELD_LETTERS           Grab | Grab One | Write Letter | Drop | Quit
66 FIELD_LETTERS_BURY      Grab | Grab One | Write Letter | Drop | Bury | Quit
67 ROOM_LETTERS            Grab | Grab One | Write Letter | Drop | Quit
68 OTHER_LETTERS           Grab | Grab One | Write Letter | Quit
69 CHANGE_ORIGINAL         Swap | Quit
70 TAISOU_CARD             Grab | Throw Away | Quit
71 DUMP_ITEM               (prompt "Throw it out?") Yes | Quit
72 FIELD_SIGN              Grab | Erect | Throw Away | Quit
73 FIELD_BALLOON           Grab | Let Go | Quit
74 TAG_NW_SELECT_CHANGE    Swap | Quit
75 TAG_NW_SELECT_PUT       Drop | Quit
76 (unused)                —
77 TAG_PASSWORD_ITEM       Give | Quit
```

**Recommended accessor hook** (removes the need to mirror this table, and stays correct for MONEY_SACK):
add at the end of `src/game/m_tag_ovl.c`:
```c
#ifdef TARGET_PC
/* Returns number of option lines for an mTG_TYPE_*; if out != NULL and line valid, *out = 16-byte game string. */
int mTG_pc_get_label(int type, int line, const u8** out) {
    if (type <= mTG_TYPE_NONE || type >= mTG_TYPE_NUM) return 0;
    if (mTG_label_table[type].words == NULL) return 0;
    if (out != NULL && line >= 0 && line < mTG_label_table[type].lines)
        *out = mTG_label_table[type].words[line]->str;
    return mTG_label_table[type].lines;
}
#endif
```
(`mTG_label_table` is defined at line 1064, before any end-of-file code, so this compiles.)

### 3.5 What happens when an action executes (for "result" announcements)
* Grab (`mTG_catch_proc` 4184-4274 → `mTG_catch_item_from_table` 2946-3000): copies the item/mail into
  `hand_ovl->info.item/.mail`, sets `hold_tbl/hold_idx/catch_pg`, clears the source slot
  (`mPr_SetPossessionItem(..., EMPTY_NO, ...)`), hand `next_act = mHD_ACTION_CLOSE`, SFX `NA_SE_33`.
  From PLAYER table: `wait_timer = 16` then the equipment moves to the hand (`mTG_move_func` 8081-8093).
* Wallet → money sack (`mTG_make_money_sack` 3017-3041): wallet -= amount, hand holds `ITM_MONEY_*`.
* Drop / Plant / Bury / Release / Let Go / Put Away / Give / Sell / Send / Order: the procs
  (`mTG_field_put_proc` 3931, `mTG_room_put_proc` 4007, `mTG_plant_proc` 3869, `mTG_bury_proc` 4878,
  `mTG_release_proc` 4916, `mTG_fly_proc` 4957, `mTG_putin_proc` 3739, `mTG_give_proc` 3185, `mTG_sell_proc`
  3214, `mTG_sell_all_proc` 3230, `mTG_send_proc` 3566, `mTG_take_proc` 4761, `mTG_order_proc` 4862) remove the
  item from the pocket and then `mTG_close_window(sm, menu_info, se)` (2908) which slides the WHOLE inventory
  out (`move_chg_base_proc(menu_info, 0)`). Selling/giving/etc. record the chosen item(s) in
  `sm->items[]`/`sm->selected_item_num` for the NPC to read after the menu closes. On failure they open a
  warning instead (`mTG_open_warning_window` 2869-2875 → `mSM_open_submenu(sm, mSM_OVL_WARNING, type, 0)`).
* Throw Away → second popup `DUMP_*` → Yes → `mTG_dump_item_proc`/`mTG_dump_mail_proc` (3547-3564): shrink
  animation (`inv->remove_timer`), SFX `NA_SE_435`, item deleted when the animation finishes.
* Open present (`mTG_present_open_proc` 3162): reveals the item (`item_scale_type = PRESENT`, `remove_timer=48`).
* Read / Rewrite / Write Letter: `mTG_open_board_init` (2915-2936) → opens `mSM_OVL_BOARD` over the inventory.
* Quit: `mTG_cancel_proc` (4727-4745) → back to cursor.

---------------------------------------------------------------------------------------------------

## 4. Hand overlay (held item, swapping)

### 4.1 Structs — `include/m_hand_ovl.h`
```c
enum {
    mHD_ACTION_SASU,       // 0 pointing, empty hand (idle cursor)
    mHD_ACTION_SIDE,       // 1
    mHD_ACTION_CLOSE,      // 2 grabbing animation (transitions to CLOSE_KEEP when done)
    mHD_ACTION_CLOSE_KEEP, // 3 holding an item (steady state while carrying)
    mHD_ACTION_OPEN,       // 4 releasing; at anim end mHD_open_end_proc does the drop/swap
    mHD_ACTION_CLOSE2,     // 5
    mHD_ACTION_SASU2,      // 6 equipping onto the player figure

    mHD_ACTION_NUM
};

enum {
    mHD_MOVE_NONE,
    mHD_MOVE_NORMAL,
    mHD_MOVE_SWITCH_LEFT,
    mHD_MOVE_SWITCH_RIGHT,

    mHD_MOVE_NUM
};

typedef struct hand_info_s {
    int type;               /* 0 = hand inactive (set to 1 when the first tag is created) */
    f32 pos[2];
    f32 ofs[2];
    s16 move_flag;          /* != 0 while the hand is gliding to the cursor; tag input ignored then */
    s16 wait_timer;         /* money-sack / equipment countdown */
    cKF_SkeletonInfo_R_c keyframe;
    int keyframe_state;
    s_xyz work[29];
    s_xyz morph[29];
    u8 _1E8[72];
    s16 act;                /* mHD_ACTION_* current */
    s16 next_act;           /* mHD_ACTION_* requested */
    mActor_name_t item;     /* held item, EMPTY_NO if none */
    Mail_c mail;            /* held letter (mMl_check_not_used_mail(&mail) == TRUE if none) */
    u32 item_cond;          /* mPr_ITEM_COND_* of the held item */
    u8 hold_tbl;            /* mTG_TABLE_* the item came from */
    u8 hold_idx;            /* slot index it came from */
    u8 ret_flag;            /* TRUE while returning the item to its origin (cancel) */
    u8 catch_pg;
    s16 haniwa_item_cond;
    u32 haniwa_item_price;
} mHD_hand_info_c;

/* sizeof(struct hand_ovl_s) == 0x378 */
struct hand_ovl_s {
    mHD_hand_info_c info;
    mHD_OVL_NOP_HAND_FUNC nop_hand_func;
    mHD_OVL_SET_HAND_FUNC set_hand_func;
};
```
(field comments mine.) "Hand empty" test used by the game (`mTG_check_hand_condition`, m_tag_ovl.c:1147):
`info.item == EMPTY_NO && mMl_check_not_used_mail(&info.mail) == TRUE`.

### 4.2 Behaviour
* Construct (`mHD_hand_ovl_construct`, m_hand_ovl.c:1053-1122): EXCHANGE mode starts with the hand already
  holding `menu_info->data1` (presents converted: `ITM_PRESENT` → real present item + cond PRESENT; golden tool
  presents → tool + cond PRESENT), `act = CLOSE_KEEP`. Otherwise empty, `act = SASU`.
* Per frame (`mHD_hand_ovl_move` 806-830): when `act != next_act` → `act = next_act`. `mHD_open_move` →
  `mHD_open_end_proc` (720-730) → `mHD_open_end_proc_item` (641-705) dispatch by destination table:
  ITEM → `mHD_drop_item2` (429-444: swaps item conditions, merges ticket/wisp/stationery stacks), MAIL → attach
  as present to the letter, MONEY → `mHD_open_sack` (446-458, wallet += amount, 42-tick count-up), PLAYER →
  wear shirt / eat fruit / equip tool (511-543), BG → change inventory background (545-552), HANIWA → gyroid slot.
  `mHD_drop_item` (168-318) performs the swap: if target slot had an item, the hand now holds that item
  (`next_act = CLOSE`, SFX `NA_SE_41C`); if empty, hand becomes empty (`next_act = SASU`, SFX `NA_SE_60`).
* Cancel while holding (`mTG_hand_return_item`, m_tag_ovl.c:7336-7425): tries the origin slot, else first free
  pocket, sets `ret_flag` and drops it there.
* Placing a held item where it is not allowed: `mTG_drop_item` (7258-7326) → warnings (e.g. attaching food/
  living things to a letter → `mWR_WARNING_PR_FOOD`; wallet overflow → `mWR_WARNING_MONEY`).

**Polling recipe for "picked up / placed / swapped":** each frame compare `hand->info.item` (and
`!mMl_check_not_used_mail(&hand->info.mail)`) with last frame:
* EMPTY → X : "Holding X" (picked up; origin = `hold_tbl/hold_idx`).
* X → EMPTY : "Placed X in slot N" (destination = current cursor `tags[0]` table/idx; for PLAYER table:
  wore/equipped/ate; MONEY: "added N bells").
* X → Y : "Swapped: placed X, now holding Y".
Pair with a pockets snapshot diff (`Now_Private->inventory.pockets[]`) to detect throw-aways/merges.

### 4.3 Item stacks / quantities (all from `include/m_name_table.h`)
* Stationery: `ITEM_IS_PAPER(n)` (0x2000..0x20FF); count = `PAPER2STACK(n - ITM_PAPER_START) + 1` (1..4),
  design = `PAPER2TYPE(...)` (0..63). `#define PAPER2TYPE(n) ((n) % PAPER_UNIQUE_NUM)`, `PAPER2STACK(n) ((n) / PAPER_UNIQUE_NUM)`, `PAPER_UNIQUE_NUM 64`.
* Tickets: `ITM_TICKET_START 0x2C00`; `TICKET_MONTH(n) (1 + (((n) >> 3) & 0xF))`, `TICKET_COUNT(n) (1 + ((n) & 7))`, max 5.
* Spirits (wisps): `ITM_SPIRIT0..4` (0x2D28..0x2D2C), `WISP_COUNT(n)`.
* Money bags: `ITM_MONEY_1000 0x2100, _10000 0x2101, _30000 0x2102, _100 0x2103` (amount mapping in
  `mTG_itemNo_to_amount`, m_tag_ovl.c:3002).
* Turnips: `ITM_KABU_10 0x2F00, _50 0x2F01, _100 0x2F02, _SPOILED 0x2F03` (sell value = `Kabu_get_price()` × count).

### 4.4 Sell price (for SELL mode announcements)
Shop sell value = `mSP_ItemNo2ItemPrice(item) / SELL_BUY_RATIO` (`include/m_shop.h:221`,
`SELL_BUY_RATIO 4` in `include/ac_npc_shop_common.h:19`; turnips special-cased, see
`src/actor/npc/ac_npc_shop_common.c:2987-3011`).

### 4.5 Game charset → UTF-8
Game strings are NOT ASCII/NUL-terminated: fixed-length, padded with `CHAR_SPACE` (32). Mostly ASCII-compatible
for letters/digits/space, but codes 0-31 are accented letters (`CHAR_INVERT_EXCLAMATION 0`, `CHAR_DIAERESIS_A 2`,
…), 35 = á, 36 = â, 42 = `~` (tilde), 43 = heart symbol, 127 = `CHAR_CONTROL_CODE`, 210/211 = short/wide
spaces (`\xD3` appears inside "from\xD3"), 128+ more symbols — all `#define CHAR_*` in `include/m_font.h`
(lines 14-~260). `pc/src/pc_typing.c:37-100` has the reverse UTF-8→game map (`pc_utf8_to_game_code`) which can
be inverted. Tag strings may contain the colour sequence written by `mTG_strcat_color` (m_tag_ovl.c:1642):
`0x7F, mFont_CONT_CODE_SET_COLOR_CHAR (=0x50, i.e. index 80 in the enum at m_font.h:286-367), r, g, b, len`
→ skip those 6 bytes, the following `len` bytes are normal text. Trim trailing spaces. Use
`mMl_strlen(str, maxlen, CHAR_SPACE)` (`include/m_mail.h:106`) to get the trimmed length.

---------------------------------------------------------------------------------------------------

## 5. Item ID scheme and names

### 5.1 Encoding — `include/m_name_table.h`
`mActor_name_t` is u16. `ITEM_NAME_GET_TYPE(n) (((n) & 0xF000) >> 12)`, `ITEM_NAME_GET_CAT(n) (((n) & 0x0F00) >> 8)`,
`ITEM_NAME_GET_INDEX(n) ((n) & 0xFF)` (lines 205-207).
```c
enum {
  NAME_TYPE_ITEM0,  /* Scenery items */            // 0x0xxx (trees, flowers, rocks...)
  NAME_TYPE_FTR0,   /* Furniture 0 */              // 0x1000-0x1FFF
  NAME_TYPE_ITEM1,  /* Obtainable items */         // 0x2000-0x2FFF  ← pocket items
  NAME_TYPE_FTR1,   /* Furniture 1 */              // 0x3000-0x3FFF
  NAME_TYPE_WARP,   /* Loading zones */            // 0x4xxx doors
  NAME_TYPE_STRUCT, /* Structures */
  NAME_TYPE_PAD6, NAME_TYPE_PAD7,
  NAME_TYPE_ITEM2,  /* Misc items */               // 0x8xxx
  NAME_TYPE_ACTOR, NAME_TYPE_PROPS, NAME_TYPE_PADB, NAME_TYPE_PADC,
  NAME_TYPE_SPNPC,  /* Special NPCs */
  NAME_TYPE_NPC,    /* Villager NPCs */
  NAME_TYPE_PAD15,
  NAME_TYPE_NUM
};

enum {                       // ITEM1 categories = bits 8-11 of 0x2Cxx
  ITEM1_CAT_PAPER,      // 0 0x2000 stationery (256 incl. stacks)   ITM_PAPER_START
  ITEM1_CAT_MONEY,      // 1 0x2100 bell bags (4)                   ITM_MONEY_START
  ITEM1_CAT_TOOL,       // 2 0x2200 tools/umbrellas/balloons/pinwheels/fans (92)  ITM_TOOL_START
  ITEM1_CAT_FISH,       // 3 0x2300 fish (40)                       ITM_FISH_START
  ITEM1_CAT_CLOTH,      // 4 0x2400 shirts (255)                    ITM_CLOTH_START
  ITEM1_CAT_ETC,        // 5 0x2500 misc (49): quest items, trash, fossil, shells, signboard, cards
  ITEM1_CAT_CARPET,     // 6 0x2600 carpets                          ITM_CARPET_START
  ITEM1_CAT_WALL,       // 7 0x2700 wallpaper                        ITM_WALL_START
  ITEM1_CAT_FRUIT,      // 8 0x2800 food (8)                         ITM_FOOD_START
  ITEM1_CAT_PLANT,      // 9 0x2900 saplings/flower bags (11)        ITM_ENV_START
  ITEM1_CAT_MINIDISK,   // A 0x2A00 music (55)                       ITM_MINIDISK_START
  ITEM1_CAT_DUMMY, /* diaries */ // B 0x2B00 (16)                    ITM_DIARY_START
  ITEM1_CAT_TICKET,     // C 0x2C00 raffle tickets (96)              ITM_TICKET_START
  ITEM1_CAT_INSECT,     // D 0x2D00 insects (40) + spirits (5)       ITM_INSECT_START
  ITEM1_CAT_HUKUBUKURO, // E 0x2E00 grab bags (2)                    ITM_HUKUBUKURO_START
  ITEM1_CAT_KABU,       // F 0x2F00 turnips (4)                      ITM_KABU_START

  ITEM1_CAT_NUM
};
```
Notable constants: `EMPTY_NO 0x0000` (line 563), `RSV_NO 0xFFFF` (4105), `ITM_NET 0x2200, ITM_AXE 0x2201,
ITM_SHOVEL 0x2202, ITM_ROD 0x2203`, umbrellas `ITM_UMBRELLA_START 0x2204..ITM_UMBRELLA_END 0x222C`
(own designs `ITM_MY_ORG_UMBRELLA0..7` = 0x2224..0x222B), golden tools `0x2239..0x223C`, balloons from
`ITM_BALLOON_START 0x2244`, `ITM_TOOL_END 0x225C`. ETC: `ITM_QST_LETTER 0x2500 … ITM_QST_GLASSES_CASE 0x250C`
(delivery items), `ITM_MONEY1000BELL`, trash `ITM_DUST0_EMPTY_CAN 0x250E / BOOT / OLD_TIRE`, `ITM_FOSSIL 0x2511`
(unidentified), `ITM_PITFALL`, `ITM_FORTUNE_SLIP`, shells `0x2514..0x251B`, `ITM_PRESENT 0x251C`,
`ITM_TOWN_MAP`, `ITM_SIGNBOARD 0x251E`, golden tool presents, exercise cards `0x2523..0x252F`,
`ITM_KNIFE_AND_FORK 0x2530`. Food: APPLE, CHERRY, PEAR, PEACH, ORANGE, MUSHROOM, CANDY, COCONUT (0x2800-0x2807).
Plants: `ITM_SAPLING 0x2900, ITM_CEDAR_SAPLING 0x2901`, flower bags `0x2902..0x290A`.
Furniture: each furniture has 4 consecutive IDs (rotations `_SOUTH,_EAST,_NORTH,_WEST`); identified fossils are
furniture in `FTR_DINO_START..FTR_DINO_END`; gyroids `HANIWA_START..HANIWA_END`; furniture fish/insect models
`FTR_FISH_START`, `FTR_INSECT_START`.
Predicates (lines 219-245, 535-558): `ITEM_IS_ITEM1, ITEM_IS_FTR, ITEM_IS_FISH, ITEM_IS_INSECT, ITEM_IS_WISP,
ITEM_IS_PAPER, ITEM_IS_CLOTH, ITEM_IS_CARPET, ITEM_IS_WALL, ITEM_IS_TOOL, ITEM_IS_UMBRELLA, ITEM_IS_BALLOON,
ITEM_IS_FLOWER_BAG, ITEM_IS_EXERCISE_CARD, ITEM_IS_MYUMBRELLA_TOOL, ITEM_IS_SCOOP, ITEM_IS_GOLD_SCOOP, ITEM_IS_PAINT`.

### 5.2 Names
`extern void mIN_copy_name_str(u8* str, mActor_name_t item_no);` (`include/m_item_name.h:43`,
impl `src/game/m_item_name.c:476-548`): converts furniture via `mRmTp_FtrItemNo2Item1ItemNo`, returns
"unknown" for invalid ids (`mNT_check_unknown`), ITEM1 → `itemName_<cat>[index*16]`, FTR0 → `ftrName_table`,
FTR1 → `ftrName2_table`, signboards → ETC sign name, EMPTY → spaces. `mIN_ITEM_NAME_LEN 16`.
The name tables are loaded from the disc at boot (`pc/src/pc_assets.c:14604+`), so the function works any time
after `pc_assets_init`. Article: `int mIN_get_item_article(mActor_name_t)` → `mIN_ARTICLE_NONE/A/AN/THE/SOME`.

### 5.3 Category helpers
* Coarse: `ITEM_NAME_GET_TYPE` / `ITEM_NAME_GET_CAT` (above).
* Fine: `extern int mNT_get_itemTableNo(mActor_name_t item);` (`m_name_table.c:171-201`) → `mNT_ITEM_TYPE_*`
  (`m_name_table.h:74-131`): NONE, APPLE, ORANGE, PEACH, PEAR, NUTS, MATSUTAKE, KABU, FISH, BAG, LEAF (furniture),
  ROLL, BOX, PACK, PRESENT, SEED, HANIWA, ETC, CAGE, TOOL, FOSSIL, TRASH, LETTER, OTOSI, SHELLA/B/C, CANDY,
  COCONUT, OMIKUJI, CLOTH, CARPET, WALL, AXE, NET, ROD, SHOVEL, AXE2, NET2, ROD2, SHOVEL2, UMBRELLA, KAZA
  (pinwheel), UTIWA (fan), PAPER, FLOWER_SEED, HUKUBUKURO, TAISOU, MD, TICKET, BONE (dino fossil), DIARY,
  FORK_ON. Good for spoken category words ("furniture", "fossil", "shell", "tool"...).
* `extern int mNT_check_unknown(mActor_name_t item_no);` — invalid id.

---------------------------------------------------------------------------------------------------

## 6. Warning overlay (`mSM_OVL_WARNING` = 16)

### 6.1 Structs — `include/m_warning_ovl.h`
```c
enum {
  mWR_STATE_OUT,
  mWR_STATE_IN,

  mWR_STATE_NUM
};

struct warning_ovl_s {
  u8 selected;   /* Yes/No prompt only (type 0): 0 = Yes, 1 = No (default 1) */
  u8 state;
  f32 scale;
};

enum {
  mWR_WARNING_MAILBOX,            // 0
  mWR_WARNING_PR_LEAVE,           // 1
  mWR_WARNING_MONEY,              // 2
  mWR_WARNING_PR_FOOD,            // 3
  mWR_WARNING_PR_QUEST,           // 4
  mWR_WARNING_5,                  // 5 (no text)
  mWR_WARNING_6,                  // 6 (no text)
  mWR_WARNING_7,                  // 7 (no text)
  mWR_WARNING_SELL_QUEST_ITEM,    // 8 (no text in the data! empty box)
  mWR_WARNING_PUT_MAX_FURNITURE,  // 9
  mWR_WARNING_PUT_FURNITURE,      // 10
  mWR_WARNING_PUT_ITEM,           // 11
  mWR_WARNING_PUT_PLANT,          // 12
  mWR_WARNING_HUKUBUKURO_OPEN,    // 13
  mWR_WARNING_PRESENT_MAIL,       // 14
  mWR_WARNING_WRITE,              // 15
  mWR_WARNING_MUSIC,              // 16
  mWR_WARNING_MUSIC2,             // 17
  mWR_WARNING_ORIGINAL,           // 18
  mWR_WARNING_PUT_SIGN,           // 19
  mWR_WARNING_PUT_SIGN_OTHER,     // 20
  mWR_WARNING_PUT_SIGN_ISLAND,    // 21
  mWR_WARNING_PR_CARD,            // 22
  mWR_WARNING_LOCK_DIARY,         // 23
  mWR_WARNING_PUT_FAMI,           // 24
  mWR_WARNING_WORD_OVER,          // 25
  mWR_WARNING_PW_CHK,             // 26
  mWR_WARNING_PR_FORK,            // 27

  mWR_WARNING_NUM
};

#define mWR_SHOW_WARNING(submenu, warning) \
  mSM_open_submenu(submenu, mSM_OVL_WARNING, warning, 0)
```
* Message id: `ov->menu_info[mSM_OVL_WARNING].data0`. For type 0 the answer is written to
  `ov->menu_info[mSM_OVL_WARNING].data1` (= `selected`) when dismissed (`mWR_move_Play`, m_warning_ovl.c:269-303).
* Input: A/B/Start dismiss (B forces "No"); type 0: C-left → Yes, C-right → No.
* Opened from the tag code via `mTG_open_warning_window` (m_tag_ovl.c:2869), from the diary, etc.
  The owning overlay goes to `mSM_OVL_PROC_WAIT` underneath.

### 6.2 Text per warning (`wr_win_data`, m_warning_ovl.c:28-90 strings, 95-214 lines, 219-248 table)
```
0  MAILBOX              "You can't hold any more letters! Want to throw away some old ones?"  [Yes] [No]
1  PR_LEAVE             "You can't pull out a present when your item screen is full!"
2  MONEY                "You can't carry more than 99,999 Bells!"
3  PR_FOOD              "You can't mail turnips or living things!"
4  PR_QUEST             "You can't mail someone else's belongings!"
5,6,7                   (NULL — no text)
8  SELL_QUEST_ITEM      (NULL — empty box in game; suggest speaking "You can't sell someone else's belongings!")
9  PUT_MAX_FURNITURE    "You can't put any more items out!"
10 PUT_FURNITURE        "You can't put any more items there!"
11 PUT_ITEM             "You can't drop any more items here!"
12 PUT_PLANT            "You can't plant anything here!"
13 HUKUBUKURO_OPEN      "You can't open a bag unless you have room for three more items!"
14 PRESENT_MAIL         "You can't mail a wrapped present!"
15 WRITE                "You can't carry any more letters, so you can't write a new one!"
16 MUSIC                "You can't pull anything out when your item screen is full!"
17 MUSIC2               "There's already music in there!"
18 ORIGINAL             "Your item screen is full, so you can't use a pattern!"
19 PUT_SIGN             "You can't put a sign up here!"
20 PUT_SIGN_OTHER       "You can put signs up only in your own village!"
21 PUT_SIGN_ISLAND      "You can't put signs on the island!"
22 PR_CARD              "You can't mail an exercise card!"
23 LOCK_DIARY           "This diary is locked!"
24 PUT_FAMI             "You can't leave this NES on the island!"
25 WORD_OVER            "You don't have room to write any more."
26 PW_CHK               "You entered letters that have nothing to do with secret codes!"
27 PR_FORK              "You can't mail this item!"
```
Optional accessor hook (if you'd rather read the game's data than hard-code): at the end of
`src/game/m_warning_ovl.c`:
```c
#ifdef TARGET_PC
int mWR_pc_get_line(int type, int line, const u8** str, int* len) {
  if (type < 0 || type >= mWR_WARNING_NUM || wr_win_data[type].lines == NULL) return 0;
  if (line >= 0 && line < wr_win_data[type].num_lines) { *str = wr_win_data[type].lines[line].str; *len = wr_win_data[type].lines[line].str_len; }
  return wr_win_data[type].num_lines;
}
#endif
```
(lines 3/4 of type 0 are the "Yes"/"No" choices.)

`mSM_OVL_CPWARNING` (18, memory card) is a separate overlay (`src/game/m_cpwarning_ovl.c`) not covered here.

---------------------------------------------------------------------------------------------------

## 7. TimeIn (clock set, `mSM_OVL_TIMEIN` = 3)

`include/m_timeIn_ovl.h`:
```c
#define mTI_MIN_YEAR 1
#ifdef TARGET_PC
#define mTI_MAX_YEAR 99
#else
#define mTI_MAX_YEAR 30
#endif

enum {
    mTI_IDX_HOUR,   // 0
    mTI_IDX_MIN,    // 1
    mTI_IDX_MONTH,  // 2
    mTI_IDX_DAY,    // 3
    mTI_IDX_YEAR,   // 4  (2-digit: year = 2000 + value, GAME_YEAR_MIN 2000 in include/lb_rtc.h:12)
    mTI_IDX_OK,     // 5

    mTI_IDX_NUM = mTI_IDX_OK
};

enum {
    mTI_OVL_OPEN_NORMAL,   // opened from src/actor/npc/ac_npc_p_sel2_talk.c_inc:1265 (clock change option)
    mTI_OVL_OPEN_INITIAL,  // first boot, src/actor/npc/ac_npc_guide_move.c_inc:685 (Rover/guide)

    mTI_OVL_OPEN_NUM
};

struct timeIn_ovl_s {
    u16 values[mTI_IDX_NUM];
    int sel_idx;              /* 0..5 (mTI_IDX_*), 5 = OK */
    u16 saved_min;
    u16 input_disabled_flag;  /* TRUE while the clock hands animate after leaving YEAR; no input */
    lbRTC_time_c original_time;
    int init_flag;
#ifdef TARGET_PC
    f32 clock_step_accum;
#endif
};
```
Controls (`mTI_move_Play`, `src/game/m_timeIn_ovl.c:124-231`): Start = confirm & close; B or ← = previous
field; A or → = next field (A on OK closes; → on OK does nothing); ↑/↓ = change value (hour wraps 0↔23, minute
0↔59, year 1↔99; day clamped to month length; invalid month/day fixed up). Leaving YEAR → OK with a changed
time starts the clock-hand animation (`input_disabled_flag`). Screen text: "Adjust the clock." + numbers; the
month and weekday are textures (no text) → speak month names yourself; weekday = `lbRTC_Week(2000+year, month, day)`.
Poll: `ov->timeIn_ovl->sel_idx` and `values[sel_idx]` → "Hour 7", "Minute 05", "Month March", "Day 12",
"Year 2025", "OK".

---------------------------------------------------------------------------------------------------

## 8. Inventory modes (how to detect each)

All inventory variants are `current_menu_type == mSM_OVL_INVENTORY` (or another overlay stacked on top of it
with the inventory in OBEY/WAIT) with `ov->menu_info[mSM_OVL_INVENTORY].data0` = mode. Openers:

| data0 | mode | opened by (file:line) | selectable filter (`mSM_check_open_inventory_itemlist`, m_submenu.c:596-630 + init m_inventory_ovl.c:2014-2077) | popup type |
|---|---|---|---|---|
| 0 NORMAL | Start/Y | m_submenu.c:279 | all; letters all | per item (§3.3) |
| 1 MAILBOX | mailbox | ac_mailbox_move.c_inc:150 | items none, letters all; MAILBOX overlay pushed on top (inventory OBEY) | mail types / MARK2 |
| 2 HANIWA_ENTRUST | gyroid storage | ac_haniwa_move.c_inc:363 | `mSM_check_item_for_entrust`; HANIWA overlay on top | CATCH_ITEM / HANIWA_* |
| 3 HANIWA_TAKE | gyroid storage | ac_haniwa_move.c_inc:441 | none; HANIWA overlay on top | HANIWA_GET_ITEM |
| 4 QUEST | villager wants a specific item | ac_quest_talk_init.c:1858/1961/1975, ac_quest_talk_fj_init.c:216, ac_npc_rcn_guide_talk.c_inc:29 | only slot `data1`; data3 = `mSM_IV_ITEM_*` | QUEST_ITEM opened automatically ("Give/Quit") |
| 5 SELL | Nook's shop | ac_npc_shop_common.c:2975 | not money/cards/fork/spirits/quest/present | SELL_ITEM / SELL_ALL_ITEM (X marks) |
| 6 GIVE | artist, pumpkin, halloween events | ac_ev_artist_move.c_inc:143, ac_ev_pumpkin_talk.c_inc:102, ac_halloween_npc_talk.c_inc:78 | normal-cond, not cards/fork/spirits | GIVE_ITEM |
| 7 SEND_MAIL | post office send | ac_npc_post_girl.c_inc:478 | letters you wrote (`mMl_check_send_mail`) | SEND_MAIL |
| 8 TAKE | villager asks for something / fish / insect, carpet peddler, angler | ac_quest_talk_init.c:1955/1958 (data1 1=fish 2=insect), ac_ev_carpetPeddler.c_inc:212, ac_ev_angler_move.c_inc:374 | `mSM_check_item_for_take` | QUEST_ITEM ("Give") → `mTG_take_proc` |
| 9 PUTIN_FTR | dresser/closet | ac_my_room_msg_ctrl.c_inc:424/494 | `mSM_check_item_for_furniture` (no fish/insects/turnips/cards/fork) | PUTIN_ITEM ("Put Away") |
| 10 MINIDISK | stereo | ac_my_room_msg_ctrl.c_inc:725/737 | music only | PUTIN_ITEM (MUSIC2 warning if already in) |
| 11 SHRINE | shrine | ac_shrine_move.c_inc:268 | quest items that `mQst_CheckLimitbyPossessionIdx` | SHRINE_ITEM |
| 13 EXCHANGE | picked up with full pockets (also net/rod/shovel put-away) | m_player_main_pickup_exchange.c_inc:134, m_player_main_putaway_{net,rod,scoop}.c_inc | data1 = picked item; hand already holds it | drop on a slot to swap; B/Start = throw the held item away / release (`mTG_exchange_proc` 4984) |
| 14 CPMAIL | post office letter storage | ac_npc_post_girl.c_inc:471 | letters; CPMAIL overlay on top; inventory slides in from left | — |
| 15 CURATOR | museum | ac_npc_curator_move.c_inc:843 | normal-cond; with PC_ENHANCEMENTS only donatable items (`mMmd_GetDisplayInfo`) + fossils | TAG_HAND_OVER_CURATOR |
| 16 PASSWORD | Nook password | ac_npc_shop_common.c:3100 | bitfield from data1 | TAG_PASSWORD_ITEM |

Result of the choice for NPC flows: `sm->item_p[0..selected_item_num-1]` (`{item, slot_no}`) and
`sm->after_mode` (`aHOI_REQUEST_*`, `include/ac_handOverItem.h:13-28`).

---------------------------------------------------------------------------------------------------

## 9. Concrete polling + hook plan

### 9.1 Per-frame poll (no game edits needed for most of it)
```c
#include "m_play.h"
#include "m_submenu.h"
#include "m_submenu_ovl.h"
#include "m_inventory_ovl.h"
#include "m_tag_ovl.h"
#include "m_hand_ovl.h"
#include "m_warning_ovl.h"
#include "m_timeIn_ovl.h"
#include "m_common_data.h"
#include "m_item_name.h"
#include "m_name_table.h"
#include "m_mail.h"

typedef struct {
    int open, focus, iv_mode, page;
    int lvl, tbl, col, row, opt_type, opt_row;
    mActor_name_t hand_item; int hand_mail;
    u8 warn_type; int ti_sel; u16 ti_val;
} PcAccSmState;
static PcAccSmState s_prev;

void pc_access_submenu_poll(void) {
    GAME_PLAY* play;
    Submenu* sm;
    Submenu_Overlay_c* ov;
    if (gamePT == NULL || gamePT->exec != play_main) { s_prev.open = 0; return; }
    play = (GAME_PLAY*)gamePT;
    sm = &play->submenu;
    if (sm->process_status != mSM_PROCESS_PLAY || sm->overlay == NULL || sm->current_menu_type == mSM_OVL_NONE) {
        if (s_prev.open) { /* speak "Menu closed" */ }
        s_prev.open = 0; s_prev.focus = mSM_OVL_NONE; return;
    }
    ov = sm->overlay;
    /* 1) focus changes → "Inventory" / "Warning: <text>" / "Clock" ... (+ mode from menu_info[INVENTORY].data0) */
    /* 2) tag system (inventory, mailbox, haniwa, catalog, music, needlework...) */
    if (ov->tag_ovl != NULL && ov->hand_ovl != NULL) {
        mTG_Ovl_c* tg = ov->tag_ovl;
        int lvl = tg->sel_tag_idx;
        if (lvl > tg->ret_tag_idx) lvl = (tg->ret_tag_idx < 0) ? 0 : tg->ret_tag_idx; /* closing anim */
        if (lvl == 0) {
            mTG_tag_c* t = &tg->tags[0];
            if (t->table != s_prev.tbl || t->tag_col != s_prev.col || t->tag_row != s_prev.row || s_prev.lvl != 0) {
                /* speak slot: table, idx = tg->get_table_idx_proc(t), item name, qty, cond, marked, selectable */
            }
        } else if (lvl > 0 && lvl < mTG_TAG_NUM) {
            mTG_tag_c* t = &tg->tags[lvl];
            if (t->type != s_prev.opt_type || lvl != s_prev.lvl) { /* speak "<item>: <opt list>, <opt> selected" */ }
            else if (t->tag_row != s_prev.opt_row)            { /* speak option label t->tag_row */ }
        }
        /* hand diff: picked up / placed / swapped (see §4.2) */
    }
    /* 3) warning */
    if (sm->current_menu_type == mSM_OVL_WARNING && ov->warning_ovl != NULL) {
        int type = ov->menu_info[mSM_OVL_WARNING].data0; /* speak §6.2 text once; if type==0 track selected */
    }
    /* 4) timeIn: ov->timeIn_ovl->sel_idx / values[] */
    /* 5) inventory page: ov->inventory_ovl->page_order[0] (announce when page_move_timer reaches 0) */
}
```
Call it after `mSM_submenu_move(&play->submenu);` (`src/game/m_play.c:523`) under `#ifdef TARGET_PC`, or from
the PC frame loop after `game_main()`.

Announcement suggestions (Stardew-Access style, de-duplicated like `InventoryUtils.CheckAndSpeak` which caches
the previous name/stack):
* open: "Items. 9 of 15 slots used, 3 letters, 12,340 Bells. Holding net." (+ mode: "Sell which item?",
  "Give which item?", "Put away which item?", "Donate which item?", "Swap: holding <item>").
* cursor: "Slot 7: 3 Stationery Gift Paper" / "Slot 8: empty" / "Letter 2: Letter to Bob from Alice, unread,
  with present" / "Wallet 12,340 Bells" / "Player: equipped shovel, wearing Flame Shirt" / "Fish page tab" /
  "Designs tab" / "Bass, caught" / "not caught" — plus ", unavailable" when not in the selectable bitfield,
  ", marked" for X marks, ", present" / ", someone else's" for item conds, "sells for N" in SELL mode.
* popup: "Grab, 1 of 3" etc.; prompt line first for DUMP/PUT_CHK types.
* hand: "Picked up X" / "Placed X" / "Swapped X for Y".

### 9.2 Minimal game hooks (`#ifdef TARGET_PC`)
1. **Label accessor** in `src/game/m_tag_ovl.c` (§3.4) — needed to read option strings (static table,
   and MONEY_SACK is dynamic). Without it, mirror §3.4 + the wallet rule.
2. **Error/feedback SFX tap** in `sAdo_SysTrgStart` (`src/audio.c:57-59`):
   `pc_access_on_sys_se(id);` — lets the layer say "Can't" when `id == MONO(NA_SE_A)` (= `0x100A`, error
   buzzer: unselectable slot, invalid drop target, etc.) while a submenu is open, and confirm actions:
   `NA_SE_CURSOL`=1 (cursor), `NA_SE_32`=0x32 (popup open), `NA_SE_33`=0x33 (grab), `NA_SE_41C`=0x41C
   (swap / page flip), `NA_SE_60`=0x60 (put down), `MONO(NA_SE_3)`=0x1003 (cancel), `NA_SE_435`=0x435 (throw
   away), `NA_SE_MENU_PAUSE`=0x30 (inventory open), `NA_SE_31`=0x31 (menu close), `NA_SE_45E/45F` (mark on/off),
   `MONO(NA_SE_52)` (money). Values from `include/audio_defs.h:20-305`; `MONO(id) ((id) | 0x1000)`,
   `SE_SINGLETON(id) ((id) | 0x8000)`.
3. (Optional) **Decide hook** at `src/game/m_tag_ovl.c:7969` (just before
   `mTG_label_table[tag->type].words[tag->tag_row]->move_proc(...)`) →
   `pc_access_on_tag_decide(tag->type, tag->tag_row);` to speak the chosen action reliably (polling can infer it
   from `menu_control.trigger & BUTTON_A` + last frame's popup state, but the hook is exact).
4. (Optional) **Warning text accessor** in `src/game/m_warning_ovl.c` (§6.2) — or hard-code the strings.

### 9.3 Gotchas
* `submenu->overlay` keeps pointing at the static `ovl_base` after closing; sub-overlay pointers are NULLed
  only by the final teardown → always gate on `process_status == mSM_PROCESS_PLAY` and `current_menu_type`.
* `tags[0]` is reused by every tag-using overlay (mailbox, catalog, music, needlework...): switch on
  `tags[0].table`, not on the overlay.
* During `ov->hand_ovl->info.move_flag != 0` or hand `act` CLOSE/OPEN/CLOSE2, and while
  `segment.player_anime_timer > 0`, the tag ignores input (`mTG_move_func`, m_tag_ovl.c:8114-8134) — expect
  short "dead" periods after grabs/drops.
* Popup option input is ignored until `tag->scale >= 1.0` (~8 frames).
* The item-name popup is delayed `item_name_wait_time` = 20 frames (16 for catalog tabs) — speak immediately.
* `inv->disp_money` animates toward `wallet` after money-sack operations; speak `Now_Private->inventory.wallet`.
* `mSM_IV_OPEN_EXCHANGE`: B/Start with a held item does NOT return it — it disposes of it
  (drops on ground / releases creature), see `mTG_move_cancel` → `mTG_exchange_proc`.
* Strings: game charset, space padded, may include colour control codes (§4.5).
* Wrapped presents (`mPr_ITEM_COND_PRESENT`) show "Present" in-game; keep it hidden for fairness.
