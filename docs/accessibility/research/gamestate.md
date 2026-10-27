# Global Game State & Info Queries — Accessibility Research Report

Subsystem: global game state (time, weather, town, player, money, residents, events, mail, quests,
turnips, museum, shop, fish records, calendar) for the screen-reader layer `pc/src/pc_access_*.c`.

Repo root: `C:/Users/<user>/ACGC-PC-Port` (all paths below are relative to it).
Build defines that matter (from `pc/CMakeLists.txt:35-41`): `TARGET_PC`, `VERSION=0` (= US `VER_GAFE01_00`),
`BUGFIXES`, `PC_ENHANCEMENTS`, `KEYBOARD_TYPING`.

Everything in this report is readable by polling — nothing here strictly needs a hook — with one
exception: event **start hours** (section 9.6). A 3-line `#ifdef TARGET_PC` accessor gives those.

---

## 0. TL;DR — accessor cheat sheet

| Query | Exact expression | Type / notes |
|---|---|---|
| Year / month / day | `Common_Get(time.rtc_time.year)`, `.month`, `.day` | `u16`, `u8` (1–12), `u8` (1–31) |
| Weekday | `Common_Get(time.rtc_time.weekday)` | `u8`, 0=Sunday … 6=Saturday (`lbRTC_SUNDAY`…) |
| Hour / minute / second | `Common_Get(time.rtc_time.hour)`, `.min`, `.sec` | `u8`, 24-hour |
| Seconds since midnight | `Common_Get(time.now_sec)` | `int` |
| Season | `Common_Get(time.season)` | `u32`, `mTM_SEASON_SPRING=0, SUMMER=1, AUTUMN=2, WINTER=3` |
| Sub-season term | `Common_Get(time.term_idx)` | `u32`, 0–17 (table in §2.4) |
| Live weather (town) | `Common_Get(weather)`, `Common_Get(weather_intensity)` | `s16`, `mEnv_WEATHER_*`, `mEnv_WEATHER_INTENSITY_*` |
| Today's saved weather | `mEnv_SAVE_GET_WEATHER_TYPE(Save_Get(weather))`, `mEnv_SAVE_GET_WEATHER_INTENSITY(Save_Get(weather))` | packed `u8` |
| Island weather | `Common_Get(island_weather)`, `Common_Get(island_weather_intensity)` | `s16` |
| Weather where the player is | `mEnv_NowWeather()` | returns CLEAR indoors |
| Rainbow visible | `Common_Get(rainbow_opacity) > 0.0f` | `f32` |
| Wind strength | `mEnv_GetWindPowerF()` | `f32` 0..1 |
| Town name | `Save_Get(land_info.name)` or `mLd_GetLandName()` | `u8[8]`, game charset, space padded |
| Town name + "mura" suffix | `mLd_GetLandNameStringAddMura(buf)` | buf ≥ `LAND_NAME_MURA_SIZE` (10) |
| Player name | `Now_Private->player_ID.player_name` | `u8[8]`, game charset |
| Player index | `Common_Get(player_no)` | `u8`, 0–3, 4 = foreigner (`mPr_FOREIGNER`) |
| Wallet | `Now_Private->inventory.wallet` | `u32`, max `mPr_WALLET_MAX` = 99,999 |
| Bank savings | `Now_Private->bank_account` | `u32`, max `mPr_DEPOSIT_MAX` = 999,999,999 |
| House loan left | `Now_Private->inventory.loan` | `u32` (0 = paid off) |
| House size | `Save_Get(homes[mHS_get_arrange_idx(Common_Get(player_no))]).size_info.size` or `Common_Get(now_home)->size_info.size` | `mHm_HOMESIZE_*` |
| Residents count | `mNpc_GetAnimalNum()` (exact) or `Save_Get(now_npc_max)` (cached) | `int` / `u8` |
| Resident i | `Save_Get(animals[i])` (i < `ANIMAL_NUM_MAX` = 15) | `Animal_c`; empty if `mNpc_CheckFreeAnimalInfo(&animal)` |
| Resident name | `mNpc_GetNpcWorldNameAnm(u8 dst[8], &Save_Get(animals[i]).id)` | game charset |
| Resident house acre | `Save_Get(animals[i]).home_info.block_x / block_z` (+ `ut_x / ut_z`) | label `"QABCDEF"[bz]` + `'0'+bx` |
| Event today (any hour) | `mEv_check_run_today(mEv_EVENT_x)` | loop x = 0 … `mEv_EVENT_NUM-1` |
| Event active this hour | `mEv_check_status(mEv_EVENT_x, mEv_STATUS_ACTIVE)` or `mEv_check_schedule(x)` | |
| Event running (actors spawned) | `mEv_check_status(x, mEv_STATUS_RUN)` | |
| Event's last active hour | `mEv_get_end_time(x)` | 0–23 or -1 |
| Tortimer event running now (+ game's name) | `u8 e = mSC_get_soncho_event();` then `mSC_get_event_name_str(buf, len, e)` | `0xFF` = none |
| Event location (acre) | `mEv_get_event_place(x, &bx, &bz)` | only while RUN |
| Mail in mailbox | `mMl_count_use_mail_space(Common_Get(now_home)->mailbox, HOME_MAILBOX_SIZE)` | 0–10 |
| Unread mail | count `mailbox[i].content.font == mMl_FONT_RECV \|\| == mMl_FONT_RECV_PLAYER_PRESENT` | |
| Mailbox + post office queue | `mPO_count_mail(mHS_get_arrange_idx(Common_Get(player_no)))` | |
| Free pocket slots | count `Now_Private->inventory.pockets[i] == EMPTY_NO`, i < 15 | |
| Letters carried | `mMl_count_use_mail_space(Now_Private->mail, mPr_INVENTORY_MAIL_COUNT)` | 0–10 |
| Pocket item condition | `mPr_GET_ITEM_COND(Now_Private->inventory.item_conditions, i)` | 0 normal, 1 wrapped present, 2 quest item |
| Delivery quest on pocket i | `Now_Private->deliveries[i]` (same index as the pocket) | `mQst_delivery_c` |
| Errands | `Now_Private->errands[0..4]` | `mQst_errand_c` |
| Contest favours | `Save_Get(animals[i]).contest_quest` | `mQst_contest_c` |
| Quest to/from names | `mQst_GetToFromName(u8 to[8], u8 from[8], pocket_idx)` | |
| Turnip price today | `Kabu_get_price()` = `Save_Get(kabu_price_schedule.daily_price[Common_Get(time.rtc_time.weekday)])` | `u16`. On Sunday this is Joan's buy price |
| Turnip trend | `Save_Get(kabu_price_schedule.trade_market)` | `Kabu_TRADE_MARKET_TYPE_A/B/C` |
| Museum counts | `mMmd_CountDisplayedFossil()/Art()/Insect()/Fish()` | out of 25 / 15 / 40 / 40 |
| Shop level | `mSP_GetShopLevel()` = `Save_Get(shop).shop_info.shop_level` | `mSP_SHOP_TYPE_*` 0–3 |
| Shop open status | `mSP_ShopOpen()` | `mSP_SHOP_STATUS_*` |
| Shop hours | `mSP_GetShopOpenTime()`, `mSP_GetShopCloseTime()` | hour |
| Shop sales toward upgrade | `mSP_GetSalesSum()` (`Save_Get(shop).sales_sum`) | thresholds 25,000 / 90,000 / 240,000 |
| Scene / location | `Save_Get(scene_no)` (`SCENE_*`), `mFI_GetFieldId()` | §16 |

`Now_Private` is `Common_Get(now_private)`, a `Private_c*` (`include/m_common_data.h:355`).

---

## 1. The global access model

### 1.1 Macros (`include/m_common_data.h:339-382`, verbatim)

```c
extern common_data_t common_data;

#define Common_Get(name) (common_data.name)
#define Common_GetPointer(name) (&common_data.name)
#define Common_Set(name, value) (common_data.name = (value))

#define Save_Get(name) (Common_Get(save.save.name))
#define Save_GetPointer(name) (Common_GetPointer(save.save.name))
#define Save_Set(name, value) (Common_Set(save.save.name, value))

/* Useful for returning fg item data as a pointer to mActor_name_t */
#define Save_GetFG() Save_Get(fg[0][0].items[0])

#define Player_Palette_Get(idx) (Common_Get(now_private->my_org[idx].palette))
#define Player_Design_Get(idx) (Common_GetPointer(now_private->my_org[idx].design))

#define Now_Private (Common_Get(now_private))
...
#define Get_Villager(idx) (Save_Get(animals[idx]))

#define Get_Island() (Save_Get(island))
#define Get_Island_Villager() (Get_Island().animal)
...
#define NowPrivate_GetItemCond(i) mPr_GET_ITEM_COND(Now_Private->inventory.item_conditions, i)

#define CLIP(n) (Common_Get(clip).n)
```

`common_data` is defined in `src/game/m_common_data.c:8` (`common_data_t common_data;`). It is a plain global,
so any `pc/src/*.c` file can read it after `#include "m_common_data.h"`. `pc/src/pc_m_card.c` already includes
game headers this way.

### 1.2 Reaching the play struct

- `extern GAME* gamePT;` (`include/game.h:79`). `GAME` is at `include/game.h:17-34`:
  `graph, exec, cleanup, next_game_init, next_game_class_size, pads[4], …, frame_counter, …`.
- The in-game scene is the "play" game class. Test `gamePT != NULL && gamePT->exec == play_main`.
  `play_main` is `extern void play_main(GAME*)` (`include/m_play.h:121`, defined at `src/game/m_play.c:858`).
  Then cast it: `GAME_PLAY* play = (GAME_PLAY*)gamePT;`.
- `struct game_play_s` (`include/m_play.h:78-127`). The fields that matter here:

```c
struct game_play_s {
    /* 0x0000 */ GAME game;
    /* 0x00E0 */ s16 scene_id;
    /* 0x00E4 */ mFI_block_tbl_c block_table;
    ...
    /* 0x1CC0 */ Kankyo kankyo;
    /* 0x1D90 */ Global_light global_light;
    /* 0x1DA0 */ pause_t pause;
    /* 0x1DA8 */ Actor_info actor_info;
    /* 0x1DEC */ Submenu submenu;          /* submenu.process_status: mSM_PROCESS_WAIT(0)..END(4); PLAY(3) = menu open */
    ...
    /* 0x2090 */ u32 game_frame;
    /* 0x20AC */ Event_c event;            /* block_x/block_z = player's current acre as tracked by events */
    /* 0x20D0 */ u8 fb_fade_type;
    ...
};
```

- Player actor: `GET_PLAYER_ACTOR_NOW()` (`include/m_player_lib.h:194`) gives a `PLAYER_ACTOR*`. Its first
  member is `ACTOR actor_class`, so the position is `->actor_class.world.position` (`xyz_t`).
  `Common_Get(player_actor_exists)` (`s8`) is TRUE while the player actor is alive (`src/game/m_player.c:651/668`).

### 1.3 When the data is valid ("game ready" gate)

- `common_data` is wiped by `common_data_reinit()` (`src/game/m_common_data.c:10-33`). The title demo
  loads fake data into it (random players and villagers), and the PC port reloads the GCI afterwards
  (`pc_save_reload()`).
- `mEv_CheckTitleDemo()` returns `mEv_TITLEDEMO_LOGO (-1)` while booting/logo, `1..5` while a title demo is
  running, `mEv_TITLEDEMO_STAFFROLL (-9)` during K.K.'s credits, and `mEv_TITLEDEMO_NONE (0)` in real play
  (setters at `src/actor/ac_animal_logo.c:139`, `src/game/m_trademark.c:388`).
- Player select (`SCENE_PLAYERSELECT*`), the intro train (`SCENE_START_DEMO*`) and the title demo
  (`SCENE_TITLE_DEMO`) are also play-class scenes. `mEv_run` ignores them explicitly (`src/game/m_event.c:2025-2030`).
- `src/game/m_time.c:281` has `#ifdef TARGET_PC if (rtc_time->year == 0) return;` — year 0 means time is not set up yet.

Recommended gate:

```c
#include "m_play.h"   /* play_main, GAME_PLAY */
#include "m_scene_table.h"

static int acc_game_ready(void) {
    int scene;
    if (gamePT == NULL || gamePT->exec != play_main) return 0;
    if (mEv_CheckTitleDemo() != mEv_TITLEDEMO_NONE &&
        mEv_CheckTitleDemo() != mEv_TITLEDEMO_STAFFROLL) return 0;
    if (Common_Get(now_private) == NULL) return 0;
    if (Common_Get(time.rtc_time.year) == 0) return 0;
    scene = Save_Get(scene_no);
    switch (scene) {
        case SCENE_START_DEMO: case SCENE_START_DEMO2: case SCENE_START_DEMO3:
        case SCENE_PLAYERSELECT: case SCENE_PLAYERSELECT_2: case SCENE_PLAYERSELECT_3:
        case SCENE_PLAYERSELECT_SAVE: case SCENE_TITLE_DEMO:
            return 0;
    }
    return 1;
}
```

### 1.4 Threads and frame timing

- One frame runs in this order (`src/game.c:137-159`): `game_main()` calls `mTM_time()` (time update), then
  `this->exec(this)` (`play_main`), then BGM. After that `VIWaitForRetrace()` in `pc/src/pc_vi.c:47` calls
  `pc_platform_poll_events()` (`pc/src/pc_main.c:163-239`), which pumps SDL.
- All of this runs on **one thread**. A status hotkey handled inside `pc_platform_poll_events` (or a per-frame
  `pc_access_update()` called from `game_main` after `exec`) reads a consistent snapshot. Only the audio
  producer thread is separate.
- **Never call game string loaders from another thread.** `mString_Load_StringFromRom` uses a static DMA
  buffer (`src/game/m_string.c:8`). `mNpc_LoadNpcNameString` uses `static u8 dma_area[64]`
  (`src/game/m_npc.c:3775`). `mNpc_GetNpcWorldNameP` returns a static buffer.

### 1.5 Where to put the per-frame poll (minimal hook)

Option A (game code, one line): in `src/game.c` `game_main()`, after `this->exec(this);` (line 151):

```c
#ifdef TARGET_PC
    pc_access_update(this);
#endif
```

Option B (no game-code change): call it from `VIWaitForRetrace()` / `pc_platform_poll_events()` in the PC layer,
gated by `acc_game_ready()`.

Keyboard events arrive in `pc_platform_poll_events()`. Put a `pc_access_handle_event(&event)` call before
`pc_typing_handle_event(&event)` in the `SDL_KEYDOWN` case (`pc/src/pc_main.c:178-201`). Skip it when
`g_pc_paused`, when `pc_settings_menu_capture_active()`, and when `g_pc_typing_mode && g_pc_editor_active`
(in-game keyboard typing, `pc/include/pc_typing.h:29-31`).

---

## 2. Date and time

### 2.1 Structs (verbatim)

`include/lb_rtc.h:22-46`:

```c
typedef struct OSRTCTime { // from lbrtc library in N64
  u8 sec;
  u8 min;
  u8 hour;
  u8 day;
  u8 weekday;
  u8 month;
  u16 year;
} OSRTCTime;

typedef u8 lbRTC_sec_t;  typedef u8 lbRTC_min_t;  typedef u8 lbRTC_hour_t;  typedef u8 lbRTC_day_t;
typedef u8 lbRTC_weekday_t;  typedef u8 lbRTC_month_t;  typedef u16 lbRTC_year_t;

typedef OSRTCTime lbRTC_time_c;

typedef struct lbRTC_ymd_s {
  lbRTC_year_t year;
  lbRTC_month_t month;
  lbRTC_day_t day;
} lbRTC_ymd_c;

enum WEEKDAYS { lbRTC_SUNDAY = 0, lbRTC_MONDAY, lbRTC_TUESDAY, lbRTC_WEDNESDAY, lbRTC_THURSDAY,
                lbRTC_FRIDAY, lbRTC_SATURDAY, lbRTC_WEEK /* 7 */ };
enum MONTHS { lbRTC_JANUARY = 1, ... lbRTC_DECEMBER = 12 };
enum RTC_EQUALITY { lbRTC_LESS = -1, lbRTC_EQUAL = 0, lbRTC_OVER = 1 };
```

`include/m_common_data.h:44-60`:

```c
typedef struct time_s {
    u32 season;
    u32 term_idx;
    s16 bgitem_profile;
    s16 bgitem_bank;
    int now_sec;
    lbRTC_time_c rtc_time;
    s16 rad_min;  /* clock hand radial position for mins */
    s16 rad_hour; /* clock hand radial position for hours */
    u8 time_signal;
    u8 under_sec;
    u8 disp;
    u8 rtc_crashed;
    int rtc_enabled;
    int add_sec;
    int add_idx;
} Time_c;
```

It lives at `common_data.time` (offset `0x026110`).

### 2.2 Update cadence

`mTM_time()` (`src/game/m_time.c:450-524`) runs every frame from `game_main`. It refreshes
`time.rtc_time` (via `lbRTC_GetTime`, `src/lb_rtc.c:262`), sets `time.now_sec = sec + min*60 + hour*3600`,
calls `Kabu_manager()` when the day changes, and calls `mTM_renewal_renew_time()`. That last call sets the
daily "renew" flags when the date differs from `Save_Get(renew_time)`. Season/term are **not** recomputed
every frame; `mTM_set_season()` runs at scene start. Read them as-is.

Other time fields:

| Field | Meaning |
|---|---|
| `Save_Get(renew_time)` (`lbRTC_ymd_c`) | last date daily things renewed |
| `Common_Get(time_changed_flag)` (`u8`) | set when the player changed the clock in the time menu (`src/game/m_timeIn_ovl.c:112`) |
| `Common_Get(newly_set_time)`, `Common_Get(old_time)` (`lbRTC_time_c`) | new/old clock values from the time menu |
| `mTM_FIELD_RENEW_HOUR` (6) | `include/m_time.h:13`, the hour when "the day resets" for shop/fields |

Constants: `mTM_SECONDS_IN_HOUR`, `mTM_SECONDS_IN_DAY` etc. (`include/m_time.h:63-70`).
Year range on PC: `mTM_MIN_YEAR` 2001 … `mTM_MAX_YEAR` 2100 (`include/m_time.h:15-20`).

### 2.3 Season enum (`include/m_time.h:22-29`)

```c
enum { mTM_SEASON_SPRING = 0, mTM_SEASON_SUMMER, mTM_SEASON_AUTUMN, mTM_SEASON_WINTER, mTM_SEASON_NUM };
```

### 2.4 Term table (finer-grained season) — `src/game/m_time.c:66-157`

`mTM_get_termIdx()` (line 164) picks the first entry whose `(month, day)` is on or after today.
On the island it is always term 7 (summer).

| term | ends on (inclusive) | season | suggested speech |
|---|---|---|---|
| 0 | Feb 3 | WINTER | "mid winter" |
| 1 | Feb 17 | WINTER | "winter" |
| 2 | Feb 24 | WINTER | "late winter" |
| 3 | Mar 31 | SPRING | "early spring" |
| 4 | Apr 8 | SPRING | "spring, cherry blossoms" (bgitem 0x4F = blossom trees) |
| 5 | May 25 | SPRING | "spring" |
| 6 | Jul 22 | SUMMER | "early summer" |
| 7 | Aug 31 | SUMMER | "summer" |
| 8 | Sep 15 | SUMMER | "late summer" |
| 9 | Sep 30 | AUTUMN | "early autumn" |
| 10 | Oct 15 | AUTUMN | "autumn" |
| 11 | Oct 29 | AUTUMN | "autumn" |
| 12 | Nov 12 | AUTUMN | "autumn, leaves turning" |
| 13 | Nov 28 | AUTUMN | "late autumn" |
| 14 | Dec 9 | AUTUMN | "late autumn" |
| 15 | Dec 17 | WINTER | "winter, snow" (bgitem 0x51 = snow) |
| 16 | Dec 25 | WINTER | "winter, snow" |
| 17 | Dec 31 | WINTER | "winter" |

### 2.5 Localised strings from ROM (US ROM = English) — `include/m_string.h`, `src/game/m_string.c`

```c
extern void mString_Load_StringFromRom(u8* dst, int dst_len, int str_no);
extern int mString_Load_YearStringFromRom(u8* dst, lbRTC_year_t year);      /* 6 chars, returns length */
extern int mString_Load_MonthStringFromRom(u8* dst, lbRTC_month_t month);   /* dst >= 9, returns length */
extern int mString_Load_WeekStringFromRom(u8* dst, lbRTC_weekday_t weekday);/* dst >= 9 */
extern int mString_Load_DayStringFromRom(u8* dst, lbRTC_day_t day);         /* dst >= 4 ("1st", "2nd"...) */
extern int mString_Load_HourStringFromRom(u8* dst, lbRTC_hour_t hour);      /* dst >= 15 -> "3 PM" */
extern int mString_Load_MinStringFromRom(u8* dst, lbRTC_min_t min);
```

String ids (`include/m_string_data.h`): `mString_AM 0x001`, `mString_PM 0x002`, `mString_WEEKDAY_START 0x009`,
`mString_DAY_START 0x64E`, `mString_MONTH_START 0x66D`, `mString_SONCHO_EVENT_NAME_START 0x6F8`.
Output is game charset, space padded. `mMsg_Get_Length_String(str, len)` (`src/game/m_msg_main.c_inc:470`)
returns the length with trailing `CHAR_SPACE` trimmed. Using these keeps speech localised for PAL/JP builds.
For an English-only build, plain C string tables are simpler and safer (no ARAM access).

### 2.6 Recommended speech format

"3:05 PM, Monday, October 25th, 2026. Autumn." For "early/late", use the term table.
Seconds are noise; leave them out. Also give 24-hour time when a config flag is set.

```c
static void acc_fmt_time(char* out, size_t cap) {
    static const char* wd[7] = {"Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"};
    static const char* mo[13] = {"","January","February","March","April","May","June","July",
                                 "August","September","October","November","December"};
    static const char* season[4] = {"spring","summer","autumn","winter"};
    lbRTC_time_c t = Common_Get(time.rtc_time);
    int h12 = t.hour % 12; if (h12 == 0) h12 = 12;
    int d = t.day;
    const char* suf = (d % 10 == 1 && d != 11) ? "st" : (d % 10 == 2 && d != 12) ? "nd"
                    : (d % 10 == 3 && d != 13) ? "rd" : "th";
    snprintf(out, cap, "%d:%02d %s, %s, %s %d%s, %u. %s.",
             h12, t.min, t.hour < 12 ? "AM" : "PM",
             wd[t.weekday % 7], mo[(t.month >= 1 && t.month <= 12) ? t.month : 0], d, suf,
             (unsigned)t.year, season[Common_Get(time.season) & 3]);
}
```

---

## 3. Weather and environment

### 3.1 Enums (`include/m_kankyo.h:33-50, 78-79`, verbatim)

```c
enum weather {
    mEnv_WEATHER_CLEAR,   /* 0 */
    mEnv_WEATHER_RAIN,    /* 1 */
    mEnv_WEATHER_SNOW,    /* 2 */
    mEnv_WEATHER_SAKURA,  /* 3  cherry-blossom petals */
    mEnv_WEATHER_LEAVES,  /* 4  (never stored: aWeather_weatherinfo_CommonSet maps >= LEAVES to 0) */
    mEnv_WEATHER_NUM
};

enum weather_intensity {
    mEnv_WEATHER_INTENSITY_NONE,   /* 0 */
    mEnv_WEATHER_INTENSITY_LIGHT,  /* 1 */
    mEnv_WEATHER_INTENSITY_NORMAL, /* 2 */
    mEnv_WEATHER_INTENSITY_HEAVY,  /* 3 */
    mEnv_WEATHER_INTENSITY_NUM,
};

#define mEnv_SAVE_GET_WEATHER_TYPE(w) (((w) & 0xF0) >> 4)
#define mEnv_SAVE_GET_WEATHER_INTENSITY(w) ((w) & 0xF)
```

Other constants: `mEnv_RAINBOW_TIME_START 9h`, `mEnv_RAINBOW_TIME_END 15h`, `mEnv_RAINBOW_TIME_BYE 15:30`,
`mEnv_NPC_LIGHTS_OFF_TIME 5h`, `mEnv_NPC_LIGHTS_ON_TIME 18h` (`include/m_kankyo.h:13-21`).

### 3.2 Where the weather lives

| Storage | Type | Meaning |
|---|---|---|
| `Save_Get(weather)` (`Save_t` 0x020F19) | `u8` packed `(type<<4)\|intensity` | today's town weather, decided once per day |
| `Common_Get(weather)` / `Common_Get(weather_intensity)` (0x02666C/E) | `s16` | **live** weather type/level; changes on island trips and during transitions |
| `Common_Get(weather_time)` | `lbRTC_time_c` | when the weather was last decided |
| `Common_Get(island_weather)` / `island_weather_intensity` (0x02DBA2/4) | `s16` | island weather (80% clear, else heavy rain) |
| `Common_Get(wind)` (`s_xyz`), `Common_Get(wind_speed)` (`f32`) | | wind vector |
| `Common_Get(rainbow_opacity)` | `f32` 0..1 | rainbow currently drawn |
| `Save_Get(rainbow_reserved)`, `rainbow_month/day` | | rainbow scheduled after rain (summer, 9:00–15:00) |

Decision code:
- `mEnv_DecideWeather_GameStart()` (`src/game/m_kankyo_weather.c_inc:444`): random weather, overridden by event weather
  (`mEv_GetEventWeather`, `src/game/m_event.c:326` — forced clear on festival days, snow on Dec 24),
  and no rain during chores.
- `mEnv_DecideWeather_NormalGameStart()` (line 488): on a new day it re-rolls; otherwise it restores from `Save_Get(weather)`.
- Mid-session re-roll at day rollover: `src/actor/ac_weather.c:680-706`.
- `aWeather_weatherinfo_CommonSet()` (`src/actor/ac_weather.c:81-89`) writes the live values.
- `aWeather_ChangingWeather()` (`src/actor/ac_weather.c:811`) is TRUE while a change is in progress.
- PC override: `g_pc_weather_override` / `g_pc_weather_intensity_override` (`pc/include/pc_platform.h:78-79`).
- `mEnv_NowWeather()` (`src/game/m_kankyo_weather.c_inc:536`) returns `Common_Get(weather)` only outdoors
  (`mFI_GET_TYPE(mFI_GetFieldId()) == mFI_FIELD_FG`), else CLEAR. Title demos force types.

### 3.3 Mapping to words

`mEnv_RandomWeather` (`src/game/m_kankyo_weather.c_inc:67-171`) only produces these (type, intensity) pairs:

| type | intensity | Speak |
|---|---|---|
| CLEAR | any | "Clear" / "Sunny" (say "Clear night" when hour ≥ 18 or < 5) |
| RAIN | LIGHT (1) | "Rain" |
| RAIN | HEAVY (3) | "Thunderstorm" (heavy rain with thunder, `ac_weather.c:739`) |
| SNOW | LIGHT | "Snow" |
| SNOW | HEAVY | "Blizzard" / "Heavy snow" |
| SAKURA | LIGHT | "Cherry blossom petals falling" |
| SAKURA | HEAVY | "Cherry blossom petals falling heavily" |

NORMAL (2) only appears during transitions or from the CLI override; treat it as "moderate".
If `Common_Get(rainbow_opacity) > 0`, add "Rainbow in the sky".
Add wind: `mEnv_GetWindPowerF()` (`f32` clamped 0..1): < 0.25 "calm", < 0.6 "breezy", else "windy".
Indoors, still report the town weather ("Outside: rain") using `Common_Get(weather)` when
`mFI_CheckInIsland()` is false; when it is true, use the island weather.

---

## 4. Town information

`include/m_land_h.h:11-19`:

```c
#define LAND_NAME_SIZE 8
#define LAND_NAME_MURA_SIZE (LAND_NAME_SIZE + 2)

typedef struct land_info_s {
  /* 0x00 */ u8 name[LAND_NAME_SIZE];
  /* 0x08 */ s8 exists;
  /* 0x0A */ u16 id;
} mLd_land_info_c;
```

- `Save_Get(land_info)` (Save_t 0x009120). `mLd_GetLandName()` returns `Save_Get(land_info.name)`
  (`src/game/m_land.c:212`).
- `mLd_GetLandNameStringAddMura(u8* buf)` (`src/game/m_land.c:171`) appends the localised "town"/"mura"
  suffix (string 484). Usually you just speak "<name>".
- `mLd_PlayerManKindCheck()` (`src/game/m_land.c:242`): TRUE when the current player is a foreigner
  (visiting from another save). Then `Common_Get(now_home) == NULL`.

Other town facts:

| Fact | Expression |
|---|---|
| Native fruit | `Save_Get(fruit)`: `ITM_FOOD_APPLE 0x2800`, `CHERRY 0x2801`, `PEAR 0x2802`, `PEACH 0x2803`, `ORANGE 0x2804` (`include/m_name_table.h:2618-2627`) |
| Town tune | `Save_Get(melody)` (`u64`, 16 nibbles = notes) |
| Station type | `Save_Get(station_type)` |
| Statues built | `Save_Get(num_statues)` |
| Residents | `Save_Get(now_npc_max)` (`u8`) |
| Villager moving out | `Save_Get(remove_animal_idx)` (`u8`, `0xFF` = nobody) |
| Island name | `Save_Get(island).name` (`u8[mISL_ISLAND_NAME_LEN]`) |
| Islander | `Save_Get(island).animal` (`Animal_c`) |
| Extra bridge built | `Save_Get(bridge).exists` |

---

## 5. Player data (`Private_c`)

### 5.1 Struct (verbatim, `include/m_private.h:190-264`)

```c
struct private_s {
    /* 0x0000 */ PersonalID_c player_ID;      /* player's id info */
    /* 0x0014 */ s8 gender;                   /* gender/sex of player */
    /* 0x0015 */ s8 face;                     /* face type of player */
    /* 0x0016 */ u8 reset_count;              /* times player has reset */
    /* 0x0017 */ mMsm_record_c museum_record; /* museum items & remail info */

    /* must be a struct due to alignment of first member */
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

    /* 0x04A6 */ Mail_hs_c saved_mail_header; /* saved mail header/footer which is inserted when writing new letters */
    /* 0x04E0 */ Mail_c mail[mPr_INVENTORY_MAIL_COUNT]; /* letters in inventory */
    /* 0x1084 */ mActor_name_t backgound_texture;       /* inventory background shirt item id */
    /* 0x1086 */ u8 exists;                             /* 0/1 if player exists or not */
    /* 0x1087 */ u8 hint_count;                         /* total hints heard from villagers (initial dialog) */

    /* 0x1088 */ mPr_cloth_c cloth;            /* { u16 idx; mActor_name_t item; } */

    /* 0x108C */ AnmPersonalID_c stored_anm_id; /* foriegn animal personal ID leftover from N64? */

    /* 0x109A */ mPr_destiny_c destiny;   /* player fortune, seemingly called destiny */
    /* 0x10A4 */ mPr_birthday_c birthday; /* player birthday */
    /* 0x10A8 */ mPr_catalog_order_c
        catalog_orders[mPr_CATALOG_ORDER_NUM];      /* items ordered from catalog to be mailed */
    /* 0x10BC */ u8 unk_10A8[24];                   /* seemingly unused? */
    /* 0x10D4 */ u32 aircheck_collect_bitfield[2];
    /* 0x10DC */ Anmremail_c remail;                /* scheduled mail received from a foreign villager? */
    /* 0x10F4 */ u32 reset_code;                    /* 0 when not reset, random value after reset */
    /* 0x10F8 */ mPr_animal_memory_c animal_memory; /* id and town of last animal to move to another town */
    /* 0x1102 */ u8
        complete_fish_insect_flags; /* bit0 = completed fish, bit1 = villager acknowledged completed fish, bit2 =
                                       completed insect, bit3 = villager acknowledged complete insect */
    /* 0x1104 */ lbRTC_year_t celebrated_birthday_year; /* last year a birthday was celebrated by card or visitor */

    /* catalog */
    /* 0x1108 */ u32 furniture_collected_bitfield[43];
    /* 0x11B4 */ u32 wall_collected_bitfield[3];
    /* 0x11C0 */ u32 carpet_collected_bitfield[3];
    /* 0x11CC */ u32 paper_collected_bitfield[2];
    /* 0x11D4 */ u32 music_collected_bitfield[2];

    /* 0x11DC */ mPr_map_info_c maps[mPr_FOREIGN_MAP_COUNT]; /* maps 'collected' for foreign towns */

    /* 0x122C */ u32 bank_account;                                        /* probably 'deposit' interally */
    /* 0x1240 */ mNW_original_design_c my_org[mPr_ORIGINAL_DESIGN_COUNT]; /* Able Sisters' designs */
    /* 0x2340 */ u8 my_org_no_table[mPr_ORIGINAL_DESIGN_COUNT];           /* order of designs */
    /* 0x2348 */ u32 state_flags;                    /* mPr_FLAG_* */
    /* 0x234C */ mCD_player_calendar_c calendar;     /* player calendar data */
    /* 0x23B4 */ u32 soncho_trophy_field0;           /* first 28 tortimer event flags */
    /* 0x23B8 */ mPr_day_day_c nw_visitor;           /* info for how many unique days the player has talked to Sable */
    /* 0x23BE */ mPr_day_day_c radiocard;            /* radio stamp days */
    /* 0x23C4 */ mPr_sunburn_c sunburn;              /* sunburn state */
    /* 0x23CA */ u8 unused_23CA[14];
    /* 0x23D8 */ mActor_name_t birthday_present_npc;
    /* 0x23DA */ u8 golden_items_collected;
    /* 0x23DC */ u32 soncho_trophy_field1;
    /* 0x23E0 */ mPr_carde_data_c ecard_letter_data;
    /* 0x2412 */ u8 unused_2412[46];
};
```

`PersonalID_c` (`include/m_personal_id.h:13-25`):

```c
#define PLAYER_NUM 4
#define FOREIGNER_NUM 1
#define TOTAL_PLAYER_NUM (PLAYER_NUM + FOREIGNER_NUM)
#define PLAYER_NAME_LEN 8

typedef struct personal_id_s {
  /* 0x00 */ u8 player_name[PLAYER_NAME_LEN];
  /* 0x08 */ u8 land_name[LAND_NAME_SIZE];
  /* 0x10 */ u16 player_id;
  /* 0x12 */ u16 land_id;
} PersonalID_c;
```

Key constants and enums (`include/m_private.h:18-123`):

```c
#define mPr_WALLET_MAX 99999
#define mPr_DEPOSIT_MAX 999999999
#define mPr_POCKETS_SLOT_COUNT 15
#define mPr_INVENTORY_MAIL_COUNT 10
#define mPr_DELIVERY_QUEST_NUM mPr_POCKETS_SLOT_COUNT
#define mPr_ERRAND_QUEST_NUM 5
#define mPr_CATALOG_ORDER_NUM 5
enum { mPr_PLAYER_0, mPr_PLAYER_1, mPr_PLAYER_2, mPr_PLAYER_3, mPr_FOREIGNER, mPr_PLAYER_NUM };
enum { mPr_ITEM_COND_NORMAL, mPr_ITEM_COND_PRESENT, mPr_ITEM_COND_QUEST, mPr_ITEM_COND_NUM };
enum { mPr_SEX_MALE, mPr_SEX_FEMALE, mPr_SEX_OTHER };
enum { mPr_DESTINY_NORMAL, mPr_DESTINY_POPULAR, mPr_DESTINY_UNPOPULAR, mPr_DESTINY_BAD_LUCK,
       mPr_DESTINY_MONEY_LUCK, mPr_DESTINY_GOODS_LUCK, mPr_DESTINY_NUM };
#define mPr_GET_ITEM_COND(all_cond, slot_no) (((all_cond) >> (((u32)(slot_no)) << 1)) & mPr_ITEM_COND_NUM)

typedef struct player_destiny_s { lbRTC_time_c received_time; u8 type; } mPr_destiny_c;
typedef struct player_birthday_s { u16 year; u8 month; u8 day; } mPr_birthday_c;
typedef struct player_catalog_order_s { mActor_name_t item; u8 shop_level; } mPr_catalog_order_c;
```

`state_flags` bits (`include/m_private.h:21-32`): `mPr_FLAG_MASK_CAT_SCHEDULED (1<<0)`,
`POSTOFFICE_GIFT0..3 (1<<2..1<<5)` (1M/10M/100M/999,999,999 bank gifts),
`MUSEUM_COMP_HANDBILL_SCHEDULED/RECEIVED (1<<6/1<<7)`, `UPDATE_OUTLOOK_PENDING (1<<9)`,
`BIRTHDAY_ACTIVE (1<<10)`, `TOTAKEKE_INTRODUCTION (1<<11)`.

### 5.2 Accessors

| Item | Expression |
|---|---|
| Current player struct | `Common_Get(now_private)` (`Private_c*`). Set by `mPr_LoadPak_and_SetPrivateInfo2` (`src/game/m_private.c:759-810`). Points to `Save_Get(private_data[player_no])` or `g_foreigner_private` |
| Player slot | `Common_Get(player_no)` (`u8`, 0–3, 4 = foreigner) |
| All four players | `Save_Get(private_data[i])`, `i < PLAYER_NUM`, valid if `.exists` / `!mPr_NullCheckPersonalID(&...player_ID)` |
| Name of player i | `mPr_GetPlayerName(u8 buf[8], int player_no)` (`src/game/m_private.c:60`), returns TRUE if found |
| Gender | `Now_Private->gender` (`mPr_SEX_*`) |
| Birthday | `Now_Private->birthday.month / .day` |
| Fortune today | `Now_Private->destiny.type`. It is reset to NORMAL at a new day by `Game_play_Reset_destiny` (`src/game/m_play.c:68-80`) |
| Sunburn rank | `Now_Private->sunburn.rank` (0–8) |
| Equipped tool | `Now_Private->equipment` (item id) |
| Clothing | `Now_Private->cloth.item` |
| Catalog orders pending | `Now_Private->catalog_orders[i].item != EMPTY_NO` |
| Fish/insect encyclopedia complete | `Now_Private->complete_fish_insect_flags & 1` (fish), `& 4` (insects) |

### 5.3 Money

- Wallet: `Now_Private->inventory.wallet` (`u32`, 0..99,999).
- Bank: `Now_Private->bank_account` (`u32`, 0..999,999,999). Written by `src/game/m_bank_ovl.c:56`.
- Loan: `Now_Private->inventory.loan` (`u32`). New players start with `mPlayer_DEBT0` (17,400) set in
  `src/actor/ac_intro_demo_move.c_inc:183`.
- Debt ladder (`include/m_player.h:14-18`, `include/ac_npc_shop_common.h:19-23`):

| Upgrade | Loan |
|---|---|
| Initial house | 17,400 (`mPlayer_DEBT0`) |
| Medium house | 148,000 (`aNSC_LOAN_MEDIUM`) |
| Large house | 398,000 (`aNSC_LOAN_LARGE`) |
| Basement | 49,800 (`aNSC_LOAN_BASEMENT`) |
| Upper floor | 798,000 (`aNSC_LOAN_UPPER`) |
| Statue (all paid) | 0 |

  The new loan is assigned at `src/actor/npc/ac_npc_shop_common.c:1619-1645` when the renovation finishes.
- House size (`include/m_home_h.h:38-46, 74-90`):

```c
enum { mHm_HOMESIZE_SMALL, mHm_HOMESIZE_MEDIUM, mHm_HOMESIZE_LARGE, mHm_HOMESIZE_UPPER, mHm_HOMESIZE_STATUE, mHm_HOMESIZE_NUM };

typedef struct home_size_info_s {
    struct { u8 day; u8 month; u16 year; } upgrade_order_date;
    u8 size : 3;  u8 next_size : 3;  u8 statue_rank : 2;
    u8 renew : 1; /* upgrade under construction (finished next day) */
    u8 statue_ordered : 1;  u8 basement_ordered : 1;  u8 pad_1 : 1;  u8 pad : 4;
} mHm_rmsz_c;
```

  Expression: `Common_Get(now_home)->size_info` (`now_home` is set in `mHm_SetNowHome`, `src/game/m_home.c:292-300`,
  to `Save_GetPointer(homes[mHS_get_arrange_idx(player_no)])`; NULL for foreigners).
  Basement: `Common_Get(now_home)->flags.has_basement`.

### 5.4 How the game shows Bell amounts

- Inventory screen: `mIV_set_money()` (`src/game/m_inventory_ovl.c:1776-1800`) formats
  `inventory_ovl->disp_money` (copied from `wallet`, line 2093) with
  `mFont_UnintToString(str, 6, value, 5, FALSE, FALSE, TRUE)`. The last argument (separator) inserts `CHAR_COMMA`
  every 3 digits. The game shows just the number next to a coin icon.
- Post office balance: `mFont_UnintToString(str, 0xb, Now_Private->bank_account, 9, 1, 0, 1)`
  (`src/actor/npc/ac_npc_post_girl.c_inc:368`).
- `extern int mFont_UnintToString(u8* str, int figure, u32 num, int figure_start, int left_cut, int fill_zero, int separator);`
  (`include/m_font.h:530`, impl `src/game/m_font.c:77`) returns the length.
- In dialogue the amount is a "free string" number followed by the word "Bells" from the message text. The dialogue
  reader will see the finished text.
- Speech recommendation: "12,345 Bells" (or "12345 Bells"; screen readers say both well). Write "1 Bell" for 1.

```c
static void acc_fmt_bells(char* out, size_t cap, u32 n) {
    char tmp[16]; int len = snprintf(tmp, sizeof tmp, "%u", n), o = 0, i;
    for (i = 0; i < len && o < (int)cap - 8; i++) {
        out[o++] = tmp[i];
        if ((len - i - 1) > 0 && (len - i - 1) % 3 == 0) out[o++] = ',';
    }
    snprintf(out + o, cap - o, n == 1 ? " Bell" : " Bells");
}
```

### 5.5 Money bags in the inventory

Bag item ids (`include/m_name_table.h:2009-2014`): one `mActor_name_t` per pocket, no stack count.

```c
#define ITM_MONEY_START 0x2100
#define ITM_MONEY_1000 ITM_MONEY_START // 0x2100  -> 1,000 Bells
#define ITM_MONEY_10000 (ITM_MONEY_1000 + 1) // 0x2101 -> 10,000 Bells
#define ITM_MONEY_30000 (ITM_MONEY_10000 + 1) // 0x2102 -> 30,000 Bells
#define ITM_MONEY_100 (ITM_MONEY_30000 + 1) // 0x2103 -> 100 Bells
#define ITM_MONEY_END ITM_MONEY_100
```

- Type check: `ITEM_NAME_GET_TYPE(item) == NAME_TYPE_ITEM1 (2) && ITEM_NAME_GET_CAT(item) == ITEM1_CAT_MONEY (1)`,
  i.e. `(item & 0xFF00) == 0x2100`. `mNT_get_itemTableNo(item)` returns `mNT_ITEM_TYPE_BAG` (9).
- Other money-ish items: `ITM_MONEY1000BELL` = `0x250D` (ETC category; quest "1,000 Bells" bag, also table type 9),
  `ITM_QST_MONEY` = `0x2502` (quest money item), money rocks `MONEY_ROCK_A..E` `0x006A..0x006E`
  and `MONEY_FLOWER_SEED 0x006F` (these are field items, not inventory).
- PC enhancement (`PC_ENHANCEMENTS`): `mPr_GetAmountForMoneyItem(item)` (`src/game/m_private.c:1491`) and
  `mPr_GivePossessionBells(amount)` (line 1514). Picking up a bag puts the Bells straight into the wallet when they
  fit (`src/game/m_player_main_pickup.c_inc:55-70`; plays `SE_REGISTER`). This is worth announcing:
  "+1,000 Bells, wallet 12,345".
  **Quirk:** `mPr_GetAmountForMoneyItem` only checks table type 9 plus the low byte. So `ITM_MONEY1000BELL`
  (`0x250D`, low byte `0x0D`) returns `(0x0D-0x0B)*1000 = 2000`, not 1000. Low bytes 4–0x0B and 0x0C–0x6E
  have no ITEM1 money items. Use your own explicit table for speech.
- Item names: `mIN_copy_name_str(u8 dst[mIN_ITEM_NAME_LEN /*16*/], mActor_name_t item)`
  (`src/game/m_item_name.c:476`). `mIN_get_item_article(item)` gives a/an/the/some.
  Pockets with `mPr_ITEM_COND_PRESENT` are **wrapped** — say "present", not the item name (the game hides it).
- Selling: Nook pays `mSP_ItemNo2ItemPrice(item) / SELL_BUY_RATIO (4)` (`include/ac_npc_shop_common.h:18`,
  `src/game/m_shop.c:653`).

---

## 6. Inventory queries

```c
static int acc_free_pockets(void) {
    Private_c* p = Common_Get(now_private); int i, n = 0;
    for (i = 0; i < mPr_POCKETS_SLOT_COUNT; i++) if (p->inventory.pockets[i] == EMPTY_NO) n++;
    return n;
}
/* first free slot: mPr_GetPossessionItemIdx(Now_Private, EMPTY_NO), -1 if full (src/game/m_private.c:314) */
/* letters carried: mMl_count_use_mail_space(Now_Private->mail, mPr_INVENTORY_MAIL_COUNT) */
/* turnips: items ITM_KABU_10 0x2F00, ITM_KABU_50 0x2F01, ITM_KABU_100 0x2F02, ITM_KABU_SPOILED 0x2F03 */
```

`EMPTY_NO` = `0x0000`, `RSV_NO` = `0xFFFF` (`include/m_name_table.h:563, 4105`).
Pocket count `mPr_POCKETS_SLOT_COUNT` = 15. Letters: 10.

---

## 7. Residents (villagers)

### 7.1 Structs (verbatim)

`include/m_npc_personal_id.h:12-31`:

```c
enum {
  mNpc_LOOKS_GIRL,        // 'normal'
  mNpc_LOOKS_KO_GIRL,     // 'peppy'
  mNpc_LOOKS_BOY,         // 'lazy'
  mNpc_LOOKS_SPORT_MAN,   // 'jock'
  mNpc_LOOKS_GRIM_MAN,    // 'cranky'
  mNpc_LOOKS_NANIWA_LADY, // 'snooty'
  mNpc_LOOKS_UNSET,
  mNpc_LOOKS_NUM = mNpc_LOOKS_UNSET
};

typedef struct animal_personal_id_s {
  /* 0x00 */ mActor_name_t npc_id; /* id (0xE000 | index) */
  /* 0x02 */ u16 land_id; /* town id */
  /* 0x04 */ u8 land_name[LAND_NAME_SIZE]; /* town name */
  /* 0x0C */ u8 name_id; /* lower byte of the id */
  /* 0x0D */ u8 looks; /* internal name for personality */
} AnmPersonalID_c;
```

`include/m_npc.h:141-148, 177-186, 200-230`:

```c
typedef struct animal_home_s {
    /* 0x00 */ u8 type_unused;
    /* 0x01 */ u8 block_x;     /* acre x position */
    /* 0x02 */ u8 block_z;     /* acre y position */
    /* 0x03 */ u8 ut_x;        /* unit x position */
    /* 0x04 */ u8 ut_z;        /* unit z position */
} Anmhome_c;

typedef struct animal_memory_s {
    /* 0x000 */ PersonalID_c memory_player_id; /* personal id of the player memory belongs to */
    /* 0x014 */ lbRTC_time_c last_speak_time;  /* time the player last spoke to this villager */
    /* 0x01C */ memuni_u memuni;
    /* 0x028 */ u64 saved_town_tune;
    /* 0x030 */ s8 friendship;                 /* friendship with the player */
    /* 0x031 */ Anmlet_c letter_info;
    /* 0x032 */ Anmplmail_c letter;
} Anmmem_c;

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

typedef struct npc_list_s {           /* Common_Get(npclist[i]) mirrors Save_Get(animals[i]) */
    mActor_name_t name;
    mActor_name_t field_name;
    xyz_t house_position;             /* world pos of the house unit (set in mNpc_SetNpcList, m_npc.c:2811) */
    xyz_t position;                   /* last saved world position of the villager */
    u8 appear_flag;
    mNpc_NpcConversation_c conversation_flags;
    mQst_base_c quest_info;
    mNpc_NpcHouseData_c house_data;
    mActor_name_t reward_furniture;
} mNpc_NpcList_c;
```

Constants: `ANIMAL_NUM_MIN 5`, `ANIMAL_NUM_MAX 15`, `ANIMAL_MEMORY_NUM 7`, `ANIMAL_NAME_LEN 8`,
`ANIMAL_CATCHPHRASE_LEN 10` (`include/m_npc.h:27-39`). `mNpc_GET_IDX(id) = id & 0x0FFF`.

### 7.2 Accessors

| Item | Expression / function |
|---|---|
| Count | `mNpc_GetAnimalNum()` (`src/game/m_npc.c:236`) |
| Slot empty? | `mNpc_CheckFreeAnimalInfo(&Save_Get(animals[i]))` (line 888) or `mNpc_CheckFreeAnimalPersonalID(&a->id)` (line 205) |
| Name | `mNpc_GetNpcWorldNameAnm(u8 dst[8], &a->id)` (line 3850), loaded from ARAM (`RESOURCE_NPC_NAME_STR_TABLE`) |
| Personality | `a->id.looks` (`mNpc_LOOKS_*`) |
| Catchphrase | `a->catchphrase` (`u8[10]`, game charset) |
| House acre | `a->home_info.block_x` (1–5), `block_z` (1–6); `0xFF` = no house |
| House world position | `Common_Get(npclist[i]).house_position` |
| House sign | `mNpc_GetAnimalPlateName` (`src/game/m_npc.c:4013`): the plate is 1 unit west of `home_info.ut_x` |
| At home | `a->is_home` |
| Schedule state | `mNPS_get_schedule_area(&a->id)->current_type` (`src/game/m_npc_schedule.c:93`): `mNPS_SCHED_FIELD 0, IN_HOUSE 1, SLEEP 2, STAND 3, WANDER 4, WALK_WANDER 5, SPECIAL 6` (`include/m_npc_schedule_h.h`) |
| Moving away | `a->removing`, or `Save_Get(remove_animal_idx) == i` |
| Friendship with current player | `int m = mNpc_GetAnimalMemoryIdx(&Now_Private->player_ID, a->memories, ANIMAL_MEMORY_NUM);` (`src/game/m_npc.c:610`) then `a->memories[m].friendship` (`s8`) if `m >= 0` |
| Lookup by npc id | `mNpc_GetAnimalInfoP(npc_id)` (line 945); `mNpc_SearchAnimalPersonalID(&pid)` gives the index (line 956) |
| Special NPC names | `mNpc_GetActorWorldName(u8 dst[8], SP_NPC_SHOP_MASTER)` (line 3897) for `SP_NPC_*` ids `0xD000+` (`include/m_name_table.h:3187+`: ARTIST D000, BROKER D001, DESIGNER D002, POST_GIRL D003, CARPETPEDDLER D006, KABUPEDDLER D007, SHOP_MASTER D008, GYPSY D00C, POLICE D00D, STATION_MASTER D00E, SANTA D00F …) |

### 7.3 Acre naming used by the game itself

`src/game/m_notice.c:261-278` (treasure notice): `static u8 choume_str[BLOCK_X_NUM] = "QABCDEF";`.
Row letter = `choume_str[block_z]`; column digit = `mFI_COL_TO_CHARSTR(block_x)` = `block_x + '0'`.
So `block_z` 1..6 = rows A..F and `block_x` 1..5 = columns 1..5, giving "B-3" style labels. Constants
(`include/m_field_make.h:17-27`): `BLOCK_X_NUM 7`, `BLOCK_Z_NUM 10`, `FG_BLOCK_X_NUM 5`, `FG_BLOCK_Z_NUM 6`,
`UT_X_NUM = UT_Z_NUM = 16` (units per acre).

```c
static void acc_acre_label(char out[4], int bx, int bz) {
    static const char rows[] = "QABCDEF";
    if (bz >= 1 && bz <= 6 && bx >= 1 && bx <= 5) { out[0] = rows[bz]; out[1] = '-'; out[2] = (char)('0' + bx); out[3] = 0; }
    else { out[0] = '?'; out[1] = 0; }
}
```

### 7.4 "Residents" speech

"Town has 8 residents: Bob, lazy, house B-3, sleeping; Rosie, peppy, house D-2 …". Use `mNPS` sleep state and
`is_home`. Optional: friendship tier (friendship ≥ 70 "friends" — an approximation; the game uses various thresholds).

---

## 8. Events, festivals and holidays

### 8.1 Event id layout (`include/m_event.h:131-153`)

- Bits 29–31 = type (`mEv_SPNPC_EVENT 0, mEv_SAVED_EVENT 1, mEv_TYPE2_EVENT 2, mEv_TYPE_RUMOR 3, mEv_TYPE4_EVENT 4, mEv_DAILY_EVENT 5, mEv_SPECL_EVENT 6`).
  These encoded ids (`mEv_SPNPC_SHOP`, `mEv_SAVED_FIRSTJOB_PLR0`, …) are used with `mEv_CheckEvent()` / `mEv_EventON()`
  on `Save_Get(event_save_data).flags` and `Common_Get(event_flags[])`.
- The **schedule** ids are the plain `enum event_table` (`include/m_event.h:250-384`), `0 … mEv_EVENT_NUM-1`.
  `mEv_check_*` functions take these. Full list with values:

```
 0 RUMOR_NEW_YEARS_DAY         1 NEW_YEARS_DAY             2 RUMOR_KAMAKURA            3 KAMAKURA
 4 SONCHO_VACATION_JANUARY     5 SONCHO_VACATION_FEBRUARY  6 RUMOR_GROUNDHOG_DAY       7 GROUNDHOG_DAY
 8 RUMOR_VALENTINES_DAY        9 VALENTINES_DAY           10 RUMOR_SPRING_SPORTS_FAIR 11 SPRING_EQUINOX
12 SPORTS_FAIR_BALL_TOSS      13 SPORTS_FAIR_AEROBICS     14 SPORTS_FAIR_TUG_OF_WAR   15 SPORTS_FAIR_FOOT_RACE
16 SPORTS_FAIR                17 APRILFOOLS_DAY           18 RUMOR_APRILFOOLS_DAY     19 RUMOR_CHERRY_BLOSSOM_FESTIVAL
20 CHERRY_BLOSSOM_FESTIVAL    21 NATURE_DAY               22 SPRING_CLEANING          23 MOTHERS_DAY
24 SUMMER_CAMPER              25 GRADUATION_DAY           26 FATHERS_DAY              27 RUMOR_FISHING_TOURNEY_1
28 TALK_FISHING_TOURNEY_1     29 FISHING_TOURNEY_1        30 TOWN_DAY                 31 RUMOR_FIREWORKS_SHOW
32 FIREWORKS_SHOW             33 RUMOR_MORNING_AEROBICS   34 TALK_MORNING_AEROBICS    35 MORNING_AEROBICS
36 RUMOR_METEOR_SHOWER        37 METEOR_SHOWER            38 FOUNDERS_DAY             39 LABOR_DAY
40 RUMOR_FALL_SPORTS_FAIR     41 AUTUMN_EQUINOX           42 RUMOR_HARVEST_MOON_DAY   43 HARVEST_MOON_FESTIVAL
44 EXPLORERS_DAY              45 RUMOR_MUSHROOM_SEASON    46 TALK_MUSHROOM_SEASON     47 MUSHROOM_SEASON
48 RUMOR_HALLOWEEN            49 HALLOWEEN                50 MAYORS_DAY               51 OFFICERS_DAY
52 RUMOR_FISHING_TOURNEY_2    53 TALK_FISHING_TOURNEY_2   54 FISHING_TOURNEY_2        55 RUMOR_HARVEST_FESTIVAL
56 HARVEST_FESTIVAL           57 SALE_DAY                 58 SNOW_DAY                 59 TOY_DAY_SONCHO
60 RUMOR_TOY_DAY              61 TOY_DAY_JINGLE           62 SNOWMAN_SEASON           63 RUMOR_NEW_YEARS_EVE_COUNTDOWN
64 NEW_YEARS_EVE_COUNTDOWN    65 CHERRY_BLOSSOM_PETALS    66 TALK_TOY_DAY             67 PLAYER_BIRTHDAY
68 DOZAEMON (Gulliver)        69 KABU_PEDDLER (Joan)      70 LOTTERY                  71 KK_SLIDER
72 HANDBILL_BROKER            73 HANDBILL_SHOP_SALE       74 ARTIST (Wendell)         75 BROKER_SALE (Crazy Redd)
76 DESIGNER (Gracie)          77 GYPSY (Katrina)          78 SHOP_SALE (bargain)      79 CARPET_PEDDLER (Saharah)
80..106 SONCHO_<holiday> (Tortimer's presence at each holiday; NEW_YEARS_DAY=80 … TOY_DAY=106)
107 TALK_NEW_YEARS_COUNTDOWN 108 HARVEST_FESTIVAL_FRANKLIN 109 WEATHER_CLEAR          110 WEATHER_SNOW
111 WEATHER_SPORTS_FAIR      112 BRIDGE_MAKE              113 SONCHO_BRIDGE_MAKE      114 GHOST (Wisp)
115 MASK_NPC (Blanca/visitor) 116 EVENT_74 (unused)       117 KOINOBORI               118 EVENT_76 (unused)
119 mEv_EVENT_NUM
```

(The index values were checked against the enum by a script that counted its entries. Keep a
`_Static_assert(mEv_EVENT_KOINOBORI == 117 && mEv_EVENT_NUM == 119, "")` in the code as a guard.)

### 8.2 Status bits (`include/m_event.h:415-422`)

```c
#define mEv_STATUS_ACTIVE (1 << 0)    /* event is active */
#define mEv_STATUS_STOP (1 << 1)      /* event is stopped */
#define mEv_STATUS_SHOW (1 << 2)      /* event is shown (actors present in player's area) */
#define mEv_STATUS_PLAYSOUND (1 << 3)
#define mEv_STATUS_RUN (1 << 4)       /* event should run (event manager started it) */
#define mEv_STATUS_ERROR (1 << 5)
#define mEv_STATUS_TALK (1 << 6)
#define mEv_STATUS_EXIST (1 << 7)     /* event is scheduled */
```

### 8.3 Today's events: storage and queries

- Storage is file-static: `static mEv_event_today_c event_today[mEv_TODAY_EVENT_NUM /*16*/];` and
  `static u8 index_today[mEv_EVENT_NUM];` (`src/game/m_event.c:340-361`):

```c
typedef struct event_today_s {
    int type;
    u32 active_hours; /* bitfield (24 bits) */
    mEv_MonthDay_u begin_date;
    mEv_MonthDay_u end_date;
    s16 status;
    u16 pad;
} mEv_event_today_c;
```

- They are rebuilt at day change in `mEv_run()` (`src/game/m_event.c:2021-2077`). That calls `update_schedule_today`
  and then `update_active`. `update_active` runs again every hour change and acre transition
  (`src/game/m_event.c:1551-1637`).
- Public queries (all safe when the index is 0xFF — they return FALSE):

```c
extern int mEv_check_schedule(int event);   /* m_event.c:2133 – scheduled AND current hour inside active_hours */
extern int mEv_check_run_today(int event);  /* m_event.c:2157 – any active hour today, not stopped */
extern int mEv_check_status(int event, s16 status); /* m_event.c:2232 – status bit set (and not ERROR) */
extern int mEv_get_end_time(int event_type);/* m_event.c:635 – last active hour today, or -1 */
extern int mEv_get_event_place(int event, int* bx, int* bz); /* m_event.c:1154 – acre while RUN */
#define mEv_IsEventActive(event) mEv_check_status(event, mEv_STATUS_ACTIVE)
```

  Note: before the first `mEv_init`, `index_today[]` is zero-filled BSS (not 0xFF). Only query behind
  `acc_game_ready()`.

### 8.4 Event schedule (dates and hours) — `src/game/m_event_schedule.c_inc`

| Event | Date | Hours |
|---|---|---|
| New Year's Day | Jan 1 | 6–10 |
| Igloo (KAMAKURA) | Jan 2 – Feb 23 (on snow days) | 10–21 |
| Tortimer vacation | Jan 15–24, Feb 12–21 | 10–17 |
| Groundhog Day | Feb 2 | 7–8 (Tortimer 9–16) |
| Valentine's Day | Feb 14 | all day |
| Spring Sports Fair | Mar 19–21 (day decided by equinox) | 9–16 (aerobics 9–10, foot race 11–12, ball toss 13–14, tug of war 15–16) |
| April Fools' | Apr 1 | all day (Tortimer 10–17) |
| Cherry blossoms falling | Apr 3–8 | all day |
| Cherry Blossom Festival | Apr 5–7 | 10–21 |
| Nature Day | Apr 22 | 10–17 |
| Spring Cleaning | May 1 | all day |
| Koinobori | May 1–5 | all day |
| Mother's Day | 2nd Sunday of May | all day |
| Summer camper | June weekends (Sat 9 → Sun 14) | |
| Graduation Day | 2nd Friday of June | 10–17 |
| Father's Day | 3rd Sunday of June | all day |
| Fishing Tourney 1 | every Sunday in June | 6–17 |
| Fireworks | Jul 4 | 19–20 |
| Town Day | July, day = `Save_Get(town_day)` | 10–17 |
| Morning Aerobics | Jul 25 – Aug 31 | 6 AM |
| Meteor Shower | Aug 12 | 18–20 |
| Founder's Day | Aug 21 | 10–17 |
| Labor Day | 1st Monday of Sep | 10–17 |
| Fall Sports Fair | Sep 21–23 | 9–16 |
| Harvest Moon | lunar Aug 15 (`mEv_SCHEDULE_HARVEST_MOON_DATE`) | 18–20 |
| Explorer's Day | 2nd Monday of Oct | 10–17 |
| Mushroom season | Oct 15–25 | all day |
| Halloween | Oct 31 18:00 → Nov 1 | |
| Mayor's Day | day after 1st Monday of Nov | 10–17 |
| Officer's Day | Nov 11 | 10–17 |
| Fishing Tourney 2 | every Sunday in Nov | 6–17 |
| Harvest Festival | 4th Thursday of Nov | 15–20 |
| Sale Day | day after Harvest Festival | all day |
| Snow Day | Dec 1 | 10–17 |
| Toy Day (Tortimer) | Dec 23 | 10–17 |
| Toy Day (Jingle) | Dec 24 20:00 → Dec 25 | |
| Snowman season | Dec 25 – Feb 17 | |
| New Year's Eve countdown | Dec 31 23:00 → Jan 1 | |
| Joan (turnips) | every Sunday | 6–11 |
| K.K. Slider | every Saturday | 20–23 |
| Gulliver | one weekday Mon–Fri (`init_weekly_event`, `src/game/m_event.c:1177`) | 6–22 |
| Lottery (fukubiki) | last day of each month | all day (shop opens 10) |
| Player birthday | `mEv_SAVE_DATE_BIRTHDAY` | all day |
| Wisp (ghost) | 0:00–3:59 nightly, when `Save_Get(event_save_common).ghost_event_type == mEv_EVENT_GHOST` | |
| Visiting NPC (special event) | Save date range (see §8.6) | varies |

`RUMOR_*` and `TALK_*` events are only "villagers will talk about it" windows. Leave them out of announcements;
they make good "coming soon" hints.

### 8.5 Game-localised event names (Tortimer event names)

`include/m_soncho.h:31-69` — `mSC_EVENT_*` (0 … 28):

```c
enum {
  mSC_EVENT_NEW_YEARS_DAY, mSC_EVENT_FOUNDERS_DAY, mSC_EVENT_GRADUATION_DAY, mSC_EVENT_APRILFOOLS_DAY,
  mSC_EVENT_TOWN_DAY, mSC_EVENT_MOTHERS_DAY, mSC_EVENT_SALE_DAY, mSC_EVENT_CHERRY_BLOSSOM_FESTIVAL,
  mSC_EVENT_SPRING_SPORTS_FAIR, mSC_EVENT_NATURE_DAY, mSC_EVENT_SPRING_CLEANING, mSC_EVENT_FATHERS_DAY,
  mSC_EVENT_FISHING_TOURNEY_1, mSC_EVENT_GROUNDHOG_DAY, mSC_EVENT_EXPLORERS_DAY, mSC_EVENT_FIREWORKS_SHOW,
  mSC_EVENT_METEOR_SHOWER, mSC_EVENT_HARVEST_MOON_FESTIVAL, mSC_EVENT_MAYORS_DAY, mSC_EVENT_OFFICERS_DAY,
  mSC_EVENT_FALL_SPORTS_FAIR, mSC_EVENT_HALLOWEEN, mSC_EVENT_FISHING_TOURNEY_2, mSC_EVENT_SNOW_DAY,
  mSC_EVENT_LABOR_DAY, mSC_EVENT_TOY_DAY, mSC_EVENT_NEW_YEARS_EVE_COUNTDOWN, mSC_EVENT_HARVEST_FESTIVAL,
  mSC_EVENT_PLAYER_BIRTHDAY,
  mSC_EVENT_NUM = mSC_EVENT_PLAYER_BIRTHDAY,
  mSC_SPECIAL_EVENT_ARBEIT = 32,
  mSC_SPECIAL_EVENT_JAN_VACATION = 101, mSC_SPECIAL_EVENT_FEB_VACATION = 102, mSC_SPECIAL_EVENT_MORNING_AEROBICS = 103
};
```

- `u8 mSC_get_soncho_event(void)` (`src/game/m_soncho.c:46`): the `mSC_EVENT_*` whose `mEv_EVENT_SONCHO_*`
  is currently **RUN**, else 101/102/103 or 0xFF.
- `void mSC_get_event_name_str(u8* buf, int buf_len, int soncho_event)` (`src/game/m_soncho.c:296`): loads the name
  from ROM string `mString_SONCHO_EVENT_NAME_START + chg_string_idx[e & 0x7F]` (works for 0..28).
- The `m_soncho.c:15-44` table maps `mSC_EVENT_*` → `mEv_EVENT_SONCHO_*`. Use it in reverse to name any scheduled
  holiday via `mEv_check_run_today(mEv_EVENT_SONCHO_x)`.
- The calendar overlay uses the same name function (`src/game/m_calendar_ovl.c:119-133`).
- The fade-in event title ("The Fishing Tourney has begun!") is a normal message window
  (`src/game/m_demo.c:624-665`, msg `0x1743 + title_no` start / `0x1799 + title_no` end), so the dialogue reader
  speaks it automatically. `Common_Get(event_title_flags)` is 1 while the start title is pending.

English fallback table for non-Tortimer events (C):

```c
static const char* acc_event_name(int e) {
    switch (e) {
    case mEv_EVENT_NEW_YEARS_DAY: return "New Year's Day";
    case mEv_EVENT_KAMAKURA: return "Igloo season";
    case mEv_EVENT_SONCHO_VACATION_JANUARY: case mEv_EVENT_SONCHO_VACATION_FEBRUARY: return "Tortimer is on vacation";
    case mEv_EVENT_GROUNDHOG_DAY: return "Groundhog Day";
    case mEv_EVENT_VALENTINES_DAY: return "Valentine's Day";
    case mEv_EVENT_SPRING_EQUINOX: return "Spring Sports Fair";
    case mEv_EVENT_AUTUMN_EQUINOX: return "Fall Sports Fair";
    case mEv_EVENT_SPORTS_FAIR_BALL_TOSS: return "Sports Fair ball toss";
    case mEv_EVENT_SPORTS_FAIR_AEROBICS: return "Sports Fair aerobics";
    case mEv_EVENT_SPORTS_FAIR_TUG_OF_WAR: return "Sports Fair tug of war";
    case mEv_EVENT_SPORTS_FAIR_FOOT_RACE: return "Sports Fair foot race";
    case mEv_EVENT_APRILFOOLS_DAY: return "April Fools' Day";
    case mEv_EVENT_CHERRY_BLOSSOM_FESTIVAL: return "Cherry Blossom Festival";
    case mEv_EVENT_CHERRY_BLOSSOM_PETALS: return "Cherry blossoms are falling";
    case mEv_EVENT_NATURE_DAY: return "Nature Day";
    case mEv_EVENT_SPRING_CLEANING: return "Spring Cleaning";
    case mEv_EVENT_KOINOBORI: return "Children's Day carp streamers";
    case mEv_EVENT_MOTHERS_DAY: return "Mother's Day";
    case mEv_EVENT_SUMMER_CAMPER: return "A camper is visiting";
    case mEv_EVENT_GRADUATION_DAY: return "Graduation Day";
    case mEv_EVENT_FATHERS_DAY: return "Father's Day";
    case mEv_EVENT_FISHING_TOURNEY_1: case mEv_EVENT_FISHING_TOURNEY_2: return "Fishing Tourney";
    case mEv_EVENT_TOWN_DAY: return "Town Day";
    case mEv_EVENT_FIREWORKS_SHOW: return "Fireworks Show";
    case mEv_EVENT_MORNING_AEROBICS: return "Morning Aerobics";
    case mEv_EVENT_METEOR_SHOWER: return "Meteor Shower";
    case mEv_EVENT_FOUNDERS_DAY: return "Founder's Day";
    case mEv_EVENT_LABOR_DAY: return "Labor Day";
    case mEv_EVENT_HARVEST_MOON_FESTIVAL: return "Harvest Moon Festival";
    case mEv_EVENT_EXPLORERS_DAY: return "Explorer's Day";
    case mEv_EVENT_MUSHROOM_SEASON: return "Mushroom season";
    case mEv_EVENT_HALLOWEEN: return "Halloween";
    case mEv_EVENT_MAYORS_DAY: return "Mayor's Day";
    case mEv_EVENT_OFFICERS_DAY: return "Officer's Day";
    case mEv_EVENT_HARVEST_FESTIVAL: return "Harvest Festival";
    case mEv_EVENT_SALE_DAY: return "Sale Day";
    case mEv_EVENT_SNOW_DAY: return "Snow Day";
    case mEv_EVENT_TOY_DAY_SONCHO: return "Toy Day";
    case mEv_EVENT_TOY_DAY_JINGLE: return "Jingle is visiting";
    case mEv_EVENT_SNOWMAN_SEASON: return "Snowman season";
    case mEv_EVENT_NEW_YEARS_EVE_COUNTDOWN: return "New Year's Eve countdown";
    case mEv_EVENT_PLAYER_BIRTHDAY: return "Your birthday";
    case mEv_EVENT_DOZAEMON: return "Gulliver has washed up on the beach";
    case mEv_EVENT_KABU_PEDDLER: return "Joan is selling turnips";
    case mEv_EVENT_LOTTERY: return "Nook's lottery";
    case mEv_EVENT_KK_SLIDER: return "K.K. Slider is performing";
    case mEv_EVENT_ARTIST: return "Wendell is visiting";
    case mEv_EVENT_BROKER_SALE: return "Crazy Redd's tent";
    case mEv_EVENT_DESIGNER: return "Gracie's fashion check";
    case mEv_EVENT_GYPSY: return "Katrina's fortune tent";
    case mEv_EVENT_SHOP_SALE: return "Nook's bargain sale";
    case mEv_EVENT_CARPET_PEDDLER: return "Saharah is visiting";
    case mEv_EVENT_GHOST: return "Wisp may appear tonight";
    case mEv_EVENT_MASK_NPC: return "A visitor is in town";
    default: return NULL; /* rumor / talk / soncho duplicates / weather / internal */
    }
}
```

For game-accurate visiting NPC names, use `mNpc_GetActorWorldName(buf, SP_NPC_ARTIST/BROKER/DESIGNER/GYPSY/CARPETPEDDLER/KABUPEDDLER)`.

### 8.6 Special (visiting NPC) and weekly events — save data

`include/m_event.h:522-532, 613-641` (verbatim excerpts):

```c
typedef struct special_event_s {
    lbRTC_time_c scheduled;
    u32 kind;              /* index into {SHOP_SALE, DESIGNER, BROKER_SALE, ARTIST, CARPET_PEDDLER, GYPSY}, 0xFFFFFFFF none */
    mEv_special_u event;
} mEv_special_c;

typedef struct save_event_data_s {
    mEv_special_c special;
    mEv_weekly_u weekly;
    u32 flags;
} mEv_event_save_c;

typedef struct event_save_event_info_s { u8 type; u8 flags; } mEv_event_save_info_c;

typedef struct event_common_save_data {
    mEv_event_save_info_c special_event;   /* .type = mEv_EVENT_* of this week's visitor */
    mEv_event_save_info_c weekly_event;    /* .type = KABU_PEDDLER / KK_SLIDER / DOZAEMON */
    u16 dates[mEv_SAVE_DATE_NUM];          /* (month<<8)|day; TODAY, LAST_PLAY_DATE, BIRTHDAY, SPECIAL0..2, WEEKLY, SPECIAL3 */
    int area_use_bitfield;
    mEv_area_c area[mEv_AREA_NUM];
    int last_date;
    int delete_event_id;
    u32 valentines_day_date;
    u32 white_day_date;
    u16 ghost_day;
    u16 bridge_day;
    union { struct { u8 used_all_locations : 1; u8 locations_used : 7; }; u8 raw; } bridge_flags;
    u8 ghost_event_type;
    u8 soncho_event_type;
    u8 dozaemon_completed;
} mEv_save_common_data_c;
```

- `Save_Get(event_save_data)` (Save_t 0x020498), `Save_Get(event_save_common)` (0x020554).
- `mEv_get_special_event_type()` (`src/game/m_event.c:1144`): visitor `mEv_EVENT_*` if today is in its window, else 0.
  `mEv_get_special_event_day()` (line 1134) gives the date as `(month<<8)|day` on PC
  (`mEv_MonthDay_u` is swapped for LE, `include/m_event.h:69-81`).
- `mEv_get_special_event_state()` (line 2757): `mEv_SPECIAL_STATE_UNSCHEDULED 0, SCHEDULED_LATER 1, SCHEDULED_TODAY 2, ACTIVE 3`.
- `mEv_get_bargain_day()` (line 1113): the shop sale day.
- `Save_Get(event_save_data).special.event.gypsy.block_x/block_z` gives Katrina's acre;
  `.broker.end_time` gives Redd's end time.
- `Save_Get(event_save_common).weekly_event.flags` = `mEv_EVENT_DOZAEMON` when Gulliver spawns today.
- Other checks: `mEv_CheckFirstJob()` (player is doing chores for Nook), `mEv_CheckArbeit()`, `mEv_CheckFirstIntro()`.

### 8.7 Recommended "today's events" algorithm

```c
static int acc_list_events_today(char* out, size_t cap) {
    int e, n = 0; size_t o = 0; out[0] = 0;
    for (e = 0; e < mEv_EVENT_NUM; e++) {
        const char* nm;
        if (!mEv_check_run_today(e)) continue;
        if ((nm = acc_event_name(e)) == NULL) continue;
        if (mEv_check_status(e, mEv_STATUS_ACTIVE))
            o += snprintf(out + o, cap - o, "%s%s, now", n ? "; " : "", nm);
        else {
            int end = mEv_get_end_time(e);
            if (end >= 0 && end < Common_Get(time.rtc_time.hour))
                o += snprintf(out + o, cap - o, "%s%s, ended", n ? "; " : "", nm);
            else
                o += snprintf(out + o, cap - o, "%s%s, later today", n ? "; " : "", nm);
        }
        n++;
        if (o >= cap) break;
    }
    return n;
}
```

Add the event location with `mEv_get_event_place(e, &bx, &bz)` (only while RUN). For example, "Fishing Tourney
at C-4" gives a place to auto-walk to.

---

## 9. Mail

### 9.1 Structs (`include/m_mail.h:34-104`, verbatim excerpts)

```c
enum {
    mMl_FONT_RECV,                     /* Received letter (with or without a present attached), unread */
    mMl_FONT_SEND,                     /* Player-written letter */
    mMl_FONT_RECV_READ,                /* Recieved letter, with/without present, and then read it */
    mMl_FONT_RECV_PLAYER_PRESENT,      /* Recieved letter where present was attached, unread */
    mMl_FONT_RECV_PLAYER_PRESENT_READ, /* Recieved letter where present was attached, read */
    mMl_FONT_NUM
};
enum { mMl_TYPE_MAIL, mMl_TYPE_XMAS, mMl_TYPE_SHOP_SALE_LEAFLET, mMl_TYPE_BROKER_SALE_LEAFLET, mMl_TYPE_MOTHER,
       mMl_TYPE_OMIKUJI, mMl_TYPE_HRA, mMl_TYPE_SHOP, mMl_TYPE_SNOWMAN, mMl_TYPE_FISHING_CONTENST,
       mMl_TYPE_POSTOFFICE, mMl_TYPE_SPNPC_PASSWORD, mMl_TYPE_NUM };

typedef struct mail_nm_s { PersonalID_c personalID; u8 type; /* mMl_NAME_TYPE_PLAYER/NPC/MUSEUM */ } Mail_nm_c;
typedef struct mail_header_s { Mail_nm_c recipient; Mail_nm_c sender; } Mail_hdr_c;
typedef struct mail_content_s {
    u8 font;              /* 0xFF = slot unused (mMl_check_not_used_mail) */
    u8 header_back_start;
    u8 mail_type;
    u8 paper_type;
    u8 header[MAIL_HEADER_LEN];   /* 24 */
    u8 body[MAIL_BODY_LEN];       /* 192 */
    u8 footer[MAIL_FOOTER_LEN];   /* 32 */
} Mail_ct_c;
typedef struct mail_s { Mail_hdr_c header; mActor_name_t present; Mail_ct_c content; } Mail_c;
```

### 9.2 Mailbox queries

- Mailbox: `Common_Get(now_home)->mailbox[HOME_MAILBOX_SIZE /*10*/]` (`include/m_home_h.h:172`).
  The same array is `Save_Get(homes[mHS_get_arrange_idx(player_no)]).mailbox`.
- Used slot: `!mMl_check_not_used_mail(&m)` (`src/game/m_mail.c:80`; unused when `content.font == 0xFF`).
- Count: `mMl_count_use_mail_space(mail, num)` (`src/game/m_mail.c:126`).
- Unread: `font == mMl_FONT_RECV || font == mMl_FONT_RECV_PLAYER_PRESENT`.
- Has a present: `m.present != EMPTY_NO`.
- Sender name: `header.sender.type == mMl_NAME_TYPE_NPC`, then
  `mMl_get_npcinfo_from_mail_name(&anm_pid, &m.header.sender)` + `mNpc_GetNpcWorldNameAnm`;
  for `mMl_NAME_TYPE_PLAYER` use `header.sender.personalID.player_name`.
- Post office queue (not yet delivered): `Save_Get(post_office)` (`PostOffice_c`, `include/m_post_office.h:164-183`).
  `mPO_count_mail(house_no)` (`src/game/m_post_office.c:32`) returns mailbox used + queued for that house.
  Delivery time is `Save_Get(post_office).delivery_time`.
- "You've got mail" automation (Stardew Access has this): poll the unread count every ~60 frames and announce
  when it rises. Mail is delivered by `mPO_business_proc` while playing, and when entering the town.

---

## 10. Quests, errands, favours

Structs are verbatim from `include/m_quest.h`:

```c
enum { mQst_QUEST_TYPE_DELIVERY, mQst_QUEST_TYPE_ERRAND, mQst_QUEST_TYPE_CONTEST, mQst_QUEST_TYPE_NONE };

typedef struct quest_base_s {
    /* 0x00 */ u32 quest_type : 2;         /* type, 0 = delivery, 1 = errand, 2 = contest, 3 = none */
    /* 0x00 */ u32 quest_kind : 6;         /* kind, differs by type */
    /* 0x01 */ u32 time_limit_enabled : 1; /* when set, the time limit will be utilized */
    /* 0x01 */ u32 progress : 4;           /* progress towards quest goal */
    /* 0x01 */ u32 give_reward : 1;        /* player cannot take the item, and will skip quest completion checks */
    /* 0x01 */ u32 unused : 2;
    /* 0x02 */ lbRTC_time_c time_limit;
} mQst_base_c;

enum { mQst_CONTEST_KIND_FRUIT, mQst_CONTEST_KIND_SOCCER, mQst_CONTEST_KIND_SNOWMAN, mQst_CONTEST_KIND_FLOWER,
       mQst_CONTEST_KIND_FISH, mQst_CONTEST_KIND_INSECT, mQst_CONTEST_KIND_LETTER, mQst_CONTEST_KIND_NUM };

typedef struct quest_contest_s {
    /* 0x00 */ mQst_base_c base;
    /* 0x0C */ mActor_name_t requested_item; /* item (if any) requested by the villager */
    /* 0x0E */ PersonalID_c player_id;       /* personal id of the player */
    /* 0x22 */ s8 type;
    /* 0x24 */ mQst_contest_info_u info;     /* flower_data.flowers_requested / letter_data.{score,present} */
} mQst_contest_c;

enum { mQst_DELIVERY_KIND_NORMAL, mQst_DELIVERY_KIND_FOREIGN, mQst_DELIVERY_KIND_REMOVE, mQst_DELIVERY_KIND_LOST };

typedef struct quest_delivery_s {
    /* 0x00 */ mQst_base_c base;
    /* 0x0C */ AnmPersonalID_c recipient; /* villager who will receive it */
    /* 0x1A */ AnmPersonalID_c sender;    /* villager who sent it */
} mQst_delivery_c;

enum { mQst_ERRAND_REQUEST, mQst_ERRAND_REQUEST_CONTINUE, mQst_ERRAND_REQUEST_FINAL,
       mQst_ERRAND_FIRSTJOB_CHANGE_CLOTH, mQst_ERRAND_FIRSTJOB_PLANT_FLOWER, mQst_ERRAND_FIRSTJOB_DELIVER_FTR,
       mQst_ERRAND_FIRSTJOB_SEND_LETTER, mQst_ERRAND_FIRSTJOB_DELIVER_CARPET, mQst_ERRAND_FIRSTJOB_DELIVER_AXE,
       mQst_ERRAND_FIRSTJOB_POST_NOTICE, mQst_ERRAND_FIRSTJOB_SEND_LETTER2, mQst_ERRAND_FIRSTJOB_DELIVER_AXE2,
       mQst_ERRAND_FIRSTJOB_INTRODUCTIONS, mQst_ERRAND_FIRSTJOB_OPEN, mQst_ERRAND_FIRSTJOB_START, mQst_ERRAND_NUM };
enum { mQst_ERRAND_TYPE_NONE, mQst_ERRAND_TYPE_CHAIN, mQst_ERRAND_TYPE_FIRST_JOB };

typedef struct quest_errand_s {
    /* 0x00 */ mQst_base_c base;
    /* 0x0C */ AnmPersonalID_c recipient;
    /* 0x1A */ AnmPersonalID_c sender;
    /* 0x28 */ mActor_name_t item;        /* errand item */
    /* 0x2A */ s8 pockets_idx : 5;        /* index in player pockets where the errand item is */
    /* 0x2A */ s8 errand_type : 3;        /* errand type */
    /* 0x2C */ mQst_errand_info_u info;
} mQst_errand_c;
```

How quests map to the player:
- **Deliveries:** `Now_Private->deliveries[i]` has the **same index as pocket `i`**
  (`src/game/m_quest.c:203-211`, `mQst_GetDeliveryIdxbyItemIdx`). Active if
  `!mQst_CheckFreeQuest(&d->base)` (`src/game/m_quest.c:138`). The item is `pockets[i]` with cond `mPr_ITEM_COND_QUEST`.
- **Errands:** `Now_Private->errands[0..4]`. The item is at `pockets[e->pockets_idx]` and must equal `e->item`.
- **Contests:** one per villager, `Save_Get(animals[k]).contest_quest` with `base.quest_type == mQst_QUEST_TYPE_CONTEST`.
  The player is involved when `mPr_CheckCmpPersonalID(&c->player_id, &Now_Private->player_ID)` (TRUE = equal,
  `src/game/m_private.c:107`). The quest manager registers all three groups (`src/actor/ac_quest_manager.c:832-864`).
- Names: `mQst_GetToFromName(u8 to[8], u8 from[8], int pocket_idx)` (`src/game/m_quest.c:426`) handles deliveries and
  errands. During chores the sender is Tom Nook.
- Expired: `mQst_CheckLimitOver(&base)` (`src/game/m_quest.c:147`), per pocket `mQst_CheckLimitbyPossessionIdx(i)` (line 259).
- Chores: `mEv_CheckFirstJob()`. `mQst_GetFirstJobData()` (`src/game/m_quest.c:680`) returns the first-job errand;
  `quest_kind` tells the step (CHANGE_CLOTH → PLANT_FLOWER → DELIVER_FTR → SEND_LETTER → …).
  `mQst_CheckFirstJobFin(e)` is TRUE when `progress == 0` (step done, go back to Nook).

Speech example: "Deliver the furniture to Bob (from Tom Nook). Write a letter to Rosie. Bring Kitty an
orange (contest)." Item names come from `mIN_copy_name_str`. Use these chore hints:

| `quest_kind` | Hint |
|---|---|
| FIRSTJOB_CHANGE_CLOTH | "Change into your work uniform" |
| FIRSTJOB_PLANT_FLOWER | "Plant the flower seeds in front of the shop" |
| FIRSTJOB_DELIVER_FTR | "Deliver the furniture to <recipient>" |
| FIRSTJOB_SEND_LETTER / SEND_LETTER2 | "Write a letter to <recipient>" |
| FIRSTJOB_DELIVER_CARPET / AXE / AXE2 | "Deliver the item to <recipient>" |
| FIRSTJOB_POST_NOTICE | "Post a message on the bulletin board" |
| FIRSTJOB_INTRODUCTIONS | "Introduce yourself to every villager" |
| FIRSTJOB_OPEN | "Ask a villager if they need help" |

---

## 11. Stalk Market (turnips)

`include/m_kabu_manager.h` (verbatim):

```c
enum { Kabu_TRADE_MARKET_TYPE_A /* spike */, Kabu_TRADE_MARKET_TYPE_B /* random */, Kabu_TRADE_MARKET_TYPE_C /* falling */, Kabu_TRADE_MARKET_TYPE_NUM };
#define Kabu_PRICE_MIN 10
#define Kabu_PRICE_MAX 2000
typedef struct kabu_price_s {
  /* 0x00 */ u16 daily_price[lbRTC_WEEKDAYS_MAX];   /* [0]=Sunday (Joan's buy price), [1..6]=Nook buys Mon..Sat */
  /* 0x0E */ u16 trade_market;
  /* 0x10 */ lbRTC_time_c update_time;               /* Sunday 00:00 of the current week */
} Kabu_price_c;
extern u16 Kabu_get_price();   /* src/game/m_kabu_manager.c:203 */
```

- Price today: `Kabu_get_price()`. Sunday price comes from Joan (70–129 Bells, `src/game/m_kabu_manager.c:171-174`).
- The full week is visible: `Save_Get(kabu_price_schedule.daily_price[d])`. **Do not reveal future prices by default**
  — it is a spoiler. Offer it only behind a "cheat/info" config.
- Turnip items in pockets: `ITM_KABU_10 0x2F00` (bag of 10), `ITM_KABU_50 0x2F01`, `ITM_KABU_100 0x2F02`,
  `ITM_KABU_SPOILED 0x2F03` (`include/m_name_table.h:2776-2781`). Turnips spoil when a new week starts (Sunday).

---

## 12. Museum

`include/m_museum_display.h:120-192`:

```c
#define mMmd_FOSSIL_NUM 25
#define mMmd_ART_NUM 15
#define mMmd_INSECT_NUM 40
#define mMmd_FISH_NUM 40
enum { mMmd_DISPLAY_CANNOT_DONATE, mMmd_DISPLAY_CAN_DONATE, mMmd_DISPLAY_ALREADY_DONATED };
enum { mMmd_DONATOR_NONE, mMmd_DONATOR_PLAYER1, ..., mMmd_DONATOR_PLAYER4, mMmd_DONATOR_DELETED_PLAYER };
typedef struct museum_display_info_s {
    u8 fossil_bit[13]; u8 art_bit[8]; u8 fish_bit[21]; u8 insect_bit[21];   /* 4 bits per item = donator */
} mMmd_info_c;
```

- Storage: `Save_Get(museum_display)` (Save_t 0x0213A8).
- Counts: `mMmd_CountDisplayedFossil()`, `mMmd_CountDisplayedArt()`, `mMmd_CountDisplayedInsect()`,
  `mMmd_CountDisplayedFish()` (`src/game/m_museum_display.c:382-440`). Total = 120.
- Per item: `mMmd_GetDisplayInfo(item)` (line 92) → CAN_DONATE / ALREADY_DONATED / CANNOT_DONATE.
  Use this in inventory narration ("Sea bass, not yet in museum").
- Per index: `mMmd_FishInfo(i)` etc. give the donator id (who donated it).
- The player's unchecked fossils: `Now_Private->museum_record.stored_fossil_num`.

Speech: "Museum: 12 of 25 fossils, 3 of 15 paintings, 20 of 40 insects, 18 of 40 fish. 53 of 120 total."

---

## 13. Nook's shop

`include/m_shop.h:154-213` (verbatim excerpts):

```c
enum { mSP_SHOP_TYPE_ZAKKA /* Nook's Cranny */, mSP_SHOP_TYPE_COMBINI /* Nook 'n' Go */, mSP_SHOP_TYPE_SUPER /* Nookway */,
       mSP_SHOP_TYPE_DSUPER /* Nookington's */, mSP_SHOP_TYPE_NUM };
enum { mSP_SHOP_STATUS_PRE, mSP_SHOP_STATUS_END, mSP_SHOP_STATUS_OPEN, mSP_SHOP_STATUS_RENEW,
       mSP_SHOP_STATUS_PREEVENT, mSP_SHOP_STATUS_ENDEVENT, mSP_SHOP_STATUS_OPENEVENT, mSP_SHOP_STATUS_NUM };
#define mSP_COMBINI_SUM 25000
#define mSP_SUPER_SUM   90000
#define mSP_DSUPER_SUM 240000

typedef struct shop_s {
  /* 0x000 */ mSP_goods_priority_list_c priority_lists[mSP_KIND_MAX];
  /* 0x006 */ PersonalID_c unused_ids[mSP_PERSONAL_ID_COUNT];
  /* 0x0CE */ mActor_name_t items[mSP_GOODS_COUNT /*39*/]; /* standard shop items */
  /* 0x11C */ mActor_name_t rare_item;
  /* 0x11E */ mActor_name_t lottery_items[mSP_LOTTERY_ITEM_COUNT];
  /* 0x124 */ s8 flowers_candy_grab_bag_count;
  /* 0x126 */ struct {
    u16 shop_level:2; u16 upgrading_today:1; u16 send_upgrade_notice:1; u16 not_loaded_before:1;
    u16 paint_color:4; u16 unused:7;
  } shop_info;
  /* 0x128 */ u32 sales_sum;
  /* 0x12C */ lbRTC_time_c exchange_time;
  /* 0x134 */ lbRTC_time_c renewal_time;
  /* 0x13C */ int visitor_flag;
} Shop_c;
```

| Item | Expression |
|---|---|
| Shop | `Save_Get(shop)` (Save_t 0x020340) |
| Level | `mSP_GetShopLevel()` (`src/game/m_shop.c:1303`) |
| Level it will reach | `mSP_GetRealShopLevel()` (line 1316; PC toggle `g_pc_settings.disable_shop_visitor_req`) |
| Hours | `mSP_GetShopOpenTime()` (line 1714; open table {9,7,9,9}, 10 on lottery day), `mSP_GetShopCloseTime()` (line 1727; {22,23,22,22}) |
| Status now | `mSP_ShopOpen()` (line 1759) — PRE before opening (6:00–open), END after close, OPEN, RENEW (renovating, `mSP_InRenewal()`), plus bargain-sale variants |
| Special shop state | `Common_Get(tanuki_shop_status)`: `mSP_TANUKI_SHOP_STATUS_NORMAL, EVENT, HALLOWEEN, FUKUBIKI (lottery), HUKUBUKURO_SALE` |
| Sales sum | `mSP_GetSalesSum()` |

Speech: "Nook 'n' Go, open 7 AM to 11 PM, open now. 31,000 Bells sold; 59,000 more to the next upgrade."

---

## 14. Fish records, calendar, diary (low priority)

- Fishing tourney records: `Save_Get(fishRecord[mFR_RECORD_NUM /*5*/])`, each
  `typedef struct fishrecord_s { PersonalID_c pid; lbRTC_time_c time; int size; } mFR_record_c;`
  (`include/m_fishrecord.h:14-18`). There is one record per tourney date; `size == 0` = empty.
  `mEv_fishRecord_holder(&pid, &size, &date)` computes the winner. `mPr_GetPrivateIdx(&pid) == -1` = NPC record holder.
- Player calendar: `Now_Private->calendar` (`mCD_player_calendar_c`, `include/m_calendar.h:20-28`):
  `played_days[12]` and `event_days[12]` bitfields (bit `day-1`), `event_flags` (`mCD_FLAG_*`), `year`, `month`.
  `mCD_calendar_event_check(year, month, day, player_no, event)` (`src/game/m_calendar.c:283`).
- Diary: `mDi_entry_c { u8 text[992]; }` (`include/m_diary.h:54-56`); stored with the memory-card file, not in `common_data`.

---

## 15. Location quick reference (for the "where am I" status key)

- `Save_Get(scene_no)` → `enum scene_table` (`include/m_scene_table.h:31-84`). Speakable names:
  `SCENE_FG` "outdoors", `SCENE_NPC_HOUSE` "a villager's house", `SCENE_SHOP0` "Nook's Cranny",
  `SCENE_CONVENI` "Nook 'n' Go", `SCENE_SUPER` "Nookway", `SCENE_DEPART` / `SCENE_DEPART_2` "Nookington's 1st/2nd floor",
  `SCENE_BROKER_SHOP` "Crazy Redd's tent", `SCENE_POST_OFFICE` "Post office", `SCENE_POLICE_BOX` "Police station",
  `SCENE_MY_ROOM_S/M/L/LL1` "your house, main floor", `SCENE_MY_ROOM_LL2` "your house, upstairs",
  `SCENE_MY_ROOM_BASEMENT_*` "your basement", `SCENE_MUSEUM_ENTRANCE` and `_ROOM_PAINTING/FOSSIL/INSECT/FISH`,
  `SCENE_NEEDLEWORK` "Able Sisters", `SCENE_COTTAGE_MY` "your island cottage", `SCENE_COTTAGE_NPC` "islander's house",
  `SCENE_LIGHTHOUSE`, `SCENE_TENT`, `SCENE_KAMAKURA` "igloo", `SCENE_BUGGY` (Katrina/Redd tent interior),
  `SCENE_FIELD_TOOL_INSIDE`.
- `mFI_GetFieldId()` / `mFI_GET_TYPE(id)` (`include/m_field_info.h:76-118`): `mFI_FIELD_FG 0x0000`,
  rooms `0x3000+`, NPC rooms `0x4000+`, player rooms `0x6000+`.
- Outdoors acre: `xyz_t p = GET_PLAYER_ACTOR_NOW()->actor_class.world.position; int bx,bz;
  if (mFI_Wpos2BlockNum(&bx, &bz, p)) acc_acre_label(lbl, bx, bz);`.
  Island: `mFI_CheckInIsland()`. Block kinds: `mFI_BkNum2BlockKind(bx, bz)`.
- `((GAME_PLAY*)gamePT)->event.block_x/block_z` = the acre the event system thinks the player is in
  (updated on acre transitions).

---

## 16. Text: game character set → UTF-8 / speech

All names (player, town, villager, items, strings from ROM) are **game-charset** `u8` arrays padded with
`CHAR_SPACE` (32). Codes 32–126 are mostly ASCII, but these differ (`include/m_font.h:14-268`):
35 `á`, 42 `~`, 43 heart, 47 music note, 59 droplet, 91 `ã`, 92 annoyed face, 93 `ä`, 94 `å`, 96 `ç`, 123–126 `è é ê ë`.
Real `/` is 174, `+` 180, `;` 208, `#` 209. Codes 127 (`CHAR_CONTROL_CODE`) and 128 (`CHAR_MESSAGE_TAG`) start
message control sequences (handled by the dialogue reader). 205 is newline.

Complete reverse table (paste into `pc_access_text.c`):

```c
static const char* const k_acc_gamechar[256] = {
 /*  0*/ "¡","¿","Ä","À","Á","Â","Ã","Å","Ç","È","É","Ê","Ë","Ì","Í","Î",
 /* 16*/ "Ï","Ð","Ñ","Ò","Ó","Ô","Õ","Ö","Œ","Ù","Ú","Û","Ü","ß","Þ","à",
 /* 32*/ " ","!","\"","á","â","%","&","'","(",")","~"," heart ",",","-","."," note ",
 /* 48*/ "0","1","2","3","4","5","6","7","8","9",":"," droplet ","<","=",">","?",
 /* 64*/ "@","A","B","C","D","E","F","G","H","I","J","K","L","M","N","O",
 /* 80*/ "P","Q","R","S","T","U","V","W","X","Y","Z","ã"," annoyed ","ä","å","_",
 /* 96*/ "ç","a","b","c","d","e","f","g","h","i","j","k","l","m","n","o",
 /*112*/ "p","q","r","s","t","u","v","w","x","y","z","è","é","ê","ë","",
 /*128*/ "","ì","í","î","ï","·","ð","ñ","ò","ó","ô","õ","ö","œ","ù","ú",
 /*144*/ "-","û","ü","ý","ÿ","þ","Ý","¦","§","ª","º","‖","µ","³","²","¹",
 /*160*/ "¯","¬","Æ","æ","„","«","»"," sun "," cloud "," umbrella "," wind "," snowman "," "," ","/","∞",
 /*176*/ " circle "," cross "," square "," triangle ","+"," lightning ","♂","♀"," flower "," star "," skull ",
         " surprised "," happy "," sad "," angry "," smile ",
 /*192*/ "×","÷"," hammer "," ribbon "," letter "," money "," paw "," dog "," cat "," rabbit "," bird ",
         " cow "," pig ","\n"," fish "," bug ",
 /*208*/ ";","#"," "," "," key ","“","”","‘","’","Œ","œ","e","er","re","\\","",
 /*224*/ "","","","","","","","","","","","","","","","",
 /*240*/ "","","","","","","","","","","","","","","",""
};

/* Converts a fixed-length, space-padded game string to UTF-8 (trailing spaces trimmed). */
static size_t acc_game_to_utf8(const u8* s, int len, char* out, size_t cap) {
    size_t o = 0; int i;
    while (len > 0 && s[len - 1] == CHAR_SPACE) len--;
    for (i = 0; i < len; i++) {
        const char* g = k_acc_gamechar[s[i]];
        size_t gl = strlen(g);
        if (o + gl + 1 >= cap) break;
        memcpy(out + o, g, gl); o += gl;
    }
    out[o] = 0;
    return o;
}
```

(Check the table length once with `_Static_assert(sizeof k_acc_gamechar / sizeof *k_acc_gamechar == 256, "")`.
Rows 176/192 wrap onto two source lines.)

Related: `pc_utf8_to_game_code()` (`pc/src/pc_typing.c:37`) maps typed ASCII literally. So typing `*` inserts 42 (`~`),
`+` inserts 43 (heart), `/` inserts 47 (music note), `;` inserts 59 (droplet). The typing-echo agent should speak the
**resulting game char** via the table above, not the typed key.

---

## 17. Recommended status hotkeys (Stardew Access–style)

Stardew Access reference (`C:/Users/<user>/stardew-access/docs/keybindings.md:17-33`,
`stardew-access/Features/PlayerTriggered.cs:72-145`): `Q` time/date/season ("Time is {t} and it is {day} {date} of
{season}"), `R` money ("You have {money}g"), `K` coordinates, `Alt+K` map name, `H` health/stamina,
`J` / `Alt+J` tile in front / under, `C` primary info, `Alt+Space` repeat last spoken (multi-press = older).
Warnings (`Features/Warnings.cs`): late-night time warning, low stamina/health; "You've got mail!".

**Default game keys in this port that must not be reused** (`pc/src/pc_keybindings.c:6-31` plus `pc/src/pc_main.c`):
Space (A), LShift (B), X, Y, Enter (Start), Z, Q (L), E (R), W/A/S/D (stick), arrows (C-stick),
I/J/K/L (D-pad), Esc (pause menu), F3 (speed hack), Tab (typing toggle in editor). Keys are user-rebindable, so
check the loaded bindings at runtime and warn on conflict.

Proposed layout (single key = short summary; Shift = detail):

| Key | Speaks | Source |
|---|---|---|
| **T** | "3:05 PM, Monday, October 25th. Autumn." (Shift+T adds year, term, "shop closes in 2 hours") | §2, §13 |
| **B** | "Wallet 12,345 Bells." Shift+B: "Savings 1,200,000 Bells. Loan 148,000 Bells left." | §5.3 |
| **G** | Location: "Outdoors, acre B-3, Town of Sunrise" / "Nook's Cranny" / "Your house, upstairs" | §15, §4 |
| **R** | Weather: "Thunderstorm, windy. Rainbow." Indoors: "Inside. Outside it is snowing." | §3 |
| **N** | News: today's events with now/later/ended, visiting NPC, Gulliver, Wisp night; Shift+N: next 7 days from the schedule table | §8 |
| **U** | Mail: "3 letters in mailbox, 2 unread, 1 with present. 1 more at the post office." | §9 |
| **O** | Pockets: "9 of 15 slots free, 2 letters carried, 1 delivery item, 3 money bags (31,000 Bells)" | §6 |
| **F** | Favours/quests list with recipients and deadlines; chores step during the intro | §10 |
| **P** | Profile: "Player Alice, Town Sunrise, 9 residents, house: large, museum 53 of 120" | §5, §7, §12 |
| **V** | Villagers: name, personality, house acre, home/asleep/out | §7 |
| **M** | Market: "Turnips sell for 132 Bells today. Trend: rising." (no future prices unless the cheat option is on) | §11 |
| **Shift+M** | Museum breakdown | §12 |
| **Alt+Space** (or **`**) | Repeat last spoken; double/triple tap goes further back | speech layer |

All keys work outside menus. While a submenu is open (`((GAME_PLAY*)gamePT)->submenu.process_status ==
mSM_PROCESS_PLAY`), T/B/R/N should still work (they are read-only) but should not clash with the menu
navigation keys of the menu agent.

### 17.1 Automatic announcements (poll each frame, compare with previous value)

| Trigger | Detection | Speech |
|---|---|---|
| Hour changes | `Common_Get(time.rtc_time.hour) != prev` | "It's 6 PM." (configurable; Stardew warns at midnight/1 AM) |
| New day (6 AM renew or rollover) | `day != prev_day` | date + weather + today's events summary |
| Weather changes | `(weather, intensity) != prev` and `!aWeather_ChangingWeather()` | "It started raining." |
| Rainbow appears | `rainbow_opacity` goes 0 → >0 | "A rainbow appeared." |
| Event becomes active | for each e: `mEv_check_status(e, ACTIVE)` rising edge (named events only) | "The Fishing Tourney has started" (+ place via `mEv_get_event_place`) |
| New mail | unread mailbox count increases | "You've got mail!" |
| Wallet changes | `wallet != prev` (debounce 0.5 s; skip while shop menus speak their own) | "+1,000 Bells, 12,345 total" |
| Pockets full | free slots goes 1 → 0 | "Pockets full." (Stardew has this warning) |
| Shop opens/closes | `mSP_ShopOpen()` status edge | "Nook's Cranny is now open/closed." |
| Debt paid | `loan` → 0 | "House loan paid off!" |
| Late night | hour reaches 0 or 1 | "It's past midnight." |
| Island transition | `mFI_CheckInIsland()` edge | island weather |

### 17.2 Minimal game-code hook proposed (optional, for event start hours)

`event_today[]` and `index_today[]` are static. To say "Fishing Tourney 6 AM to 5 PM" you need the start hour.
Add this to `src/game/m_event.c` (after `mEv_get_end_time`, ~line 645) and declare it in `include/m_event.h` under `TARGET_PC`:

```c
#ifdef TARGET_PC
/* 24-bit mask of active hours today for event_table id `event` (0 if not scheduled). */
extern u32 mEv_pc_get_active_hours(int event) {
    u8 idx = index_today[event];
    if (idx == 0xFF) return 0;
    return event_today[idx].active_hours & 0x00FFFFFF;
}
#endif
```

Without it, use the hours from the schedule table in §8.4 (hard-coded) or just "now / later today / ended".

---

## 18. Save_t / common_data_t (verbatim)

`include/m_common_data.h:81-174` (Save_t) — reproduced in full because nearly every query lands here:

```c
typedef struct Save_s {
    /* 0x000000 */ mFRm_chk_t save_check; /* save information */
    /* 0x000014 */ int scene_no;          /* current 'scene' id */
    /* 0x000018 */ u8 now_npc_max;        /* current number of villagers living in town (see (Add/Sub)NowNpcMax) */
    /* 0x000019 */ u8
        remove_animal_idx; /* index of the villager which is scheduled to leave town, 0xFF when none selected */
    /* 0x00001A */ u16
        copy_protect; /* 'unique' value between [1, 65520] used for copy protection (see mCD_get_land_copyProtect) */
    /* 0x00001C */ u8 pad_1C[4];
    /* 0x000020 */ Private_c private_data[PLAYER_NUM];                   /* player data */
    /* 0x009120 */ mLd_land_info_c land_info;                            /* town name & id */
    /* 0x00912C */ mNtc_board_post_c noticeboard[mNtc_BOARD_POST_COUNT]; /* noticeboard posts */
    /* 0x009CE4 */ u8 pad_9CE4[4];
    /* 0x009CE8 */ mHm_hs_c homes[PLAYER_NUM];                              /* player house data */
    /* 0x0137A8 */ mFM_fg_c fg[FG_BLOCK_Z_NUM][FG_BLOCK_X_NUM];             /* fg items (fg = foreground?) */
    /* 0x0173A8 */ mFM_combination_c combi_table[BLOCK_Z_NUM][BLOCK_X_NUM]; /* acre 'combination' data */
    /* 0x017438 */ Animal_c animals[ANIMAL_NUM_MAX];                        /* villagers in town */
    /* 0x020330 */ AnmPersonalID_c last_removed_animal_id;                  /* ID of last villager who left town */
    /* 0x020340 */ Shop_c shop;                                             /* Nook's shop */
    /* 0x020480 */ Kabu_price_c kabu_price_schedule;                        /* Stalk Market info */
    /* 0x020498 */ mEv_event_save_c event_save_data;
    /* 0x020554 */ mEv_save_common_data_c event_save_common;
    /* 0x020688 */ mActor_name_t fruit;  /* town fruit type */
    /* 0x02068A */ u8 house_arrangement; /* 2 bits for each player for the # of house they own */
    /* 0x02068B */ u8 num_statues;       /* number of statues built for players who have paid off their debts */
    /* 0x02068C */ lbRTC_time_c all_grow_renew_time; /* renewal time for fg items handled by mAgrw_RenewalFgItem_ovl */
    /* 0x020694 */ PostOffice_c post_office;         /* post office data */
    /* 0x020ED0 */ PoliceBox_c police_box;           /* police station lost & found */
    /* 0x020EF8 */ mSN_snowman_save_c snowmen;       /* saved snowmen data */
    /* 0x020F08 */ u64 melody;                       /* town tune, each nibble is a note (16 notes) */
    /* 0x020F10 */ Config_c config;                  /* saved config for sound mode, voice mode, and vibration */
    /* 0x020F14 */ lbRTC_ymd_c renew_time;           /* next renew date */
    /* 0x020F18 */ u8 station_type;                  /* train station type */
    /* 0x020F19 */ u8 weather;                       /* upper nibble is intensity, lower nibble is type */
    /* 0x020F1A */ u8 save_exist;
    /* 0x020F1B */ u8 npc_force_go_home;
    /* 0x020F1C */ u16 deposit[FG_BLOCK_X_NUM * FG_BLOCK_Z_NUM][UT_Z_NUM]; /* flags for which items are buried around town */
    /* 0x0212DC */ lbRTC_time_c last_grow_time; /* last time that a new villager moved into town */
    /* 0x0212E4 */ mPr_mother_mail_info_c mother_mail[PLAYER_NUM];
    /* 0x02131C */ mMsr_time_c mushroom_time;
    /* 0x021322 */ lbRTC_ymd_c _021322;
    /* 0x021326 */ u16 _021326[20];
    /* 0x02134E */ u8 npc_used_tbl[32];
    /* 0x02136E */ lbRTC_time_c _02136E;
    /* 0x021376 */ u8 cheated_flag;
    /* 0x021377 */ u8 _021377[7];
    /* 0x02137E */ lbRTC_time_c treasure_buried_time;
    /* 0x021386 */ lbRTC_time_c treasure_checked_time;
    /* 0x02138E */ u8 saved_rom_debug;
    /* 0x02138F */ u8 snowman_year; u8 snowman_month; u8 snowman_day; u8 snowman_hour;
    /* 0x021393 */ u8 haniwa_scheduled;
    /* 0x021394 */ u8 dust_flag;
    /* 0x021395 */ u8 clear_grass;
    /* 0x021396 */ u8 _021396[2];
    /* 0x021398 */ s16 event_year;
    /* 0x02139A */ u8 unused_2139C[6];
    /* 0x0213A0 */ u8 keep_house_size[PLAYER_NUM];
    /* 0x0213A4 */ lbRTC_ymd_c force_remove_date;
    /* 0x0213A8 */ mMmd_info_c museum_display;     /* museum display bits */
    /* 0x0213E7 */ u8 _tmp6[0x213F0 - 0x213E7];
    /* 0x0213F0 */ PlusBridge_c bridge;
    /* 0x021400 */ mNW_needlework_c needlework;
    /* 0x022500 */ u8 _tmp7[0x22528 - 0x22500];
    /* 0x022528 */ OSTime time_delta; /* time delta against GC RTC */
    /* 0x022540 */ Island_c island;   /* island data */
    /* 0x023E40 */ mAGrw_AllGrow_c allgrow_ss_pos_info;
    /* 0x023E68 */ mFR_record_c fishRecord[mFR_RECORD_NUM];
    /* 0x023F20 */ MaskCat_c mask_cat;
    /* 0x024160 */ Anmret_c return_animal;
    /* 0x02416C */ LightHouse_c LightHouse;
    /* 0x024174 */ u8 insect_term; u8 insect_term_transition_offset; u8 gyoei_term; u8 gyoei_term_transition_offset;
    /* 0x024178 */ mFAs_GoodField_c good_field;
    /* 0x024184 */ u8 bg_tex_idx;
    /* 0x024185 */ lbRTC_month_t rainbow_month;
    /* 0x024186 */ lbRTC_day_t rainbow_day;
    /* 0x024187 */ u8 rainbow_reserved;
    /* 0x024188 */ u8 _24188;
    /* 0x024189 */ u8 first_present;
    /* 0x02418A */ u8 town_day;
    /* 0x02418B */ u8 _2418B[0x24198 - 0x2418B];
    /* 0x024198 */ OSTime travel_hard_time;
    /* 0x0241A0 */ lbRTC_time_c saved_auto_nwrite_time;
    /* 0x0241A8 */ u8 _241A8[0x242A0 - 0x241A8];
} Save_t;
```

(The snowman and insect-term single-byte fields are collapsed onto one line here; they are separate members in the header.)

`common_data_t` relevant members (`include/m_common_data.h:189-337`):

```c
typedef struct common_data_s {
    /* 0x000000 */ Save save;                     /* union { Save_t save; ... } -> Save_Get(x) */
    /* 0x026000 */ u8 game_started;
    /* 0x026001 */ u8 field_type;
    /* 0x026002 */ u8 field_draw_type;
    /* 0x026003 */ u8 player_no;
    /* 0x026004 */ int last_scene_no;
    /* 0x026008 */ int player_data_mode;
    /* 0x02600C */ Clip_c clip;
    /* 0x026110 */ Time_c time;
    /* 0x02613C */ Private_c* now_private;
    /* 0x026140 */ mHm_hs_c* now_home;
    /* 0x026144 */ u8 map_flag;
    /* 0x026145 */ u8 fish_location;
    /* 0x026146 */ u8 npc_is_summercamper;
    ...
    /* 0x026164 */ mNpc_NpcList_c npclist[ANIMAL_NUM_MAX + 1];
    /* 0x0264E4 */ mNpc_NpcList_c island_npclist[1];
    /* 0x02651C */ mActor_name_t house_owner_name;
    /* 0x02651E */ mActor_name_t last_field_id;
    /* 0x026520 */ u8 in_initial_block;
    /* 0x026521 */ u8 submenu_disabled; /* when set, submenus cannot be accessed from start button */
    /* 0x026522 */ u8 sunlight_flag;
    /* 0x026523 */ u8 train_flag;
    ...
    /* 0x02666C */ s16 weather;
    /* 0x02666E */ s16 weather_intensity;
    /* 0x026670 */ lbRTC_time_c weather_time;
    /* 0x026678 */ s_xyz wind;
    /* 0x026680 */ f32 wind_speed;
    /* 0x026684 */ mEv_event_common_u special_event_common;
    /* 0x02669C */ mQst_not_saved_c quest;
    /* 0x0266A8 */ mNPS_schedule_c npc_schedule[SCHEDULE_NUM];
    /* 0x0267A8 */ mNpc_walk_c npc_walk;
    /* 0x026838 */ mNpc_EventNpc_c event_npc[mNpc_EVENT_NPC_NUM];
    /* 0x026878 */ mNpc_MaskNpc_c mask_npc[mNpc_MASK_NPC_NUM];
    ...
    /* 0x02852C */ s16 money_power;
    /* 0x02852E */ s16 goods_power;
    ...
    /* 0x028598 */ int event_keep_flags[4];
    /* 0x0285BE */ s8 player_actor_exists;
    /* 0x0285C4 */ s16 event_id;
    /* 0x0285C6 */ u8 event_title_flags;
    /* 0x0285C8 */ mEv_common_data_c event_common;
    ...
    /* 0x02883B */ u8 time_changed_flag;
    /* 0x02883E */ u8 train_coming_flag; u8 train_exists_flag; u8 train_control_state; ...
    /* 0x02887D */ u8 train_approaching_flag;
    /* 0x028882 */ u16 event_notification_active;
    /* 0x028884 */ lbRTC_time_c newly_set_time;
    /* 0x02888C */ lbRTC_time_c old_time;
    /* 0x028894 */ s16 balloon_state;
    /* 0x02889C */ int tanuki_shop_status;
    /* 0x0288A0 */ u8 pad_connected;
    ...
    /* 0x02DBA2 */ s16 island_weather;
    /* 0x02DBA4 */ s16 island_weather_intensity;
    /* 0x02DBA6 */ u16 sunburn_time;   /* TARGET_PC: u16 */
    ...
    /* 0x02DBB4 */ f32 rainbow_opacity;
    /* 0x02DBB8 */ u32 event_flags[mEv_EVENT_TYPE_NUM];
    ...
} common_data_t;
```

(Field-for-field verbatim text is in the header; the elisions above only skip members unrelated to info queries.
Note that `pad_connected` and the train fields are useful for other agents. `train_approaching_flag` can drive a
"Train approaching" announcement.)

---

## 19. Pitfalls and caveats

1. **Encoding:** never print game strings as ASCII. Use `acc_game_to_utf8` (§16).
2. **Foreigner player** (`Common_Get(player_no) == 4`): `now_home == NULL`; `deliveries`/`errands` still exist in
   `g_foreigner_private`. The town shown is the host's town.
3. **Static ROM-string buffers:** call `mString_*`, `mNpc_GetNpcWorldName*`, `mIN_copy_name_str`, `mSC_get_event_name_str`
   on the game thread only, between frames or inside the frame hook.
4. **Event queries before init:** `index_today[]` is 0 until `mEv_init` runs. Gate with `acc_game_ready()`.
5. **Weather spoilers vs live:** `Save_Get(weather)` is the decided weather for today. `Common_Get(weather)` is what
   is currently rendered (it differs during transitions and on the island).
6. **Turnip spoilers:** the whole week's prices are in save data; hide future days by default.
7. **`mPr_GetAmountForMoneyItem` quirk:** returns 2000 for `ITM_MONEY1000BELL` (§5.5).
8. **Typing echo:** `pc_utf8_to_game_code` maps `* + / ; \` to symbol glyphs (§16).
9. **Season during the title demo / island:** island forces term 7 (summer). The title demo uses fake dates.
10. **`mEv_check_status_edge`:** fixed by `BUGFIXES` in this build (`src/game/m_event.c:2248-2258`). It is still a
    global "any event changed status this frame" flag — do your own per-event edge detection.

---

## 20. Files referenced (absolute)

- `C:/Users/<user>/ACGC-PC-Port/include/m_common_data.h`, `src/game/m_common_data.c`
- `C:/Users/<user>/ACGC-PC-Port/include/lb_rtc.h`, `src/lb_rtc.c`
- `C:/Users/<user>/ACGC-PC-Port/include/m_time.h`, `src/game/m_time.c`
- `C:/Users/<user>/ACGC-PC-Port/include/m_kankyo.h`, `src/game/m_kankyo.c`, `src/game/m_kankyo_weather.c_inc`, `src/actor/ac_weather.c`
- `C:/Users/<user>/ACGC-PC-Port/include/m_private.h`, `include/m_personal_id.h`, `src/game/m_private.c`
- `C:/Users/<user>/ACGC-PC-Port/include/m_land.h`, `include/m_land_h.h`, `src/game/m_land.c`
- `C:/Users/<user>/ACGC-PC-Port/include/m_npc.h`, `include/m_npc_personal_id.h`, `include/m_npc_schedule_h.h`, `src/game/m_npc.c`
- `C:/Users/<user>/ACGC-PC-Port/include/m_event.h`, `src/game/m_event.c`, `src/game/m_event_schedule.c_inc`, `src/actor/ac_event_manager.c`
- `C:/Users/<user>/ACGC-PC-Port/include/m_soncho.h`, `src/game/m_soncho.c`
- `C:/Users/<user>/ACGC-PC-Port/include/m_string.h`, `include/m_string_data.h`, `src/game/m_string.c`
- `C:/Users/<user>/ACGC-PC-Port/include/m_home_h.h`, `include/m_home.h`, `include/m_house.h`, `src/game/m_home.c`, `src/game/m_house.c`
- `C:/Users/<user>/ACGC-PC-Port/include/m_mail.h`, `include/m_post_office.h`, `src/game/m_mail.c`, `src/game/m_post_office.c`
- `C:/Users/<user>/ACGC-PC-Port/include/m_quest.h`, `src/game/m_quest.c`, `src/actor/ac_quest_manager.c`
- `C:/Users/<user>/ACGC-PC-Port/include/m_kabu_manager.h`, `src/game/m_kabu_manager.c`
- `C:/Users/<user>/ACGC-PC-Port/include/m_museum.h`, `include/m_museum_display.h`, `src/game/m_museum_display.c`
- `C:/Users/<user>/ACGC-PC-Port/include/m_shop.h`, `src/game/m_shop.c`, `include/ac_npc_shop_common.h`
- `C:/Users/<user>/ACGC-PC-Port/include/m_fishrecord.h`, `src/game/m_fishrecord.c`, `include/m_calendar.h`, `src/game/m_calendar.c`, `src/game/m_calendar_ovl.c`, `include/m_diary.h`
- `C:/Users/<user>/ACGC-PC-Port/include/m_name_table.h`, `include/m_item_name.h`, `src/game/m_item_name.c`, `src/game/m_name_table.c`
- `C:/Users/<user>/ACGC-PC-Port/include/m_font.h`, `src/game/m_font.c`, `src/game/m_inventory_ovl.c`
- `C:/Users/<user>/ACGC-PC-Port/include/m_play.h`, `include/game.h`, `src/game.c`, `src/game/m_play.c`, `include/m_scene_table.h`, `include/m_field_info.h`, `include/m_field_make.h`, `src/game/m_notice.c`
- `C:/Users/<user>/ACGC-PC-Port/pc/src/pc_main.c`, `pc/src/pc_vi.c`, `pc/src/pc_keybindings.c`, `pc/src/pc_typing.c`, `pc/include/pc_typing.h`, `pc/include/pc_platform.h`
- `C:/Users/<user>/stardew-access/docs/keybindings.md`, `stardew-access/Features/PlayerTriggered.cs`, `stardew-access/Features/Warnings.cs`, `stardew-access/i18n/en.ftl`
