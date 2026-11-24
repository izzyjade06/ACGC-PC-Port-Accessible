/* pc_access_info.c - Accessibility "info" module: status hotkeys (time, bells,
 * held item, pockets, villagers, events, mail, museum, favours) and quiet
 * automatic announcements (weather, new mail, Nook's opening/closing, new day,
 * hour at verbosity 2).
 *
 * Everything here is read-only polling of common_data / save data on the game
 * thread. The only decomp addition is mEv_pc_get_active_hours() in
 * src/game/m_event.c (TARGET_PC), used for event hours.
 */
#include "pc_access_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "game.h"
#include "m_play.h"
#include "m_actor.h"
#include "m_player.h"
#include "m_player_lib.h"
#include "m_common_data.h"
#include "m_event.h"
#include "m_shop.h"
#include "m_npc.h"
#include "m_npc_schedule.h"
#include "m_mail.h"
#include "m_post_office.h"
#include "m_quest.h"
#include "m_museum_display.h"
#include "m_kankyo.h"
#include "m_time.h"
#include "m_field_info.h"
#include "m_scene_table.h"
#include "m_private.h"
#include "m_house.h"
#include "m_name_table.h"
#include "m_island.h"
#include "m_kabu_manager.h"
#include "m_soncho.h"
#include "ac_npc.h"
#include "ac_weather.h"
#include "lb_rtc.h"

/* src/game/m_event.c (TARGET_PC): bit n set = event active during hour n today. */
extern u32 mEv_pc_get_active_hours(int event);

_Static_assert(mEv_EVENT_KOINOBORI == 117 && mEv_EVENT_NUM == 119, "event_table layout changed");

#define INFO_ANSWER (PCA_F_INTERRUPT | PCA_F_USER)
#define INFO_POLL_FRAMES 10           /* automatic checks run 6 times a second */
#define INFO_WEATHER_STABLE_FRAMES 120 /* weather must hold for 2 s before it is announced */

/* ------------------------------------------------------------------------- */
/* Small helpers                                                             */
/* ------------------------------------------------------------------------- */

typedef struct {
    char* buf;
    int size;
    int len;
} InfoStr;

static void str_init(InfoStr* s, char* buf, int size) {
    s->buf = buf;
    s->size = size;
    s->len = 0;
    buf[0] = '\0';
}

static void str_add(InfoStr* s, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
static void str_add(InfoStr* s, const char* fmt, ...) {
    va_list ap;
    int n;

    if (s->len >= s->size - 1) {
        return;
    }
    va_start(ap, fmt);
    n = vsnprintf(s->buf + s->len, (size_t)(s->size - s->len), fmt, ap);
    va_end(ap);
    if (n < 0) {
        return;
    }
    s->len += n;
    if (s->len > s->size - 1) {
        s->len = s->size - 1;
    }
}

/* Copy of `s` with the first letter upper-cased (for sentence starts). */
static const char* cap_first(char* out, int size, const char* s) {
    snprintf(out, size, "%s", s);
    if (out[0] >= 'a' && out[0] <= 'z') {
        out[0] = (char)(out[0] - 'a' + 'A');
    }
    return out;
}

/* "6 AM", "noon", "midnight" for whole hours. */
static void fmt_hour(char* out, int size, int hour) {
    hour = ((hour % 24) + 24) % 24;
    if (hour == 0) {
        snprintf(out, size, "midnight");
    } else if (hour == 12) {
        snprintf(out, size, "noon");
    } else {
        snprintf(out, size, "%d %s", hour % 12 == 0 ? 12 : hour % 12, hour < 12 ? "AM" : "PM");
    }
}

/* Acre label through the world module, with the game's own scheme as fallback. */
static void acre_label(int bx, int bz, char* out, int size) {
    out[0] = '\0';
    pca_world_acre_label(bx, bz, out, size);
    if (out[0] == '\0') {
        if (bz >= 1 && bz <= 6 && bx >= 1 && bx <= 5) {
            snprintf(out, size, "%c-%d", 'A' + bz - 1, bx);
        } else {
            snprintf(out, size, "unknown acre");
        }
    }
}

static void item_name(char* out, int size, u16 item) {
    out[0] = '\0';
    if (item != EMPTY_NO) {
        pca_text_item_name(out, size, item);
    }
    if (out[0] == '\0') {
        snprintf(out, size, "unknown item");
    }
}

static int npc_id_valid(u16 npc_id) {
    return ITEM_NAME_GET_TYPE(npc_id) == NAME_TYPE_NPC;
}

static void npc_name(char* out, int size, u16 npc_id) {
    out[0] = '\0';
    if (npc_id != EMPTY_NO) {
        pca_text_npc_name_id(out, size, npc_id);
    }
    if (out[0] == '\0') {
        snprintf(out, size, "someone");
    }
}

static int animal_free(Animal_c* a) {
    return mNpc_CheckFreeAnimalPersonalID(&a->id) || !npc_id_valid(a->id.npc_id);
}

/* A town resident (not a visitor from another town) who has bought a house.
 * The intro ends with the purchase (ac_intro_demo_move.c_inc
 * aID_retire_rcn_guide_wait): mHS_set_use gives the house its owner,
 * mEv_UnSetFirstIntro runs and the loan becomes 17,400. Until then the loan
 * field holds the new-player placeholder of 100 (m_private.c:262). */
static int house_bought(void) {
    int player_no = Common_Get(player_no);
    int house;

    if (player_no >= PLAYER_NUM || mEv_CheckFirstIntro()) {
        return 0;
    }
    house = mHS_get_arrange_idx(player_no);
    if (house < 0 || house >= PLAYER_NUM) {
        return 0;
    }
    return !mPr_NullCheckPersonalID(&Save_Get(homes[house]).ownerID);
}

/* The town resident is still in the intro (no house yet). Visitors from
 * another town carry their own house and loan, so they are never "new". */
static int no_house_yet(void) {
    return Common_Get(player_no) < PLAYER_NUM && !house_bought();
}

/* The part-time job runs. Its flag is already set on the train
 * (ac_npc_guide_move.c_inc), but the job starts once the house is bought. */
static int job_running(void) {
    return mEv_CheckFirstJob() && house_bought();
}

/* The part-time job's errand slot, or NULL. */
static mQst_errand_c* first_job_errand(void) {
    Private_c* pr = Common_Get(now_private);

    if (pr == NULL || !job_running()) {
        return NULL;
    }
    for (int i = 0; i < mPr_ERRAND_QUEST_NUM; i++) {
        if (pr->errands[i].base.quest_type == mQst_QUEST_TYPE_ERRAND &&
            pr->errands[i].errand_type == mQst_ERRAND_TYPE_FIRST_JOB) {
            return &pr->errands[i];
        }
    }
    return NULL;
}

/* The gyroid refuses to save (message 2350) while the house has never been
 * saved, the part-time job runs and no villager has been met
 * (ac_haniwa_move.c_inc aHNW_decide_msg_idx_dance, aHNW_MSG_NEED_FRIEND). */
static int gyroid_needs_friend(void) {
    Private_c* pr = Common_Get(now_private);
    int house;

    if (pr == NULL || !job_running()) {
        return 0;
    }
    house = mHS_get_arrange_idx(Common_Get(player_no));
    return !Save_Get(homes[house]).flags.has_saved && mNpc_GetFriendAnimalNum(&pr->player_ID) == 0;
}

/* ------------------------------------------------------------------------- */
/* Availability                                                              */
/* ------------------------------------------------------------------------- */

/* In play with a loaded save: not on title/demo/player select/new-player train. */
static int info_available(const PCAFrame* f) {
    int td;

    if (f->game_class != PCA_GAME_PLAY || f->play == NULL || f->nes_active) {
        return 0;
    }
    td = mEv_CheckTitleDemo();
    if (f->title_demo || (td != mEv_TITLEDEMO_NONE && td != mEv_TITLEDEMO_STAFFROLL)) {
        return 0;
    }
    if (Common_Get(now_private) == NULL || Common_Get(time.rtc_time.year) == 0) {
        return 0;
    }
    switch (f->scene) {
        case SCENE_PLAYERSELECT:
        case SCENE_PLAYERSELECT_2:
        case SCENE_PLAYERSELECT_3:
        case SCENE_PLAYERSELECT_SAVE:
        case SCENE_TITLE_DEMO:
        case SCENE_START_DEMO:
        case SCENE_START_DEMO2:
            return 0;
        default:
            return 1;
    }
}

/* ------------------------------------------------------------------------- */
/* Weather / season                                                          */
/* ------------------------------------------------------------------------- */

static int weather_island(void) {
    return mFI_CheckInIsland() != FALSE;
}

/* Packed (type << 4 | level) of the weather relevant to where the player is. */
static int weather_packed(void) {
    int type, level;

    if (weather_island()) {
        type = Common_Get(island_weather);
        level = Common_Get(island_weather_intensity);
    } else {
        type = Common_Get(weather);
        level = Common_Get(weather_intensity);
    }
    return ((type & 0xF) << 4) | (level & 0xF);
}

static const char* weather_words(int packed) {
    int type = (packed >> 4) & 0xF;
    int level = packed & 0xF;
    int month = Common_Get(time.rtc_time.month);

    switch (type) {
        case mEnv_WEATHER_CLEAR:
            return "clear";
        case mEnv_WEATHER_RAIN:
            if (level >= mEnv_WEATHER_INTENSITY_HEAVY) {
                /* thunder only rolls in summer (ac_weather.c aWeather_MakeKaminari) */
                return (month >= lbRTC_JUNE && month <= lbRTC_AUGUST) ? "thunderstorm" : "heavy rain";
            }
            return "rain";
        case mEnv_WEATHER_SNOW:
            return level >= mEnv_WEATHER_INTENSITY_HEAVY ? "blizzard" : "snow";
        case mEnv_WEATHER_SAKURA:
            return level >= mEnv_WEATHER_INTENSITY_HEAVY ? "cherry blossom petals falling heavily"
                                                         : "cherry blossom petals falling";
        case mEnv_WEATHER_LEAVES:
            return "leaves falling";
        default:
            return "clear";
    }
}

static const char* season_name(void) {
    static const char* const names[4] = { "spring", "summer", "autumn", "winter" };
    return names[Common_Get(time.season) & 3];
}

/* Finer season from the term table (src/game/m_time.c:66-157). */
static const char* season_term_name(void) {
    static const char* const terms[18] = {
        "mid winter",  "winter",      "late winter", "early spring", "spring, cherry blossom time", "spring",
        "early summer", "summer",     "late summer", "early autumn", "autumn",                      "autumn",
        "autumn, leaves turning", "late autumn", "late autumn", "winter, snow season", "winter, snow season", "winter",
    };
    u32 t = Common_Get(time.term_idx);
    return t < 18 ? terms[t] : season_name();
}

/* The rainbow is only drawn over the town waterfalls (ac_fallS_draw.c_inc,
 * ac_fallSESW_draw.c_inc), in summer after rain (m_kankyo.c). */
static int rainbow_visible(const PCAFrame* f) {
    return !f->indoors && Common_Get(rainbow_opacity) > 0.01f;
}

/* ------------------------------------------------------------------------- */
/* Nook's shop                                                               */
/* ------------------------------------------------------------------------- */

static const char* shop_name(void) {
    static const char* const names[mSP_SHOP_TYPE_NUM] = { "Nook's Cranny", "Nook 'n' Go", "Nookway",
                                                          "Nookington's" };
    int lv = mSP_GetShopLevel();
    if (lv < 0 || lv >= mSP_SHOP_TYPE_NUM) {
        lv = 0;
    }
    return names[lv];
}

static int shop_is_open(int status) {
    return status == mSP_SHOP_STATUS_OPEN || status == mSP_SHOP_STATUS_OPENEVENT;
}

static void shop_summary(InfoStr* s) {
    char open_h[16], close_h[16];
    int status = mSP_ShopOpen();

    fmt_hour(open_h, sizeof(open_h), mSP_GetShopOpenTime());
    fmt_hour(close_h, sizeof(close_h), mSP_GetShopCloseTime());
    str_add(s, "%s ", shop_name());
    switch (status) {
        case mSP_SHOP_STATUS_OPEN:
            str_add(s, "open now, until %s.", close_h);
            break;
        case mSP_SHOP_STATUS_PRE:
            str_add(s, "closed, opens at %s.", open_h);
            break;
        case mSP_SHOP_STATUS_RENEW:
            str_add(s, "closed for renovation.");
            break;
        case mSP_SHOP_STATUS_PREEVENT:
            str_add(s, "closed, bargain sale starts soon.");
            break;
        case mSP_SHOP_STATUS_OPENEVENT:
            str_add(s, "bargain sale on now.");
            break;
        case mSP_SHOP_STATUS_ENDEVENT:
            str_add(s, "closed, bargain sale over.");
            break;
        case mSP_SHOP_STATUS_END:
        default:
            str_add(s, "closed.");
            break;
    }
    if (status != mSP_SHOP_STATUS_RENEW) {
        str_add(s, " Hours %s to %s.", open_h, close_h);
    }
}

/* Carrying turnips that can still be sold. */
static int carrying_turnips(void) {
    Private_c* pr = Common_Get(now_private);
    for (int i = 0; i < mPr_POCKETS_SLOT_COUNT; i++) {
        u16 it = pr->inventory.pockets[i];
        if (it >= ITM_KABU_10 && it <= ITM_KABU_100) {
            return 1;
        }
    }
    return 0;
}

/* Nook's turnip buying price today (Monday to Saturday; on Sunday he does not
 * buy). It is the price he quotes when asked (ac_npc_shop_common.c:2066). */
static void turnip_summary(InfoStr* s) {
    if (Common_Get(time.rtc_time.weekday) == lbRTC_SUNDAY || mSP_ShopOpen() == mSP_SHOP_STATUS_RENEW) {
        return;
    }
    if (carrying_turnips() || pca_verbosity() >= 1) {
        str_add(s, " Nook buys turnips for %u Bells each today.", (unsigned)Kabu_get_price());
    }
}

/* ------------------------------------------------------------------------- */
/* Mail                                                                      */
/* ------------------------------------------------------------------------- */

typedef struct {
    int ok;        /* the player has a house mailbox in this town */
    int house;
    int total;
    int unread;
    int presents;
} InfoMail;

static int mail_unread(const Mail_c* m) {
    return m->content.font == mMl_FONT_RECV || m->content.font == mMl_FONT_RECV_PLAYER_PRESENT;
}

static void mail_stats(InfoMail* ms) {
    int player_no = Common_Get(player_no);
    Mail_c* box;

    memset(ms, 0, sizeof(*ms));
    if (player_no < 0 || player_no >= PLAYER_NUM || Common_Get(now_home) == NULL || !house_bought()) {
        return;
    }
    ms->house = mHS_get_arrange_idx(player_no);
    if (ms->house < 0 || ms->house >= PLAYER_NUM) {
        return;
    }
    ms->ok = 1;
    box = Save_Get(homes[ms->house]).mailbox;
    for (int i = 0; i < HOME_MAILBOX_SIZE; i++) {
        if (mMl_check_not_used_mail(&box[i])) {
            continue;
        }
        ms->total++;
        if (mail_unread(&box[i])) {
            ms->unread++;
        }
        if (box[i].present != EMPTY_NO) {
            ms->presents++;
        }
    }
}

/* Sender of a letter as UTF-8 ("" if unknown). */
static void mail_sender(char* out, int size, Mail_c* m) {
    out[0] = '\0';
    switch (m->header.sender.type) {
        case mMl_NAME_TYPE_NPC: {
            u16 id = (u16)(((m->header.sender.personalID.player_id & 0xFF00) >> 8) | NPC_START);
            pca_text_npc_name_id(out, size, id);
            break;
        }
        case mMl_NAME_TYPE_PLAYER:
            pca_text_from_game(out, size, m->header.sender.personalID.player_name, PLAYER_NAME_LEN,
                               PCA_TXT_TRIM | PCA_TXT_SKIP_CODES);
            break;
        case mMl_NAME_TYPE_MUSEUM:
            snprintf(out, size, "the museum");
            break;
        default:
            break;
    }
}

/* ------------------------------------------------------------------------- */
/* Events                                                                    */
/* ------------------------------------------------------------------------- */

typedef struct {
    s16 event;
    u8 visitor;
    const char* name;
} InfoEventName;

/* English names for scheduled events worth mentioning (rumor/talk/Tortimer
 * duplicates and internal weather events are left out). */
static const InfoEventName s_event_names[] = {
    { mEv_EVENT_NEW_YEARS_DAY, 0, "New Year's Day" },
    { mEv_EVENT_KAMAKURA, 0, "Igloo season" },
    { mEv_EVENT_SONCHO_VACATION_JANUARY, 0, "Tortimer is on vacation" },
    { mEv_EVENT_SONCHO_VACATION_FEBRUARY, 0, "Tortimer is on vacation" },
    { mEv_EVENT_GROUNDHOG_DAY, 0, "Groundhog Day" },
    { mEv_EVENT_VALENTINES_DAY, 0, "Valentine's Day" },
    { mEv_EVENT_SPRING_EQUINOX, 0, "Spring Sports Fair" },
    { mEv_EVENT_AUTUMN_EQUINOX, 0, "Fall Sports Fair" },
    { mEv_EVENT_SPORTS_FAIR_AEROBICS, 0, "Sports Fair aerobics" },
    { mEv_EVENT_SPORTS_FAIR_FOOT_RACE, 0, "Sports Fair foot race" },
    { mEv_EVENT_SPORTS_FAIR_BALL_TOSS, 0, "Sports Fair ball toss" },
    { mEv_EVENT_SPORTS_FAIR_TUG_OF_WAR, 0, "Sports Fair tug of war" },
    { mEv_EVENT_APRILFOOLS_DAY, 0, "April Fools' Day" },
    { mEv_EVENT_CHERRY_BLOSSOM_PETALS, 0, "Cherry blossoms falling" },
    { mEv_EVENT_CHERRY_BLOSSOM_FESTIVAL, 0, "Cherry Blossom Festival" },
    { mEv_EVENT_NATURE_DAY, 0, "Nature Day" },
    { mEv_EVENT_SPRING_CLEANING, 0, "Spring Cleaning" },
    { mEv_EVENT_KOINOBORI, 0, "Carp streamers for Children's Day" },
    { mEv_EVENT_MOTHERS_DAY, 0, "Mother's Day" },
    { mEv_EVENT_GRADUATION_DAY, 0, "Graduation Day" },
    { mEv_EVENT_FATHERS_DAY, 0, "Father's Day" },
    { mEv_EVENT_FISHING_TOURNEY_1, 0, "Fishing Tourney" },
    { mEv_EVENT_FISHING_TOURNEY_2, 0, "Fishing Tourney" },
    { mEv_EVENT_TOWN_DAY, 0, "Town Day" },
    { mEv_EVENT_FIREWORKS_SHOW, 0, "Fireworks Show" },
    { mEv_EVENT_MORNING_AEROBICS, 0, "Morning Aerobics" },
    { mEv_EVENT_METEOR_SHOWER, 0, "Meteor Shower" },
    { mEv_EVENT_FOUNDERS_DAY, 0, "Founder's Day" },
    { mEv_EVENT_LABOR_DAY, 0, "Labor Day" },
    { mEv_EVENT_HARVEST_MOON_FESTIVAL, 0, "Harvest Moon Festival" },
    { mEv_EVENT_EXPLORERS_DAY, 0, "Explorer's Day" },
    { mEv_EVENT_MUSHROOM_SEASON, 0, "Mushroom season" },
    { mEv_EVENT_HALLOWEEN, 0, "Halloween" },
    { mEv_EVENT_MAYORS_DAY, 0, "Mayor's Day" },
    { mEv_EVENT_OFFICERS_DAY, 0, "Officer's Day" },
    { mEv_EVENT_HARVEST_FESTIVAL, 0, "Harvest Festival" },
    { mEv_EVENT_SALE_DAY, 0, "Sale Day" },
    { mEv_EVENT_SNOW_DAY, 0, "Snow Day" },
    { mEv_EVENT_TOY_DAY_SONCHO, 0, "Tortimer's Toy Day gifts" },
    /* the talk event is the only one marking December 24 itself, the day of
     * the town's "Happy Holidays!" (m_event_schedule.c_inc); Jingle comes that
     * night and stays a visitor below */
    { mEv_EVENT_TALK_TOY_DAY, 0, "Toy Day" },
    { mEv_EVENT_SNOWMAN_SEASON, 0, "Snowman season" },
    { mEv_EVENT_NEW_YEARS_EVE_COUNTDOWN, 0, "New Year's Eve countdown" },
    { mEv_EVENT_PLAYER_BIRTHDAY, 0, "Your birthday" },
    { mEv_EVENT_LOTTERY, 0, "Nook's lottery" },
    { mEv_EVENT_SHOP_SALE, 0, "Nook's bargain sale" },
    /* visitors */
    { mEv_EVENT_KABU_PEDDLER, 1, "Joan, selling turnips" },
    { mEv_EVENT_KK_SLIDER, 1, "K.K. Slider, performing at the station" },
    { mEv_EVENT_DOZAEMON, 1, "Gulliver, washed up on the beach" },
    { mEv_EVENT_ARTIST, 1, "Wendell, a hungry artist" },
    { mEv_EVENT_BROKER_SALE, 1, "Crazy Redd's tent" },
    { mEv_EVENT_DESIGNER, 1, "Gracie" },
    { mEv_EVENT_GYPSY, 1, "Katrina's fortune tent" },
    { mEv_EVENT_CARPET_PEDDLER, 1, "Saharah, trading carpets" },
    { mEv_EVENT_SUMMER_CAMPER, 1, "a summer camper" },
    { mEv_EVENT_TOY_DAY_JINGLE, 1, "Jingle, bringing presents" },
    { mEv_EVENT_HARVEST_FESTIVAL_FRANKLIN, 1, "Franklin, at the Harvest Festival" },
    /* the tracker and his nameplate say "Ghost" until he gives his name */
    { mEv_EVENT_GHOST, 1, "Wisp the ghost" },
    { mEv_EVENT_MASK_NPC, 1, "a visitor" },
};
#define NUM_EVENT_NAMES ((int)(sizeof(s_event_names) / sizeof(s_event_names[0])))

/* Plaza events: the game keeps no place for them, but each map is set up in
 * the wishing well or pond acre (m_event_map_npc_data.c_inc block_kind,
 * ac_event_manager.c make_FG_in_reserved_block; Tortimer: soncho_start).
 * stand: the tracker's landmark there (Landmarks), "" for none. */
static const struct {
    s16 event;
    u32 kind;
    const char* stand;
} s_event_places[] = {
    { mEv_EVENT_NEW_YEARS_DAY, mRF_BLOCKKIND_SHRINE, "" },
    { mEv_EVENT_CHERRY_BLOSSOM_FESTIVAL, mRF_BLOCKKIND_SHRINE, "picnic mats" },
    { mEv_EVENT_SPORTS_FAIR_AEROBICS, mRF_BLOCKKIND_SHRINE, "aerobics radio" },
    { mEv_EVENT_SPORTS_FAIR_FOOT_RACE, mRF_BLOCKKIND_SHRINE, "" },
    { mEv_EVENT_SPORTS_FAIR_BALL_TOSS, mRF_BLOCKKIND_SHRINE, "ball toss baskets" },
    { mEv_EVENT_SPORTS_FAIR_TUG_OF_WAR, mRF_BLOCKKIND_SHRINE, "" },
    { mEv_EVENT_MORNING_AEROBICS, mRF_BLOCKKIND_SHRINE, "aerobics radio" },
    { mEv_EVENT_HARVEST_FESTIVAL, mRF_BLOCKKIND_SHRINE, "Harvest Festival tables" },
    { mEv_EVENT_GROUNDHOG_DAY, mRF_BLOCKKIND_SHRINE, "Groundhog Day stand" },
    { mEv_EVENT_TOY_DAY_SONCHO, mRF_BLOCKKIND_SHRINE, "" },
    { mEv_EVENT_FIREWORKS_SHOW, mRF_BLOCKKIND_POOL, "festival stand" },
    { mEv_EVENT_FISHING_TOURNEY_1, mRF_BLOCKKIND_POOL, "fishing tourney stand" },
    { mEv_EVENT_FISHING_TOURNEY_2, mRF_BLOCKKIND_POOL, "fishing tourney stand" },
    { mEv_EVENT_HARVEST_MOON_FESTIVAL, mRF_BLOCKKIND_POOL, "" },
    { mEv_EVENT_NEW_YEARS_EVE_COUNTDOWN, mRF_BLOCKKIND_POOL, "countdown board" },
    { mEv_EVENT_METEOR_SHOWER, mRF_BLOCKKIND_POOL, "" },
};

/* "at the countdown board, B-1" / "at the wishing well, D-4". Returns 1 if written. */
static int event_plaza(int e, char* out, int size) {
    char acre[32];
    int bx, bz;

    for (int i = 0; i < (int)(sizeof(s_event_places) / sizeof(s_event_places[0])); i++) {
        if (s_event_places[i].event != e) {
            continue;
        }
        if (!mFI_BlockKind2BkNum(&bx, &bz, s_event_places[i].kind)) {
            return 0;
        }
        acre_label(bx, bz, acre, sizeof(acre));
        if (s_event_places[i].stand[0]) {
            snprintf(out, size, "at the %s, %s", s_event_places[i].stand, acre);
        } else {
            snprintf(out, size, "%s, %s",
                     s_event_places[i].kind == mRF_BLOCKKIND_POOL ? "by the pond" : "at the wishing well", acre);
        }
        return 1;
    }
    return 0;
}

/* One event: "Fishing Tourney, 6 AM to 6 PM, now, at the fishing tourney stand, B-1",
 * "Joan, selling turnips, ..., now, at C-4". Returns 1 if added. */
static int event_describe(InfoStr* s, const InfoEventName* ev, int first) {
    int e = ev->event;
    int hour = Common_Get(time.rtc_time.hour);
    u32 mask;
    int lo = -1, hi = -1;
    int bx, bz;
    char a[16], b[16], acre[32], place[96];

    if (!mEv_check_run_today(e)) {
        return 0;
    }
    mask = mEv_pc_get_active_hours(e);
    for (int h = 0; h < 24; h++) {
        if (mask & (1u << h)) {
            if (lo < 0) {
                lo = h;
            }
            hi = h;
        }
    }
    str_add(s, "%s%s", first ? "" : "; ", ev->name);
    if (e == mEv_EVENT_KABU_PEDDLER && lo >= 0) {
        /* Joan's Sunday price, the one she quotes (ac_ev_kabuPeddler_move.c_inc:22) */
        str_add(s, ", %u Bells per turnip", (unsigned)Save_Get(kabu_price_schedule).daily_price[lbRTC_SUNDAY]);
    }
    if (lo >= 0 && pca_verbosity() >= 1) {
        if (mask == 0x00FFFFFF) {
            str_add(s, ", all day");
        } else {
            fmt_hour(a, sizeof(a), lo);
            fmt_hour(b, sizeof(b), hi + 1);
            str_add(s, ", %s to %s", a, b);
        }
    }
    if (lo < 0) {
        /* sold out / visitor leaving: hours replaced by mEv_EVENT_HOUR_CLEAR_EVENT
         * (m_event.c mEv_special_event_soldout, update_active) */
        str_add(s, ", finished for today");
        return 1;
    }
    if (mEv_check_schedule(e) || mEv_check_status(e, mEv_STATUS_ACTIVE)) {
        str_add(s, ", now");
    } else if (lo >= 0 && hi < hour) {
        str_add(s, ", over");
        return 1;
    } else if (lo >= 0 && lo > hour) {
        str_add(s, ", later");
    }
    if (event_plaza(e, place, sizeof(place))) {
        str_add(s, ", %s", place);
    } else if (mEv_get_event_place(e, &bx, &bz)) {
        acre_label(bx, bz, acre, sizeof(acre));
        str_add(s, ", at %s", acre);
    }
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Villagers                                                                 */
/* ------------------------------------------------------------------------- */

static const char* looks_name(int looks) {
    static const char* const names[mNpc_LOOKS_NUM] = { "normal", "peppy", "lazy", "jock", "cranky", "snooty" };
    return (looks >= 0 && looks < mNpc_LOOKS_NUM) ? names[looks] : "";
}

/* Species by villager index (npc_id - 0xE000), from npc_draw_data_tbl skeletons. */
static const char* villager_species(u16 npc_id) {
    static const struct {
        u8 last;
        const char* name;
    } ranges[] = {
        { 12, "cat" },      { 17, "anteater" }, { 26, "bear" },     { 36, "bird" },     { 38, "bull" },
        { 46, "chicken" },  { 55, "cub" },      { 59, "cow" },      { 62, "alligator" }, { 69, "dog" },
        { 75, "duck" },     { 78, "elephant" }, { 90, "frog" },     { 96, "goat" },     { 100, "gorilla" },
        { 103, "hippo" },   { 110, "horse" },   { 116, "kangaroo" }, { 121, "koala" },  { 124, "lion" },
        { 133, "mouse" },   { 134, "octopus" }, { 138, "ostrich" }, { 143, "eagle" },   { 150, "penguin" },
        { 160, "pig" },     { 169, "rabbit" },  { 172, "rhino" },   { 173, "sheep" },   { 181, "squirrel" },
        { 184, "tiger" },   { 187, "wolf" },
    };
    static const char* const late[] = {
        /* 188 */ "duck", "duck", "wolf", "rhino", "bull", "bull", "hippo", "elephant", "dog", "dog",
        /* 198 */ "hippo", "hippo", "hippo", "squirrel", "squirrel", "elephant", "elephant", "alligator", "rabbit",
        "sheep",
        /* 208 */ "sheep", "wolf", "duck", "duck", "sheep", "sheep", "sheep", "dog", "duck", "rabbit",
        /* 218 */ "squirrel", "frog", "lion", "penguin", "elephant", "bird", "wolf", "mouse", "horse", "chicken",
        /* 228 */ "koala", "gorilla", "tiger", "cub", "cub", "pig", "cat", "cat",
    };
    int idx;

    if (!npc_id_valid(npc_id)) {
        return "";
    }
    idx = npc_id - NPC_START;
    for (int i = 0; i < (int)(sizeof(ranges) / sizeof(ranges[0])); i++) {
        if (idx <= ranges[i].last) {
            return ranges[i].name;
        }
    }
    idx -= 188;
    if (idx >= 0 && idx < (int)(sizeof(late) / sizeof(late[0]))) {
        return late[idx];
    }
    return "";
}

/* The actor is really standing in the scene: the same tests as the tracker's
 * scan_npcs and the world module's npc_visible. Actors still constructing,
 * hidden (condition_info.hide_flg, e.g. a house's owner while they are out)
 * or parked off the field at negative positions do not count. */
static int npc_actor_present(ACTOR* a) {
    if (a->ct_proc != NULL || a->mv_proc == NULL) {
        return 0;
    }
    if ((a->state_bitfield & ACTOR_STATE_INVISIBLE) || ((NPC_ACTOR*)a)->condition_info.hide_flg) {
        return 0;
    }
    return a->world.position.x >= 0.0f && a->world.position.z >= 0.0f;
}

/* Live, present NPC actor for a villager in the current scene, or NULL. */
static ACTOR* find_npc_actor(const PCAFrame* f, u16 npc_id) {
    GAME_PLAY* play = (GAME_PLAY*)f->play;
    ACTOR* a;
    int guard = 0;

    if (play == NULL) {
        return NULL;
    }
    for (a = play->actor_info.list[ACTOR_PART_NPC].actor; a != NULL && guard < mAc_MAX_ACTORS;
         a = a->next_actor, guard++) {
        NPC_ACTOR* n = (NPC_ACTOR*)a;
        u16 id = n->npc_info.animal != NULL ? n->npc_info.animal->id.npc_id : a->npc_id;

        if (id == npc_id && npc_actor_present(a)) {
            return a;
        }
    }
    return NULL;
}

/* "Bob, cat, lazy, house B-3, asleep". While the part-time job runs (or at
 * verbosity 2) villagers this player has never talked to are marked "not met
 * yet": the introductions step and the gyroid's first save depend on it. */
static void villager_describe(InfoStr* s, const PCAFrame* f, int idx, int first) {
    Animal_c* a = &Save_Get(animals[idx]);
    Private_c* pr = Common_Get(now_private);
    mNPS_schedule_c* sched = mNPS_get_schedule_area(&a->id);
    int v = pca_verbosity();
    int out;
    const char* state;
    ACTOR* actor;
    char name[64], acre[32];

    npc_name(name, sizeof(name), a->id.npc_id);
    str_add(s, "%s%s", first ? "" : ". ", name);
    if (v >= 2) {
        const char* sp = villager_species(a->id.npc_id);
        const char* pe = looks_name(a->id.looks);
        if (sp[0]) {
            str_add(s, ", %s", sp);
        }
        if (pe[0]) {
            str_add(s, ", %s", pe);
        }
    }
    if (pr != NULL && (job_running() || v >= 2) &&
        mNpc_GetAnimalMemoryIdx(&pr->player_ID, a->memories, ANIMAL_MEMORY_NUM) == -1) {
        str_add(s, ", not met yet");
    }
    if (a->home_info.block_x != 0xFF && a->home_info.block_z != 0xFF) {
        acre_label(a->home_info.block_x, a->home_info.block_z, acre, sizeof(acre));
        str_add(s, v >= 1 ? ", house %s" : ", %s", acre);
    }

    /* the schedule says where they should be... */
    if (sched != NULL) {
        switch (sched->current_type) {
            case mNPS_SCHED_SLEEP:
                state = ", asleep";
                out = 0;
                break;
            case mNPS_SCHED_IN_HOUSE:
                state = ", at home";
                out = 0;
                break;
            case mNPS_SCHED_FIELD: /* outside, staying in the home acre */
                state = ", out near home";
                out = 1;
                break;
            default:
                state = ", out";
                out = 1;
                break;
        }
    } else {
        out = !a->is_home;
        state = out ? ", out" : ", at home";
    }

    /* ...and the live actor, when they are in this scene, says where they are */
    actor = find_npc_actor(f, a->id.npc_id);
    if (actor != NULL && f->indoors) {
        /* asleep still matters when they are in the room (talking wakes them) */
        str_add(s, "%s, here", (sched != NULL && sched->current_type == mNPS_SCHED_SLEEP) ? ", asleep" : "");
    } else if (actor != NULL && f->scene == SCENE_FG && !weather_island()) {
        int bx = (int)(actor->world.position.x / 640.0f);
        int bz = (int)(actor->world.position.z / 640.0f);
        acre_label(bx, bz, acre, sizeof(acre));
        str_add(s, "%s, in %s", out ? state : ", out", acre);
    } else if (actor == NULL && !out && f->scene == SCENE_NPC_HOUSE &&
               Common_Get(house_owner_name) == a->id.npc_id) {
        /* standing in their house and they are not in it */
        str_add(s, ", not home");
    } else {
        str_add(s, "%s", state);
    }
    if (a->removing) {
        str_add(s, ", moving away");
    } else if (v >= 2 && Save_Get(remove_animal_idx) == idx) {
        /* only the candidate: some villager always is once the town has more
         * than 5. They bring it up in conversation, can be talked out of it
         * (ac_quest_talk_normal_init.c) and only leave through a memory card
         * transfer (m_card.c mNpc_GetRemoveAnimal) */
        str_add(s, ", may move away");
    }
}

/* ------------------------------------------------------------------------- */
/* Quests                                                                    */
/* ------------------------------------------------------------------------- */

/* Part-time job line (first job for Tom Nook). The wording, the recipient
 * kept after a step is partly done and the count of plants left all come from
 * the scenes module, so O, F1 and the automatic job lines say the same thing.
 * Returns 1 if added. */
static int quest_first_job(InfoStr* s) {
    char text[PC_ACCESS_SPEECH_MAX];
    int len;

    text[0] = '\0';
    if (!pca_scenes_job_text(text, sizeof(text)) || text[0] == '\0') {
        if (!job_running()) {
            return 0;
        }
        /* job running but scenes has no errand to describe */
        str_add(s, "Part-time job: go and see Tom Nook at his store.");
        return 1;
    }
    len = (int)strlen(text);
    while (len > 0 && text[len - 1] == ' ') {
        text[--len] = '\0';
    }
    /* scenes may hand over a bare step ("plant the ...") or a full sentence */
    if (strncmp(text, "Part-time job", 13) == 0 || strncmp(text, "part-time job", 13) == 0) {
        char cap[PC_ACCESS_SPEECH_MAX];
        str_add(s, "%s", cap_first(cap, sizeof(cap), text));
    } else {
        str_add(s, "Part-time job: %s", text);
    }
    if (len > 0 && text[len - 1] != '.' && text[len - 1] != '!' && text[len - 1] != '?') {
        str_add(s, ".");
    }
    return 1;
}

static void quest_tail(InfoStr* s, mQst_base_c* base) {
    if (mQst_CheckLimitOver(base)) {
        str_add(s, ", overdue");
    }
    str_add(s, ". ");
}

/* Delivery and errand items in the pockets, plus contest favours. Returns count. */
static int quest_favours(InfoStr* s) {
    Private_c* pr = Common_Get(now_private);
    int n = 0;
    char item[64], to[64], from[64], acre[32];

    /* deliveries share the pocket index */
    for (int i = 0; i < mPr_DELIVERY_QUEST_NUM; i++) {
        mQst_delivery_c* d = &pr->deliveries[i];
        if (mQst_CheckFreeQuest(&d->base) || d->base.quest_type != mQst_QUEST_TYPE_DELIVERY) {
            continue;
        }
        if (pr->inventory.pockets[i] != EMPTY_NO) {
            item_name(item, sizeof(item), pr->inventory.pockets[i]);
        } else {
            snprintf(item, sizeof(item), "package");
        }
        npc_name(to, sizeof(to), d->recipient.npc_id);
        /* the inventory tag shows "to / from" for every quest item, lost ones included
         * (m_tag_ovl.c mQst_GetToFromName), so naming the owner is not a spoiler */
        str_add(s, "%s the %s to %s", d->base.quest_kind == mQst_DELIVERY_KIND_LOST ? "Return" : "Deliver", item, to);
        if (d->base.quest_kind == mQst_DELIVERY_KIND_FOREIGN || d->base.quest_kind == mQst_DELIVERY_KIND_REMOVE) {
            str_add(s, " in another town");
        }
        if (npc_id_valid(d->sender.npc_id)) {
            npc_name(from, sizeof(from), d->sender.npc_id);
            str_add(s, ", from %s", from);
        }
        quest_tail(s, &d->base);
        n++;
    }

    /* villager errands (not the part-time job) */
    for (int i = 0; i < mPr_ERRAND_QUEST_NUM; i++) {
        mQst_errand_c* e = &pr->errands[i];
        if (e->base.quest_type != mQst_QUEST_TYPE_ERRAND || e->errand_type == mQst_ERRAND_TYPE_FIRST_JOB) {
            continue;
        }
        npc_name(to, sizeof(to), e->recipient.npc_id);
        if (e->item != EMPTY_NO) {
            item_name(item, sizeof(item), e->item);
            str_add(s, "Take the %s to %s", item, to);
        } else {
            str_add(s, "Errand for %s", to);
        }
        if (npc_id_valid(e->sender.npc_id)) {
            npc_name(from, sizeof(from), e->sender.npc_id);
            str_add(s, ", from %s", from);
        }
        quest_tail(s, &e->base);
        n++;
    }

    /* contest favours: one slot per villager, shared by every player in town.
     * progress counts down (fruit/snowman/flower/fish/bug start at 1, ball and
     * letter at 2; ac_quest_manager.c l_set_contest_data). player_id stays empty
     * while the request is open and is set to whoever fulfilled it (snowman
     * built, flowers planted, ball kicked back, letter received). Once the
     * villager has paid the reward progress is 0 and the slot only lingers
     * until its time limit (ac_quest_talk_init.c:2056), so it is not listed. */
    for (int k = 0; k < ANIMAL_NUM_MAX; k++) {
        Animal_c* a = &Save_Get(animals[k]);
        mQst_contest_c* c = &a->contest_quest;
        int done = 0;
        if (animal_free(a) || c->base.quest_type != mQst_QUEST_TYPE_CONTEST || c->base.progress == 0) {
            continue;
        }
        if (!mPr_NullCheckPersonalID(&c->player_id)) {
            if (!mPr_CheckCmpPersonalID(&c->player_id, &pr->player_ID)) {
                continue; /* another player took care of it */
            }
            done = 1;
        }
        npc_name(to, sizeof(to), a->id.npc_id);
        switch (c->base.quest_kind) {
            case mQst_CONTEST_KIND_FRUIT:
                if (c->requested_item != EMPTY_NO) {
                    pca_text_item_name_article(item, sizeof(item), c->requested_item);
                    if (!item[0]) {
                        snprintf(item, sizeof(item), "some fruit");
                    }
                } else {
                    snprintf(item, sizeof(item), "some fruit");
                }
                str_add(s, "Bring %s %s", to, item);
                break;
            case mQst_CONTEST_KIND_SOCCER:
                str_add(s, "Kick %s's ball back to them", to);
                break;
            case mQst_CONTEST_KIND_SNOWMAN:
                /* must be built in the villager's home acre (m_quest.c mQst_NextSnowman) */
                str_add(s, "Build a snowman for %s", to);
                if (a->home_info.block_x != 0xFF && a->home_info.block_z != 0xFF) {
                    acre_label(a->home_info.block_x, a->home_info.block_z, acre, sizeof(acre));
                    str_add(s, " in acre %s", acre);
                }
                break;
            case mQst_CONTEST_KIND_FLOWER:
                if (c->info.flower_data.flowers_requested > 0) {
                    str_add(s, "Plant %d flowers in %s's acre", c->info.flower_data.flowers_requested, to);
                } else {
                    str_add(s, "Plant flowers in %s's acre", to);
                }
                if (a->home_info.block_x != 0xFF && a->home_info.block_z != 0xFF) {
                    acre_label(a->home_info.block_x, a->home_info.block_z, acre, sizeof(acre));
                    str_add(s, ", %s", acre);
                }
                break;
            case mQst_CONTEST_KIND_FISH:
                str_add(s, "Catch a fish for %s", to);
                break;
            case mQst_CONTEST_KIND_INSECT:
                str_add(s, "Catch a bug for %s", to);
                break;
            case mQst_CONTEST_KIND_LETTER:
                str_add(s, "Write a letter to %s", to);
                break;
            default:
                str_add(s, "Favour for %s", to);
                break;
        }
        if (done) {
            str_add(s, ", done, talk to %s", to);
        }
        quest_tail(s, &c->base);
        n++;
    }
    return n;
}

/* ------------------------------------------------------------------------- */
/* Hotkey answers                                                            */
/* ------------------------------------------------------------------------- */

static void say_time(const PCAFrame* f) {
    char out[PC_ACCESS_SPEECH_MAX], tbuf[32], dbuf[96], cbuf[64];
    InfoStr s;
    lbRTC_time_c t = Common_Get(time.rtc_time);
    int v = pca_verbosity();
    int w = weather_packed();

    str_init(&s, out, sizeof(out));
    pca_fmt_time(tbuf, sizeof(tbuf), t.hour, t.min);
    pca_fmt_date(dbuf, sizeof(dbuf), t.weekday, t.month, t.day, t.year);
    str_add(&s, "%s. %s. ", tbuf, dbuf);
    str_add(&s, "%s. ", cap_first(cbuf, sizeof(cbuf), v >= 2 ? season_term_name() : season_name()));
    if (weather_island()) {
        str_add(&s, "Island weather: %s", weather_words(w));
    } else if (f->indoors) {
        str_add(&s, "Outside: %s", weather_words(w));
    } else if (v >= 1) {
        str_add(&s, "Weather: %s", weather_words(w));
    } else {
        str_add(&s, "%s", cap_first(cbuf, sizeof(cbuf), weather_words(w)));
    }
    if (rainbow_visible(f)) {
        str_add(&s, ", rainbow over the waterfall");
    }
    str_add(&s, ".");
    pca_say(out, INFO_ANSWER);
}

static void say_money(void) {
    Private_c* pr = Common_Get(now_private);
    char out[PC_ACCESS_SPEECH_MAX], b[48];
    InfoStr s;
    int v = pca_verbosity();
    u32 bags = 0;

    str_init(&s, out, sizeof(out));
    pca_fmt_bells(b, sizeof(b), pr->inventory.wallet);
    str_add(&s, v >= 1 ? "Wallet %s. " : "%s. ", b);
    pca_fmt_bells(b, sizeof(b), pr->bank_account);
    str_add(&s, "Savings %s. ", b);
    if (no_house_yet()) {
        /* the loan field still holds the new-player placeholder */
        str_add(&s, "No house yet, so no loan.");
    } else if (pr->inventory.loan > 0) {
        pca_fmt_bells(b, sizeof(b), pr->inventory.loan);
        str_add(&s, v >= 1 ? "Loan %s left." : "Loan %s.", b);
    } else {
        str_add(&s, "No loan.");
    }
    if (v >= 1) {
        for (int i = 0; i < mPr_POCKETS_SLOT_COUNT; i++) {
            switch (pr->inventory.pockets[i]) {
                case ITM_MONEY_100: bags += 100; break;
                case ITM_MONEY_1000: bags += 1000; break;
                case ITM_MONEY_10000: bags += 10000; break;
                case ITM_MONEY_30000: bags += 30000; break;
                default: break;
            }
        }
        if (bags > 0) {
            pca_fmt_bells(b, sizeof(b), bags);
            str_add(&s, " Plus %s in money bags.", b);
        }
    }
    pca_say(out, INFO_ANSWER);
}

static void say_held(const PCAFrame* f) {
    Private_c* pr = Common_Get(now_private);
    char out[PC_ACCESS_SPEECH_MAX], name[64];
    InfoStr s;
    u16 equip = pr->equipment;
    int in_hand = 0;

    str_init(&s, out, sizeof(out));
    if (f->player != NULL) {
        in_hand = ((PLAYER_ACTOR*)f->player)->item_kind >= 0;
    }
    if (equip == EMPTY_NO) {
        str_add(&s, "No tool equipped.");
    } else {
        item_name(name, sizeof(name), equip);
        if (in_hand) {
            str_add(&s, "%s, in hand.", name);
        } else if (f->indoors) {
            str_add(&s, "%s equipped, put away indoors.", name);
        } else {
            str_add(&s, "%s equipped.", name);
        }
    }
    if (pr->cloth.item != EMPTY_NO) {
        item_name(name, sizeof(name), pr->cloth.item);
        str_add(&s, " Wearing %s.", name);
    }
    pca_say(out, INFO_ANSWER);
}

static void say_pockets(void) {
    Private_c* pr = Common_Get(now_private);
    char out[PC_ACCESS_SPEECH_MAX], name[64], to[64];
    InfoStr s;
    int used = 0, letters, n = 0;
    u8 done[mPr_POCKETS_SLOT_COUNT];

    memset(done, 0, sizeof(done));
    for (int i = 0; i < mPr_POCKETS_SLOT_COUNT; i++) {
        if (pr->inventory.pockets[i] != EMPTY_NO) {
            used++;
        }
    }
    letters = mMl_count_use_mail_space(pr->mail, mPr_INVENTORY_MAIL_COUNT);

    str_init(&s, out, sizeof(out));
    if (used == 0) {
        str_add(&s, "Pockets empty.");
    } else if (used == mPr_POCKETS_SLOT_COUNT) {
        str_add(&s, "Pockets full, %d items: ", used);
    } else {
        str_add(&s, "%d of %d pockets used: ", used, mPr_POCKETS_SLOT_COUNT);
    }

    for (int i = 0; i < mPr_POCKETS_SLOT_COUNT; i++) {
        u16 item = pr->inventory.pockets[i];
        int cond, count = 1;

        if (item == EMPTY_NO || done[i]) {
            continue;
        }
        cond = mPr_GET_ITEM_COND(pr->inventory.item_conditions, i);
        str_add(&s, "%s", n ? ", " : "");
        n++;
        if (cond == mPr_ITEM_COND_QUEST) {
            /* quest items are listed one by one with their recipient */
            u16 rcpt = EMPTY_NO;
            item_name(name, sizeof(name), item);
            if (!mQst_CheckFreeQuest(&pr->deliveries[i].base)) {
                rcpt = pr->deliveries[i].recipient.npc_id;
            } else {
                for (int k = 0; k < mPr_ERRAND_QUEST_NUM; k++) {
                    mQst_errand_c* e = &pr->errands[k];
                    if (e->base.quest_type == mQst_QUEST_TYPE_ERRAND && e->pockets_idx == i) {
                        rcpt = e->recipient.npc_id;
                        break;
                    }
                }
            }
            if (npc_id_valid(rcpt)) {
                npc_name(to, sizeof(to), rcpt);
                str_add(&s, "%s for %s", name, to);
            } else {
                str_add(&s, "%s, errand item", name);
            }
            done[i] = 1;
            continue;
        }
        /* group identical items with the same condition */
        for (int j = i + 1; j < mPr_POCKETS_SLOT_COUNT; j++) {
            if (!done[j] && pr->inventory.pockets[j] == item &&
                (int)mPr_GET_ITEM_COND(pr->inventory.item_conditions, j) == cond) {
                done[j] = 1;
                count++;
            }
        }
        done[i] = 1;
        if (cond == mPr_ITEM_COND_PRESENT) {
            snprintf(name, sizeof(name), "wrapped present");
        } else {
            item_name(name, sizeof(name), item);
        }
        if (count > 1) {
            str_add(&s, "%s x%d", name, count);
        } else {
            str_add(&s, "%s", name);
        }
    }
    if (used > 0) {
        str_add(&s, ".");
    }
    if (letters > 0) {
        str_add(&s, " %d %s.", letters, letters == 1 ? "letter" : "letters");
    } else if (pca_verbosity() >= 1) {
        str_add(&s, " No letters.");
    }
    pca_say(out, INFO_ANSWER);
}

static void say_villagers(const PCAFrame* f) {
    char out[PC_ACCESS_SPEECH_MAX], name[64];
    InfoStr s;
    int count = 0, n = 0;

    for (int i = 0; i < ANIMAL_NUM_MAX; i++) {
        if (!animal_free(&Save_Get(animals[i]))) {
            count++;
        }
    }
    str_init(&s, out, sizeof(out));
    if (count == 0) {
        str_add(&s, "No villagers.");
    } else {
        str_add(&s, "%d %s. ", count, count == 1 ? "villager" : "villagers");
        for (int i = 0; i < ANIMAL_NUM_MAX; i++) {
            if (animal_free(&Save_Get(animals[i]))) {
                continue;
            }
            villager_describe(&s, f, i, n == 0);
            n++;
        }
        str_add(&s, ".");
    }
    {
        /* the introductions step also needs Tortimer (ac_quest_errand.c_inc:81) */
        mQst_errand_c* job = first_job_errand();
        if (job != NULL && job->base.quest_kind == mQst_ERRAND_FIRSTJOB_INTRODUCTIONS && !mSC_check_ArbeitPlayer()) {
            /* he stands in the wishing well acre (fd_npc_land.c, mRF_BLOCKKIND_SHRINE) */
            int bx, bz;
            char acre[32];
            str_add(&s, " Tortimer, not met yet, near the wishing well");
            if (mFI_BlockKind2BkNum(&bx, &bz, mRF_BLOCKKIND_SHRINE)) {
                acre_label(bx, bz, acre, sizeof(acre));
                str_add(&s, " in %s", acre);
            }
            str_add(&s, ".");
        }
    }
    if (count > 0 && gyroid_needs_friend()) {
        str_add(&s, " Talk to one villager first: until then your gyroid can't save.");
    }
    if (pca_verbosity() >= 1 && !animal_free(&Save_Get(island).animal)) {
        npc_name(name, sizeof(name), Save_Get(island).animal.id.npc_id);
        str_add(&s, " Islander: %s.", name);
    }
    pca_say(out, INFO_ANSWER);
}

static void say_events(void) {
    char out[PC_ACCESS_SPEECH_MAX];
    InfoStr s;
    int n = 0;

    str_init(&s, out, sizeof(out));
    str_add(&s, "Today: ");
    for (int i = 0; i < NUM_EVENT_NAMES; i++) {
        if (!s_event_names[i].visitor && event_describe(&s, &s_event_names[i], n == 0)) {
            n++;
        }
    }
    if (n == 0) {
        s.len = 0;
        s.buf[0] = '\0';
        str_add(&s, "No events today");
    }
    str_add(&s, ". ");

    n = 0;
    {
        int mark = s.len;
        str_add(&s, "Visitors: ");
        for (int i = 0; i < NUM_EVENT_NAMES; i++) {
            if (s_event_names[i].visitor && event_describe(&s, &s_event_names[i], n == 0)) {
                n++;
            }
        }
        if (n == 0) {
            s.len = mark;
            s.buf[mark] = '\0';
            if (pca_verbosity() >= 1) {
                str_add(&s, "No visitors. ");
            }
        } else {
            str_add(&s, ". ");
        }
    }
    shop_summary(&s);
    turnip_summary(&s);
    pca_say(out, INFO_ANSWER);
}

static void say_mail(void) {
    char out[PC_ACCESS_SPEECH_MAX], who[64];
    InfoStr s;
    InfoMail ms;
    int queued;

    mail_stats(&ms);
    if (!ms.ok) {
        pca_say(no_house_yet() ? "No house yet, so no mailbox." : "You have no mailbox in this town.", INFO_ANSWER);
        return;
    }
    queued = mPO_count_mail(ms.house) - ms.total;
    str_init(&s, out, sizeof(out));
    if (ms.total == 0) {
        str_add(&s, "Mailbox empty.");
    } else {
        str_add(&s, "Mailbox: %d %s", ms.total, ms.total == 1 ? "letter" : "letters");
        if (ms.unread > 0) {
            str_add(&s, ", %d unread", ms.unread);
        } else {
            str_add(&s, ", all read");
        }
        if (ms.presents > 0) {
            str_add(&s, ", %d with %s", ms.presents, ms.presents == 1 ? "a present" : "presents");
        }
        str_add(&s, ".");
        if (ms.total >= HOME_MAILBOX_SIZE) {
            str_add(&s, " Mailbox full.");
        }
    }
    if (queued > 0) {
        str_add(&s, " %d more at the post office.", queued);
    }
    if (pca_verbosity() >= 2 && ms.unread > 0) {
        Mail_c* box = Save_Get(homes[ms.house]).mailbox;
        int n = 0;
        str_add(&s, " Unread from ");
        for (int i = 0; i < HOME_MAILBOX_SIZE; i++) {
            if (mMl_check_not_used_mail(&box[i]) || !mail_unread(&box[i])) {
                continue;
            }
            mail_sender(who, sizeof(who), &box[i]);
            str_add(&s, "%s%s", n ? ", " : "", who[0] ? who : "unknown");
            n++;
        }
        str_add(&s, ".");
    }
    pca_say(out, INFO_ANSWER);
}

static void say_museum(void) {
    int fossil = mMmd_CountDisplayedFossil();
    int art = mMmd_CountDisplayedArt();
    int insect = mMmd_CountDisplayedInsect();
    int fish = mMmd_CountDisplayedFish();
    int total = fossil + art + insect + fish;
    int max = mMmd_FOSSIL_NUM + mMmd_ART_NUM + mMmd_INSECT_NUM + mMmd_FISH_NUM;

    pca_sayf(INFO_ANSWER, "Museum: %d of %d fossils, %d of %d paintings, %d of %d insects, %d of %d fish. %d of %d total.",
             fossil, mMmd_FOSSIL_NUM, art, mMmd_ART_NUM, insect, mMmd_INSECT_NUM, fish, mMmd_FISH_NUM, total, max);
}

static void say_quests(void) {
    char out[PC_ACCESS_SPEECH_MAX];
    char list[PC_ACCESS_SPEECH_MAX];
    InfoStr s, l;
    int job, n;

    str_init(&s, out, sizeof(out));
    str_init(&l, list, sizeof(list));
    job = quest_first_job(&s);
    n = quest_favours(&l);
    if (n > 0) {
        str_add(&s, "%s%d %s: %s", job ? " " : "", n, n == 1 ? "favour" : "favours", list);
    } else if (!job) {
        str_add(&s, "No favours right now.");
    }
    pca_say(out, INFO_ANSWER);
}

/* ------------------------------------------------------------------------- */
/* Automatic announcements                                                   */
/* ------------------------------------------------------------------------- */

typedef struct {
    int island;     /* weather source is the island */
    int weather;    /* packed type/level */
    int rainbow;
    int unread;     /* -1: no mailbox */
    int shop_open;
    int ymd;        /* year << 16 | month << 8 | day */
    int hour;
} InfoState;

static int s_have_base = 0;
static InfoState s_base;
static int s_weather_cand = -1;
static u32 s_weather_since = 0;
/* A save is loaded and playing (cleared by title / player select, not by the
 * NES emulator), and whether the unread mail found at load is still to be told
 * (a sighted player sees the raised mailbox flag). */
static int s_session = 0;
static int s_load_mail_pending = 0;

static void read_state(const PCAFrame* f, InfoState* st) {
    lbRTC_time_c t = Common_Get(time.rtc_time);
    InfoMail ms;

    st->island = weather_island();
    st->weather = weather_packed();
    st->rainbow = rainbow_visible(f);
    mail_stats(&ms);
    st->unread = ms.ok ? ms.unread : -1;
    st->shop_open = shop_is_open(mSP_ShopOpen());
    st->ymd = ((int)t.year << 16) | ((int)t.month << 8) | (int)t.day;
    st->hour = t.hour;
}

void pca_info_init(void) {
    s_have_base = 0;
    s_weather_cand = -1;
    s_weather_since = 0;
    s_session = 0;
    s_load_mail_pending = 0;
    memset(&s_base, 0, sizeof(s_base));
}

/* X opens the town map only once Tom Nook has handed it over during the
 * part-time job (mSM_CHECK_OPEN_MAP needs map_flag); before that the press
 * does nothing at all, so say why. */
static void update_map_key(const PCAFrame* f) {
    /* the game's own press edges (keyboard, pad and test scripts alike) */
    if (f->game == NULL || !(f->game->pads[0].on.button & BUTTON_X) || !f->player_free || f->menu_open ||
        f->msg_open || Common_Get(map_flag) || mEv_CheckFirstIntro() || Save_Get(scene_no) == SCENE_COTTAGE_MY ||
        Save_Get(scene_no) == SCENE_COTTAGE_NPC) {
        return;
    }
    pca_sayf(INFO_ANSWER, "No town map yet; Tom Nook gives you one during your part-time job. Until then, the "
             "Town map board shows the town: it is in the tracker's %s.", pca_category_name(PCA_CAT_SIGN));
    pca_log("info: X without the town map");
}

void pca_info_update(const PCAFrame* f) {
    InfoState cur;
    InfoStr s;
    char msg[512], buf[96];
    int can;

    if (info_available(f)) {
        update_map_key(f);
    }
    if (!info_available(f)) {
        if (s_have_base) {
            pca_log("info: baseline cleared");
        }
        s_have_base = 0;
        /* back on the title / player select / new-player train: a new save
         * session starts next time (the NES emulator is not play class) */
        if (f->game_class == PCA_GAME_PLAY && !f->nes_active) {
            s_session = 0;
            s_load_mail_pending = 0;
        }
        return;
    }
    if (s_have_base && (f->frame % INFO_POLL_FRAMES) != 0) {
        return;
    }
    read_state(f, &cur);

    if (!s_have_base) {
        s_base = cur;
        s_have_base = 1;
        s_weather_cand = cur.weather;
        s_weather_since = f->frame;
        pca_log("info: baseline weather=%02x unread=%d shop=%d date=%06x hour=%d", cur.weather, cur.unread,
                cur.shop_open, cur.ymd, cur.hour);
        if (!s_session) {
            s_session = 1;
            s_load_mail_pending = cur.unread > 0;
        }
        return;
    }

    /* silent re-baselines */
    if (cur.island != s_base.island) {
        s_base.island = cur.island;
        s_base.weather = cur.weather;
        s_base.rainbow = cur.rainbow;
        s_weather_cand = cur.weather;
        s_weather_since = f->frame;
    }
    if (!f->indoors && cur.weather != s_weather_cand) {
        s_weather_cand = cur.weather;
        s_weather_since = f->frame;
    }
    if (cur.unread < s_base.unread || cur.unread < 0 || s_base.unread < 0) {
        s_base.unread = cur.unread; /* letters read, or no mailbox */
    }
    if (cur.unread <= 0) {
        s_load_mail_pending = 0;
    }

    can = f->player_free && !f->title_demo && !pca_ambient_paused();
    if (!can) {
        return;
    }

    str_init(&s, msg, sizeof(msg));
    if (cur.ymd != s_base.ymd) {
        lbRTC_time_c t = Common_Get(time.rtc_time);
        pca_fmt_date(buf, sizeof(buf), t.weekday, t.month, t.day, t.year);
        str_add(&s, "New day: %s. ", buf);
        pca_log("info: new day %06x -> %06x", s_base.ymd, cur.ymd);
        s_base.ymd = cur.ymd;
        s_base.hour = cur.hour;
    } else if (cur.hour != s_base.hour) {
        if (pca_verbosity() >= 2) {
            fmt_hour(buf, sizeof(buf), cur.hour);
            str_add(&s, "It's %s. ", buf);
        }
        pca_log("info: hour %d -> %d", s_base.hour, cur.hour);
        s_base.hour = cur.hour;
    }
    if (!f->indoors && s_weather_cand != s_base.weather &&
        f->frame - s_weather_since >= INFO_WEATHER_STABLE_FRAMES && !aWeather_ChangingWeather()) {
        /* intensity steps that read the same ("rain" -> "rain") stay silent */
        if (strcmp(weather_words(s_weather_cand), weather_words(s_base.weather)) != 0) {
            str_add(&s, "Weather now %s. ", weather_words(s_weather_cand));
        }
        pca_log("info: weather %02x -> %02x", s_base.weather, s_weather_cand);
        s_base.weather = s_weather_cand;
    }
    if (!f->indoors) {
        if (cur.rainbow && !s_base.rainbow) {
            str_add(&s, "A rainbow appeared over the waterfall. ");
            pca_log("info: rainbow");
        }
        s_base.rainbow = cur.rainbow;
    }
    if (cur.unread > s_base.unread && s_base.unread >= 0) {
        str_add(&s, "You've got mail: %d unread. ", cur.unread);
        pca_log("info: unread mail %d -> %d", s_base.unread, cur.unread);
        s_base.unread = cur.unread;
        s_load_mail_pending = 0;
    } else if (s_load_mail_pending) {
        str_add(&s, "%d unread %s in your mailbox. ", cur.unread, cur.unread == 1 ? "letter" : "letters");
        pca_log("info: unread mail at load %d", cur.unread);
        s_load_mail_pending = 0;
    }
    if (cur.shop_open != s_base.shop_open) {
        str_add(&s, "%s is now %s. ", shop_name(), cur.shop_open ? "open" : "closed");
        pca_log("info: shop open %d -> %d", s_base.shop_open, cur.shop_open);
        s_base.shop_open = cur.shop_open;
    }
    if (s.len > 0) {
        pca_say(msg, PCA_F_AMBIENT);
    }
}

/* ------------------------------------------------------------------------- */
/* Actions                                                                   */
/* ------------------------------------------------------------------------- */

int pca_info_action(int action, const PCAFrame* f) {
    switch (action) {
        case PCA_ACT_LOCATION:
        case PCA_ACT_COORDS:
            /* the world module answers these wherever it can; reaching here
             * means there is no place to name (outside play, loading) */
            pca_say("Not available here", INFO_ANSWER);
            return 1;
        case PCA_ACT_TIME:
        case PCA_ACT_MONEY:
        case PCA_ACT_HELD:
        case PCA_ACT_POCKETS:
        case PCA_ACT_VILLAGERS:
        case PCA_ACT_EVENTS:
        case PCA_ACT_MAIL:
        case PCA_ACT_MUSEUM:
        case PCA_ACT_QUESTS:
            break;
        default:
            return 0;
    }
    if (!info_available(f)) {
        pca_say("Not available here", INFO_ANSWER);
        return 1;
    }
    switch (action) {
        case PCA_ACT_TIME:
            say_time(f);
            break;
        case PCA_ACT_MONEY:
            say_money();
            break;
        case PCA_ACT_HELD:
            say_held(f);
            break;
        case PCA_ACT_POCKETS:
            say_pockets();
            break;
        case PCA_ACT_VILLAGERS:
            say_villagers(f);
            break;
        case PCA_ACT_EVENTS:
            say_events();
            break;
        case PCA_ACT_MAIL:
            say_mail();
            break;
        case PCA_ACT_MUSEUM:
            say_museum();
            break;
        case PCA_ACT_QUESTS:
            say_quests();
            break;
        default:
            break;
    }
    return 1;
}
