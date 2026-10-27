# Submenu overlays (everything except inventory / tag / hand) + PC keyboard typing — accessibility research

Repo: `C:/Users/<user>/ACGC-PC-Port` (all paths below are relative to it). Line numbers are from the tree as of this research (master @ 4099d24 "Version 0.9.3").

Scope: `m_map_ovl`, `m_board_ovl`, `m_editor_ovl`, `m_ledit_ovl`, `m_editEndChk_ovl`, `m_address_ovl`, `m_mailbox_ovl`, `m_catalog_ovl`, `m_haniwa_ovl`, `m_haniwaPortrait_ovl`, `m_hboard_ovl`, `m_music_ovl`, `m_mscore_ovl`, `m_needlework_ovl`, `m_design_ovl`, `m_cpedit_ovl`, `m_cporiginal_ovl`, `m_gba_ovl`, `m_calendar_ovl`, `m_diary_ovl`, `m_bank_ovl`, `m_repay_ovl`, `m_notice_ovl`, `m_birthday_ovl`, `m_cpmail_ovl`, `m_cpwarning_ovl`, `m_passwordMake_ovl`, `m_passwordChk_ovl`, `m_timeIn_ovl`, `m_warning_ovl` (not listed but it is a submenu the editor and others open), plus the non-UI "ovl" modules `m_huusui_room_ovl`, `m_mark_room_ovl`, `m_all_grow_ovl`, `m_random_field_ovl`, plus `pc/src/pc_typing.c` / `pc/include/pc_typing.h`.

Inventory/tag/hand overlays are covered by another report, but many overlays here (catalog, mailbox, music, gyroid, needlework, cporiginal, gba, cpmail) delegate their cursor to the tag overlay (`mTG_Ovl_c`), so the minimum needed tag facts are included.

---

## 0. TL;DR for the implementer

* Everything here is reachable by **polling** from one place: `GAME_PLAY* play = (GAME_PLAY*)gamePT;` (only when `gamePT && gamePT->exec == play_main`), `Submenu* sm = &play->submenu;`, then `if (sm->process_status == mSM_PROCESS_PLAY && sm->overlay)` the active overlay type is `sm->current_menu_type` and each overlay's private state is `sm->overlay-><name>_ovl` (struct pointers in `Submenu_Overlay_c`), with generic state in `sm->overlay->menu_info[type]` (`mSM_MenuInfo_c`: `proc_status`, `pre_menu_type`, `next_menu_type`, `data0..data3`).
* **Zero game hooks are strictly required** for any overlay in this report. All text the overlays draw is either in save data / overlay structs (pollable) or in `static` string tables inside the .c files (re-create them in the access layer — the English strings are pasted below). Recommended *optional* tiny hooks are listed in §24 (export of the editor key table, a single post-move call site, and fixes to pc_typing).
* The **text editor** (`mED_Ovl_c`) edits the parent overlay's buffer *in place* (`editor_ovl->input_str` points into the letter/board/name buffer). Diff that buffer + `cursor_idx`/`now_str_len` every frame to produce character echo / deletion / cursor narration. The on-screen keyboard cursor is `select_col`/`select_row` (10x4), the page is `input_mode` (0 letters / 1 signs / 2 marks), `shift_mode` (lower/upper), `arrange` (QWERTY/alphabetical). Key → character tables are pasted verbatim in §3.4.
* `pc_typing.c` already lets a sighted-or-blind user type with the physical keyboard (Tab toggles typing mode while the editor is active). It has a **character-map bug** (`+ / ; \ *` produce heart / music-note / droplet / angry-face / tilde) and a **dead-end** (warnings cannot be dismissed while typing mode is on) — details & fixes §3.8.
* Game text is NOT ASCII: it is the 256-entry AC charset (`CHAR_*` in `include/m_font.h`). A full code→speech table is in §2.
* Priority narration targets (first-play-critical first): `TIMEIN` (clock), `LEDIT` (player name, town name), editor + `EDITENDCHK`, `BOARD`/`ADDRESS` (letters), `MAP`, `CATALOG`, `BANK`/`REPAY`, `NOTICE`, `MSCORE`, `CALENDAR`/`DIARY`, `HANIWA`/`HBOARD`, patterns.

---

## 1. Submenu core architecture

### 1.1 Reaching the submenu

`include/m_play.h:93` — the submenu lives inside the play game object:

```c
    /* 0x1DA8 */ Actor_info actor_info;
    /* 0x1DEC */ Submenu submenu;
    /* 0x1FA4 */ s8 submenu_ground_idx;
```

`include/game.h:79` `extern GAME* gamePT;` and `include/m_play.h:129` `extern void play_main(GAME*);` — `play_init` sets `game->exec = play_main` (`src/game/m_play.c:466`). So:

```c
static Submenu* acc_get_submenu(void) {
    if (gamePT == NULL || gamePT->exec != play_main) return NULL;
    return &((GAME_PLAY*)gamePT)->submenu;
}
```

Only the play scene owns a `Submenu` (`mSM_MODE_OTHER` is never actually used).

Per frame, `Game_play_move_fbdemo_not_move()` (`src/game/m_play.c:502`) calls `mSM_submenu_ctrl(play)` (opens menus on Start/Y/X/A-on-board) then `mSM_submenu_move(&play->submenu)` (line 523). **While a submenu is open (`process_status != mSM_PROCESS_WAIT`), actors and `mMsg_Main` do not run** (lines 525-545): NPC dialogue is frozen under a submenu.

Recommended poll point: anywhere after game logic for the frame (e.g. the access layer's global per-frame update), or an optional one-line `#ifdef TARGET_PC pc_access_submenu_update(play); #endif` right after line 523.

### 1.2 `Submenu` (verbatim, `include/m_submenu.h:150-202`)

```c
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

Enums (`include/m_submenu.h:21-146`), verbatim:

```c
enum { mSM_MODE_IDLE, mSM_MODE_PRERENDER_INIT, mSM_MODE_PRERENDER_WAIT, mSM_MODE_PRERENDER_DONE, mSM_MODE_OTHER, mSM_MODE_NUM };

enum {
    mSM_PROCESS_WAIT,      /* 0: no submenu */
    mSM_PROCESS_PREWAIT,   /* 1: waiting for prerender (screen grab) */
    mSM_PROCESS_LINKWAIT,  /* 2: linking overlay */
    mSM_PROCESS_PLAY,      /* 3: overlay running  <-- only poll overlay structs in this state */
    mSM_PROCESS_END,       /* 4: last frame */
    mSM_PROCESS_NUM
};

enum {
    mSM_MOVE_OUT_RIGHT, mSM_MOVE_IN_RIGHT, mSM_MOVE_OUT_LEFT, mSM_MOVE_IN_LEFT,
    mSM_MOVE_OUT_TOP, mSM_MOVE_IN_TOP, mSM_MOVE_OUT_BOTTOM, mSM_MOVE_IN_BOTTOM,
    mSM_MOVE_NUM
};

enum submenu_overlay {
    mSM_OVL_NONE,         /*  0 */
    mSM_OVL_INVENTORY,    /*  1 */
    mSM_OVL_HBOARD,       /*  2 gyroid message board */
    mSM_OVL_TIMEIN,       /*  3 clock set */
    mSM_OVL_LEDIT,        /*  4 one-line text entry (names etc.) */
    mSM_OVL_MAP,          /*  5 town map */
    mSM_OVL_NOTICE,       /*  6 bulletin board */
    mSM_OVL_REPAY,        /*  7 loan repayment */
    mSM_OVL_MSCORE,       /*  8 town tune editor */
    mSM_OVL_BIRTHDAY,     /*  9 birthday entry */
    mSM_OVL_EDITOR,       /* 10 keyboard/text editor */
    mSM_OVL_MAILBOX,      /* 11 */
    mSM_OVL_BOARD,        /* 12 letter read/write */
    mSM_OVL_ADDRESS,      /* 13 address book */
    mSM_OVL_HANIWA,       /* 14 gyroid storage */
    mSM_OVL_EDITENDCHK,   /* 15 "Is this OK?" */
    mSM_OVL_WARNING,      /* 16 warning popup */
    mSM_OVL_CPMAIL,       /* 17 memory-card letter storage */
    mSM_OVL_CPWARNING,    /* 18 diary privacy question */
    mSM_OVL_CPEDIT,       /* 19 (empty stub) */
    mSM_OVL_CATALOG,      /* 20 Nook catalog */
    mSM_OVL_MUSIC,        /* 21 stereo song picker */
    mSM_OVL_BANK,         /* 22 */
    mSM_OVL_NEEDLEWORK,   /* 23 pattern list */
    mSM_OVL_CPORIGINAL,   /* 24 memory-card patterns */
    mSM_OVL_DESIGN,       /* 25 pattern editor */
    mSM_OVL_GBA,          /* 26 GBA / e-Reader pattern transfer */
    mSM_OVL_DIARY,        /* 27 */
    mSM_OVL_CALENDAR,     /* 28 */
    mSM_OVL_PASSWORDMAKE, /* 29 secret code (generate) */
    mSM_OVL_PASSWORDCHK,  /* 30 secret code (enter) */
    mSM_OVL_NUM
};

enum { mSM_HANIWA_OPEN_ENTRUST, mSM_HANIWA_OPEN_TAKE, mSM_HANIWA_OPEN_NUM };

enum { mSM_BD_OPEN_WRITE, mSM_BD_OPEN_READ, mSM_BD_OPEN_REWRITE, mSM_BD_OPEN_WRITE_ISLAND, mSM_BD_OPEN_READ_ISLAND, mSM_BD_OPEN_NUM };
```

Opening API (`src/game/m_submenu.c:193-208`): `mSM_open_submenu(sm, type, arg0, arg1)` / `_new(.., void* arg2)` / `_new2(.., arg2, int arg3)` just set `menu_type` and `param0..3`. Next frame the overlay engine notices `menu_type != current_menu_type` and constructs it (`mSM_menu_ovl_move`, `src/game/m_submenu_ovl.c:2449`). `param0..3` are copied into `menu_info[type].data0..data3` (`mSM_set_new_start_data`, m_submenu_ovl.c:2131-2190).

### 1.3 `Submenu_Overlay_c` + `mSM_MenuInfo_c` + `mSM_Control_c` (verbatim, `include/m_submenu_ovl.h:64-233`)

```c
enum {
    mSM_OVL_PROC_MOVE,   /* 0: sliding in/out (position animating) */
    mSM_OVL_PROC_PLAY,   /* 1: interactive */
    mSM_OVL_PROC_WAIT,   /* 2: waiting on a child overlay */
    mSM_OVL_PROC_OBEY,   /* 3: waiting on a child (usually EDITENDCHK) / sub-dialog */
    mSM_OVL_PROC_END,    /* 4: closing */
    mSM_OVL_PROC_NUM
};

typedef struct submenu_menu_info_s {
    int menu_type;
    int proc_status;

    int pre_menu_type;            /* parent overlay (mSM_OVL_NONE for root) */
    SUBMENU_PROC pre_move_func;
    SUBMENU_GAME_PROC pre_draw_func;

    int next_menu_type;           /* child overlay currently open on top of this one */

    f32 position[2];
    f32 speed[2];

    char* _28;
    int open_flag;

    int next_proc_status;
    s16 move_drt;
    s16 move_flag;

    int data0;                    /* = param0 */
    int data1;                    /* = param1 (EDITENDCHK/WARNING write their *result* here) */
    void* data2;                  /* = param2 */
    int data3;                    /* = param3 */
} mSM_MenuInfo_c;

typedef struct submenu_control_s {
    SUBMENU_PROC menu_move_func;
    SUBMENU_GAME_PROC menu_draw_func;

    mSM_HAND_MOVE_FUNC hand_move_func;
    mSM_HAND_DRAW_FUNC hand_draw_func;

    mSM_TAG_MOVE_FUNC tag_move_func;
    mSM_TAG_DRAW_FUNC tag_draw_func;

    int stick_release;
    u32 trigger;          /* per-frame "menu trigger" (see 1.5) */
    u32 last_trigger;
    s16 repeat_timer;
    s16 texture_movement_angle;
    f32 texture_pos[2];
    int animation_flag;
} mSM_Control_c;

/* sizeof(struct submenu_overlay_s) == 0xA04 */
struct submenu_overlay_s {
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

`submenu->overlay` points at the single static `ovl_base` in `src/game/m_submenu_ovl.c:44`; it is `bzero`ed in `mSM_menu_ovl_init` (line 2466) at the start of each submenu session.

### 1.4 Overlay stack, focus, lifetime — IMPORTANT caveats

* **Stack**: the top (focused) overlay is `sm->current_menu_type`. Its parent is `menu_info[t].pre_menu_type`, recursively, ending at `mSM_OVL_NONE`. (`mSM_save_before_func`, m_submenu_ovl.c:2241.) Every overlay's move function first calls `menu_info->pre_move_func(submenu)` (the parent's move) and every draw calls `pre_draw_func`, so parents keep running/drawing underneath children.
* **Sub-overlay pointers outlive the overlay.** When a child closes and returns to its parent, its destruct is **not** called (`mSM_return_func`, m_submenu_ovl.c:2275-2311 only calls `dt_proc`s when the *whole* submenu closes). So e.g. `sm->overlay->editor_ovl != NULL` does NOT mean the editor is visible (the board even pokes `editor_ovl->cursor_idx` after the editor closed, m_board_ovl.c:933-937). Always decide "what is open" from the stack, never from pointer non-NULL-ness.
* `menu_info[]` entries also keep stale `data*`/`proc_status` from earlier in the session; gate on being in the stack.
* Each overlay's `*_construct` is called every time it is opened (`mSM_ovl_prog_seg`), re-initialising its state.
* **Focus exception (letters)**: during letter writing the stack is BOARD → ADDRESS → EDITOR, but when the text cursor moves onto the recipient name the ADDRESS overlay becomes interactive while EDITOR stays `current_menu_type` (frozen). Detect with `menu_info[mSM_OVL_ADDRESS].proc_status == mSM_OVL_PROC_PLAY` while ADDRESS is in the stack (see §7/§8).
* Also "Obey" parents (board/notice/diary/mscore/design/cpmail) sit in `mSM_OVL_PROC_OBEY`/`WAIT` while EDITENDCHK/WARNING/editor is on top; they read the child's result from `menu_info[child].data1` when `menu_info[child].proc_status == MOVE && next_proc_status == END`. The access layer can do the same to announce outcomes ("Letter saved", "Post written").

Suggested helper:

```c
static int acc_sm_stack(Submenu* sm, int out[8]) {   /* out[0] = focused */
    int n = 0, t = sm->current_menu_type;
    while (t > mSM_OVL_NONE && t < mSM_OVL_NUM && n < 8) {
        out[n++] = t;
        t = sm->overlay->menu_info[t].pre_menu_type;
    }
    return n;
}
```

Overlays that load the tag/hand/inventory helpers (`mSM_set_other_seg` flg_table, m_submenu_ovl.c:1989-2037): INVENTORY, MAILBOX, HANIWA (+gyroid portrait), CPMAIL, MUSIC → item+tag+hand; CPEDIT, CATALOG, NEEDLEWORK → tag+hand; HBOARD → gyroid portrait only. CPORIGINAL/GBA are only ever opened from NEEDLEWORK so they inherit tag/hand.

### 1.5 Menu input ("trigger") — what the overlays read

`mSM_make_trigger_data` (m_submenu_ovl.c:2204-2239):

```c
    int trigger = (getButton() & 0xF) | getTrigger();     /* C-stick held + all newly pressed buttons */
#ifdef PC_ENHANCEMENTS
    trigger |= (getButton() & (BUTTON_DUP | BUTTON_DDOWN | BUTTON_DLEFT | BUTTON_DRIGHT)) >> 8;  /* D-pad -> C bits */
    trigger &= ~(BUTTON_DUP | BUTTON_DDOWN | BUTTON_DLEFT | BUTTON_DRIGHT);
#endif
    if (gamePT->mcon.move_pR > 0.5f) { ... trigger |= add_trigger[angle/90deg]; }   /* main stick -> C bits */
    /* identical trigger as last frame -> auto-repeat: 25 frames initial, then every 3 */
    control->trigger = trigger;
```

So in "menu" overlays the **direction** is `BUTTON_CUP/CDOWN/CLEFT/CRIGHT` bits of `sm->overlay->menu_control.trigger`, fed by main stick (WASD), C-stick (arrow keys) and D-pad (IJKL) all at once, with auto-repeat. Button bits (`include/types.h:114-129`): `CRIGHT 0x1, CLEFT 0x2, CDOWN 0x4, CUP 0x8, R 0x10, L 0x20, X 0x40, Y 0x80, DRIGHT 0x100, DLEFT 0x200, DDOWN 0x400, DUP 0x800, START 0x1000, Z 0x2000, B 0x4000, A 0x8000`.

Default PC keyboard bindings (`pc/src/pc_keybindings.c:6-31`): A=Space, B=LShift, X=X, Y=Y, Start=Enter, Z=Z, L=Q, R=E, stick=WASD, C-stick=arrows, D-pad=IJKL. (Esc = PC pause menu.)

The **editor, notice board, calendar (stick area only) and pattern editor** additionally/instead read raw `getButton()/getTrigger()/chkTrigger()/chkButton()` and `gamePT->mcon.move_angle` — noted per overlay. In particular the editor's on-screen keyboard is driven ONLY by the main stick (WASD), and its text caret ONLY by the D-pad (IJKL); arrow keys (C-stick) do nothing in the editor.

### 1.6 Common accessors used below

`include/m_common_data.h:341-355`:

```c
#define Common_Get(name) (common_data.name)
#define Common_GetPointer(name) (&common_data.name)
#define Common_Set(name, value) (common_data.name = (value))
#define Save_Get(name) (Common_Get(save.save.name))
#define Save_GetPointer(name) (Common_GetPointer(save.save.name))
#define Now_Private (Common_Get(now_private))
```

`Common_Get(now_private)` (Private_c*), `Common_Get(now_home)` (mHm_hs_c*), `Common_Get(player_no)`, `Common_Get(time.rtc_time)` (lbRTC_time_c), `Save_Get(land_info).name` (u8[8] town name), `Save_Get(animals)` (Animal_c[15]), `Save_Get(homes[i])`, `Save_Get(noticeboard[i])`, `Save_Get(private_data[i])`.

Useful game helpers:
* `mMl_strlen(u8* str, int size, u8 end_char)` → length ignoring trailing `end_char` (usually `CHAR_SPACE`). AC strings are fixed-size, space-padded, not NUL-terminated.
* `void mIN_copy_name_str(u8* str, mActor_name_t item_no)` (`include/m_item_name.h:43`) → 16-byte (`mIN_ITEM_NAME_LEN`) space-padded item name. `int mIN_get_item_article(item)`.
* `void mNpc_GetNpcWorldNameAnm(u8* dst, AnmPersonalID_c*)` villager name.
* `u32 mSP_ItemNo2ItemPrice(mActor_name_t)` (`include/m_shop.h:221`).
* `void mSC_get_event_name_str(u8* buf, int buf_len, int soncho_event)` (`include/m_soncho.h:131`) event names.
* `u32 mFI_BkNum2BlockKind(int bx, int bz)` acre kind flags (`include/m_field_info.h:259`).

---

## 2. AC character set → speech (needed by every overlay)

All in-game strings are `u8` codes from `include/m_font.h:14-273` (`TOTAL_CHARS 256`). ASCII positions 0x20-0x7E are *mostly* ASCII but several slots are re-used. Complete table (decimal code: glyph / suggested spoken name):

| code | glyph | | code | glyph | | code | glyph |
|---|---|---|---|---|---|---|---|
| 0 | ¡ | | 1 | ¿ | | 2 | Ä |
| 3 | À | | 4 | Á | | 5 | Â |
| 6 | Ã | | 7 | Å | | 8 | Ç |
| 9 | È | | 10 | É | | 11 | Ê |
| 12 | Ë | | 13 | Ì | | 14 | Í |
| 15 | Î | | 16 | Ï | | 17 | Ð |
| 18 | Ñ | | 19 | Ò | | 20 | Ó |
| 21 | Ô | | 22 | Õ | | 23 | Ö |
| 24 | Ø (CHAR_OE) | | 25 | Ù | | 26 | Ú |
| 27 | Û | | 28 | Ü | | 29 | ß |
| 30 | Þ | | 31 | à | | 32 | space |
| 33 | ! | | 34 | " | | **35** | **á** |
| **36** | **â** | | 37 | % | | 38 | & |
| 39 | ' | | 40 | ( | | 41 | ) |
| **42** | **~ (tilde)** | | **43** | **heart** | | 44 | , |
| 45 | - (dash) | | 46 | . | | **47** | **music note** |
| 48-57 | 0-9 | | 58 | : | | **59** | **droplet (sweat)** |
| 60 | < | | 61 | = | | 62 | > |
| 63 | ? | | 64 | @ | | 65-90 | A-Z |
| **91** | **ã** | | **92** | **anger mark** | | **93** | **ä** |
| **94** | **å** | | 95 | _ | | **96** | **ç** |
| 97-122 | a-z | | **123** | **è** | | **124** | **é** |
| **125** | **ê** | | **126** | **ë** | | 127 | (control code — message engine only) |
| 128 | (message tag) | | 129 | ì | | 130 | í |
| 131 | î | | 132 | ï | | 133 | · (middle dot) |
| 134 | ð | | 135 | ñ | | 136 | ò |
| 137 | ó | | 138 | ô | | 139 | õ |
| 140 | ö | | 141 | ø (CHAR_oe) | | 142 | ù |
| 143 | ú | | 144 | – (hyphen/en dash) | | 145 | û |
| 146 | ü | | 147 | ý | | 148 | ÿ |
| 149 | þ | | 150 | Ý | | 151 | ¦ broken bar |
| 152 | § | | 153 | ª | | 154 | º |
| 155 | ‖ double bar | | 156 | µ | | 157 | ³ |
| 158 | ² | | 159 | ¹ | | 160 | ¯ macron |
| 161 | ¬ | | 162 | Æ | | 163 | æ |
| 164 | „ (low quote) | | 165 | « | | 166 | » |
| 167 | sun | | 168 | cloud | | 169 | umbrella |
| 170 | wind | | 171 | snowman | | 172 | "lines converging right" |
| 173 | "lines converging left" | | 174 | / | | 175 | ∞ |
| 176 | circle | | 177 | cross (×-mark) | | 178 | square |
| 179 | triangle | | 180 | + | | 181 | lightning |
| 182 | ♂ male | | 183 | ♀ female | | 184 | flower |
| 185 | star | | 186 | skull | | 187 | surprised face |
| 188 | happy face | | 189 | sad face | | 190 | angry face |
| 191 | smiling face | | 192 | × multiply | | 193 | ÷ |
| 194 | hammer | | 195 | ribbon | | 196 | letter (envelope) |
| 197 | money | | 198 | paw | | 199 | squirrel(?) face |
| 200 | cat face | | 201 | rabbit face | | 202 | octopus(?) |
| 203 | cow face | | 204 | pig face | | **205** | **new line** (CHAR_NEW_LINE) |
| 206 | fish | | 207 | bug | | 208 | ; |
| 209 | # | | 210 | short space | | 211 | wide space |
| 212 | key | | 213 | “ | | 214 | ” |
| 215 | ‘ | | 216 | ’ | | 217 | Œ (CHAR_ETHEL) |
| 218 | œ | | 219 | superscript e | | 220 | superscript er |
| 221 | superscript re | | 222 | \ backslash | | 223-255 | unused/unknown |

(Names marked "(?)" are uncertain in the decomp comments.) Recommendation: build `static const char* acc_char_utf8[256]` (for whole-text reading — screen readers handle "é" fine) and `static const char* acc_char_name[256]` (for single-character echo: "space", "new line", "heart", "capital A"…).

Message strings from the message system contain control codes starting with 127 (`CHAR_CONTROL_CODE`); overlay strings in this report never do.

---

## 3. Text editor — `m_editor_ovl.c` (`mSM_OVL_EDITOR` = 10)

### 3.1 Purpose / who opens it

The on-screen keyboard + caret used for all free-text entry. It never owns a buffer: it edits `menu_info[EDITOR].data2` in place and its parent draws the text (letter, notice post, name box…). `src/game/m_editor_ovl.c` (2635 lines), header `include/m_editor_ovl.h`.

Callers (all `mSM_open_submenu_new2(sm, mSM_OVL_EDITOR, type, data1, data2, data3)`):

| opener (file:line) | `data0` type | `data1` (input_length / chars per line, 0 = parent-defined) | `data2` buffer | `data3` line width px |
|---|---|---|---|---|
| `m_address_ovl.c:281`, `:728` (letter, first open / re-open) | `mED_TYPE_BOARD` | `MAIL_HEADER_BASE_LEN` (32) | `board_ovl->mail.content.body` | 192 (`mBD_MAX_WIDTH`) |
| `m_board_ovl.c:925` ("Rewrite" after Is-this-OK) | `mED_TYPE_BOARD` | 0 → 32, len = `board_ovl->lengths[BODY]` | body | 192 (`MAIL_BODY_LEN` passed) |
| `m_hboard_ovl.c:229` | `mED_TYPE_HBOARD` | 32 | `Save_Get(homes[data1].haniwa.message)` (128 B) | 192 |
| `m_notice_ovl.c:175`, `:354` | `mED_TYPE_NOTICE` | 32 / 0 | `notice_ovl->post.message` (192 B) | 192 |
| `m_ledit_ovl.c:305` | `mED_TYPE_LEDIT` | `mLE_win_data[t].edit_max` | name buffer | `edit_col_max` (80/120/160) |
| `m_tag_ovl.c:7045` (memory-card mail folder rename) | `mED_TYPE_CP_TITLE` | `mCD_KEEP_MAIL_FOLDER_NAME_LEN` (12) | `card_mail->folder_names[page]` | `mCM_FOLDER_NAME_MAX_WIDTH` 120 |
| `m_tag_ovl.c:7193` (memory-card pattern folder rename) | `mED_TYPE_CP_TITLE` | `mCO_FOLDER_NAME_LEN` (12) | folder name | 120 |
| `m_diary_ovl.c:472`, `:479` | `mED_TYPE_DIARY` | 32 / 0 | `diary_ovl->current_entry->text` (992 B) | 192 |
| `m_passwordMake_ovl.c:210` | `mED_TYPE_PASSWORDMAKE` | 0 → `LAND_NAME_SIZE` | `passwordMake_ovl->town_name` | 80 |
| `m_passwordChk_ovl.c:181` | `mED_TYPE_PASSWORDCHK` | 0 → `mPC_STR_SIZE` (14) | `passwordChk_ovl->line0` | 168 |

Max lines by type (`mED_init`, line 679): `static s16 edit_line[mED_TYPE_NUM] = { 6, 4, 6, 1, 1, 31, 1, 1 };` (BOARD body 6, HBOARD 4, NOTICE 6, LEDIT 1, CP_TITLE 1, DIARY 31, PW 1, PW 1).

### 3.2 Struct and enums (verbatim, `include/m_editor_ovl.h:28-155`)

```c
#define mED_COLUMNS 10
#define mED_ROWS 4

#define mED_NG_WORD_START 0x74A
#define mED_NG_WORD_NUM 14

enum {
  mED_TYPE_BOARD,
  mED_TYPE_HBOARD,
  mED_TYPE_NOTICE,
  mED_TYPE_LEDIT,
  mED_TYPE_CP_TITLE,
  mED_TYPE_DIARY,
  mED_TYPE_PASSWORDMAKE,
  mED_TYPE_PASSWORDCHK,

  mED_TYPE_NUM
};

enum {
  mED_STICK_AREA_LEFT,
  mED_STICK_AREA_TOP_LEFT,
  mED_STICK_AREA_TOP,
  mED_STICK_AREA_TOP_RIGHT,
  mED_STICK_AREA_RIGHT,
  mED_STICK_AREA_BOTTOM_RIGHT,
  mED_STICK_AREA_BOTTOM,
  mED_STICK_AREA_BOTTOM_LEFT,
  mED_STICK_AREA_CENTER,

  mED_STICK_AREA_NUM
};

enum {
  mED_COMMAND_NONE,
  mED_COMMAND_CURSOL_RIGHT,
  mED_COMMAND_CURSOL_LEFT,
  mED_COMMAND_CURSOL_UPPER,
  mED_COMMAND_CURSOL_LOWER,
  mED_COMMAND_END_EDIT,
  mED_COMMAND_BACKSPACE,
  mED_COMMAND_EXCHANGE_CODE,
  mED_COMMAND_OUTPUT_CODE,
  mED_COMMAND_9,           /* "button held, waiting for repeat" */

  mED_COMMAND_NUM
};

enum { mED_SHIFT_LOWER, mED_SHIFT_UPPER, mED_SHIFT_NUM };
enum { mED_ARRANGE_QWERTY, mED_ARRANGE_ALPHA, mED_ARRANGE_NUM };
enum { mED_INPUT_MODE_LETTER, mED_INPUT_MODE_SIGN, mED_INPUT_MODE_MARK, mED_INPUT_MODE_NUM };
enum { mED_LINETYPE_SINGLE, mED_LINETYPE_MULTI, mED_LINETYPE_PW, mED_LINETYPE_NUM };
enum { mED_LINE_OK, mED_LINE_NEWLINE, mED_LINE_WIDTH_OVER, mED_LINE_NUM_OVER, mED_LINE_NUM };

typedef void (*mED_ENDCODE_DRAW_PROC)(Submenu*, GAME*, f32, f32);
typedef void (*mED_CURSOL_DRAW_PROC)(Submenu*, GAME*, f32, f32);

struct editor_ovl_s {
  u8 stick_area;            /* mED_STICK_AREA_* of main stick this frame */
  u8 stick_area_changed;
  u8 select_col;            /* on-screen keyboard column 0..9 */
  u8 select_row;            /* on-screen keyboard row 0..3 */
  u8 stick_area_held_frames;
  u8 input_mode;            /* mED_INPUT_MODE_* : keyboard page */
  u8 shift_mode;            /* mED_SHIFT_* */
  u8 arrange;               /* mED_ARRANGE_* */
  int last_buttons;
  s16 cursol_opacity_step;
  u8 _0E;
  u8 _0F;
  u8 _10;
  u8 command;               /* mED_COMMAND_* chosen this frame (persists until next move) */
  u8 _12;
  u8 now_code;              /* character being inserted (OUTPUT_CODE) */
  u8 _14;
  u8 command_processed;     /* TRUE if this frame's command changed something */
  s16 cursor_idx;           /* caret index into input_str (0..now_str_len) */
  s16 input_length;         /* chars per line (multi-line) or max chars (single-line) */
  s16 max_line_no;          /* number of lines allowed */
  s16 line_width;           /* max pixel width of a line */
  s16 now_str_len;          /* current text length in input_str */
  s16 exchange_code;        /* char that X would turn the char before the caret into, or -1 */
  s16 _22;                  /* caret column (chars into current visual line) */
  s16 _24;                  /* caret line (0-based visual line, after word-wrap by width) */
  s16 _26;                  /* caret x in pixels within the line */
  u8* input_str;            /* buffer being edited (points into the parent's data!) */
  mED_ENDCODE_DRAW_PROC end_code_draw;
  mED_CURSOL_DRAW_PROC cursol_draw;
  u8 _34;
#ifdef TARGET_PC
  f32 button_repeat_accum;
  f32 stick_repeat_accum;
  f32 cursol_opacity_accum;
#endif
};
```

Instance: `static mED_Ovl_c edit_ovl_data;` (`m_editor_ovl.c:2613`), pointer `sm->overlay->editor_ovl`.

`_22/_24/_26` are recomputed at the end of every `mED_move_Play` by `mED_get_col_line_width(menu_info, editor_ovl, &_22, &_24, &_26, cursor_idx)` (line 1873) — i.e. they are the visual (wrapped) caret column/line/x. Wrapping is by **pixel width** (`mFont_GetCodeWidth`) against `line_width`, not by character count; `CHAR_NEW_LINE` (205) forces a break.

### 3.3 Proc flow

`mED_editor_ovl_move` (line 1894): `pre_move_func` (parent) then `{Move, Play, Wait, none, End}[proc_status]`.

* Construct (line 2615): `mED_init` (sets keyboard to letters/lower/QWERTY, col=row=0; reads `data0..3`; caret at 0, or for DIARY at end/at saved position) → `move_chg_base_proc(menu_info, mSM_MOVE_IN_BOTTOM)` (slides in, proc MOVE→PLAY) → plays SE 0x59 for CP_TITLE/LEDIT/HBOARD.
* `mED_move_Play` (line 1764): if the address book is active (letter header ON_NAME) it freezes; else per frame: (PC typing queue, see 3.7) or `mED_set_stick_area` + `mED_move_keyboard_cursor` + `mED_set_command`; then the per-type edit function `mED_edit_func[data0]` = `{letter, multi_line, multi_line, single_line, single_line, diary, pw_make, pw_chk}`; if `command_processed`: SE + recompute `exchange_code`.
* Warnings: `mED_open_warning_window` (line 56) → opens `mSM_OVL_WARNING` with `mWR_WARNING_WORD_OVER` ("You don't have room / to write any more.") or `mWR_WARNING_PW_CHK`; editor goes to WAIT (`mED_move_Wait`, line 1878) until the warning closes.
* End: `mED_end_edit_func` (line 1040) → `move_chg_base_proc(menu_info, mSM_MOVE_OUT_BOTTOM)`; parents watch `menu_info[mSM_OVL_EDITOR].next_proc_status == mSM_OVL_PROC_END`. `mED_move_End` (line 1884) clears `g_pc_editor_active`.

### 3.4 On-screen keyboard: layout tables (verbatim, `mED_get_code`, lines 63-138)

```c
static int mED_get_code(mED_Ovl_c* editor_ovl, int col, int row) {
    static u8 letterS_table[] = {      /* QWERTY, lowercase */
        0x21, 0x3f, 0x22, 0x2d, 0x2a, 0x90, 0x27, 0xd0,
        0x3a, 0xd4, 0x71, 0x77, 0x65, 0x72, 0x74, 0x79,
        0x75, 0x69, 0x6f, 0x70, 0x61, 0x73, 0x64, 0x66,
        0x67, 0x68, 0x6a, 0x6b, 0x6c, 0xcd, 0x7a, 0x78,
        0x63, 0x76, 0x62, 0x6e, 0x6d, 0x2c, 0x2e, 0x20,
    };
    static u8 letterS_table2[] = {     /* ALPHA, lowercase */
        0x21, 0x3f, 0x22, 0x2d, 0x2a, 0x90, 0x27, 0xd0,
        0x3a, 0x85, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66,
        0x67, 0x68, 0x69, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e,
        0x6f, 0x70, 0x71, 0x72, 0x73, 0xcd, 0x74, 0x75,
        0x76, 0x77, 0x78, 0x79, 0x7a, 0x2c, 0x2e, 0x20,
    };
    static u8 letterL_table[] = {      /* QWERTY, uppercase (digits on row 0) */
        0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38,
        0x39, 0x30, 0x51, 0x57, 0x45, 0x52, 0x54, 0x59,
        0x55, 0x49, 0x4f, 0x50, 0x41, 0x53, 0x44, 0x46,
        0x47, 0x48, 0x4a, 0x4b, 0x4c, 0xcd, 0x5a, 0x58,
        0x43, 0x56, 0x42, 0x4e, 0x4d, 0x2c, 0x2e, 0x20,
    };
    static u8 letterL_table2[] = {     /* ALPHA, uppercase */
        0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38,
        0x39, 0x30, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46,
        0x47, 0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4d, 0x4e,
        0x4f, 0x50, 0x51, 0x52, 0x53, 0xcd, 0x54, 0x55,
        0x56, 0x57, 0x58, 0x59, 0x5a, 0x2c, 0x2e, 0x20,
    };
    static u8 sign_table[] = {
        0xd1, 0x3f, 0x22, 0x2d, 0x2a, 0x90, 0x85, 0xd0,
        0x3a, 0xa2, 0x25, 0x26, 0x40, 0x5f, 0xa0, 0xae,
        0x97, 0xc0, 0xc1, 0x3d, 0x28, 0x29, 0x3c, 0x3e,
        0xa5, 0xa6, 0xac, 0xad, 0xb4, 0xcd, 0x1d, 0x1e,
        0x86, 0x98, 0x9b, 0x9c, 0xa1, 0x2c, 0x2e, 0x20,
    };
    static u8 mark_table[] = {
        0x2b, 0xb9, 0x2f, 0x3b, 0x5c, 0xb8, 0xc6, 0xb6,
        0xb7, 0xaf, 0xb0, 0xb1, 0xb2, 0xb3, 0xba, 0xbb,
        0xbc, 0xbd, 0xbe, 0xbf, 0xa7, 0xa8, 0xa9, 0xab,
        0xaa, 0xb5, 0xc2, 0xc3, 0xc4, 0xcd, 0xc7, 0xc8,
        0xc9, 0xca, 0xcb, 0xcc, 0xc5, 0xce, 0xcf, 0x20,
    };
    static u8* dataS_table[]  = { letterS_table,  sign_table, mark_table };
    static u8* dataS_table2[] = { letterS_table2, sign_table, mark_table };
    static u8* dataL_table[]  = { letterL_table,  sign_table, mark_table };
    static u8* dataL_table2[] = { letterL_table2, sign_table, mark_table };
    static u8** data_table[2][2] = { { dataS_table, dataL_table }, { dataS_table2, dataL_table2 } };

    u8* table = data_table[editor_ovl->arrange][editor_ovl->shift_mode][editor_ovl->input_mode];
    int idx = col + row * mED_COLUMNS;
    return table[idx];
}
```

Decoded grids (index = col + row*10). In every page **(col 9,row 2) = New line** (0xCD) and **(col 9,row 3) = Space** (0x20); in letter/sign pages (7,3)=`,` (8,3)=`.`:

* Letters, QWERTY, lower: row0 `! ? " - ~ – ' ; : [key-symbol]` / row1 `q w e r t y u i o p` / row2 `a s d f g h j k l [NEWLINE]` / row3 `z x c v b n m , . [SPACE]`
* Letters, QWERTY, upper (L): row0 `1 2 3 4 5 6 7 8 9 0` / row1 `Q W E R T Y U I O P` / row2 `A S D F G H J K L [NL]` / row3 `Z X C V B N M , . [SP]`
* Letters, ALPHA, lower: row0 `! ? " - ~ – ' ; : ·` / row1 `a b c d e f g h i j` / row2 `k l m n o p q r s [NL]` / row3 `t u v w x y z , . [SP]`
* Letters, ALPHA, upper: row0 `1..0` / row1 `A..J` / row2 `K..S [NL]` / row3 `T..Z , . [SP]`
* Signs (shift ignored): row0 `# ? " - ~ – · ; : Æ` / row1 `% & @ _ ¯ / ¦ × ÷ =` / row2 `( ) < > « » [converge-right] [converge-left] + [NL]` / row3 `ß Þ ð § ‖ µ ¬ , . [SP]`
* Marks (shift ignored): row0 `heart star note droplet anger flower paw male female infinity` / row1 `circle cross square triangle skull surprised happy sad angry smile` / row2 `sun cloud umbrella snowman wind lightning hammer ribbon letter [NL]` / row3 `squirrel cat rabbit octopus cow pig money fish bug [SP]`

Because these tables are function-`static`, the access layer must either duplicate them (they're small; paste above) or call a tiny exported wrapper (optional hook, §24).

### 3.5 Input → command → buffer mutation

Raw controls (`mED_set_command` line 507 and helpers):
* **Main stick (WASD)** → `mED_set_stick_area` (line 140) → 4-way area (diagonals keep previous) → `mED_move_keyboard_cursor` (line 258): moves `select_col/select_row` by 1, clamped 0..9 / 0..3, auto-repeat after 16 frames then every 4; SE 0x411 on actual move.
* **Start** → `END_EDIT`. **X** → `EXCHANGE_CODE` (cycle accent/variant of the char *before* the caret). **B** → `BACKSPACE`. **D-pad (IJKL)** → `CURSOL_LEFT/RIGHT/UPPER/LOWER` (move caret; with 30/6/2-frame repeat).
* **L** toggles `shift_mode` (only audible in letters page, SE 0x37). **Z** toggles `arrange`. **Y** cycles `input_mode` LETTER→SIGN→MARK→LETTER and resets shift to lower.
* **A** → `now_code = mED_get_code(col,row)` → `OUTPUT_CODE` (rejects `CHAR_SPACE_3`). **R** → inserts `CHAR_SPACE` (space shortcut).

Insertion (`mED_output_code`, line 800) — insert at caret, shift tail right:

```c
static void mED_output_code(mED_Ovl_c* editor_ovl) {
    int len = editor_ovl->now_str_len;
    u8* output_p = editor_ovl->input_str + len;
    int i;

    for (i = len; i > editor_ovl->cursor_idx; i--) {
        output_p[0] = output_p[-1];
        output_p--;
    }

    editor_ovl->cursor_idx++;
    editor_ovl->now_str_len++;
    output_p[0] = editor_ovl->now_code;
    editor_ovl->command_processed = TRUE;
}
```

Guards before insertion:
* single-line (`mED_input_single_line`, line 834): rejects newline; requires `now_str_len < input_length` and pixel width of line + char ≤ `line_width`, else WORD_OVER warning.
* multi-line (`mED_input_multi_line_R`, line 848): builds the would-be string in a 1000-byte temp buffer and runs `mED_get_col_line_width`; inserts only if result is `mED_LINE_OK` (or NEWLINE on last line); total capacity `input_length * max_line_no`.
* footer of letters (`mED_input_footer_line*`, lines 1331-1370): right-aligned signature, can eat a leading space.
* password check (`mED_input_pw_chk_line`, line 923): fixed 14-char lines, overwrite/shift; auto-advances line0→line1.

Backspace (`mED_backspace_func`, line 1045): caret−1, shift tail left, pad last with `CHAR_SPACE`.

Caret moves: LEFT/RIGHT ±1 (`RIGHT` at end of text inserts a space!, line 982-1000); UP/DOWN change visual line `_24` and re-find index via `mED_set_idxcol_inLineWidth` (line 604); DOWN on the last line at end inserts a newline (line 1030-1037).

Exchange (`mED_get_exchange_code` line 1081 / `mED_exchange_code_func` line 1096): replaces `input_str[cursor_idx-1]` with `mED_ornament_table[c]` (table at lines 19-54). It is a cycle, e.g. `a → à → á → â → ã → ä → å → a`, `e → è → é → ê → ë → e`, `! ↔ ¡`, `? ↔ ¿`. `exchange_code` (−1 if no variant) is recomputed after every processed command, so the access layer can announce "X: changes to é" proactively.

End-of-edit validation for single-line types (`mED_edit_func_single_line` line 1216): for `mED_TYPE_LEDIT` only — all-spaces (`mED_all_space_check`, line 1119) or an NG-word (`mED_ng_word_check`, 14 strings from string table 0x74A, line 1154) **clears the whole field** and plays error SE 0x1003 instead of ending. Announce "Name cannot be blank / not allowed — field cleared".

Letter specifics (`mED_edit_func_letter`, line 1517; `mED_move_letter_table`, line 1452): the letter has 3 fields `board_ovl->field` (HEADER 0 / BODY 1 / FOOTER 2). D-pad Up/Down that isn't consumed by caret movement switches field, re-pointing `input_str` at `mail.content.header|body|footer`, `input_length` ← `{MAIL_HEADER_LEN(24), 32, MAIL_FOOTER_LEN(32)}`, `line_width` ← `{112,192,192}`, `max_line_no` ← BODY?6:1. Header has the recipient name *inserted at* `mail.content.header_back_start` (not stored in the header buffer); moving the caret across that point sets `board_ovl->header_pos = mBD_HEADER_POS_ON_NAME` which hands control to the address book (§8).

Password-make specifics (`mED_edit_func_pw_make`, line 1638): two fields (`passwordMake_ovl->selected_idx` TOWN/PLAYER); Down/Start on town moves to player name; Start on player (non-empty) ends.

### 3.6 SE the game already plays (audio cues already present)

`mED_set_se` (line 750): per command `{0, 0x35,0x35,0x35,0x35 (caret), 0x5F (end), 0x1034 (backspace), 0x36 (exchange), 0x33 (output), 0}`; OUTPUT_CODE actually plays a per-character "voice" blip (`sAdo_VoiceSe(mMsg_sound_voice_get_for_editor(code))`). Keyboard cursor move SE 0x411; page/shift/arrange SE 0x37; error 0x1003. None of these identify the character → speech required.

### 3.7 PC keyboard typing (`pc/src/pc_typing.c`, `pc/include/pc_typing.h`)

Compiled when `KEYBOARD_TYPING` is defined (`pc/CMakeLists.txt:42`, on by default). Header (verbatim essentials):

```c
#define PC_TYPING_QUEUE_SIZE 32
#define PC_TYPING_CMD_BACKSPACE 256
#define PC_TYPING_CMD_LEFT      257
#define PC_TYPING_CMD_RIGHT     258
#define PC_TYPING_CMD_UP        259
#define PC_TYPING_CMD_DOWN      260
#define PC_TYPING_CMD_ENTER     261

typedef struct { int entries[PC_TYPING_QUEUE_SIZE]; int head; int tail; int count; } PCTypingQueue;

extern int g_pc_typing_mode;      /* Tab toggles; 1 = keyboard types text */
extern int g_pc_editor_active;    /* set by m_editor_ovl while the editor is running */
extern PCTypingQueue g_pc_typing_queue;
void pc_typing_queue_clear(void);
void pc_typing_queue_push(int code);
int  pc_typing_queue_pop(int* out);
int  pc_utf8_to_game_code(const char* text);
void pc_typing_handle_event(const SDL_Event* event);
void pc_typing_update(void);
```

Flow:
1. `pc_platform_poll_events()` (`pc/src/pc_main.c:163-240`) calls `pc_typing_update()` first (turns typing mode off if `g_pc_editor_active` became 0), then for `SDL_KEYDOWN` (unless paused/F3/Esc) and `SDL_TEXTINPUT` calls `pc_typing_handle_event`.
2. `pc_typing_handle_event` (pc_typing.c:99-138): **Tab** (non-repeat, only if `g_pc_editor_active`) toggles `g_pc_typing_mode` and `SDL_StartTextInput()/SDL_StopTextInput()`. In typing mode: Backspace/Enter/KP-Enter/arrow keys push CMD codes; `SDL_TEXTINPUT` UTF-8 is mapped per char with `pc_utf8_to_game_code` and pushed.
3. While `g_pc_typing_mode && g_pc_editor_active`, `PADRead` (`pc/src/pc_pad.c:63-101`) **ignores the keyboard→pad mapping entirely** (gamepad still works).
4. `mED_move_Play` (m_editor_ovl.c:1813-1855): sets `g_pc_editor_active = 1`; pops **one** queue entry per frame; maps 256→BACKSPACE, 257→LEFT, 258→RIGHT, 259→UP, 260→DOWN, 261→ (`max_line_no <= 1` ? `END_EDIT` : insert `CHAR_NEW_LINE`), else `now_code = typed; command = OUTPUT_CODE`. If something was popped, the stick/keyboard/button logic is skipped that frame. The per-type edit function then applies it exactly like an on-screen key press (all guards/warnings apply).
5. `mED_editor_ovl_draw` (line 2577-2589) draws "Keyboard Typing (Tab): On/Off" at the top.
6. `mED_move_End` sets `g_pc_editor_active = 0`.

Character mapping `pc_utf8_to_game_code` (pc_typing.c:36-97): ASCII table + Latin-1 2-byte sequences (U+00A1, U+00BF, U+00C0-U+00FF → CHAR_* accented letters); everything else → −1 (dropped).

### 3.8 pc_typing problems that matter for blind users (report, do not fix here)

1. **Wrong ASCII mappings** (the ASCII table assumes AC = ASCII): `'*'`→42 = `~`; `'+'`→43 = **heart**; `'/'`→47 = **music note**; `';'`→59 = **droplet**; `'\\'`→92 = **anger mark**. Unmapped though representable: `'#'`(209), `'~'`(42), `'|'`(151 ¦). Correct targets: `#`→209, `+`→180, `/`→174, `;`→208, `\\`→222, `~`→42, `*`→none (or 192 ×). A blind user typing "a/b" silently gets a music note.
2. **Dead end on warnings**: `g_pc_editor_active` stays 1 while the editor is in WAIT under a WARNING popup (only cleared in `mED_move_End`), so in typing mode the keyboard cannot press A/B/Start to dismiss the warning; the user must press Tab first. Narrate "Press Tab, then Space to dismiss" or fix by clearing/setting `g_pc_editor_active` in `mED_move_Wait/Play`.
3. **Enter semantics**: in multi-line fields Enter inserts a new line; to finish you must Tab out of typing mode and press Enter (=Start). In the letter header/footer (`max_line_no == 1`) Enter ends the *whole* letter edit. Announce this.
4. Tab toggling is silent apart from the on-screen label → speak "Typing mode on/off" by polling `g_pc_typing_mode`.
5. No typing-mode shortcut for X (accent cycling) or for symbols/marks not on a PC keyboard (heart, star…). Suggest extra hotkeys (e.g. Ctrl+H heart) in the access layer that push codes onto `g_pc_typing_queue` with `pc_typing_queue_push()` — it is a public API.
6. The queue is popped one entry per game frame and silently drops input beyond 32 entries (paste-safety only).
7. Typed characters still go through the editor's guards, so overflow yields the WORD_OVER warning (with the dead-end above).

### 3.9 Narration recommendations — editor

State to shadow each frame (only while EDITOR is in the stack): `input_mode, shift_mode, arrange, select_col, select_row, cursor_idx, now_str_len, _24 (line), input_str` (copy of `now_str_len`+1 bytes, max 1000), `g_pc_typing_mode`, plus parent context.

* **On open** (EDITOR becomes current, proc MOVE→PLAY): context title + current text + help. Context from `menu_info[EDITOR].data0` and parent: BOARD "Writing letter to <name>. Body:", NOTICE "Bulletin board post", HBOARD "Gyroid message", LEDIT → LEDIT title (§6), CP_TITLE "Folder name", DIARY "Diary, <month>", PASSWORDMAKE "Secret code: town name / player name", PASSWORDCHK "Secret code line 1/2". Then "Keyboard: letters, lowercase. Typing mode off — press Tab to type with your keyboard."
* **Keyboard cursor** (`select_col/row` change): speak the key under the cursor (decode via tables §3.4 + names §2): "q", "New line", "Space", "heart". Optionally "row 2 column 5" on demand.
* **Page/shift/arrange change**: "Letters" / "Symbols" / "Marks"; "Capitals" / "Lowercase" (letters page only; note uppercase QWERTY row 0 becomes digits); "QWERTY layout" / "Alphabetical layout".
* **Insert** (`now_str_len` +1 and `cursor_idx` +1): echo inserted char (`input_str[cursor_idx-1]`, == `now_code`). When a word ends (space/punct) optionally echo the word (screen-reader "word echo").
* **Delete** (`now_str_len` −1, caret −1): "deleted x" (from the shadow copy at old `cursor_idx-1`).
* **Caret move** (same length, `cursor_idx` changed): speak char at caret (`input_str[cursor_idx]`) or "end" if `cursor_idx == now_str_len`; on line change (`_24`) speak "line N: <line text>".
* **Exchange** (buffer char at `cursor_idx-1` changed, length same): speak new char.
* **Letter field change** (`board_ovl->field`): "Greeting line", "Body", "Signature". Header narration must splice the recipient name (§7).
* **Warning** opened above the editor: speak warning text (§5).
* **Hotkeys**: read all text; read current line; read char/word at caret; spell current word; announce remaining capacity (`input_length*max_line_no - now_str_len`, or for single-line `input_length - now_str_len`).
* **Typing mode toggle** (`g_pc_typing_mode` change): "Typing mode on" / "off".
* **End** (EDITOR leaves stack): typically EDITENDCHK appears next (§4).

---

## 4. "Is this OK?" — `m_editEndChk_ovl.c` (`mSM_OVL_EDITENDCHK` = 15)

Purpose: confirm after finishing an edit. Opened by board (`m_board_ovl.c:850`, type BOARD), diary (`m_diary_ovl.c:554`, BOARD), notice (`m_notice_ovl.c:337`, NOTICE), mscore (`m_mscore_ovl.c:204`, MSCORE), design (`m_design_ovl.c:2184`, ORIGINAL_DESIGN), tag/cpmail (`m_tag_ovl.c:7504`, CPACK).

```c
enum {
    mEE_TYPE_BOARD,            /* 2 answers: Yes / Rewrite */
    mEE_TYPE_NOTICE,           /* 3 answers */
    mEE_TYPE_MSCORE,           /* 3 answers */
    mEE_TYPE_CPACK,            /* 3 answers */
    mEE_TYPE_ORIGINAL_DESIGN,  /* 3 answers */
    mEE_TYPE_NUM
};

struct end_edit_chk_s {
    u8 moving_in;            /* FALSE: only the question is shown; TRUE: answer list visible */
    u8 selected_answer;      /* 0..answer_num-1 */
    u8 question_alpha_step;
    u8 question_alpha;
    f32 scale;
    f32 question_alpha_accum;
};
```

Strings (`src/game/m_editEndChk_ovl.c:34-37`): question `"Is this OK?"`; answers in order `"Yes"`, `"Rewrite"`, `"Throw it out"` (`answer_num` from `win_data[data0]`: 2 for BOARD, 3 otherwise).

Interaction (`mEE_move_Play`, line 43): **first A/Start only reveals the answers** (`moving_in = TRUE`); then Up/Down (C-bits) move `selected_answer`; A/Start confirms → `menu_info[EDITENDCHK].data1 = selected_answer`, slide out. **B at any time = data1 = 1 ("Rewrite")**. Parents act on `data1`: 0 = save/send/post, 1 = reopen editor, 2 = discard.

Narration: on open "Is this OK? Press A for choices."; on `moving_in` 0→1 "Yes, Rewrite[, Throw it out]" + selected; on `selected_answer` change speak the answer; on close announce outcome per parent (e.g. board: "Letter written", notice: "Posted", mscore: "Tune saved" / "Original tune restored").

---

## 5. Warning popup — `m_warning_ovl.c` (`mSM_OVL_WARNING` = 16)

Opened with `mWR_SHOW_WARNING(submenu, warning)` = `mSM_open_submenu(submenu, mSM_OVL_WARNING, warning, 0)` (`include/m_warning_ovl.h`). `data0` = warning id. Struct: `struct warning_ovl_s { u8 selected; u8 state; f32 scale; };` (`selected` 0 = Yes, 1 = No; only warning 0 has a choice).

Warning ids and text (lines 28-90 + `wr_win_data`, lines 219-248):

| id | enum | text |
|---|---|---|
| 0 | mWR_WARNING_MAILBOX | "You can't hold any more letters! Want to throw away some old ones?" + Yes/No |
| 1 | PR_LEAVE | "You can't pull out a present when your item screen is full!" |
| 2 | MONEY | "You can't carry more than 99,999 Bells!" |
| 3 | PR_FOOD | "You can't mail turnips or living things!" |
| 4 | PR_QUEST | "You can't mail someone else's belongings!" |
| 5-8 | (unused / SELL_QUEST_ITEM) | none |
| 9 | PUT_MAX_FURNITURE | "You can't put any more items out!" |
| 10 | PUT_FURNITURE | "You can't put any more items there!" |
| 11 | PUT_ITEM | "You can't drop any more items here!" |
| 12 | PUT_PLANT | "You can't plant anything here!" |
| 13 | HUKUBUKURO_OPEN | "You can't open a bag unless you have room for three more items!" |
| 14 | PRESENT_MAIL | "You can't mail a wrapped present!" |
| 15 | WRITE | "You can't carry any more letters, so you can't write a new one!" |
| 16 | MUSIC | "You can't pull anything out when your item screen is full!" |
| 17 | MUSIC2 | "There's already music in there!" |
| 18 | ORIGINAL | "Your item screen is full, so you can't use a pattern!" |
| 19 | PUT_SIGN | "You can't put a sign up here!" |
| 20 | PUT_SIGN_OTHER | "You can put signs up only in your own village!" |
| 21 | PUT_SIGN_ISLAND | "You can't put signs on the island!" |
| 22 | PR_CARD | "You can't mail an exercise card!" |
| 23 | LOCK_DIARY | "This diary is locked!" |
| 24 | PUT_FAMI | "You can't leave this NES on the island!" |
| 25 | WORD_OVER | "You don't have room to write any more." |
| 26 | PW_CHK | "You entered letters that have nothing to do with secret codes!" |
| 27 | PR_FORK | "You can't mail this item!" |

Interaction (`mWR_move_Play`, line 269): A/B/Start closes (B forces `selected = 1`); for id 0 Left/Right toggles `selected`, result in `menu_info[WARNING].data1`.

Narration: on open speak text (+ "Yes selected" for id 0); on `selected` change "Yes"/"No".

---

## 6. One-line entry — `m_ledit_ovl.c` (`mSM_OVL_LEDIT` = 4)

Purpose: titled single-line text box (names, catchphrase, Resetti's phrase, K.K. request, pattern name, island name). It has **no private struct** (only `overlay->le_exists`); it opens the EDITOR on top (`mLE_ledit_ovl_init`, line 278-306) with `mED_TYPE_LEDIT` and draws the editor's `input_str` itself.

```c
enum {
    mLE_TYPE_PLAYER_NAME,      /* 0 "Enter your name."      max PLAYER_NAME_LEN (8),        80 px  */
    mLE_TYPE_COUNTRY_NAME,     /* 1 "Enter Destination."    max LAND_NAME_SIZE (8),         80 px  (town name) */
    mLE_TYPE_EPHRASE,          /* 2 "Enter something!"      max ANIMAL_CATCHPHRASE_LEN (10),120 px */
    mLE_TYPE_RESET,            /* 3 "Say it!"               max 16,                         160 px (Mr. Resetti) */
    mLE_TYPE_REQUEST,          /* 4 "Request a song!"       max mIN_ITEM_NAME_LEN (16),     160 px (K.K. Slider) */
    mLE_TYPE_MYORIGINAL_NAME,  /* 5 "Enter a name."         max mNW_ORIGINAL_DESIGN_NAME_LEN (16), 160 px (pattern) */
    mLE_TYPE_ISLAND_NAME,      /* 6 "Enter a destination."  max mISL_ISLAND_NAME_LEN (8),   80 px  (Kapp'n) */
    mLE_TYPE_NUM
};
```

(Titles/limits from the static `mLE_win_data[]`, m_ledit_ovl.c:11-105 — replicate in the access layer.)

Who opens it (`menu_info[LEDIT].data0` = type, `data2` = destination buffer for types >= 3):
* PLAYER_NAME: `ac_npc_guide_move.c_inc:688` (Rover on the train, new game), `ac_npc_guide2_move.c_inc:685`. Buffer `Now_Private->player_ID.player_name`.
* COUNTRY_NAME: `ac_npc_guide_move.c_inc:691` (town name at game start). Buffer `Save_Get(land_info).name`.
* EPHRASE: `ac_quest_talk_normal_init.c:2239`, `ac_quest_talk_island.c:1867` (villager asks for a new catchphrase). Edited in static `mLE_npc_end_word_edit`, copied to `animal->catchphrase` on close.
* RESET: `ac_npc_majin3_talk.c_inc:75` (Mr. Resetti makes you type a phrase; the target phrase is in his dialog).
* REQUEST: `ac_npc_totakeke_talk.c_inc:115` (K.K. song request). On close the text is compared (`mem_cmp`) against all 55 `itemName_minidisk` names; match -> `submenu->item_p->item = ITM_MINIDISK_START + i`, otherwise `ITM_MINIDISK_END` (invalid). A song-name list/autocomplete hotkey would help a lot.
* MYORIGINAL_NAME: `ac_npc_needlework_talk.c_inc:577` (name a pattern at Able Sisters).
* ISLAND_NAME: `ac_npc_sendo_move.c_inc:513` (Kapp'n, island name).

**Note:** init clears the destination buffer to spaces (`mem_clear(str, max, CHAR_SPACE)`, line 300) — the field always starts empty. LEDIT end: when `menu_info[EDITOR].next_proc_status == END` it slides out (`mLE_move_Wait`, line 115). All-spaces or NG-word -> editor clears the field and refuses (see §3.5).

Narration: on open speak title + "max N characters" + typing-mode hint; then defer to editor narration (§3.9). On close speak the final value ("Name set to ...").

---

## 7. Letters — `m_board_ovl.c` (`mSM_OVL_BOARD` = 12)

### 7.1 Purpose / opening

Reads and writes letters on stationery. Opened by:
* `m_tag_ovl.c:2930` `mSM_open_submenu_new(submenu, mSM_OVL_BOARD, type, item_idx, mail)` — inventory "Write"/"Read" on stationery or a letter (`type` = `mSM_BD_OPEN_WRITE` (0) with `data1` = stationery pocket slot, `READ` (1), `REWRITE` (2) for an unsent letter).
* Mailbox -> read (via the tag overlay).
* `ac_quest_talk_normal_init.c:2219`, `ac_quest_talk_fj_init.c:293` (READ, show a letter during a quest), `ac_quest_talk_island.c:1817` (READ_ISLAND), `:1848` (WRITE_ISLAND with `data1 = -1` — no stationery consumed).

### 7.2 Structs (verbatim)

`include/m_board_ovl.h`:

```c
#define mBD_MAX_WIDTH 192
#define mBD_BODY_LINE_NUM 6

enum { mBD_FIELD_HEADER, mBD_FIELD_BODY, mBD_FIELD_FOOTER, mBD_FIELD_NUM };
enum { mBD_LINE_CHECK_OK, mBD_LINE_CHECK_NEWLINE, mBD_LINE_CHECK_OVERLINE, mBD_LINE_CHECK_OVERSTRING, mBD_LINE_CHECK_NUM };
enum { mBD_HEADER_POS_PRE_NAME, mBD_HEADER_POS_ON_NAME, mBD_HEADER_POS_POST_NAME, mBD_HEADER_POS_NUM };

struct board_ovl_s {
  u8 field;                     /* active field while editing */
  u8 center_line;               /* scroll */
  u8 header_pos;                /* caret relative to the recipient name in the header */
  u8 header_name_len;           /* length of recipient name */
  u8 first;                     /* TRUE until an addressee has been chosen for a new letter */
  u8 lengths[mBD_FIELD_NUM];    /* current text length of header/body/footer */
  Mail_c mail;                  /* working copy */
  Mail_c* dst_p;                /* where it is saved (menu_info->data2) */
  f32 ofs_x;
  f32 ofs_y;
  int _140;
  int _144;
};
```

`include/m_mail.h:13-104`:

```c
#define MAIL_HEADER_BASE_LEN 32
#define MAIL_HEADER_LEN (MAIL_HEADER_BASE_LEN - PLAYER_NAME_LEN)   /* 24 */
#define MAIL_FOOTER_LEN 32
#define MAIL_BODY_LEN 192

enum { mMl_NAME_TYPE_PLAYER, mMl_NAME_TYPE_NPC, mMl_NAME_TYPE_MUSEUM, mMl_NAME_TYPE_NUM, mMl_NAME_TYPE_CLEAR = 0xFF };
enum { mMl_FONT_RECV, mMl_FONT_SEND, mMl_FONT_RECV_READ, mMl_FONT_RECV_PLAYER_PRESENT, mMl_FONT_RECV_PLAYER_PRESENT_READ, mMl_FONT_NUM };
enum { mMl_TYPE_MAIL, mMl_TYPE_XMAS, mMl_TYPE_SHOP_SALE_LEAFLET, mMl_TYPE_BROKER_SALE_LEAFLET, mMl_TYPE_MOTHER,
       mMl_TYPE_OMIKUJI, mMl_TYPE_HRA, mMl_TYPE_SHOP, mMl_TYPE_SNOWMAN, mMl_TYPE_FISHING_CONTENST,
       mMl_TYPE_POSTOFFICE, mMl_TYPE_SPNPC_PASSWORD, mMl_TYPE_NUM };

typedef struct mail_nm_s {          /* 0x16 */
    PersonalID_c personalID;        /* player_name[8], land_name[8], player_id, land_id */
    u8 type;                        /* mMl_NAME_TYPE_* */
} Mail_nm_c;

typedef struct mail_header_save_s { /* saved default greeting/signature */
    s8 header_back_start;
    u8 unknown;
    u8 header[MAIL_HEADER_LEN];
    u8 footer[MAIL_FOOTER_LEN];
} Mail_hs_c;

typedef struct mail_header_s { Mail_nm_c recipient; Mail_nm_c sender; } Mail_hdr_c;

typedef struct mail_content_s {     /* 0xFC */
    u8 font;                        /* mMl_FONT_* (read/unread/sent) */
    u8 header_back_start;           /* index in header[] where the recipient name is spliced in */
    u8 mail_type;                   /* mMl_TYPE_* */
    u8 paper_type;                  /* stationery 0..63 */
    u8 header[MAIL_HEADER_LEN];
    u8 body[MAIL_BODY_LEN];
    u8 footer[MAIL_FOOTER_LEN];
} Mail_ct_c;

typedef struct mail_s {             /* 0x12A */
    Mail_hdr_c header;
    mActor_name_t present;          /* attached item or EMPTY_NO */
    Mail_ct_c content;
} Mail_c;
```

`PersonalID_c` (`include/m_personal_id.h:20`): `u8 player_name[8]; u8 land_name[8]; u16 player_id; u16 land_id;`.

### 7.3 Flow

* Init (`mBD_board_ovl_init`, line 1271): `field = BODY`. WRITE: `first = TRUE`, initialises mail from player ID, paper type from the stationery item (`(pockets[data1]-ITM_PAPER_START) % PAPER_UNIQUE_NUM`), greeting/signature from `Now_Private->saved_mail_header` (or default `"To "` + `"from <name>"`), and **opens ADDRESS (data0 = 0)** to choose the recipient first. REWRITE: copies mail, opens ADDRESS (data0 = 1 -> address immediately opens the editor and waits). READ/READ_ISLAND: copies mail, `next_proc_status = WAIT` (read-only view).
* PLAY (`mBD_move_Play`, line 844): while editing, watches `menu_info[EDITOR].next_proc_status == END` -> `proc OBEY` + opens EDITENDCHK (BOARD: Yes/Rewrite).
* OBEY (`mBD_move_Obey`, line 856): answer 0 -> copy to `dst_p`, save greeting/signature to `saved_mail_header` (unless island), consume one sheet of stationery, close; 1 -> reopen editor on BODY; 2 -> close without saving.
* WAIT (read mode, `mBD_move_Wait`, line 830): A/B/Start closes.

### 7.4 What is displayed / how to read it

`mBD_set_writing_header` (line 1149) shows the header as: `header[0 .. header_back_start)` + **recipient name** (`mail.header.recipient.personalID.player_name`, `header_name_len` chars, drawn in red) + `header[header_back_start .. lengths[HEADER])`. Exceptions: `data0 == mSM_BD_OPEN_WRITE_ISLAND(3)` or `READ_ISLAND(4)` -> header raw; mail types SHOP_SALE_LEAFLET / BROKER_SALE_LEAFLET / OMIKUJI -> raw 24-char header with no name.

Body: `mail.content.body`, length `lengths[BODY]` (or `mMl_strlen(body, 192, CHAR_SPACE)`), wrapped by pixel width 192 into <= 6 lines, `CHAR_NEW_LINE` breaks. Footer: `mail.content.footer` (right-aligned signature; init strips leading spaces).

Extra facts worth speaking: sender (`mail.header.sender.personalID.player_name` + `.type`), attached present (`mail.present != EMPTY_NO` -> `mIN_copy_name_str`), stationery name (`mIN_copy_name_str(buf, ITM_PAPER_START + paper_type)`).

### 7.5 Narration

* Read mode (data0 READ/READ_ISLAND), on reaching WAIT: "Letter from <sender> on <paper>. <header-with-name>. <body, newline -> pause>. <footer>. Attached: <present>." Hotkeys to re-read, read line by line.
* Write mode: on open the address book appears (§8); after choosing: "Writing to <name>. Body empty / <existing text>". While editing, announce field changes (`field`), `header_pos` ON_NAME ("Recipient name — choose a new addressee"), and use editor narration with the field's buffer. Body capacity: 6 lines.
* After EDITENDCHK: "Letter written" (answer 0) / "Rewrite" / "Discarded".

---

## 8. Address book — `m_address_ovl.c` (`mSM_OVL_ADDRESS` = 13)

### 8.1 Purpose / opening

Choose the letter recipient. Only opened by the board: `mSM_open_submenu_new2(sm, mSM_OVL_ADDRESS, 0|1, 0, board_ovl->mail.content.body, mBD_MAX_WIDTH)` (`m_board_ovl.c:1290`, `:1315`). `data0`: `mAD_OPEN_ADDRESS` (0) = interactive now; `mAD_OPEN_WAIT` (1) = immediately open editor and wait. `data2/data3` are forwarded to the editor.

### 8.2 Struct (verbatim, `include/m_address_ovl.h`)

```c
enum { mAD_PAGE_PLAYER, mAD_PAGE_NPC0, mAD_PAGE_NPC1, mAD_PAGE_NUM };

enum {
    mAD_PROC_REFUSE,      /* address book empty: "Your address book is empty!" */
    mAD_PROC_START,       /* title "Choose an addressee." shown, waiting for A */
    mAD_PROC_SELECT,      /* browsing names */
    mAD_PROC_TURN_PAGE,   /* page flip animation */
    mAD_PROC_TURN_PAGE2,
    mAD_PROC_NUM
};

enum { mAD_OPEN_ADDRESS, mAD_OPEN_WAIT, mAD_OPEN_NUM };

#define mAD_PAGE_MAX_ENTRIES 8

struct address_ovl_s {
    u8 page_bitfield;                 /* bit i set = page i has entries */
    u8 page_count;
    u8 proc_idx;                      /* mAD_PROC_* */
    u8 curIdx;                        /* current page (mAD_PAGE_*) */
    u8 nextIdx;
    u8 selected_entry;                /* row within the page */
    u8 show_museum_address;           /* museum is the last entry of the player page */
    u8 editor_move_down;
    u8 page_entry_count[mAD_PAGE_NUM];
    f32 pos_x;
    f32 speed_x;
    f32 pile[mAD_PAGE_NUM];
    f32 goal_pile[mAD_PAGE_NUM];
    Mail_nm_c player_mail_name[PLAYER_NUM + 1]; // last entry is the museum name
    Mail_nm_c animal_mail_name[ANIMAL_NUM_MAX];
    Gfx* display_list; // set to the beginning of the address display list data for drawing over editor etc
};
```

Data: player page = the other players of this town (`Save_Get(private_data[i]).player_ID`, i != current) + optionally the museum (`mMsm_GetMuseumMailName`) — `mAD_make_player_address` line 171. NPC pages = villagers who know you (`mNpc_GetAnimalMemoryIdx(...) != -1`), first 8 on NPC0, rest on NPC1 (`mAD_make_npc_address` line 201). Selected entry name:

```c
if (curIdx == 0)      name_p = &player_mail_name[selected_entry];
else if (curIdx == 2) name_p = &animal_mail_name[8 + selected_entry];
else                  name_p = &animal_mail_name[selected_entry];
/* name: name_p->personalID.player_name (8 chars, space padded); name_p->type = mMl_NAME_TYPE_* */
```

### 8.3 Interaction (menu trigger)

* START proc: A/Start -> SELECT (`selected_entry = 0`); B -> cancel letter (board slides out).
* SELECT (`mAD_select_proc` line 249): Up/Down move within page (past the end flips page), Left/Right flip page (cycles through non-empty pages); A/Start chooses -> copied into `board_ovl->mail.header.recipient`; first time it opens the EDITOR. B: first time = cancel letter; later = back to editor. When re-entered from the editor (header ON_NAME), D-pad Left/Right/Down also return to the editor.
* Page flips go through TURN_PAGE/TURN_PAGE2 then back to SELECT (`curIdx` swaps mid-animation, `selected_entry` set to 0 or last).
* Address "Wait" (`mAD_move_Wait` line 409): re-activated (proc PLAY, SELECT) when `board_ovl->header_pos == mBD_HEADER_POS_ON_NAME (1)`; the editor freezes while `menu_info[ADDRESS].next_proc_status == WAIT` (m_editor_ovl.c:1774).

Strings (static, lines 66-67): `"Choose an addressee."`, `"Your address book is empty!"`.

### 8.4 Narration

On START/REFUSE: speak the title. On SELECT entry: "<page name>: <name>, N of M" where page names "Family and museum" / "Neighbors 1" / "Neighbors 2"; mark the museum entry. On page change (proc back to SELECT with new `curIdx`) speak page + first/last name. On choose: "To <name>".

---

## 9. Town map — `m_map_ovl.c` (`mSM_OVL_MAP` = 5)

### 9.1 Purpose / opening

Shows the 5x6 acre grid of the town with building labels and villager house markers; the cursor selects an acre and shows its residents/building. Opened by:
* **X button** (`mSM_MAP_BUTTON`) when `Common_Get(map_flag) == TRUE`, not in cottages, not on ocean acres: `mSM_open_submenu(submenu, mSM_OVL_MAP, 1, 0)` (`m_submenu.c:281`, check `mSM_check_open_map_new` line 225). `data0 = 1`.
* Facing a town map board (`MAP_BOARD0/1`) + A: `mSM_open_submenu(submenu, mSM_OVL_MAP, 0, 0)` (`m_submenu.c:306`). `data0 = 0`.

### 9.2 Struct (verbatim, `include/m_map_ovl.h`)

```c
#define mMP_RESIDENTS_PER_BLOCK_MAX 4
#define mMP_BLOCKX_MAX 6
#define mMP_BLOCKZ_MAX 7
#define mMP_CURSOR_FRAMES 18
#define mMP_LABEL_WORD_NUM 2
#define mMP_BLOCK_SIZE_F 22.0f

enum label_type {
  mMP_LABEL_NPC,       /* 0 villager house(s) */
  mMP_LABEL_PLAYER,    /* 1 player houses (always acre B-3) */
  mMP_LABEL_SHOP,      /* 2 "Shop" */
  mMP_LABEL_POLICE,    /* 3 "Police Station" */
  mMP_LABEL_POST,      /* 4 "Post Office" */
  mMP_LABEL_SHRINE,    /* 5 "Wishing Well" */
  mMP_LABEL_STATION,   /* 6 "Train Station" */
  mMP_LABEL_JUNK,      /* 7 "Dump" */
  mMP_LABEL_MUSEUM,    /* 8 "Museum" */
  mMP_LABEL_NEEDLE,    /* 9 "Tailor" (Able Sisters) */
  mMP_LABEL_PORT,      /* 10 "Dock" */
  mMP_LABEL_NUM
};

typedef struct map_resident_info_s {
  u8 name[PLAYER_NAME_LEN];   /* 8 chars; empty player house = "free    " */
  s8 sex;                     /* -1 = empty house */
  u8 house_layer;             /* cliff tier: 0 = top tier, 1/2 = lower tiers (see 9.3) */
  u8 house_idx;               /* position in acre 0..8: col = idx%3 (W..E), row = idx/3 (N..S) */
} mMP_ResidentInfo_c;

typedef struct map_labelinfo_s {
  mMP_ResidentInfo_c* residents[mMP_RESIDENTS_PER_BLOCK_MAX];
  s16 label_cnt;              /* residents count (NPC/PLAYER) or 2 for buildings, 0 = nothing */
  s16 label_no;               /* label_type */
} mMP_LabelInfo_c;

struct map_overlay_s {
  u8 sel_bx;                  /* cursor acre column 0..4 (displayed "1".."5") */
  u8 sel_bz;                  /* cursor acre row    0..5 (displayed "A".."F") */
  u8 player_bx;               /* acre the player is in (or the building's exit acre) */
  u8 player_bz;
  f32 map_cursor_current_xpos;
  f32 map_cursor_current_zpos;
  f32 map_cursor_target_xpos;
  f32 map_cursor_target_zpos;
#ifdef TARGET_PC
  f32 cursor_frame;
#else
  int cursor_frame;
#endif
  int unk_18[2];
  u8* map_texture[FG_BLOCK_TOTAL_NUM];
  u8 map_pal[FG_BLOCK_TOTAL_NUM];
  mFM_combo_info_c* combination_table;
  mMP_ResidentInfo_c player_info[PLAYER_NUM];
  mMP_ResidentInfo_c animal_info[ANIMAL_NUM_MAX];
  mMP_LabelInfo_c label_info[FG_BLOCK_Z_NUM][FG_BLOCK_X_NUM];   /* [6][5], indexed [sel_bz][sel_bx] */
  int unk_3E8[2];
  u8 land_name_str_len;
  int unk_3F4;
};
```

Constants (`include/m_field_make.h:17-37`): `BLOCK_X_NUM 7`, `BLOCK_Z_NUM 10`, `FG_BLOCK_X_NUM 5`, `FG_BLOCK_Z_NUM 6`, `FG_BLOCK_TOTAL_NUM 30`, `BLOCKXZ_2_BLOCKIDX(x, z) ((z) * BLOCK_X_NUM + (x))`. Map acre (sel_bx, sel_bz) = world block (sel_bx+1, sel_bz+1).

`map_ovl` is `zelda_malloc`'d in construct (line 1357) and freed in destruct.

### 9.3 Data sources

* Built once on open (`mMP_set_init_data`, line 851): player acre via `mFI_Wpos2BlockNum` (or the exit door position when indoors); `mMP_set_house_data` (line 696) puts player houses at `label_info[1][2]` (acre **B-3**) and each villager at `label_info[home.block_z-1][home.block_x-1]` (from `Save_Get(animals)[i].home_info`), name via `mNpc_GetNpcWorldNameAnm`; sorted by tier. `house_layer` = `mMP_check_layer(npclist[i].house_position.y)`: ground (<100) -> 2, middle (<220) -> 1, top -> 0 in 3-tier towns (−1 each in 2-tier towns), so **0 = highest cliff tier**. `mMP_set_field_data` (line 802) labels remaining acres from `g_block_kind_p` flags (`mRF_BLOCKKIND_SHOP/POLICE/POSTOFFICE/SHRINE/STATION/DUMP/MUSEUM/TAILORS/DOCK`).
* Label strings (static, lines 512-596): "Shop", "Police"/"Station", "Post"/"Office", "Wishing"/"Well", "Train"/"Station", "Dump", "Museum", "Tailor", "Dock".
* Town name: `Save_Get(land_info.name)` (`land_name_str_len` chars).
* Terrain per acre (not drawn as text, but derivable): `mFI_BkNum2BlockKind(sel_bx+1, sel_bz+1)` -> flags (`include/m_random_field_h.h`): `PLAYER 1<<0, SHOP 1<<1, SHRINE 1<<2, POLICE 1<<3, POSTOFFICE 1<<4, STATION 1<<5, CLIFF 1<<6, RIVER 1<<7, WATERFALL 1<<8, BRIDGE 1<<9, RAILROAD 1<<10, MARINE 1<<11 (beach), BORDER 1<<12, TUNNEL 1<<13, SLOPE 1<<14, POOL 1<<15, DUMP 1<<16, MUSEUM 1<<17, TAILORS 1<<19, OCEAN 1<<20, ISLAND 1<<21, OFFING 1<<22, RIVER0..6 1<<23..29, DOCK 1<<30, ISLAND_LEFT 1<<31`. Finer type: `g_block_type_p[BLOCKXZ_2_BLOCKIDX(bx+1,bz+1)]` (`mFM_BLOCK_TYPE_*`, the names are listed in the `l_map_texture` comments, m_map_ovl.c:91-200; bridge override from `Save_Get(bridge)` as in `mMP_make_max_no_table`).

### 9.4 Interaction (`mMP_move_Play`, line 897)

Menu trigger: Left/Right/Up/Down move `sel_bx/sel_bz` (clamped, SE cursor), then proc goes to WAIT (=2) while the cursor glides and back to PLAY (=1) when done (`mMP_move_Wait`, line 954). A/B/Start (or X when `data0 == 1`) closes.

### 9.5 Narration

* On open: "Map of <town>. You are in <row><col>." + describe that acre.
* On `sel_bx/sel_bz` change: "<letter> <number>" (e.g. "C 3") + label: building name, or "Houses: Bob (north-west), Kiki (center)" from `residents[0..label_cnt-1]` (`house_idx` -> compass position; `house_layer` -> "upper/lower level"), or for B-3 the four player names ("free" = empty). Then terrain summary from block kind ("river, bridge", "cliff", "beach", "railroad", "waterfall", "pond") and "you are here" if equal to `player_bx/bz`.
* Hotkey: list all acres with buildings / all villagers and their acres (iterate `label_info`). The same data is available outside the map from `Save_Get(animals)[i].home_info.block_x/z` for a "where is X" feature.

---

## 10. Catalog — `m_catalog_ovl.c` (`mSM_OVL_CATALOG` = 20)

### 10.1 Purpose / opening

Tom Nook's catalog: browse every item you have ever owned, by category, and order. Opened from the shop counter dialog: `mSM_open_submenu(&play->submenu, mSM_OVL_CATALOG, 0x0, 0x0)` (`src/actor/npc/ac_npc_shop_common.c:3019`). Result: `submenu->item_p->item` = ordered item (converted with `mRmTp_FtrItemNo2Item1ItemNo`), `item_p->slot_no` = 1 if purchasable (price > 0) else 0, `selected_item_num = 1` (`mTG_order_proc`, m_tag_ovl.c:4862).

### 10.2 Structs (verbatim, `include/m_catalog_ovl.h`)

```c
#define mCL_MENU_ITEM_MAX 742
#define mCL_MENU_PAGE_SIZE 7
#define mCL_ITEM_DATA_NUM 2
#define mCL_TAG_STR_SIZE 10

enum {
    mCL_MENU_FTR,       /* "Furniture " */
    mCL_MENU_WALL,      /* "Wallpaper " */
    mCL_MENU_CARPET,    /* "Carpet    " */
    mCL_MENU_CLOTH,     /* "Clothing  " */
    mCL_MENU_UMBRELLA,  /* "Items     " */
    mCL_MENU_PAPER,     /* "Stationery" */
    mCL_MENU_HANIWA,    /* "Gyroids   " */
    mCL_MENU_FOSSIL,    /* "Fossils   " */
    mCL_MENU_MUSIC,     /* "Music     " */
    mCL_MENU_NUM
};

typedef struct catalog_item_s {     /* 3D preview of the selected item */
    FTR_ACTOR ftr_actor;
    u8* seg0;
    u8* seg1;
    u8 segment_data[0x4820];
    aFTR_PROFILE* profile;
    int seg_ofs;
    s16 gfx_type;
    s16 timer;
    u32 price;                      /* 0 = "Not for Sale" */
    f32 scale;
    f32 pos_y;
    mActor_name_t item_no;          /* item this preview/price belongs to */
    u16 _509A;
    u16 _509C;
} mCL_Item_c;

typedef struct catalog_menu_s {     /* one per category */
    s16 item_count;                 /* number of collected items in this category */
    s16 top_idx;                    /* first visible row index into item_list */
    s16 y_idx;                      /* selected row (copied from tag row when change_flag) */
    u8 completed_flag;              /* every item in category collected */
    mActor_name_t item_list[mCL_MENU_ITEM_MAX];
    u8 item_name[mCL_MENU_PAGE_SIZE][mIN_ITEM_NAME_LEN];   /* names of the 7 visible rows */
} mCL_Menu_c;

struct catalog_ovl_s {
    u8 item_data_idx;               /* which of item_data[2] is current */
    u8 page_no;                     /* category being switched to */
    s16 page_timer;                 /* category flip animation (40 -> 0) */
    int _0004;
    mCL_Item_c item_data[mCL_ITEM_DATA_NUM];
    mCL_Menu_c menu_data[mCL_MENU_NUM];
    u8 _D9AC[72];
    u8 page_order[mCL_MENU_NUM];    /* page_order[0] = currently displayed category */
    u8 change_flag;                 /* set by tag overlay when cursor moved */
    u8 counter;
    u8 alpha;
    f32 counter_accum;
};
```

Heap-allocated (`zelda_malloc`, line 1443). Lists are built in `mCL_catalog_ovl_init` (line 1327) from `Now_Private->furniture/wall/carpet/paper/music_collected_bitfield`.

### 10.3 Cursor (lives in the tag overlay!)

`mCL_move_Play` (line 540) first sets the tag to the catalog (`chg_tag_func_proc(submenu, 14 /*mTG_TABLE_CATALOG*/, 0, 0, 0, 0)`) and then each frame calls `menu_control.tag_move_func`. The selection is `sm->overlay->tag_ovl->tags[0]`:

```c
/* include/m_tag_ovl.h (sizeof 0xB4) */
typedef struct tag_s {
    u8 type; u8 arrow_dir; u8 str2_type; u8 flags;
    f32 _04[2]; f32 base_pos[2]; f32 body_scale[2]; f32 arrow_scale[2]; f32 body_ofs[2]; f32 text_ofs[2]; f32 _34;
    int table;       /* mTG_TABLE_CATALOG (14) = item list, mTG_TABLE_CATALOG_WC (15) = category tabs */
    int tag_col;
    int tag_row;     /* list: visible row 0..6; tabs: category 0..8 */
    f32 scale;
    u8 str0[35]; u8 str1[35]; u8 str2[35]; u8 _B1[3];
} mTG_tag_c;
/* generic table index: idx = tag_col + tag_row * mTG_table_data[table].col_num   (mTG_get_table_idx, m_tag_ovl.c:1448) */
```

* Item list (`table == mTG_TABLE_CATALOG`): selected index = `menu->top_idx + tags[0].tag_row` where `menu = &catalog_ovl->menu_data[catalog_ovl->page_order[0]]`; item = `menu->item_list[that]`. Navigation (`mTG_move_cursol_in_catalog`, m_tag_ovl.c:5863): Up/Down one row (scrolls), *holding* the C-stick pages by 7, C-Left jumps to first, C-Right to last. Right from the list moves to the category tabs (`mTG_move_cursol_between_table_catalog`, m_tag_ovl.c:6383).
* Category tabs (`table == mTG_TABLE_CATALOG_WC`): `tag_row` = category; A -> `mTG_select_tag_decide_catalog_wchange` (m_tag_ovl.c:7066): `page_no = row; page_timer = 40;` reset `top_idx/y_idx`. Z (hand condition) cycles to the next category (m_tag_ovl.c:7659).
* A on an item -> tag popup `mTG_TYPE_ORDER_ITEM` (order menu; see the tag overlay report).

Price of the current item: `catalog_ovl->item_data[item_data_idx].price` after `mCL_item_data_set` ran (it runs on the frame after `change_flag`; check `item_data[item_data_idx].item_no == current item`), or compute directly with `mSP_ItemNo2ItemPrice(item)` — but the catalog shows 0/"Not for Sale" unless the item is in a shop list (`mSP_SearchItemCategoryPriority`, lines 330-410), so mirroring the overlay's value is more faithful. "Not for Sale" string at line 167.

Category names: static `mTG_catalog_str` (m_tag_ovl.c:595-605, 10 chars each, listed in the enum comments above).

### 10.4 Narration

* On open: "Catalog. Furniture, N items[, complete]."
* On list move (`top_idx`/`tag_row`/`page_order[0]` change while table == CATALOG): "<item name>, <price> Bells | not for sale, <k> of <item_count>" (`mIN_copy_name_str(buf, item)`).
* On tab focus/move (table == CATALOG_WC, `tag_row` change): "<category> tab, N items". On category switch done (`page_timer` reaches 0): "<category>, <first item>".
* Empty category: "No items".

---

## 11. Bank (ABD) — `m_bank_ovl.c` (`mSM_OVL_BANK` = 22)

Opened by the post-office clerk: `mSM_open_submenu(&play->submenu, mSM_OVL_BANK, 0x0, 0x0)` (`src/actor/npc/ac_npc_post_girl.c_inc:484`).

```c
#define mBN_CURSOL_MAX 5
#define mBN_CUSROL_OK 6
#define mBN_DEPOSIT_MAX 999999999

struct bank_ovl_s {
  int player_max_bell; /* maximum amount of bells the player can hold */
  int player_bell; /* bells the player started with when opening the bank window */
  int now_bell; /* current bells the player has */
  int bank_bell; /* current bells the bank has */
  int cursol; /* cursor position */
  int bell; /* change in bells */
};
```

* `now_bell` = wallet + all bell bags in pockets (100/1000/10000/30000) at open; `player_max_bell = mPr_WALLET_MAX (99999)`; `bank_bell = Now_Private->bank_account`.
* `cursol` 0..5 = digit of the transfer amount, place value `10^(5-cursol)` (0 = hundred-thousands ... 5 = ones); 6 = "OK". (`mBN_cursol_2_keta`, line 18.)
* `bell` = |now_bell − player_bell| = amount deposited (if `now_bell < player_bell`) or withdrawn (if `now_bell > player_bell`). The frame shows a "Deposit"/"Withdraw" texture chosen by that comparison (`mBN_set_frame_dl`).
* Interaction (`mBN_move_Play`, line 120, menu trigger): Left/Right move `cursol` (Right from 5 -> OK; Left/Up from OK -> 5); **Up = move 10^k bells from wallet to bank**; **Down = move from bank to wallet**; clamped (wallet max, bank max, can't cross the opening balance in one go; error SE when nothing moves). A on OK or Start -> commit (`mBN_bank_ok`, line 41: writes `bank_account`, rebuilds wallet + 30k bags). B -> cancel (no change).
* On-screen strings: "Your Account", the two balances, the 6-digit change amount with the selected digit highlighted, "OK".

Narration: open "Bank. Account <bank_bell>. On hand <now_bell>. Amount 0." / on `cursol` change "<place> digit" or "OK" / on value change "Depositing <bell>; account <bank_bell>, on hand <now_bell>" (or "Withdrawing"). Speak "can't" when Up/Down produced no change.

---

## 12. Loan repayment — `m_repay_ovl.c` (`mSM_OVL_REPAY` = 7)

Opened by the post-office clerk: `mSM_open_submenu(&play->submenu, mSM_OVL_REPAY, 0, 0)` (`ac_npc_post_girl.c_inc:439`).

```c
enum {
    mRP_CURSOR_100000, mRP_CURSOR_10000, mRP_CURSOR_1000, mRP_CURSOR_100, mRP_CURSOR_10, mRP_CURSOR_1,
    mRP_CURSOR_OK,
    mRP_CURSOR_NUM
};

struct repay_ovl_s {
    u32 money;          /* money left after this payment (shown) */
    u32 loan;           /* loan left after this payment (shown) */
    u32 repay_amount;   /* amount being paid (6 digits, cursor digit highlighted) */
    u32 max_money;      /* wallet + bell bags at open */
    u32 max_repay;      /* min(max_money, current loan) */
    int cursor_idx;     /* mRP_CURSOR_* */
};
```

Source values: `Now_Private->inventory.loan`, `.wallet` + bags. Interaction (`mRP_move_Play`, line 56): Left/Right cursor (Right from digit 5 -> OK); Up/Down ±`step_money[cursor]` (100000...1), clamped to 0..`max_repay` (error SE at limits); A on OK / Start -> pay (`inventory.loan = loan`, wallet recomputed, player hand-over animation); B cancels. Strings: "Your Loan", "OK".

Narration: open "Loan <loan>. You have <money>. Paying 0." / digit place on cursor move / "Paying <repay_amount>; loan left <loan>; money left <money>" on change.

---

## 13. Bulletin board — `m_notice_ovl.c` (`mSM_OVL_NOTICE` = 6)

Opened when facing a `MESSAGE_BOARD0/1` and pressing A: `mSM_open_submenu(submenu, mSM_OVL_NOTICE, 0, 0)` (`m_submenu.c:301`).

```c
/* include/m_notice.h */
#define mNtc_BOARD_POST_COUNT 15
typedef struct notice_board_post_s {      /* 0xC8 */
  /* 0x00 */ u8 message[MAIL_BODY_LEN];   /* 192, up to 6 wrapped lines */
  /* 0xC0 */ lbRTC_time_c post_time;      /* {u8 sec,min,hour,day,weekday,month; u16 year} */
} mNtc_board_post_c;
/* storage: Save_Get(noticeboard[0..14]); oldest = 0; count = mNtc_notice_write_num()
   (first slot whose post_time equals mTM_rtcTime_clear_code). When full, mNtc_notice_write drops [0]. */

/* include/m_notice_ovl.h */
#define mNT_MAX_WIDTH 192
#define mNT_MAX_LINES 6
enum { mNT_PLAY_PAGE_READ, mNT_PLAY_PAGE_MOVE, mNT_PLAY_PAGE_TO_WRITE, mNT_PLAY_PAGE_TO_READ, mNT_PLAY_PAGE_NUM };
struct notice_ovl_s {
  u8 mode;            /* mNT_PLAY_PAGE_* */
  u8 stick_area;
  u8 page_center;
  u8 page_count;      /* number of posts */
  u8 now_page;        /* target post index (0 = oldest), 15 = the new post being written */
  u8 disp_page;       /* post currently displayed (== now_page when not animating) */
  u8 move_time;
  mNtc_board_post_c post;   /* the new post being written */
  f32 control_position;
};
```

Interaction (`mNT_Play_page_read`, line 157 — uses raw `chkTrigger` C buttons and the main-stick area, not the menu trigger): Left = older post, Right = newer, Down = jump to oldest (0), Up = jump to newest; A = write a new post (copies current RTC time, clears `post.message`, opens EDITOR NOTICE); B/Start = close. While writing (`proc WAIT`), on editor end -> EDITENDCHK (Yes = `mNtc_notice_write`, Rewrite, Throw it out). Shown post number = index + 1; date from `post_time` (`mNT_set_day_strings_dl`).

Narration: open "Bulletin board, N posts. Post N: <date>. <message>" (newest first, since `now_page = page_count-1`); on page change (mode back to READ and `disp_page` changed) speak "Post k of N, <date>: <message>"; "Writing a new post" on A; editor narration while writing; "Posted" on answer 0.

---

## 14. Town tune editor — `m_mscore_ovl.c` (`mSM_OVL_MSCORE` = 8)

Opened when facing the town tune board (`MUSIC_BOARD0/1`) + A: `mSM_open_submenu_new2(submenu, mSM_OVL_MSCORE, 0, 0, mscore_ctrl, (int)mscore_ctrl->melody)` (`src/actor/ac_mscore_control.c:77`, `:274`). `data2` = controller actor, `data3` = pointer to the original melody (restored on "Throw it out").

```c
struct mscore_ovl_s {
    u8 melody[16];        /* 16 notes, values below */
    int cursor_idx;       /* 0..15 = note, 16 = OK/"done" button, -1 during the intro playback */
    int anim_frame;
    int wait_timer;       /* intro: plays current tune after ~10 frames */
    s16 menu_idx;         /* "Are you sure?" (clear-all) dialog: 0 = Yes, 1 = No */
    s16 scale_dir;        /* clear dialog animation: mMS_SCALE_IN/OUT/WAIT */
    f32 scale;
    u8* unused_segment_p; // only used in DnM
};
```

Note values (from `note_moji[]` textures and `single_se[]`, m_mscore_ovl.c:107-161): `0 G(low) 1 A 2 B 3 C 4 D 5 E 6 F 7 G 8 A 9 B 10 C(high) 11 D(high) 12 E(high) 13 random "?" 14 rest "z" (also the clear value) 15 hold/sustain "-"`. (The decomp comment says "14 hold, 15 off"; the textures are "z" for 14 and a tied note for 15 — verify by ear. Up/Down ordering is 14 -> 15 -> 0 ... 12 -> 13.)

Interaction (`mMS_move_Play`, line 131; input ignored while the tune is playing, `sAdo_InstCountGet() >= 0`): A/Right next note (to 16 = OK), B/Left previous note; Up/Down change the note at the cursor (plays the note's SE); **X plays the whole tune**; **Y = clear all** -> proc OBEY with "Are you sure?" Yes/No (Up/Down `menu_idx`, A confirm -> all notes 14); **R = quit without saving**; Start or A on OK -> EDITENDCHK (MSCORE): Yes = save (`mMld_SetSaveMelody`), Rewrite = continue, Throw it out = restore original. Strings: "Are you sure?", "Yes", "No". Saved tune: `mMld_GetMelody(u8* dst)` (`include/m_melody.h`).

Narration: open "Town tune: <16 notes spoken compactly>"; on `cursor_idx` change "Note k: <name>" or "Done button"; on value change speak new note name (the game also plays the pitch); Y dialog: "Clear all notes? Yes/No" + `menu_idx`; hotkey to read the whole tune.

---

## 15. Calendar, diary, diary-privacy question

### 15.1 Calendar — `m_calendar_ovl.c` (`mSM_OVL_CALENDAR` = 28)

Opened by interacting with the calendar in a player's house: `mSM_open_submenu(submenu, mSM_OVL_CALENDAR, 0, player_no)` (`src/actor/ac_my_room_move.c_inc:1069`). `data1` / `param1` = whose calendar (player index). Heap-allocated (`zelda_malloc`, line 861). Shows 3 years (last, this, next), months of the current year ±11 browseable.

Struct (verbatim, `include/m_calendar_ovl.h`) with decoded meanings added as comments:

```c
#define mCD_YEARS_SHOWN 3
#define mCD_EVENT_NAME_STR_LEN 16

enum { mCD_STICK_AREA_LEFT, mCD_STICK_AREA_TOP_LEFT, mCD_STICK_AREA_TOP, mCD_STICK_AREA_TOP_RIGHT, mCD_STICK_AREA_RIGHT,
       mCD_STICK_AREA_BOTTOM_RIGHT, mCD_STICK_AREA_BOTTOM, mCD_STICK_AREA_BOTTOM_LEFT, mCD_STICK_AREA_CENTER, mCD_STICK_AREA_NUM };

enum {
    mCD_MVPL_SELECT,    /* 0 month view: browse months */
    mCD_MVPL_MV0,       /* 1 flipping to next month */
    mCD_MVPL_MV1,       /* 2 flipping to previous month */
    mCD_MVPL_CHG0,      /* 3 transition month -> day view */
    mCD_MVPL_CHG1,      /* 4 transition day -> month view */
    mCD_MVPL_DAY,       /* 5 day view: day cursor + event list */
    mCD_MVPL_ESCAPE,    /* 6 sliding away to open diary */
    mCD_MVPL_ENTRANCE,  /* 7 sliding back after diary */
    mCD_MVPL_NUM
};

#define mCD_DAY_NONE (0) // day panel not enabled, part of previous or next month
#define mCD_DAY_NORMAL (1) // regular day
#define mCD_DAY_FIRST_OF_WEEK (2) // first day of the week (Sunday)
#define mCD_DAY_EVENT (3) // event present on this day
#define mCD_DAY_CURRENT (4) // current day
#define mCD_DAY_UNDEFINED (5) // invalid/unset (also used for the player's birthday)

typedef struct calendar_month_entry_s {
    u8 day_data[37];        /* grid cells (6 weeks x 7 - 5), Sunday-first: bits0-4 = day number (0 = empty cell), bits5-7 = mCD_DAY_* */
    u8 _25[37];             /* per cell icon: 0 none, 1 = you played that day, 2 = you attended that day's event */
    u8 _4A[lbRTC_MONTHS_MAX][2];  /* event list: [i][0] = cell index, [i][1] = event id (mSC_EVENT_*, |0x80 = attended) */
    u8 _62[16];
    u8 _72;                 /* number of entries in _4A */
} mCD_month_entry_c;

struct calendar_ovl_s {
    mCD_month_entry_c month_entries[mCD_YEARS_SHOWN * lbRTC_MONTHS_MAX];  /* [0..11] last year, [12..23] this year, [24..35] next */
    f32 _102C;
    f32 _1030;
    f32 _1034;
    f32 _1038;
    u8 _103C[6];            /* event ids on the selected day */
    u8 _1042;               /* selected event index within _103C */
    u8 _1043;               /* number of events on the selected day */
    u8 event_name_str[mCD_EVENT_NAME_STR_LEN];   /* name of the selected event (drawn text) */
    u8 _1054;
    u8 move_proc_idx;       /* mCD_MVPL_* */
    u8 _1056;               /* displayed month index into month_entries (year = rtc.year - 1 + _1056/12, month = _1056%12 + 1) */
    u8 _1057;               /* selected day cell 0..36 (weekday = cell % 7, 0 = Sunday) */
    u8 day_type;            /* mCD_DAY_* of the selected cell */
    u8 _1059;               /* "today's" month index (rtc.month + 11) */
    u8 _105A;
    u8 stick_area;
    u8 _105C;               /* reduced stick area LEFT/RIGHT/CENTER */
    u8 _105D;
    u8 _105E;
    u8 _105F;
};
```

Data building (`mCD_make_calendar_data*`, lines 219-432): fixed holidays (table at line 304), floating holidays (line 341), Town Day (`Save_Get(town_day)` in July), equinox sports fairs, harvest moon, fishing tourneys (every Sunday in June/November... see table), the player's birthday (`Save_Get(private_data[p]).birthday`), today marked `mCD_DAY_CURRENT`. Played/attended data from `Save_Get(private_data[p]).calendar` (`mCD_player_calendar_c`: `u32 played_days[12]`, `u32 event_days[12]`, `u16 event_flags`, `u8 edit` (diary lock), year/month) — only the last 12 months show icons.

Event names: `mSC_get_event_name_str(buf, len, event_id)` (`mDC_set_string`, line 119), with the town name prefixed for `mSC_EVENT_TOWN_DAY` (4). Event ids (`include/m_soncho.h:31-62`): 0 New Year's Day, 1 Founder's Day, 2 Graduation Day, 3 April Fools' Day, 4 Town Day, 5 Mother's Day, 6 Sale Day, 7 Cherry Blossom Festival, 8 Spring Sports Fair, 9 Nature Day, 10 Spring Cleaning, 11 Father's Day, 12 Fishing Tourney (June), 13 Groundhog Day, 14 Explorer's Day, 15 Fireworks Show, 16 Meteor Shower, 17 Harvest Moon Festival, 18 Mayor's Day, 19 Officer's Day, 20 Fall Sports Fair, 21 Halloween, 22 Fishing Tourney (Nov), 23 Snow Day, 24 Labor Day, 25 Toy Day, 26 New Year's Eve Countdown, 27 Harvest Festival, 28 player birthday.

Interaction (`mCD_move_Play`, line 734; uses menu trigger + its own stick area):
* SELECT (month view, line 484): stick Left/Right flip month (±11 from today's month), C-Up returns to the current month, **A** → day view (CHG0 → DAY with `_1057` = today or the 1st), B/Start close.
* DAY (line 627): Left/Right previous/next day, Up/Down ±7 days — but if the day has >1 event, Up/Down first cycle `_1042` through its events; **A** opens the DIARY for that month (own calendar: `data0 = 0` editable; another player's: read-only `data0 = 1`, or warning "This diary is locked!" if `calendar.edit`), B → back to month view.

Narration: on SELECT month change (`_1056` settles, proc back to SELECT): "<Month> <year>[, this month]. Events: …" (scan `_4A`); in DAY on `_1057` change: "<weekday> <Month> <day>[, today][, birthday][, you played][, attended]: <event names>"; on `_1042` change speak `event_name_str`.

### 15.2 Diary — `m_diary_ovl.c` (`mSM_OVL_DIARY` = 27)

Opened only from the calendar: `mSM_open_submenu_new2(submenu, mSM_OVL_DIARY, arg0, player_no, NULL, month)` (`m_calendar_ovl.c:653`). `data0` 0 = own (A starts writing), 1 = other player's (A/B closes); `data1` = player; `data3` = month (0-11). Entry: `diary_ovl->current_entry = data->entries[data1] + data3` (`mDi_entry_c { u8 text[992]; }` = 31 lines x 32), loaded from ARAM (`mCD_save_data_aram_to_main`).

```c
enum { mDI_MOVE_READ, mDI_MOVE_READ_TO_WRITE_SCROLL, mDI_MOVE_EDITOR_IN, mDI_MOVE_WRITE, mDI_MOVE_WRITE_TO_ENDCHK_SCROLL, mDI_MOVE_ENDCHK_IN, mDI_MOVE_NUM };

struct diary_ovl_s {
    mCD_keep_diary_c* data;
    u8 field;
    u8 _05;
    s16 entry_len[mDI_FIELD_NUM];   /* text length */
    mDi_entry_c* current_entry;     /* text buffer being read/edited */
    u32 _0C; u8 _10; u8 _11; u8 _12; int _14; int _18;
    s16 move_proc;                  /* mDI_MOVE_* */
    s16 _1E; s16 _20; s16 _22; s16 _24; f32 _28; s16 _2C; s16 _2E; s16 _30; s16 _32;
    u32 trigger; u32 button; u32 last_button; u16 _40; u16 _42;
    s16 cursor_idx;                 /* saved editor caret */
    s16 _46;                        /* saved caret line */
    s16 _48;                        /* saved caret column */
};
```

Flow: READ → A → scroll → EDITOR (DIARY, 31 lines) → on end EDITENDCHK (BOARD: Yes/Rewrite) → Yes saves to ARAM and opens CPWARNING. Narration: on READ "Diary, <month>: <text>" (hotkeys to read by line); editor narration while writing.

### 15.3 Diary privacy — `m_cpwarning_ovl.c` (`mSM_OVL_CPWARNING` = 18)

Opened by the diary after saving (`m_diary_ovl.c:598`).

```c
struct cpwarning_ovl_s {
    u8 _00; u8 _01; u8 move_dir; u8 _03; u8 _04;
    u8 diary_edit_mode;   /* 0 = "Yes" (others may read), 1 = "No" (locked) */
    s16 _06; f32 scale; f32 counter_accum;
};
```

Text (lines 10-13): "Do you want to let anyone else see this diary?" Yes / No. Left/Right toggle, A confirms (`Now_Private->calendar.edit = diary_edit_mode`). Narration: speak question + selection; on change "Yes"/"No".

---

## 16. Gyroids — `m_haniwa_ovl.c`, `m_haniwaPortrait_ovl.c`, `m_hboard_ovl.c`

### 16.1 Gyroid storage — `mSM_OVL_HANIWA` (14)

Opened from the inventory (`m_inventory_ovl.c:2086/2088`) when talking to the gyroid at a house: `mSM_open_submenu(submenu, mSM_OVL_HANIWA, mSM_HANIWA_OPEN_ENTRUST|TAKE, home_idx)`. `data0` 0 = ENTRUST (house owner sets items/prices), 1 = TAKE (visitor buys/takes); `data1` = home index. Loads inventory + tag + hand + portrait; the cursor can move between the 4 gyroid slots and the player's pockets.

```c
/* include/m_home_h.h */
#define HANIWA_ITEM_HOLD_NUM 4
#define HANIWA_MESSAGE_LEN 128
enum { mHm_HANIWA_TRADE_0 /* free */, mHm_HANIWA_TRADE_1 /* display only */, mHm_HANIWA_TRADE_2 /* for sale, price = extra_data */, mHm_HANIWA_TRADE_3, mHm_HANIWA_TRADE_NUM };
typedef struct home_haniwa_item_s { mActor_name_t item; s16 exchange_type; u32 extra_data; } Haniwa_Item_c;
typedef struct home_haniwa_s {
    Haniwa_Item_c items[HANIWA_ITEM_HOLD_NUM]; /* held items */
    u8 message[HANIWA_MESSAGE_LEN];            /* message for visitors (4 lines x 32) */
    u32 bells;                                 /* held bells from selling items */
} Haniwa_c;
/* access: Save_Get(homes[menu_info[mSM_OVL_HANIWA].data1]).haniwa */

/* include/m_haniwa_ovl.h */
#define mHW_OVL_MSG_SIZE 22
enum { mHW_MSG_IKAGA, mHW_MSG_DONO, mHW_MSG_DONO2, mHW_MSG_OIKURA, mHW_MSG_KASIKO, mHW_MSG_DOREWO, mHW_MSG_MOU,
       mHW_MSG_OKANE, mHW_MSG_MAIDO, mHW_MSG_TADA, mHW_MSG_TADA2, mHW_MSG_MISE, mHW_MSG_BERU2, mHW_MSG_NUM };
struct haniwa_ovl_s {
    int msg_idx;              /* current speech-bubble message (mHW_MSG_*) */
    int msg_interrupt_idx;    /* temporary message (e.g. after an action), -1 none */
    int table_idx;
    int sub_idx;
    int msg_time;
    int msg_counter;          /* typewriter reveal count */
    u32 msg_price;
    u32 price;
    u8 msg[mHW_OVL_MSG_SIZE]; /* the gyroid's bubble text (full string, AC charset) */
    mHW_SET_INTERRUPT_MESSAGE_PROC set_interrupt_message_proc;
};
```

Message strings (`mHW_make_cond_message`, line 79): IKAGA "How can I help?", DONO "Choose one.", DONO2 "May I help you?", OIKURA "How much?", KASIKO "Got it!", DOREWO "Choose one.", MOU "You don't have room.", OKANE "You can't afford that.", MAIDO "Thank you very much!", TADA "That's free", TADA2 "Give Away", MISE "That's display only.", BERU2 "It's <price> Bells". Selection logic (`mHW_make_message_normal`, line 166): cursor on a gyroid slot (`tags[0].table == mTG_TABLE_HANIWA`, slot = `tags[0].tag_col` 0..3) → free/display/price message by `exchange_type`; empty slot → "How can I help?"/"May I help you?".

Narration: on open "Gyroid. <message>". On slot change: "Slot k: <item name> — free / display only / <price> Bells | empty". When `msg_idx` changes (and `msg` differs), speak `msg` (convert charset) — it's the gyroid's reaction ("Got it!", "Thank you very much!", "You can't afford that."). In ENTRUST, after selling, `haniwa.bells` holds earnings. The cursor in the inventory part and the action popups are the tag overlay's domain.

### 16.2 Gyroid portrait — `mHP_Ovl_c` (no `mSM_OVL_*` id; helper loaded by HANIWA/HBOARD)

```c
struct haniwaPortrait_ovl_s {
    cKF_SkeletonInfo_R_c keyframe;
    s_xyz keyframe_work[8];
    s_xyz keyframe_morph[8];
    u8 _0D0[72];
    mHP_SET_HANIWAPORTRAIT_PROC set_haniwaPortrait_proc;
    mHP_HANIWAPORTRAIT_SHAPE_MOVE_PROC haniwaPortrait_shape_move_proc;
};
```

Pure animation (dancing gyroid); nothing to narrate.

### 16.3 Gyroid message board — `mSM_OVL_HBOARD` (2)

Opened by the gyroid actor (`src/actor/ac_haniwa_move.c_inc:358`, `mSM_open_submenu(submenu, mSM_OVL_HBOARD, 0, home_idx)`) to edit the house's visitor message. No private struct (`overlay->hboard_exists`); init immediately opens EDITOR `mED_TYPE_HBOARD` on `Save_Get(homes[data1].haniwa.message)` (4 lines, 192 px). Constants: `mHB_LINE_WIDTH_MAX 192`, `mHB_LINE_NUM 4`. Narration: "Message for visitors: <text>" then editor narration.

---

## 17. Patterns — needlework, design, cpedit, cporiginal, gba

### 17.1 Pattern list — `m_needlework_ovl.c` (`mSM_OVL_NEEDLEWORK` = 23)

Shows the player's 8 original designs (2 columns x 4 rows). Opened by:
* Able Sisters (`ac_npc_needlework_talk.c_inc:519` with `open_type` in `param3`; `:1158` CPORIGINAL), inventory (`m_tag_ovl.c:7147`, `mNW_OPEN_INV`), flag pole (`ac_flag.c:161`), sign board (`ac_sign.c:556`, DESIGN), gyroid (`ac_haniwa_move.c_inc:368`), GBA/e-Reader (`ac_npc_needlework_gba.c_inc:57/201`).

```c
#define mNW_DESIGN_COUNT mPr_ORIGINAL_DESIGN_COUNT  /* 8 */
enum { mNW_OPEN_DESIGN, mNW_OPEN_INV, mNW_OPEN_CPORIGINAL, mNW_OPEN_GBA, mNW_OPEN_CARD, mNW_OPEN_NUM };

struct needlework_ovl_s {
    u16 mark_flg;
    u16 hide_flg;
    mNW_original_design_c my_org[mPr_ORIGINAL_DESIGN_COUNT];   /* working copy */
    u8 my_org_no_table[mPr_ORIGINAL_DESIGN_COUNT];            /* display order -> design index */
};

/* include/m_needlework.h */
#define mNW_ORIGINAL_DESIGN_NAME_LEN 16
typedef struct original_data_s {            /* 0x220 */
  /* 0x000 */ u8 name[mNW_ORIGINAL_DESIGN_NAME_LEN];
  /* 0x010 */ u8 palette;                   /* palette set 0..15 */
  /* 0x011 */ u8 flag_design_set;
  /* 0x020 */ mNW_original_tex_c design;    /* 32x32 4bpp, 512 bytes */
} mNW_original_design_c;
```

Cursor via tag overlay: `tags[0].table == mTG_TABLE_NEEDLEWORK` (2 cols x 4 rows), slot = `tag_col + tag_row*2`; name = `mNW_get_image_name(submenu, slot)` (public, `include/m_needlework_ovl.h`), design = `mNW_get_image_data(submenu, slot)`. Choosing a design to edit opens DESIGN (`mSM_open_submenu(submenu, mSM_OVL_DESIGN, slot, 0)`, `ac_npc_needlework_talk.c_inc:535`). Narration: "Pattern k: <name>" per move.

### 17.2 Pattern editor — `m_design_ovl.c` (`mSM_OVL_DESIGN` = 25)

32x32 pixel editor (also used for the mask-cat demo design, `SCENE_START_DEMO3`). `param0` = slot → `image_no = mNW_get_image_no(submenu, param0)`, edits `Now_Private->my_org[image_no & 7]`.

Key fields of `struct design_ovl_s` (full struct in `include/m_design_ovl.h`; many fields unnamed):

```c
enum { mDE_MODE_MAIN, mDE_MODE_PALLET, mDE_MODE_GRID, mDE_MODE_TOOL, mDE_MODE_NUM };
enum { mDE_MAIN_MODE_PEN, mDE_MAIN_MODE_NURI /* fill */, mDE_MAIN_MODE_WAKU /* shapes */, mDE_MAIN_MODE_MARK /* stamps */, mDE_MAIN_MODE_UNDO, mDE_MAIN_MODE_NUM };

struct design_ovl_s {
    u16* palette_p;                      /* RGB5A3 palette of palette_no */
    mNW_original_tex_c texture;          /* displayed */
    mNW_original_tex_c work_texture;     /* edited pixels: 4bpp, index via mDE_POS2TEXEL(x,y), x odd = low nibble */
    mNW_original_tex_c undo_texture;
    rgb8_t rgb8_pal[mNW_PALETTE_COUNT];  /* 16 colours as 8-bit RGB (u8 r,g,b) */
    ...
    int cursor_x;                        /* 0..31 */
    int cursor_y;                        /* 0..31 */
    ...
    u8 palette_no;                       /* palette set 0..15 */
    u8 image_no;
    u8 _69D;                             /* grid shown */
    u8 _69E;                             /* tool variant in tool menu */
    u8 _69F;                             /* tool menu row 0 pen,1 fill,2 shape,3 stamp,4 undo */
    u8 _6A0.._6A3;                       /* chosen variant per tool */
    u8 _6A4;                             /* current colour index 1..15 */
    u8 _6A5;                             /* palette-mode cursor: 0 = palette-set row, 1..15 colours */
    ...
    u8 mode;                             /* mDE_MODE_* */
    u8 main_mode_act;                    /* mDE_MAIN_MODE_* */
    ...
};
#define mDE_POS_MIN 0
#define mDE_POS_MAX 31
#define mDE_POS2TEXEL(x, y) ((((x) & 7) + ((y) & 7) * 8 + ((((x) & 0x18) >> 3) + (((y) & 0x18) >> 3) * 4) * 0x40) >> 1)
```

Pixel read helper (static, copy it): `mDE_get_pal_on_cursor(design_ovl, x, y)` (line 631) — `idx = mDE_POS2TEXEL(x,y); (x & 1) ? data[idx] & 0xF : data[idx] >> 4`.

Controls (`mDE_move_Play` line 2172; `mDE_mode_main_move` line 1744): L/R cycle `mode` (main/palette/grid/tool); Start → EDITENDCHK (ORIGINAL_DESIGN: Yes saves palette + texture to `my_org`, Rewrite, Throw it out). Main mode: stick moves cursor (repeat/analog), A paints with the current tool, B = eyedropper (picks colour under cursor), C-Up/C-Down change `_6A4`, D-pad Left/Right cycle tool variants, X toggles grid, Y undo. Palette mode: stick Up/Down moves `_6A5`; on row 0 A/B change `palette_no`; on a colour A selects it. Tool mode: stick picks `_69F/_69E`, A applies.

Narration suggestion (blind pixel art is hard; give maximum information): on cursor move "x, y: colour k (<approx colour name from rgb8_pal[k]>)"; on `_6A4` change "Pen colour k <name>"; mode/tool changes; hotkeys to read a row/column as run-lengths ("row 5: 3 blue, 2 white…"), and to read the current palette. Colour naming: map `rgb8_pal[i]` to nearest named colour.

### 17.3 `m_cpedit_ovl.c` (`mSM_OVL_CPEDIT` = 19)

Empty stub: `struct cpedit_ovl_s { u8 pad; };`, Play/Wait/Obey do nothing, draw only draws its parent. Never opened by any `mSM_open_submenu` call in the tree. Ignore.

### 17.4 Memory-card patterns — `m_cporiginal_ovl.c` (`mSM_OVL_CPORIGINAL` = 24)

Opened from NEEDLEWORK (`m_needlework_ovl.c:535`, `mSM_open_submenu(submenu, mSM_OVL_CPORIGINAL, 2, 0)`) at Able Sisters: 8 folders x 12 patterns stored on the memory card, side by side with the player's 8 patterns.

```c
#define mCO_PAGE_NUM 8
#define mCO_ORIGINAL_NUM 12
#define mCO_FOLDER_NAME_LEN 12
struct cporiginal_s {
    mCD_keep_original_c* card_original;  /* {u16 checksum; u16 landid; u8 folder_names[8][12]; mNW_original_design_c original[8][12]; ...} */
    u8 page_order[mCO_PAGE_NUM];         /* page_order[0] = open folder (mCO_top_folder) */
    s16 timer;                           /* folder flip animation */
    u8 up_folder;
    u8 change_flg;
    int _10;
    u16 mark_flg;
    u16 hide_flg[mCO_PAGE_NUM];
    u8 _26;
    u8 cloth_org_no;
    u8 cloth_org_idx;
    u8 image_order[104];
};
```

Public getters: `mCO_top_folder(submenu)`, `mCO_get_folder_name(submenu, folder)`, `mCO_get_image_name(submenu, folder, idx)`. Tag tables: `mTG_TABLE_CPORIGINAL` (3x4), `mTG_TABLE_CPORIGINAL_NW` (player's 2x4), `mTG_TABLE_CPORIGINAL_WC` (8 folder tabs), `mTG_TABLE_CPORIGINAL_TI` (title, A renames folder via editor CP_TITLE). Narration: folder name on folder change; "<pattern name>" per cursor; verify index mapping against `image_order` before relying on `tag_col + tag_row*3`.

### 17.5 GBA / e-Reader transfer — `m_gba_ovl.c` (`mSM_OVL_GBA` = 26)

Opened from NEEDLEWORK (`m_needlework_ovl.c:540/545`, `data0` 3 = GBA, 4 = e-Reader card), `data2` = transfer data. `struct gba_ovl_s { u16 mark_flg; u16 hide_flg; mNW_original_design_c* original_p; u8 original_design_table_no; }`; getters `mGB_get_image_name(submenu, idx)`. Tag tables `mTG_TABLE_GBA` (4x2), `GBA_NW`, `CARD`, `CARD_NW`. On PC the GBA link is stubbed (`pc_stubs.c`), so this is low priority.

---

## 18. Mailbox — `m_mailbox_ovl.c` (`mSM_OVL_MAILBOX` = 11)

Opened from the inventory when you check your house mailbox (`m_inventory_ovl.c:2084`). Loads inventory + tag + hand: the left panel is the mailbox (10 letters), the right is your inventory letters.

```c
#define mMB_MAIL_COUNT HOME_MAILBOX_SIZE   /* 10 */
struct mailbox_ovl_s {
    u8 open_flag; u8 _01; u8 display_flag; u8 _03; int _04;
    u16 mark_bitfield;            /* multi-select marks */
    int mark_flag;
    mMB_GET_LAST_MAIL_IDX_PROC get_last_mail_idx_proc;
    f32 transfer_accum;
};
/* data: Common_Get(now_home)->mailbox[0..9] (Mail_c, see §7.2); unused slots: mMl_check_not_used_mail(mail) */
```

Cursor: `tags[0].table == mTG_TABLE_MBOX` (2 cols x 5 rows; index = `tag_col + tag_row*2`), or `mTG_TABLE_MAIL` when on the inventory side. Initial cursor = last used slot (`mMB_get_last_mail_idx`, line 12). A → tag popup (Read → BOARD READ, take, etc. — tag report). Narration: "Letter k: from <sender>, <unread/read>, <with present>" (`content.font`: RECV/RECV_PLAYER_PRESENT = unread; `present != EMPTY_NO`), "empty" for unused; on open "Mailbox, N letters".

---

## 19. Music player — `m_music_ovl.c` (`mSM_OVL_MUSIC` = 21)

Opened when interacting with a stereo/record player: `mSM_open_submenu(submenu, mSM_OVL_MUSIC, md_idx, 0)` (`src/actor/ac_my_room_msg_ctrl.c_inc:649`). Grid of all 55 K.K. songs (11 columns x 5 rows) + inventory.

```c
#define mMU_COL_NUM 11
#define mMU_ROW_NUM 5
struct music_ovl_s {
    u8 title[mIN_ITEM_NAME_LEN];     /* name of the song under the cursor ("?????" if not collected); updated in draw */
    s16 title_width;
    mActor_name_t title_md_item;     /* item the title belongs to */
    u32 mark_flg[2];                 /* 55-bit mark set */
};
```

Cursor: `tags[0].table == mTG_TABLE_MUSIC_MAIN`, `idx = tag_col + tag_row*11`, song item = `ITM_MINIDISK_START + idx`; collected test `ChkRoomMusicBox(idx)` (used in `mMU_check_music_collect_bit`, line 63). Narration: "<song name> | unknown song, row r column c"; "marked" if mark bit set.

---

## 20. Birthday & clock

### 20.1 Birthday — `m_birthday_ovl.c` (`mSM_OVL_BIRTHDAY` = 9)

Opened when a villager asks your birthday (`ac_quest_talk_normal_init.c:2228`, `ac_quest_talk_island.c:1857`).

```c
enum { mBR_Ovl_IDX_MONTH, mBR_Ovl_IDX_DAY, mBR_Ovl_IDX_DATE_NUM, mBR_Ovl_IDX_OK = mBR_Ovl_IDX_DATE_NUM, mBR_Ovl_IDX_NUM };
struct birthday_ovl_s {
  u16 birthday_data[mBR_Ovl_IDX_DATE_NUM];   /* [0] month 1..12, [1] day */
  int idx;                                    /* field 0 month, 1 day, 2 OK */
};
```

Controls (`mBR_move_Play`, line 22): A/Right next field, B/Left previous, Up/Down change value (validated against month length), Start or A on OK saves to `Now_Private->birthday`. Strings: "When's your birthday?", "OK"; month names are textures. Narration: "Birthday: <Month> <day>; editing month/day/OK".

### 20.2 Clock — `m_timeIn_ovl.c` (`mSM_OVL_TIMEIN` = 3)

Opened at game start by Rover (`ac_npc_guide_move.c_inc:685`, `mTI_OVL_OPEN_INITIAL`) and from the player-select "change time" option (`ac_npc_p_sel2_talk.c_inc:1265`, `mTI_OVL_OPEN_NORMAL`). **First-play critical.**

```c
#define mTI_MIN_YEAR 1
#ifdef TARGET_PC
#define mTI_MAX_YEAR 99
#else
#define mTI_MAX_YEAR 30
#endif

enum { mTI_IDX_HOUR, mTI_IDX_MIN, mTI_IDX_MONTH, mTI_IDX_DAY, mTI_IDX_YEAR, mTI_IDX_OK, mTI_IDX_NUM = mTI_IDX_OK };
enum { mTI_OVL_OPEN_NORMAL, mTI_OVL_OPEN_INITIAL, mTI_OVL_OPEN_NUM };

struct timeIn_ovl_s {
    u16 values[mTI_IDX_NUM];     /* hour 0-23, min 0-59, month 1-12, day, year offset from 2000 */
    int sel_idx;                 /* field 0..4, 5 = OK */
    u16 saved_min;
    u16 input_disabled_flag;     /* TRUE while the clock hands animate after moving to OK */
    lbRTC_time_c original_time;
    int init_flag;
#ifdef TARGET_PC
    f32 clock_step_accum;
#endif
};
```

Controls (`mTI_move_Play`, line 124): A/Right next field (reaching OK animates the analog clock; input blocked meanwhile), B/Left previous, Up/Down change (wrap hour 23/min 59/year 1..99, invalid dates corrected), Start or A on OK commits (initial: sets RTC; normal: flags time change, `cheated_flag` if changed). Narration: "Set the clock. Hour: 3 PM" etc.; per-field speech on `sel_idx`/`values[]` change; full summary "3:05 PM, Monday, October 25, 2026" on OK.

---

## 21. Memory-card letter storage — `m_cpmail_ovl.c` (`mSM_OVL_CPMAIL` = 17)

Opened from the inventory (`m_inventory_ovl.c:2082`) — letter storage at the post office (8 folders x 20 letters on the memory card + your 10 inventory letters).

```c
#define mCM_FOLDER_NAME_MAX_WIDTH 120
struct cpmail_ovl_s {
    mCD_keep_mail_c* card_mail;                       /* {u16 checksum; u16 landid; u8 folder_names[8][12]; Mail_c mail[8][20];} */
    Mail_c player_mail[mPr_INVENTORY_MAIL_COUNT];     /* copy of Now_Private->mail[10] */
    u8 page_order[mCD_KEEP_MAIL_PAGE_COUNT];          /* page_order[0] = open folder */
    s16 page_move_timer;
    u8 next_page_id;
    u8 _BB3;
    u32 mark_bitfield;
    int mark_flag;
    u8 _BBC;
    u32 mark_bitfield2;
};
```

Tag tables: `mTG_TABLE_CPMAIL` (4x5 = 20 letters of the open folder; letter = `card_mail->mail[page_order[0]][idx]`), `mTG_TABLE_CPMAIL_WC` (8 folder tabs), `mTG_TABLE_CPMAIL_TI` (folder title; A renames with editor CP_TITLE), `mTG_TABLE_MAIL` (inventory side). Exit asks EDITENDCHK (CPACK: Yes = save to card, Rewrite = continue, Throw it out = discard changes). Narration like the mailbox plus folder names.

---

## 22. Secret codes — `m_passwordMake_ovl.c` (29), `m_passwordChk_ovl.c` (30)

Opened by Tom Nook's shop dialog (`ac_npc_shop_common.c:3091` make, `:3110` check).

```c
/* passwordMake */
enum { mPM_ENTRY_TOWN, mPM_ENTRY_PLAYER, mPM_ENTRY_NUM };
struct passwordMake_ovl_s {
    int selected_idx;                /* which field the editor is on */
    u8 lengths[mPM_ENTRY_NUM];
    u8 town_name[LAND_NAME_SIZE];    /* 8 */
    u8 player_name[PLAYER_NAME_LEN]; /* 8 */
};
/* title "Enter a receiver."; result copied to menu_info->data2 on editor end */

/* passwordChk */
#define mPC_STR_SIZE 14
#define mPC_LINE_COUNT 2
struct passwordChk_ovl_s {
    int selected_line;               /* 0/1 */
    u8 _04; u8 _05;
    u8 line0[mPC_STR_SIZE];
    u8 line1[mPC_STR_SIZE];
};
/* title "Enter a secret code."; 28 chars total, copied to data2 (line0 then line1) on end;
   invalid letters -> warning mWR_WARNING_PW_CHK (allowed set: A-Z a-z % & # @ 2-9; 0->O and 1->l accepted) */
```

Both just host the EDITOR (types PASSWORDMAKE/PASSWORDCHK; see §3.5 for their field switching and overwrite rules). Narration: title, which field/line, then editor narration; for codes, spell character by character (codes are case-sensitive and use look-alike characters).

---

## 23. Non-UI "overlay" modules (no `mSM_OVL_*`, nothing on screen)

These are overlay *code segments* (memory-saving on the original hardware), not menus:
* `m_huusui_room_ovl.c` — `void mHsRm_HuusuiRoomOvl(int player_no)` (line 261, called from `m_huusui_room.c:18`): Feng Shui evaluation of the player's house; writes `Common_Set(money_power, …)` and `Common_Set(goods_power, …)` (luck values). Could be exposed as an info hotkey ("Feng Shui: money luck N, item luck M").
* `m_mark_room_ovl.c` — `int mMkRm_MarkRoomOvl(int player_no)` (line 3647, called from `m_mark_room.c:162`): HRA scoring; returns points and sends the HRA letter (`mMkRm_SendMarkLetter`). The letter is then readable via BOARD.
* `m_all_grow_ovl.c` — `mAGrw_RenewalFgItem_ovl(lbRTC_time_c*, int*)` (called from `m_all_grow.c:288`): daily regrowth of weeds/trees/fossils/money rock etc. No UI.
* `m_random_field_ovl.c` — `mRF_MakeRandomField_ovl(...)` (called from `m_random_field.c:10`): new-town acre generation. No UI.

---

## 24. Recommended (optional) minimal hooks

None are required; these reduce duplication or fix pc-layer issues.

1. **Single poll call site** (if the access layer wants to run exactly once per game logic tick, after the submenu moved): in `src/game/m_play.c` right after `mSM_submenu_move(&play->submenu);` (line 523):
   ```c
   #ifdef TARGET_PC
       { extern void pc_access_submenu_update(GAME_PLAY*); pc_access_submenu_update(play); }
   #endif
   ```
2. **Editor key lookup** (avoid copying the 6 tables), at the end of `src/game/m_editor_ovl.c`:
   ```c
   #ifdef TARGET_PC
   int mED_pc_get_key_code(mED_Ovl_c* editor_ovl, int col, int row) { return mED_get_code(editor_ovl, col, row); }
   int mED_pc_get_exchange_code(mED_Ovl_c* editor_ovl) { return editor_ovl->exchange_code; }
   #endif
   ```
3. **pc_typing fixes** (PC layer only): correct `ascii_map` (`#`→209, `+`→180, `/`→174, `;`→208, `\\`→222, `~`→42, `*`→-1 or 192, `|`→151); make keyboard pad mapping work while the editor is not in PLAY (e.g. in `mED_move_Wait` set `g_pc_editor_active = 0`, and it is set back to 1 in `mED_move_Play`); optionally add a callback/flag so the access layer can speak "typing mode on/off".
4. **Static string tables** the access layer needs to duplicate (or export under TARGET_PC): LEDIT titles (`m_ledit_ovl.c:11-17`), EDITENDCHK strings (`m_editEndChk_ovl.c:34-37`), warning lines (`m_warning_ovl.c:28-248`), address titles (`m_address_ovl.c:66-67`), map labels (`m_map_ovl.c:520-596`), catalog categories (`m_tag_ovl.c:595-605`), gyroid messages (`m_haniwa_ovl.c:79-92`), mscore dialog (`m_mscore_ovl.c:127-129`), bank/repay labels, birthday/clock/cpwarning/password titles. All quoted in this report.

---

## 25. Implementation sketch & priorities

### 25.1 Generic per-overlay narrator (Stardew Access style)

Stardew Access narrates menus from draw postfix patches with a "speak only when the string changes" check (`TextBoxPatch.DrawPatch` keeps `textBoxQuery`; `ScreenReader.SayWithMenuChecker` dedupes per menu; `BillboardPatch` builds a calendar day sentence; `LetterViewerMenuPatch` reads the whole letter + attachments). Equivalent here:

```c
typedef struct { int type; char last_focus[512]; int opened; } AccOvlState;

void pc_access_submenu_update(GAME_PLAY* play) {
    Submenu* sm = &play->submenu;
    if (sm->process_status != mSM_PROCESS_PLAY || sm->overlay == NULL) { acc_submenu_closed(); return; }
    int stack[8]; int n = acc_sm_stack(sm, stack);
    int focus = acc_focus(sm, stack, n);          /* handles the ADDRESS-under-EDITOR exception */
    if (focus != s_last_focus_type) { acc_announce_open(sm, focus); s_last_focus_type = focus; }
    char buf[512];
    acc_describe_focus(sm, focus, buf, sizeof buf);   /* per-overlay function from §§3-22 */
    if (strcmp(buf, s_last_focus_text)) { speak(buf, /*interrupt*/1); strcpy(s_last_focus_text, buf); }
    acc_editor_diff(sm);                          /* character echo, only if EDITOR in stack */
}
```

Use `proc_status == mSM_OVL_PROC_MOVE` (sliding) to delay the "opened" announcement until PLAY if desired, but don't make the user wait more than a few frames.

Keyboard hotkeys (reserve keys not bound by `pc_keybindings.c`: e.g. F1-F12, number row, `[ ] ; '`, Ctrl combos; Tab is taken by typing mode while editing):
* "Repeat current focus", "Read whole screen/text", "Read current line", "Where am I in this menu" (index/total), "Help: controls for this overlay".

### 25.2 Priority order (by how blocking each screen is)

1. **TIMEIN + LEDIT(player name, town name)** — required to start a new game (Rover on the train).
2. **EDITOR (+ pc_typing fixes) + EDITENDCHK + WARNING** — every text interaction.
3. **BOARD + ADDRESS + MAILBOX** — letters are core gameplay (gifts, quests).
4. **MAP** — orientation; also reuse its data for global "where is" features.
5. **CATALOG** — ordering items.
6. **BANK / REPAY** — mortgage progression.
7. **NOTICE** — bulletin board (event info, fishing tourney results).
8. **MSCORE** — town tune.
9. **CALENDAR / DIARY / CPWARNING**, **BIRTHDAY**.
10. **HANIWA / HBOARD** — gyroid storage/messages.
11. **NEEDLEWORK / DESIGN / CPORIGINAL**, **MUSIC**, **CPMAIL**, **PASSWORD**, **GBA** (lowest; GBA stubbed on PC).

---

## 26. Quick reference: per-overlay "what to read"

| Overlay | private struct ptr | focus / cursor fields | content source |
|---|---|---|---|
| EDITOR | `editor_ovl` | `select_col/row`, `input_mode`, `shift_mode`, `arrange`, `cursor_idx`, `_22/_24` | `input_str[0..now_str_len)` |
| EDITENDCHK | `editEndChk_ovl` | `moving_in`, `selected_answer` | "Is this OK?" / Yes / Rewrite / Throw it out; result `menu_info[15].data1` |
| WARNING | `warning_ovl` | `selected` (id 0) | text by `menu_info[16].data0` |
| LEDIT | (none) | editor | title by `menu_info[4].data0` |
| BOARD | `board_ovl` | `field`, `header_pos` | `mail.content.header/body/footer`, recipient/sender, `present`, `paper_type` |
| ADDRESS | `address_ovl` | `proc_idx`, `curIdx`, `selected_entry` | `player_mail_name[]`, `animal_mail_name[]` |
| MAP | `map_ovl` | `sel_bx`, `sel_bz` | `label_info[bz][bx]`, `player_bx/bz`, block kinds, town name |
| CATALOG | `catalog_ovl` | `tag_ovl->tags[0].table/tag_row`, `menu_data[page_order[0]].top_idx` | `item_list[]`, `item_data[item_data_idx].price` |
| BANK | `bank_ovl` | `cursol` | `bank_bell`, `now_bell`, `bell`, `player_bell` |
| REPAY | `repay_ovl` | `cursor_idx` | `repay_amount`, `loan`, `money` |
| NOTICE | `notice_ovl` | `mode`, `now_page`, `disp_page` | `Save_Get(noticeboard[i])`, `post` (new) |
| MSCORE | `mscore_ovl` | `cursor_idx`, `menu_idx` (clear dialog), proc OBEY | `melody[16]` |
| CALENDAR | `calendar_ovl` | `move_proc_idx`, `_1056`, `_1057`, `_1042` | `month_entries[]`, `event_name_str` |
| DIARY | `diary_ovl` | `move_proc` | `current_entry->text` |
| CPWARNING | `cpwarning_ovl` | `diary_edit_mode` | fixed text |
| HANIWA | `haniwa_ovl` | `tags[0].table/tag_col` | `Save_Get(homes[d1]).haniwa.items[]`, `msg` |
| HBOARD | (none) | editor | `haniwa.message` |
| NEEDLEWORK | `needlework_ovl` | `tags[0]` (2x4) | `mNW_get_image_name()` |
| DESIGN | `design_ovl` | `cursor_x/y`, `mode`, `main_mode_act`, `_6A4`, `_6A5`, `_69F` | `work_texture`, `rgb8_pal[]`, `palette_no` |
| CPORIGINAL | `cporiginal_ovl` | `tags[0]`, `page_order[0]` | `mCO_get_folder_name/image_name()` |
| GBA | `gba_ovl` | `tags[0]` | `mGB_get_image_name()` |
| MAILBOX | `mailbox_ovl` | `tags[0]` (2x5) | `Common_Get(now_home)->mailbox[10]` |
| MUSIC | `music_ovl` | `tags[0]` (11x5) | `title[]`, `ChkRoomMusicBox()` |
| BIRTHDAY | `birthday_ovl` | `idx` | `birthday_data[2]` |
| TIMEIN | `timeIn_ovl` | `sel_idx`, `input_disabled_flag` | `values[5]` |
| CPMAIL | `cpmail_ovl` | `tags[0]`, `page_order[0]` | `card_mail->mail[][]`, `folder_names[]` |
| PASSWORDMAKE | `passwordMake_ovl` | `selected_idx` | `town_name`, `player_name` |
| PASSWORDCHK | `passwordChk_ovl` | `selected_line` | `line0`, `line1` |
| CPEDIT | `cpedit_ovl` | — | (empty stub) |
