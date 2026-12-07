/* pc_access_mech.c - Gameplay mechanics that are visual-only (or rumble-only)
 * in the original: fishing (shadows relative to the bobber, nibble / bite cues,
 * bite assists), bug catching (net beacon, species, nervousness), bees,
 * mosquitoes, pitfalls, tree shaking and axes, money rocks, balloon presents,
 * snowmen and radio exercise. Indoors: furniture use (tap A), grab (hold A),
 * push, pull, turn and their "can't" buzzes, why a press did nothing (not
 * touching), picking up (B), where a dropped piece landed, sitting and lying
 * down, wallpaper and carpet changes, plus a one-time hint in the player's own
 * house (gaps.md G5). F1 help for the tool in hand or the current action is
 * registered with core.
 *
 * Everything is polled once per frame after the game frame (pc_access_core.c).
 * Fish run after the bobber inside a frame (actor part CONTROL after BG), so
 * the fish's bite flag (uki->gyo_command == 2) is visible here on the same
 * frame the fish sets it; the bite cue is the first thing this module does.
 *
 * Decomp hook (TARGET_PC only): fruit_set() in src/bg_item/bg_item_common.c_inc
 * calls pca_mech_on_fruit_set() with exactly what fell from a tree or balloon.
 */
#include "pc_access_internal.h"
#include "pc_settings.h"
#include "pc_keybindings.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <dolphin/pad.h>

#include "game.h"
#include "m_play.h"
#include "m_actor.h"
#include "m_lib.h"
#include "m_player.h"
#include "m_player_lib.h"
#include "m_common_data.h"
#include "m_name_table.h"
#include "m_field_info.h"
#include "m_field_make.h"
#include "m_random_field_h.h"
#include "m_event.h"
#include "m_private.h"
#include "m_room_type.h"
#include "m_collision_bg.h"
#include "m_scene_table.h"
#include "m_submenu.h"
#include "m_demo.h"
#include "m_mail.h"
#include "sys_math.h"
#include "ac_my_room.h"
#include "ac_my_indoor.h"
#include "ac_uki.h"
#include "ac_gyoei.h"
#include "ac_insect_h.h"
#include "ac_bee.h"
#include "ac_fuusen.h"
#include "ac_snowman.h"
#include "bg_item.h"
#include "bg_item_h.h"

extern int aMR_RadioBgmNow(void); /* src/actor/ac_my_room.c:2232 (read-only BGM check) */

/* Hook entry point (declared extern at the hook site). */
void pca_mech_on_fruit_set(u16 item, int ut_x, int ut_z, int count);

#define UNIT_F 40.0f

/* ------------------------------------------------------------------------- */
/* Mirrors of file-local enums                                               */
/* ------------------------------------------------------------------------- */

/* src/actor/ac_uki.c:13 */
enum {
    UKI_PROC_CARRY, UKI_PROC_READY, UKI_PROC_AIR, UKI_PROC_CAST, UKI_PROC_WAIT, UKI_PROC_HIT,
    UKI_PROC_TOUCH, UKI_PROC_BITE, UKI_PROC_CATCH, UKI_PROC_GET, UKI_PROC_FORCE
};

/* Fish ESCAPE action: aGTT_ACTION_ESCAPE (src/actor/ac_gyo_test.c:7) and
 * aGKK_ACTION_ESCAPE (src/actor/ac_gyo_kaseki.c:7). */
enum { GTT_ACTION_ESCAPE = 2, GKK_ACTION_ESCAPE = 6 };

/* src/actor/ac_bee.c:11 */
enum { BEE_ACT_APPEAR, BEE_ACT_FLY, BEE_ACT_CAUGHT, BEE_ACT_ATTACK_WAIT, BEE_ACT_ATTACK, BEE_ACT_DISAPPEAR };

/* src/actor/ac_ins_ka.c:8 (mosquito) */
enum { KA_ACT_AVOID, KA_ACT_LET_ESCAPE, KA_ACT_FLY, KA_ACT_SEARCH, KA_ACT_ATTACK_WAIT, KA_ACT_ATTACK };

/* insect type -> behaviour program, src/actor/ac_insect_data.c_inc:538 */
static const u8 s_ins_program[aINS_INSECT_TYPE_NUM + 1] = {
    aINS_PROGRAM_CHOU,   aINS_PROGRAM_CHOU,   aINS_PROGRAM_CHOU,   aINS_PROGRAM_CHOU,   /* 0-3 butterflies */
    aINS_PROGRAM_SEMI,   aINS_PROGRAM_SEMI,   aINS_PROGRAM_SEMI,   aINS_PROGRAM_SEMI,   /* 4-7 cicadas */
    aINS_PROGRAM_SEMI,                                                                  /* 8 bee */
    aINS_PROGRAM_TONBO,  aINS_PROGRAM_TONBO,  aINS_PROGRAM_TONBO,  aINS_PROGRAM_TONBO,  /* 9-12 dragonflies */
    aINS_PROGRAM_BATTA,  aINS_PROGRAM_BATTA,  aINS_PROGRAM_BATTA,  aINS_PROGRAM_BATTA,  /* 13-16 */
    aINS_PROGRAM_BATTA,  aINS_PROGRAM_BATTA,                                            /* 17-18 */
    aINS_PROGRAM_KABUTO, aINS_PROGRAM_KABUTO, aINS_PROGRAM_KABUTO, aINS_PROGRAM_KABUTO, /* 19-22 beetles */
    aINS_PROGRAM_KABUTO,                                                                /* 23 */
    aINS_PROGRAM_TENTOU, aINS_PROGRAM_TENTOU, aINS_PROGRAM_TENTOU,                      /* 24-26 */
    aINS_PROGRAM_HOTARU, aINS_PROGRAM_GOKI,                                             /* 27-28 */
    aINS_PROGRAM_KABUTO, aINS_PROGRAM_KABUTO, aINS_PROGRAM_KABUTO,                      /* 29-31 */
    aINS_PROGRAM_TENTOU, aINS_PROGRAM_KERA,   aINS_PROGRAM_AMENBO, aINS_PROGRAM_MINO,   /* 32-35 */
    aINS_PROGRAM_DANGO,  aINS_PROGRAM_MINO,   aINS_PROGRAM_DANGO,  aINS_PROGRAM_KA,     /* 36-39 */
    aINS_PROGRAM_HITODAMA,                                                              /* 40 spirit */
};

/* Shadow size words, index aGYO_SIZE_* */
static const char* const s_size_names[aGYO_SIZE_NUM] = {
    "Tiny", "Very small", "Small", "Medium", "Large", "Very large", "Huge", "Enormous",
};

/* ------------------------------------------------------------------------- */
/* State                                                                     */
/* ------------------------------------------------------------------------- */

typedef struct {
    int active;           /* a bobber exists */
    int prev_status;
    int prev_gyo_command;
    int prev_touched;
    int bite_cued;        /* bite cue played for the current bite */
    int hooked;           /* A registered during the current bite */
    int window_done;      /* assist 1 applied */
    int autohook_done;    /* assist 2 applied */
    int nibbles;          /* nibbles during this cast */
    int interest;        /* a fish was approaching last frame */
    Uint32 quiet_until;   /* ticks until which "swam away" stays quiet (after a loss) */
} MechFish;

#define DROP_Q 8

typedef struct {
    u16 item;
    int ut_x, ut_z, count;
} MechDrop;

/* A change to the pockets, clothes or letters made outside menus (gifts_update). */
enum { GIFT_GOT, GIFT_SWAP, GIFT_CLOTH, GIFT_LETTER };

typedef struct {
    u8 kind;
    u8 trick;             /* a Halloween trick (the trick demo order / the prank pose) */
    u8 present;           /* wrapped (mPr_ITEM_COND_PRESENT): what is inside stays hidden */
    u8 omikuji;           /* letter: Katrina's fortune slip */
    u16 old_item, item;
    Uint32 ticks;
    Uint32 since;         /* pages shown from here on count as naming it */
} MechGiftEv;

#define GIFT_Q 8

/* Pockets, clothes and letters outside menus (gifts, rewards, tricks). */
typedef struct {
    int valid;
    const void* priv;     /* the Private_c the snapshot belongs to */
    u16 pockets[mPr_POCKETS_SLOT_COUNT];
    u16 cloth, cloth_idx;
    u16 equip;
    u8 mail_used[mPr_INVENTORY_MAIL_COUNT];
    Uint32 quiet_until;   /* a change just after a menu closed is the menu's */
    Uint32 settle;        /* last change, or last frame a message, choice or menu was up */
    int n;
    MechGiftEv ev[GIFT_Q];
} MechGifts;

#define DLG_RING 8
#define NAMED_RING 8

typedef struct {
    int prev_idx;

    /* fishing: facing at the last cast; F asked for the cast hint; species hooked */
    s16 cast_yaw;
    int cast_yaw_valid;
    int cast_hint_pending;
    int hooked_type;      /* aGYO_TYPE_* of the fish hooked on this cast, -1 none */

    /* bugs */
    int bug_key[aINS_ACTOR_NUM];        /* type + 1 of each slot last frame (0 = empty) */
    int bug_announced[aINS_ACTOR_NUM];  /* species spoken for this slot */
    int bug_catchable[aINS_ACTOR_NUM];
    int mosq_state[aINS_ACTOR_NUM];     /* 1 "nearby" spoken, 2 "on you" spoken */
    int mosq_prev_action[aINS_ACTOR_NUM];
    int bug_side_warned[aINS_ACTOR_NUM];/* "wrong side" spoken for this slot */
    Uint32 side_next;                   /* rate limit for "wrong side" */
    Uint32 mosq_next;                   /* rate limit for the mosquito alarm */
    int bug_target;
    Uint32 bug_next_beacon;
    int pat_slot;
    float pat_ref;
    Uint32 pat_ref_ticks;
    Uint32 slowdown_next;
    int slowdown_level;   /* 0 quiet, 1 "slow down" said, 2 "stop" said (until slowdown_next) */
    int slowdown_tip_given;
    Uint32 bug_said_ticks;              /* in-range line spoken: warnings soon after queue behind it */
    int bug_shake_warned[aINS_ACTOR_NUM];/* "one more step touches the trunk" spoken this approach */
    Uint32 net_miss_ticks;              /* "Missed" spoken */

    /* shovel */
    int knock_ux, knock_uz;   /* player unit when the shovel bounced */
    int knock_frames;         /* frames left to notice the knockback crossing a unit */
    int hole_ux, hole_uz;     /* hole of the last dig-up: the show pose turns the player */
    int hole_pending;
    int putin_ux, putin_uz;   /* hole being filled with an item (Bury / Plant) */
    u16 putin_item;
    u16 putin_hole;           /* the hole's FG (a shining spot grows a money tree) */
    int putin_pending;

    /* planting or dropping from the pockets: the 3x3 round the player (outdoors the field,
     * in a player room the floor and what stands on furniture) */
    u16 plant_snap[9];
    u16 plant_snap1[9];
    int plant_cx, plant_cz;
    int plant_indoors;
    int plant_snap_valid;
    Uint32 plant_watch_until;

    /* units whose content mech just named: the facing reader skips them (pca_mech_unit_named) */
    int named_ux[NAMED_RING], named_uz[NAMED_RING];
    Uint32 named_until[NAMED_RING];
    int named_next;

    /* gifts and tricks */
    MechGifts gifts;
    char dlg_ring[DLG_RING][256];       /* recent dialogue pages: did they name the item? */
    Uint32 dlg_ticks[DLG_RING];
    int dlg_next;
    int conv_open;                      /* a message window was up last frame */
    Uint32 conv_start;                  /* ticks the last one opened, 0 none yet */

    /* equipment outside menus (PC D-pad tool keys) */
    int equip_valid;
    u16 prev_equip;
    Uint32 equip_quiet_until;
    int dpad_kind;            /* 1 put away, 2 switch: pressed, not answered yet */
    int dpad_frames;

    /* bees */
    int bee_present;
    int bee_swing_said;
    Uint32 bee_next_beacon;

    /* pitfall */
    int pit_step;
    int pit_half_said;

    /* tree shake */
    int shake_active;
    u16 shake_item;
    int shake_ux, shake_uz;
    int shake_drop_seen;
    int shake_bees;

    /* axe */
    int chop_ux, chop_uz, chop_n;
    int chop_total;       /* hits a fresh tree of this stage needs */
    Uint32 chop_ticks;
    int chop_drop_seen;

    /* money rocks */
    int mr_active[bIT_TEN_COIN_NUM];
    int mr_hits[bIT_TEN_COIN_NUM];
    u32 mr_total[bIT_TEN_COIN_NUM];

    /* balloon */
    int bal_present;
    int bal_announced;
    int bal_action;
    Uint32 bal_escape_ticks;
    int bal_present_dropped;
    Uint32 bal_next_beacon;

    /* snowman */
    int snow_band;
    int snow_pct;
    Uint32 snow_said;     /* ticks of the last snowman feedback */

    /* radio exercise */
    int aero_prompted;
    int aero_cmd;

    /* fruit_set hook queue */
    MechDrop drops[DROP_Q];
    int drop_count;
} MechState;

static MechFish s_fish;
static MechState S;
static int s_rumble_on = 0;

/* ------------------------------------------------------------------------- */
/* Helpers                                                                   */
/* ------------------------------------------------------------------------- */

/* First fully constructed, live actor with this profile in a part. */
static ACTOR* find_actor(GAME_PLAY* play, s16 profile, int part) {
    ACTOR* a;
    int guard = 0;

    if (play == NULL || part < 0 || part >= ACTOR_PART_NUM) {
        return NULL;
    }
    for (a = play->actor_info.list[part].actor; a != NULL && guard < 256; a = a->next_actor, guard++) {
        if (a->id == profile && a->ct_proc == NULL && a->mv_proc != NULL) {
            return a;
        }
    }
    return NULL;
}

/* Is `x` a live actor of the given part? (validates pointers kept by the game) */
static int actor_in_part(GAME_PLAY* play, const ACTOR* x, int part) {
    ACTOR* a;
    int guard = 0;

    if (play == NULL || x == NULL) {
        return 0;
    }
    for (a = play->actor_info.list[part].actor; a != NULL && guard < 256; a = a->next_actor, guard++) {
        if (a == x) {
            return a->ct_proc == NULL && a->mv_proc != NULL;
        }
    }
    return 0;
}

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Stereo pan for a world x relative to the player. */
static float pan_for_x(const PCAFrame* f, float x) {
    return clampf((x - f->px) / UNIT_F / 3.0f, -1.0f, 1.0f);
}

/* "3 north, 2 east" from the player's tile to a world position. */
static void offset_to_pos(const PCAFrame* f, float x, float z, char* out, int size) {
    int ux = (int)(x / UNIT_F);
    int uz = (int)(z / UNIT_F);

    pca_describe_offset(ux - f->ux, uz - f->uz, out, size);
    if (out[0] == '\0') {
        snprintf(out, size, "here");
    }
}

static void offset_to_unit(const PCAFrame* f, int ux, int uz, char* out, int size) {
    pca_describe_offset(ux - f->ux, uz - f->uz, out, size);
    if (out[0] == '\0') {
        snprintf(out, size, "here");
    }
}

static void capitalize(char* s) {
    if (s && s[0] >= 'a' && s[0] <= 'z') {
        s[0] = (char)(s[0] - 'a' + 'A');
    }
}

/* Spoken name of a keyboard binding ("Space"), from keybindings.ini. */
static const char* key_name(PCInputCode code) {
    const char* name;

    if (code & PC_INPUT_MOUSE_BIT) {
        switch (code & 0xFF) {
            case SDL_BUTTON_LEFT: return "left click";
            case SDL_BUTTON_RIGHT: return "right click";
            case SDL_BUTTON_MIDDLE: return "middle click";
            default: return "a mouse button";
        }
    }
    if (code <= 0 || code >= SDL_NUM_SCANCODES) {
        return "the unbound key";
    }
    name = SDL_GetScancodeName((SDL_Scancode)code);
    return (name != NULL && name[0] != '\0') ? name : "the unbound key";
}

/* The A button's key ("Space" with the default bindings). */
static const char* a_key(void) {
    return key_name(g_pc_keybindings.a);
}

/* Right Shift slow walk (pc_access_core.c filter) works only when Right Shift
 * is not bound to a game button. Every PCKeybindings field is a PCInputCode. */
static int slow_walk_available(void) {
    const PCInputCode* codes = (const PCInputCode*)&g_pc_keybindings;
    int n = (int)(sizeof(g_pc_keybindings) / sizeof(PCInputCode));

    for (int i = 0; i < n; i++) {
        if (codes[i] == SDL_SCANCODE_RSHIFT) {
            return 0;
        }
    }
    return 1;
}

/* Compass word for a yaw (0 = south, 0x4000 = east, 0x8000 = north). */
static const char* compass8(s16 yaw) {
    static const char* const names[8] = {
        "south", "south-east", "east", "north-east", "north", "north-west", "west", "south-west",
    };
    return names[((u16)(yaw + 0x1000)) >> 13];
}

/* Yaw from (x0,z0) toward (x1,z1), game convention. */
static s16 yaw_to(float x0, float z0, float x1, float z1) {
    /* through int: a float of exactly 32768 does not fit an s16 */
    return (s16)(int)(atan2f(x1 - x0, z1 - z0) * (32768.0f / 3.14159265f));
}

/* Naive English plural for item names ("cherry" -> "cherries"). */
static void pluralize(char* out, int size, const char* name) {
    int n = (int)strlen(name);
    char last = n > 0 ? name[n - 1] : '\0';
    char prev = n > 1 ? name[n - 2] : '\0';

    if (n == 0) {
        snprintf(out, size, "items");
    } else if (last == 'y' && prev != 'a' && prev != 'e' && prev != 'o' && prev != 'u') {
        snprintf(out, size, "%.*sies", n - 1, name);
    } else if (last == 's' || last == 'x' || (last == 'h' && (prev == 'c' || prev == 's'))) {
        snprintf(out, size, "%ses", name);
    } else {
        snprintf(out, size, "%ss", name);
    }
}

static int equipped_item(void) {
    Private_c* priv = Common_Get(now_private);
    return priv != NULL ? priv->equipment : EMPTY_NO;
}

static int net_equipped(void) {
    int e = equipped_item();
    return e == ITM_NET || e == ITM_GOLDEN_NET;
}

static int money_luck(void) {
    Private_c* priv = Common_Get(now_private);
    return priv != NULL && priv->destiny.type == mPr_DESTINY_MONEY_LUCK;
}

/* Bells in one money bag item, 0 if not money. */
static u32 money_value(u16 item) {
    switch (item) {
        case ITM_MONEY_100: return 100;
        case ITM_MONEY_1000: return 1000;
        case ITM_MONEY_10000: return 10000;
        case ITM_MONEY_30000: return 30000;
        default: return 0;
    }
}

static bg_item_common_c* bg_common(void) {
    bIT_Clip_c* clip = Common_Get(clip).bg_item_clip;
    return clip != NULL ? clip->bg_item_common_p : NULL;
}

/* Mech named what is on this unit ("Placed classic chair 1 north", "Buried a fossil"): for a
 * few seconds the facing reader leaves that unit alone (pca_mech_unit_named). */
static void named_unit(int ux, int uz) {
    int i = S.named_next % NAMED_RING;

    S.named_ux[i] = ux;
    S.named_uz[i] = uz;
    S.named_until[i] = g_pca.ticks + 3000;
    if (S.named_until[i] == 0) {
        S.named_until[i] = 1;
    }
    S.named_next = (i + 1) % NAMED_RING;
}

int pca_mech_unit_named(int ux, int uz) {
    for (int i = 0; i < NAMED_RING; i++) {
        if (S.named_until[i] != 0 && S.named_ux[i] == ux && S.named_uz[i] == uz &&
            (Sint32)(g_pca.ticks - S.named_until[i]) < 0) {
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Fishing                                                                   */
/* ------------------------------------------------------------------------- */

static void fish_reset(void) {
    memset(&s_fish, 0, sizeof(s_fish));
}

/* Shadows that never move or bite (whale, offing): kaseki WAIT_MONSTER uses none_proc1. */
static int fish_unreachable(const aGYO_CTRL_ACTOR* c) {
    return c->size_type == aGYO_SIZE_WHALE || (uintptr_t)c->act_proc == (uintptr_t)&none_proc1;
}

/* The fish slot behind uki->child_actor, validated against the controller. */
static aGYO_CTRL_ACTOR* fish_from_child(GYOEI_ACTOR* gy, ACTOR* child) {
    if (gy == NULL || child == NULL) {
        return NULL;
    }
    for (int i = 0; i < aGYO_MAX_GYOEI; i++) {
        if ((ACTOR*)&gy->ctrl[i] == child && gy->ctrl[i].exist) {
            return &gy->ctrl[i];
        }
    }
    return NULL;
}

/* Is the fish in its ESCAPE action? Kaseki-program fish (ac_gyoei_clip.c_inc:104)
 * use a different action enum; salmon may run either program. */
static int fish_escaping(const aGYO_CTRL_ACTOR* c) {
    switch (c->gyo_type) {
        case aGYO_TYPE_COELACANTH:
        case aGYO_TYPE_JELLYFISH:
        case aGYO_TYPE_SEA_BASS:
        case aGYO_TYPE_RED_SNAPPER:
        case aGYO_TYPE_BARRED_KNIFEJAW:
        case aGYO_TYPE_WHALE:
            return c->action == GKK_ACTION_ESCAPE;
        case aGYO_TYPE_SALMON:
            return c->action == GTT_ACTION_ESCAPE || c->action == GKK_ACTION_ESCAPE;
        default:
            return c->action == GTT_ACTION_ESCAPE;
    }
}

/* Index of the fish currently going for the bobber, -1 if none. */
static int fish_interest_slot(GYOEI_ACTOR* gy) {
    if (gy == NULL) {
        return -1;
    }
    for (int i = 0; i < aGYO_MAX_GYOEI; i++) {
        const aGYO_CTRL_ACTOR* c = &gy->ctrl[i];
        if (c->exist && c->draw_type == aGYO_DRAW_TYPE_GYOEI && (c->gyo_flags & 2)) {
            return i;
        }
    }
    return -1;
}

/* Tile count rounded to halves: "2", "1.5", "0.5". */
static void fmt_tiles(char* out, int size, float v) {
    int halves = (int)(v * 2.0f + 0.5f);
    if (halves % 2 == 0) {
        snprintf(out, size, "%d", halves / 2);
    } else {
        snprintf(out, size, "%d.5", halves / 2);
    }
}

/* Search area class per fish type: gyoei_type[].search_area (src/actor/ac_gyoei_type.c_inc). */
static const u8 s_fish_search[aGYO_TYPE_EXTENDED_NUM] = {
    3, 3, 2, 2, 3, 3, 2, 1, 4, 2, /* crucian carp .. giant catfish */
    2, 2, 3, 3, 2, 3, 3, 2, 1, 1, /* giant snakehead .. large char */
    2, 1, 2, 2, 4, 3, 1, 2, 2, 2, /* rainbow trout .. guppy */
    2, 2, 4, 4, 2, 2, 3, 2, 2, 1, /* pop-eyed goldfish .. arapaima */
    1, 1, 2, 2, 2,                /* whale, can, boot, tire, salmon (2nd program) */
};
/* aGYO_search_area / aGYO_search_angle by rod (ac_gyo_test.c:50-58, same in ac_gyo_kaseki.c) */
static const float s_search_dist[5] = { 40.0f, 40.0f, 40.0f, 50.0f, 60.0f };
static const float s_search_deg[2][5] = {
    { 3.0f, 7.0f, 30.0f, 50.0f, 180.0f },
    { 7.5f, 15.0f, 40.0f, 60.0f, 180.0f },
};

enum { FS_SEES, FS_FAR, FS_SIDE, FS_AWAY };

/* Would this fish notice a bobber at (bx, by, bz)? aGTT_search_Uki (ac_gyo_test.c:333-338):
 * 3D distance under its search area (1 to 1.5 tiles), |dy| < 10 and the bobber inside the
 * cone round its nose (7 to 50 degrees by species). *any_dir: it looks all round. */
static int fish_sight(const aGYO_CTRL_ACTOR* c, float bx, float by, float bz, int* any_dir) {
    const ACTOR* fa = &c->tools_class.actor_class;
    int area = (c->gyo_type >= 0 && c->gyo_type < aGYO_TYPE_EXTENDED_NUM) ? s_fish_search[c->gyo_type] : 2;
    int rod = equipped_item() == ITM_GOLDEN_ROD;
    float dx = bx - fa->world.position.x;
    float dy = by - fa->world.position.y;
    float dz = bz - fa->world.position.z;
    int cone = (int)(s_search_deg[rod][area] * (65536.0f / 360.0f));
    s16 diff = (s16)(yaw_to(fa->world.position.x, fa->world.position.z, bx, bz) - fa->shape_info.rotation.y);
    int in_cone = diff > -cone && diff < cone;
    int in_range = sqrtf(dx * dx + dy * dy + dz * dz) < s_search_dist[area] && fabsf(dy) < 10.0f;

    *any_dir = area == 4;
    if (in_cone) {
        return in_range ? FS_SEES : FS_FAR;
    }
    return in_range ? FS_SIDE : FS_AWAY;
}

/* One shadow relative to a point in compass terms (camera north), in half tiles:
 * "Large shadow, 1.5 north, 2 west of the bobber, facing it, in range". ref names the
 * point. splash: 1 the bobber just landed there (a scare is claimed only when the fish
 * really fled: at < 60 FPS the bobber can clear hit_water_flag before the fish sees it),
 * 2 a cast would land there (ac_gyo_test.c:323: flees within 17 / 22 units). */
static void fish_line(const aGYO_CTRL_ACTOR* c, float rx, float ry, float rz, int splash, const char* ref,
                      char* out, int size) {
    const ACTOR* fa = &c->tools_class.actor_class;
    float dx = fa->world.position.x - rx;
    float dz = fa->world.position.z - rz;
    float dy = fa->world.position.y - ry;
    float ns = dz / UNIT_F; /* +south */
    float ew = dx / UNIT_F; /* +east */
    int has_ns = fabsf(ns) >= 0.25f;
    int has_ew = fabsf(ew) >= 0.25f;
    float escape = (c->size_type <= aGYO_SIZE_XS) ? 17.0f : 22.0f;
    char ns_txt[16], ew_txt[16], name[64], spot[96], face[48], scare[48];

    fmt_tiles(ns_txt, sizeof(ns_txt), fabsf(ns));
    fmt_tiles(ew_txt, sizeof(ew_txt), fabsf(ew));
    if (has_ns && has_ew) {
        snprintf(spot, sizeof(spot), "%s %s, %s %s of %s", ns_txt, ns < 0 ? "north" : "south", ew_txt,
                 ew < 0 ? "west" : "east", ref);
    } else if (has_ns) {
        snprintf(spot, sizeof(spot), "%s %s of %s", ns_txt, ns < 0 ? "north" : "south", ref);
    } else if (has_ew) {
        snprintf(spot, sizeof(spot), "%s %s of %s", ew_txt, ew < 0 ? "west" : "east", ref);
    } else {
        snprintf(spot, sizeof(spot), "right at %s", ref);
    }

    scare[0] = '\0';
    if (sqrtf(dx * dx + dz * dz + dy * dy) < escape) {
        if (splash == 2) {
            snprintf(scare, sizeof(scare), ". Too close, the splash would scare it");
        } else if (splash == 1 && fish_escaping(c)) {
            snprintf(scare, sizeof(scare), ". Too close, the splash scared it");
        }
    }

    /* the verdict of the game's own notice test, not just the nose direction */
    face[0] = '\0';
    if ((has_ns || has_ew) && !scare[0]) {
        int any = 0;
        const char* nose = compass8(fa->shape_info.rotation.y);

        switch (fish_sight(c, rx, ry, rz, &any)) {
            case FS_SEES:
                snprintf(face, sizeof(face), any ? ", in range" : ", facing it, in range");
                break;
            case FS_FAR:
                snprintf(face, sizeof(face), any ? ", too far to notice it" : ", facing it but too far");
                break;
            case FS_SIDE:
                snprintf(face, sizeof(face), ", close but facing %s", nose);
                break;
            default:
                snprintf(face, sizeof(face), ", facing %s", nose);
                break;
        }
    }

    snprintf(name, sizeof(name), "%s shadow", c->size_type >= 0 && c->size_type < aGYO_SIZE_NUM
                                                  ? s_size_names[c->size_type]
                                                  : "Fish");
    if (g_pc_settings.access_spoilers && c->gyo_type >= 0 && c->gyo_type < aGYO_TYPE_NUM) {
        char species[48];
        pca_text_item_name(species, sizeof(species), (u16)(ITM_FISH_START + c->gyo_type));
        if (species[0]) {
            int k = (int)strlen(name);
            snprintf(name + k, sizeof(name) - k, " (%s)", species);
        }
    }
    snprintf(out, size, "%s, %s%s%s", name, spot, face, scare);
}

/* Describes every shadow relative to the bobber (fish_line). Returns count. */
static int fish_describe(const PCAFrame* f, const UKI_ACTOR* uki, GYOEI_ACTOR* gy, int landing, char* out,
                         int size) {
    const ACTOR* ua = &uki->actor_class;
    float bx = ua->world.position.x;
    float bz = ua->world.position.z;
    int n = 0, count = 0, far = 0;

    (void)f;
    out[0] = '\0';
    for (int i = 0; gy != NULL && i < aGYO_MAX_GYOEI; i++) {
        const aGYO_CTRL_ACTOR* c = &gy->ctrl[i];
        const ACTOR* fa = &c->tools_class.actor_class;
        float dx, dz;
        char line[256];

        if (!c->exist || c->draw_type != aGYO_DRAW_TYPE_GYOEI) {
            continue;
        }
        if (fish_unreachable(c)) {
            far++;
            continue;
        }
        dx = fa->world.position.x - bx;
        dz = fa->world.position.z - bz;
        if (dx * dx + dz * dz > (10.0f * UNIT_F) * (10.0f * UNIT_F)) {
            far++;
            continue;
        }
        fish_line(c, bx, ua->world.position.y, bz, landing ? 1 : 0, "the bobber", line, sizeof(line));
        n += snprintf(out + n, size - n, "%s%s", count ? ". " : "", line);
        if (n >= size) {
            n = size - 1;
        }
        count++;
    }

    if (count == 0) {
        n = snprintf(out, size, "No fish shadows near the bobber");
    }
    if (far > 0 && pca_verbosity() >= 2 && n < size) {
        snprintf(out + n, size - n, ". %d distant shadow%s out of reach", far, far > 1 ? "s" : "");
    }
    return count;
}

static int rod_equipped(void) {
    int e = equipped_item();
    return e == ITM_ROD || e == ITM_GOLDEN_ROD;
}

/* The game's cast test (m_player_main_ready_rod.c_inc:69-117), read-only: 5 probes
 * round the point 100 units ahead must be water with no moving platform and less than
 * 60 units above the player. 1 with the landing point if a cast lands. */
static int cast_landing(float x, float y, float z, s16 yaw, xyz_t* land) {
    static const float add_x[5] = { 0.0f, -10.0f, 10.0f, -10.0f, 10.0f };
    static const float add_z[5] = { 0.0f, 10.0f, 10.0f, -10.0f, -10.0f };
    xyz_t pos;

    pos.x = x + sin_s(yaw) * 100.0f;
    pos.y = 0.0f;
    pos.z = z + cos_s(yaw) * 100.0f;
    for (int i = 0; i < 5; i++) {
        xyz_t w = pos;
        f32 move_h;

        w.x += add_x[i];
        w.z += add_z[i];
        if (mCoBG_GetMoveBgHeight(&move_h, &w) != -1 ||
            !mCoBG_CheckWaterAttribute(mCoBG_Wpos2BgAttribute_Original(w)) ||
            mCoBG_GetWaterHeight_File(w, __FILE__, __LINE__) - y >= 60.0f) {
            return 0;
        }
    }
    pos.y = mCoBG_GetWaterHeight_File(pos, __FILE__, __LINE__);
    if (pos.y - y >= 60.0f) {
        return 0;
    }
    *land = pos;
    return 1;
}

/* Any water unit within r units of a world point (is the player fishing at all?). */
static int water_near(float x, float z, int r) {
    int cx = (int)(x / UNIT_F);
    int cz = (int)(z / UNIT_F);

    for (int uz = cz - r; uz <= cz + r; uz++) {
        for (int ux = cx - r; ux <= cx + r; ux++) {
            xyz_t w;

            if (ux < 0 || uz < 0) {
                continue;
            }
            w.x = ux * UNIT_F + UNIT_F / 2.0f;
            w.y = 0.0f;
            w.z = uz * UNIT_F + UNIT_F / 2.0f;
            if (mCoBG_CheckWaterAttribute(mCoBG_Wpos2BgAttribute_Original(w))) {
                return 1;
            }
        }
    }
    return 0;
}

static int cast_predict(GAME_PLAY* play, float x, float y, float z, s16 yaw, char* out, int size) {
    GYOEI_ACTOR* gy = (GYOEI_ACTOR*)find_actor(play, mAc_PROFILE_GYOEI, ACTOR_PART_CONTROL);
    const aGYO_CTRL_ACTOR* best = NULL;
    float best_d = (4.0f * UNIT_F) * (4.0f * UNIT_F);
    char water[48], line[256];
    xyz_t land;
    int any = 0;

    out[0] = '\0';
    if (!cast_landing(x, y, z, yaw, &land)) {
        snprintf(out, size, "Cast misses, no water 2 and a half tiles ahead");
        return PCA_CAST_DRY;
    }
    pca_world_terrain_name((int)(land.x / UNIT_F), (int)(land.z / UNIT_F), water, sizeof(water));
    for (int i = 0; gy != NULL && i < aGYO_MAX_GYOEI; i++) {
        const aGYO_CTRL_ACTOR* c = &gy->ctrl[i];
        const ACTOR* fa = &c->tools_class.actor_class;
        float dx = fa->world.position.x - land.x;
        float dz = fa->world.position.z - land.z;

        if (c->exist && c->draw_type == aGYO_DRAW_TYPE_GYOEI && !fish_unreachable(c) && dx * dx + dz * dz < best_d) {
            best_d = dx * dx + dz * dz;
            best = c;
        }
    }
    if (best == NULL) {
        snprintf(out, size, "Cast lands in the %s", water[0] ? water : "water");
        return PCA_CAST_WATER;
    }
    fish_line(best, land.x, land.y, land.z, 2, "where it lands", line, sizeof(line));
    snprintf(out, size, "Cast lands in the %s. %s", water[0] ? water : "water", line);
    {
        const xyz_t* fp = &best->tools_class.actor_class.world.position;
        float dx = fp->x - land.x, dy = fp->y - land.y, dz = fp->z - land.z;

        if (sqrtf(dx * dx + dy * dy + dz * dz) < ((best->size_type <= aGYO_SIZE_XS) ? 17.0f : 22.0f)) {
            return PCA_CAST_SCARE;
        }
    }
    return fish_sight(best, land.x, land.y, land.z, &any) == FS_SEES ? PCA_CAST_SEEN : PCA_CAST_UNSEEN;
}

int pca_mech_cast_predict(float x, float y, float z, s16 yaw, char* out, int size) {
    char tmp[320];

    if (out == NULL || size <= 0) {
        out = tmp;
        size = (int)sizeof(tmp);
    }
    out[0] = '\0';
    if (g_pca.game_class != PCA_GAME_PLAY || g_pca.play == NULL || g_pca.indoors || gamePT == NULL ||
        (GAME*)g_pca.play != gamePT) {
        return PCA_CAST_NONE;
    }
    return cast_predict(g_pca.play, x, y, z, yaw, out, size);
}

/* F with a rod out and no line in the water: after the world module names the faced
 * tile, say where a cast from here lands (F checks the next tile, the cast a point 2.5
 * tiles ahead). Quiet far from water. */
static void cast_hint_update(const PCAFrame* f) {
    char buf[320];
    int code;

    if (!S.cast_hint_pending) {
        return;
    }
    S.cast_hint_pending = 0;
    if (!f->player_free || f->indoors || !rod_equipped()) {
        return;
    }
    code = cast_predict(f->play, f->px, f->py, f->pz, f->yaw, buf, sizeof(buf));
    if (code == PCA_CAST_DRY &&
        !water_near(f->px + sin_s(f->yaw) * 100.0f, f->pz + cos_s(f->yaw) * 100.0f, 3)) {
        return;
    }
    pca_say(buf, PCA_F_USER); /* queued behind the facing read */
    pca_log("MECH cast hint %d", code);
}

static void fish_bite_cue(float pan, const char* src) {
    pc_access_cue(PC_ACCESS_CUE_BITE, pan);
    /* the window can be 0.33 s: cut off any shadow description so the ping
     * stands alone (cue first, it is mixed independently of speech) */
    pc_access_silence();
    s_fish.bite_cued = 1;
    pca_log("MECH fish BITE cue (%s)", src);
}

static void fish_assists(const PCAFrame* f, UKI_ACTOR* uki, GYOEI_ACTOR* gy) {
    int mode = g_pc_settings.access_fishing_assist;

    if (s_fish.hooked || uki->gyo_status == 4) {
        return;
    }
    if (mode == 1 && !s_fish.window_done) {
        aGYO_CTRL_ACTOR* fish = fish_from_child(gy, uki->child_actor);
        if (fish != NULL && fish->work0 > 0) {
            int before = fish->work0;
            fish->work0 *= 2; /* safe: the fish only counts it down (assist allowed by settings) */
            s_fish.window_done = 1;
            pca_log("MECH fish assist: bite window %d -> %d ticks", before, fish->work0);
        }
    } else if (mode == 2 && !s_fish.autohook_done && f->main_index == mPlayer_INDEX_RELAX_ROD) {
        pca_pad_press(PAD_BUTTON_A, 2);
        s_fish.autohook_done = 1;
        pca_log("MECH fish assist: auto-hook A queued");
    }
}

static void fish_update(const PCAFrame* f, GAME_PLAY* play) {
    MechFish* F = &s_fish;
    UKI_ACTOR* uki = (UKI_ACTOR*)find_actor(play, mAc_PROFILE_UKI, ACTOR_PART_BG);
    GYOEI_ACTOR* gy;
    int interest;
    char buf[512];

    if (uki == NULL) {
        if (F->active) {
            pca_log("MECH fish: bobber gone");
        }
        fish_reset();
        return;
    }

    /* 1. Bite: before anything else, same frame the fish sets gyo_command. */
    if (uki->gyo_command == 2 && !F->bite_cued) {
        fish_bite_cue(pan_for_x(f, uki->actor_class.world.position.x), "poll");
    }

    gy = (GYOEI_ACTOR*)find_actor(play, mAc_PROFILE_GYOEI, ACTOR_PART_CONTROL);
    if (!F->active) {
        int keep_bite = F->bite_cued;
        fish_reset();
        F->active = 1;
        F->bite_cued = keep_bite;
        F->prev_status = uki->status;
        F->prev_gyo_command = uki->gyo_command;
        F->prev_touched = uki->touched_flag;
    }

    if (uki->gyo_command == 2) {
        fish_assists(f, uki, gy);
        if (!F->hooked && (uki->status == aUKI_STATUS_VIB || (uki->gyo_status >= 4 && uki->gyo_status <= 7))) {
            const aGYO_CTRL_ACTOR* c = fish_from_child(gy, uki->child_actor);

            F->hooked = 1;
            /* the slot is gone by the time "Let it go" releases it: remember the species */
            S.hooked_type = c != NULL ? c->gyo_type : -1;
            pca_say("Hooked!", PCA_F_INTERRUPT);
            pca_log("MECH fish hooked (struggle %d ticks)", uki->frame_timer);
        }
    } else if (F->bite_cued || F->prev_gyo_command == 2) {
        /* bite over: hooked fish are landed (no fail path), otherwise it escaped */
        if (F->bite_cued && !F->hooked) {
            pc_access_cue(PC_ACCESS_CUE_FAIL, pan_for_x(f, uki->actor_class.world.position.x));
            pca_say("It got away", PCA_F_INTERRUPT);
            pca_log("MECH fish missed bite");
            F->quiet_until = f->ticks + 1500;
        }
        F->bite_cued = 0;
        F->hooked = 0;
        F->window_done = 0;
        F->autohook_done = 0;
    }

    /* 2. Nibble: fish sets touched_flag, bobber clears it on its next tick. */
    if (uki->touched_flag && !F->prev_touched && uki->gyo_command == 1) {
        pc_access_cue(PC_ACCESS_CUE_NIBBLE, pan_for_x(f, uki->actor_class.world.position.x));
        F->nibbles++;
        pca_log("MECH fish nibble %d", F->nibbles);
    }

    /* 3. Cast start / landing. */
    if (uki->status == aUKI_STATUS_CAST && F->prev_status != aUKI_STATUS_CAST) {
        F->nibbles = 0;
        F->interest = 0;
    }
    if (uki->status == aUKI_STATUS_FLOAT && F->prev_status == aUKI_STATUS_CAST) {
        fish_describe(f, uki, gy, 1, buf, sizeof(buf));
        pca_say(buf, PCA_F_AMBIENT | PCA_F_INTERRUPT);
        pca_log("MECH fish landed at %.0f,%.0f", uki->actor_class.world.position.x,
                uki->actor_class.world.position.z);
    }

    /* 4. Pulled during a nibble: the bobber reels in (HIT proc, status COMEBACK)
     * while the fish is touching; the fish clears gyo_command the same frame it
     * sees it. A forced reel (bees, mosquito, warp) uses the FORCE proc instead. */
    if (uki->status == aUKI_STATUS_COMEBACK && F->prev_status != aUKI_STATUS_COMEBACK &&
        uki->proc == UKI_PROC_HIT &&
        (F->prev_gyo_command == 1 || uki->gyo_command == 1) && !F->bite_cued && !F->hooked &&
        uki->gyo_status != 5) {
        pc_access_cue(PC_ACCESS_CUE_FAIL, pan_for_x(f, uki->actor_class.world.position.x));
        pca_say("Too early. It got away", PCA_F_INTERRUPT);
        pca_log("MECH fish pulled too early after %d nibbles", F->nibbles);
        F->quiet_until = f->ticks + 1500;
    }

    /* 5. A fish noticed the bobber / gave up before touching it. */
    interest = fish_interest_slot(gy);
    if (uki->status == aUKI_STATUS_FLOAT) {
        if (interest >= 0 && !F->interest && uki->gyo_command == 0) {
            pca_say("Fish approaching", PCA_F_AMBIENT);
            pca_log("MECH fish interested (slot %d)", interest);
        } else if (interest < 0 && F->interest && uki->gyo_command == 0 && !F->bite_cued &&
                   (Sint32)(f->ticks - F->quiet_until) >= 0) {
            pca_say("It swam away", PCA_F_AMBIENT);
            pca_log("MECH fish lost interest");
        }
    }
    F->interest = interest >= 0;

    F->prev_status = uki->status;
    F->prev_gyo_command = uki->gyo_command;
    F->prev_touched = uki->touched_flag;
}

/* F while the line is in the water: shadows relative to the bobber. */
static int fish_read(const PCAFrame* f) {
    UKI_ACTOR* uki;
    GYOEI_ACTOR* gy;
    char buf[512];
    char out[600];

    if (!f->play || !f->player) {
        return 0;
    }
    uki = (UKI_ACTOR*)find_actor(f->play, mAc_PROFILE_UKI, ACTOR_PART_BG);
    if (uki == NULL || uki->status != aUKI_STATUS_FLOAT || f->main_index != mPlayer_INDEX_RELAX_ROD) {
        return 0;
    }
    if (uki->gyo_command == 2) {
        /* the bite window is open: no shadow list, it would outlast the window */
        pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "Bite! Press %s", a_key());
        return 1;
    }
    gy = (GYOEI_ACTOR*)find_actor(f->play, mAc_PROFILE_GYOEI, ACTOR_PART_CONTROL);
    fish_describe(f, uki, gy, 0, buf, sizeof(buf));
    if (uki->gyo_command == 1) {
        snprintf(out, sizeof(out), "Nibbling, wait for the bite. %s", buf);
    } else if (fish_interest_slot(gy) >= 0) {
        snprintf(out, sizeof(out), "A fish is coming. %s", buf);
    } else {
        snprintf(out, sizeof(out), "%s", buf);
    }
    pca_say(out, PCA_F_INTERRUPT | PCA_F_USER);
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Bugs and mosquitoes                                                        */
/* ------------------------------------------------------------------------- */

static int ins_program(const aINS_INSECT_ACTOR* ins) {
    if (ins->type < 0 || ins->type > aINS_INSECT_TYPE_NUM) {
        return -1;
    }
    return s_ins_program[ins->type];
}

/* Running away or released (per-program action enums, mechanics.md 2.3).
 * bit_1 is the game's own "no net target" flag (ac_insect_move.c_inc:339). */
static int ins_fleeing(const aINS_INSECT_ACTOR* ins) {
    int prg = ins_program(ins);

    if (ins->insect_flags.bit_1) {
        return 1;
    }
    switch (prg) {
        case aINS_PROGRAM_TENTOU: return ins->action >= 0 && ins->action <= 3;
        case aINS_PROGRAM_AMENBO: return ins->action == 1;
        /* pill bug / mole cricket: AVOID is the catchable crawl once uncovered
         * (ac_ins_dango.c:254, ac_ins_kera.c:303); only LET_ESCAPE is flight */
        case aINS_PROGRAM_DANGO:
        case aINS_PROGRAM_KERA: return ins->action == 1;
        default: return ins->action == 0 || ins->action == 1;
    }
}

/* Underground, inside a tree/rock or drowning: not visible / not nettable. */
static int ins_hidden(const aINS_INSECT_ACTOR* ins) {
    int a = ins->action;

    switch (ins_program(ins)) {
        case aINS_PROGRAM_KERA: return a == 2 || a == 4 || a == 5 || a == 6;
        case aINS_PROGRAM_DANGO: return a == 3 || a == 5 || a == 6 || a == 7;
        case aINS_PROGRAM_MINO: return a == 2 || a == 6 || a == 7 || a == 8;
        case aINS_PROGRAM_BATTA: return a == 5;
        default: return 0;
    }
}

static int ins_flies(const aINS_INSECT_ACTOR* ins) {
    switch (ins_program(ins)) {
        case aINS_PROGRAM_CHOU:
        case aINS_PROGRAM_TONBO:
        case aINS_PROGRAM_SEMI:
        case aINS_PROGRAM_KABUTO:
        case aINS_PROGRAM_HOTARU:
        case aINS_PROGRAM_KA:
        case aINS_PROGRAM_HITODAMA:
            return 1;
        case aINS_PROGRAM_TENTOU:
            return ins->type != aINS_INSECT_TYPE_SNAIL;
        default:
            return 0;
    }
}

static int ins_catchable(const aINS_INSECT_ACTOR* ins) {
    return ins->exist_flag == TRUE && ins_program(ins) >= 0 && !ins_fleeing(ins) && !ins_hidden(ins) &&
           !ins->insect_flags.destruct;
}

static void ins_name(const aINS_INSECT_ACTOR* ins, char* out, int size) {
    u16 item = ins->item;

    if (item == EMPTY_NO && ins->type >= 0 && ins->type < aINS_INSECT_TYPE_NUM) {
        item = (u16)(ITM_INSECT_START + ins->type);
    }
    pca_text_item_name(out, size, item);
    if (out[0] == '\0') {
        snprintf(out, size, ins->type == aINS_INSECT_TYPE_SPIRIT ? "spirit" : "bug");
    }
}

/* Tree bugs whose net radius is 0 unless the bug faces the player within 90
 * degrees (aINS_get_catch_range_sub, ac_insect_move.c_inc:289-334). */
static int ins_facing_matters(const aINS_INSECT_ACTOR* ins) {
    switch (ins->type) {
        case aINS_INSECT_TYPE_ROBUST_CICADA:
        case aINS_INSECT_TYPE_WALKER_CICADA:
        case aINS_INSECT_TYPE_EVENING_CICADA:
        case aINS_INSECT_TYPE_BROWN_CICADA:
        case aINS_INSECT_TYPE_BEE:
        case aINS_INSECT_TYPE_DRONE_BEETLE:
        case aINS_INSECT_TYPE_DYNASTID_BEETLE:
        case aINS_INSECT_TYPE_FLAT_STAG_BEETLE:
        case aINS_INSECT_TYPE_JEWEL_BEETLE:
        case aINS_INSECT_TYPE_LONGHORN_BEETLE:
        case aINS_INSECT_TYPE_SAW_STAG_BEETLE:
        case aINS_INSECT_TYPE_MOUNTAIN_BEETLE:
        case aINS_INSECT_TYPE_GIANT_BEETLE:
            return 1;
        default:
            return 0;
    }
}

/* Player on the side the bug faces (same 90 degree test as the game). */
static int ins_player_on_good_side(const PCAFrame* f, const aINS_INSECT_ACTOR* ins) {
    const ACTOR* a = &ins->tools_actor.actor_class;
    s16 to_player = yaw_to(a->world.position.x, a->world.position.z, f->px, f->pz);
    s16 d = (s16)(a->world.angle.y - to_player);

    return d >= -0x4000 && d <= 0x4000;
}

/* Touching a trunk scares the tree's bug. Every frame, in any state but SHAKE_TREE, the game
 * gives a little shake to a collideable tree whose centre is under 1 tile from the player,
 * level within 10 and within 45 degrees of the facing (Player_actor_check_little_shake_tree,
 * m_player_common.c_inc:6366, through Get_shake_tree_position_and_itemNo), and a bug on it
 * jumps to full patience and flees (ac_ins_semi.c:198, ac_ins_kabuto.c:165). Holding the net
 * does not help. The middle of the next tile, 1 tile from the centre, is safe and in net reach.
 * 1 when the player faces the bug's tree from 1 to 1.5 tiles out: the next step would touch it.
 * Read-only. */
static int trunk_next_step(const PCAFrame* f, const ACTOR* bug) {
    int ux = (int)(bug->world.position.x / UNIT_F);
    int uz = (int)(bug->world.position.z / UNIT_F);
    mActor_name_t* fg = mFI_UtNum2UtFG(ux, uz);
    xyz_t c;
    float ox, oz, d2;

    if (fg == NULL || !IS_ITEM_COLLIDEABLE_TREE(*fg)) {
        return 0;
    }
    c.x = ux * UNIT_F + UNIT_F / 2.0f;
    c.y = 0.0f;
    c.z = uz * UNIT_F + UNIT_F / 2.0f;
    ox = c.x - f->px;
    oz = c.z - f->pz;
    d2 = ox * ox + oz * oz;
    if (d2 < UNIT_F * UNIT_F || d2 >= (1.5f * UNIT_F) * (1.5f * UNIT_F) ||
        fabsf(mCoBG_GetBgY_OnlyCenter_FromWpos2(c, 0.0f) - f->py) > 10.0f) {
        return 0;
    }
    return abs((s16)(yaw_to(f->px, f->pz, c.x, c.z) - f->yaw)) < 0x2000;
}

static int player_catching_bug(int idx) {
    return idx == mPlayer_INDEX_SWING_NET || idx == mPlayer_INDEX_PULL_NET || idx == mPlayer_INDEX_NOTICE_NET ||
           idx == mPlayer_INDEX_PUTAWAY_NET;
}

/* Player is walking (stress on bugs comes from the player's own movement). */
static int player_moving(int idx) {
    return idx == mPlayer_INDEX_WALK || idx == mPlayer_INDEX_RUN || idx == mPlayer_INDEX_DASH ||
           idx == mPlayer_INDEX_TURN_DASH || idx == mPlayer_INDEX_READY_WALK_NET;
}

static void bugs_reset(void) {
    memset(S.bug_key, 0, sizeof(S.bug_key));
    memset(S.bug_announced, 0, sizeof(S.bug_announced));
    memset(S.bug_catchable, 0, sizeof(S.bug_catchable));
    memset(S.mosq_state, 0, sizeof(S.mosq_state));
    memset(S.mosq_prev_action, 0, sizeof(S.mosq_prev_action));
    memset(S.bug_side_warned, 0, sizeof(S.bug_side_warned));
    memset(S.bug_shake_warned, 0, sizeof(S.bug_shake_warned));
    S.bug_target = -1;
    S.pat_slot = -1;
}

static void mosquito_update(const PCAFrame* f, int i, const aINS_INSECT_ACTOR* ins, float dist) {
    int act = ins->action;

    if (act == KA_ACT_ATTACK_WAIT && S.mosq_prev_action[i] != KA_ACT_ATTACK_WAIT && S.mosq_state[i] < 2) {
        /* it hovers in and out of its 20 unit range: alarm at most every 5 s */
        if ((Sint32)(f->ticks - S.mosq_next) >= 0) {
            pc_access_cue(PC_ACCESS_CUE_ALERT, pan_for_x(f, ins->tools_actor.actor_class.world.position.x));
            pca_say("Mosquito on you! Swing your net or move away.", PCA_F_INTERRUPT);
            S.mosq_next = f->ticks + 5000;
        }
        pca_log("MECH mosquito attack wait");
        S.mosq_state[i] = 2;
    } else if (S.mosq_state[i] == 0 && dist < 6.0f * UNIT_F && !ins_fleeing(ins) && !pca_ambient_paused()) {
        char off[64];
        offset_to_pos(f, ins->tools_actor.actor_class.world.position.x, ins->tools_actor.actor_class.world.position.z,
                      off, sizeof(off));
        pca_sayf(PCA_F_AMBIENT, "Mosquito nearby, %s", off);
        S.mosq_state[i] = 1;
    }
    if (act != KA_ACT_ATTACK_WAIT && act != KA_ACT_ATTACK && S.mosq_state[i] == 2) {
        S.mosq_state[i] = 1; /* it backed off; warn again next time */
    }
    S.mosq_prev_action[i] = act;
}

/* Patience (0..100, flees at 90; ac_insect_move.c_inc:76-196) rising fast ->
 * "Slow down". Walking within 60 units adds ~12 per frame, so the window is
 * short and the threshold low: the warning must come before 90. Standing
 * still drains 30 per second. */
static void bug_nervous(const PCAFrame* f, int slot, const aINS_INSECT_ACTOR* ins) {
    float pat = ins->patience;
    float rate;
    Uint32 dt;

    if (slot != S.pat_slot) {
        S.pat_slot = slot;
        S.pat_ref = pat;
        S.pat_ref_ticks = f->ticks;
        return;
    }
    dt = f->ticks - S.pat_ref_ticks;
    if (dt < 100) {
        return;
    }
    rate = (pat - S.pat_ref) * 1000.0f / (float)dt; /* patience per second */
    S.pat_ref = pat;
    S.pat_ref_ticks = f->ticks;

    /* an auto-walk drops ambient speech: a warning now would go unheard and use up the
     * one-time tip (and the walk is not the player's own pace to correct) */
    if (pca_ambient_paused()) {
        if (rate > 25.0f && pat >= 20.0f) {
            pca_log("MECH bug nervous during a walk (not spoken): patience %.0f rate %.0f/s", pat, rate);
        }
        return;
    }
    if ((Sint32)(f->ticks - S.slowdown_next) >= 0) {
        S.slowdown_level = 0;
    }
    /* villagers walking by also stress bugs: only warn about the player's own
     * steps. "Stop" may follow a recent "Slow down" (level 1 -> 2). */
    if (rate > 25.0f && pat >= 20.0f && player_moving(f->main_index) &&
        (S.slowdown_level == 0 || (pat >= 60.0f && S.slowdown_level < 2))) {
        /* every step adds stress whatever the speed (aINS_get_stress_sub,
         * ac_insect_move.c_inc:117-150): only stopping calms it. Slow walking just
         * gives time to react, so it is only suggested to a player at full tilt. */
        int fast = f->game != NULL && f->game->mcon.adjusted_pR > 0.6f;
        /* right after the species line, queue behind it instead of cutting it off */
        int flags = PCA_F_AMBIENT;

        if (f->ticks - S.bug_said_ticks < 3000) {
            pc_access_cue(PC_ACCESS_CUE_ALERT, 0.0f);
        } else {
            flags |= PCA_F_INTERRUPT;
        }
        S.slowdown_level = pat >= 60.0f ? 2 : 1;
        if (!S.slowdown_tip_given && S.slowdown_level == 1) {
            if (fast && slow_walk_available()) {
                pca_sayf(flags,
                         "It's getting nervous. Stop to let it calm, then come closer slowly: hold Right Shift, or "
                         "hold %s to creep with the net.",
                         a_key());
            } else {
                pca_sayf(flags,
                         "It's getting nervous. Stop to let it calm, then come closer in short steps, or hold %s to "
                         "creep with the net.",
                         a_key());
            }
            S.slowdown_tip_given = 1;
            S.slowdown_next = f->ticks + 5000;
        } else {
            pca_say(pat >= 60.0f ? "Stop, it's about to flee" : (fast ? "Slow down" : "Stop, let it calm"), flags);
            S.slowdown_next = f->ticks + 2000;
        }
        pca_log("MECH bug nervous: patience %.0f rate %.0f/s", pat, rate);
    }
}

static void bugs_update(const PCAFrame* f, GAME_PLAY* play, PLAYER_ACTOR* pl) {
    aINS_CTRL_ACTOR* ctrl = (aINS_CTRL_ACTOR*)find_actor(play, mAc_PROFILE_INSECT, ACTOR_PART_CONTROL);
    int net = net_equipped();
    int best = -1;
    float best_d = 1e9f;
    /* the bug in the net stays a live actor until the catch text closes (the game
     * spares it the same way, ac_insect_move.c_inc:261-279) */
    uintptr_t netted = pl->Get_item_net_catch_label_proc != NULL
                           ? (uintptr_t)pl->Get_item_net_catch_label_proc((ACTOR*)pl)
                           : 0;

    if (ctrl == NULL) {
        bugs_reset();
        return;
    }
    for (int i = 0; i < aINS_ACTOR_NUM; i++) {
        aINS_INSECT_ACTOR* ins = &ctrl->insect_actor[i];
        const ACTOR* a = &ins->tools_actor.actor_class;
        int exists = ins->exist_flag == TRUE && ins->type >= 0 && ins->type <= aINS_INSECT_TYPE_NUM;
        int key = exists ? ins->type + 1 : 0;
        int catchable;
        float dx, dz, dist;

        if (key != S.bug_key[i]) {
            S.bug_key[i] = key;
            S.bug_announced[i] = 0;
            S.bug_catchable[i] = 0;
            S.mosq_state[i] = 0;
            S.mosq_prev_action[i] = -1;
            S.bug_side_warned[i] = 0;
            S.bug_shake_warned[i] = 0;
            if (S.bug_target == i) {
                S.bug_target = -1;
            }
        }
        if (!exists) {
            continue;
        }
        dx = a->world.position.x - f->px;
        dz = a->world.position.z - f->pz;
        dist = sqrtf(dx * dx + dz * dz);
        catchable = ins_catchable(ins) && (netted == 0 || netted != (uintptr_t)ins);

        if (ins->type == aINS_INSECT_TYPE_MOSQUITO) {
            mosquito_update(f, i, ins, dist);
        }

        /* the announced bug ran off. Not ambient: an auto-walk pause would drop it.
         * It follows a "Missed" instead of cutting it off. */
        if (net && S.bug_announced[i] && S.bug_catchable[i] && !catchable && ins_fleeing(ins) &&
            dist < 10.0f * UNIT_F && !player_catching_bug(f->main_index)) {
            pca_say(ins_flies(ins) ? "It flew away" : "It got away",
                    f->ticks - S.net_miss_ticks < 1000 ? 0 : PCA_F_INTERRUPT);
            pca_log("MECH bug %d (type %d) fled, patience %.0f", i, ins->type, ins->patience);
            S.bug_announced[i] = 0;
        }
        S.bug_catchable[i] = catchable;

        if (catchable && dist < best_d) {
            best_d = dist;
            best = i;
        }
    }

    if (!net || !f->player_free || best < 0 || best_d > 8.0f * UNIT_F) {
        S.bug_target = -1;
        S.pat_slot = -1;
        return;
    }
    S.bug_target = best;
    {
        aINS_INSECT_ACTOR* ins = &ctrl->insect_actor[best];
        const ACTOR* a = &ins->tools_actor.actor_class;
        float dxt = (a->world.position.x - f->px) / UNIT_F;
        float dzt = (a->world.position.z - f->pz) / UNIT_F;

        if ((Sint32)(f->ticks - S.bug_next_beacon) >= 0) {
            pc_access_beacon(dxt, dzt, 880.0f, PC_ACCESS_WAVE_TRIANGLE);
            S.bug_next_beacon = f->ticks + 700;
        }
        if (best_d <= 4.0f * UNIT_F) {
            int said = 0, trunk = 0;

            /* an auto-walk pauses ambient speech (it would be dropped): wait for it */
            if (!S.bug_announced[best] && !pca_ambient_paused()) {
                char name[48], off[64];
                ins_name(ins, name, sizeof(name));
                capitalize(name);
                offset_to_pos(f, a->world.position.x, a->world.position.z, off, sizeof(off));
                if (ins_facing_matters(ins)) {
                    /* visible to a sighted player: which way the bug on the trunk faces. Already
                     * close on the wrong side: in the same line, not a second one cutting it off */
                    int wrong = best_d <= 2.5f * UNIT_F && !ins_player_on_good_side(f, ins);

                    pca_sayf(PCA_F_AMBIENT, "%s, %s. Catch it from its %s side%s", name, off,
                             compass8(a->world.angle.y), wrong ? ". You are on the wrong side" : "");
                    if (wrong) {
                        S.bug_side_warned[best] = 1;
                        S.side_next = f->ticks + 4000;
                    }
                } else {
                    pca_sayf(PCA_F_AMBIENT, "%s, %s", name, off);
                }
                pca_log("MECH bug %d in range: type %d at %.0f units", best, ins->type, best_d);
                S.bug_announced[best] = 1;
                S.bug_said_ticks = f->ticks;
                said = 1;
            }
            /* tree bugs cannot be netted from behind: warn once per approach */
            if (ins_facing_matters(ins) && best_d <= 2.5f * UNIT_F) {
                if (ins_player_on_good_side(f, ins)) {
                    S.bug_side_warned[best] = 0;
                } else if (!said && !S.bug_side_warned[best] && (Sint32)(f->ticks - S.side_next) >= 0) {
                    pca_sayf(f->ticks - S.bug_said_ticks < 3000 ? PCA_F_AMBIENT : PCA_F_AMBIENT | PCA_F_INTERRUPT,
                             "Wrong side, circle to its %s side", compass8(a->world.angle.y));
                    S.bug_side_warned[best] = 1;
                    S.side_next = f->ticks + 4000;
                    said = 1;
                }
            }
            /* touching the trunk scares a tree bug at once, so the warning has to come a step
             * before (trunk_next_step), on the right side only. Once per approach. */
            if (ins_facing_matters(ins)) {
                if (best_d > 2.5f * UNIT_F) {
                    S.bug_shake_warned[best] = 0;
                } else if (!said && !S.bug_shake_warned[best] && !pca_ambient_paused() &&
                           ins_player_on_good_side(f, ins) && trunk_next_step(f, a)) {
                    /* still walking in: even creeping, the trunk is a few frames away, so the
                     * alert sounds at once and the line starts with what to do */
                    int moving = player_moving(f->main_index);

                    if (moving) {
                        pc_access_cue(PC_ACCESS_CUE_ALERT, 0.0f);
                    }
                    /* queued, not interrupting, right after the species line */
                    pca_say(moving ? "Stop. Swing from here: one more step touches the trunk and scares it"
                                   : "Close enough. Swing from here: one more step touches the trunk and scares it",
                            f->ticks - S.bug_said_ticks < 3000 && !moving ? PCA_F_AMBIENT
                                                                          : PCA_F_AMBIENT | PCA_F_INTERRUPT);
                    S.bug_shake_warned[best] = 1;
                    pca_log("MECH bug %d: trunk warning (%s)", best, moving ? "moving" : "standing");
                    trunk = 1;
                }
            }
            /* not on the frame of the trunk warning: a "Stop" there would cut it off */
            if (!trunk) {
                bug_nervous(f, best, ins);
            }
        } else {
            S.pat_slot = -1;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Bees                                                                      */
/* ------------------------------------------------------------------------- */

static void bees_update(const PCAFrame* f, GAME_PLAY* play) {
    BEE_ACTOR* bee = (BEE_ACTOR*)find_actor(play, mAc_PROFILE_BEE, ACTOR_PART_BG);

    if (bee == NULL) {
        if (S.bee_present) {
            pca_log("MECH bees gone");
        }
        S.bee_present = 0;
        S.bee_swing_said = 0;
        return;
    }
    if (!S.bee_present) {
        S.bee_present = 1;
        S.bee_swing_said = 0;
        if (S.shake_active) {
            S.shake_bees = 1;
        }
        pc_access_cue(PC_ACCESS_CUE_ALERT, 0.0f);
        pca_say("Bees! Run inside or swing your net.", PCA_F_INTERRUPT);
        pca_log("MECH bees appeared");
    }
    if (bee->action == BEE_ACT_FLY || bee->action == BEE_ACT_ATTACK_WAIT) {
        const ACTOR* a = &bee->actor_class;
        float dx = a->world.position.x - f->px;
        float dz = a->world.position.z - f->pz;
        float d = sqrtf(dx * dx + dz * dz);

        /* actors are frozen while a menu is open: keep the inventory quiet */
        if ((Sint32)(f->ticks - S.bee_next_beacon) >= 0 && !f->paused && !f->menu_open) {
            pc_access_beacon(dx / UNIT_F, dz / UNIT_F, 220.0f, PC_ACCESS_WAVE_SAW);
            S.bee_next_beacon = f->ticks + (d < 60.0f ? 300 : 500);
        }
        /* the net catches the swarm within 40 units once catch_delay_frames runs out */
        if (net_equipped() && bee->action == BEE_ACT_FLY && bee->catch_delay_frames <= 0.0f) {
            if (d < 40.0f && !S.bee_swing_said) {
                pca_say("Swing now!", PCA_F_INTERRUPT);
                S.bee_swing_said = 1;
            } else if (d > 80.0f) {
                S.bee_swing_said = 0;
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Tree drops (hook), shaking and axes                                       */
/* ------------------------------------------------------------------------- */

void pca_mech_on_fruit_set(u16 item, int ut_x, int ut_z, int count) {
    if (S.drop_count >= DROP_Q) {
        return;
    }
    S.drops[S.drop_count].item = item;
    S.drops[S.drop_count].ut_x = ut_x;
    S.drops[S.drop_count].ut_z = ut_z;
    S.drops[S.drop_count].count = count;
    S.drop_count++;
}

/* "3 apples fell", "A bag of 100 Bells fell", "A furniture leaf fell". */
static void drop_phrase(char* out, int size, u16 item, int count) {
    char name[64], many[72], bells[32];
    u32 value = money_value(item);

    if (count < 1) {
        count = 1;
    }
    if (value) {
        pca_fmt_bells(bells, sizeof(bells), value);
        if (count > 1) {
            snprintf(out, size, "%d bags of %s fell", count, bells);
        } else {
            snprintf(out, size, "A bag of %s fell", bells);
        }
        return;
    }
    if (ITEM_IS_FTR(item)) {
        if (g_pc_settings.access_spoilers) {
            pca_text_item_name(name, sizeof(name), item);
            snprintf(out, size, "A furniture leaf fell: %s", name[0] ? name : "furniture");
        } else {
            snprintf(out, size, "A furniture leaf fell");
        }
        return;
    }
    if (count > 1) {
        pca_text_item_name(name, sizeof(name), item);
        pluralize(many, sizeof(many), name[0] ? name : "item");
        snprintf(out, size, "%d %s fell", count, many);
    } else {
        pca_text_item_name_article(name, sizeof(name), item);
        capitalize(name);
        snprintf(out, size, "%s fell", name[0] ? name : "Something");
    }
}

static void drops_process(const PCAFrame* f) {
    for (int i = 0; i < S.drop_count; i++) {
        const MechDrop* d = &S.drops[i];
        char buf[160], off[64];

        pca_log("MECH drop item=0x%04X x%d at %d,%d", d->item, d->count, d->ut_x, d->ut_z);
        if (S.shake_active) {
            S.shake_drop_seen = 1;
        }
        S.chop_drop_seen = 1; /* reset when the next swing starts */
        if (d->item == HONEYCOMB) {
            continue; /* the bee alert says it all */
        }
        if (d->item == ITM_PRESENT) {
            S.bal_present_dropped = 1;
            offset_to_unit(f, d->ut_x, d->ut_z, off, sizeof(off));
            pca_sayf(PCA_F_AMBIENT | PCA_F_INTERRUPT, "A present fell, %s", off);
            continue;
        }
        drop_phrase(buf, sizeof(buf), d->item, d->count);
        pca_say(buf, PCA_F_AMBIENT | PCA_F_INTERRUPT);
    }
    S.drop_count = 0;
}

/* Fallback when the hook did not report anything but the tree changed. */
static int tree_fallback_drop(u16 src, u16* item, int* count) {
    static const struct { u16 src, item; s16 count; } table[] = {
        { TREE_APPLE_FRUIT, ITM_FOOD_APPLE, 3 },     { TREE_ORANGE_FRUIT, ITM_FOOD_ORANGE, 3 },
        { TREE_PEACH_FRUIT, ITM_FOOD_PEACH, 3 },     { TREE_PEAR_FRUIT, ITM_FOOD_PEAR, 3 },
        { TREE_CHERRY_FRUIT, ITM_FOOD_CHERRY, 3 },   { TREE_1000BELLS, ITM_MONEY_1000, 3 },
        { TREE_10000BELLS, ITM_MONEY_10000, 3 },     { TREE_30000BELLS, ITM_MONEY_30000, 3 },
        { TREE_100BELLS, ITM_MONEY_100, 3 },         { TREE_PRESENT, ITM_PRESENT, 1 },
        { TREE_BELLS, ITM_MONEY_100, 1 },            { TREE_PALM_FRUIT, ITM_FOOD_COCONUT, 2 },
        { CEDAR_TREE_BELLS, ITM_MONEY_100, 1 },      { GOLD_TREE_BELLS, ITM_MONEY_100, 1 },
        { GOLD_TREE_SHOVEL, ITM_GOLDEN_SHOVEL, 1 },
    };
    for (int i = 0; i < (int)(sizeof(table) / sizeof(table[0])); i++) {
        if (table[i].src == src) {
            *item = table[i].item;
            *count = table[i].count;
            if (money_luck() && *item == ITM_MONEY_100 && *count == 1) {
                *item = ITM_MONEY_1000;
            }
            return 1;
        }
    }
    return 0;
}

static void shake_begin(PLAYER_ACTOR* pl) {
    S.shake_active = 1;
    S.shake_item = pl->main_data.shake_tree.item;
    S.shake_ux = pl->main_data.shake_tree.tree_ut_x;
    S.shake_uz = pl->main_data.shake_tree.tree_ut_z;
    S.shake_drop_seen = 0;
    S.shake_bees = 0;
    pca_log("MECH shake tree 0x%04X at %d,%d", S.shake_item, S.shake_ux, S.shake_uz);
}

static void shake_end(void) {
    mActor_name_t* fg;
    u16 item;
    int count;
    char buf[160];

    S.shake_active = 0;
    if (S.shake_drop_seen || S.shake_bees || S.bee_present) {
        return;
    }
    fg = mFI_UtNum2UtFG(S.shake_ux, S.shake_uz);
    if (fg != NULL && *fg != S.shake_item && tree_fallback_drop(S.shake_item, &item, &count)) {
        drop_phrase(buf, sizeof(buf), item, count);
        pca_say(buf, PCA_F_AMBIENT | PCA_F_INTERRUPT);
        return;
    }
    pca_say("Nothing fell", PCA_F_AMBIENT);
}

/* Hits left before the tree falls (bg_item_common.c_inc:1081), -1 if unknown. */
static int tree_cuts_left(int ut_x, int ut_z) {
    bg_item_common_c* cp = bg_common();
    int n;

    if (cp == NULL) {
        return -1;
    }
    n = cp->item_table.count;
    if (n < 0 || n > mFM_VISIBLE_BLOCK_NUM) {
        return -1;
    }
    for (int i = 0; i < n; i++) {
        int bx = cp->item_table.block_info_tbl[i].block_x;
        int bz = cp->item_table.block_info_tbl[i].block_z;

        if (ut_x >= bx * UT_X_NUM && ut_x < (bx + 1) * UT_X_NUM && ut_z >= bz * UT_Z_NUM &&
            ut_z < (bz + 1) * UT_Z_NUM) {
            int idx = (ut_z - bz * UT_Z_NUM) * UT_X_NUM + (ut_x - bx * UT_X_NUM);
            int v = cp->block_info_table.info_tbl[i].info[idx];
            return v == 255 ? -1 : v;
        }
    }
    return -1;
}

/* IS_ITEM_TREE_STUMP (m_name_table.h:511) with explicit parentheses. */
static int is_tree_stump(u16 item) {
    return (item >= TREE_STUMP001 && item <= TREE_STUMP004) ||
           (item >= TREE_PALM_STUMP001 && item <= TREE_PALM_STUMP004) ||
           (item >= CEDAR_TREE_STUMP001 && item <= CEDAR_TREE_STUMP004) ||
           (item >= GOLD_TREE_STUMP001 && item <= GOLD_TREE_STUMP004);
}

/* Hits a fresh tree needs (tree_cut_tbl, bg_item_common.c_inc:2156): stage S0
 * saplings 1, S1 saplings 2, everything else 3. Every *_S1 id is *_S0 + 1. */
static int tree_cut_total(u16 item) {
    static const u16 s0[] = {
        TREE_S0,           TREE_APPLE_S0,      TREE_ORANGE_S0,     TREE_PEACH_S0, TREE_PEAR_S0,
        TREE_CHERRY_S0,    TREE_1000BELLS_S0,  TREE_10000BELLS_S0, TREE_30000BELLS_S0,
        TREE_100BELLS_S0,  TREE_PALM_S0,       CEDAR_TREE_S0,      GOLD_TREE_S0,
    };
    for (int i = 0; i < (int)(sizeof(s0) / sizeof(s0[0])); i++) {
        if (item == s0[i]) {
            return 1;
        }
        if (item == (u16)(s0[i] + 1)) {
            return 2;
        }
    }
    return 3;
}

static void chop_begin(const PCAFrame* f, PLAYER_ACTOR* pl) {
    int ux = pl->main_data.swing_axe.tree_ut_x;
    int uz = pl->main_data.swing_axe.tree_ut_z;

    if (S.chop_n > 0 && ux == S.chop_ux && uz == S.chop_uz && f->ticks - S.chop_ticks < 30000) {
        S.chop_n++;
    } else {
        S.chop_n = 1;
    }
    S.chop_total = tree_cut_total(pl->main_data.swing_axe.axe_common.item);
    S.chop_ux = ux;
    S.chop_uz = uz;
    S.chop_ticks = f->ticks;
    S.chop_drop_seen = 0;
}

static void chop_end(void) {
    mActor_name_t* fg = mFI_UtNum2UtFG(S.chop_ux, S.chop_uz);
    /* do not cut off "3 apples fell" spoken during this swing */
    int flags = S.chop_drop_seen ? PCA_F_AMBIENT : (PCA_F_AMBIENT | PCA_F_INTERRUPT);

    if (S.chop_n <= 0) {
        return;
    }
    if (fg != NULL && is_tree_stump(*fg)) {
        pca_say("Tree felled", flags);
        pca_log("MECH tree felled after %d chops", S.chop_n);
        S.chop_n = 0;
        return;
    }
    {
        /* the game's counter is authoritative: it forgets earlier chops when the
         * acre leaves the visible area, so derive the hit number from it */
        int left = tree_cuts_left(S.chop_ux, S.chop_uz);
        int done = S.chop_total - left;
        if (left > 0 && done >= 1 && left < S.chop_total) {
            pca_sayf(flags, "Chop %d of %d", done, S.chop_total);
        } else if (left > 0) {
            pca_sayf(flags, "Chop %d, %d more", S.chop_n, left);
        } else {
            pca_sayf(flags, "Chop %d", S.chop_n);
        }
        pca_log("MECH chop %d (game: %d of %d left)", S.chop_n, left, S.chop_total);
    }
}

/* ------------------------------------------------------------------------- */
/* Money rock                                                                */
/* ------------------------------------------------------------------------- */

/* Bag value for the n-th hit (0-based), bg_item_common.c_inc:228-261. */
static u32 money_rock_value(int hit) {
    int luck = money_luck();
    if (hit <= 2) {
        return luck ? 1000 : 100;
    }
    if (hit <= 5) {
        return luck ? 10000 : 1000;
    }
    return luck ? 30000 : 10000;
}

static void moneyrock_update(const PCAFrame* f) {
    bg_item_common_c* cp = f->indoors ? NULL : bg_common();
    char bells[32];

    for (int i = 0; i < bIT_TEN_COIN_NUM; i++) {
        bg_item_ten_coin_c* tc;
        int money, active;

        if (cp == NULL) {
            S.mr_active[i] = 0;
            continue;
        }
        tc = &cp->ten_coin[i];
        money = (tc->fg_item >= MONEY_ROCK_A && tc->fg_item <= MONEY_ROCK_E) || tc->fg_item == MONEY_FLOWER_SEED;
        active = money && tc->_4C != 0 && tc->left_frames > 0;

        if (active && !S.mr_active[i]) {
            S.mr_active[i] = 1;
            S.mr_hits[i] = tc->hit_count;
            S.mr_total[i] = money_rock_value(tc->hit_count);
            pca_fmt_bells(bells, sizeof(bells), S.mr_total[i]);
            pc_access_cue(PC_ACCESS_CUE_PICKUP, pan_for_x(f, tc->position.x));
            pca_sayf(PCA_F_INTERRUPT, "Money rock! %s. Keep hitting it.", bells);
            pca_log("MECH money rock start, %d frames", tc->left_frames);
        } else if (active && tc->hit_count > S.mr_hits[i]) {
            u32 v = 0;
            for (int h = S.mr_hits[i] + 1; h <= tc->hit_count; h++) {
                v += money_rock_value(h);
            }
            S.mr_hits[i] = tc->hit_count;
            S.mr_total[i] += v;
            pca_fmt_bells(bells, sizeof(bells), v);
            pc_access_cue(PC_ACCESS_CUE_PICKUP, pan_for_x(f, tc->position.x));
            pca_say(bells, PCA_F_AMBIENT | PCA_F_INTERRUPT);
        } else if (!active && S.mr_active[i]) {
            S.mr_active[i] = 0;
            pca_fmt_bells(bells, sizeof(bells), S.mr_total[i]);
            pca_sayf(PCA_F_AMBIENT, "Money rock finished after %d hits, up to %s", S.mr_hits[i] + 1, bells);
            pca_log("MECH money rock end, %d hits", S.mr_hits[i] + 1);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Balloon present                                                           */
/* ------------------------------------------------------------------------- */

static void balloon_update(const PCAFrame* f, GAME_PLAY* play) {
    FUUSEN_ACTOR* b = (FUUSEN_ACTOR*)find_actor(play, mAc_PROFILE_FUUSEN, ACTOR_PART_CONTROL);
    const ACTOR* a;
    char off[64];

    if (b == NULL) {
        if (S.bal_present && S.bal_action == aFSN_ACTION_WOOD_STOP && !S.bal_present_dropped) {
            pca_say("The balloon floated away", PCA_F_AMBIENT);
        }
        S.bal_present = 0;
        S.bal_announced = 0;
        S.bal_action = -1;
        S.bal_escape_ticks = 0;
        return;
    }
    a = &b->actor_class;
    if (!S.bal_present) {
        S.bal_present = 1;
        S.bal_announced = 0;
        S.bal_action = -1;
        S.bal_present_dropped = 0;
        S.bal_escape_ticks = 0;
    }
    if (f->indoors) {
        return;
    }
    if (!S.bal_announced && b->action >= aFSN_ACTION_MOVING) {
        offset_to_pos(f, a->world.position.x, a->world.position.z, off, sizeof(off));
        pca_sayf(PCA_F_AMBIENT, "A balloon present is floating by, %s", off);
        pca_log("MECH balloon appeared at %.0f,%.0f", a->world.position.x, a->world.position.z);
        S.bal_announced = 1;
    }
    if (b->action != S.bal_action) {
        if (b->action == aFSN_ACTION_WOOD_STOP) {
            int ux = (int)(a->world.position.x / UNIT_F);
            int uz = (int)(a->world.position.z / UNIT_F);
            offset_to_unit(f, ux, uz, off, sizeof(off));
            pc_access_cue(PC_ACCESS_CUE_ALERT, pan_for_x(f, a->world.position.x));
            pca_sayf(PCA_F_AMBIENT | PCA_F_INTERRUPT, "Balloon caught in a tree, %s. Shake the tree.", off);
            pca_log("MECH balloon stuck at unit %d,%d", ux, uz);
        } else if (b->action == aFSN_ACTION_ESCAPE && S.bal_action >= 0) {
            S.bal_escape_ticks = f->ticks ? f->ticks : 1;
        }
        S.bal_action = b->action;
    }
    /* no present reported shortly after it let go: it just flew off */
    if (S.bal_escape_ticks && f->ticks - S.bal_escape_ticks > 1500) {
        if (!S.bal_present_dropped) {
            pca_say("The balloon floated away", PCA_F_AMBIENT);
        }
        S.bal_escape_ticks = 0;
        S.bal_present_dropped = 1; /* say it once */
    }
    if (g_pc_settings.access_beacons && f->player_free && (Sint32)(f->ticks - S.bal_next_beacon) >= 0) {
        float dx = (a->world.position.x - f->px) / UNIT_F;
        float dz = (a->world.position.z - f->pz) / UNIT_F;
        if (dx * dx + dz * dz < 15.0f * 15.0f) {
            pc_access_beacon(dx, dz, 1320.0f, PC_ACCESS_WAVE_SINE);
        }
        S.bal_next_beacon = f->ticks + 1500;
    }
}

/* ------------------------------------------------------------------------- */
/* Snowman                                                                   */
/* ------------------------------------------------------------------------- */

static void snowman_update(const PCAFrame* f, GAME_PLAY* play, PLAYER_ACTOR* pl) {
    SNOWMAN_ACTOR* head;
    SNOWMAN_ACTOR* body = NULL;
    float best = 1e9f;
    int entering = S.prev_idx != mPlayer_INDEX_PUSH_SNOWBALL;
    ACTOR* a;
    int guard = 0;

    /* the last spoken values survive short stops: pushing restarts constantly */
    if (f->main_index != mPlayer_INDEX_PUSH_SNOWBALL) {
        return;
    }
    head = (SNOWMAN_ACTOR*)(uintptr_t)pl->main_data.push_snowball.label;
    if (!actor_in_part(play, (ACTOR*)head, ACTOR_PART_BG) || head->actor_class.id != mAc_PROFILE_SNOWMAN) {
        return;
    }
    /* the other ball (different part, not yet combined): the pushed ball becomes the head */
    for (a = play->actor_info.list[ACTOR_PART_BG].actor; a != NULL && guard < 256; a = a->next_actor, guard++) {
        SNOWMAN_ACTOR* s = (SNOWMAN_ACTOR*)a;
        float dx, dz, d;
        if (a->id != mAc_PROFILE_SNOWMAN || a == (ACTOR*)head || a->ct_proc != NULL || a->mv_proc == NULL) {
            continue;
        }
        if ((s->flags & aSMAN_FLAG_COMBINED) || s->snowman_part == head->snowman_part) {
            continue;
        }
        dx = a->world.position.x - head->actor_class.world.position.x;
        dz = a->world.position.z - head->actor_class.world.position.z;
        d = dx * dx + dz * dz;
        if (d < best) {
            best = d;
            body = s;
        }
    }

    if (body == NULL || body->actor_class.scale.x <= 0.0f) {
        int pct = (int)(head->normalized_scale * 10.0f + 0.5f) * 10;
        Uint32 since = f->ticks - S.snow_said;
        if ((pct != S.snow_pct && since >= 1500) || (entering && since >= 8000)) {
            pca_sayf(PCA_F_AMBIENT, "%sSnowball %d percent", entering ? "Pushing. " : "", pct);
            S.snow_pct = pct;
            S.snow_band = -1;
            S.snow_said = f->ticks;
        }
        return;
    }
    {
        /* score = head scale / body scale, best at 0.85 (ac_snowman.c:1217) */
        float ratio = head->actor_class.scale.x / body->actor_class.scale.x;
        int pct = (int)(ratio * 100.0f + 0.5f);
        int band;
        static const char* const advice[] = {
            "much smaller than the other ball, keep rolling",
            "a bit small, roll a little more",
            "perfect head size, push it onto the other ball",
            "slightly big. Push it on now, or roll the other ball a little bigger first",
            "bigger than the other ball. Make this the body: push the smaller ball into it instead",
        };

        if (ratio < 0.60f) band = 0;
        else if (ratio < 0.80f) band = 1;
        else if (ratio <= 0.90f) band = 2;
        else if (ratio <= 1.0f) band = 3;
        else band = 4;

        Uint32 since = f->ticks - S.snow_said;
        if ((band != S.snow_band && since >= 1200) || (entering && since >= 8000)) {
            if (pca_verbosity() >= 1) {
                pca_sayf(PCA_F_AMBIENT | PCA_F_INTERRUPT, "Head %d percent of body, %s", pct, advice[band]);
            } else {
                pca_sayf(PCA_F_AMBIENT | PCA_F_INTERRUPT, "%d percent, %s", pct, advice[band]);
            }
            pca_log("MECH snowman ratio %.2f band %d", ratio, band);
            S.snow_band = band;
            S.snow_pct = -1;
            S.snow_said = f->ticks;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Radio exercise (aerobics)                                                 */
/* ------------------------------------------------------------------------- */

/* Mirrors Player_actor_Check_InBlockRadioExercise for VERSION 0 (GAFE01,
 * m_player_common.c_inc:8163-8189), read-only: while an aerobics event runs
 * only the shrine acre counts, otherwise a room with the exercise BGM. */
static int aerobics_here(const PCAFrame* f) {
    if (mEv_check_status(mEv_EVENT_MORNING_AEROBICS, mEv_STATUS_RUN) ||
        mEv_check_status(mEv_EVENT_SPORTS_FAIR_AEROBICS, mEv_STATUS_RUN)) {
        int bx, bz, pbx, pbz;
        xyz_t pos;

        if (f->indoors) {
            return 0;
        }
        pos.x = f->px;
        pos.y = f->py;
        pos.z = f->pz;
        if (mFI_BlockKind2BkNum(&bx, &bz, mRF_BLOCKKIND_SHRINE) && mFI_Wpos2BlockNum(&pbx, &pbz, pos)) {
            return pbx == bx && pbz == bz;
        }
        return 0;
    }
    return f->indoors && aMR_RadioBgmNow();
}

static void aerobics_update(const PCAFrame* f, PLAYER_ACTOR* pl) {
    if (!S.aero_prompted && f->player_free && aerobics_here(f)) {
        const PCKeybindings* kb = &g_pc_keybindings;
        char up[32], down[32], left[32], right[32];

        /* C-stick sectors (m_player_controller.c_inc:181-223, gaps Q7) and the
         * gesture table (m_player_common.c_inc:8289-8306), oldest input first */
        snprintf(up, sizeof(up), "%s", key_name(kb->cstick_up));
        snprintf(down, sizeof(down), "%s", key_name(kb->cstick_down));
        snprintf(left, sizeof(left), "%s", key_name(kb->cstick_left));
        snprintf(right, sizeof(right), "%s", key_name(kb->cstick_right));
        pca_sayf(PCA_F_AMBIENT,
                 "Radio exercise is playing. Stand still with empty hands and flick the C-stick keys %s, %s, %s and "
                 "%s: tap one, let go, then tap again. Moves: %s then %s; %s twice; %s twice; %s then %s; %s twice; "
                 "%s then %s. Hold two keys for diagonals. Rolling through all eight directions in a circle, "
                 "starting at %s, does a big move.",
                 up, down, left, right, /* the four keys */
                 down, up,              /* type1 {6,0,3} */
                 up,                    /* type3 {3,0,3} */
                 left,                  /* type5 {2,0,2} */
                 right, left,           /* type5 {1,0,2} */
                 right,                 /* type5 {1,0,1} */
                 left, right,           /* type5 {2,0,1} */
                 down);                 /* type7 {6,8,2,5,3,4,1,7} */
        S.aero_prompted = 1;
        pca_log("MECH aerobics prompt");
    }
    if (f->main_index == mPlayer_INDEX_RADIO_EXERCISE) {
        int cmd = pl->main_data.radio_exercise.cmd;
        if (S.prev_idx != mPlayer_INDEX_RADIO_EXERCISE || cmd != S.aero_cmd) {
            pc_access_cue(PC_ACCESS_CUE_PICKUP, 0.0f);
            S.aero_cmd = cmd;
        }
    } else {
        S.aero_cmd = -1;
    }
}

/* ------------------------------------------------------------------------- */
/* Shovel: what a press did, the unit it acts on, planting                   */
/* ------------------------------------------------------------------------- */

/* Results of the player's own shovel press. USER keeps the facing reader's automatic
 * read (it names the hole once the player is free again) from cutting them off. */
#define SCOOP_SAY (PCA_F_INTERRUPT | PCA_F_USER)

/* The unit a shovel press acts on, the game's own pick (mPlib_Check_scoop_after,
 * m_player_lib.c:2945-3080): of the 8 neighbours the one whose centre is closest in
 * angle to the facing; a diagonal only when not walled on both sides and under 63
 * units away. A read-only copy of the selection: the game's function itself must not
 * run on a poll (mFI_GetDigStatus keeps the last dig spot for the golden shovel's
 * bells). Outdoors only. */
static int scoop_unit_of(const ACTOR* pa, int* out_ux, int* out_uz) {
    static const int add[8][2] = {
        { -1, -1 }, { 0, -1 }, { 1, -1 }, { -1, 0 }, { 1, 0 }, { -1, 1 }, { 0, 1 }, { 1, 1 },
    };
    static const int sides[8][2] = { { 1, 3 }, { 0, 0 }, { 1, 4 }, { 0, 0 }, { 0, 0 }, { 3, 6 }, { 0, 0 }, { 4, 6 } };
    static const int ortho[4] = { 1, 3, 4, 6 };
    xyz_t ppos = pa->world.position;
    xyz_t center, upos[8];
    int exist[8], diff[8];
    int pux, puz, idx = 0, min_a = 0x10000;
    int yaw = pa->shape_info.rotation.y;

    if (Common_Get(field_type) != mFI_FIELDTYPE2_FG || !mFI_Wpos2UtNum(&pux, &puz, ppos)) {
        return 0;
    }
    mFI_UtNum2CenterWpos(&center, pux, puz);
    for (int i = 0; i < 8; i++) {
        int nx = pux + add[i][0];
        int nz = puz + add[i][1];

        exist[i] = mFI_UtNum2CenterWpos(&upos[i], nx, nz);
        upos[i].y = ppos.y;
        if (!exist[i]) {
            /* sic: the game's own fallback for units off the field */
            upos[i].x = center.x + nx * UNIT_F;
            upos[i].z = center.z + nz * UNIT_F;
        }
    }
    for (int i = 0; i < 8; i++) {
        int d = abs((int)atans_table(upos[i].z - ppos.z, upos[i].x - ppos.x) - yaw);

        if (d > 0x8000) {
            d = 0x10000 - d;
        }
        diff[i] = d;
        if (min_a > d) {
            min_a = d;
            idx = i;
        }
    }
    if (idx == 0 || idx == 2 || idx == 5 || idx == 7) {
        f32 base_y = mCoBG_GetBgY_OnlyCenter_FromWpos2(upos[idx], 0.0f);
        float dx = upos[idx].x - ppos.x;
        float dz = upos[idx].z - ppos.z;
        int walled = 1;

        for (int k = 0; k < 2; k++) {
            int s = sides[idx][k];
            f32 g0, g1;

            if (!exist[s]) {
                walled = 0;
                continue;
            }
            g0 = mCoBG_GetBgY_OnlyCenter_FromWpos2(upos[s], 0.0f);
            g1 = mCoBG_Wpos2BgUtCenterHeight_AddColumn(upos[s]);
            if (!(g0 != g1 && base_y < g1)) {
                walled = 0;
            }
        }
        if (walled || dx * dx + dz * dz >= 63.245553f * 63.245553f) {
            min_a = 0x10000;
            for (int k = 0; k < 4; k++) {
                if (min_a > diff[ortho[k]]) {
                    min_a = diff[ortho[k]];
                    idx = ortho[k];
                }
            }
        }
    }
    *out_ux = pux + add[idx][0];
    *out_uz = puz + add[idx][1];
    return 1;
}

static int shovel_equipped(void) {
    int e = equipped_item();
    return e == ITM_SHOVEL || e == ITM_GOLDEN_SHOVEL;
}

int pca_mech_scoop_unit(int* ux, int* uz) {
    if (ux == NULL || uz == NULL || g_pca.game_class != PCA_GAME_PLAY || g_pca.player == NULL || !shovel_equipped()) {
        return 0;
    }
    return scoop_unit_of((const ACTOR*)g_pca.player, ux, uz);
}

static void decapitalize(char* s) {
    if (s && s[0] >= 'A' && s[0] <= 'Z' && !(s[1] >= 'A' && s[1] <= 'Z')) {
        s[0] = (char)(s[0] - 'A' + 'a');
    }
}

static void unit_of_pos(const xyz_t* p, int* ux, int* uz) {
    *ux = (int)(p->x / UNIT_F);
    *uz = (int)(p->z / UNIT_F);
}

/* "1 north, 1 east" for a unit the shovel acted on that is not the one straight ahead
 * (the one F names), "" for that one. */
static void scoop_where(const PCAFrame* f, int ux, int uz, char* out, int size) {
    static const int dx4[4] = { 0, 1, 0, -1 }; /* PCA_DIR_S, E, N, W */
    static const int dz4[4] = { 1, 0, -1, 0 };

    out[0] = '\0';
    if (ux == f->ux + dx4[f->dir4 & 3] && uz == f->uz + dz4[f->dir4 & 3]) {
        return;
    }
    pca_describe_offset(ux - f->ux, uz - f->uz, out, size);
}

/* Why the shovel bounced off a unit holding nothing the world module names
 * (mPlib_Check_scoop_after, m_player_lib.c:3134-3320): ground far above the player (the
 * column test: a cliff); ground that takes no hole (mCoBG_CheckHole: the grass along cliffs
 * and some paths looks like any other); otherwise a wall between the player and the spot (the
 * game's line check), for a diagonal spot often a tree or rock on one of the two units beside
 * it. Read-only. */
static void reflect_reason(const PCAFrame* f, const xyz_t* p, int ux, int uz, char* out, int size) {
    char t[64];

    if (p->y - f->py > 20.0f) {
        snprintf(out, size, "cliff");
        return;
    }
    if (!mCoBG_CheckHole(*p)) {
        pca_world_terrain_name(ux, uz, t, sizeof(t));
        if (!t[0] || strstr(t, "grass") || strstr(t, "dirt") || strstr(t, "sand") || strstr(t, "soil")) {
            snprintf(out, size, "hard ground");
        } else {
            snprintf(out, size, "%s", t);
        }
        return;
    }
    if (ux != f->ux && uz != f->uz) {
        const int sx[2] = { ux, f->ux };
        const int sz[2] = { f->uz, uz };

        for (int k = 0; k < 2; k++) {
            char nm[96];
            int cat = pca_world_describe_unit(sx[k], sz[k], nm, sizeof(nm));

            if (nm[0] && (cat == PCA_CAT_TREE || cat == PCA_CAT_ROCK || cat == PCA_CAT_SIGN ||
                          cat == PCA_CAT_BUILDING || cat == PCA_CAT_DOOR || cat == PCA_CAT_POI)) {
                decapitalize(nm);
                snprintf(out, size, "%.80s in the way", nm);
                return;
            }
        }
    }
    snprintf(out, size, "something in the way");
}

/* First frame of a shovel action: what the press did (mPlib_Check_scoop_after picked it). */
static void scoop_begin(const PCAFrame* f, PLAYER_ACTOR* pl, int idx) {
    char nm[96], where[64];
    int ux, uz;

    nm[0] = '\0';
    switch (idx) {
        case mPlayer_INDEX_DIG_SCOOP: {
            /* flowers, weeds, saplings and stumps are thrown away, never pocketed
             * (Put_Hole_Dig_scoop -> fly_entry_proc) */
            u16 item = pl->main_data.dig_scoop.item;

            unit_of_pos(&pl->main_data.dig_scoop.target_pos, &ux, &uz);
            scoop_where(f, ux, uz, where, sizeof(where));
            if (item != EMPTY_NO && item != SHINE_SPOT) {
                pca_world_describe_unit(ux, uz, nm, sizeof(nm));
                decapitalize(nm);
                pca_sayf(SCOOP_SAY, "Removed %s%s%s, leaving a hole", nm[0] ? nm : "a plant", where[0] ? " " : "",
                         where);
            } else {
                /* the facing reader names the hole itself once it opens ("Hole, diagonal
                 * north-east"): it reads the shovel's target, diagonals included */
                int sx = -1, sz = -1;
                int read = g_pc_settings.access_facing_read && scoop_unit_of((ACTOR*)pl, &sx, &sz) && sx == ux &&
                           sz == uz;

                if (!read) {
                    pca_sayf(SCOOP_SAY, "Dug a hole%s%s", where[0] ? " " : "", where);
                }
            }
            pca_log("MECH dig at %d,%d item 0x%04X", ux, uz, item);
            break;
        }
        case mPlayer_INDEX_FILL_SCOOP:
            unit_of_pos(&pl->main_data.fill_scoop.target_pos, &ux, &uz);
            scoop_where(f, ux, uz, where, sizeof(where));
            pca_sayf(SCOOP_SAY, "Filled the hole%s%s", where[0] ? " " : "", where);
            break;
        case mPlayer_INDEX_REFLECT_SCOOP: {
            ACTOR* hit = pl->main_data.reflect_scoop.reflect_actor_p;
            const xyz_t* p = &pl->main_data.reflect_scoop.target_pos;

            unit_of_pos(p, &ux, &uz);
            scoop_where(f, ux, uz, where, sizeof(where));
            pc_access_cue(PC_ACCESS_CUE_FAIL, 0.0f);
            if (hit != NULL && hit->id == mAc_PROFILE_SNOWMAN) {
                pca_say("Hit the snowball", SCOOP_SAY);
            } else if (hit != NULL && hit->id == mAc_PROFILE_BALL) {
                pca_say("Hit the ball", SCOOP_SAY);
            } else {
                /* trees, rocks and buildings by name; otherwise why plain-looking ground
                 * bounced (reflect_reason) */
                pca_world_describe_unit(ux, uz, nm, sizeof(nm));
                if (!nm[0]) {
                    reflect_reason(f, p, ux, uz, nm, sizeof(nm));
                }
                decapitalize(nm);
                if (where[0]) {
                    pca_sayf(SCOOP_SAY, "Can't dig %s, %s", where, nm[0] ? nm : "blocked");
                } else {
                    pca_sayf(SCOOP_SAY, "Can't dig there, %s", nm[0] ? nm : "blocked");
                }
            }
            /* the bounce pushes the player back, sometimes onto the next unit */
            S.knock_ux = f->ux;
            S.knock_uz = f->uz;
            S.knock_frames = 1;
            pca_log("MECH shovel bounced at %d,%d '%s'", ux, uz, nm);
            break;
        }
        case mPlayer_INDEX_AIR_SCOOP:
            /* water, a drop, a villager in the way or the edge of the map */
            if (scoop_unit_of((ACTOR*)pl, &ux, &uz) &&
                pca_world_describe_unit(ux, uz, nm, sizeof(nm)) == PCA_CAT_WATER && nm[0]) {
                decapitalize(nm);
                pca_sayf(SCOOP_SAY, "Can't dig in the %s", nm);
            } else {
                pca_say("Nothing to dig there", SCOOP_SAY);
            }
            break;
        case mPlayer_INDEX_GET_SCOOP:
            /* the find dialogue names it; the show pose then turns the player south */
            unit_of_pos(&pl->main_data.get_scoop.target_pos, &S.hole_ux, &S.hole_uz);
            S.hole_pending = 1;
            break;
        case mPlayer_INDEX_PUTIN_SCOOP: {
            mActor_name_t* hole;

            unit_of_pos(&pl->main_data.putin_scoop.target_pos, &S.putin_ux, &S.putin_uz);
            hole = mFI_UtNum2UtFG(S.putin_ux, S.putin_uz);
            S.putin_hole = hole != NULL ? *hole : EMPTY_NO;
            S.putin_item = pl->main_data.putin_scoop.item;
            S.putin_pending = 1;
            S.plant_watch_until = 0; /* reported here, not by the planting watch */
            break;
        }
        default:
            break;
    }
}

/* What a hole grows from the item put in (bIT_common_bury_after, bg_item_common.c_inc:588-650),
 * named the way the facing reader names the plant: fruit a fruit tree sapling, money or a
 * shovel in a shining spot a sapling, bags their flower, saplings themselves. 0 when the item
 * is just buried. */
static int bury_plant_name(u16 item, u16 hole, char* out, int size) {
    static const struct { u16 item; const char* name; } fruit[] = {
        { ITM_FOOD_APPLE, "an apple sapling" },  { ITM_FOOD_CHERRY, "a cherry sapling" },
        { ITM_FOOD_PEAR, "a pear sapling" },     { ITM_FOOD_PEACH, "a peach sapling" },
        { ITM_FOOD_ORANGE, "an orange sapling" }, { ITM_FOOD_COCONUT, "a palm sapling" },
    };
    char nm[64];
    int n;

    for (int i = 0; i < (int)(sizeof(fruit) / sizeof(fruit[0])); i++) {
        if (item == fruit[i].item) {
            snprintf(out, size, "%s", fruit[i].name);
            return 1;
        }
    }
    if (hole == HOLE_SHINE && (money_value(item) != 0 || item == ITM_SHOVEL)) {
        /* a money tree only with the spoiler setting (world's tree_name says so too) */
        snprintf(out, size, item == ITM_SHOVEL ? "a golden sapling" : "a sapling");
        return 1;
    }
    if (item >= ITM_WHITE_PANSY_BAG && item <= ITM_YELLOW_TULIP_BAG) {
        /* "white pansy bag" -> "a white pansy" */
        pca_text_item_name(nm, sizeof(nm), item);
        n = (int)strlen(nm);
        if (n > 4 && strcmp(nm + n - 4, " bag") == 0) {
            nm[n - 4] = '\0';
            snprintf(out, size, "%s %s", strchr("aeiou", nm[0]) != NULL ? "an" : "a", nm);
        } else {
            snprintf(out, size, "%s", nm[0] ? nm : "flowers");
        }
        return 1;
    }
    if (item == ITM_SAPLING || item == ITM_CEDAR_SAPLING) {
        pca_text_item_name_article(out, size, item);
        return out[0] != '\0';
    }
    return 0;
}

/* Bury / Plant into a hole finished. The hole turns into the plant or the buried spot a few
 * frames later, so the result is worked out from the item rather than read back. */
static void putin_end(const PCAFrame* f) {
    char nm[96], where[64];

    if (!S.putin_pending) {
        return;
    }
    S.putin_pending = 0;
    scoop_where(f, S.putin_ux, S.putin_uz, where, sizeof(where));
    if (bury_plant_name(S.putin_item, S.putin_hole, nm, sizeof(nm))) {
        pca_sayf(SCOOP_SAY, "Planted %s%s%s", nm, where[0] ? " " : "", where);
    } else {
        pca_text_item_name_article(nm, sizeof(nm), S.putin_item);
        pca_sayf(SCOOP_SAY, "Buried %s%s%s", nm[0] ? nm : "it", where[0] ? " " : "", where);
    }
    /* the facing reader would follow with "Cherry sapling" or "Buried spot" */
    named_unit(S.putin_ux, S.putin_uz);
}

/* Per frame: knockback onto another unit, and where the hole is after the show pose. */
static void shovel_update(const PCAFrame* f, PLAYER_ACTOR* pl) {
    int idx = f->main_index;

    if (S.knock_frames > 0) {
        if ((idx != mPlayer_INDEX_REFLECT_SCOOP && idx != mPlayer_INDEX_WAIT) || pca_pad_user_stick()) {
            S.knock_frames = 0;
        } else if (f->ux != S.knock_ux || f->uz != S.knock_uz) {
            char off[64];

            pca_describe_offset(f->ux - S.knock_ux, f->uz - S.knock_uz, off, sizeof(off));
            pca_sayf(PCA_F_USER, "Knocked back %s", off);
            S.knock_frames = 0;
        } else if (idx != mPlayer_INDEX_REFLECT_SCOOP && ++S.knock_frames > 15) {
            S.knock_frames = 0;
        }
    }

    /* Get_scoop turns the player to face south (m_player_main_get_scoop.c_inc:81-85), so
     * F names another unit and the next press digs a new hole instead of filling */
    if (S.hole_pending && f->player_free) {
        S.hole_pending = 0;
        if (idx == mPlayer_INDEX_WAIT) {
            static const int dx4[4] = { 0, 1, 0, -1 };
            static const int dz4[4] = { 1, 0, -1, 0 };
            int sx = f->ux + dx4[f->dir4 & 3];
            int sz = f->uz + dz4[f->dir4 & 3];

            if (shovel_equipped()) {
                scoop_unit_of((ACTOR*)pl, &sx, &sz);
            }
            if (sx != S.hole_ux || sz != S.hole_uz) {
                char off[64];

                pca_describe_offset(S.hole_ux - f->ux, S.hole_uz - f->uz, off, sizeof(off));
                pca_sayf(SCOOP_SAY, "Now facing %s; the hole is %s", compass8(f->yaw), off[0] ? off : "here");
            }
        }
    }
}

static int planted_fg(u16 it) {
    return (it >= FLOWER_PANSIES0 && it <= FLOWER_TULIP2) || it == TREE_SAPLING || it == CEDAR_TREE_SAPLING;
}

static int ftr_unit_name(int ux, int uz, int layer, char* out, int size, int* id);

/* FG item of a unit for the drop watch: outdoors the field (layer 0 only); in a room layer 0
 * (the floor) or 1 (on top of furniture), room units. RSV_NO when there is none. */
static u16 watch_fg(int indoors, int ux, int uz, int layer) {
    mActor_name_t* fg;

    if (!indoors) {
        if (layer != mCoBG_LAYER0) {
            return RSV_NO;
        }
        fg = mFI_UtNum2UtFG(ux, uz);
        return fg != NULL ? *fg : RSV_NO;
    }
    if (ux < 0 || uz < 0 || ux >= UT_X_NUM || uz >= UT_Z_NUM) {
        return RSV_NO;
    }
    fg = mFI_BkNum2UtFGTop_layer(0, 0, layer);
    return fg != NULL ? fg[uz * UT_X_NUM + ux] : RSV_NO;
}

/* The unit of the watched 3x3 that gained what the closed menu planted or dropped, -1 if none
 * yet. *layer: 1 when it stands on furniture (rooms). Outdoors a flower or sapling, or an item
 * on a unit that was empty; in a player room an item (furniture is reported when it is built,
 * ftr_place_report). */
static int plant_watch_find(int* layer, u16* item) {
    for (int i = 0; i < 9; i++) {
        int ux = S.plant_cx + i % 3 - 1;
        int uz = S.plant_cz + i / 3 - 1;

        for (int l = mCoBG_LAYER0; l <= (S.plant_indoors ? mCoBG_LAYER1 : mCoBG_LAYER0); l++) {
            u16 snap = l == mCoBG_LAYER0 ? S.plant_snap[i] : S.plant_snap1[i];
            u16 it = watch_fg(S.plant_indoors, ux, uz, l);

            if (it == snap) {
                continue;
            }
            if (S.plant_indoors) {
                if (snap != EMPTY_NO || ITEM_NAME_GET_TYPE(it) != NAME_TYPE_ITEM1) {
                    continue;
                }
            } else if (!planted_fg(it) && (snap != EMPTY_NO || it == EMPTY_NO || it == RSV_NO ||
                                           (it >= HOLE_START && it <= HOLE_END) || it == HOLE_SHINE)) {
                continue;
            }
            *layer = l;
            *item = it;
            return i;
        }
    }
    return -1;
}

/* Plant or drop from the pockets (mTG_plant_proc / mTG_exchange_proc / Drop, through
 * mTG_search_put_pos2): the game puts it at the player's feet, or the first free unit
 * round them (diagonals too, never stone). Snapshot the 3x3 while the menu is open;
 * after it closes, say where a flower, sapling or dropped item appeared. A drop marks
 * the unit RSV_NO at once and writes the item when it lands (bIT_actor_player_drop_entry).
 * In a player room an item that is not furniture is thrown the same way by the shop goods
 * actor (mTG_room_put_proc, Shop_Goods_Actor_player_drop_entry): onto a table ahead (layer 1)
 * when there is room on it, else onto the floor round the player. */
static void plant_watch_update(const PCAFrame* f) {
    int room = f->indoors && Common_Get(field_type) == mFI_FIELDTYPE2_PLAYER_ROOM;
    int i, layer = mCoBG_LAYER0;
    u16 it = EMPTY_NO;

    if (f->indoors && !room) {
        S.plant_snap_valid = 0;
        S.plant_watch_until = 0;
        return;
    }
    if (f->menu_open) {
        /* as the menu opened: the plant may land while it is still closing */
        if (!S.plant_snap_valid) {
            for (i = 0; i < 9; i++) {
                S.plant_snap[i] = watch_fg(room, f->ux + i % 3 - 1, f->uz + i / 3 - 1, mCoBG_LAYER0);
                S.plant_snap1[i] = watch_fg(room, f->ux + i % 3 - 1, f->uz + i / 3 - 1, mCoBG_LAYER1);
            }
            S.plant_cx = f->ux;
            S.plant_cz = f->uz;
            S.plant_indoors = room;
            S.plant_snap_valid = 1;
        }
        S.plant_watch_until = 0;
        return;
    }
    if (S.plant_snap_valid) {
        S.plant_snap_valid = 0;
        S.plant_watch_until = f->ticks + 2000;
        if (S.plant_watch_until == 0) {
            S.plant_watch_until = 1;
        }
    }
    if (S.plant_watch_until == 0) {
        return;
    }
    if ((Sint32)(f->ticks - S.plant_watch_until) >= 0 || S.plant_indoors != room) {
        S.plant_watch_until = 0;
        return;
    }
    i = plant_watch_find(&layer, &it);
    if (i >= 0) {
        int ux = S.plant_cx + i % 3 - 1;
        int uz = S.plant_cz + i / 3 - 1;
        int plant = !room && planted_fg(it);
        char nm[96], off[64], base[64];
        int cat = PCA_CAT_NONE;

        nm[0] = '\0';
        if (!room) {
            cat = pca_world_describe_unit(ux, uz, nm, sizeof(nm));
        }
        if (cat == PCA_CAT_NONE || !nm[0]) {
            pca_text_item_name(nm, sizeof(nm), it);
        }
        if (ux == f->ux && uz == f->uz) {
            snprintf(off, sizeof(off), "at your feet");
        } else {
            pca_describe_offset(ux - f->ux, uz - f->uz, off, sizeof(off));
        }
        /* after "Plant. Closed" / "Dropped axe. Closed" */
        if (plant) {
            decapitalize(nm);
            pca_sayf(PCA_F_USER, "Planted %s, %s", nm[0] ? nm : "it", off);
        } else if (cat == PCA_CAT_SIGN) {
            decapitalize(nm);
            pca_sayf(PCA_F_USER, "Put up %s, %s", nm[0] ? nm : "the sign", off);
        } else if (layer == mCoBG_LAYER1 && ftr_unit_name(ux, uz, mCoBG_LAYER0, base, sizeof(base), NULL)) {
            /* the same words as a piece put on a table (ftr_place_report) */
            pca_sayf(PCA_F_USER, "Put %s on the %s %s", nm[0] ? nm : "it", base, off);
        } else {
            capitalize(nm);
            pca_sayf(PCA_F_USER, "%s landed %s", nm[0] ? nm : "It", off);
        }
        pca_log("MECH %s 0x%04X at %d,%d layer %d", plant ? "planted" : "dropped", it, ux, uz, layer);
        named_unit(ux, uz);
        S.plant_watch_until = 0;
    }
}

/* ------------------------------------------------------------------------- */
/* Equipment outside menus (PC D-pad tool keys)                              */
/* ------------------------------------------------------------------------- */

static int is_axe(int e) {
    return e == ITM_AXE || (e >= ITM_AXE_USE_1 && e <= ITM_AXE_USE_7);
}

/* The D-pad tool keys (src/game/m_player.c TrySwitchToolSlot / TryPutawayTool, outdoors
 * while standing or walking) write the equipment directly, and a full pocket only
 * buzzes. Menus announce their own changes, so these sync silently while one is open. */
static void equip_update(const PCAFrame* f, GAME_PLAY* play) {
    Private_c* priv = Common_Get(now_private);
    int e;
    char name[64];

    if (priv == NULL) {
        S.equip_valid = 0;
        return;
    }
    e = priv->equipment;
    if (!S.equip_valid) {
        S.equip_valid = 1;
        S.prev_equip = (u16)e;
        S.dpad_kind = 0;
        return;
    }
    if (f->menu_open || f->msg_open || f->choice_open || f->fading) {
        S.prev_equip = (u16)e;
        S.dpad_kind = 0;
        S.equip_quiet_until = f->ticks + 300; /* a change made as the menu closes is the menu's */
        return;
    }
    if (e != S.prev_equip) {
        int old = S.prev_equip;

        S.prev_equip = (u16)e;
        S.dpad_kind = 0;
        if ((Sint32)(f->ticks - S.equip_quiet_until) < 0) {
            return;
        }
        /* axe wear steps, and the break ("Your axe broke") */
        if (is_axe(old) &&
            (is_axe(e) || (e == EMPTY_NO && (f->main_index == mPlayer_INDEX_SWING_AXE ||
                                             f->main_index == mPlayer_INDEX_BROKEN_AXE ||
                                             S.prev_idx == mPlayer_INDEX_SWING_AXE ||
                                             S.prev_idx == mPlayer_INDEX_BROKEN_AXE)))) {
            return;
        }
        if (e != EMPTY_NO) {
            pca_text_item_name(name, sizeof(name), (u16)e);
            pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "Equipped %s", name[0] ? name : "a tool");
        } else {
            pca_text_item_name(name, sizeof(name), (u16)old);
            if (ITEM_IS_BALLOON(old)) {
                pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "Let go of the %s", name[0] ? name : "balloon");
            } else {
                pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "Put away %s", name[0] ? name : "the tool");
            }
        }
        pca_log("MECH equipment 0x%04X -> 0x%04X", old, e);
        return;
    }

    /* a D-pad press the game turned down changes nothing (same gate as
     * Player_actor_check_and_switch_tool) */
    if (!f->indoors && f->game != NULL && !play->submenu.start_refuse &&
        play->submenu.current_menu_type == mSM_OVL_NONE && play->submenu.menu_type == mSM_OVL_NONE &&
        S.prev_idx >= mPlayer_INDEX_WAIT && S.prev_idx <= mPlayer_INDEX_DASH) {
        u16 trig = f->game->pads[0].on.button;

        if (trig & BUTTON_DDOWN) {
            S.dpad_kind = 1;
            S.dpad_frames = 0;
        } else if (trig & (BUTTON_DLEFT | BUTTON_DRIGHT)) {
            S.dpad_kind = 2;
            S.dpad_frames = 0;
        }
    }
    if (S.dpad_kind == 0) {
        return;
    }
    if (f->main_index == mPlayer_INDEX_TAKEOUT_ITEM || f->main_index == mPlayer_INDEX_PUTIN_ITEM) {
        S.dpad_kind = 0; /* it worked (the same tool again: nothing to say) */
    } else if (++S.dpad_frames >= 3) {
        int kind = S.dpad_kind;

        S.dpad_kind = 0;
        if (kind == 1 && e != EMPTY_NO && mPr_GetPossessionItemIdx(priv, EMPTY_NO) == -1) {
            pca_text_item_name(name, sizeof(name), (u16)e);
            pc_access_cue(PC_ACCESS_CUE_FAIL, 0.0f);
            pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "Pockets full, can't put away the %s", name[0] ? name : "tool");
        } else if (kind == 2) {
            pca_say(e != EMPTY_NO ? "No other tools in your pockets" : "No tools in your pockets",
                    PCA_F_INTERRUPT | PCA_F_USER);
        }
        pca_log("MECH D-pad tool key refused (kind %d)", kind);
    }
}

/* ------------------------------------------------------------------------- */
/* Gifts, rewards and tricks: pockets, clothes and letters outside menus      */
/* ------------------------------------------------------------------------- */

/* NPCs put things in the pockets without a line naming them: Tortimer's gifts, Jack's reward
 * and Jingle's present (aNPC_DEMO_GIVE_ITEM, mPr_SetFreePossessionItem), and Katrina's
 * fortune slip, which goes straight into the letters (ac_ev_miko_move.c_inc aEMK_talk_give).
 * Halloween tricks swap a pocket item for a jack-o'-lantern or jack-in-the-box, or change the
 * clothes (ac_halloween_npc_talk.c_inc aHWN_get_trick_type / aHWN_trick_chg_cloth_talk_proc;
 * ac_ev_pumpkin_talk.c_inc for Jack). Menus name their own changes, and the player's own
 * pickups, catches, digs and tool keys are left out. A change is held until the conversation
 * is over, then said unless a dialogue page around it named the item itself ("This tiki
 * shirt is just for you", "Just 10 turnips?"). Losses are never said: what the player gave
 * away went through the give menu. */

/* The player's own actions that fill the pockets (not gifts). */
static int own_pocket_state(int idx) {
    switch (idx) {
        case mPlayer_INDEX_PICKUP:
        case mPlayer_INDEX_PICKUP_JUMP:
        case mPlayer_INDEX_PICKUP_FURNITURE:
        case mPlayer_INDEX_PICKUP_EXCHANGE:
        case mPlayer_INDEX_PULL_NET:
        case mPlayer_INDEX_NOTICE_NET:
        case mPlayer_INDEX_NOTICE_ROD:
        case mPlayer_INDEX_GET_SCOOP:
        case mPlayer_INDEX_PUTIN_SCOOP:
        case mPlayer_INDEX_TAKEOUT_ITEM:
        case mPlayer_INDEX_PUTIN_ITEM:
        case mPlayer_INDEX_RELEASE_CREATURE:
            return 1;
        default:
            return 0;
    }
}

/* The last dialogue pages, to tell whether the game named the item itself. */
static void dlg_ring_update(const PCAFrame* f) {
    const char* t = pca_dialog_last_text();
    int last = (S.dlg_next + DLG_RING - 1) % DLG_RING;

    if (t == NULL || t[0] == '\0' || strncmp(t, S.dlg_ring[last], sizeof(S.dlg_ring[0]) - 1) == 0) {
        return;
    }
    snprintf(S.dlg_ring[S.dlg_next], sizeof(S.dlg_ring[0]), "%s", t);
    S.dlg_ticks[S.dlg_next] = f->ticks;
    S.dlg_next = (S.dlg_next + 1) % DLG_RING;
}

static int lower_ascii(int c) {
    return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

static int contains_nocase(const char* hay, const char* needle) {
    size_t n = strlen(needle);

    if (n == 0) {
        return 0;
    }
    for (; *hay; hay++) {
        size_t i = 0;

        while (i < n && hay[i] && lower_ascii((unsigned char)hay[i]) == lower_ascii((unsigned char)needle[i])) {
            i++;
        }
        if (i == n) {
            return 1;
        }
    }
    return 0;
}

/* Did a dialogue page shown since `since` name it? */
static int dlg_named(const char* name, Uint32 since) {
    for (int i = 0; i < DLG_RING; i++) {
        if (S.dlg_ring[i][0] && (Sint32)(S.dlg_ticks[i] - since) >= 0 && contains_nocase(S.dlg_ring[i], name)) {
            return 1;
        }
    }
    return 0;
}

static void gifts_snap(MechGifts* G, const Private_c* priv) {
    G->priv = priv;
    memcpy(G->pockets, priv->inventory.pockets, sizeof(G->pockets));
    G->cloth = priv->cloth.item;
    G->cloth_idx = priv->cloth.idx;
    G->equip = priv->equipment;
    for (int i = 0; i < mPr_INVENTORY_MAIL_COUNT; i++) {
        /* mMl_check_not_used_mail: an empty letter slot has font 0xFF */
        G->mail_used[i] = priv->mail[i].content.font != 0xFF;
    }
    G->valid = 1;
}

static void gifts_add(const PCAFrame* f, int kind, u16 old_item, u16 item, int present, int trick, int omikuji) {
    MechGifts* G = &S.gifts;
    MechGiftEv* e;

    pca_log("MECH gift seen: kind %d 0x%04X -> 0x%04X%s%s", kind, old_item, item, present ? " wrapped" : "",
            trick ? " trick" : "");
    if (G->n >= GIFT_Q) {
        return;
    }
    e = &G->ev[G->n++];
    e->kind = (u8)kind;
    e->trick = trick != 0;
    e->present = present != 0;
    e->omikuji = omikuji != 0;
    e->old_item = old_item;
    e->item = item;
    e->ticks = f->ticks;
    /* the whole conversation so far (Redd names the painting half a minute before it is
     * handed over; the window may close for the hand-over), and 20 s before it */
    e->since = (S.conv_start != 0 && (Sint32)(f->ticks - S.conv_start) < 120000 ? S.conv_start : f->ticks) - 20000;
}

/* "a, b and c" */
static void join_names(char* out, int size, char names[][96], int n) {
    int len = 0;

    out[0] = '\0';
    for (int i = 0; i < n && len < size - 1; i++) {
        len += snprintf(out + len, size - len, "%s%s", i == 0 ? "" : (i == n - 1 ? " and " : ", "), names[i]);
    }
}

/* Appends one sentence to buf. */
static void gift_sentence(char* buf, int size, int* len, const char* text) {
    if (*len < size - 1) {
        *len += snprintf(buf + *len, size - *len, "%s%s", *len > 0 ? ". " : "", text);
    }
}

/* The conversation is over: say what changed and was not named. */
static void gifts_say(void) {
    MechGifts* G = &S.gifts;
    char names[GIFT_Q][96];
    char buf[640], line[448], list[400], nm[96], old[96], art[96];
    int len = 0, ngot = 0, nlet = 0, omikuji = 0, trick = 0;

    buf[0] = '\0';
    for (int i = 0; i < G->n; i++) {
        const MechGiftEv* e = &G->ev[i];

        if (e->kind != GIFT_GOT) {
            continue;
        }
        if (e->present) {
            /* the contents stay a surprise, as in the pockets */
            if (!dlg_named("present", e->since)) {
                snprintf(names[ngot++], sizeof(names[0]), "a wrapped present");
            }
            continue;
        }
        pca_text_item_name(nm, sizeof(nm), e->item);
        if (nm[0] && !dlg_named(nm, e->since)) {
            pca_text_item_name_article(names[ngot++], sizeof(names[0]), e->item);
        }
    }
    if (ngot > 0) {
        join_names(list, sizeof(list), names, ngot);
        snprintf(line, sizeof(line), "Got %s", list);
        gift_sentence(buf, sizeof(buf), &len, line);
    }
    for (int i = 0; i < G->n; i++) {
        const MechGiftEv* e = &G->ev[i];

        if (e->kind == GIFT_SWAP || e->kind == GIFT_CLOTH) {
            pca_text_item_name(nm, sizeof(nm), e->item);
            if (!nm[0] || dlg_named(nm, e->since)) {
                continue;
            }
            pca_text_item_name_article(art, sizeof(art), e->item);
            if (e->kind == GIFT_SWAP) {
                pca_text_item_name(old, sizeof(old), e->old_item);
                snprintf(line, sizeof(line), "%sYour %s became %s", e->trick && !trick ? "Tricked! " : "",
                         old[0] ? old : "item", art);
            } else {
                snprintf(line, sizeof(line), "%sYour clothes changed to %s", e->trick && !trick ? "Tricked! " : "",
                         art);
            }
            trick |= e->trick;
            gift_sentence(buf, sizeof(buf), &len, line);
        } else if (e->kind == GIFT_LETTER) {
            if (e->omikuji) {
                omikuji += !dlg_named("fortune slip", e->since);
            } else {
                nlet += !dlg_named("letter", e->since);
            }
        }
    }
    if (omikuji > 0) {
        gift_sentence(buf, sizeof(buf), &len, "Got a fortune slip, in your letters");
    }
    if (nlet > 0) {
        snprintf(line, sizeof(line), nlet == 1 ? "Got a letter, in your letters" : "Got %d letters, in your letters",
                 nlet);
        gift_sentence(buf, sizeof(buf), &len, line);
    }
    G->n = 0;
    if (len > 0) {
        /* queued behind the last page of the conversation */
        pca_say(buf, 0);
        pca_log("MECH gift: %s", buf);
    }
}

/* Per frame: compare the pockets, clothes and letters with the last frame. */
static void gifts_update(const PCAFrame* f, PLAYER_ACTOR* pl) {
    MechGifts* G = &S.gifts;
    Private_c* priv = Common_Get(now_private);

    dlg_ring_update(f);
    if (f->msg_open && !S.conv_open) {
        S.conv_start = f->ticks ? f->ticks : 1;
    }
    S.conv_open = f->msg_open;
    if (priv == NULL) {
        G->valid = 0;
        G->n = 0;
        return;
    }
    if (f->paused) {
        return;
    }
    if (!G->valid || G->priv != priv) {
        gifts_snap(G, priv);
        G->n = 0;
        return;
    }
    /* still in the conversation: talking, handing over or being handed something (the
     * window can close for the hand-over), or the prank pose */
    if (f->menu_open || f->msg_open || f->choice_open || f->main_index == mPlayer_INDEX_TALK ||
        (f->main_index >= mPlayer_INDEX_RECIEVE_WAIT && f->main_index <= mPlayer_INDEX_GIVE_WAIT) ||
        f->main_index == mPlayer_INDEX_CHANGE_CLOTH) {
        G->settle = f->ticks;
    }
    if (f->menu_open || f->fading) {
        /* menus say what they change; a scene wipe is no gift, and the scene change after
         * it would drop what is still waiting to be said */
        if (f->fading && G->n > 0) {
            gifts_say();
        }
        gifts_snap(G, priv);
        G->quiet_until = f->ticks + 400;
        return;
    }
    if (priv->equipment != G->equip || own_pocket_state(f->main_index) || own_pocket_state(S.prev_idx) ||
        (Sint32)(f->ticks - G->quiet_until) < 0) {
        /* the tool keys swap the equipment with a pocket in one go (TrySwitchToolSlot) */
        gifts_snap(G, priv);
        return;
    }

    for (int i = 0; i < mPr_POCKETS_SLOT_COUNT; i++) {
        u16 was = G->pockets[i];
        u16 now = priv->inventory.pockets[i];

        if (now == was || now == EMPTY_NO) {
            continue;
        }
        if (was == EMPTY_NO) {
            gifts_add(f, GIFT_GOT, was, now,
                      mPr_GET_ITEM_COND(priv->inventory.item_conditions, i) == mPr_ITEM_COND_PRESENT, 0, 0);
        } else {
            /* the trick sets the player's demo order 0xFD (trick pose) with the swap */
            gifts_add(f, GIFT_SWAP, was, now, 0, mDemo_Get_OrderValue(mDemo_ORDER_PLAYER, 0) == 0xFD, 0);
        }
        G->settle = f->ticks;
    }
    if (priv->cloth.item != G->cloth || priv->cloth.idx != G->cloth_idx) {
        /* a trick dresses the player in the prank pose (try_on FALSE: mPlayer_ANIM_ITAZURA1) */
        gifts_add(f, GIFT_CLOTH, G->cloth, priv->cloth.item, 0,
                  f->main_index == mPlayer_INDEX_CHANGE_CLOTH && pl->animation0_idx == mPlayer_ANIM_ITAZURA1, 0);
        G->settle = f->ticks;
    }
    for (int i = 0; i < mPr_INVENTORY_MAIL_COUNT; i++) {
        if (!G->mail_used[i] && priv->mail[i].content.font != 0xFF) {
            gifts_add(f, GIFT_LETTER, EMPTY_NO, EMPTY_NO, 0, 0,
                      priv->mail[i].content.mail_type == mMl_TYPE_OMIKUJI);
            G->settle = f->ticks;
        }
    }
    gifts_snap(G, priv);

    if (G->n > 0 && (Sint32)(f->ticks - G->settle) >= 500) {
        gifts_say();
    }
}

/* "Let it go" with full pockets (NOTICE_ROD / NOTICE_NET choice -> RELEASE_CREATURE):
 * no text follows in the game. From the pockets screen the menu says it instead. */
static void release_said(GAME_PLAY* play, PLAYER_ACTOR* pl) {
    ACTOR* who = pl->main_data.release_creature.release_actor_p;
    char name[64];

    name[0] = '\0';
    if (pl->main_data.release_creature.type == mPlayer_CREATURE_GYOEI) {
        GYOEI_ACTOR* gy = (GYOEI_ACTOR*)find_actor(play, mAc_PROFILE_GYOEI, ACTOR_PART_CONTROL);
        const aGYO_CTRL_ACTOR* c = fish_from_child(gy, who);
        /* the caught fish's slot is usually cleared by now: the species seen at the hook */
        int type = c != NULL ? c->gyo_type : S.hooked_type;

        if (type >= 0 && type < aGYO_TYPE_NUM) {
            pca_text_item_name(name, sizeof(name), (u16)(ITM_FISH_START + type));
        }
    } else if (who != NULL && pl->main_data.release_creature.type == mPlayer_CREATURE_INSECT) {
        aINS_CTRL_ACTOR* ctrl = (aINS_CTRL_ACTOR*)find_actor(play, mAc_PROFILE_INSECT, ACTOR_PART_CONTROL);

        for (int i = 0; ctrl != NULL && i < aINS_ACTOR_NUM; i++) {
            if ((ACTOR*)&ctrl->insect_actor[i] == who) {
                ins_name(&ctrl->insect_actor[i], name, sizeof(name));
                break;
            }
        }
    }
    if (name[0]) {
        pca_sayf(PCA_F_USER, "Released the %s", name);
    } else {
        pca_say("Released it", PCA_F_USER);
    }
}

/* ------------------------------------------------------------------------- */
/* Player state edges: pitfall, stings, axe, tree shake, cast failures       */
/* ------------------------------------------------------------------------- */

static int is_pitfall_index(int idx) {
    return idx >= mPlayer_INDEX_READY_PITFALL && idx <= mPlayer_INDEX_CLIMBUP_PITFALL;
}

static int is_net_index(int idx) {
    return idx >= mPlayer_INDEX_SLIP_NET && idx <= mPlayer_INDEX_PUTAWAY_NET;
}

static void player_edges(const PCAFrame* f, GAME_PLAY* play, PLAYER_ACTOR* pl) {
    int idx = f->main_index;
    int prev = S.prev_idx;

    /* pitfall mash progress: 20 presses to escape (m_player_main_struggle_pitfall.c_inc) */
    if (idx == mPlayer_INDEX_STRUGGLE_PITFALL) {
        float p = pl->main_data.struggle_pitfall.button_presses;
        int step = (int)(p / 2.5f);
        if (step > 8) step = 8;
        if (step > S.pit_step) {
            pc_access_audio_tone(300.0f + 75.0f * (float)step, 50, 0.3f, 0.0f);
            S.pit_step = step;
            if (step >= 4 && !S.pit_half_said) {
                pca_say("Halfway", PCA_F_AMBIENT);
                S.pit_half_said = 1;
            }
        }
    }

    if (idx == prev) {
        return;
    }
    if (prev == mPlayer_INDEX_SHAKE_TREE) {
        shake_end();
    }
    if (prev == mPlayer_INDEX_SWING_AXE) {
        chop_end();
    }
    if (prev == mPlayer_INDEX_PUTIN_SCOOP) {
        putin_end(f);
    }

    switch (idx) {
        case mPlayer_INDEX_AIR_ROD:
            pc_access_cue(PC_ACCESS_CUE_FAIL, 0.0f);
            pca_say("No water there", PCA_F_AMBIENT | PCA_F_INTERRUPT);
            break;
        case mPlayer_INDEX_CAST_ROD:
            S.cast_yaw = f->yaw;
            S.cast_yaw_valid = 1;
            S.hooked_type = -1;
            break;
        case mPlayer_INDEX_COLLECT_ROD:
            /* empty line reeled in. RELAX_ROD turned the player after the drifting bobber
             * (Player_actor_SetPlayerAngle_forUki), so the next cast goes elsewhere.
             * Queued: it follows "Too early. It got away". */
            if (S.cast_yaw_valid && abs((s16)(f->yaw - S.cast_yaw)) > 0x1000) {
                pca_sayf(PCA_F_AMBIENT, "Reeled in, now facing %s", compass8(f->yaw));
            } else {
                pca_say("Reeled in", PCA_F_AMBIENT);
            }
            S.cast_yaw_valid = 0;
            break;
        case mPlayer_INDEX_READY_NET:
            /* holding A with the net: a soft tick (spoken too when verbose) */
            if (!is_net_index(prev)) {
                pc_access_audio_tone(520.0f, 40, 0.25f, 0.0f);
                if (pca_verbosity() >= 2) {
                    pca_say("Net ready", PCA_F_AMBIENT);
                }
            }
            break;
        case mPlayer_INDEX_STOP_NET:
            /* a swing that caught nothing goes to STOP_NET, a catch to PULL_NET
             * (Player_actor_request_proc_index_fromSwing_net) */
            if (prev == mPlayer_INDEX_SWING_NET) {
                pca_say("Missed", PCA_F_AMBIENT | PCA_F_INTERRUPT);
                S.net_miss_ticks = f->ticks;
            }
            break;
        case mPlayer_INDEX_RELEASE_CREATURE:
            if (prev == mPlayer_INDEX_NOTICE_ROD || prev == mPlayer_INDEX_NOTICE_NET) {
                release_said(play, pl);
            }
            break;
        case mPlayer_INDEX_DIG_SCOOP:
        case mPlayer_INDEX_FILL_SCOOP:
        case mPlayer_INDEX_REFLECT_SCOOP:
        case mPlayer_INDEX_AIR_SCOOP:
        case mPlayer_INDEX_GET_SCOOP:
        case mPlayer_INDEX_PUTIN_SCOOP:
            scoop_begin(f, pl, idx);
            break;
        case mPlayer_INDEX_READY_PITFALL:
        case mPlayer_INDEX_FALL_PITFALL:
        case mPlayer_INDEX_STRUGGLE_PITFALL:
            if (!is_pitfall_index(prev)) {
                S.pit_step = 0;
                S.pit_half_said = 0;
                pc_access_cue(PC_ACCESS_CUE_FAIL, 0.0f);
                pca_sayf(PCA_F_INTERRUPT, "You fell in a pitfall. Press %s repeatedly.", a_key());
                pca_log("MECH pitfall");
            }
            break;
        case mPlayer_INDEX_CLIMBUP_PITFALL:
            pca_say("Climbed out", PCA_F_AMBIENT);
            break;
        case mPlayer_INDEX_STUNG_BEE:
            pc_access_cue(PC_ACCESS_CUE_FAIL, 0.0f);
            pca_say("Stung!", PCA_F_INTERRUPT);
            break;
        case mPlayer_INDEX_STUNG_MOSQUITO:
            pca_say("Bitten by a mosquito", PCA_F_AMBIENT | PCA_F_INTERRUPT);
            break;
        case mPlayer_INDEX_SHAKE_TREE:
            shake_begin(pl);
            break;
        case mPlayer_INDEX_SWING_AXE:
            chop_begin(f, pl);
            break;
        case mPlayer_INDEX_BROKEN_AXE:
            pc_access_cue(PC_ACCESS_CUE_FAIL, 0.0f);
            pca_say("Your axe broke", PCA_F_INTERRUPT);
            S.chop_n = 0;
            break;
        default:
            break;
    }
}

/* ------------------------------------------------------------------------- */
/* Rumble fallback (pc_pad.c PADControlMotor -> core -> here)                */
/* ------------------------------------------------------------------------- */

void pca_on_rumble(int on) {
    int rising = on && !s_rumble_on;

    s_rumble_on = on;
    if (!rising || s_fish.bite_cued) {
        return;
    }
    /* Nibbles also rumble, so only bite states count; this covers a bite the
     * per-frame poll has not seen yet. Use gamePT (g_pca.play may be stale). */
    if (gamePT != NULL && gamePT->exec == play_main && Common_Get(player_actor_exists)) {
        UKI_ACTOR* uki = (UKI_ACTOR*)find_actor((GAME_PLAY*)gamePT, mAc_PROFILE_UKI, ACTOR_PART_BG);
        if (uki != NULL && (uki->gyo_command == 2 || uki->proc == UKI_PROC_BITE || uki->gyo_status == 3) &&
            uki->status != aUKI_STATUS_VIB) {
            float pan = 0.0f;
            if (g_pca.player != NULL) {
                pan = clampf((uki->actor_class.world.position.x - g_pca.px) / UNIT_F / 3.0f, -1.0f, 1.0f);
            }
            fish_bite_cue(pan, "rumble");
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Furniture (indoors): use, grab, push, pull, turn, sit, lie down (gaps G5)  */
/* ------------------------------------------------------------------------- */

/* aMR_MSG_STATE_NONE (src/actor/ac_my_room.c:44, file-local). */
enum { MR_MSG_NONE = 0 };

/* MY_ROOM_ACTOR.state (ac_my_room_move.c_inc:1033, ac_my_room_action.c_inc:427,511,1247,
 * ac_my_room_move.c_inc:1298-1316): 1 A just pressed, 2 pushing, 3 pulling, 4 turning,
 * 6 held, 7 leaning in to push, 8 leaning back to pull (also the storage open demo). */
enum {
    MR_STATE_PRESSED = 1, MR_STATE_PUSHING = 2, MR_STATE_PULLING = 3, MR_STATE_TURNING = 4,
    MR_STATE_HELD = 6, MR_STATE_PUSH_WAIT = 7, MR_STATE_PULL_WAIT = 8
};

/* A held this long (60 FPS frames; the game's own timer, frame-rate aware) grabs instead of
 * using (ac_my_room_move.c_inc:1046-1049). */
#define MR_GRAB_FRAMES 14
/* ms to wait after a tap before saying "Used": a menu, message or open demo answers it instead */
#define MR_TAP_WAIT_MS 200
/* ms facing furniture before the one-time hint, so it queues after the world module names it */
#define MR_HINT_MS 350
/* ms after Space on furniture before saying why nothing started (a hold starts on the next frame) */
#define MR_PRESS_WAIT_MS 150

/* Results of the player's own A / stick presses on furniture. USER keeps the world
 * module's automatic facing read (it names the furniture again once the player lets
 * go facing a new unit) from cutting them off; it queues behind instead. */
#define MR_SAY (PCA_F_INTERRUPT | PCA_F_USER)

static const int s_dx4[4] = { 0, 1, 0, -1 }; /* PCA_DIR_S, E, N, W */
static const int s_dz4[4] = { 1, 0, -1, 0 };
static const char* const s_dir_words[4] = { "south", "east", "north", "west" };

/* A piece reserved by Drop / Put in the pockets (MY_ROOM_ACTOR.rsv_ftr), until it is built. */
typedef struct {
    int pending;
    int free_no;           /* furniture actor index it is built as (rsv_ftr.free_no) */
    int layer;             /* mCoBG_LAYER1: on top of a table */
    int ftr_idx;           /* furniture type (rsv_ftr.ftr_name) */
    int ux, uz;            /* player unit and facing when it was reserved */
    s16 yaw;
    Uint32 until;          /* give up (the build never happened) */
} MechPlace;

typedef struct {
    int active;            /* player in HOLD / PUSH / PULL / ROTATE_FURNITURE */
    int id;                /* furniture actor index (main_data.hold.ftr_no) */
    char name[64];
    int dir;               /* way the player faces (PCA_DIR_*): toward the held side */
    int movable;           /* player house / own cottage (room_info.owner_flag): moves are processed */
    int contact_dir;       /* aMR_CONTACT_DIR_* of the held side */
    int grabbed;           /* "Grabbed" spoken this session */
    int failed;            /* a "can't" was spoken this session */
    int last_move;         /* direction of the previous move this session, -1 none */
    int a_released;        /* A let go at some point this session: a later press is not a grab */
    int answered;          /* a menu, message or demo answered the press this session (diary calendar) */
    s16 switch_timer;      /* my_room->switch_timer on the last frame of the session */
    int prev_push_bubu;
    int prev_pull_bubu;
    int prev_allow_rot;
    int tap_id1;           /* layer-1 piece touched when A came up (a lamp on a table): it gets the tap */
    int tap_dir1;
    Uint32 tap_until;      /* ticks when an unanswered tap is reported as used, 0 = none */
    char tap_name[64];
    int tap_id;
    int tap_contact_dir;
    Uint32 face_since;     /* ticks the player began facing furniture (one-time hint), 0 = not */
    Uint32 fail_next;

    /* Space on furniture outside a session: contact when it was pressed */
    Uint32 press_ticks;    /* 0 = none */
    int press_contact;
    int press_side;        /* aMR_CONTACT_* */
    int press_axis;        /* touched edge runs 0 east-west, 1 north-south */
    float press_lat;       /* middle of the edge minus the player, along the edge (+east / +south) */
    char press_name[64];

    /* Drop / Put */
    u8 prev_rsv[aMR_RSV_FTR_NUM];
    MechPlace place[aMR_RSV_FTR_NUM];
} MechFtr;

/* Wallpaper and carpet of a player house room (MY_INDOOR_ACTOR). */
typedef struct {
    const MY_INDOOR_ACTOR* actor; /* the values below belong to it */
    int wall, floor;
    int wall_orig, floor_orig;
    int query;                    /* Alt+F asked: add the room's carpet and wallpaper */
} MechDecor;

static MechDecor s_decor;

static MechFtr s_ftr;
/* one-time tips, kept for the whole run (not reset between scenes) */
static int s_ftr_hint_given;
static int s_ftr_grab_tip_given;
static int s_ftr_side_tip_given;
static int s_sit_tip_given;
static int s_bed_tip_given;

static int ftr_session_index(int idx) {
    return idx == mPlayer_INDEX_HOLD || idx == mPlayer_INDEX_PUSH || idx == mPlayer_INDEX_PULL ||
           idx == mPlayer_INDEX_ROTATE_FURNITURE;
}

/* aMR_IS_MUSEUM_ROOM (ac_my_room.c:1338): furniture there is not usable. */
static int museum_scene(int scene) {
    return scene == SCENE_MUSEUM_ENTRANCE || scene == SCENE_MUSEUM_ROOM_PAINTING ||
           scene == SCENE_MUSEUM_ROOM_FOSSIL || scene == SCENE_MUSEUM_ROOM_INSECT ||
           scene == SCENE_MUSEUM_ROOM_FISH;
}

/* The room actor behind aMR_CLIP, validated (its destructor clears the clip). */
static MY_ROOM_ACTOR* my_room_get(GAME_PLAY* play) {
    aMR_Clip_c* clip = aMR_CLIP;
    ACTOR* a;

    if (play == NULL || clip == NULL || clip->unitNum2ftrItemNoftrId_proc == NULL) {
        return NULL;
    }
    a = clip->my_room_actor_p;
    if (a == NULL || !actor_in_part(play, a, ACTOR_PART_BG) || a->id != mAc_PROFILE_MY_ROOM) {
        return NULL;
    }
    return (MY_ROOM_ACTOR*)a;
}

/* Furniture actor index (hold / sitdown ftrID, Q8) -> item and the facing of its
 * FG anchor. The game writes the anchor with the new rotation as soon as a move
 * or turn starts (aMR_SetFurniture2FG with angle_y_target), so this is already the
 * result. Read-only: the clip proc only reads the place table. *rot = -1 if unknown. */
static int ftr_lookup(int id, u16* item, int* rot) {
    aMR_Clip_c* clip = aMR_CLIP;
    int found = 0;

    *rot = -1;
    if (clip == NULL || clip->unitNum2ftrItemNoftrId_proc == NULL || id < 0 || id >= aMR_NO_FTR_ID) {
        return 0;
    }
    for (int layer = mCoBG_LAYER0; layer <= mCoBG_LAYER1; layer++) {
        mActor_name_t* fg = mFI_BkNum2UtFGTop_layer(0, 0, layer);

        if (fg == NULL) {
            continue;
        }
        for (int uz = 0; uz < UT_Z_NUM; uz++) {
            for (int ux = 0; ux < UT_X_NUM; ux++) {
                mActor_name_t it = RSV_NO;
                mActor_name_t raw;
                int fid = -1;

                if (!clip->unitNum2ftrItemNoftrId_proc(&it, &fid, ux, uz, layer) || fid != id || !ITEM_IS_FTR(it)) {
                    continue;
                }
                if (!found) {
                    *item = it;
                    found = 1;
                }
                raw = fg[uz * UT_X_NUM + ux];
                if (ITEM_IS_FTR(raw) && (raw & ~3) == (it & ~3)) {
                    *item = (u16)(raw & ~3);
                    *rot = FTR_GET_ROTATION(raw);
                    return 1;
                }
            }
        }
    }
    return found;
}

/* Spoken name of a furniture type index (ftr_actor->name, as in main_data.sitdown.ftrID:
 * ac_my_room_action.c_inc:788,817), via mRmTp_FtrIdx2FtrItemNo (pure). */
static void ftr_type_name(int ftr_idx, char* out, int size) {
    out[0] = '\0';
    if (ftr_idx >= 0 && ftr_idx < FTR_NUM) {
        pca_text_item_name(out, size, mRmTp_FtrIdx2FtrItemNo(ftr_idx, mRmTp_DIRECT_SOUTH));
    }
    if (out[0] == '\0') {
        snprintf(out, size, "furniture");
    }
}

/* Spoken name of a furniture actor index ("furniture" if unknown). */
static void ftr_name(int id, char* out, int size, int* rot) {
    u16 item = EMPTY_NO;
    int r = -1;

    out[0] = '\0';
    if (ftr_lookup(id, &item, &r)) {
        pca_text_item_name(out, size, item);
    }
    if (out[0] == '\0') {
        snprintf(out, size, "furniture");
    }
    if (rot != NULL) {
        *rot = r;
    }
}

/* Furniture on the unit the player faces (layer 0), 0 if none. */
static int facing_furniture(const PCAFrame* f) {
    aMR_Clip_c* clip = aMR_CLIP;
    int fux = f->ux + s_dx4[f->dir4 & 3];
    int fuz = f->uz + s_dz4[f->dir4 & 3];
    mActor_name_t it = RSV_NO;
    int id = 0;

    /* the clip proc masks with & 15, so out-of-room units would wrap */
    if (clip == NULL || clip->unitNum2ftrItemNoftrId_proc == NULL || fux < 0 || fuz < 0 || fux >= UT_X_NUM ||
        fuz >= UT_Z_NUM || mFI_BkNum2UtFGTop_layer(0, 0, mCoBG_LAYER0) == NULL) {
        return 0;
    }
    return clip->unitNum2ftrItemNoftrId_proc(&it, &id, fux, fuz, mCoBG_LAYER0) && ITEM_IS_FTR(it);
}

/* Name (and actor index) of the furniture on a unit and layer; 0 if none. */
static int ftr_unit_name(int ux, int uz, int layer, char* out, int size, int* id) {
    aMR_Clip_c* clip = aMR_CLIP;
    mActor_name_t it = RSV_NO;
    int fid = -1;

    out[0] = '\0';
    if (clip == NULL || clip->unitNum2ftrItemNoftrId_proc == NULL || ux < 0 || uz < 0 || ux >= UT_X_NUM ||
        uz >= UT_Z_NUM || mFI_BkNum2UtFGTop_layer(0, 0, layer) == NULL ||
        !clip->unitNum2ftrItemNoftrId_proc(&it, &fid, ux, uz, layer) || !ITEM_IS_FTR(it)) {
        return 0;
    }
    pca_text_item_name(out, size, it);
    if (out[0] == '\0') {
        snprintf(out, size, "furniture");
    }
    if (id != NULL) {
        *id = fid;
    }
    return 1;
}

/* "W A S D" with the current bindings (up, left, down, right). */
static void move_keys(char* out, int size) {
    const PCKeybindings* kb = &g_pc_keybindings;

    snprintf(out, size, "%s %s %s %s", key_name(kb->stick_up), key_name(kb->stick_left), key_name(kb->stick_down),
             key_name(kb->stick_right));
}

/* Keys that push, pull and turn while holding the side the player faces
 * (camera fixed north: facing north, up pushes and left/right turn). */
static void ftr_keys(int dir, const char** push, const char** pull, const char** side1, const char** side2) {
    const PCKeybindings* kb = &g_pc_keybindings;

    switch (dir & 3) {
        case PCA_DIR_N:
            *push = key_name(kb->stick_up);
            *pull = key_name(kb->stick_down);
            break;
        case PCA_DIR_S:
            *push = key_name(kb->stick_down);
            *pull = key_name(kb->stick_up);
            break;
        case PCA_DIR_E:
            *push = key_name(kb->stick_right);
            *pull = key_name(kb->stick_left);
            break;
        default:
            *push = key_name(kb->stick_left);
            *pull = key_name(kb->stick_right);
            break;
    }
    if ((dir & 1) == 0) { /* facing north or south: the sides are left and right */
        *side1 = key_name(kb->stick_left);
        *side2 = key_name(kb->stick_right);
    } else {
        *side1 = key_name(kb->stick_up);
        *side2 = key_name(kb->stick_down);
    }
}

static void ftr_fail(const PCAFrame* f, const char* text) {
    s_ftr.failed = 1;
    pca_log("MECH furniture: %s", text);
    if ((Sint32)(f->ticks - s_ftr.fail_next) < 0) {
        return;
    }
    pc_access_cue(PC_ACCESS_CUE_FAIL, 0.0f);
    pca_say(text, MR_SAY);
    s_ftr.fail_next = f->ticks + 700;
}

static void ftr_begin(const PCAFrame* f, PLAYER_ACTOR* pl, MY_ROOM_ACTOR* mr) {
    MechFtr* F = &s_ftr;
    s16 angle = f->yaw;
    int id;

    switch (f->main_index) {
        case mPlayer_INDEX_HOLD:
            id = pl->main_data.hold.ftr_no;
            angle = pl->main_data.hold.angle_y; /* the player turns toward it over a few frames */
            break;
        case mPlayer_INDEX_PUSH:
            id = pl->main_data.push.ftr_no;
            break;
        case mPlayer_INDEX_PULL:
            id = pl->main_data.pull.ftr_no;
            break;
        default:
            id = pl->main_data.rotate_furniture.ftr_no;
            break;
    }
    F->active = 1;
    F->id = id;
    F->dir = ((u16)(angle + 0x2000)) >> 14;
    F->movable = mr->room_info.owner_flag != 0;
    F->contact_dir = mr->contact0.contact_flag ? mr->contact0.contact_direction : aMR_CONTACT_DIR_FRONT;
    F->grabbed = 0;
    F->failed = 0;
    F->last_move = -1;
    F->a_released = 0;
    F->answered = 0;
    F->switch_timer = mr->switch_timer;
    F->tap_id1 = -1;
    F->tap_until = 0;
    F->press_ticks = 0;
    ftr_name(id, F->name, sizeof(F->name), NULL);
    pca_log("MECH furniture hold id=%d '%s' facing %s side=%d movable=%d", id, F->name, s_dir_words[F->dir & 3],
            F->contact_dir, F->movable);
}

/* "Grabbed bed. W pushes, S pulls, A or D turns it" (keys for the held side). */
static void ftr_grab_text(char* out, int size, int full) {
    const MechFtr* F = &s_ftr;
    const char *push, *pull, *s1, *s2;

    if (!F->movable) {
        snprintf(out, size, "Grabbed %s. Furniture can only be moved in player houses", F->name);
        return;
    }
    if (!full) {
        snprintf(out, size, "Grabbed %s", F->name);
        return;
    }
    ftr_keys(F->dir, &push, &pull, &s1, &s2);
    snprintf(out, size, "Grabbed %s. %s pushes, %s pulls, %s or %s turns it", F->name, push, pull, s1, s2);
}

/* What an unanswered tap did (the release branch of aMR_ManageMoveBottun,
 * ac_my_room_move.c_inc:1043-1175). Storage, music players and the aerobics radio only
 * answer from the front; lamps, TVs, model houses, gyroids and the radio flip on or off
 * with no message; every other piece also flips its switch, which only matters to pieces
 * with code of their own (fans, metronomes, gongs): a table or a box has none, so nothing
 * happens. With the room's TARGET_PC accessor (aMR_PC_FTR_INFO) the kind is known; without
 * it the kind is private to the room actor, so the tap is only reported as used or tapped. */
static void ftr_tap_report(void) {
    MechFtr* F = &s_ftr;

#ifdef aMR_PC_FTR_INFO
    {
        u16 inter = 0;
        int on = 0, code = 0;
        int front = F->tap_contact_dir == aMR_CONTACT_DIR_FRONT;

        if (F->tap_id >= 0 && aMR_PcFtrInfo(F->tap_id, &inter, &on, &code)) {
            if (aFTR_CHECK_INTERACTION(inter, aFTR_INTERACTION_TYPE_TOGGLE) ||
                aFTR_CHECK_INTERACTION(inter, aFTR_INTERACTION_TYPE_START_DISABLED) ||
                aFTR_CHECK_INTERACTION(inter, aFTR_INTERACTION_TYPE_HANIWA) ||
                (front && aFTR_CHECK_INTERACTION(inter, aFTR_INTERACTION_TYPE_RADIO_AEROBICS))) {
                char nm[sizeof(F->tap_name)];

                memcpy(nm, F->tap_name, sizeof(nm));
                nm[sizeof(nm) - 1] = '\0';
                capitalize(nm);
                pca_sayf(MR_SAY, "%s %s", nm, on ? "on" : "off");
                pca_log("MECH furniture switched '%s' %d", F->tap_name, on);
                return;
            }
            if (!front && (aFTR_CHECK_INTERACTION(inter, aFTR_INTERACTION_TYPE_DRAWERS) ||
                           aFTR_CHECK_INTERACTION(inter, aFTR_INTERACTION_TYPE_WARDROBE) ||
                           aFTR_CHECK_INTERACTION(inter, aFTR_INTERACTION_TYPE_CLOSET) ||
                           aFTR_CHECK_INTERACTION(inter, aFTR_INTERACTION_TYPE_MUSIC_DISK) ||
                           aFTR_CHECK_INTERACTION(inter, aFTR_INTERACTION_TYPE_RADIO_AEROBICS))) {
                pca_sayf(MR_SAY, "Tapped %s from the %s; it only works from the front", F->tap_name,
                         F->tap_contact_dir == aMR_CONTACT_DIR_BACK ? "back" : "side");
                return;
            }
            if (!code) {
                pca_sayf(MR_SAY, "Tapped %s; nothing happens", F->tap_name);
                pca_log("MECH furniture tapped '%s' (no effect)", F->tap_name);
                return;
            }
            pca_sayf(MR_SAY, "Used %s", F->tap_name);
            pca_log("MECH furniture used '%s' (side %d)", F->tap_name, F->tap_contact_dir);
            return;
        }
    }
#endif
    if (F->tap_contact_dir == aMR_CONTACT_DIR_FRONT) {
        pca_sayf(MR_SAY, "Used %s", F->tap_name);
    } else {
        const char* side = F->tap_contact_dir == aMR_CONTACT_DIR_BACK ? "back" : "side";

        if (pca_verbosity() > 0 && (!s_ftr_side_tip_given || pca_verbosity() >= 2)) {
            pca_sayf(MR_SAY, "Tapped %s from the %s. Storage and music players only open from the front",
                     F->tap_name, side);
            s_ftr_side_tip_given = 1;
        } else {
            pca_sayf(MR_SAY, "Tapped %s from the %s", F->tap_name, side);
        }
    }
    pca_log("MECH furniture used '%s' (side %d)", F->tap_name, F->tap_contact_dir);
}

/* Does the layer-1 piece take a tap from this side? Storage and music players tapped from
 * the side pass it to the piece below (the release branch loops on to contact0). */
static int ftr_layer1_takes_tap(int id, int dir) {
#ifdef aMR_PC_FTR_INFO
    u16 inter = 0;
    int on = 0, code = 0;

    if (dir != aMR_CONTACT_DIR_FRONT && aMR_PcFtrInfo(id, &inter, &on, &code) &&
        (aFTR_CHECK_INTERACTION(inter, aFTR_INTERACTION_TYPE_DRAWERS) ||
         aFTR_CHECK_INTERACTION(inter, aFTR_INTERACTION_TYPE_WARDROBE) ||
         aFTR_CHECK_INTERACTION(inter, aFTR_INTERACTION_TYPE_CLOSET) ||
         aFTR_CHECK_INTERACTION(inter, aFTR_INTERACTION_TYPE_MUSIC_DISK))) {
        return 0;
    }
#endif
    (void)id;
    (void)dir;
    return 1;
}

/* Space on furniture that started nothing. A hold needs the player touching the middle
 * of a side (aMR_ManageMoveBottun: contact0 set, contact_side CENTER; aMR_ContactCheck:
 * real collision, under 20.5 units from the edge, facing it within 60 degrees). */
static void ftr_press_report(void) {
    MechFtr* F = &s_ftr;

    if (!F->press_contact) {
        pca_sayf(MR_SAY, "Not touching %s. Walk into it, then press %s", F->press_name, a_key());
    } else if (F->press_side != aMR_CONTACT_CENTER) {
        float d = fabsf(F->press_lat) / UNIT_F;
        const char* dir = F->press_axis ? (F->press_lat > 0 ? "south" : "north") : (F->press_lat > 0 ? "east" : "west");
        char amt[24];

        if (d < 0.3f) {
            snprintf(amt, sizeof(amt), "a little");
        } else if (d < 0.75f) {
            snprintf(amt, sizeof(amt), "half a tile");
        } else {
            char t[16];
            fmt_tiles(t, sizeof(t), d);
            snprintf(amt, sizeof(amt), "%s %s", t, d < 1.25f ? "tile" : "tiles");
        }
        pca_sayf(MR_SAY, "Off to one side of %s. Step %s %s, to the middle", F->press_name, amt, dir);
    } else {
        return;
    }
    pca_log("MECH furniture press without hold '%s': contact %d side %d lat %.1f", F->press_name, F->press_contact,
            F->press_side, F->press_lat);
}

/* B on furniture. The item is already in the pockets when the state starts
 * (Player_actor_setup_main_Pickup_furniture / _Pickup_jump); in a room PICKUP_JUMP takes
 * what lies on top of a table (aMR_SearchPickupFurniture: layer 1). */
static void ftr_pickup_report(PLAYER_ACTOR* pl, int jump) {
    Private_c* priv = Common_Get(now_private);
    u16 item = jump ? pl->main_data.pickup_jump.item : pl->main_data.pickup_furniture.item;
    char nm[64], base[64], buf[200];

    pca_text_item_name(nm, sizeof(nm), item);
    if (nm[0] == '\0') {
        snprintf(nm, sizeof(nm), "it");
    }
    base[0] = '\0';
    if (jump) {
        const xyz_t* p = &pl->main_data.pickup_jump.item_pos;
        ftr_unit_name((int)(p->x / UNIT_F), (int)(p->z / UNIT_F), mCoBG_LAYER0, base, sizeof(base), NULL);
    }
    if (base[0]) {
        snprintf(buf, sizeof(buf), "Took %s off the %s", nm, base);
    } else {
        snprintf(buf, sizeof(buf), "Picked up %s", nm);
    }
    if (priv != NULL && mPr_GetPossessionItemIdx(priv, EMPTY_NO) == -1) {
        int n = (int)strlen(buf);
        snprintf(buf + n, sizeof(buf) - n, ". Pockets now full");
    }
    pca_say(buf, MR_SAY);
    pca_log("MECH furniture picked up 0x%04X", item);
}

/* Where a dropped or put piece landed, once it is built: "Placed blue bed 1 south, extending
 * east, front faces south". aMR_JudgeBreedNewFurniture tries the unit ahead first, then four
 * more and other turns, and puts small things on a table ahead (layer 1). Returns 0 while
 * the piece is not in the place table yet. */
static int ftr_place_report(const MechPlace* P) {
    /* aMR_GetPlayerLookAtUnit (ac_my_room_move.c_inc:244): the first unit tried, by 16ths of a turn */
    static const s8 look[16][2] = {
        { 0, 1 },  { 1, 1 },   { 1, 1 },   { 1, 0 },  { 1, 0 },  { 1, -1 }, { 1, -1 }, { 0, -1 },
        { 0, -1 }, { -1, -1 }, { -1, -1 }, { -1, 0 }, { -1, 0 }, { -1, 1 }, { -1, 1 }, { 0, 1 },
    };
    aMR_Clip_c* clip = aMR_CLIP;
    int li = ((u16)P->yaw >> 12) & 15;
    int ax = P->ux + look[li][0];
    int az = P->uz + look[li][1];
    int n = 0, ahead = 0, bx = 0, bz = 0, bd = 1 << 30;
    int ex = 0, ez = 0; /* the footprint reaches east (+1) / west (-1), south (+1) / north (-1) of the nearest unit */
    int rot = -1;
    u16 item = EMPTY_NO;
    char name[64], where[48], ext[40], face[32], base[64], buf[256];

    if (clip == NULL || clip->unitNum2ftrItemNoftrId_proc == NULL || P->free_no < 0 ||
        mFI_BkNum2UtFGTop_layer(0, 0, P->layer) == NULL) {
        return 0;
    }
    for (int pass = 0; pass < 2; pass++) {
        for (int uz = 0; uz < UT_Z_NUM; uz++) {
            for (int ux = 0; ux < UT_X_NUM; ux++) {
                mActor_name_t it = RSV_NO;
                int fid = -1;

                if (!clip->unitNum2ftrItemNoftrId_proc(&it, &fid, ux, uz, P->layer) || fid != P->free_no) {
                    continue;
                }
                if (pass == 0) {
                    int d = (ux - P->ux) * (ux - P->ux) + (uz - P->uz) * (uz - P->uz);

                    /* the facing reader would name the piece again on whichever unit is ahead */
                    named_unit(ux, uz);
                    n++;
                    if (ux == ax && uz == az) {
                        ahead = 1;
                    }
                    if (d < bd) {
                        bd = d;
                        bx = ux;
                        bz = uz;
                    }
                } else {
                    if (ux != bx) {
                        ex = ux > bx ? 1 : -1;
                    }
                    if (uz != bz) {
                        ez = uz > bz ? 1 : -1;
                    }
                }
            }
        }
        if (n == 0) {
            return 0;
        }
    }

    ftr_type_name(P->ftr_idx, name, sizeof(name));
    if (bx == P->ux && bz == P->uz) {
        snprintf(where, sizeof(where), "under you");
    } else {
        pca_describe_offset(bx - P->ux, bz - P->uz, where, sizeof(where));
    }
    ext[0] = '\0';
    if (ex != 0 && ez != 0) {
        snprintf(ext, sizeof(ext), ", extending %s and %s", ez > 0 ? "south" : "north", ex > 0 ? "east" : "west");
    } else if (ex != 0 || ez != 0) {
        snprintf(ext, sizeof(ext), ", extending %s", ex > 0 ? "east" : ex < 0 ? "west" : ez > 0 ? "south" : "north");
    }
    face[0] = '\0';
    if (ftr_lookup(P->free_no, &item, &rot) && rot >= 0) {
        snprintf(face, sizeof(face), ", front faces %s", s_dir_words[rot & 3]);
    }
    if (P->layer == mCoBG_LAYER1 && ftr_unit_name(bx, bz, mCoBG_LAYER0, base, sizeof(base), NULL)) {
        snprintf(buf, sizeof(buf), "%s %s on the %s %s%s", ahead ? "Put" : "Ahead was full. Put", name, base, where,
                 face);
    } else {
        snprintf(buf, sizeof(buf), "%s %s %s%s%s", ahead ? "Placed" : "Ahead was blocked. Placed", name, where, ext,
                 face);
    }
    /* queued behind the menu's "Drop. Closed" */
    pca_say(buf, PCA_F_USER);
    pca_log("MECH furniture placed id=%d at %d,%d layer %d (%d units, ahead %d)", P->free_no, bx, bz, P->layer, n,
            ahead);
    return 1;
}

static void ftr_update(const PCAFrame* f, GAME_PLAY* play, PLAYER_ACTOR* pl) {
    MechFtr* F = &s_ftr;
    MY_ROOM_ACTOR* mr = f->indoors ? my_room_get(play) : NULL;
    int idx = f->main_index;
    int prev = S.prev_idx;
    int in_session = ftr_session_index(idx);
    char buf[512]; /* names are short; the size keeps -Wformat-truncation quiet */

    if (mr == NULL) {
        F->active = 0;
        F->tap_until = 0;
        F->face_since = 0;
        F->press_ticks = 0;
        memset(F->prev_rsv, 0, sizeof(F->prev_rsv));
        memset(F->place, 0, sizeof(F->place));
        return;
    }

    /* session start / end */
    if (in_session && !F->active) {
        ftr_begin(f, pl, mr);
    } else if (!in_session && F->active) {
        F->active = 0;
        if (F->grabbed) {
            /* the push and pull keys no longer apply */
            pca_set_context_text("");
            if (idx != mPlayer_INDEX_OPEN_FURNITURE && pca_verbosity() >= 1) {
                pca_say("Let go", PCA_F_USER);
            }
        }
        if (idx == mPlayer_INDEX_OPEN_FURNITURE) {
            /* storage tapped from the front: HOLD -> OPEN_FURNITURE (judge result 6/7/8) */
            pca_sayf(MR_SAY, "Opened %s", F->name);
            pca_log("MECH furniture opened '%s'", F->name);
        } else if (!F->grabbed && !F->failed && !F->answered && F->switch_timer < MR_GRAB_FRAMES) {
            /* a tap: the game used it on release (aMR_ManageMoveBottun release branch),
             * on a piece on top of the table first. Not when a menu, message or demo
             * answered it during the session: the diary's calendar keeps the player in HOLD
             * until it closes, so the session only ends after that answer is gone */
            F->tap_until = f->ticks + MR_TAP_WAIT_MS;
            if (F->tap_until == 0) {
                F->tap_until = 1;
            }
            if (F->tap_id1 >= 0 && ftr_layer1_takes_tap(F->tap_id1, F->tap_dir1)) {
                ftr_name(F->tap_id1, F->tap_name, sizeof(F->tap_name), NULL);
                F->tap_id = F->tap_id1;
                F->tap_contact_dir = F->tap_dir1;
            } else {
                snprintf(F->tap_name, sizeof(F->tap_name), "%.*s", (int)sizeof(F->tap_name) - 1, F->name);
                F->tap_id = F->id;
                F->tap_contact_dir = F->contact_dir;
            }
        }
    } else if (idx == mPlayer_INDEX_OPEN_FURNITURE && prev != idx && prev != mPlayer_INDEX_WAIT_OPEN_FURNITURE) {
        char nm[64];
        ftr_name(mr->demo_ftrID, nm, sizeof(nm), NULL);
        pca_sayf(MR_SAY, "Opened %s", nm);
    }

    /* what a tap did: menus (diary -> calendar), messages (music player, phone), the
     * NES and the open demo speak for themselves */
    if (F->tap_until != 0) {
        /* a requested submenu (diary -> calendar) counts while it is still loading */
        int menu_coming =
            play->submenu.menu_type != mSM_OVL_NONE || play->submenu.process_status != mSM_PROCESS_WAIT;

        if (in_session || menu_coming || f->menu_open || f->msg_open || f->nes_active || mr->demo_flag ||
            mr->msg_type != MR_MSG_NONE || mr->requested_msg_type != MR_MSG_NONE || mr->force_open_demo_flag ||
            idx == mPlayer_INDEX_OPEN_FURNITURE) {
            F->tap_until = 0;
        } else if ((Sint32)(f->ticks - F->tap_until) >= 0) {
            F->tap_until = 0;
            ftr_tap_report();
        }
    }

    /* Space facing furniture: if the room started no hold (state still 0 after its own
     * trigger check this frame), remember the contact and say why once the hold would
     * have begun */
    if (!in_session && !F->active && f->player_free && f->game != NULL &&
        (f->game->pads[0].on.button & BUTTON_A) && !mr->room_info.shop_flag && !museum_scene(f->scene) &&
        !mr->demo_flag && mr->msg_type == MR_MSG_NONE && !mr->emu_info.request_flag && !mr->room_msg_flag &&
        !mr->force_open_demo_flag && mr->state == 0 &&
        ftr_unit_name(f->ux + s_dx4[f->dir4 & 3], f->uz + s_dz4[f->dir4 & 3], mCoBG_LAYER0, F->press_name,
                      sizeof(F->press_name), NULL)) {
        const aMR_contact_info_c* c = &mr->contact0;

        F->press_ticks = f->ticks ? f->ticks : 1;
        F->press_contact = c->contact_flag != 0;
        F->press_side = c->contact_side;
        F->press_axis = fabsf(c->contact_edge_end[0] - c->contact_edge_start[0]) <
                        fabsf(c->contact_edge_end[1] - c->contact_edge_start[1]);
        F->press_lat = F->press_axis ? (c->contact_edge_start[1] + c->contact_edge_end[1]) * 0.5f - f->pz
                                     : (c->contact_edge_start[0] + c->contact_edge_end[0]) * 0.5f - f->px;
    }
    if (F->press_ticks != 0) {
        if (in_session || F->active || f->menu_open || f->msg_open || f->choice_open || mr->demo_flag ||
            mr->msg_type != MR_MSG_NONE || mr->requested_msg_type != MR_MSG_NONE) {
            F->press_ticks = 0;
        } else if ((Sint32)(f->ticks - F->press_ticks) >= MR_PRESS_WAIT_MS) {
            F->press_ticks = 0;
            ftr_press_report();
        }
    }

    /* Drop / Put from the pockets: the room reserves the piece while the menu is still open
     * (aMR_ReserveFurniture) and builds it once the menu has closed (aMR_SetReserveFurniture,
     * which writes the place table at once) */
    for (int i = 0; i < aMR_RSV_FTR_NUM; i++) {
        const aMR_rsv_ftr_c* r = &mr->rsv_ftr[i];
        MechPlace* P = &F->place[i];

        if (r->exist_flag && !F->prev_rsv[i]) {
            P->pending = 1;
            P->free_no = r->free_no;
            P->layer = r->layer;
            P->ftr_idx = r->ftr_name;
            P->ux = f->ux;
            P->uz = f->uz;
            P->yaw = f->yaw;
            P->until = f->ticks + 15000;
        }
        F->prev_rsv[i] = r->exist_flag != 0;
        if (P->pending) {
            if (f->menu_open) {
                P->until = f->ticks + 15000; /* built only after the menu closes */
            }
            if (ftr_place_report(P)) {
                P->pending = 0;
            } else if (!r->exist_flag || (Sint32)(f->ticks - P->until) >= 0) {
                /* the build failed (no bank) or never came */
                P->pending = 0;
                pca_log("MECH furniture reserve %d gave up", P->free_no);
            }
        }
    }

    if (F->active) {
        int a_held = f->game != NULL && (f->game->pads[0].now.button & BUTTON_A) != 0;
        int st = mr->state;

        if (play->submenu.menu_type != mSM_OVL_NONE || play->submenu.process_status != mSM_PROCESS_WAIT ||
            f->menu_open || f->msg_open || f->nes_active || mr->demo_flag || mr->force_open_demo_flag ||
            mr->msg_type != MR_MSG_NONE || mr->requested_msg_type != MR_MSG_NONE) {
            F->answered = 1;
        }

        /* tap or grab is the timer on the frame A comes up (music players and the NES set it
         * to 14 there). After that frame the room forces it to 14 (A up, state 0) while the
         * player is still in HOLD for a frame (players update before the room), which would
         * make every tap look like a grab. */
        if (a_held || !F->a_released) {
            F->switch_timer = mr->switch_timer;
        }
        if (!a_held && !F->a_released) {
            /* the release branch tries the layer-1 contact (a lamp on a table) first */
            F->tap_id1 = -1;
            if (mr->contact1.contact_flag && mr->contact1.ftrID >= 0 && mr->contact1.ftrID < aMR_NO_FTR_ID &&
                mr->contact1.ftrID != F->id) {
                F->tap_id1 = mr->contact1.ftrID;
                F->tap_dir1 = mr->contact1.contact_direction;
            }
        }
        if (!a_held) {
            F->a_released = 1;
        }

        /* grab: A still held after 14 frames (music players also set the timer, on release).
         * Held without a break: a tap on the NES leaves the player in HOLD with the timer
         * set while "Would you like to play" is up, and the press that answers it is no grab. */
        if (!F->grabbed && a_held && !F->a_released && !f->msg_open && !f->choice_open &&
            mr->switch_timer >= MR_GRAB_FRAMES && !mr->demo_flag &&
            (st == MR_STATE_HELD || st == MR_STATE_PUSH_WAIT || st == MR_STATE_PULL_WAIT ||
             st == MR_STATE_PUSHING || st == MR_STATE_PULLING || st == MR_STATE_TURNING)) {
            int full = F->movable && (!s_ftr_grab_tip_given || pca_verbosity() >= 2);

            F->grabbed = 1;
            ftr_grab_text(buf, sizeof(buf), full);
            pca_say(buf, MR_SAY);
            ftr_grab_text(buf, sizeof(buf), 1);
            pca_set_context_text(buf);
            if (F->movable) {
                s_ftr_grab_tip_given = 1;
                s_ftr_hint_given = 1; /* they found it on their own */
            }
            pca_log("MECH furniture grabbed '%s'", F->name);
        }

        /* moves and turns: the player state is requested only once the game accepted
         * it (aMR_JudgePlayerAction 2/3/4/5), and FG already holds the result */
        if (idx != prev) {
            if (idx == mPlayer_INDEX_PUSH || idx == mPlayer_INDEX_PULL) {
                int d = idx == mPlayer_INDEX_PUSH ? F->dir : ((F->dir + 2) & 3);

                if (d == F->last_move) {
                    pca_sayf(MR_SAY, "Moved %s", s_dir_words[d]);
                } else {
                    pca_sayf(MR_SAY, "Moved %s %s", F->name, s_dir_words[d]);
                }
                F->last_move = d;
                pca_log("MECH furniture %s '%s' %s", idx == mPlayer_INDEX_PUSH ? "push" : "pull", F->name,
                        s_dir_words[d]);
            } else if (idx == mPlayer_INDEX_ROTATE_FURNITURE) {
                int rot = -1;
                char nm[64];

                ftr_name(F->id, nm, sizeof(nm), &rot);
                if (rot >= 0) {
                    pca_sayf(MR_SAY, "Turned %s, now facing %s", F->name, s_dir_words[rot & 3]);
                } else {
                    pca_sayf(MR_SAY, "Turned %s", F->name);
                }
                F->last_move = -1;
                pca_log("MECH furniture turned '%s' rot=%d", F->name, rot);
            }
        }

        /* "can't" buzzes (aMR_SetBubu): push / pull flags rise once per attempt; a
         * failed turn only drops allow_rotation_flag without starting the turn */
        if (mr->push_bubu && !F->prev_push_bubu) {
            snprintf(buf, sizeof(buf), "Can't push %s %s", F->name, s_dir_words[F->dir & 3]);
            ftr_fail(f, buf);
        }
        if (mr->pull_bubu && !F->prev_pull_bubu) {
            /* a pull needs A held (and can start before the 14-frame grab timer, which
             * stops while leaning back); the drawer check runs after a tap's release */
            if (a_held) {
                snprintf(buf, sizeof(buf), "Can't pull %s %s", F->name, s_dir_words[(F->dir + 2) & 3]);
            } else {
                /* 2x1 drawers blocked on one side (aMR_JudgeDemoStart) */
                snprintf(buf, sizeof(buf), "Can't open %s, something is in the way", F->name);
            }
            ftr_fail(f, buf);
        }
        if (F->movable && F->prev_allow_rot && !mr->allow_rotation_flag && st != MR_STATE_TURNING) {
            snprintf(buf, sizeof(buf), "Can't turn %s, no room", F->name);
            ftr_fail(f, buf);
        }
    }
    F->prev_push_bubu = mr->push_bubu;
    F->prev_pull_bubu = mr->pull_bubu;
    F->prev_allow_rot = mr->allow_rotation_flag;

    /* PUSH and PULL count as free, so the world module would name the furniture
     * again on every unit it slides into: keep automatic speech quiet meanwhile.
     * World waits out the pause, so after the player lets go it names what is in
     * front once (queued behind the MR_SAY result, not cutting it off). */
    if (idx == mPlayer_INDEX_PUSH || idx == mPlayer_INDEX_PULL || idx == mPlayer_INDEX_ROTATE_FURNITURE) {
        pca_ambient_pause_ms(300);
    }

    /* sitting and lying down (ac_my_room_action.c_inc:817,1104-1108) */
    if (idx != prev) {
        char nm[64];

        switch (idx) {
            case mPlayer_INDEX_SITDOWN:
                /* sitdown.ftrID is the furniture type (ftr_actor->name), not the actor index */
                ftr_type_name(pl->main_data.sitdown.ftrID, nm, sizeof(nm));
                if (!s_sit_tip_given || pca_verbosity() >= 2) {
                    pca_sayf(PCA_F_INTERRUPT, "Sitting on %s. Press any direction key to stand up", nm);
                    s_sit_tip_given = 1;
                } else {
                    pca_sayf(PCA_F_INTERRUPT, "Sitting on %s", nm);
                }
                pca_log("MECH sit on '%s'", nm);
                break;
            case mPlayer_INDEX_STANDUP:
                if (pca_verbosity() >= 1) {
                    pca_say("Stood up", PCA_F_AMBIENT);
                }
                break;
            case mPlayer_INDEX_LIE_BED:
                ftr_name(mr->bed_ftr_actor_idx, nm, sizeof(nm), NULL);
                if (!s_bed_tip_given || pca_verbosity() >= 2) {
                    pca_sayf(PCA_F_INTERRUPT,
                             "Lying on %s. Press a direction key to the side to roll over; at the edge of the bed it "
                             "gets you up",
                             nm);
                    s_bed_tip_given = 1;
                } else {
                    pca_sayf(PCA_F_INTERRUPT, "Lying on %s", nm);
                }
                pca_log("MECH lie on '%s'", nm);
                break;
            case mPlayer_INDEX_ROLL_BED:
                if (pca_verbosity() >= 1) {
                    pca_say("Rolled over", PCA_F_AMBIENT);
                }
                break;
            case mPlayer_INDEX_STANDUP_BED:
                if (pca_verbosity() >= 1) {
                    pca_say("Got up", PCA_F_AMBIENT);
                }
                break;
            /* B: Player_actor_CheckAndRequest_main_pickup_all (m_player_common.c_inc:7499) */
            case mPlayer_INDEX_PICKUP_FURNITURE:
                ftr_pickup_report(pl, 0);
                break;
            case mPlayer_INDEX_PICKUP_JUMP:
                ftr_pickup_report(pl, 1);
                break;
            default:
                break;
        }
    }

    /* one-time hint the first time the player faces furniture in a house they can
     * decorate; queued (no interrupt) after the world module names the furniture,
     * so the name is never said twice */
    if (!s_ftr_hint_given && mr->room_info.owner_flag && !mr->room_info.shop_flag && f->player_free &&
        !in_session && !pca_nav_active() && facing_furniture(f)) {
        if (F->face_since == 0) {
            F->face_since = f->ticks ? f->ticks : 1;
        } else if (f->ticks - F->face_since >= MR_HINT_MS && !pca_ambient_paused()) {
            const char *push, *pull, *s1, *s2;
            char mv[64];

            move_keys(mv, sizeof(mv));
            ftr_keys(f->dir4, &push, &pull, &s1, &s2);
            snprintf(buf, sizeof(buf),
                     "Walk into it, then tap %s to use, hold %s to grab, then push or pull with %s; push fully "
                     "sideways to rotate, here %s or %s.",
                     a_key(), a_key(), mv, s1, s2);
            pca_say(buf, PCA_F_AMBIENT);
            pca_set_context_text(buf);
            s_ftr_hint_given = 1;
            pca_log("MECH furniture hint");
        }
    } else {
        F->face_since = 0;
    }
}

/* ------------------------------------------------------------------------- */
/* Wallpaper and carpet (player house rooms)                                 */
/* ------------------------------------------------------------------------- */

/* The house room's indoor actor behind its clip (its destructor clears the clip). */
static MY_INDOOR_ACTOR* my_indoor_get(GAME_PLAY* play) {
    aMI_Clip_c* clip = Common_Get(clip).my_indoor_clip;
    MY_INDOOR_ACTOR* mi = clip != NULL ? clip->my_indoor_actor_p : NULL;

    if (play == NULL || mi == NULL || !actor_in_part(play, (ACTOR*)mi, ACTOR_PART_FG) ||
        mi->actor_class.id != mAc_PROFILE_MY_INDOOR) {
        return NULL;
    }
    return mi;
}

/* "classic wall", "your design Rose". The wallpaper item is ITM_WALL00 + wall_num and the
 * carpet ITM_CARPET00 + floor_num (aMI_ChangeWall / aMI_ChangeCarpet, ac_my_indoor.c:790-857);
 * a design is named from the room owner's designs (pca_text_room_design_name). */
static void decor_name(char* out, int size, int wall, int num, int orig) {
    u16 item = (u16)((wall ? ITM_WALL00 : ITM_CARPET00) + num);

    out[0] = '\0';
    if (orig || (wall ? WALL_IS_MY_ORIG(num) : FLOOR_IS_MY_ORIG(num))) {
        pca_text_room_design_name(out, size, wall, num);
        return;
    }
    if (num >= 0 && (wall ? ITEM_IS_WALL(item) : ITEM_IS_CARPET(item))) {
        pca_text_item_name(out, size, item);
    }
    if (out[0] == '\0') {
        snprintf(out, size, wall ? "plain walls" : "plain floor");
    }
}

/* Put on Wall / Spread on Floor swap the item on the A press; the room changes once the
 * menu has closed (aMI_Change2ReservedWall / Floor), after the menu's "<choice>. Closed". */
static void decor_changed(int wall, int old_num, int old_orig, int new_num, int new_orig) {
    Private_c* priv = Common_Get(now_private);
    u16 old_item = (u16)((wall ? ITM_WALL00 : ITM_CARPET00) + old_num);
    char now[64], old[64];

    int in_pockets = !old_orig && old_num >= 0 && (wall ? ITEM_IS_WALL(old_item) : ITEM_IS_CARPET(old_item)) &&
                     priv != NULL && mPr_GetPossessionItemIdx(priv, old_item) >= 0;

    decor_name(now, sizeof(now), wall, new_num, new_orig);
    decor_name(old, sizeof(old), wall, old_num, old_orig);
    if (new_orig || (wall ? WALL_IS_MY_ORIG(new_num) : FLOOR_IS_MY_ORIG(new_num))) {
        /* a design: the menu said "Walls now show <design>" (mTG_nw_cover_proc) */
        if (in_pockets) {
            capitalize(old);
            pca_sayf(PCA_F_USER, "%s went to your pockets", old);
        }
    } else if (in_pockets) {
        pca_sayf(PCA_F_USER, "%s now %s; %s went to your pockets", wall ? "Wallpaper" : "Carpet", now, old);
    } else {
        pca_sayf(PCA_F_USER, "%s now %s, replacing %s", wall ? "Wallpaper" : "Carpet", now, old);
    }
    pca_log("MECH %s %d -> %d", wall ? "wallpaper" : "carpet", old_num, new_num);
}

static void decor_update(const PCAFrame* f, GAME_PLAY* play) {
    MechDecor* D = &s_decor;
    MY_INDOOR_ACTOR* mi = f->indoors ? my_indoor_get(play) : NULL;

    if (mi == NULL) {
        D->actor = NULL;
        D->query = 0;
        return;
    }
    if (mi == D->actor) {
        if (mi->wall_num != D->wall || (mi->wall_is_original_design != 0) != D->wall_orig) {
            decor_changed(1, D->wall, D->wall_orig, mi->wall_num, mi->wall_is_original_design != 0);
        }
        if (mi->floor_num != D->floor || (mi->floor_is_original_design != 0) != D->floor_orig) {
            decor_changed(0, D->floor, D->floor_orig, mi->floor_num, mi->floor_is_original_design != 0);
        }
    }
    D->actor = mi;
    D->wall = mi->wall_num;
    D->floor = mi->floor_num;
    D->wall_orig = mi->wall_is_original_design != 0;
    D->floor_orig = mi->floor_is_original_design != 0;

    /* Alt+F: the world module said what is underfoot; add the room's decor after it */
    if (D->query) {
        char c[64], w[64];

        D->query = 0;
        decor_name(c, sizeof(c), 0, D->floor, D->floor_orig);
        decor_name(w, sizeof(w), 1, D->wall, D->wall_orig);
        pca_sayf(PCA_F_USER, "Carpet: %s. Wallpaper: %s", c, w);
    }
}

/* ------------------------------------------------------------------------- */
/* F1 help: tool in hand or current action                                   */
/* ------------------------------------------------------------------------- */

/* Same wording as the Fishing assist item in the Access settings tab. */
static const char* assist_name(void) {
    switch (g_pc_settings.access_fishing_assist) {
        case 1: return "Longer bite";
        case 2: return "Auto-hook";
        default: return "Cue only";
    }
}

/* Indoors: holding, sitting, lying down, or facing furniture. */
static int ftr_help(const PCAFrame* f, char* out, int size) {
    MY_ROOM_ACTOR* mr = my_room_get(f->play);
    int idx = f->main_index;
    const char* a = a_key();
    char mv[64];

    if (mr == NULL) {
        return 0;
    }
    move_keys(mv, sizeof(mv));
    if (s_ftr.active) {
        if (s_ftr.movable) {
            const char *push, *pull, *s1, *s2;
            ftr_keys(s_ftr.dir, &push, &pull, &s1, &s2);
            snprintf(out, size,
                     "Holding %s. %s pushes it, %s pulls it, %s or %s turns it; let go of the direction keys between "
                     "turns. Release %s to let go.",
                     s_ftr.name, push, pull, s1, s2, a);
        } else {
            snprintf(out, size, "Holding %s. Furniture can only be moved in player houses. Release %s to let go.",
                     s_ftr.name, a);
        }
        return 1;
    }
    if (idx == mPlayer_INDEX_SITDOWN || idx == mPlayer_INDEX_SITDOWN_WAIT) {
        snprintf(out, size, "Sitting. Press any direction key to stand up.");
        return 1;
    }
    if (idx >= mPlayer_INDEX_LIE_BED && idx <= mPlayer_INDEX_STANDUP_BED) {
        snprintf(out, size,
                 "Lying in bed. Press a direction key to the side to roll over; at the edge of the bed it gets you up.");
        return 1;
    }
    if (!f->player_free || mr->room_info.shop_flag || museum_scene(f->scene) || !facing_furniture(f)) {
        return 0;
    }
    if (mr->room_info.owner_flag) {
        snprintf(out, size,
                 "Furniture. Walk into the middle of one side until you touch it; from a step away %s does nothing. "
                 "Then tap %s to use it, or hold %s to grab it and push or pull with %s; push fully sideways to "
                 "rotate it, letting go of the keys between turns. %s picks it up. Walk into the front of a chair, "
                 "or into a bed, to sit or lie down. Storage and music players only work from the front; F says "
                 "which way the front faces. %s names the carpet and wallpaper.",
                 a, a, a, mv, key_name(g_pc_keybindings.b), pca_action_key_name(PCA_ACT_READ_STANDING));
    } else {
        snprintf(out, size,
                 "Furniture. Walk into the middle of one side until you touch it, then tap %s to use it. Walk into "
                 "the front of a chair, or into a bed, to sit or lie down. Furniture can only be moved in player "
                 "houses.",
                 a);
    }
    return 1;
}

/* Player states that belong to using a rod, net, shovel or axe. */
static int mech_tool_index(int idx) {
    return (idx >= mPlayer_INDEX_READY_ROD && idx <= mPlayer_INDEX_PUTAWAY_ROD) ||
           (idx >= mPlayer_INDEX_SLIP_NET && idx <= mPlayer_INDEX_PUTAWAY_NET) ||
           (idx >= mPlayer_INDEX_DIG_SCOOP && idx <= mPlayer_INDEX_PUTIN_SCOOP) ||
           (idx >= mPlayer_INDEX_SWING_AXE && idx <= mPlayer_INDEX_BROKEN_AXE);
}

/* F1 (first press): help for the current action or the tool in hand. Returns 0
 * (core's generic help) when none of these applies. */
static int mech_help(const PCAFrame* f, int tap) {
    int idx = f->main_index;
    int e;
    const char* a;
    char mv[64];
    char buf[PC_ACCESS_SPEECH_MAX];
    int n;

    if (tap != 1 || f->game_class != PCA_GAME_PLAY || f->play == NULL || f->player == NULL || f->menu_open ||
        f->msg_open || f->choice_open || f->paused || f->fading || f->title_demo || f->nes_active ||
        gamePT == NULL || (GAME*)f->play != gamePT || gamePT->exec != play_main) {
        return 0;
    }
    e = equipped_item();
    a = a_key();
    move_keys(mv, sizeof(mv));
    buf[0] = '\0';

    if (idx >= mPlayer_INDEX_READY_PITFALL && idx <= mPlayer_INDEX_STRUGGLE_PITFALL) {
        snprintf(buf, sizeof(buf),
                 "Stuck in a pitfall. Press %s over and over, or wiggle %s, to climb out; a rising tone marks "
                 "progress.",
                 a, mv);
    } else if (idx == mPlayer_INDEX_PUSH_SNOWBALL || idx == mPlayer_INDEX_WADE_SNOWBALL) {
        snprintf(buf, sizeof(buf),
                 "Pushing a snowball. Keep walking into it with %s to roll it; it grows as it rolls and I say its "
                 "size. With two balls I compare this one, the head, with the other: the best head is 85 percent of "
                 "the body. Then push it into the other ball. Pushing it off a cliff breaks it.",
                 mv);
    } else if (f->indoors) {
        /* tools do nothing indoors: only furniture help here */
        if (!ftr_help(f, buf, sizeof(buf))) {
            return 0;
        }
    } else if (!f->player_free && !mech_tool_index(idx)) {
        /* a cutscene, door, pickup or other scripted action with a tool in
         * hand: the tool help does not apply right now (core's generic help) */
        return 0;
    } else if ((idx >= mPlayer_INDEX_READY_ROD && idx <= mPlayer_INDEX_PUTAWAY_ROD) || e == ITM_ROD ||
               e == ITM_GOLDEN_ROD) {
        char bite[96];

        if (g_pc_settings.access_fishing_assist == 2) {
            snprintf(bite, sizeof(bite), "Three quick beeps are the bite, and %s is pressed for you.", a);
        } else {
            snprintf(bite, sizeof(bite), "Three quick beeps are the bite: press %s at once.", a);
        }
        snprintf(buf, sizeof(buf),
                 "%sFishing rod. Face water and press %s to cast; the bobber lands about 2 and a half tiles ahead. "
                 "Before casting, F says where it would land. Then I say where the fish shadows are, F repeats it. "
                 "A fish notices the bobber only about 1 tile in front of its nose, some only straight ahead; in "
                 "range means it can see it. Too close and the splash scares it. In rivers fish face upstream and "
                 "the bobber drifts down, so cast just upstream of the shadow. A soft single blip is a nibble: "
                 "wait, pressing now scares it off. %s Fishing assist is %s; change it with Escape, Settings, "
                 "Access tab.",
                 idx == mPlayer_INDEX_RELAX_ROD ? "Line in the water. " : "", a, bite, assist_name());
    } else if ((idx >= mPlayer_INDEX_SLIP_NET && idx <= mPlayer_INDEX_PUTAWAY_NET) || e == ITM_NET ||
               e == ITM_GOLDEN_NET) {
        char ready[64];

        ready[0] = '\0';
        if (idx == mPlayer_INDEX_READY_NET || idx == mPlayer_INDEX_READY_WALK_NET) {
            snprintf(ready, sizeof(ready), "Net ready: release %s to swing. ", a);
        }
        snprintf(buf, sizeof(buf),
                 "%sBug net. %s Every step makes a bug more nervous; standing still calms it. Hold %s to ready the "
                 "net, a soft tick, keep holding it and walk to creep closer, then release %s to swing. A "
                 "repeating beep points to the nearest bug within 8 tiles. Tree bugs must be caught from the side "
                 "they face, usually south. Touching a trunk shakes the tree and scares its bug, even with the net "
                 "held: stop on the tile next to the trunk, where I say stop or close enough, and swing from there.",
                 ready,
                 slow_walk_available() ? "Approach slowly: hold Right Shift while you walk, and stand still when I "
                                         "warn you."
                                       : "Approach in short steps, and stand still when I warn you.",
                 a, a);
    } else if ((idx >= mPlayer_INDEX_DIG_SCOOP && idx <= mPlayer_INDEX_PUTIN_SCOOP) || e == ITM_SHOVEL ||
               e == ITM_GOLDEN_SHOVEL) {
        snprintf(buf, sizeof(buf),
                 "Shovel. %s digs or fills the spot you face: bare ground becomes a hole, a hole gets filled in, a "
                 "crack marks something buried, so dig there. Flowers, weeds, saplings and stumps are dug up and "
                 "thrown away. Stone, rocks, trees and cliffs can't be dug. Facing diagonally, the shovel digs the "
                 "diagonal tile. After digging something up you turn to face south, so check with F before "
                 "filling. To bury an item, dig a hole, then choose Bury on the item in your pockets; saplings and "
                 "flower seeds have Plant. Bury fruit in a hole to grow a fruit tree.",
                 a);
    } else if ((idx >= mPlayer_INDEX_SWING_AXE && idx <= mPlayer_INDEX_BROKEN_AXE) || e == ITM_AXE ||
               (e >= ITM_AXE_USE_1 && e <= ITM_AXE_USE_7) || e == ITM_GOLDEN_AXE) {
        snprintf(buf, sizeof(buf),
                 "Axe. Face a tree and press %s to chop; most trees fall after 3 chops, the smallest saplings "
                 "sooner, and I count the chops.%s",
                 a, e == ITM_GOLDEN_AXE ? "" : " The axe wears out and breaks after many chops.");
    }
    if (buf[0] == '\0') {
        return 0;
    }
    n = (int)strlen(buf);
    if (n < (int)sizeof(buf)) {
        snprintf(buf + n, sizeof(buf) - n, " F1 twice: tracker and toggle keys.");
    }
    pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
    pca_log("MECH help (index %d, equipped 0x%04X)", idx, e);
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Module entry points                                                       */
/* ------------------------------------------------------------------------- */

static void mech_reset_scene(void) {
    int tip = S.slowdown_tip_given;

    fish_reset();
    memset(&S, 0, sizeof(S));
    S.slowdown_tip_given = tip;
    S.prev_idx = -1;
    S.hooked_type = -1;
    S.bug_target = -1;
    S.pat_slot = -1;
    S.bal_action = -1;
    S.snow_band = -1;
    S.snow_pct = -1;
    S.aero_cmd = -1;
    for (int i = 0; i < aINS_ACTOR_NUM; i++) {
        S.mosq_prev_action[i] = -1;
    }
    /* furniture session state belongs to the room; the one-time tips do not */
    memset(&s_ftr, 0, sizeof(s_ftr));
    s_ftr.last_move = -1;
    s_ftr.tap_id1 = -1;
    memset(&s_decor, 0, sizeof(s_decor));
}

void pca_mech_init(void) {
    s_rumble_on = 0;
    memset(&S, 0, sizeof(S));
    mech_reset_scene();
    pca_register_help(mech_help);
}

void pca_mech_update(const PCAFrame* f) {
    GAME_PLAY* play;
    PLAYER_ACTOR* pl;

    if (f->game_changed) {
        mech_reset_scene();
    }
    if (f->game_class != PCA_GAME_PLAY || f->play == NULL || f->title_demo) {
        S.drop_count = 0;
        return;
    }
    play = f->play;
    pl = (PLAYER_ACTOR*)f->player;

    /* fishing first: the bite cue is latency critical */
    if (pl != NULL) {
        fish_update(f, play);
    } else {
        fish_reset();
    }
    if (pl == NULL) {
        S.prev_idx = -1;
        S.drop_count = 0;
        s_ftr.active = 0;
        s_ftr.tap_until = 0;
        return;
    }

    bees_update(f, play);
    player_edges(f, play, pl);
    gifts_update(f, pl);
    equip_update(f, play);
    shovel_update(f, pl);
    plant_watch_update(f);
    cast_hint_update(f);
    drops_process(f);
    bugs_update(f, play, pl);
    moneyrock_update(f);
    balloon_update(f, play);
    snowman_update(f, play, pl);
    aerobics_update(f, pl);
    ftr_update(f, play, pl);
    decor_update(f, play);

    S.prev_idx = f->main_index;
}

int pca_mech_action(int action, const PCAFrame* f) {
    /* keys arrive between snapshots (SDL polling also runs inside scene
     * transitions): never touch a play instance that is no longer current */
    if (f->game_class != PCA_GAME_PLAY || f->play == NULL || f->player == NULL || gamePT == NULL ||
        (GAME*)f->play != gamePT || gamePT->exec != play_main) {
        return 0;
    }
    switch (action) {
        case PCA_ACT_READ_FACING:
            /* while the line is in the water, F reads the shadows around the bobber */
            if (fish_read(f)) {
                return 1;
            }
            /* rod out, no line: the world module names the faced tile, then the next
             * update adds where a cast lands */
            if (f->player_free && !f->indoors && rod_equipped() && f->main_index >= mPlayer_INDEX_WAIT &&
                f->main_index <= mPlayer_INDEX_DASH) {
                S.cast_hint_pending = 1;
            }
            return 0;
        case PCA_ACT_READ_STANDING:
            /* in a house room the world module names the floor; the next update adds the
             * carpet and wallpaper (decor_update) */
            if (f->indoors && !f->menu_open && !f->msg_open) {
                s_decor.query = 1;
            }
            return 0;
        default:
            return 0;
    }
}
