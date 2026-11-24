/* pc_access_tracker.c - Object tracker, user markers, target beacon, radar.
 *
 * Builds a categorised list of the things in the current field (villagers,
 * special characters, buildings and doors, items, trees, flowers, weeds,
 * rocks, buried objects, signs, furniture, bugs, fish shadows, danger, points
 * of interest, markers) about every 0.5 s. Ctrl+PgUp/PgDn change category,
 * PgUp/PgDn change object, Home describes it, End auto-walks there, grave
 * toggles distance / alphabetical sorting. Alt+1..0 are per-place markers.
 *
 * Sources: the FG item layer of the current field (named through the world
 * module), structure / NPC / insect / fish actors, villager save data for
 * residents who are not on screen, block kinds for landmarks, and the user's
 * markers (access_marks.txt). The selection is kept by a stable key, never
 * by pointer, so it survives rescans and actor respawns.
 *
 * After an End walk the tracker finishes the approach the game needs
 * (gaps G10/G14/C9): it pushes the stick until item_in_front (20 units ahead)
 * is the target, walks into building doors inside their facing windows,
 * presses villagers' door recesses, and says "Press Space" where A is needed.
 * Backspace (after nav, which only claims it while walking) stops that push.
 * Door points come from the structure actor's own position when it is
 * loaded (several shift it in their constructor). A push that stalls short
 * of a door spot slides 45 degrees each way, turns in place when on the spot,
 * and then reports against the game's own radius: "Press Space to enter" on
 * the spot, "Almost at the door: step east, then ..." close by, and "Could
 * not reach the door" only where neither A nor walking in can work.
 *
 * Characters move: while walking to one the tracker re-plans when it has
 * moved more than a couple of tiles, and on arrival it checks the talk range
 * (re-planning a few times, else "<name> moved, 2 west"). Residents who are
 * not on screen are placed from the NPC schedule, not the lagging is_home
 * flag: at home / asleep point at the door (whether it opens is decided live
 * on arrival, as aHUS_odekake_check does), out points at where the game last
 * placed them, and the walk switches to the villager once they appear.
 *
 * End on a fish shadow walks to a casting spot: a unit and facing from which
 * the cast (100 units ahead) lands about 30 units in front of the fish's
 * nose, past its splash scare. End on a tree bug stops two units out on the
 * side it faces. Ponds, the nearest river bank, ocean shore and waterfall
 * are landmarks.
 *
 * Museum exhibits (gaps G4) come from the game's static tables; the FG units
 * they face are skipped so nothing is listed twice. While the intro's house
 * choice runs, the four player houses are named by direction and state and
 * use the MY_HOUSE actor's exact door point (scenes-flow 6.3); the nearest
 * free one is preselected so Home and End work at once.
 *
 * F1 help (registered provider): while lining up after a walk, and F1 twice
 * during the house choice (F1 once there is the scenes module's explanation).
 */
#include "pc_access_internal.h"
#include "pc_settings.h"
#include "pc_keybindings.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "game.h"
#include "m_play.h"
#include "m_actor.h"
#include "m_common_data.h"
#include "m_collision_bg.h"
#include "m_field_info.h"
#include "m_name_table.h"
#include "m_npc.h"
#include "m_npc_schedule.h"
#include "m_npc_walk.h"
#include "m_event_map_npc.h"
#include "m_island.h"
#include "m_private.h"
#include "m_home_h.h"
#include "m_random_field_h.h"
#include "m_scene.h"
#include "m_scene_table.h"
#include "m_shop.h"
#include "m_room_type.h"
#include "m_museum_display.h"
#include "m_player.h"
#include "m_player_lib.h"
#include "m_demo.h"
#include "m_event.h"
#include "ac_npc.h"
#include "ac_insect_h.h"
#include "ac_gyoei.h"
#include "ac_intro_demo.h"
#include "ac_structure.h"

/* ------------------------------------------------------------------------- */
/* Tunables                                                                  */
/* ------------------------------------------------------------------------- */

#define TRK_MAX             3072
#define TRK_FG_MAX          (TRK_MAX - 256)  /* keep room for actors, POIs, markers */
#define TRK_NAME            64
#define TRK_SCAN_MS         500
#define TRK_FRESH_MS        150
#define TRK_PATH_BUDGET_MS  6                /* per-scan time for walking distances */
#define TRK_STRUCT_MAX      128
#define TRK_WARP_MAX        32
#define TRK_CACHE_SIZE      1024             /* power of two */
#define TRK_ACTOR_GUARD     256              /* max actors walked per list */

#define TRK_MARK_SLOTS      10
#define TRK_MARK_MAX        512
#define TRK_MARK_TOWN_LEN   32
#define TRK_MARKS_FILE      "access_marks.txt"
#define TRK_MARK_WALK_MS    450              /* wait for a possible third tap */

#define TRK_RADAR_MS        2500
#define TRK_RADAR_RANGE     8.0f
#define TRK_RADAR_COUNT     6
#define TRK_RADAR_GAP_MS    160

#define TRK_TB_PERIOD_MS    1000
#define TRK_TB_SELECT_MS    10000

#define TRK_AP_DOOR_MS      1500             /* longest door push */
#define TRK_AP_SHORT_MS     600              /* longest probe / turn push */
#define TRK_AP_STALL_MS     250              /* no progress for this long: stop */
#define TRK_AP_RETRIES      2                /* blocked short of a door spot: slide pushes before giving up */
#define TRK_AP_SLIDE        0x2000           /* slide push: 45 degrees off the straight line */
/* "On the spot": within rad + this. Stays inside every A check (post office
 * and Able Sisters sqrt(360) = 18.97 on rad 18; houses and cottage 40 on 39;
 * paintings 33 on 32; info signs 20 on 18), so "Press Space" is never said
 * where A fails. */
#define TRK_AP_SPOT_EXTRA   0.95f
#define TRK_PI              3.14159265358979f

#define TRK_FOLLOW_MS       900              /* least time between re-plans toward a moving character */
#define TRK_FOLLOW_MAX      12               /* re-plans during one walk */
#define TRK_FOLLOW_TRIES    3                /* re-plans after arriving out of talk range */
#define TRK_TALK_DIST       55.0f            /* Actor_ct default talk_distance (m_actor.c:168) */
#define TRK_TALK_YAW        0x2C00           /* weight_of_talk_position accepts 12530 (~0x30F2) */
#define TRK_TURN_AHEAD      0x5800           /* stick this far off the facing turns without walking (nav) */
#define TRK_STICK_FULL      72               /* full tilt */

/* Insect program actions that mean "not visible" (ac_ins_dango.c, ac_ins_mino.c). */
#define TRK_DANGO_HIDE      3                /* pill bug under a rock */
#define TRK_MINO_HIDE       2                /* bagworm / spider inside a tree */

/* aID_ACT_DECIDE_HOUSE (src/actor/ac_intro_demo.c:12-26): free roam, choosing a house. */
#define TRK_INTRO_DECIDE_HOUSE 10

/* Stable key kinds (top 4 bits of the key). */
enum {
    TRK_K_VILLAGER = 1,
    TRK_K_SPECIAL,
    TRK_K_BUILDING,
    TRK_K_BUG,
    TRK_K_FISH,
    TRK_K_FG,
    TRK_K_PROP,
    TRK_K_POI,
    TRK_K_DOOR,
    TRK_K_DANGER,
    TRK_K_MARK,
};
#define TRK_KEY(kind, v)     (((u32)(kind) << 28) | ((u32)(v) & 0x0FFFFFFFu))
#define TRK_UNIT_KEY(ux, uz) ((((u32)(uz) & 0xFFFu) << 12) | ((u32)(ux) & 0xFFFu))

/* Structure classes: where a structure id shows up in the tracker. */
enum {
    TRK_SC_SKIP = 0,   /* trains, waterfalls */
    TRK_SC_BUILDING,   /* enterable buildings: "Buildings and doors" */
    TRK_SC_POI,        /* landmarks and event stands */
    TRK_SC_SIGN,       /* reserved-lot signs, dock sign */
    TRK_SC_FACILITY,   /* dump, wishing well, boat: only through block-kind POIs */
};

/* Post-walk approach: what the game checks before A (or walking in) works. */
enum {
    TRK_AP_NONE = 0,
    TRK_AP_PROBE,     /* push until item_in_front (20 units ahead) is the target unit */
    TRK_AP_DOOR,      /* push toward a door point inside a facing window */
    TRK_AP_BOX,       /* stand inside a box around a point, facing the window */
};
enum {
    TRK_APF_NEED_A = 1,     /* the game wants A once in position: say so */
    TRK_APF_READ = 2,       /* hint says "read" instead of "enter" */
    TRK_APF_PROBE_UNIT = 4, /* door: in position when item_in_front is the door point's unit */
    TRK_APF_DIAG_E = 8,     /* player house, door east of the house: also dz + dx < 40 (aMHS_check_player_sub) */
    TRK_APF_DIAG_W = 16,    /* player house, door west of the house: also dz - dx < 40 */
    TRK_APF_BUY = 32,       /* hint says "buy" (shop and Redd's goods) */
    TRK_APF_CLAIM = 64,     /* hint says "claim it" (police lost and found) */
    TRK_APF_RAFFLE = 128,   /* hint for raffle prizes: A starts the raffle talk, not a sale */
    TRK_APF_NOOK = 256,     /* goods in Nook's store: he refuses to sell during the part-time job */
    TRK_APF_HOUSE = 512,    /* villager house door: the hint comes from the live door state (ap.anm) */
    TRK_APF_ASK = 1024,     /* Able Sisters display stand: A calls Mabel over about the design */
};

typedef struct {
    u8 mode;          /* TRK_AP_* */
    u8 rad;           /* trigger radius / half box (world units) */
    u16 flags;        /* TRK_APF_* */
    u16 yaw;          /* facing window centre (0 = south, 0x8000 = north) */
    u16 win;          /* facing half window, 0 = any facing */
    s16 px, pz;       /* door / check point / probe target centre (world units) */
    u8 anm;           /* TRK_APF_HOUSE: villager index + 1 */
    u8 pad;
} TrkApproach;

/* TrkObj.oflags */
enum {
    TRK_OF_LIVE = 1,      /* position of a live NPC actor: it may walk away */
    TRK_OF_OUT = 2,       /* resident out of sight: the position is a guess */
    TRK_OF_NEAR_HOME = 4, /* TRK_OF_OUT in the home acre (schedule FIELD) */
    TRK_OF_LOST = 8,      /* resident out, nobody knows where: the entry points at the house */
    TRK_OF_EVENT = 16,    /* an event's stand or table: first among the landmarks */
};

typedef struct {
    u32 key;          /* stable identity */
    s16 ux, uz;       /* where the object is (offsets, beacons) */
    s16 gx, gz;       /* walk target unit */
    s8 cat;           /* PCACategory (doors are folded into BUILDING) */
    s8 adjacent;      /* pca_nav_walk_to adjacent flag */
    s8 face;          /* walk onto (gx, gz), then turn to face_yaw (tree bugs, fortune teller, river bank) */
    u16 face_yaw;
    s8 fext_x, fext_z; /* furniture: footprint reaches east (+1) / west (-1), south / north of (ux, uz) */
    s8 front;          /* furniture: PCA_DIR_* its front faces, -1 not furniture */
    s16 dist;         /* walking distance in tiles, -1 unreachable, -2 not computed */
    s16 sortd;        /* sort distance in tenths of a tile */
    u8 anm;           /* resident entries: villager index + 1 */
    u8 oflags;        /* TRK_OF_* */
    TrkApproach ap;
    char name[TRK_NAME];
} TrkObj;

typedef struct {
    u16 sid;          /* structure id (0x5xxx) */
    s16 ax, az;       /* anchor unit */
    s16 ux, uz;       /* door unit (offsets) */
    s16 tx, tz;       /* walk target unit */
    s8 adjacent;
    TrkApproach ap;
} TrkStruct;

typedef struct {
    u16 id;
    s16 ux, uz;
} TrkWarp;

typedef struct {
    u32 key;          /* 0 = empty */
    s8 cat;
    char name[TRK_NAME];
} TrkCache;

typedef struct {
    const char* name;
    s8 cls;
    s8 sx, sz;        /* constructor shift: actor position minus the anchor unit centre */
    s16 ox, oz;       /* door point relative to the actor position (the game's check offsets) */
    u16 yaw, win;     /* facing window of the door check (win 0: no door check) */
    u8 rad;           /* door trigger radius */
    u8 need_a;        /* the door check also wants A */
    u8 recess;        /* villager-style door: item_in_front == anchor from the recess */
} TrkStructInfo;

typedef struct {
    char town[TRK_MARK_TOWN_LEN];
    u16 land_id;
    s16 player;
    s16 scene;
    u16 field;
    s16 slot;
    s16 ux, uz;
} TrkMark;

/* ------------------------------------------------------------------------- */
/* State                                                                     */
/* ------------------------------------------------------------------------- */

static TrkObj s_obj[TRK_MAX];
static u16 s_idx[TRK_MAX];
static int s_nobj = 0;
static int s_valid = 0;
static int s_dirty = 1;
static Uint32 s_last_scan = 0;
static int s_sort_alpha = 0;

static TrkStruct s_struct[TRK_STRUCT_MAX];
static int s_nstruct = 0;
static TrkWarp s_warp[TRK_WARP_MAX];
static int s_nwarp = 0;

static TrkCache s_cache[TRK_CACHE_SIZE];
static int s_cache_count = 0;
static int s_cache_verb = -1;     /* names depend on verbosity / spoilers */
static int s_cache_spoil = -1;

static int s_cat_rank[PCA_CAT_COUNT];
static int s_cat_first[PCA_CAT_COUNT];
static int s_cat_count[PCA_CAT_COUNT];
static int s_log_count[PCA_CAT_COUNT];

static int s_sel_cat = -1;
static u32 s_sel_key[PCA_CAT_COUNT];
static int s_sel_idx[PCA_CAT_COUNT];
static char s_sel_name[PCA_CAT_COUNT][TRK_NAME];

/* auto-walk started by the tracker or a marker */
static int s_walking = 0;
static u32 s_walk_key = 0;
static Uint32 s_walk_start = 0;
static int s_walk_gx = 0, s_walk_gz = 0, s_walk_adj = 0;
static int s_walk_face = 0;       /* the walk ends turned to a set facing (casting spot, tree bug) */
static int s_walk_talk = 0;       /* a walk to a set spot in front of a character: "Press Space to talk" */
static TrkApproach s_walk_ap;     /* approach to run when the walk arrives */
static char s_walk_label[TRK_NAME];
/* walking to a character (live actor or resident entry) */
static int s_walk_follow = 0;     /* the target is a character: follow it if it shows up / moves */
static int s_walk_live = 0;       /* the goal is the live actor's unit (not a door / last known spot) */
static int s_walk_out = 0;        /* resident entry for someone out of sight */
static int s_walk_tries = 0;      /* re-plans after arriving out of talk range */
static int s_walk_replans = 0;    /* re-plans during the walk */
static Uint32 s_walk_replan_at = 0;
static char s_walk_who[TRK_NAME]; /* plain character name for the follow labels */

/* post-walk approach in progress */
static struct {
    int active;
    int owned;                    /* the stick override is ours */
    TrkApproach ap;
    Uint32 start, progress;
    float best_d;
    int best_yaw;
    int turn_here;                /* stuck inside the game's limit but not ours: turn in place there */
    int retry;                    /* slide pushes tried after stalling short of the spot */
    int slide;                    /* yaw added to the push toward the spot (0 = straight) */
    float slide_d;                /* distance to the point when the slide began */
    int face;                     /* on the spot but facing away: turning in place, then the verdict */
} s_ap;

/* target beacon */
static u32 s_tb_key = 0;
static int s_tb_cat = 0;
static Uint32 s_tb_until = 0;
static Uint32 s_tb_next = 0;

/* radar */
static struct {
    s8 cat;
    s16 ux, uz;
    Uint32 at;
} s_ping[TRK_RADAR_COUNT];
static int s_nping = 0;
static Uint32 s_radar_next = 0;

/* markers */
static TrkMark s_marks[TRK_MARK_MAX];
static int s_nmarks = 0;
static int s_mark_pending = -1;
static Uint32 s_mark_pending_at = 0;
static struct {
    int valid;
    char town[TRK_MARK_TOWN_LEN];
    u16 land_id;
    int player;
    int scene;
    u16 field;
} s_place;

/* Fixed category order (Stardew Access style logical order). */
static const s8 s_cat_order[] = {
    PCA_CAT_VILLAGER, PCA_CAT_SPECIAL_NPC, PCA_CAT_BUILDING, PCA_CAT_ITEM,   PCA_CAT_TREE,
    PCA_CAT_FLOWER,   PCA_CAT_WEED,        PCA_CAT_ROCK,     PCA_CAT_BURIED, PCA_CAT_SIGN,
    PCA_CAT_FURNITURE, PCA_CAT_BUG,        PCA_CAT_FISH,     PCA_CAT_DANGER, PCA_CAT_POI,
    PCA_CAT_MARK,
};
#define TRK_NUM_ORDER ((int)(sizeof(s_cat_order) / sizeof(s_cat_order[0])))

static const char* const s_cat_fallback[PCA_CAT_COUNT] = {
    "Nothing", "Villagers", "Special characters", "Buildings and doors", "Doors", "Items", "Trees",
    "Flowers", "Weeds", "Rocks", "Buried objects", "Signs", "Furniture", "Bugs", "Fish", "Water",
    "Terrain", "Danger", "Points of interest", "Markers",
};

/* Beacon pitch / timbre per category: characters low and soft, objects higher. */
static const struct {
    float freq;
    int wave;
} s_cat_tone[PCA_CAT_COUNT] = {
    [PCA_CAT_NONE] = { 500.0f, PC_ACCESS_WAVE_SINE },
    [PCA_CAT_VILLAGER] = { 440.0f, PC_ACCESS_WAVE_SINE },
    [PCA_CAT_SPECIAL_NPC] = { 523.0f, PC_ACCESS_WAVE_SINE },
    [PCA_CAT_BUILDING] = { 330.0f, PC_ACCESS_WAVE_SQUARE },
    [PCA_CAT_DOOR] = { 330.0f, PC_ACCESS_WAVE_SQUARE },
    [PCA_CAT_ITEM] = { 880.0f, PC_ACCESS_WAVE_TRIANGLE },
    [PCA_CAT_TREE] = { 262.0f, PC_ACCESS_WAVE_TRIANGLE },
    [PCA_CAT_FLOWER] = { 1047.0f, PC_ACCESS_WAVE_SINE },
    [PCA_CAT_WEED] = { 698.0f, PC_ACCESS_WAVE_SAW },
    [PCA_CAT_ROCK] = { 196.0f, PC_ACCESS_WAVE_SQUARE },
    [PCA_CAT_BURIED] = { 622.0f, PC_ACCESS_WAVE_SAW },
    [PCA_CAT_SIGN] = { 587.0f, PC_ACCESS_WAVE_SQUARE },
    [PCA_CAT_FURNITURE] = { 494.0f, PC_ACCESS_WAVE_TRIANGLE },
    [PCA_CAT_BUG] = { 1175.0f, PC_ACCESS_WAVE_TRIANGLE },
    [PCA_CAT_FISH] = { 294.0f, PC_ACCESS_WAVE_SINE },
    [PCA_CAT_WATER] = { 250.0f, PC_ACCESS_WAVE_SINE },
    [PCA_CAT_TERRAIN] = { 250.0f, PC_ACCESS_WAVE_TRIANGLE },
    [PCA_CAT_DANGER] = { 220.0f, PC_ACCESS_WAVE_SAW },
    [PCA_CAT_POI] = { 392.0f, PC_ACCESS_WAVE_SQUARE },
    [PCA_CAT_MARK] = { 784.0f, PC_ACCESS_WAVE_SINE },
};

static void scan(const PCAFrame* f);
static int tracker_usable(const PCAFrame* f);
static int museum_exhibit_unit(int scene, int ux, int uz);
static TrkObj* set_sel(int cat, int idx);

/* ------------------------------------------------------------------------- */
/* Small helpers                                                             */
/* ------------------------------------------------------------------------- */

static int w2u(float w) {
    return (int)floorf(w / 40.0f);
}

static int cat_valid(int cat) {
    return cat > PCA_CAT_NONE && cat < PCA_CAT_COUNT;
}

static const char* cat_name(int cat) {
    const char* n;
    if (!cat_valid(cat)) {
        return "Objects";
    }
    n = pca_category_name(cat);
    return (n && n[0]) ? n : s_cat_fallback[cat];
}

static void capitalize(char* s) {
    if (s && s[0] >= 'a' && s[0] <= 'z') {
        s[0] = (char)(s[0] - 'a' + 'A');
    }
}

/* Keyboard key bound to a game button ("Space", "Left Shift"). */
static const char* bind_name(PCInputCode code) {
    const char* n = pc_input_code_name(code);

    if (n == NULL || n[0] == '\0') {
        return "unbound";
    }
    if (strcmp(n, "Return") == 0) {
        return "Enter";
    }
    return n;
}

/* The island's two acres (m_island.h), part of the town field. */
static int unit_on_island(int ux, int uz) {
    int bx = ux >> 4;

    return ux >= 0 && uz >= 0 && (uz >> 4) == mISL_BLOCK_Z && (bx == mISL_BLOCK_X0 || bx == mISL_BLOCK_X1);
}

/* Replaces characters that would break the marks file. */
static void sanitize_field(char* s) {
    for (; *s; s++) {
        if (*s == '|' || *s == '\n' || *s == '\r') {
            *s = '_';
        }
    }
}

static TrkObj* find_obj_key(u32 key) {
    for (int i = 0; i < s_nobj; i++) {
        if (s_obj[i].key == key) {
            return &s_obj[i];
        }
    }
    return NULL;
}

/* Object by key inside a category range (valid after a finished scan). */
static TrkObj* find_obj_cat_key(int cat, u32 key) {
    if (!cat_valid(cat) || key == 0) {
        return NULL;
    }
    for (int i = 0; i < s_cat_count[cat]; i++) {
        TrkObj* o = &s_obj[s_cat_first[cat] + i];
        if (o->key == key) {
            return o;
        }
    }
    return NULL;
}

/* Appends an object; drops it silently when full, unnamed or untracked. */
static TrkObj* add_obj(u32 key, int cat, int ux, int uz, int gx, int gz, int adjacent, const char* name) {
    TrkObj* o;

    if (s_nobj >= TRK_MAX || !name || !name[0] || !cat_valid(cat) || s_cat_rank[cat] < 0) {
        return NULL;
    }
    o = &s_obj[s_nobj++];
    o->key = key;
    o->cat = (s8)cat;
    o->ux = (s16)ux;
    o->uz = (s16)uz;
    o->gx = (s16)gx;
    o->gz = (s16)gz;
    o->adjacent = (s8)(adjacent ? 1 : 0);
    o->face = 0;
    o->face_yaw = 0;
    o->fext_x = 0;
    o->fext_z = 0;
    o->front = -1;
    o->dist = -2;
    o->sortd = 0;
    o->anm = 0;
    o->oflags = 0;
    memset(&o->ap, 0, sizeof(o->ap));
    snprintf(o->name, sizeof(o->name), "%s", name);
    capitalize(o->name);
    if (g_pca.scene == SCENE_FG && !g_pca.indoors && g_pca.player != NULL) {
        /* the island is in the same field but only the boat goes there */
        int there = unit_on_island(ux, uz), here = unit_on_island(g_pca.ux, g_pca.uz);
        if (there != here) {
            size_t n = strlen(o->name);
            snprintf(o->name + n, sizeof(o->name) - n, "%s", there ? ", on the island" : ", in town");
        }
    }
    return o;
}

/* "3 north, 2 east" from the nav module, with a local fallback. */
static void offset_text(int dx, int dz, char* out, int size) {
    int n;

    out[0] = '\0';
    pca_describe_offset(dx, dz, out, size);
    if (out[0]) {
        return;
    }
    if (dx == 0 && dz == 0) {
        snprintf(out, size, "here");
        return;
    }
    n = 0;
    if (dz != 0) {
        n = snprintf(out, size, "%d %s", dz < 0 ? -dz : dz, dz < 0 ? "north" : "south");
    }
    if (dx != 0 && n >= 0 && n < size) {
        snprintf(out + n, size - n, "%s%d %s", n ? ", " : "", dx < 0 ? -dx : dx, dx < 0 ? "west" : "east");
    }
}

static void obj_offset_text(const PCAFrame* f, const TrkObj* o, char* out, int size) {
    offset_text(o->ux - f->ux, o->uz - f->uz, out, size);
}

/* Walking distance to stand at (or next to) the object; -1 unreachable.
 * pca_nav_path_distance calls a unit one could stand on but the flood never
 * reached unreachable, which is right for things picked up, dug or netted
 * there (an item up a cliff). A building, sign or character on such a unit
 * (the train station's raised floor, 56,22 in the fixture town, or a house's
 * side) is walked up to instead: nav stops next to it ("Arrived near Train
 * station"), so it counts as its nearest reached neighbour plus one. */
static int obj_path_dist(const TrkObj* o) {
    static const int dx8[8] = { 0, 1, 0, -1, 1, 1, -1, -1 };
    static const int dz8[8] = { 1, 0, -1, 0, 1, -1, 1, -1 };
    int best = pca_nav_path_distance(o->gx, o->gz);

    if (o->adjacent) {
        for (int k = 0; k < 4; k++) {
            int d = pca_nav_path_distance(o->gx + dx8[k], o->gz + dz8[k]);
            if (d >= 0 && (best < 0 || d < best)) {
                best = d;
            }
        }
    }
    if (best < 0 && o->cat != PCA_CAT_ITEM && o->cat != PCA_CAT_FLOWER && o->cat != PCA_CAT_WEED &&
        o->cat != PCA_CAT_BURIED && o->cat != PCA_CAT_BUG && o->cat != PCA_CAT_FISH &&
        pca_world_unit_walkable(o->gx, o->gz)) {
        for (int k = 0; k < 8; k++) {
            int nx = o->gx + dx8[k], nz = o->gz + dz8[k];
            int d = pca_world_unit_walkable(nx, nz) ? pca_nav_path_distance(nx, nz) : -1;
            if (d >= 0 && (best < 0 || d + 1 < best)) {
                best = d + 1;
            }
        }
    }
    return best;
}

static void steps_text(const TrkObj* o, int dist, char* out, int size) {
    if (dist == -1) {
        /* a shadow out in the water may still be in reach of a cast (End) */
        snprintf(out, size, o->cat == PCA_CAT_FISH ? "out in the water" : "not reachable");
    } else if (dist < 0) {
        out[0] = '\0';
    } else if (dist == 0) {
        /* a facing goal is a spot near the thing (two units out from a tree
         * bug, the fortune teller's front, a river bank), not the thing */
        snprintf(out, size, "%s",
                 o->adjacent ? "next to you"
                 : o->face   ? (o->cat == PCA_CAT_BUG ? "at the catching spot" : "in position")
                             : "you are there");
    } else if (dist == 1) {
        snprintf(out, size, "1 step");
    } else {
        snprintf(out, size, "%d steps", dist);
    }
}

/* Straight-line distance from the player to a unit centre, in tenths of a tile. */
static int euclid_tenths(const PCAFrame* f, int ux, int uz) {
    float dx = (ux * 40.0f + 20.0f - f->px) / 40.0f;
    float dz = (uz * 40.0f + 20.0f - f->pz) / 40.0f;
    float d = sqrtf(dx * dx + dz * dz) * 10.0f;
    return d > 32000.0f ? 32000 : (int)(d + 0.5f);
}

/* Approach that faces a unit until item_in_front is that unit. */
static void ap_set_probe(TrkApproach* ap, int ux, int uz) {
    memset(ap, 0, sizeof(*ap));
    ap->mode = TRK_AP_PROBE;
    ap->px = (s16)(ux * 40 + 20);
    ap->pz = (s16)(uz * 40 + 20);
}

/* Approach for a door point (world units) with a facing window. */
static void ap_set_door(TrkApproach* ap, float px, float pz, u16 yaw, u16 win, int rad, int flags) {
    memset(ap, 0, sizeof(*ap));
    ap->mode = TRK_AP_DOOR;
    ap->flags = (u16)flags;
    ap->rad = (u8)rad;
    ap->yaw = yaw;
    ap->win = win;
    ap->px = (s16)px;
    ap->pz = (s16)pz;
}

/* Villager house: stand in the door recess (anchor + 1 south), pressed
 * north until item_in_front is the anchor (the DUMMY id), then A (G10).
 * idx = the villager living there (-1 unknown): the hint then says whether
 * the door opens. */
static void ap_set_npc_house(TrkApproach* ap, int ax, int az, int idx) {
    ap_set_door(ap, ax * 40.0f + 20.0f, az * 40.0f + 20.0f, 0x8000, 0x1800, 40,
                TRK_APF_NEED_A | TRK_APF_PROBE_UNIT | (idx >= 0 ? TRK_APF_HOUSE : 0));
    ap->anm = (u8)(idx >= 0 ? idx + 1 : 0);
}

static void ping_unit(const PCAFrame* f, int cat, int ux, int uz) {
    float dx = (ux * 40.0f + 20.0f - f->px) / 40.0f;
    float dz = (uz * 40.0f + 20.0f - f->pz) / 40.0f;

    if (!cat_valid(cat)) {
        cat = PCA_CAT_NONE;
    }
    pc_access_beacon(dx, dz, s_cat_tone[cat].freq, s_cat_tone[cat].wave);
}

/* ------------------------------------------------------------------------- */
/* Name cache for FG item ids (names that depend only on the id)             */
/* ------------------------------------------------------------------------- */

static void cache_clear(void) {
    memset(s_cache, 0, sizeof(s_cache));
    s_cache_count = 0;
}

/* World names change with verbosity (signboard patterns) and spoilers
 * (buried items, money rocks): drop cached names when those change. */
static void cache_check_settings(void) {
    int v = pca_verbosity();
    int s = g_pc_settings.access_spoilers ? 1 : 0;

    if (v != s_cache_verb || s != s_cache_spoil) {
        cache_clear();
        s_cache_verb = v;
        s_cache_spoil = s;
    }
}

static TrkCache* cache_slot(u32 key, int insert) {
    u32 h = (key * 2654435761u) >> 22; /* top 10 bits */

    for (int i = 0; i < TRK_CACHE_SIZE; i++) {
        TrkCache* c = &s_cache[(h + (u32)i) & (TRK_CACHE_SIZE - 1)];
        if (c->key == key) {
            return c;
        }
        if (c->key == 0) {
            if (insert && s_cache_count < TRK_CACHE_SIZE * 3 / 4) {
                c->key = key;
                s_cache_count++;
                return c;
            }
            return NULL;
        }
    }
    return NULL;
}

/* Cache key spaces: 0x80000000 FG item names, 0x40000000 NPC names by id,
 * 0x20000000 NPC names by actor (profile + npc_id). Cleared on scene change. */
static void npc_name_id_cached(u16 id, char* out, int size) {
    u32 key = 0x40000000u | id;
    TrkCache* c = cache_slot(key, 0);

    if (c) {
        snprintf(out, size, "%.*s", size - 1, c->name); /* callers' buffers may be shorter than TRK_NAME */
        return;
    }
    out[0] = '\0';
    pca_text_npc_name_id(out, size, id);
    if (out[0] && (c = cache_slot(key, 1)) != NULL) {
        c->cat = PCA_CAT_VILLAGER;
        snprintf(c->name, sizeof(c->name), "%s", out);
    }
}

static void npc_name_actor_cached(ACTOR* a, char* out, int size) {
    u32 key = 0x20000000u | (((u32)(u16)a->id & 0xFFFu) << 16) | a->npc_id;
    TrkCache* c = cache_slot(key, 0);

    if (c) {
        snprintf(out, size, "%s", c->name);
        return;
    }
    out[0] = '\0';
    pca_text_npc_name(out, size, (struct actor_s*)a);
    if (out[0] && (c = cache_slot(key, 1)) != NULL) {
        c->cat = PCA_CAT_SPECIAL_NPC;
        snprintf(c->name, sizeof(c->name), "%s", out);
    }
}

/* ------------------------------------------------------------------------- */
/* FG classification fallback (used when the world module can't say)        */
/* ------------------------------------------------------------------------- */

/* IS_ITEM_TREE_STUMP without the macro's precedence warnings. */
static int is_stump(u16 it) {
    return (it >= TREE_STUMP001 && it <= TREE_STUMP004) || (it >= TREE_PALM_STUMP001 && it <= TREE_PALM_STUMP004) ||
           (it >= CEDAR_TREE_STUMP001 && it <= CEDAR_TREE_STUMP004) ||
           (it >= GOLD_TREE_STUMP001 && it <= GOLD_TREE_STUMP004);
}

static int fg_fallback_cat(u16 it, int indoors) {
    switch (ITEM_NAME_GET_TYPE(it)) {
        case NAME_TYPE_ITEM0:
            if (IS_ITEM_GRASS(it)) return PCA_CAT_WEED;
            if (IS_ITEM_FLOWER(it) || it == FLOWER_SEED) return PCA_CAT_FLOWER;
            if (IS_ITEM_TREE(it) || IS_ITEM_GROWN_TREE(it) || is_stump(it)) return PCA_CAT_TREE;
            if (IS_ITEM_ROCK(it)) return PCA_CAT_ROCK;
            if (ITEM_IS_SIGNBOARD(it) || it == MESSAGE_BOARD0 || it == MESSAGE_BOARD1 ||
                (it >= MAP_BOARD0 && it <= MUSIC_BOARD1)) {
                return PCA_CAT_SIGN;
            }
            if (ITEM_IS_BURIED_PITFALL_HOLE(it) || ITEM_IS_BURIED_PITFALL_HOLE_RSV(it)) {
                /* drawn as an ordinary crack (gaps C3): a pitfall only with spoilers */
                return g_pc_settings.access_spoilers ? PCA_CAT_DANGER : PCA_CAT_BURIED;
            }
            if (it == SHINE_SPOT) return PCA_CAT_BURIED;
            if (it == HONEYCOMB) return PCA_CAT_ITEM;
            return PCA_CAT_NONE;
        case NAME_TYPE_FTR0:
        case NAME_TYPE_FTR1:
            return indoors ? PCA_CAT_FURNITURE : PCA_CAT_ITEM;
        case NAME_TYPE_ITEM1:
            return PCA_CAT_ITEM;
        case NAME_TYPE_PROPS:
            if (it <= ACTOR_PROP_HANIWA3 || (it >= SNOWMAN0 && it <= SNOWMAN8) ||
                it == ACTOR_PROP_VILLAGER_SIGNBOARD) {
                return PCA_CAT_SIGN;
            }
            return PCA_CAT_NONE;
        case NAME_TYPE_PAD15:
            if (ITEM_IS_DUMMY_MAILBOX(it) || (it >= DUMMY_HANIWA0 && it <= DUMMY_HANIWA3) || it == DUMMY_RESERVE ||
                it == DUMMY_NAMEPLATE) {
                return PCA_CAT_SIGN;
            }
            return PCA_CAT_NONE;
        default:
            return PCA_CAT_NONE;
    }
}

static void fallback_name(u16 it, int buried, int cat, char* out, int size) {
    int type = ITEM_NAME_GET_TYPE(it);
    const char* n = NULL;

    out[0] = '\0';
    if (buried) {
        snprintf(out, size, "Buried object");
        return;
    }
    if (type == NAME_TYPE_ITEM1 || type == NAME_TYPE_FTR0 || type == NAME_TYPE_FTR1 || it == HONEYCOMB) {
        pca_text_item_name(out, size, it);
        if (out[0]) {
            return;
        }
    }
    if (is_stump(it)) n = "Stump";
    else if (IS_ITEM_STONE_TC(it) && g_pc_settings.access_spoilers) n = "Money rock";
    else if (ITEM_IS_DUMMY_MAILBOX(it) || (it >= ACTOR_PROP_MAILBOX0 && it < ACTOR_PROP_HANIWA0)) n = "Mailbox";
    else if ((it >= ACTOR_PROP_HANIWA0 && it <= ACTOR_PROP_HANIWA3) || (it >= DUMMY_HANIWA0 && it <= DUMMY_HANIWA3))
        n = "Gyroid";
    else if (it >= SNOWMAN0 && it <= SNOWMAN8) n = "Snowman";
    else if (it == ACTOR_PROP_VILLAGER_SIGNBOARD || it == DUMMY_NAMEPLATE) n = "Nameplate";
    else if (it == DUMMY_RESERVE) n = "Reserved lot sign";
    else if (it == MESSAGE_BOARD0 || it == MESSAGE_BOARD1) n = "Bulletin board";
    else if (it == MAP_BOARD0 || it == MAP_BOARD1) n = "Town map";
    else if (it == MUSIC_BOARD0 || it == MUSIC_BOARD1) n = "Town tune board";
    else if (ITEM_IS_SIGNBOARD(it)) n = "Sign";
    else if (it == SHINE_SPOT) n = "Glowing spot";
    else {
        switch (cat) {
            case PCA_CAT_TREE: n = "Tree"; break;
            case PCA_CAT_FLOWER: n = "Flower"; break;
            case PCA_CAT_WEED: n = "Weeds"; break;
            case PCA_CAT_ROCK: n = "Rock"; break;
            case PCA_CAT_BURIED: n = "Buried object"; break;
            case PCA_CAT_DANGER: n = "Pitfall"; break;
            case PCA_CAT_FURNITURE: n = "Furniture"; break;
            case PCA_CAT_ITEM: n = "Item"; break;
            case PCA_CAT_SIGN: n = "Sign"; break;
            default: n = ""; break;
        }
    }
    snprintf(out, size, "%s", n);
}

/* Names an FG unit through the world module. Outdoors, names that only
 * depend on the item id are cached; indoors nothing is (furniture names
 * carry what stands on them, shop goods come from the shop's own tables).
 * `blank` = the unit holds EMPTY_NO / RSV_NO (rooms: furniture and goods are
 * named through the room clips). Returns the PCACategory, NONE to skip. */
static int describe_fg(const PCAFrame* f, int ux, int uz, u16 it, int buried, int blank, char* out, int size) {
    int type = ITEM_NAME_GET_TYPE(it);
    int cacheable = !f->indoors && !blank &&
                    (buried || type == NAME_TYPE_ITEM0 || type == NAME_TYPE_ITEM1 || type == NAME_TYPE_FTR0 ||
                     type == NAME_TYPE_FTR1);
    u32 ckey = 0x80000000u | ((u32)(buried ? 1 : 0) << 16) | (u32)it;
    int actor_hit = 0;
    TrkCache* c;
    int cat;

    if (cacheable && (c = cache_slot(ckey, 0)) != NULL) {
        snprintf(out, size, "%s", c->name);
        return c->cat;
    }
    out[0] = '\0';
    cat = pca_world_describe_unit(ux, uz, out, size);
    if (cat == PCA_CAT_VILLAGER || cat == PCA_CAT_SPECIAL_NPC || cat == PCA_CAT_BUG || cat == PCA_CAT_FISH) {
        /* an actor stands on the unit; name the item ourselves and retry next scan */
        actor_hit = 1;
        cat = PCA_CAT_NONE;
        out[0] = '\0';
    }
    if (cat == PCA_CAT_NONE && out[0]) {
        /* contract: secondary unit of a multi-unit thing (far half of a bed,
         * building wall). The main unit is listed instead. */
        return PCA_CAT_NONE;
    }
    if (cat == PCA_CAT_TERRAIN || cat == PCA_CAT_WATER) {
        /* the world named the ground, not the item on it */
        cat = PCA_CAT_NONE;
        out[0] = '\0';
    }
    if (!cat_valid(cat) || !out[0]) {
        if (blank) {
            return PCA_CAT_NONE;
        }
        cat = buried ? PCA_CAT_BURIED : fg_fallback_cat(it, f->indoors);
        fallback_name(it, buried, cat, out, size);
    } else if (buried && cat != PCA_CAT_BURIED && cat != PCA_CAT_DANGER) {
        /* never reveal what is buried */
        cat = PCA_CAT_BURIED;
        snprintf(out, size, "Buried object");
    }
    if (cacheable && !actor_hit && (c = cache_slot(ckey, 1)) != NULL) {
        c->cat = (s8)cat;
        snprintf(c->name, sizeof(c->name), "%s", out);
    }
    return cat;
}

/* ------------------------------------------------------------------------- */
/* Structures (buildings, landmarks)                                         */
/* ------------------------------------------------------------------------- */

/* Door check of an enterable building (actors.md 7.3, verified in the
 * ac_*_move.c_inc check procs): offsets from the actor's world position.
 * Windows are the game's minus a margin; 0x4000-0x8000 is "between east and
 * north". */
static void struct_door(TrkStructInfo* si, int ox, int oz, u16 yaw, int rad, int need_a) {
    si->ox = (s16)ox;
    si->oz = (s16)oz;
    si->yaw = yaw;
    si->win = 0x1C00;
    si->rad = (u8)rad;
    si->need_a = (u8)need_a;
}

/* Constructor shift of the actor position (ac_shop.c, ac_post_office.c and
 * ac_needlework_shop.c move it -20,+20; ac_conveni.c -40,0; ac_super.c and
 * ac_depart.c -20,-20; ac_cottage.c +20,+20). Used when the actor is not
 * loaded; a loaded actor's own position wins. */
static void struct_shift(TrkStructInfo* si, int sx, int sz) {
    si->sx = (s8)sx;
    si->sz = (s8)sz;
}

static void struct_info(u16 sid, TrkStructInfo* si) {
    memset(si, 0, sizeof(*si));
    si->cls = TRK_SC_SKIP;

    if (sid >= NPC_HOUSE_START && sid < NPC_HOUSE_END) {
        /* door recess (anchor + 1 south) holds the walk; see ap_set_npc_house */
        si->cls = TRK_SC_BUILDING;
        si->oz = 40;
        si->recess = 1;
        return;
    }
    if (sid < STRUCTURE_START || sid >= STRUCTURE_END) {
        return;
    }
    if (sid >= HOUSE0 && sid <= HOUSE3) {
        /* aMHS_check_player_sub: within 40 of (W.x + 2*posX, W.z + 40), A, facing
         * north-west (side 0, door east) or north-east (side 1, door west) */
        int side = (sid - HOUSE0) & 1;
        si->cls = TRK_SC_BUILDING;
        struct_door(si, side ? -40 : 40, 40, side ? 0x6000 : 0xA000, 39, 1);
        return;
    }
    if (sid >= SIGN00 && sid <= SIGN20) {
        si->cls = TRK_SC_SIGN;
        si->name = "Reserved lot sign";
        return;
    }
    if (sid >= WINDMILL0 && sid <= WINDMILL4) {
        si->cls = TRK_SC_POI;
        si->name = "Windmill";
        return;
    }
    if (sid >= HTABLE0 && sid <= HTABLE2) {
        si->cls = TRK_SC_POI;
        si->name = "Harvest Festival table";
        return;
    }
    switch (sid) {
        /* walk-in doors: radius sqrt(550 / 260 / 240), facing north-east */
        case SHOP0: si->cls = TRK_SC_BUILDING; si->name = "Nook's Cranny"; struct_door(si, -38, 42, 0x6000, 23, 0); struct_shift(si, -20, 20); break;
        case SHOP1: si->cls = TRK_SC_BUILDING; si->name = "Nook 'n' Go"; struct_door(si, -14, 76, 0x6000, 16, 0); struct_shift(si, -40, 0); break;
        case SHOP2: si->cls = TRK_SC_BUILDING; si->name = "Nookway"; struct_door(si, -38, 96, 0x6000, 15, 0); struct_shift(si, -20, -20); break;
        case SHOP3: si->cls = TRK_SC_BUILDING; si->name = "Nookington's"; struct_door(si, -38, 96, 0x6000, 15, 0); struct_shift(si, -20, -20); break;
        /* A doors: radius sqrt(360), facing north-east */
        case POST_OFFICE: si->cls = TRK_SC_BUILDING; si->name = "Post office"; struct_door(si, -40, 50, 0x6000, 18, 1); struct_shift(si, -20, 20); break;
        case NEEDLEWORK_SHOP: si->cls = TRK_SC_BUILDING; si->name = "Able Sisters"; struct_door(si, -40, 50, 0x6000, 18, 1); struct_shift(si, -20, 20); break;
        case TRAIN_STATION: si->cls = TRK_SC_BUILDING; si->name = "Train station"; si->oz = 40; break;
        /* walk-in: radius sqrt(1100), facing north-west */
        case POLICE_STATION: si->cls = TRK_SC_BUILDING; si->name = "Police station"; struct_door(si, 24, 40, 0xA000, 33, 0); break;
        /* walk-in, facing north within 45 degrees */
        case BROKER_TENT: si->cls = TRK_SC_BUILDING; si->name = "Crazy Redd's tent"; struct_door(si, 0, 60, 0x8000, 28, 0); break;
        case FORTUNE_TENT: si->cls = TRK_SC_BUILDING; si->name = "Katrina's tent"; struct_door(si, 0, 60, 0x8000, 21, 0); break;
        case KAMAKURA: si->cls = TRK_SC_BUILDING; si->name = "Igloo"; struct_door(si, 0, 40, 0x8000, 39, 0); break;
        case TENT: si->cls = TRK_SC_BUILDING; si->name = "Camper's tent"; struct_door(si, 0, 40, 0x8000, 39, 0); break;
        case MUSEUM: si->cls = TRK_SC_BUILDING; si->name = "Museum"; struct_door(si, 0, 100, 0x8000, 33, 0); break;
        /* A, within 40 of world.position + 20 (itself shifted +20,+20 in the ct), facing north-west */
        case COTTAGE_MY: si->cls = TRK_SC_BUILDING; si->name = "Your island cottage"; struct_door(si, 20, 20, 0xA000, 39, 1); struct_shift(si, 20, 20); break;
        /* item_in_front == DUMMY_COTTAGE_NPC (anchor) + A, door recess like a villager house */
        case COTTAGE_NPC: si->cls = TRK_SC_BUILDING; si->name = "Islander's cottage"; si->oz = 40; si->recess = 1; break;
        case WISHING_WELL: si->cls = TRK_SC_FACILITY; si->name = "Wishing well"; break;
        case DUMP: si->cls = TRK_SC_FACILITY; si->name = "Dump"; break;
        case BOAT: si->cls = TRK_SC_FACILITY; si->name = "Kapp'n's boat"; break;
        case PORT_SIGN: si->cls = TRK_SC_SIGN; si->name = "Dock sign"; break;
        case DESIGNER_CAR: si->cls = TRK_SC_POI; si->name = "Gracie's car"; break;
        /* landmark names as the world module (F, G, Ctrl+F) says them */
        case SAKURA_TABLE0:
        case SAKURA_TABLE1: si->cls = TRK_SC_POI; si->name = "Picnic mat"; break;
        case AEROBICS_RADIO: si->cls = TRK_SC_POI; si->name = "Aerobics radio"; break;
        case FIREWORKS_STALL0:
        case FIREWORKS_STALL1: si->cls = TRK_SC_POI; si->name = "Festival stand"; break;
        case NEWYEAR_SHRINE0:
        case NEWYEAR_SHRINE1: si->cls = TRK_SC_POI; si->name = "Festival table"; break;
        case NEWYEAR_TABLE: si->cls = TRK_SC_POI; si->name = "Fortune table"; break;
        case NEWYEAR_COUNTDOWN0:
        case NEWYEAR_COUNTDOWN1: si->cls = TRK_SC_POI; si->name = "Countdown board"; break;
        case SPORTSFAIR_BALLS_RED:
        case SPORTSFAIR_BALLS_WHITE: si->cls = TRK_SC_POI; si->name = "Ball toss balls"; break;
        case SPORTSFAIR_BASKET_RED:
        case SPORTSFAIR_BASKET_WHITE: si->cls = TRK_SC_POI; si->name = "Ball toss basket"; break;
        case FISHCHECK_STAND0:
        case FISHCHECK_STAND1: si->cls = TRK_SC_POI; si->name = "Fishing tourney stand"; break;
        case KOINOBORI_WINDSOCK: si->cls = TRK_SC_POI; si->name = "Carp streamer"; break;
        case LOTUS: si->cls = TRK_SC_POI; si->name = "Lotus pond"; break;
        case MIKANBOX: si->cls = TRK_SC_POI; si->name = "Orange crate"; break;
        case DOUZOU: si->cls = TRK_SC_POI; si->name = "Statue"; break;
        case TOUDAI: si->cls = TRK_SC_POI; si->name = "Lighthouse"; break;
        case GHOG: si->cls = TRK_SC_POI; si->name = "Groundhog Day stand"; break;
        case BRIDGE_A0:
        case BRIDGE_A1: si->cls = TRK_SC_POI; si->name = "Bridge"; break;
        case FLAG: si->cls = TRK_SC_POI; si->name = "Island flag"; break; /* only on the island (m_island.c:293) */
        default: break; /* trains, waterfalls */
    }
}

/* Stands and tables set up only for an event (l_ev_structure_table,
 * m_event.c, and the harvest tables): where the event happens, so listed
 * first among the landmarks while they stand. */
static int struct_is_event(u16 sid) {
    switch (sid) {
        case DESIGNER_CAR:
        case SAKURA_TABLE0:
        case SAKURA_TABLE1:
        case AEROBICS_RADIO:
        case FIREWORKS_STALL0:
        case FIREWORKS_STALL1:
        case NEWYEAR_SHRINE0:
        case NEWYEAR_SHRINE1:
        case NEWYEAR_TABLE:
        case NEWYEAR_COUNTDOWN0:
        case NEWYEAR_COUNTDOWN1:
        case SPORTSFAIR_BALLS_RED:
        case SPORTSFAIR_BALLS_WHITE:
        case SPORTSFAIR_BASKET_RED:
        case SPORTSFAIR_BASKET_WHITE:
        case FISHCHECK_STAND0:
        case FISHCHECK_STAND1:
        case GHOG:
        case KOINOBORI_WINDSOCK:
            return 1;
        default:
            return sid >= HTABLE0 && sid <= HTABLE2;
    }
}

/* Intro (SCENE_FG, INTRO_DEMO action DECIDE_HOUSE during the first intro):
 * the new player is choosing one of the four houses (scenes-flow 6.3). */
static int intro_choosing_house(const PCAFrame* f) {
    mDemo_Clip_c* clip;

    if (f->scene != SCENE_FG || f->indoors || !mEv_CheckFirstIntro()) {
        return 0;
    }
    clip = Common_Get(clip).demo_clip;
    if (clip == NULL || clip->type != mDemo_CLIP_TYPE_INTRO_DEMO || clip->demo_class == NULL) {
        return 0;
    }
    return ((INTRO_DEMO_ACTOR*)clip->demo_class)->action == TRK_INTRO_DECIDE_HOUSE;
}

static int s_intro_houses = 0;    /* intro_choosing_house() at the last scan */
static int s_intro_presel = 0;    /* a house was preselected for this house choice */

/* Exact door point of player house sid: the MY_HOUSE actor's arg0_f/arg1_f
 * (ac_my_house.c:166-172, checked by aMHS_check_player_sub). 0 when the actor
 * is not loaded. Read-only. */
static int house_door_point(u16 sid, float* x, float* z) {
    GAME_PLAY* play = (GAME_PLAY*)g_pca.play;
    ACTOR* a;

    if (play == NULL || g_pca.game_class != PCA_GAME_PLAY) {
        return 0;
    }
    a = Actor_info_fgName_search(&play->actor_info, (mActor_name_t)sid, ACTOR_PART_ITEM);
    if (a == NULL || a->id != mAc_PROFILE_MYHOUSE || a->ct_proc != NULL || a->mv_proc == NULL) {
        return 0;
    }
    *x = ((STRUCTURE_ACTOR*)a)->arg0_f;
    *z = ((STRUCTURE_ACTOR*)a)->arg1_f;
    return 1;
}

/* House index order of the intro tables: 0 NW, 1 NE, 2 SW, 3 SE. */
static const char* const s_house_dir_name[4] = { "North-west", "North-east", "South-west", "South-east" };

static void player_house_name(int idx, char* out, int size) {
    mHm_hs_c* h;
    Private_c* me = Common_Get(now_private);
    char who[32];

    if (idx < 0 || idx >= PLAYER_NUM) {
        snprintf(out, size, "House");
        return;
    }
    h = Save_GetPointer(homes[idx]);
    if (s_intro_houses && idx < 4) {
        /* choosing a house: "North-west house, free" / "North-east house, Ann's" */
        if (mPr_NullCheckPersonalID(&h->ownerID)) {
            snprintf(out, size, "%s house, free", s_house_dir_name[idx]);
            return;
        }
        who[0] = '\0';
        pca_text_from_game(who, sizeof(who), h->ownerID.player_name, PLAYER_NAME_LEN, PCA_TXT_TRIM);
        if (who[0]) {
            snprintf(out, size, "%s house, %s's", s_house_dir_name[idx], who);
        } else {
            snprintf(out, size, "%s house, taken", s_house_dir_name[idx]);
        }
        return;
    }
    if (mPr_NullCheckPersonalID(&h->ownerID)) {
        snprintf(out, size, "Empty house");
        return;
    }
    if (me && me->player_ID.land_id == h->ownerID.land_id && me->player_ID.player_id == h->ownerID.player_id &&
        memcmp(me->player_ID.player_name, h->ownerID.player_name, PLAYER_NAME_LEN) == 0) {
        snprintf(out, size, "Your house");
        return;
    }
    who[0] = '\0';
    pca_text_from_game(who, sizeof(who), h->ownerID.player_name, PLAYER_NAME_LEN, PCA_TXT_TRIM);
    if (who[0]) {
        snprintf(out, size, "%s's house", who);
    } else {
        snprintf(out, size, "Player house");
    }
}

static void struct_name(u16 sid, const TrkStructInfo* si, char* out, int size) {
    char who[32];

    if (sid >= NPC_HOUSE_START && sid < NPC_HOUSE_END) {
        npc_name_id_cached((u16)NPC_HOUSE_ID_TO_NPC_ID(sid), who, sizeof(who));
        if (who[0]) {
            snprintf(out, size, "%s's house", who);
        } else {
            snprintf(out, size, "Villager house");
        }
    } else if (sid >= HOUSE0 && sid <= HOUSE3) {
        player_house_name(sid - HOUSE0, out, size);
    } else if (sid == COTTAGE_NPC) {
        u16 id = Save_Get(island).animal.id.npc_id;
        who[0] = '\0';
        if (ITEM_NAME_GET_TYPE(id) == NAME_TYPE_NPC) {
            npc_name_id_cached(id, who, sizeof(who));
        }
        if (who[0]) {
            snprintf(out, size, "%s's cottage", who);
        } else {
            snprintf(out, size, "%s", si->name ? si->name : "Cottage");
        }
    } else {
        snprintf(out, size, "%s", si->name ? si->name : "Building");
    }
}

/* Spawned structures leave a DUMMY_* placeholder at their anchor. */
static u16 dummy_to_struct(u16 it, int ax, int az) {
    if (ITEM_IS_DUMMY_NPC_HOUSE(it)) return (u16)(NPC_HOUSE_START + (it - DUMMY_NPC_HOUSE_START));
    if (it >= DUMMY_HOUSE0 && it <= DUMMY_HOUSE3) return (u16)(HOUSE0 + (it - DUMMY_HOUSE0));
    if (it >= DUMMY_SHOP0 && it <= DUMMY_SHOP3) return (u16)(SHOP0 + (it - DUMMY_SHOP0));
    switch (it) {
        case DUMMY_POST_OFFICE: /* same value as DUMMY_NEEDLEWORK_SHOP */
            return (mFI_BkNum2BlockKind(ax >> 4, az >> 4) & mRF_BLOCKKIND_TAILORS) ? NEEDLEWORK_SHOP : POST_OFFICE;
        case DUMMY_STATION: return TRAIN_STATION;
        case DUMMY_POLICE_STATION: return POLICE_STATION;
        case DUMMY_SHRINE: return WISHING_WELL;
        case DUMMY_BROKER_SHOP: return BROKER_TENT;
        case DUMMY_BUGGY: return FORTUNE_TENT;
        case DUMMY_CAR: return DESIGNER_CAR;
        case DUMMY_KAMAKURA: return KAMAKURA;
        case DUMMY_GOZA: return SAKURA_TABLE0;
        case DUMMY_RADIO: return AEROBICS_RADIO;
        case DUMMY_YATAI: return FIREWORKS_STALL0; /* same value as DUMMY_TUKIMI */
        case DUMMY_MIKUJI: return NEWYEAR_TABLE;
        case DUMMY_COUNT: return NEWYEAR_COUNTDOWN0;
        case DUMMY_COUNT02: return NEWYEAR_COUNTDOWN1;
        case DUMMY_TAMA: return SPORTSFAIR_BALLS_RED;
        case DUMMY_TURI: return FISHCHECK_STAND0;
        case DUMMY_KOINOBORI: return KOINOBORI_WINDSOCK;
        case DUMMY_DUMP: return DUMP;
        case DUMMY_WINDMILL: return WINDMILL0;
        case DUMMY_LOTUS: return LOTUS;
        case DUMMY_MIKANBOX: return MIKANBOX;
        case DUMMY_DOUZOU: return DOUZOU;
        case DUMMY_MUSEUM: return MUSEUM;
        case DUMMY_BRIDGE: return BRIDGE_A0;
        case DUMMY_FLAG: return FLAG;
        case DUMMY_COTTAGE_MY: return COTTAGE_MY;
        case DUMMY_COTTAGE_NPC: return COTTAGE_NPC;
        case DUMMY_GHOG: return GHOG;
        case DUMMY_HTABLE: return HTABLE0;
        case DUMMY_TENT: return TENT;
        case DUMMY_BOAT: return BOAT; /* outdoors only: RSV_POLICE_ITEM_0 shares the value */
        default: return 0;
    }
}

/* World position of the loaded structure actor sid anchored at (ax, az)
 * (after its constructor's shift); 0 when it is not loaded. Read-only. */
static int struct_actor_pos(u16 sid, int ax, int az, float* x, float* z) {
    GAME_PLAY* play = (GAME_PLAY*)g_pca.play;
    int guard = 0;

    if (play == NULL || g_pca.game_class != PCA_GAME_PLAY) {
        return 0;
    }
    for (ACTOR* a = play->actor_info.list[ACTOR_PART_ITEM].actor; a && guard < TRK_ACTOR_GUARD;
         a = a->next_actor, guard++) {
        if (a->npc_id != sid || a->ct_proc != NULL || a->mv_proc == NULL) {
            continue;
        }
        if (abs(w2u(a->home.position.x) - ax) > 1 || abs(w2u(a->home.position.z) - az) > 1) {
            continue;
        }
        *x = a->world.position.x;
        *z = a->world.position.z;
        return 1;
    }
    return 0;
}

/* Villager (index into Save animals) who lives in villager house sid, or -1. */
static int house_animal_idx(u16 sid) {
    u16 id = (u16)NPC_HOUSE_ID_TO_NPC_ID(sid);

    for (int i = 0; i < ANIMAL_NUM_MAX; i++) {
        if (Save_Get(animals[i]).id.npc_id == id) {
            return i;
        }
    }
    return -1;
}

/* Open unit beside door point (px, pz) where the player can stand within rad
 * of it (the unit's nearest point kept 8 units off its edges for the body),
 * reachable on foot; 0 when there is none. The north-east doors (Nook's
 * shops, post office, Able Sisters) put the point on the west edge of a
 * raised door unit: the open corner unit west of it is where A works, while
 * nav's adjacent stop would pick the south side, behind the raised corner. */
static int door_stand_unit(float px, float pz, int rad, int* ox, int* oz) {
    int cx = w2u(px), cz = w2u(pz), found = 0;
    float best = (float)rad;

    for (int dz = -1; dz <= 1; dz++) {
        for (int dx = -1; dx <= 1; dx++) {
            int x = cx + dx, z = cz + dz;
            float nx, nz, d;

            if ((dx | dz) == 0 || !pca_world_unit_walkable(x, z) || pca_nav_path_distance(x, z) < 0) {
                continue;
            }
            nx = fminf(fmaxf(px, x * 40.0f + 8.0f), x * 40.0f + 32.0f);
            nz = fminf(fmaxf(pz, z * 40.0f + 8.0f), z * 40.0f + 32.0f);
            d = sqrtf((nx - px) * (nx - px) + (nz - pz) * (nz - pz));
            if (d < best) {
                best = d;
                *ox = x;
                *oz = z;
                found = 1;
            }
        }
    }
    return found;
}

/* Records a structure at anchor (ax, az) and adds its tracker entry. */
static void add_structure(u16 sid, int ax, int az) {
    TrkStructInfo si;
    TrkStruct* s;
    TrkObj* o;
    char name[TRK_NAME];
    int ux, uz, tx, tz, adjacent, apflags;
    float door_x, door_z;

    for (int i = 0; i < s_nstruct; i++) {
        if (s_struct[i].ax == ax && s_struct[i].az == az) {
            return;
        }
    }
    struct_info(sid, &si);
    if (si.cls == TRK_SC_SKIP || s_nstruct >= TRK_STRUCT_MAX) {
        return;
    }
    s = &s_struct[s_nstruct++];
    memset(s, 0, sizeof(*s));
    s->sid = sid;
    s->ax = (s16)ax;
    s->az = (s16)az;

    door_x = ax * 40.0f + 20.0f + si.sx + si.ox;
    door_z = az * 40.0f + 20.0f + si.sz + si.oz;
    apflags = si.need_a ? TRK_APF_NEED_A : 0;
    if (sid >= HOUSE0 && sid <= HOUSE3) {
        float hx, hz;
        /* the actor's own door point when loaded (sanity: near the computed one) */
        if (house_door_point(sid, &hx, &hz) && fabsf(hx - door_x) < 80.0f && fabsf(hz - door_z) < 80.0f) {
            door_x = hx;
            door_z = hz;
        }
        apflags |= ((sid - HOUSE0) & 1) ? TRK_APF_DIAG_W : TRK_APF_DIAG_E;
    } else if (si.win != 0 && !si.recess) {
        float wx, wz;
        if (sid == COTTAGE_MY) {
            apflags |= TRK_APF_DIAG_E; /* also xOffs + zOffs < 40 (ac_cottage.c:340) */
        }
        /* the check runs against the loaded actor's position (sanity: near the computed one) */
        if (struct_actor_pos(sid, ax, az, &wx, &wz) && fabsf(wx + si.ox - door_x) < 60.0f &&
            fabsf(wz + si.oz - door_z) < 60.0f) {
            door_x = wx + si.ox;
            door_z = wz + si.oz;
        }
    }
    ux = w2u(door_x);
    uz = w2u(door_z);
    if (si.recess) {
        /* walk next to the anchor: the only open neighbour is the door recess,
         * so nav stops there facing north; then press north and A (G10) */
        tx = ax;
        tz = az;
        adjacent = 1;
        ap_set_npc_house(&s->ap, ax, az,
                         (sid >= NPC_HOUSE_START && sid < NPC_HOUSE_END) ? house_animal_idx(sid) : -1);
    } else if (si.win != 0) {
        /* stop next to the door unit (it is often inside the raised footprint,
         * which the world reports as standable but no path reaches), then
         * walk into the door point inside the facing window */
        int stx, stz;
        tx = ux;
        tz = uz;
        adjacent = 1;
        if (!(sid >= HOUSE0 && sid <= HOUSE3) && si.yaw == 0x6000 &&
            door_stand_unit(door_x, door_z, si.rad, &stx, &stz)) {
            /* north-east door (its point on the edge of the raised door
             * unit): walk onto the open unit where the door works, the same
             * unit the game puts you on when you come out (W.x - 64, W.z + 64
             * for the post office) */
            tx = stx;
            tz = stz;
            adjacent = 0;
        }
        ap_set_door(&s->ap, door_x, door_z, si.yaw, si.win, si.rad, apflags);
    } else {
        tx = ux;
        tz = uz;
        adjacent = !pca_world_unit_walkable(tx, tz);
    }
    s->ux = (s16)ux;
    s->uz = (s16)uz;
    s->tx = (s16)tx;
    s->tz = (s16)tz;
    s->adjacent = (s8)adjacent;

    struct_name(sid, &si, name, sizeof(name));
    switch (si.cls) {
        case TRK_SC_BUILDING:
            o = add_obj(TRK_KEY(TRK_K_BUILDING, TRK_UNIT_KEY(ax, az)), PCA_CAT_BUILDING, ux, uz, tx, tz, adjacent,
                        name);
            if (o) {
                o->ap = s->ap;
            }
            break;
        case TRK_SC_POI:
            /* one entry per landmark: the countdown board is two structures
             * on neighbouring anchors (DUMMY_COUNT and DUMMY_COUNT02) */
            for (int i = 0; i < s_nstruct - 1; i++) {
                TrkStructInfo oi;

                if (abs(s_struct[i].ax - ax) > 1 || abs(s_struct[i].az - az) > 1) {
                    continue;
                }
                struct_info(s_struct[i].sid, &oi);
                if (oi.cls == TRK_SC_POI && oi.name != NULL && si.name != NULL && strcmp(oi.name, si.name) == 0) {
                    return;
                }
            }
            o = add_obj(TRK_KEY(TRK_K_POI, 0x1000000u | TRK_UNIT_KEY(ax, az)), PCA_CAT_POI, ux, uz, tx, tz,
                        adjacent, name);
            if (o && struct_is_event(sid)) {
                o->oflags |= TRK_OF_EVENT;
            }
            break;
        case TRK_SC_SIGN:
            o = add_obj(TRK_KEY(TRK_K_FG, TRK_UNIT_KEY(ax, az)), PCA_CAT_SIGN, ax, az, ax, az, 1, name);
            if (o) {
                ap_set_probe(&o->ap, ax, az);
            }
            break;
        default:
            break; /* facility: used by the block-kind POIs */
    }
}

/* Index of a recorded structure with sid in [lo, hi], preferring block (bx, bz). */
static int find_struct(u16 lo, u16 hi, int bx, int bz) {
    int any = -1;

    for (int i = 0; i < s_nstruct; i++) {
        const TrkStruct* s = &s_struct[i];
        if (s->sid < lo || s->sid > hi) {
            continue;
        }
        if ((s->ax >> 4) == bx && (s->az >> 4) == bz) {
            return i;
        }
        if (any < 0) {
            any = i;
        }
    }
    return any;
}

/* ------------------------------------------------------------------------- */
/* Doors (indoor exits and stairs: WARP units)                               */
/* ------------------------------------------------------------------------- */

static void warp_fallback_name(const PCAFrame* f, u16 it, char* out, int size) {
    GAME_PLAY* play = (GAME_PLAY*)f->play;
    int n = it - DOOR_START;

    if (it >= EXIT_DOOR) {
        snprintf(out, size, "Exit");
        return;
    }
    if (play && play->door_info.door_data_p && n >= 0 && n < play->door_info.num_doors) {
        const char* sn = pca_scene_name(play->door_info.door_data_p[n].next_scene_id);
        if (sn && sn[0]) {
            snprintf(out, size, "Door to %s", sn);
            return;
        }
    }
    snprintf(out, size, "Door");
}

static void add_warp(const PCAFrame* f, int ux, int uz, u16 it) {
    char name[TRK_NAME];
    int cat;

    if (!pca_world_warp_present(it)) {
        return; /* a starter house's basement door: no stairs were built */
    }
    /* exits are two or more units wide: keep one entry per door (an
     * unreachable twin with the same name is also dropped in finish_scan) */
    for (int i = 0; i < s_nwarp; i++) {
        if (s_warp[i].id == it && abs(s_warp[i].ux - ux) <= 2 && abs(s_warp[i].uz - uz) <= 2) {
            return;
        }
    }
    if (s_nwarp < TRK_WARP_MAX) {
        s_warp[s_nwarp].id = it;
        s_warp[s_nwarp].ux = (s16)ux;
        s_warp[s_nwarp].uz = (s16)uz;
        s_nwarp++;
    }
    name[0] = '\0';
    cat = pca_world_describe_unit(ux, uz, name, sizeof(name));
    if (!((cat == PCA_CAT_DOOR || cat == PCA_CAT_BUILDING) && name[0])) {
        warp_fallback_name(f, it, name, sizeof(name));
    }
    add_obj(TRK_KEY(TRK_K_DOOR, TRK_UNIT_KEY(ux, uz)), PCA_CAT_BUILDING, ux, uz, ux, uz, 0, name);
}

/* ------------------------------------------------------------------------- */
/* FG scan                                                                   */
/* ------------------------------------------------------------------------- */

/* A unit of a multi-unit piece of shop / Redd furniture repeats the name of
 * a neighbour that is already listed. */
static int fg_duplicate(int cat, int ux, int uz, const char* name, int first) {
    for (int i = s_nobj - 1; i >= first && i >= s_nobj - 40; i--) {
        const TrkObj* o = &s_obj[i];
        if (o->cat == cat && abs(o->ux - ux) <= 1 && abs(o->uz - uz) <= 1 && strcmp(o->name, name) == 0) {
            return 1;
        }
    }
    return 0;
}

/* Bulletin board / town map / tune board: read from the south facing north
 * (m_submenu.c: facing within 45 degrees of north and item_in_front). */
static int is_board(u16 it) {
    return it == MESSAGE_BOARD0 || it == MESSAGE_BOARD1 || it == MAP_BOARD0 || it == MAP_BOARD1 ||
           it == MUSIC_BOARD0 || it == MUSIC_BOARD1;
}

/* Walk target and approach for an FG object next to which the player acts. */
static void fg_target(TrkObj* o, u16 it) {
    int sx = o->ux, sz = o->uz + 1;
    int mb = -1;

    ap_set_probe(&o->ap, o->ux, o->uz);
    if (ITEM_IS_DUMMY_MAILBOX(it)) {
        mb = it - DUMMY_MAILBOX0;
    } else if (it >= ACTOR_PROP_MAILBOX0 && it <= ACTOR_PROP_MAILBOX3) {
        mb = it - ACTOR_PROP_MAILBOX0;
    }
    if (mb >= 0) {
        /* aMBX_check_take_mail: the player must stand within 38 degrees of the
         * mailbox's rotation - 45 (south-east for 0/2, south-west for 1/3) */
        sx = o->ux + ((mb & 1) ? -1 : 1);
    } else if (!is_board(it)) {
        return; /* stop on any side, facing it */
    }
    if (pca_world_unit_walkable(sx, sz)) {
        o->gx = (s16)sx;
        o->gz = (s16)sz;
        o->adjacent = 0;
    }
}

/* Goods in Nook's shops and Redd's tent, and lost-and-found items, are bought
 * or claimed with A once item_in_front is on them (gaps G1-G3): the approach
 * ends with that hint. Sold-out spots get none. On Nook's raffle days the
 * floor holds prizes and A starts the raffle talk (ac_shop_design.c:283). */
static void fg_trade_hint(TrkObj* o, int scene, u16 it) {
    if (it >= RSV_SHOP_SOLD_PAPER && it <= RSV_SHOP_SOLD_SIGNBOARD) {
        return;
    }
    switch (scene) {
        case SCENE_SHOP0:
        case SCENE_CONVENI:
        case SCENE_SUPER:
        case SCENE_DEPART:
        case SCENE_DEPART_2:
            /* TRK_APF_NOOK: during the part-time job he refuses ("that's for my customers") */
            o->ap.flags |= TRK_APF_NEED_A | TRK_APF_NOOK |
                           (Common_Get(tanuki_shop_status) == mSP_TANUKI_SHOP_STATUS_FUKUBIKI ? TRK_APF_RAFFLE
                                                                                               : TRK_APF_BUY);
            break;
        case SCENE_BROKER_SHOP:
            o->ap.flags |= TRK_APF_NEED_A | TRK_APF_BUY;
            break;
        case SCENE_POLICE_BOX:
            o->ap.flags |= TRK_APF_NEED_A | TRK_APF_CLAIM;
            break;
        case SCENE_NEEDLEWORK:
            /* the display stands (mannequins at units 4-7 of row 2, umbrella
             * stands of row 4): A with the stand ahead calls Mabel over about
             * that design (player_buy, ac_npc_needlework_schedule.c_inc:58) */
            if (o->ux >= 4 && o->ux <= 7 && (o->uz == 2 || o->uz == 4)) {
                o->ap.flags |= TRK_APF_NEED_A | TRK_APF_ASK;
            }
            break;
        default:
            break;
    }
}

/* Furniture: the unit of its footprint nearest the player, so offsets and
 * the beacon match what Ctrl+F and F say; which way the rest of it reaches
 * from there; which way its front faces (FTR_GET_ROTATION: mRmTp_DIRECT_*,
 * the same order as PCA_DIR_*). The key and the walk target stay on the FG
 * anchor, where nav finds the front side. */
static void ftr_footprint(const PCAFrame* f, TrkObj* o, u16 it, int ax, int az) {
    mRmTp_FtrPlaceInfoOne_t place[mRmTp_FTR_UNIT_MAX];
    int bx = ax, bz = az, bd = 1 << 30, n = 0;

    o->front = (s8)(FTR_GET_ROTATION(it) & 3);
    mRmTp_GetFurnitureData(it, ax, az, place);
    for (int i = 0; i < mRmTp_FTR_UNIT_MAX; i++) {
        int d;

        if (!place[i].exists) {
            continue;
        }
        n++;
        d = (place[i].ut_x - f->ux) * (place[i].ut_x - f->ux) + (place[i].ut_z - f->uz) * (place[i].ut_z - f->uz);
        if (d < bd) {
            bd = d;
            bx = place[i].ut_x;
            bz = place[i].ut_z;
        }
    }
    if (n == 0) {
        return;
    }
    o->ux = (s16)bx;
    o->uz = (s16)bz;
    for (int i = 0; i < mRmTp_FTR_UNIT_MAX; i++) {
        if (!place[i].exists) {
            continue;
        }
        if (place[i].ut_x != bx) {
            o->fext_x = (s8)(place[i].ut_x > bx ? 1 : -1);
        }
        if (place[i].ut_z != bz) {
            o->fext_z = (s8)(place[i].ut_z > bz ? 1 : -1);
        }
    }
}

static void fg_unit(const PCAFrame* f, int ux, int uz, u16 it, int buried, int first) {
    char name[TRK_NAME];
    int type = ITEM_NAME_GET_TYPE(it);
    int blank = it == EMPTY_NO || it == RSV_NO;
    int cat, adjacent;
    TrkObj* o;

    if (it == RSV_WALL_NO || it == RSV_DOOR) {
        return;
    }
    if (f->indoors && museum_exhibit_unit(f->scene, ux, uz)) {
        return; /* listed from the exhibit tables (scan_museum) */
    }
    if (blank && (buried || !f->indoors)) {
        return; /* outdoors blank units are ground; indoors furniture / goods may sit there */
    }
    if (it == FENCE0 || it == FENCE1 || it == WOOD_FENCE) {
        return; /* fence rows would flood the lists */
    }
    if (!blank && !buried && !f->indoors) {
        u16 sid = 0;
        if (type == NAME_TYPE_STRUCT) {
            sid = it;
        } else if (type == NAME_TYPE_PAD15) {
            sid = dummy_to_struct(it, ux, uz);
        }
        if (sid) {
            add_structure(sid, ux, uz);
            return;
        }
    }
    if (!buried && type == NAME_TYPE_WARP) {
        add_warp(f, ux, uz, it);
        return;
    }
    if (!buried && type == NAME_TYPE_ITEM2) {
        return; /* moving-object spawn markers (balls, airplanes) */
    }
    if (s_nobj >= TRK_FG_MAX) {
        return;
    }
    cat = describe_fg(f, ux, uz, it, buried, blank, name, sizeof(name));
    if (cat == PCA_CAT_DOOR) {
        cat = PCA_CAT_BUILDING;
    }
    switch (cat) {
        case PCA_CAT_VILLAGER:
        case PCA_CAT_SPECIAL_NPC:
        case PCA_CAT_BUG:
        case PCA_CAT_FISH:
        case PCA_CAT_MARK:
            return; /* these come from actors / markers only */
        default:
            break;
    }
    if ((cat == PCA_CAT_SIGN || cat == PCA_CAT_FURNITURE) && f->indoors && f->scene == SCENE_MUSEUM_ROOM_FOSSIL) {
        return; /* fossil stands: listed from the talk table (scan_museum), one entry each */
    }
    if (!cat_valid(cat) || s_cat_rank[cat] < 0) {
        return;
    }
    if (f->indoors && (blank || it == RSV_FE1F) && fg_duplicate(cat, ux, uz, name, first)) {
        return;
    }
    adjacent = 1;
    if (cat == PCA_CAT_BUILDING) {
        adjacent = !pca_world_unit_walkable(ux, uz);
    }
    o = add_obj(TRK_KEY(TRK_K_FG, TRK_UNIT_KEY(ux, uz)), cat, ux, uz, ux, uz, adjacent, name);
    if (o && adjacent) {
        fg_target(o, it);
        if (cat == PCA_CAT_ITEM && f->indoors) {
            fg_trade_hint(o, f->scene, it);
        }
    }
    if (o && cat == PCA_CAT_FURNITURE && f->indoors && ITEM_IS_FTR(it)) {
        ftr_footprint(f, o, it, ux, uz);
    }
}

static void scan_block(const PCAFrame* f, int bx, int bz, int ux0, int uz0, int ux1, int uz1) {
    mActor_name_t* items = mFI_BkNumtoUtFGTop(bx, bz);
    u16* dep = NULL;
    int first = s_nobj;

    if (!items) {
        return;
    }
    if (!f->indoors) {
        dep = mFI_GetDepositP(bx, bz);
    }
    for (int z = 0; z < UT_Z_NUM; z++) {
        int uz = bz * UT_Z_NUM + z;
        if (uz < uz0 || uz > uz1) {
            continue;
        }
        for (int x = 0; x < UT_X_NUM; x++) {
            int ux = bx * UT_X_NUM + x;
            u16 it;
            int buried;

            if (ux < ux0 || ux > ux1) {
                continue;
            }
            it = items[z * UT_X_NUM + x];
            if ((it == EMPTY_NO || it == RSV_NO) && !f->indoors) {
                continue;
            }
            buried = dep ? ((dep[z] >> x) & 1) : 0;
            fg_unit(f, ux, uz, it, buried, first);
        }
    }
}

/* Scans the field's blocks in rings around the player so that, if the list
 * fills up, the nearest objects are the ones kept. */
static void scan_fg(const PCAFrame* f) {
    int bxmax = mFI_GetBlockXMax(), bzmax = mFI_GetBlockZMax();
    int ux0 = 0, uz0 = 0, ux1, uz1;
    int wx0, wz0, wx1, wz1;
    int pbx, pbz, rmax;

    if (bxmax <= 0 || bzmax <= 0) {
        return;
    }
    ux1 = bxmax * UT_X_NUM - 1;
    uz1 = bzmax * UT_Z_NUM - 1;
    if (pca_world_field_bounds(&wx0, &wz0, &wx1, &wz1) && wx1 >= wx0 && wz1 >= wz0) {
        if (wx0 > ux0) ux0 = wx0;
        if (wz0 > uz0) uz0 = wz0;
        if (wx1 < ux1) ux1 = wx1;
        if (wz1 < uz1) uz1 = wz1;
    }
    pbx = f->ux >> 4;
    pbz = f->uz >> 4;
    if (pbx < 0) pbx = 0;
    if (pbz < 0) pbz = 0;
    if (pbx >= bxmax) pbx = bxmax - 1;
    if (pbz >= bzmax) pbz = bzmax - 1;
    rmax = bxmax > bzmax ? bxmax : bzmax;
    for (int r = 0; r <= rmax; r++) {
        for (int bz = pbz - r; bz <= pbz + r; bz++) {
            for (int bx = pbx - r; bx <= pbx + r; bx++) {
                int ring = abs(bx - pbx) > abs(bz - pbz) ? abs(bx - pbx) : abs(bz - pbz);
                if (ring != r || bx < 0 || bz < 0 || bx >= bxmax || bz >= bzmax) {
                    continue;
                }
                scan_block(f, bx, bz, ux0, uz0, ux1, uz1);
            }
        }
    }
}

/* Structures whose anchor reads RSV_NO while the actor is alive. */
static void scan_structure_actors(GAME_PLAY* play, const PCAFrame* f) {
    int guard = 0;

    if (f->indoors) {
        return;
    }
    for (ACTOR* a = play->actor_info.list[ACTOR_PART_ITEM].actor; a && guard < TRK_ACTOR_GUARD;
         a = a->next_actor, guard++) {
        if (a->ct_proc != NULL || a->mv_proc == NULL) {
            continue;
        }
        if (ITEM_NAME_GET_TYPE(a->npc_id) != NAME_TYPE_STRUCT) {
            continue;
        }
        add_structure(a->npc_id, w2u(a->home.position.x), w2u(a->home.position.z));
    }
}

/* ------------------------------------------------------------------------- */
/* Points of interest from block kinds                                       */
/* ------------------------------------------------------------------------- */

typedef struct {
    u32 kind;
    const char* name;
    u16 lo, hi, alt;      /* structure ids to look for in the block */
    int use_struct_name;
} TrkPoiKind;

static const TrkPoiKind s_poi_kinds[] = {
    { mRF_BLOCKKIND_STATION, "Train station", TRAIN_STATION, TRAIN_STATION, 0, 0 },
    { mRF_BLOCKKIND_SHOP, "Nook's shop", SHOP0, SHOP3, 0, 1 },
    { mRF_BLOCKKIND_POSTOFFICE, "Post office", POST_OFFICE, POST_OFFICE, 0, 0 },
    { mRF_BLOCKKIND_POLICE, "Police station", POLICE_STATION, POLICE_STATION, 0, 0 },
    { mRF_BLOCKKIND_MUSEUM, "Museum", MUSEUM, MUSEUM, 0, 0 },
    { mRF_BLOCKKIND_TAILORS, "Able Sisters", NEEDLEWORK_SHOP, NEEDLEWORK_SHOP, 0, 0 },
    { mRF_BLOCKKIND_DUMP, "Dump", DUMP, DUMP, 0, 0 },
    { mRF_BLOCKKIND_SHRINE, "Wishing well", WISHING_WELL, WISHING_WELL, 0, 0 },
    { mRF_BLOCKKIND_DOCK, "Dock", BOAT, BOAT, PORT_SIGN, 0 },
};
#define TRK_NUM_POI_KINDS ((int)(sizeof(s_poi_kinds) / sizeof(s_poi_kinds[0])))

static void scan_poi_kinds(const PCAFrame* f) {
    int bxmax, bzmax;

    if (f->indoors) {
        return;
    }
    bxmax = mFI_GetBlockXMax();
    bzmax = mFI_GetBlockZMax();
    for (int k = 0; k < TRK_NUM_POI_KINDS; k++) {
        const TrkPoiKind* pk = &s_poi_kinds[k];
        int done = 0;

        for (int bz = 0; bz < bzmax && !done; bz++) {
            for (int bx = 0; bx < bxmax && !done; bx++) {
                char name[TRK_NAME];
                int si, ux, uz, tx, tz, adjacent;
                TrkObj* o;

                if (!(mFI_BkNum2BlockKind(bx, bz) & pk->kind)) {
                    continue;
                }
                done = 1;
                si = find_struct(pk->lo, pk->hi, bx, bz);
                if (si < 0 && pk->alt) {
                    si = find_struct(pk->alt, pk->alt, bx, bz);
                }
                if (si >= 0) {
                    TrkStructInfo info;
                    ux = s_struct[si].ux;
                    uz = s_struct[si].uz;
                    tx = s_struct[si].tx;
                    tz = s_struct[si].tz;
                    adjacent = s_struct[si].adjacent;
                    struct_info(s_struct[si].sid, &info);
                    if (pk->use_struct_name) {
                        struct_name(s_struct[si].sid, &info, name, sizeof(name));
                    } else {
                        snprintf(name, sizeof(name), "%s", pk->name);
                    }
                } else {
                    ux = tx = bx * UT_X_NUM + UT_X_NUM / 2;
                    uz = tz = bz * UT_Z_NUM + UT_Z_NUM / 2;
                    adjacent = 1;
                    snprintf(name, sizeof(name), "%s", pk->name);
                }
                o = add_obj(TRK_KEY(TRK_K_POI, k), PCA_CAT_POI, ux, uz, tx, tz, adjacent, name);
                if (o && si >= 0) {
                    o->ap = s_struct[si].ap;
                }
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Water landmarks: ponds, the river, the sea, waterfalls                    */
/* ------------------------------------------------------------------------- */

#define TRK_POND_MAX   16
#define TRK_SHORE_MAX  2048
#define TRK_FIELD_UNITS (112 * 160)

enum { TRK_W_RIVER, TRK_W_SEA, TRK_W_FALL, TRK_W_KINDS };

/* Per town field (water never changes): each pond's middle, and the water
 * units of each kind that touch land (where you stand to fish). */
static struct {
    int valid;
    const void* fd;
    u16 field_id;
    int npond;
    s16 pond_x[TRK_POND_MAX], pond_z[TRK_POND_MAX];
    int nshore[TRK_W_KINDS];
    s16 shore[TRK_W_KINDS][TRK_SHORE_MAX][2];
} s_water;

static u8 s_wseen[TRK_FIELD_UNITS];
static s16 s_wstack[TRK_FIELD_UNITS][2];
/* Per shore unit, for each neighbour k (s_dx4 order): bit k = a cast from
 * that neighbour facing the water was checked, bit k + 4 = it lands in
 * water. Kept with the water tables (the ground never changes). */
static u8 s_shore_cast[TRK_W_KINDS][TRK_SHORE_MAX];
/* Facing from neighbour k (south, east, north, west of the shore unit) back to it. */
static const u16 s_shore_face[4] = { 0x8000, 0xC000, 0x0000, 0x4000 };

static int cast_check(float x, float y, float z, s16 yaw);

static int water_attr(int ux, int uz, int x1, int z1) {
    if (ux < 0 || uz < 0 || ux > x1 || uz > z1) {
        return -1;
    }
    return mFI_UtNum2UtCol(ux, uz)->data.unit_attribute;
}

static int attr_river(int a) {
    return a >= mCoBG_ATTRIBUTE_RIVER_N && a <= mCoBG_ATTRIBUTE_RIVER_NE;
}

/* Ponds are still water (mCoBG_ATTRIBUTE_WATER) inside a rim of flowing
 * units, the rule the world module names them by. */
static int pond_rim(int ux, int uz, int x1, int z1) {
    for (int dz = -2; dz <= 2; dz++) {
        for (int dx = -2; dx <= 2; dx++) {
            if (water_attr(ux + dx, uz + dz, x1, z1) == mCoBG_ATTRIBUTE_WATER) {
                return 1;
            }
        }
    }
    return 0;
}

static void water_build(int x1, int z1) {
    static const int dx4[4] = { 0, 1, 0, -1 };
    static const int dz4[4] = { 1, 0, -1, 0 };
    int w = x1 + 1;

    memset(s_wseen, 0, sizeof(s_wseen));
    memset(s_shore_cast, 0, sizeof(s_shore_cast));
    s_water.npond = 0;
    memset(s_water.nshore, 0, sizeof(s_water.nshore));
    for (int z = 0; z <= z1; z++) {
        for (int x = 0; x <= x1; x++) {
            int a = water_attr(x, z, x1, z1);
            int kind = -1;

            if (a == mCoBG_ATTRIBUTE_WATER && !s_wseen[z * w + x] && s_water.npond < TRK_POND_MAX) {
                /* flood one pond's still water; keep the unit nearest its middle */
                int sp = 0, cnt = 0, bx = x, bz = z;
                long sx = 0, sz = 0;
                float best = 1e9f;

                s_wseen[z * w + x] = 1;
                s_wstack[sp][0] = (s16)x;
                s_wstack[sp][1] = (s16)z;
                sp++;
                while (sp > 0) {
                    int cx, cz;
                    sp--;
                    cx = s_wstack[sp][0];
                    cz = s_wstack[sp][1];
                    sx += cx;
                    sz += cz;
                    cnt++;
                    for (int k = 0; k < 4; k++) {
                        int nx = cx + dx4[k], nz = cz + dz4[k];
                        if (water_attr(nx, nz, x1, z1) == mCoBG_ATTRIBUTE_WATER && !s_wseen[nz * w + nx] &&
                            sp < TRK_FIELD_UNITS) {
                            s_wseen[nz * w + nx] = 1;
                            s_wstack[sp][0] = (s16)nx;
                            s_wstack[sp][1] = (s16)nz;
                            sp++;
                        }
                    }
                }
                /* the still-water unit nearest the region's middle (within 3) */
                for (int dz = -3; dz <= 3; dz++) {
                    for (int dx = -3; dx <= 3; dx++) {
                        int px = (int)(sx / cnt) + dx, pz = (int)(sz / cnt) + dz;
                        float d = (float)(dx * dx + dz * dz);
                        if (d < best && water_attr(px, pz, x1, z1) == mCoBG_ATTRIBUTE_WATER) {
                            best = d;
                            bx = px;
                            bz = pz;
                        }
                    }
                }
                s_water.pond_x[s_water.npond] = (s16)bx;
                s_water.pond_z[s_water.npond] = (s16)bz;
                s_water.npond++;
            }
            if (a == mCoBG_ATTRIBUTE_SEA) {
                kind = TRK_W_SEA;
            } else if (a == mCoBG_ATTRIBUTE_WATERFALL) {
                kind = TRK_W_FALL;
            } else if (attr_river(a) && !pond_rim(x, z, x1, z1)) {
                kind = TRK_W_RIVER;
            }
            if (kind < 0 || s_water.nshore[kind] >= TRK_SHORE_MAX) {
                continue;
            }
            for (int k = 0; k < 4; k++) {
                int na = water_attr(x + dx4[k], z + dz4[k], x1, z1);
                if (na >= 0 && !mCoBG_CheckWaterAttribute((u32)na) && na != mCoBG_ATTRIBUTE_WATERFALL) {
                    /* touches land */
                    s_water.shore[kind][s_water.nshore[kind]][0] = (s16)x;
                    s_water.shore[kind][s_water.nshore[kind]][1] = (s16)z;
                    s_water.nshore[kind]++;
                    break;
                }
            }
        }
    }
    pca_log("TRACK water: %d ponds, shore units river=%d sea=%d waterfall=%d", s_water.npond,
            s_water.nshore[TRK_W_RIVER], s_water.nshore[TRK_W_SEA], s_water.nshore[TRK_W_FALL]);
}

/* Does a cast from neighbour k of shore unit i, facing the water, land in
 * water? From the bank of a two-unit stream it does not: the bobber goes 100
 * units out, onto the far bank (pt4 l1, the stream beside the museum).
 * Waterfalls are not fished from; a check that can't run now counts as a yes
 * and is not kept. */
static int shore_cast_ok(int kind, int i, int k) {
    static const int dx4[4] = { 0, 1, 0, -1 };
    static const int dz4[4] = { 1, 0, -1, 0 };
    u8* v = &s_shore_cast[kind][i];

    if (kind == TRK_W_FALL) {
        return 1;
    }
    if (!(*v & (1u << k))) {
        xyz_t c;
        float gy;
        int code;

        c.x = (s_water.shore[kind][i][0] + dx4[k]) * 40.0f + 20.0f;
        c.y = 0.0f;
        c.z = (s_water.shore[kind][i][1] + dz4[k]) * 40.0f + 20.0f;
        gy = mCoBG_GetBgY_OnlyCenter_FromWpos2(c, 0.0f);
        code = cast_check(c.x, gy, c.z, (s16)s_shore_face[k]);
        if (code == PCA_CAST_NONE) {
            return 1;
        }
        *v |= (u8)(1u << k);
        if (code != PCA_CAST_DRY) {
            *v |= (u8)(1u << (k + 4));
        }
    }
    return (*v >> (k + 4)) & 1;
}

/* Shore unit of `kind` nearest the player that has a neighbour one can walk
 * to (the island's shore from town is not) and fish from, facing the water;
 * that neighbour and facing go to (sx, sz, syaw). 0 when none. */
static int water_nearest(const PCAFrame* f, int kind, int* ox, int* oz, int* sx, int* sz, u16* syaw) {
    static const int dx4[4] = { 0, 1, 0, -1 };
    static const int dz4[4] = { 1, 0, -1, 0 };
    int best = 0x7FFFFFFF, found = 0;

    for (int i = 0; i < s_water.nshore[kind]; i++) {
        int x = s_water.shore[kind][i][0], z = s_water.shore[kind][i][1];
        int d = (x - f->ux) * (x - f->ux) + (z - f->uz) * (z - f->uz);

        if (d >= best) {
            continue;
        }
        for (int k = 0; k < 4; k++) {
            int nx = x + dx4[k], nz = z + dz4[k];
            if (pca_world_unit_walkable(nx, nz) && pca_nav_path_distance(nx, nz) >= 0 && shore_cast_ok(kind, i, k)) {
                best = d;
                *ox = x;
                *oz = z;
                *sx = nx;
                *sz = nz;
                *syaw = s_shore_face[k];
                found = 1;
                break;
            }
        }
    }
    return found;
}

/* Each pond, and the nearest river bank, ocean shore and waterfall one can
 * walk to: landmarks to fish from (the world names their water the same). */
static void scan_water(const PCAFrame* f) {
    static const char* const kind_name[TRK_W_KINDS] = { "River", "Ocean", "Waterfall" };
    int x0, z0, x1, z1;

    if (f->indoors || f->scene != SCENE_FG || !pca_world_field_bounds(&x0, &z0, &x1, &z1) ||
        (x1 + 1) * (z1 + 1) > TRK_FIELD_UNITS) {
        return;
    }
    if (!s_water.valid || s_water.fd != (const void*)g_fdinfo || s_water.field_id != mFI_GetFieldId()) {
        s_water.valid = 1;
        s_water.fd = (const void*)g_fdinfo;
        s_water.field_id = mFI_GetFieldId();
        water_build(x1, z1);
    }
    for (int i = 0; i < s_water.npond; i++) {
        add_obj(TRK_KEY(TRK_K_POI, 0x400u + (u32)i), PCA_CAT_POI, s_water.pond_x[i], s_water.pond_z[i],
                s_water.pond_x[i], s_water.pond_z[i], 1, "Pond");
    }
    for (int k = 0; k < TRK_W_KINDS; k++) {
        int x, z, sx, sz;
        u16 yaw;
        TrkObj* o;

        if (water_nearest(f, k, &x, &z, &sx, &sz, &yaw)) {
            o = add_obj(TRK_KEY(TRK_K_POI, 0x500u + (u32)k), PCA_CAT_POI, x, z, x, z, 1, kind_name[k]);
            if (o != NULL && k != TRK_W_FALL) {
                /* End walks onto the bank the cast check passed and faces the water */
                o->gx = (s16)sx;
                o->gz = (s16)sz;
                o->adjacent = 0;
                o->face = 1;
                o->face_yaw = yaw;
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Actors                                                                    */
/* ------------------------------------------------------------------------- */

/* An NPC actor the tracker lists: alive, shown and on the field (a villager
 * inside their house keeps a hidden actor outside, actors.md 5.9). */
static int npc_listable(ACTOR* a) {
    NPC_ACTOR* n = (NPC_ACTOR*)a;

    if (a->ct_proc != NULL || a->mv_proc == NULL) {
        return 0;
    }
    if ((a->state_bitfield & ACTOR_STATE_INVISIBLE) || n->condition_info.hide_flg) {
        return 0;
    }
    if (a->world.position.x < 0.0f || a->world.position.z < 0.0f) {
        return 0; /* parked off the field (same test as the world module) */
    }
    return 1;
}

static int npc_is_villager(ACTOR* a) {
    return ITEM_NAME_GET_TYPE(a->npc_id) == NAME_TYPE_NPC || ((NPC_ACTOR*)a)->npc_info.animal != NULL;
}

/* Stable key of an NPC actor (villagers by their resident id, so the live
 * actor and the resident entry share it). */
static u32 npc_key(ACTOR* a) {
    NPC_ACTOR* n = (NPC_ACTOR*)a;

    if (npc_is_villager(a)) {
        return TRK_KEY(TRK_K_VILLAGER, n->npc_info.animal != NULL ? n->npc_info.animal->id.npc_id : a->npc_id);
    }
    return TRK_KEY(TRK_K_SPECIAL, (((u32)(u16)a->id & 0xFFFu) << 16) | a->npc_id);
}

/* The listable NPC actor with tracker key `key` right now, or NULL. */
static ACTOR* npc_actor_for_key(const PCAFrame* f, u32 key) {
    GAME_PLAY* play = (GAME_PLAY*)f->play;
    u32 kind = key >> 28;
    int guard = 0;

    if (play == NULL || f->player == NULL || (kind != TRK_K_VILLAGER && kind != TRK_K_SPECIAL)) {
        return NULL;
    }
    for (ACTOR* a = play->actor_info.list[ACTOR_PART_NPC].actor; a && guard < TRK_ACTOR_GUARD;
         a = a->next_actor, guard++) {
        if (npc_listable(a) && npc_key(a) == key) {
            return a;
        }
    }
    return NULL;
}

/* Katrina at her New Year's Day table answers only a player within 33.75
 * degrees of her facing (aEMK_actor_move), and she always turns back to face
 * south-east, toward (x+10, z+10) (aEMK_talk_end_chk); from anywhere else
 * she asks you to come round the table (msg 0x1916). The unit in front of
 * her, inside talk_distance (78) with a margin for where nav stops, that is
 * nearest on foot; the facing from there to her. 0 when none. */
static int miko_spot(ACTOR* a, int* gx, int* gz, u16* yaw) {
    float kx = a->world.position.x, kz = a->world.position.z;
    float range = (a->talk_distance > 1.0f ? a->talk_distance : 78.0f) - 8.0f;
    int kux = w2u(kx), kuz = w2u(kz), best = 0x7FFFFFFF;

    for (int dz = -2; dz <= 2; dz++) {
        for (int dx = -2; dx <= 2; dx++) {
            int x = kux + dx, z = kuz + dz, walk, off, score;
            float cx = x * 40.0f + 20.0f, cz = z * 40.0f + 20.0f;
            float d = sqrtf((cx - kx) * (cx - kx) + (cz - kz) * (cz - kz));

            if (d < 20.0f || d > range) {
                continue;
            }
            /* off her south-east facing, seen from her (0x1800 = 33.75 degrees) */
            off = abs((s16)((s16)(int)(atan2f(cx - kx, cz - kz) * (32768.0f / TRK_PI)) - 0x2000));
            if (off > 0x1000 || !pca_world_unit_walkable(x, z) || (walk = pca_nav_path_distance(x, z)) < 0) {
                continue;
            }
            score = walk * 16 + (off >> 8);
            if (score < best) {
                best = score;
                *gx = x;
                *gz = z;
                *yaw = (u16)(s16)(int)(atan2f(kx - cx, kz - cz) * (32768.0f / TRK_PI));
            }
        }
    }
    return best != 0x7FFFFFFF;
}

static void scan_npcs(GAME_PLAY* play) {
    int guard = 0;

    for (ACTOR* a = play->actor_info.list[ACTOR_PART_NPC].actor; a && guard < TRK_ACTOR_GUARD;
         a = a->next_actor, guard++) {
        char name[TRK_NAME];
        int ux, uz;
        u32 key;
        TrkObj* o;

        if (!npc_listable(a)) {
            continue;
        }
        key = npc_key(a);
        if (find_obj_key(key)) {
            continue;
        }
        npc_name_actor_cached(a, name, sizeof(name));
        if (!name[0]) {
            continue;
        }
        ux = w2u(a->world.position.x);
        uz = w2u(a->world.position.z);
        o = add_obj(key, npc_is_villager(a) ? PCA_CAT_VILLAGER : PCA_CAT_SPECIAL_NPC, ux, uz, ux, uz, 1, name);
        if (o) {
            int gx, gz;
            u16 yaw;

            o->oflags |= TRK_OF_LIVE;
            if (a->npc_id == SP_NPC_EV_MIKO && miko_spot(a, &gx, &gz, &yaw)) {
                /* End stops in front of her table, facing her (she never moves) */
                o->gx = (s16)gx;
                o->gz = (s16)gz;
                o->adjacent = 0;
                o->face = 1;
                o->face_yaw = yaw;
            }
        }
    }
}

/* Tree bugs: the net reaches them only from the side they face (within 90
 * degrees, aINS_get_catch_range_sub, ac_insect_move.c_inc:289-334), and a
 * fresh Space press within 40 units of the trunk shakes the tree instead
 * (m_player_common.c_inc:6208-6230). Waiting, they face world.angle.y,
 * which they never set: south. */
static int bug_on_tree(int type) {
    switch (type) {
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

static const char* yaw_compass(u16 yaw);

/* Where a bug is, as it looks: ", on a tree, catch it from the south",
 * ", hanging from a tree", ", on the water", ", on a flower", ", on a rock",
 * ", flying", ", flying away", ", underground" or "" (on the ground). */
static void bug_place(const aINS_INSECT_ACTOR* ins, int ux, int uz, char* out, int size) {
    char what[64];
    int cat;

    out[0] = '\0';
    if (ins->insect_flags.bit_1) {
        snprintf(out, size, ", flying away"); /* set as each kind starts to flee (ac_ins_*.c) */
        return;
    }
    if (bug_on_tree(ins->type)) {
        snprintf(out, size, ", on a tree, catch it from the %s",
                 yaw_compass((u16)ins->tools_actor.actor_class.world.angle.y));
        return;
    }
    switch (ins->type) {
        case aINS_INSECT_TYPE_BAGWORM:
        case aINS_INSECT_TYPE_SPIDER:
            snprintf(out, size, ", hanging from a tree");
            return;
        case aINS_INSECT_TYPE_POND_SKATER:
            snprintf(out, size, ", on the water");
            return;
        case aINS_INSECT_TYPE_MOLE_CRICKET:
            /* ac_ins_kera.c: dug in (the same actions as mech's ins_hidden) */
            if (ins->action == 2 || (ins->action >= 4 && ins->action <= 6)) {
                snprintf(out, size, ", underground");
            }
            return;
        default:
            break;
    }
    what[0] = '\0';
    cat = pca_world_describe_unit(ux, uz, what, sizeof(what));
    if (cat == PCA_CAT_FLOWER) {
        snprintf(out, size, ", on a flower");
    } else if (cat == PCA_CAT_ROCK) {
        snprintf(out, size, ", on a rock");
    } else if (cat == PCA_CAT_TREE) {
        snprintf(out, size, ", on a tree");
    } else {
        switch (ins->type) {
            case aINS_INSECT_TYPE_COMMON_BUTTERFLY:
            case aINS_INSECT_TYPE_YELLOW_BUTTERFLY:
            case aINS_INSECT_TYPE_TIGER_BUTTERFLY:
            case aINS_INSECT_TYPE_PURPLE_BUTTERFLY:
            case aINS_INSECT_TYPE_COMMON_DRAGONFLY:
            case aINS_INSECT_TYPE_RED_DRAGONFLY:
            case aINS_INSECT_TYPE_DARNER_DRAGONFLY:
            case aINS_INSECT_TYPE_BANDED_DRAGONFLY:
            case aINS_INSECT_TYPE_FIREFLY:
            case aINS_INSECT_TYPE_MOSQUITO:
                snprintf(out, size, ", flying");
                break;
            default:
                break;
        }
    }
}

/* A tree bug's walk goal: two units out on the side it faces (outside the
 * 40-unit shake reach, inside the side the net needs), facing it. 0 when no
 * such unit can be stood on and reached. */
static int bug_tree_spot(const aINS_INSECT_ACTOR* ins, int ux, int uz, int* gx, int* gz) {
    float r = (float)(u16)ins->tools_actor.actor_class.world.angle.y * (2.0f * TRK_PI / 65536.0f);
    int fx = (int)lroundf(sinf(r)), fz = (int)lroundf(cosf(r));
    /* straight out first, then one unit to either side of that line */
    static const int side[3] = { 0, 1, -1 };

    for (int k = 0; k < 3; k++) {
        int x = ux + 2 * fx + side[k] * (fz != 0 ? 1 : 0);
        int z = uz + 2 * fz + side[k] * (fx != 0 ? 1 : 0);

        if (pca_world_unit_walkable(x, z) && pca_nav_path_distance(x, z) >= 0) {
            *gx = x;
            *gz = z;
            return 1;
        }
    }
    return 0;
}

static void scan_insects(GAME_PLAY* play, const PCAFrame* f) {
    ACTOR* c = Actor_info_name_search(&play->actor_info, mAc_PROFILE_INSECT, ACTOR_PART_CONTROL);
    aINS_CTRL_ACTOR* ctrl;
    u32 netted;

    if (!c || c->ct_proc != NULL || c->mv_proc == NULL) {
        return;
    }
    /* the bug in the net stays an actor until the catch text closes
     * (ac_insect_move.c_inc:261-279 spares it the same way) */
    netted = f->player != NULL ? mPlib_Get_item_net_catch_label() : 0;
    ctrl = (aINS_CTRL_ACTOR*)c;
    for (int i = 0; i < aINS_ACTOR_NUM; i++) {
        aINS_INSECT_ACTOR* ins = &ctrl->insect_actor[i];
        ACTOR* ia = &ins->tools_actor.actor_class;
        char name[TRK_NAME], place[48];
        u16 item = ins->item;
        int ux, uz, gx, gz;
        TrkObj* o;

        if (ins->exist_flag != TRUE || (netted != 0 && netted == (u32)(uintptr_t)ia)) {
            continue;
        }
        if (!g_pc_settings.access_spoilers &&
            ((ins->type == aINS_INSECT_TYPE_PILL_BUG && ins->action == TRK_DANGO_HIDE) ||
             ((ins->type == aINS_INSECT_TYPE_BAGWORM || ins->type == aINS_INSECT_TYPE_SPIDER) &&
              ins->action == TRK_MINO_HIDE))) {
            continue; /* under a rock / inside a tree: nobody can see it yet */
        }
        if (item == EMPTY_NO && ins->type >= 0 && ins->type < aINS_INSECT_TYPE_NUM) {
            item = (u16)(ITM_INSECT_START + ins->type);
        }
        name[0] = '\0';
        if (item != EMPTY_NO) {
            pca_text_item_name(name, sizeof(name), item);
        }
        if (!name[0]) {
            snprintf(name, sizeof(name), "Bug");
        }
        ux = w2u(ia->world.position.x);
        uz = w2u(ia->world.position.z);
        bug_place(ins, ux, uz, place, sizeof(place));
        {
            size_t n = strlen(name);
            snprintf(name + n, sizeof(name) - n, "%s", place);
        }
        o = add_obj(TRK_KEY(TRK_K_BUG, ((u32)i << 8) | ((u32)ins->type & 0xFFu)), PCA_CAT_BUG, ux, uz, ux, uz, 1,
                    name);
        if (o != NULL && bug_on_tree(ins->type) && !ins->insect_flags.bit_1 && bug_tree_spot(ins, ux, uz, &gx, &gz)) {
            /* End stops two units out on the catchable side, facing the
             * trunk, not pressed into its nearest side */
            o->gx = (s16)gx;
            o->gz = (s16)gz;
            o->adjacent = 0;
            o->face = 1;
            o->face_yaw = (u16)(s16)(int)(atan2f((ux * 40.0f + 20.0f) - (gx * 40.0f + 20.0f),
                                                (uz * 40.0f + 20.0f) - (gz * 40.0f + 20.0f)) *
                                         (32768.0f / TRK_PI));
        }
    }
}

static const char* fish_size_word(int size) {
    switch (size) {
        case aGYO_SIZE_XXS: return "Tiny";
        case aGYO_SIZE_XS: return "Very small";
        case aGYO_SIZE_S: return "Small";
        case aGYO_SIZE_M: return "Medium";
        case aGYO_SIZE_L: return "Large";
        case aGYO_SIZE_XL: return "Very large";
        case aGYO_SIZE_XXL: return "Huge";
        case aGYO_SIZE_WHALE: return "Enormous";
        default: return "";
    }
}

static void scan_fish(GAME_PLAY* play) {
    ACTOR* c = Actor_info_name_search(&play->actor_info, mAc_PROFILE_GYOEI, ACTOR_PART_CONTROL);
    GYOEI_ACTOR* g;

    if (!c || c->ct_proc != NULL || c->mv_proc == NULL) {
        return;
    }
    g = (GYOEI_ACTOR*)c;
    for (int i = 0; i < aGYO_MAX_GYOEI; i++) {
        aGYO_CTRL_ACTOR* fc = &g->ctrl[i];
        ACTOR* fa = &fc->tools_class.actor_class;
        const char* sw;
        char name[TRK_NAME];
        int ux, uz;

        if (fc->exist != TRUE) {
            continue;
        }
        sw = fish_size_word(fc->size_type);
        if (sw[0]) {
            snprintf(name, sizeof(name), "%s fish shadow", sw);
        } else {
            snprintf(name, sizeof(name), "Fish shadow");
        }
        ux = w2u(fa->world.position.x);
        uz = w2u(fa->world.position.z);
        add_obj(TRK_KEY(TRK_K_FISH, ((u32)i << 8) | ((u32)fc->size_type & 0xFFu)), PCA_CAT_FISH, ux, uz, ux, uz, 1,
                name);
    }
}

/* Ants, house cockroaches, bee swarms and snowmen are BG actors. */
static void scan_bg_actors(GAME_PLAY* play) {
    int guard = 0, n_ant = 0, n_goki = 0, n_bee = 0, n_ball = 0;

    for (ACTOR* a = play->actor_info.list[ACTOR_PART_BG].actor; a && guard < TRK_ACTOR_GUARD;
         a = a->next_actor, guard++) {
        char name[TRK_NAME];
        int ux, uz;

        if (a->ct_proc != NULL || a->mv_proc == NULL) {
            continue;
        }
        ux = w2u(a->world.position.x);
        uz = w2u(a->world.position.z);
        name[0] = '\0';
        if (a->id == mAc_PROFILE_ANT) {
            pca_text_item_name(name, sizeof(name), (u16)(ITM_INSECT_START + aINS_INSECT_TYPE_ANT));
            add_obj(TRK_KEY(TRK_K_BUG, 0x10000u | (u32)n_ant++), PCA_CAT_BUG, ux, uz, ux, uz, 1, name[0] ? name : "Ant");
        } else if (a->id == mAc_PROFILE_HOUSE_GOKI) {
            pca_text_item_name(name, sizeof(name), (u16)(ITM_INSECT_START + aINS_INSECT_TYPE_COCKROACH));
            add_obj(TRK_KEY(TRK_K_BUG, 0x20000u | (u32)n_goki++), PCA_CAT_BUG, ux, uz, ux, uz, 1,
                    name[0] ? name : "Cockroach");
        } else if (a->id == mAc_PROFILE_BEE) {
            add_obj(TRK_KEY(TRK_K_DANGER, (u32)n_bee++), PCA_CAT_DANGER, ux, uz, ux, uz, 1, "Bee swarm");
        } else if (a->id == mAc_PROFILE_PSNOWMAN) {
            add_obj(TRK_KEY(TRK_K_PROP, TRK_UNIT_KEY(ux, uz)), PCA_CAT_SIGN, ux, uz, ux, uz, 1, "Snowman");
        } else if (a->id == mAc_PROFILE_SNOWMAN) {
            add_obj(TRK_KEY(TRK_K_PROP, 0x1000000u | (u32)n_ball++), PCA_CAT_SIGN, ux, uz, ux, uz, 1, "Snowball");
        }
    }
}

static void scan_balloon(GAME_PLAY* play) {
    ACTOR* a = Actor_info_name_search(&play->actor_info, mAc_PROFILE_FUUSEN, ACTOR_PART_CONTROL);
    int ux, uz;

    if (!a || a->ct_proc != NULL || a->mv_proc == NULL) {
        return;
    }
    ux = w2u(a->world.position.x);
    uz = w2u(a->world.position.z);
    add_obj(TRK_KEY(TRK_K_POI, 0x200), PCA_CAT_POI, ux, uz, ux, uz, 1, "Balloon present");
}

/* Where an out-of-sight resident is, from the NPC schedule (what V says).
 * Animal_c.is_home lags: a FIELD villager stays "home" until the player comes
 * near and they walk out, and the house is empty inside. */
enum {
    TRK_RES_HOUSE = 0,  /* no schedule: point at the house, the door hint tells */
    TRK_RES_HOME,       /* IN_HOUSE and home */
    TRK_RES_GOING_HOME, /* IN_HOUSE, not in yet */
    TRK_RES_ASLEEP,     /* SLEEP */
    TRK_RES_NEAR_HOME,  /* FIELD: outside in the home acre */
    TRK_RES_OUT,        /* elsewhere, last placed in a known acre */
    TRK_RES_LOST,       /* elsewhere, no idea where */
};

/* Last position the game keeps for villager idx (npclist[idx].position: set
 * on save and by the set-NPC manager for walks off screen), as a town unit. */
static int resident_last_unit(int idx, int* ux, int* uz) {
    const mNpc_NpcList_c* l = Common_GetPointer(npclist[idx]);
    int x, z;

    if (l->name != Save_Get(animals[idx]).id.npc_id || !(l->position.x > 0.0f && l->position.z > 0.0f)) {
        return 0;
    }
    x = w2u(l->position.x);
    z = w2u(l->position.z);
    if ((x >> 4) < 1 || (x >> 4) > FG_BLOCK_X_NUM || (z >> 4) < 1 || (z >> 4) > FG_BLOCK_Z_NUM) {
        return 0;
    }
    *ux = x;
    *uz = z;
    return 1;
}

/* Residents who are not on screen. At home / asleep / heading home point at
 * the front door (the arrival hint says whether it opens); out points at
 * their probable spot and the walk switches to them once they appear. */
static void scan_residents(const PCAFrame* f) {
    if (f->indoors || f->scene != SCENE_FG) {
        return;
    }
    for (int i = 0; i < ANIMAL_NUM_MAX; i++) {
        Animal_c* a = Save_GetPointer(animals[i]);
        Anmhome_c* h = &a->home_info;
        u16 id = a->id.npc_id;
        mNPS_schedule_c* sched;
        char who[32], name[TRK_NAME], acre[16];
        int hx, hz, px, pz, kind, known;
        TrkObj* o;

        if (ITEM_NAME_GET_TYPE(id) != NAME_TYPE_NPC) {
            continue;
        }
        if (h->block_x < 1 || h->block_x > FG_BLOCK_X_NUM || h->block_z < 1 || h->block_z > FG_BLOCK_Z_NUM) {
            continue;
        }
        if (find_obj_key(TRK_KEY(TRK_K_VILLAGER, id))) {
            continue; /* visible right now */
        }
        npc_name_id_cached(id, who, sizeof(who));
        if (!who[0]) {
            continue;
        }
        /* home_info.ut_z is the front row of the 3x3 house: the door recess,
         * one south of the anchor */
        hx = h->block_x * UT_X_NUM + h->ut_x;
        hz = h->block_z * UT_Z_NUM + h->ut_z;
        px = hx;
        pz = hz;
        known = resident_last_unit(i, &px, &pz);
        sched = mNPS_get_schedule_area(&a->id);
        if (sched == NULL) {
            kind = TRK_RES_HOUSE;
        } else {
            switch (sched->current_type) {
                case mNPS_SCHED_SLEEP:
                    kind = TRK_RES_ASLEEP;
                    break;
                case mNPS_SCHED_IN_HOUSE:
                    kind = a->is_home ? TRK_RES_HOME : TRK_RES_GOING_HOME;
                    break;
                case mNPS_SCHED_FIELD:
                    kind = TRK_RES_NEAR_HOME;
                    if (!known || (px >> 4) != h->block_x || (pz >> 4) != h->block_z) {
                        px = hx; /* the schedule keeps them in the home acre */
                        pz = hz;
                    }
                    if (px == hx && pz == hz && pca_world_unit_walkable(hx, hz + 1)) {
                        pz = hz + 1; /* in front of the door, not in its recess (they walk out there) */
                    }
                    break;
                default:
                    kind = (known && (px != hx || pz != hz)) ? TRK_RES_OUT : TRK_RES_LOST;
                    break;
            }
        }
        acre[0] = '\0';
        if (kind == TRK_RES_NEAR_HOME) {
            pca_world_acre_label(h->block_x, h->block_z, acre, sizeof(acre));
        } else {
            pca_world_acre_label(px >> 4, pz >> 4, acre, sizeof(acre));
        }
        switch (kind) {
            case TRK_RES_HOME: snprintf(name, sizeof(name), "%s, at home", who); break;
            case TRK_RES_GOING_HOME: snprintf(name, sizeof(name), "%s, heading home", who); break;
            case TRK_RES_ASLEEP: snprintf(name, sizeof(name), "%s, asleep at home", who); break;
            case TRK_RES_NEAR_HOME: snprintf(name, sizeof(name), "%s, out near home, acre %s", who, acre); break;
            case TRK_RES_OUT: snprintf(name, sizeof(name), "%s, out, probably in acre %s", who, acre); break;
            case TRK_RES_LOST: snprintf(name, sizeof(name), "%s, out somewhere in town", who); break;
            default: snprintf(name, sizeof(name), "%s's house", who); break;
        }
        if (kind == TRK_RES_NEAR_HOME || kind == TRK_RES_OUT) {
            /* no door approach: an out villager's house is locked or empty */
            o = add_obj(TRK_KEY(TRK_K_VILLAGER, id), PCA_CAT_VILLAGER, px, pz, px, pz,
                        !pca_world_unit_walkable(px, pz), name);
            if (o) {
                o->oflags |= TRK_OF_OUT | (kind == TRK_RES_NEAR_HOME ? TRK_OF_NEAR_HOME : 0);
                o->anm = (u8)(i + 1);
            }
            continue;
        }
        o = add_obj(TRK_KEY(TRK_K_VILLAGER, id), PCA_CAT_VILLAGER, hx, hz, hx, hz - 1, 1, name);
        if (o) {
            ap_set_npc_house(&o->ap, hx, hz - 1, i);
            o->anm = (u8)(i + 1);
            if (kind == TRK_RES_LOST) {
                o->oflags |= TRK_OF_OUT | TRK_OF_LOST;
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Museum exhibits (gaps G4): drawn from static tables, not the FG layer     */
/* ------------------------------------------------------------------------- */

/* aMP_art_data_table units (src/actor/ac_museum_picture.c:69-83). */
static const u8 s_art_units[mMmd_ART_NUM][2] = {
    { 7, 1 },  { 1, 9 },  { 11, 5 }, { 9, 1 },  { 5, 9 },  { 3, 1 },  { 3, 9 },  { 1, 5 },
    { 3, 5 },  { 11, 9 }, { 11, 1 }, { 13, 5 }, { 13, 9 }, { 9, 5 },  { 5, 1 },
};
/* Fossil stands, same index as mMmd_FossilInfo: the unit A reads each at and
 * the side it is read from (aMF_fossil_data_table, ac_museum_fossil.c:43-55,
 * mRmTp_DIRECT_*): within 42.5 of that unit's centre, facing north for a
 * south stand, east for a west one, west for an east one
 * (mRmTp_CheckTalkAble, m_room_type.c:2167). The world module keeps the
 * same table. */
static const u8 s_fossil_talk[mMmd_FOSSIL_NUM][3] = {
    { 6, 3, mRmTp_DIRECT_SOUTH },  { 2, 3, mRmTp_DIRECT_SOUTH },   { 4, 3, mRmTp_DIRECT_SOUTH },
    { 9, 3, mRmTp_DIRECT_SOUTH },  { 13, 3, mRmTp_DIRECT_SOUTH },  { 11, 3, mRmTp_DIRECT_SOUTH },
    { 6, 11, mRmTp_DIRECT_SOUTH }, { 2, 11, mRmTp_DIRECT_SOUTH },  { 4, 11, mRmTp_DIRECT_SOUTH },
    { 10, 6, mRmTp_DIRECT_SOUTH }, { 13, 6, mRmTp_DIRECT_SOUTH },  { 11, 6, mRmTp_DIRECT_SOUTH },
    { 6, 6, mRmTp_DIRECT_WEST },   { 6, 5, mRmTp_DIRECT_WEST },    { 6, 7, mRmTp_DIRECT_WEST },
    { 9, 11, mRmTp_DIRECT_SOUTH }, { 11, 11, mRmTp_DIRECT_SOUTH }, { 13, 11, mRmTp_DIRECT_SOUTH },
    { 3, 8, mRmTp_DIRECT_EAST },   { 3, 6, mRmTp_DIRECT_EAST },    { 6, 8, mRmTp_DIRECT_SOUTH },
    { 7, 8, mRmTp_DIRECT_SOUTH },  { 8, 8, mRmTp_DIRECT_SOUTH },   { 9, 8, mRmTp_DIRECT_SOUTH },
    { 10, 8, mRmTp_DIRECT_SOUTH },
};
/* kanban_pos of the aquarium (ac_museum_fish.c:654) and insect room (ac_museum_insect.c:734). */
static const s16 s_fish_signs[5][2] = { { 260, 300 }, { 460, 300 }, { 260, 540 }, { 460, 540 }, { 500, 60 } };
static const s16 s_insect_signs[6][2] = { { 140, 60 }, { 420, 60 }, { 220, 300 },
                                          { 380, 300 }, { 180, 540 }, { 340, 540 } };

/* The unit an exhibit is read from facing north: the painting's wall unit
 * (x + 1, z), or the unit north of an info sign's standing spot. The world
 * module names these units, so the FG scan skips them (no duplicates). */
static int museum_exhibit_unit(int scene, int ux, int uz) {
    switch (scene) {
        case SCENE_MUSEUM_ROOM_PAINTING:
            for (int i = 0; i < mMmd_ART_NUM; i++) {
                if (ux == s_art_units[i][0] + 1 && uz == s_art_units[i][1]) {
                    return 1;
                }
            }
            return 0;
        case SCENE_MUSEUM_ROOM_FISH:
            for (int i = 0; i < 5; i++) {
                if (ux == w2u(s_fish_signs[i][0]) && uz == w2u(s_fish_signs[i][1]) - 1) {
                    return 1;
                }
            }
            return 0;
        case SCENE_MUSEUM_ROOM_INSECT:
            for (int i = 0; i < 6; i++) {
                if (ux == w2u(s_insect_signs[i][0]) && uz == w2u(s_insect_signs[i][1]) - 1) {
                    return 1;
                }
            }
            return 0;
        default:
            return 0;
    }
}

/* Exhibit name as the F key says it (world), else `fallback`. */
static void museum_name(int ux, int uz, const char* fallback, char* out, int size) {
    out[0] = '\0';
    if (pca_world_describe_unit(ux, uz, out, size) != PCA_CAT_SIGN || !out[0]) {
        snprintf(out, size, "%s", fallback);
    }
}

/* Info signs: A works within 20 units on both axes, facing within 67.5
 * degrees of north. Walk onto the sign's standing unit, then face north; the
 * entry points at the unit faced from there. The approach's window stays
 * inside the 45-degree north sector so F reads the same unit the hint is
 * about. */
static void add_museum_signs(const s16 (*pos)[2], int n, const char* what) {
    char name[TRK_NAME], fb[TRK_NAME];

    for (int i = 0; i < n; i++) {
        int ux = w2u(pos[i][0]), uz = w2u(pos[i][1]);
        TrkObj* o;

        snprintf(fb, sizeof(fb), "%s %d", what, i + 1);
        museum_name(ux, uz - 1, fb, name, sizeof(name));
        o = add_obj(TRK_KEY(TRK_K_POI, 0x300u + (u32)i), PCA_CAT_SIGN, ux, uz - 1, ux, uz, 0, name);
        if (o) {
            memset(&o->ap, 0, sizeof(o->ap));
            o->ap.mode = TRK_AP_BOX;
            o->ap.flags = TRK_APF_NEED_A | TRK_APF_READ;
            o->ap.rad = 18;
            o->ap.yaw = 0x8000;
            o->ap.win = 0x1800;
            o->ap.px = pos[i][0];
            o->ap.pz = pos[i][1];
        }
    }
}

static void scan_museum(const PCAFrame* f) {
    char name[TRK_NAME];

    switch (f->scene) {
        case SCENE_MUSEUM_ROOM_PAINTING:
            /* aMP_CheckTalkAbleDist: within 33 of (x*40+60, z*40+40), facing
             * north within 22.5 degrees: stand on (x+1, z+1); the entry
             * points at the wall unit (x+1, z). Empty frames keep a number
             * (F says the same "Empty frame N"). */
            for (int i = 0; i < mMmd_ART_NUM; i++) {
                int x = s_art_units[i][0], z = s_art_units[i][1];
                TrkObj* o;

                name[0] = '\0';
                if (mMmd_IS_DONATED(mMmd_ArtInfo(i))) {
                    pca_text_item_name(name, sizeof(name), (u16)(FTR_START(FTR_SUM_ART01) + FTR_NO_2_IDX(i)));
                }
                if (!name[0]) {
                    snprintf(name, sizeof(name), "Empty frame %d", i + 1);
                }
                /* exhibits are under Signs in every museum room */
                o = add_obj(TRK_KEY(TRK_K_POI, 0x300u + (u32)i), PCA_CAT_SIGN, x + 1, z, x + 1, z + 1, 0, name);
                if (o) {
                    ap_set_door(&o->ap, x * 40.0f + 60.0f, z * 40.0f + 40.0f, 0x8000, 0x0C00, 32,
                                TRK_APF_NEED_A | TRK_APF_READ);
                }
            }
            break;
        case SCENE_MUSEUM_ROOM_FISH:
            add_museum_signs(s_fish_signs, 5, "Fish tank sign");
            break;
        case SCENE_MUSEUM_ROOM_INSECT:
            add_museum_signs(s_insect_signs, 6, "Insect display sign");
            break;
        case SCENE_MUSEUM_ROOM_FOSSIL:
            /* walk onto the reading unit beside the talk unit, then push up
             * to within the game's 42.5 and face the stand; named as the
             * world names the stand ("T. rex skull", "Trilobite stand, empty") */
            for (int i = 0; i < mMmd_FOSSIL_NUM; i++) {
                static const u16 face_yaw[4] = { 0x8000, 0xC000, 0x0000, 0x4000 }; /* mRmTp_DIRECT_* */
                int tx = s_fossil_talk[i][0], tz = s_fossil_talk[i][1], dir = s_fossil_talk[i][2] & 3;
                int sx = tx + (dir == mRmTp_DIRECT_EAST ? 1 : dir == mRmTp_DIRECT_WEST ? -1 : 0);
                int sz = tz + (dir == mRmTp_DIRECT_SOUTH ? 1 : dir == mRmTp_DIRECT_NORTH ? -1 : 0);
                char fb[TRK_NAME];
                TrkObj* o;

                fb[0] = '\0';
                pca_text_item_name(fb, sizeof(fb), (u16)(FTR_DINO_START + (i << 2)));
                if (!fb[0]) {
                    snprintf(fb, sizeof(fb), "Fossil %d", i + 1);
                }
                if (!mMmd_IS_DONATED(mMmd_FossilInfo(i))) {
                    size_t n = strlen(fb);
                    snprintf(fb + n, sizeof(fb) - n, " stand, empty");
                }
                museum_name(tx, tz, fb, name, sizeof(name));
                o = add_obj(TRK_KEY(TRK_K_POI, 0x300u + (u32)i), PCA_CAT_SIGN, tx, tz, sx, sz, 0, name);
                if (o) {
                    /* rad 41: on-the-spot tests add up to 0.95, still inside 42.5 */
                    ap_set_door(&o->ap, tx * 40.0f + 20.0f, tz * 40.0f + 20.0f, face_yaw[dir], 0x0C00, 41,
                                TRK_APF_NEED_A | TRK_APF_READ);
                }
            }
            break;
        default:
            break;
    }
}

/* ------------------------------------------------------------------------- */
/* Markers: storage                                                          */
/* ------------------------------------------------------------------------- */

static void marks_load(void) {
    FILE* fp = fopen(TRK_MARKS_FILE, "r");
    char line[256];

    s_nmarks = 0;
    if (!fp) {
        return;
    }
    while (fgets(line, sizeof(line), fp) && s_nmarks < TRK_MARK_MAX) {
        char* fld[8];
        int nf = 0;
        char* p = line;
        TrkMark* m;

        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') {
            continue;
        }
        p[strcspn(p, "\r\n")] = '\0';
        fld[nf++] = p;
        for (; *p && nf < 8; p++) {
            if (*p == '|') {
                *p = '\0';
                fld[nf++] = p + 1;
            }
        }
        if (nf != 8) {
            continue;
        }
        m = &s_marks[s_nmarks];
        snprintf(m->town, sizeof(m->town), "%s", fld[0]);
        m->land_id = (u16)strtoul(fld[1], NULL, 10);
        m->player = (s16)atoi(fld[2]);
        m->scene = (s16)atoi(fld[3]);
        m->field = (u16)strtoul(fld[4], NULL, 10);
        m->slot = (s16)atoi(fld[5]);
        m->ux = (s16)atoi(fld[6]);
        m->uz = (s16)atoi(fld[7]);
        if (m->slot < 0 || m->slot >= TRK_MARK_SLOTS) {
            continue;
        }
        s_nmarks++;
    }
    fclose(fp);
    pca_log("TRACK loaded %d markers", s_nmarks);
}

static void marks_save(void) {
    FILE* fp = fopen(TRK_MARKS_FILE, "w");

    if (!fp) {
        pca_log("TRACK cannot write %s", TRK_MARKS_FILE);
        return;
    }
    fprintf(fp, "# town|land_id|player|scene|field|slot|ux|uz\n");
    for (int i = 0; i < s_nmarks; i++) {
        const TrkMark* m = &s_marks[i];
        fprintf(fp, "%s|%u|%d|%d|%u|%d|%d|%d\n", m->town, (unsigned)m->land_id, m->player, m->scene,
                (unsigned)m->field, m->slot, m->ux, m->uz);
    }
    fclose(fp);
}

/* Identifies the current place: town + player + scene (+ field id, which
 * tells player rooms of the same size apart). */
static void place_refresh(const PCAFrame* f) {
    if (s_place.valid && s_place.scene == f->scene) {
        return;
    }
    s_place.town[0] = '\0';
    pca_text_town_name(s_place.town, sizeof(s_place.town));
    if (!s_place.town[0]) {
        snprintf(s_place.town, sizeof(s_place.town), "Town");
    }
    sanitize_field(s_place.town);
    s_place.land_id = Save_Get(land_info).id;
    s_place.player = Common_Get(player_no);
    s_place.scene = f->scene;
    s_place.field = mFI_GetFieldId();
    s_place.valid = 1;
}

static int mark_find(int slot) {
    if (!s_place.valid) {
        return -1;
    }
    for (int i = 0; i < s_nmarks; i++) {
        const TrkMark* m = &s_marks[i];
        if (m->slot == slot && m->scene == s_place.scene && m->player == s_place.player &&
            m->land_id == s_place.land_id && m->field == s_place.field && strcmp(m->town, s_place.town) == 0) {
            return i;
        }
    }
    return -1;
}

static void scan_markers(void) {
    char name[24];

    for (int slot = 0; slot < TRK_MARK_SLOTS; slot++) {
        int i = mark_find(slot);
        if (i < 0) {
            continue;
        }
        snprintf(name, sizeof(name), "Marker %d", slot + 1);
        add_obj(TRK_KEY(TRK_K_MARK, slot), PCA_CAT_MARK, s_marks[i].ux, s_marks[i].uz, s_marks[i].ux, s_marks[i].uz,
                0, name);
    }
}

/* ------------------------------------------------------------------------- */
/* Scan, distances, sorting                                                  */
/* ------------------------------------------------------------------------- */

static int cmp_idx_near(const void* pa, const void* pb) {
    const TrkObj* a = &s_obj[*(const u16*)pa];
    const TrkObj* b = &s_obj[*(const u16*)pb];
    return a->sortd - b->sortd;
}

static int cmp_obj(const void* pa, const void* pb) {
    const TrkObj* a = (const TrkObj*)pa;
    const TrkObj* b = (const TrkObj*)pb;
    int ra = s_cat_rank[(int)a->cat], rb = s_cat_rank[(int)b->cat], c;

    if (ra != rb) {
        return ra - rb;
    }
    if (s_sort_alpha) {
        c = SDL_strcasecmp(a->name, b->name);
        if (c) {
            return c;
        }
    } else if ((a->oflags & TRK_OF_EVENT) != (b->oflags & TRK_OF_EVENT)) {
        return (a->oflags & TRK_OF_EVENT) ? -1 : 1; /* today's event stands before ponds and plazas */
    }
    if (a->sortd != b->sortd) {
        return a->sortd - b->sortd;
    }
    if (!s_sort_alpha) {
        c = SDL_strcasecmp(a->name, b->name);
        if (c) {
            return c;
        }
    }
    return (a->key > b->key) - (a->key < b->key);
}

/* Drops a door / exit nobody can walk to when a reachable door with the same
 * name is listed (the museum hall's exit spans two units rows apart). */
static void prune_door_twins(void) {
    int n = 0;

    for (int i = 0; i < s_nobj; i++) {
        const TrkObj* o = &s_obj[i];
        int drop = 0;

        if ((o->key >> 28) == TRK_K_DOOR && o->dist == -1) {
            for (int j = 0; j < s_nobj; j++) {
                const TrkObj* t = &s_obj[j];
                if (j != i && (t->key >> 28) == TRK_K_DOOR && t->dist >= 0 && strcmp(t->name, o->name) == 0) {
                    drop = 1;
                    break;
                }
            }
        }
        if (drop) {
            static u32 s_logged = 0;
            if (s_logged != o->key) {
                s_logged = o->key;
                pca_log("TRACK dropped unreachable twin %s (%d,%d)", o->name, o->ux, o->uz);
            }
            continue;
        }
        if (n != i) {
            s_obj[n] = s_obj[i];
        }
        n++;
    }
    s_nobj = n;
}

/* Walking distances (nearest first, within a time budget), then sort. */
static void finish_scan(const PCAFrame* f) {
    Uint32 start;
    int changed = 0;

    for (int i = 0; i < s_nobj; i++) {
        s_obj[i].sortd = (s16)euclid_tenths(f, s_obj[i].ux, s_obj[i].uz);
        s_obj[i].dist = -2;
        s_idx[i] = (u16)i;
    }
    if (f->player) {
        qsort(s_idx, s_nobj, sizeof(s_idx[0]), cmp_idx_near);
        start = SDL_GetTicks();
        for (int k = 0; k < s_nobj; k++) {
            TrkObj* o = &s_obj[s_idx[k]];
            if ((k & 31) == 31 && SDL_GetTicks() - start > TRK_PATH_BUDGET_MS) {
                break;
            }
            o->dist = (s16)obj_path_dist(o);
            if (o->dist >= 0) {
                o->sortd = (s16)(o->dist > 3200 ? 32000 : o->dist * 10);
            } else if (o->dist == -1) {
                /* unreachable on foot (the island, behind water): list it after
                 * everything the player can walk to */
                o->sortd = 32700;
            }
        }
        prune_door_twins();
    }
    qsort(s_obj, s_nobj, sizeof(s_obj[0]), cmp_obj);

    /* drop exact duplicates (the same object found by two scans): equal keys
     * in the same category sort next to each other */
    {
        int w = 0;
        for (int r = 0; r < s_nobj; r++) {
            if (w > 0 && s_obj[r].key == s_obj[w - 1].key && s_obj[r].cat == s_obj[w - 1].cat) {
                continue;
            }
            if (w != r) {
                s_obj[w] = s_obj[r];
            }
            w++;
        }
        static int s_last_dropped = 0;
        if (s_nobj - w != s_last_dropped) {
            s_last_dropped = s_nobj - w;
            pca_log("TRACK dropping %d duplicate entries", s_last_dropped);
        }
        s_nobj = w;
    }

    memset(s_cat_first, 0, sizeof(s_cat_first));
    memset(s_cat_count, 0, sizeof(s_cat_count));
    for (int i = 0; i < s_nobj; i++) {
        int c = s_obj[i].cat;
        if (s_cat_count[c] == 0) {
            s_cat_first[c] = i;
        }
        s_cat_count[c]++;
    }
    for (int c = 0; c < PCA_CAT_COUNT; c++) {
        if (s_cat_count[c] != s_log_count[c]) {
            changed = 1;
            s_log_count[c] = s_cat_count[c];
        }
    }
    if (changed && g_pca_log_enabled) {
        char buf[512];
        int n = snprintf(buf, sizeof(buf), "TRACK scan scene=%d n=%d:", f->scene, s_nobj);
        for (int r = 0; r < TRK_NUM_ORDER && n > 0 && n < (int)sizeof(buf) - 32; r++) {
            int c = s_cat_order[r];
            if (s_cat_count[c]) {
                n += snprintf(buf + n, sizeof(buf) - n, " %s=%d", s_cat_fallback[c], s_cat_count[c]);
            }
        }
        pca_log("%s", buf);
    }
    s_valid = 1;
}

/* When the intro's house choice starts, select the nearest free house (any
 * house when none is free) in "Buildings and doors", so Home and End answer
 * about it at once. Silent: the scenes module is explaining the choice. */
static void intro_preselect(void) {
    TrkObj* best = NULL;
    int best_free = 0;

    for (int i = 0; i < s_nstruct; i++) {
        const TrkStruct* s = &s_struct[i];
        TrkObj* o;
        int fr;

        if (s->sid < HOUSE0 || s->sid > HOUSE3) {
            continue;
        }
        o = find_obj_cat_key(PCA_CAT_BUILDING, TRK_KEY(TRK_K_BUILDING, TRK_UNIT_KEY(s->ax, s->az)));
        if (o == NULL) {
            continue;
        }
        fr = mPr_NullCheckPersonalID(&Save_GetPointer(homes[s->sid - HOUSE0])->ownerID) ? 1 : 0;
        if (best == NULL || fr > best_free || (fr == best_free && o->sortd < best->sortd)) {
            best = o;
            best_free = fr;
        }
    }
    if (best != NULL) {
        set_sel(PCA_CAT_BUILDING, (int)(best - &s_obj[s_cat_first[PCA_CAT_BUILDING]]));
        s_intro_presel = 1;
        pca_log("TRACK intro: preselected %s", best->name);
    }
}

static void scan(const PCAFrame* f) {
    GAME_PLAY* play = (GAME_PLAY*)f->play;

    s_last_scan = f->ticks;
    s_dirty = 0;
    s_nobj = 0;
    s_nstruct = 0;
    s_nwarp = 0;
    cache_check_settings();
    {
        int intro = play != NULL && intro_choosing_house(f);
        if (intro != s_intro_houses) {
            pca_log("TRACK intro house choice %s", intro ? "started" : "ended");
        }
        s_intro_houses = intro;
        if (!intro) {
            s_intro_presel = 0;
        }
    }
    if (play && f->player && mFI_CheckFieldData()) {
        place_refresh(f);
        scan_fg(f);
        scan_structure_actors(play, f);
        scan_poi_kinds(f);
        scan_npcs(play);
        scan_insects(play, f);
        scan_fish(play);
        scan_water(f);
        scan_bg_actors(play);
        scan_balloon(play);
        scan_residents(f);
        scan_museum(f);
        scan_markers();
    }
    finish_scan(f);
    if (s_intro_houses && !s_intro_presel) {
        intro_preselect();
    }
}

static void ensure_fresh(const PCAFrame* f) {
    if (!s_valid || s_dirty || f->ticks - s_last_scan > TRK_FRESH_MS) {
        scan(f);
    }
}

/* ------------------------------------------------------------------------- */
/* Selection                                                                 */
/* ------------------------------------------------------------------------- */

/* Current object of the selected category; *lost = the remembered object is
 * gone and a neighbour was substituted. */
static TrkObj* current_obj(int* idx_out, int* lost) {
    int cat = s_sel_cat, n, i;

    *lost = 0;
    *idx_out = 0;
    if (!cat_valid(cat) || (n = s_cat_count[cat]) <= 0) {
        return NULL;
    }
    /* the remembered position first: two entries can share a key, and the
     * first match would pull Page Down back to the earlier one forever */
    i = s_sel_idx[cat];
    if (i >= 0 && i < n && s_obj[s_cat_first[cat] + i].key == s_sel_key[cat]) {
        *idx_out = i;
        return &s_obj[s_cat_first[cat] + i];
    }
    for (i = 0; i < n; i++) {
        if (s_obj[s_cat_first[cat] + i].key == s_sel_key[cat]) {
            s_sel_idx[cat] = i;
            *idx_out = i;
            return &s_obj[s_cat_first[cat] + i];
        }
    }
    *lost = s_sel_key[cat] != 0;
    i = s_sel_idx[cat];
    if (i >= n) i = n - 1;
    if (i < 0) i = 0;
    *idx_out = i;
    return &s_obj[s_cat_first[cat] + i];
}

static TrkObj* set_sel(int cat, int idx) {
    TrkObj* o = &s_obj[s_cat_first[cat] + idx];

    s_sel_cat = cat;
    s_sel_idx[cat] = idx;
    s_sel_key[cat] = o->key;
    snprintf(s_sel_name[cat], sizeof(s_sel_name[cat]), "%s", o->name);
    pca_log("TRACK select cat=%d idx=%d/%d key=%08X %s (%d,%d) dist=%d", cat, idx, s_cat_count[cat],
            (unsigned)o->key, o->name, o->ux, o->uz, o->dist);
    return o;
}

static void tb_start(u32 key, int cat, Uint32 now) {
    s_tb_key = key;
    s_tb_cat = cat;
    s_tb_until = now + TRK_TB_SELECT_MS;
    s_tb_next = now + 250;
}

/* Full description: name, offset, walking distance, acre (Home / C key). */
static void describe_full(const PCAFrame* f, const TrkObj* o, int dist, char* out, int size) {
    static const char* const dir_word[4] = { "south", "east", "north", "west" }; /* PCA_DIR_* */
    char off[96], steps[128], acre[40];

    obj_offset_text(f, o, off, sizeof(off));
    steps[0] = '\0';
    if (o->ux != f->ux || o->uz != f->uz) {
        steps_text(o, dist, steps, sizeof(steps)); /* the offset already says "here" */
    }
    if (o->front >= 0 && o->front <= 3) {
        /* furniture: the rest of its footprint from the unit named, and its
         * front (the placement line's words: "extending east, front faces south") */
        size_t n = strlen(steps);

        if (o->fext_x != 0 && o->fext_z != 0) {
            snprintf(steps + n, sizeof(steps) - n, "%sextending %s and %s", n ? ", " : "",
                     o->fext_z > 0 ? "south" : "north", o->fext_x > 0 ? "east" : "west");
        } else if (o->fext_x != 0 || o->fext_z != 0) {
            snprintf(steps + n, sizeof(steps) - n, "%sextending %s", n ? ", " : "",
                     o->fext_x > 0   ? "east"
                     : o->fext_x < 0 ? "west"
                     : o->fext_z > 0 ? "south"
                                     : "north");
        }
        n = strlen(steps);
        snprintf(steps + n, sizeof(steps) - n, "%sfront faces %s", n ? ", " : "", dir_word[(int)o->front]);
    }
    acre[0] = '\0';
    if (!f->indoors && pca_verbosity() >= 1 && ((o->ux >> 4) != f->bx || (o->uz >> 4) != f->bz) &&
        strstr(o->name, " acre ") == NULL) { /* out-of-sight villagers already name their acre */
        char lab[16];
        lab[0] = '\0';
        pca_world_acre_label(o->ux >> 4, o->uz >> 4, lab, sizeof(lab));
        if (lab[0]) {
            snprintf(acre, sizeof(acre), ", acre %s", lab);
        }
    }
    snprintf(out, size, "%s, %s%s%s%s", o->name, off, steps[0] ? ", " : "", steps, acre);
}

static void set_context(const PCAFrame* f, const TrkObj* o, int idx) {
    char full[256], ctx[320];
    int cat = o->cat;

    describe_full(f, o, o->dist, full, sizeof(full));
    snprintf(ctx, sizeof(ctx), "%s. %s, %d of %d.", full, cat_name(cat), idx + 1, s_cat_count[cat]);
    pca_set_context_text(ctx);
}

/* PgUp/PgDn style announcement: "Apple tree, 3 north, 2 east, 4 of 12". */
static void speak_obj_short(const PCAFrame* f, const TrkObj* o, int idx) {
    char off[96], buf[256];

    obj_offset_text(f, o, off, sizeof(off));
    if (pca_verbosity() == 0) {
        snprintf(buf, sizeof(buf), "%s, %s", o->name, off);
    } else {
        snprintf(buf, sizeof(buf), "%s, %s, %d of %d", o->name, off, idx + 1, s_cat_count[(int)o->cat]);
    }
    pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
    set_context(f, o, idx);
}

static void say_nothing(void) {
    pca_say("No objects found", PCA_F_INTERRUPT | PCA_F_USER);
}

static void change_category(const PCAFrame* f, int dir) {
    int rank = cat_valid(s_sel_cat) ? s_cat_rank[s_sel_cat] : -1;
    int wrapped = 0, cat = -1, idx, lost;
    TrkObj* o;
    char off[96], buf[256];

    for (int step = 1; step <= TRK_NUM_ORDER; step++) {
        int r;
        if (rank < 0) {
            r = dir > 0 ? step - 1 : TRK_NUM_ORDER - step;
        } else {
            r = rank + dir * step;
            if (r >= TRK_NUM_ORDER) {
                r -= TRK_NUM_ORDER;
                wrapped = 1;
            } else if (r < 0) {
                r += TRK_NUM_ORDER;
                wrapped = 1;
            }
        }
        if (s_cat_count[(int)s_cat_order[r]] > 0) {
            cat = s_cat_order[r];
            break;
        }
    }
    if (cat < 0) {
        say_nothing();
        return;
    }
    if (wrapped) {
        pc_access_cue(PC_ACCESS_CUE_MENU_WRAP, 0.0f);
    }
    s_sel_cat = cat;
    o = current_obj(&idx, &lost);
    if (!o) {
        say_nothing();
        return;
    }
    if (lost) {
        idx = 0; /* remembered object gone: start from the nearest */
    }
    o = set_sel(cat, idx);
    if (pca_verbosity() == 0) {
        snprintf(buf, sizeof(buf), "%s, %d", cat_name(cat), s_cat_count[cat]);
    } else {
        obj_offset_text(f, o, off, sizeof(off));
        snprintf(buf, sizeof(buf), "%s, %d. %s, %s", cat_name(cat), s_cat_count[cat], o->name, off);
    }
    pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
    set_context(f, o, idx);
    tb_start(o->key, o->cat, f->ticks);
}

static void move_object(const PCAFrame* f, int dir) {
    int cat = s_sel_cat, idx, lost, n;
    TrkObj* o;

    if (!cat_valid(cat) || s_cat_count[cat] <= 0) {
        change_category(f, dir);
        return;
    }
    o = current_obj(&idx, &lost);
    if (!o) {
        say_nothing();
        return;
    }
    n = s_cat_count[cat];
    if (!(lost && dir > 0)) {
        idx += dir; /* when the old object vanished, its neighbour already sits at idx */
    }
    if (idx >= n) {
        idx = 0;
        pc_access_cue(PC_ACCESS_CUE_MENU_WRAP, 0.0f);
    } else if (idx < 0) {
        idx = n - 1;
        pc_access_cue(PC_ACCESS_CUE_MENU_WRAP, 0.0f);
    }
    o = set_sel(cat, idx);
    speak_obj_short(f, o, idx);
    tb_start(o->key, o->cat, f->ticks);
}

/* "Evening cicada" from "Evening cicada, on a tree, ...": the remembered
 * name without its place or state, for "gone" lines. */
static void plain_name(const char* name, char* out, int size) {
    const char* cut = strstr(name, ", ");

    snprintf(out, size, "%.*s", cut != NULL ? (int)(cut - name) : (int)strlen(name), name);
}

/* Resolves the selection for Home/End; announces a vanished object. When
 * the chosen category has emptied (the last bug flew off), says so instead
 * of switching category behind the player's back: prefix holds the line and
 * NULL comes back. */
static TrkObj* selection_for_use(const PCAFrame* f, char* prefix, int psize, int* idx_out) {
    int lost;
    TrkObj* o;
    char was[TRK_NAME];

    prefix[0] = '\0';
    if (cat_valid(s_sel_cat) && s_cat_count[s_sel_cat] <= 0 && s_sel_key[s_sel_cat] != 0) {
        char cn[48];

        snprintf(cn, sizeof(cn), "%s", cat_name(s_sel_cat));
        if (cn[0] >= 'A' && cn[0] <= 'Z') {
            cn[0] = (char)(cn[0] - 'A' + 'a');
        }
        plain_name(s_sel_name[s_sel_cat], was, sizeof(was));
        snprintf(prefix, psize, "%s%sNo %s nearby", was, was[0] ? " gone. " : "", cn);
        return NULL;
    }
    if (!cat_valid(s_sel_cat) || s_cat_count[s_sel_cat] <= 0) {
        /* nothing chosen yet: take the nearest object of the first non-empty category */
        for (int r = 0; r < TRK_NUM_ORDER; r++) {
            if (s_cat_count[(int)s_cat_order[r]] > 0) {
                s_sel_cat = s_cat_order[r];
                break;
            }
        }
    }
    o = current_obj(idx_out, &lost);
    if (!o) {
        return NULL;
    }
    if (lost && s_sel_name[s_sel_cat][0]) {
        plain_name(s_sel_name[s_sel_cat], was, sizeof(was));
        snprintf(prefix, psize, "%s gone. ", was);
    }
    return set_sel(s_sel_cat, *idx_out);
}

/* No object for Home/End: the emptied category's line, else "No objects". */
static void say_no_selection(const char* prefix) {
    if (prefix[0]) {
        pca_say(prefix, PCA_F_INTERRUPT | PCA_F_USER);
    } else {
        say_nothing();
    }
}

static void read_selected(const PCAFrame* f) {
    char prefix[96], full[256], buf[384];
    int idx, dist;
    TrkObj* o = selection_for_use(f, prefix, sizeof(prefix), &idx);

    if (!o) {
        say_no_selection(prefix);
        return;
    }
    dist = obj_path_dist(o);
    o->dist = (s16)dist;
    describe_full(f, o, dist, full, sizeof(full));
    snprintf(buf, sizeof(buf), "%s%s", prefix, full);
    if (pca_verbosity() >= 2) {
        size_t n = strlen(buf);
        snprintf(buf + n, sizeof(buf) - n, ". %s %d of %d", cat_name(o->cat), idx + 1, s_cat_count[(int)o->cat]);
    }
    pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
    set_context(f, o, idx);
    tb_start(o->key, o->cat, f->ticks);
}

/* ------------------------------------------------------------------------- */
/* Post-walk approach (stick pushes after an End walk arrived)               */
/* ------------------------------------------------------------------------- */

static s16 yaw_to(const PCAFrame* f, float tx, float tz) {
    return (s16)(int)(atan2f(tx - f->px, tz - f->pz) * (32768.0f / TRK_PI));
}

/* Unit that item_in_front reads: 20 units ahead along the facing
 * (Player_actor_check_forward). */
static void probe_unit(const PCAFrame* f, int* ux, int* uz) {
    float r = (float)f->yaw * (2.0f * TRK_PI / 65536.0f);
    *ux = w2u(f->px + 20.0f * sinf(r));
    *uz = w2u(f->pz + 20.0f * cosf(r));
}

/* Main-stick override that walks toward world yaw (camera compensated, as nav). */
static void ap_stick(const PCAFrame* f, s16 yaw, int mag) {
    s16 cam = (s16)0x8000;
    s16 phi;
    float r;
    int x, y;

    if (f->play) {
        cam = ((GAME_PLAY*)f->play)->camera.direction.y;
    }
    phi = (s16)(yaw + 0x4000 - cam);
    r = (float)phi * (2.0f * TRK_PI / 65536.0f);
    x = (int)floorf(cosf(r) * (float)mag + 0.5f);
    y = (int)floorf(sinf(r) * (float)mag + 0.5f);
    pca_pad_set_stick(1, (s8)x, (s8)y);
    s_ap.owned = 1;
}

static int ap_yaw_diff(const PCAFrame* f) {
    return abs((s16)(f->yaw - (s16)s_ap.ap.yaw));
}

/* Is the player where the game's check for this target would pass? The
 * margins keep the push aiming inside the game's limits; `exact` drops them
 * (used when the push stalls: if A works from here, say so). */
/* The spot part of a BOX / DOOR check (no facing): inside the box, or
 * within the radius (player houses and your cottage: on the building side
 * of the diagonal through the door), with `extra` units on the radius. */
static int ap_spot_within(const PCAFrame* f, float extra, float diag) {
    const TrkApproach* ap = &s_ap.ap;
    float dx = f->px - ap->px, dz = f->pz - ap->pz;
    float rad = (float)ap->rad + extra;

    if (ap->mode == TRK_AP_BOX) {
        return fabsf(dx) < rad && fabsf(dz) < rad;
    }
    if (((ap->flags & TRK_APF_DIAG_E) && dz + dx >= diag) || ((ap->flags & TRK_APF_DIAG_W) && dz - dx >= diag)) {
        return 0;
    }
    return dx * dx + dz * dz < rad * rad;
}

static int ap_spot_ok(const PCAFrame* f, int exact) {
    /* rad is the game's radius rounded down (sqrt(360) = 18.97 -> 18): +0.5
     * stays inside it for every A door */
    return ap_spot_within(f, exact ? 0.5f : 0.0f, exact ? 40.0f : 36.0f);
}

/* A spot plus a facing (walk onto it, then turn), not a probe target. */
static int ap_spot_mode(const TrkApproach* ap) {
    return ap->mode == TRK_AP_BOX || (ap->mode == TRK_AP_DOOR && !(ap->flags & TRK_APF_PROBE_UNIT));
}

/* Eight-way compass word for yaw (0 = south, 0x4000 = east, 0x8000 = north). */
static const char* yaw_compass(u16 yaw) {
    static const char* const names[8] = { "south", "south-east", "east", "north-east",
                                          "north", "north-west", "west", "south-west" };
    return names[((yaw + 0x1000) >> 13) & 7];
}

/* Compass word for a world direction (+dz = south). */
static const char* dir_compass(float dx, float dz) {
    return yaw_compass((u16)(int)(atan2f(dx, dz) * (32768.0f / TRK_PI)));
}

static int ap_in_position(const PCAFrame* f, int exact) {
    const TrkApproach* ap = &s_ap.ap;
    int win = ap->win + (exact ? 0x3F0 : 0); /* the game's windows are exclusive at win + 0x400 */
    int ux, uz;

    if (ap->win && ap_yaw_diff(f) > win) {
        return 0;
    }
    switch (ap->mode) {
        case TRK_AP_PROBE:
            probe_unit(f, &ux, &uz);
            return ux == w2u(ap->px) && uz == w2u(ap->pz);
        case TRK_AP_BOX:
            return ap_spot_ok(f, exact);
        case TRK_AP_DOOR:
            if (ap->flags & TRK_APF_PROBE_UNIT) {
                probe_unit(f, &ux, &uz);
                return ux == w2u(ap->px) && uz == w2u(ap->pz);
            }
            return ap_spot_ok(f, exact);
        default:
            return 1;
    }
}

/* Gives the stick back. Nav's step mode holds a still stick this same frame
 * whenever the player is free (it updates before the tracker); releasing it
 * here would let a held movement key free-walk for a frame, so the still
 * stick is kept then (nav keeps owning and later releases it). */
static void ap_release_stick(void) {
    const PCAFrame* f = &g_pca;

    if (pca_nav_step_mode() && f->game_class == PCA_GAME_PLAY && !f->nes_active && f->player != NULL &&
        f->player_free && f->main_index != mPlayer_INDEX_PUSH && f->main_index != mPlayer_INDEX_PULL) {
        pca_pad_set_stick(1, 0, 0);
    } else {
        pca_pad_set_stick(0, 0, 0);
    }
}

/* Villager house door, as aHUS_check_player / aHUS_odekake_check decide it
 * when A is pressed (read-only mirror). */
enum { TRK_DOOR_OPEN = 0, TRK_DOOR_OUT, TRK_DOOR_ASLEEP, TRK_DOOR_COMING };

static int house_door_state(const PCAFrame* f, int idx, int* inside) {
    GAME_PLAY* play = (GAME_PLAY*)f->play;
    Animal_c* a = Save_GetPointer(animals[idx]);
    mNPS_schedule_c* sched = mNPS_get_schedule_area(&a->id);
    int type = sched != NULL ? sched->current_type : -1;
    int arg3 = type;
    mActor_name_t name = Common_Get(npclist[idx]).name;
    ACTOR* npc;
    int status, goal;

    /* inside when they really stay in (a FIELD villager still "home" walks
     * out as soon as the player comes near) */
    *inside = a->is_home && (type == mNPS_SCHED_IN_HOUSE || type == mNPS_SCHED_SLEEP || type < 0);
    if (mEv_CheckFirstJob() == TRUE || mEv_check_status(mEv_EVENT_HALLOWEEN, mEv_STATUS_ACTIVE)) {
        arg3 = 0;
    }
    if (play == NULL) {
        return TRK_DOOR_OPEN;
    }
    if (mEvNM_CheckJointEvent(name)) {
        *inside = 0;
        return TRK_DOOR_OUT;
    }
    npc = Actor_info_fgName_search(&play->actor_info, name, ACTOR_PART_NPC);
    if (mNpc_CheckNpcExistBlock(idx, play->block_table.block_x, play->block_table.block_z) && npc != NULL) {
        if (a->is_home) {
            return arg3 == mNPS_SCHED_SLEEP ? TRK_DOOR_ASLEEP : TRK_DOOR_OPEN;
        }
        if (mNpcW_GetWalkInfoStatusGoalAnimalIdx(&status, &goal, idx) && status == mNpcW_INFO_STATUS_WALKING &&
            goal == mNpcW_GOAL_MY_HOME) {
            return TRK_DOOR_COMING;
        }
        return TRK_DOOR_OPEN; /* out nearby: the empty house opens */
    }
    if (a->is_home) {
        return arg3 == mNPS_SCHED_SLEEP ? TRK_DOOR_ASLEEP : TRK_DOOR_OPEN;
    }
    return type == mNPS_SCHED_IN_HOUSE ? TRK_DOOR_COMING : TRK_DOOR_OUT;
}

static Uint32 s_ap_hint_ticks = 0; /* when ap_hint last spoke (the facing reader leaves its own hint out) */
static int s_ap_hinted = 0;

int pca_tracker_hinted_since(Uint32 t) {
    return s_ap_hinted && (Sint32)(s_ap_hint_ticks - t) >= 0;
}

/* The "Press Space" line once lined up (queued after nav's "Arrived"). */
static void ap_hint(const TrkApproach* ap) {
    u16 fl = ap->flags;

    s_ap_hint_ticks = g_pca.ticks;
    s_ap_hinted = 1;
    if ((fl & TRK_APF_HOUSE) && ap->anm >= 1 && ap->anm <= ANIMAL_NUM_MAX &&
        ITEM_NAME_GET_TYPE(Save_Get(animals[ap->anm - 1]).id.npc_id) == NAME_TYPE_NPC) {
        int idx = ap->anm - 1, inside = 0, st;
        char who[32];

        npc_name_id_cached(Save_Get(animals[idx]).id.npc_id, who, sizeof(who));
        if (!who[0]) {
            snprintf(who, sizeof(who), "The villager");
        }
        st = house_door_state(&g_pca, idx, &inside);
        pca_log("TRACK house door: %s state=%d inside=%d", who, st, inside);
        if (st == TRK_DOOR_ASLEEP) {
            pca_sayf(0, "%s is asleep, the door is locked", who);
        } else if (st == TRK_DOOR_OUT) {
            pca_sayf(0, "%s is out, the door is locked", who);
        } else if (st == TRK_DOOR_COMING) {
            pca_sayf(0, "%s is on the way home, the door is locked", who);
        } else if (inside) {
            pca_say("Press Space to enter", 0);
        } else {
            pca_sayf(0, "Press Space to enter. %s is not home", who);
        }
        return;
    }
    if ((fl & TRK_APF_NOOK) && (fl & (TRK_APF_BUY | TRK_APF_RAFFLE)) && mEv_CheckFirstJob() == TRUE) {
        /* the job's Tom Nook (SP_NPC_RCN_GUIDE2, ac_npc_ctrl.c_inc) runs no sale or raffle */
        pca_say("Tom Nook won't sell to you during the part-time job", 0);
        return;
    }
    pca_say((fl & TRK_APF_READ)     ? "Press Space to read"
            : (fl & TRK_APF_BUY)    ? "Press Space to buy"
            : (fl & TRK_APF_CLAIM)  ? "Press Space to claim it"
            : (fl & TRK_APF_RAFFLE) ? "Press Space for the raffle"
            : (fl & TRK_APF_ASK)    ? "Press Space to ask Mabel about it"
                                    : "Press Space to enter",
            0);
}

static void ap_stop(int say_hint, const char* why) {
    int need_a = (s_ap.ap.flags & TRK_APF_NEED_A) != 0;

    if (s_ap.owned) {
        ap_release_stick();
        s_ap.owned = 0;
    }
    if (!s_ap.active) {
        return;
    }
    s_ap.active = 0;
    {
        /* where it stopped, in tenths of a unit from the point, and the
         * facing: the log can then be checked against the game's radius
         * (the post office spot is close to its sqrt(360) = 18.97 limit) */
        float ex = g_pca.px - s_ap.ap.px, ez = g_pca.pz - s_ap.ap.pz;
        int tenths = (int)(sqrtf(ex * ex + ez * ez) * 10.0f);
        pca_log("TRACK approach end: %s (d=%d.%d yaw=%04X)", why, tenths / 10, tenths % 10,
                (unsigned)(u16)g_pca.yaw);
    }
    if (say_hint && need_a) {
        ap_hint(&s_ap.ap);
    } else if (say_hint && s_ap.ap.mode == TRK_AP_DOOR && !(s_ap.ap.flags & TRK_APF_PROBE_UNIT)) {
        /* walk-in door: in range, yet the scene did not change (walking in
         * ends the push through the fade or the door demo instead) */
        pca_sayf(0, "Walk in facing %s", yaw_compass(s_ap.ap.yaw));
    }
}

static void ap_start(const PCAFrame* f, const TrkApproach* ap) {
    memset(&s_ap, 0, sizeof(s_ap));
    s_ap.ap = *ap;
    s_ap.active = 1;
    s_ap.start = f->ticks;
    s_ap.progress = f->ticks;
    s_ap.best_d = 1e9f;
    s_ap.best_yaw = 0x10000;
    pca_log("TRACK approach mode=%d point=(%d,%d) yaw=%04X win=%04X rad=%d", ap->mode, ap->px, ap->pz, ap->yaw,
            ap->win, ap->rad);
}

/* A special character standing on a door point (Redd in the doorway of his
 * tent, pt3 n7; after a talk he lets you in): the push stalls against them.
 * Says so in place of "Could not reach the door"; returns 1 when it did. */
static int ap_door_blocked(const PCAFrame* f, const char* act) {
    const TrkApproach* ap = &s_ap.ap;
    GAME_PLAY* play = (GAME_PLAY*)f->play;
    ACTOR* best = NULL;
    float best_d = 30.0f * 30.0f;
    char who[TRK_NAME], off[64];
    int guard = 0;

    if (play == NULL || (ap->flags & TRK_APF_READ)) {
        return 0;
    }
    for (ACTOR* a = play->actor_info.list[ACTOR_PART_NPC].actor; a && guard < TRK_ACTOR_GUARD;
         a = a->next_actor, guard++) {
        float dx = a->world.position.x - ap->px, dz = a->world.position.z - ap->pz;

        /* not villagers: a talk does not send them on their way */
        if (npc_listable(a) && !npc_is_villager(a) && dx * dx + dz * dz < best_d) {
            best_d = dx * dx + dz * dz;
            best = a;
        }
    }
    if (best == NULL) {
        return 0;
    }
    npc_name_actor_cached(best, who, sizeof(who));
    if (!who[0]) {
        return 0;
    }
    offset_text(w2u(best->world.position.x) - f->ux, w2u(best->world.position.z) - f->uz, off, sizeof(off));
    pca_log("TRACK approach: %s stands on the door point", who);
    pca_sayf(0, "%s is standing in the doorway, %s. Talk to %s first, then %s", who, off, who, act);
    return 1;
}

/* Last word for a spot door / reading box the push could not line up with
 * exactly. Measured against the game's own check, so "Could not reach the
 * door" only comes when neither A nor walking in can work from here; on or
 * near the spot it says how to finish instead. */
static void ap_verdict(const PCAFrame* f) {
    const TrkApproach* ap = &s_ap.ap;
    float dx = ap->px - f->px, dz = ap->pz - f->pz;
    int need_a = (ap->flags & TRK_APF_NEED_A) != 0;
    int read = (ap->flags & TRK_APF_READ) != 0;
    const char* face = yaw_compass(ap->yaw);
    char act[48], off[64];

    if (ap_in_position(f, 1)) {
        ap_stop(1, "stalled in range"); /* the game's own limits pass: A works from here */
        return;
    }
    /* the rest of the job: "press Space facing north-east" / "walk in facing north" */
    if (!need_a) {
        snprintf(act, sizeof(act), "walk in facing %s", face);
    } else if (!ap->win) {
        snprintf(act, sizeof(act), "press Space%s", read ? " to read" : "");
    } else {
        snprintf(act, sizeof(act), "press Space facing %s%s", face, read ? " to read" : "");
    }
    /* on the spot: within the rounding of the game's radius (see
     * TRK_AP_SPOT_EXTRA) */
    if (ap_spot_within(f, TRK_AP_SPOT_EXTRA, 40.0f)) {
        if (!ap->win || ap_yaw_diff(f) <= ap->win + 0x3F0) {
            ap_stop(1, "stalled at the spot"); /* "Press Space to enter" / "Walk in facing ..." */
        } else {
            ap_stop(0, "at the spot, facing away");
            pca_sayf(0, "Face %s, then %s", face,
                     !need_a ? "walk in" : read ? "press Space to read" : "press Space to enter");
        }
        return;
    }
    if (dx * dx + dz * dz < ((float)ap->rad + 16.0f) * ((float)ap->rad + 16.0f)) {
        const char* step = dir_compass(dx, dz);
        const char* where = read ? "Almost in position" : "Almost at the door";
        ap_stop(0, "stalled near");
        pca_log("TRACK approach: near, step %s, face %s", step, face);
        if (ap->win && strcmp(step, face) == 0) {
            /* stepping that way also turns you to face it */
            if (need_a) {
                pca_sayf(0, "%s: step %s, then press Space%s", where, step, read ? " to read" : "");
            } else {
                pca_sayf(0, "%s: walk %s", where, step);
            }
        } else {
            pca_sayf(0, "%s: step %s, then %s", where, step, act);
        }
        return;
    }
    ap_stop(0, "stalled far");
    if (ap_door_blocked(f, act)) {
        return;
    }
    /* say where the spot is, so the player can finish by hand (a compass
     * word when it is inside the player's own unit: "here" says nothing) */
    if (w2u(ap->px) == f->ux && w2u(ap->pz) == f->uz) {
        snprintf(off, sizeof(off), "it is %s", dir_compass(dx, dz));
    } else {
        offset_text(w2u(ap->px) - f->ux, w2u(ap->pz) - f->uz, off, sizeof(off));
    }
    pca_sayf(0, "%s, %s. Then %s", read ? "Could not get in position" : "Could not reach the door", off, act);
}

/* The push stopped making progress or ran out of time. */
static void ap_stalled(const PCAFrame* f, float d, int yd) {
    const TrkApproach* ap = &s_ap.ap;

    if (ap_in_position(f, 1)) {
        ap_stop(1, "stalled in range"); /* the game's own limits pass: A works from here */
        return;
    }
    if (!ap_spot_mode(ap)) {
        /* probe targets and villager door recesses */
        float dx = f->px - ap->px, dz = f->pz - ap->pz;
        float reach = (float)ap->rad + 16.0f;
        if (ap->mode == TRK_AP_PROBE || dx * dx + dz * dz < reach * reach) {
            ap_stop(1, "stalled near"); /* A may still work: say so for A targets */
        } else {
            char off[64];
            ap_stop(0, "stalled far");
            if (ap_door_blocked(f, "press Space at the door")) {
                return;
            }
            offset_text(w2u(ap->px) - f->ux, w2u(ap->pz) - f->uz, off, sizeof(off));
            pca_sayf(0, "Could not reach the door, %s", off);
        }
        return;
    }
    if (!s_ap.face && !ap_spot_within(f, TRK_AP_SPOT_EXTRA, 40.0f) && s_ap.retry < TRK_AP_RETRIES) {
        /* blocked on the straight line (a corner, the raised door step, a
         * passer-by): push 45 degrees to one side, then the other. First
         * toward the door's facing: you walk in from that side. Not once
         * inside the game's radius: a slide could only lose that. */
        int side = 1;
        if (ap->win) {
            side = (s16)((s16)ap->yaw - yaw_to(f, ap->px, ap->pz)) >= 0 ? 1 : -1;
        }
        s_ap.retry++;
        s_ap.slide = (s_ap.retry == 1 ? side : -side) * TRK_AP_SLIDE;
        s_ap.start = f->ticks;
        s_ap.progress = f->ticks;
        s_ap.best_d = d;
        s_ap.slide_d = d;
        s_ap.best_yaw = yd;
        s_ap.turn_here = 0;
        pca_log("TRACK approach retry %d: slide %d, %d from the point", s_ap.retry, s_ap.slide, (int)d);
        return;
    }
    if (!s_ap.face && ap->win && ap_yaw_diff(f) > ap->win && ap_spot_within(f, TRK_AP_SPOT_EXTRA, 40.0f)) {
        /* on the spot but facing away: turn in place, then decide */
        s_ap.face = 1;
        s_ap.slide = 0;
        s_ap.start = f->ticks;
        s_ap.progress = f->ticks;
        s_ap.best_yaw = yd;
        pca_log("TRACK approach: turning on the spot");
        return;
    }
    ap_verdict(f);
}

/* One frame of the approach: push until in position, entered or stalled. */
static void approach_update(const PCAFrame* f) {
    const TrkApproach* ap = &s_ap.ap;
    Uint32 limit = ap->mode == TRK_AP_DOOR ? TRK_AP_DOOR_MS : TRK_AP_SHORT_MS;
    float tx, tz, d;
    int yd, mag;
    s16 yaw;

    if (!s_ap.active) {
        return;
    }
    if (pca_nav_active()) {
        s_ap.active = 0; /* a new walk owns the stick now */
        s_ap.owned = 0;
        return;
    }
    if (f->fading || f->msg_open || f->menu_open) {
        ap_stop(0, "entered or talking"); /* the game speaks from here */
        return;
    }
    if (!f->player || !f->player_free || pca_pad_user_stick() || pca_pad_user_pressed()) {
        ap_stop(0, "interrupted");
        return;
    }
    if (ap_in_position(f, 0)) {
        if (ap->mode == TRK_AP_DOOR && !(ap->flags & TRK_APF_NEED_A) &&
            (Uint32)(f->ticks - s_ap.start) < limit) {
            /* walk-in door: keep walking until the scene changes */
        } else {
            ap_stop(1, "in position");
            return;
        }
    }

    /* progress: toward the probe target / door point / box centre, or turning */
    tx = ap->px;
    tz = ap->pz;
    d = sqrtf((tx - f->px) * (tx - f->px) + (tz - f->pz) * (tz - f->pz));
    yd = ap->win ? ap_yaw_diff(f) : 0;
    if (d < s_ap.best_d - 0.5f || yd < s_ap.best_yaw - 0x100) {
        if (d < s_ap.best_d) s_ap.best_d = d;
        if (yd < s_ap.best_yaw) s_ap.best_yaw = yd;
        s_ap.progress = f->ticks;
    }
    if ((Uint32)(f->ticks - s_ap.start) > limit || (Uint32)(f->ticks - s_ap.progress) > TRK_AP_STALL_MS ||
        (s_ap.slide && d > s_ap.slide_d + 8.0f)) {
        /* (a slide carrying the player away from the point ends at once) */
        ap_stalled(f, d, yd);
        return;
    }

    mag = ap->mode == TRK_AP_DOOR ? 44 : ap->mode == TRK_AP_PROBE ? 30 : 22;
    if (ap_spot_mode(ap)) {
        /* a spot plus a facing: walk onto the spot from any side first (a
         * door point north-west of the stop could never be reached with the
         * push held inside a north-east window), then turn in place */
        int in_area = ap_spot_ok(f, 0);
        if (s_ap.face) {
            /* on the spot (game's radius) but facing away: turn, then decide */
            if (!ap->win || ap_yaw_diff(f) <= ap->win) {
                ap_verdict(f);
                return;
            }
            in_area = 1;
        }
        if (!in_area && ap_spot_ok(f, 1) &&
            (s_ap.turn_here || (Uint32)(f->ticks - s_ap.progress) > TRK_AP_STALL_MS / 2)) {
            in_area = 1; /* blocked just inside the game's own limit: turn here */
            s_ap.turn_here = 1;
        }
        if (!in_area) {
            ap_stick(f, (s16)(yaw_to(f, tx, tz) + s_ap.slide), mag);
            return;
        }
        if (ap->win && ap_yaw_diff(f) > ap->win) {
            /* stick more than 90 degrees off the facing: the player turns
             * without walking (as nav turns) */
            int dy = (s16)((s16)ap->yaw - f->yaw);
            ap_stick(f, (s16)(f->yaw + (dy > 0 ? TRK_TURN_AHEAD : -TRK_TURN_AHEAD)), TRK_STICK_FULL);
            return;
        }
        if (ap->mode == TRK_AP_BOX || (ap->flags & TRK_APF_NEED_A)) {
            /* turned while blocked at the edge: hold still, the stall check
             * then confirms against the game's own limits */
            ap_stick(f, f->yaw, 0);
            return;
        }
        /* walk-in door, on the spot and facing it: keep walking in */
    }
    yaw = yaw_to(f, tx, tz);
    if (ap->win) {
        int dy = (s16)(yaw - (s16)ap->yaw);
        if (dy > ap->win) {
            yaw = (s16)(ap->yaw + ap->win);
        } else if (dy < -(int)ap->win) {
            yaw = (s16)(ap->yaw - ap->win);
        }
    }
    ap_stick(f, yaw, mag);
}

/* "Can't walk now" with the reason and the way out. */
static void say_cant_walk(const PCAFrame* f) {
    const PCKeybindings* kb = &g_pc_keybindings;
    int mi = f->main_index;

    if (f->msg_open || mi == mPlayer_INDEX_TALK) {
        pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "Can't walk now: conversation open, press %s or %s", bind_name(kb->a),
                 bind_name(kb->b));
    } else if (f->menu_open) {
        pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "Can't walk now: a menu is open, %s closes it", bind_name(kb->b));
    } else if (f->paused) {
        pca_say("Can't walk now: the game is paused", PCA_F_INTERRUPT | PCA_F_USER);
    } else if (f->fading) {
        pca_say("Can't walk now: changing place", PCA_F_INTERRUPT | PCA_F_USER);
    } else if (mi == mPlayer_INDEX_SITDOWN || mi == mPlayer_INDEX_SITDOWN_WAIT) {
        pca_say("Can't walk now: you are sitting. Move to stand up", PCA_F_INTERRUPT | PCA_F_USER);
    } else if (mi >= mPlayer_INDEX_LIE_BED && mi <= mPlayer_INDEX_STANDUP_BED) {
        pca_say("Can't walk now: you are in bed. Move to get up", PCA_F_INTERRUPT | PCA_F_USER);
    } else if (mi >= mPlayer_INDEX_READY_ROD && mi <= mPlayer_INDEX_PUTAWAY_ROD) {
        pca_say("Can't walk now: you are fishing", PCA_F_INTERRUPT | PCA_F_USER);
    } else {
        pca_say("Can't walk now: wait for the current action to finish", PCA_F_INTERRUPT | PCA_F_USER);
    }
    pca_log("TRACK can't walk: msg=%d menu=%d paused=%d fading=%d main=%d", f->msg_open, f->menu_open, f->paused,
            f->fading, mi);
}

/* who: the character's plain name when the target is a character (followed
 * if it moves or shows up), else NULL. oflags: the object's TRK_OF_*.
 * face_yaw >= 0: walk onto (gx, gz) and turn to that facing (adjacent unused). */
static int start_walk(const PCAFrame* f, int gx, int gz, int adjacent, const char* label, u32 key, int cat,
                      const TrkApproach* ap, const char* who, int oflags, int face_yaw) {
    int ok;

    if (!f->player_free && !pca_nav_active()) {
        say_cant_walk(f);
        return 0;
    }
    ap_stop(0, "new walk");
    if (face_yaw >= 0) {
        ok = pca_nav_walk_to_facing(gx, gz, (s16)face_yaw, label);
        adjacent = 0;
    } else {
        ok = pca_nav_walk_to(gx, gz, adjacent, label);
    }
    if (!ok) {
        pca_log("TRACK walk to %s (%d,%d) failed", label, gx, gz);
        return 0; /* nav already said why */
    }
    s_walking = 1;
    s_walk_key = key;
    s_walk_start = f->ticks;
    s_walk_gx = gx;
    s_walk_gz = gz;
    s_walk_adj = adjacent;
    s_walk_face = face_yaw >= 0;
    s_walk_talk = 0;
    snprintf(s_walk_label, sizeof(s_walk_label), "%s", label ? label : "");
    if (ap) {
        s_walk_ap = *ap;
    } else {
        memset(&s_walk_ap, 0, sizeof(s_walk_ap));
    }
    s_walk_follow = who != NULL && who[0];
    s_walk_live = (oflags & TRK_OF_LIVE) != 0;
    s_walk_out = (oflags & TRK_OF_OUT) != 0;
    s_walk_tries = 0;
    s_walk_replans = 0;
    s_walk_replan_at = f->ticks;
    snprintf(s_walk_who, sizeof(s_walk_who), "%s", s_walk_follow ? who : "");
    tb_start(key, cat, f->ticks);
    pca_log("TRACK walking to %s (%d,%d) adjacent=%d approach=%d follow=%d live=%d", label, gx, gz, adjacent,
            s_walk_ap.mode, s_walk_follow, s_walk_live);
    return 1;
}

/* Re-plans the walk to character actor a (it moved, or it just came into
 * sight). Nav speaks "Walking to <name>, N steps" for a route longer than
 * quiet_len (-1: always). */
static int follow_replan(const PCAFrame* f, ACTOR* a, const char* why, int quiet_len) {
    int ux = w2u(a->world.position.x), uz = w2u(a->world.position.z);

    pca_log("TRACK follow %s (%s): (%d,%d) -> (%d,%d)", s_walk_who, why, s_walk_gx, s_walk_gz, ux, uz);
    if (!pca_nav_walk_to_quiet(ux, uz, 1, s_walk_who, quiet_len)) {
        s_walking = 0; /* nav said why */
        if (s_tb_key == s_walk_key) {
            s_tb_key = 0;
        }
        return 0;
    }
    s_walking = 1;
    s_walk_gx = ux;
    s_walk_gz = uz;
    s_walk_adj = 1;
    s_walk_live = 1;
    s_walk_out = 0;
    memset(&s_walk_ap, 0, sizeof(s_walk_ap)); /* the person, not their door */
    snprintf(s_walk_label, sizeof(s_walk_label), "%s", s_walk_who);
    s_walk_start = f->ticks;
    s_walk_replan_at = f->ticks;
    s_walk_replans++;
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Casting spot for a fish shadow                                            */
/* ------------------------------------------------------------------------- */

/* The cast lands 100 units ahead of the player (m_player_main_ready_rod.c_inc
 * :69-77). A fish flees from a bobber splashing down within 22 units (17 for
 * the two smallest sizes) and notices one within 40 to 60 units in front of
 * its nose (ac_gyo_test.c:323-338); river fish face upstream. So End on a
 * shadow walks to where a cast lands about 30 units in front of it. */
#define TRK_CAST_REACH 100.0f
#define TRK_CAST_AIM   32.0f
#define TRK_CAST_FAR   40.0f
#define TRK_CAST_RANGE 5      /* stand units searched around the shadow */
/* Where the walk really ends: nav's last turn stops within 1400 of the
 * facing, which moves the landing up to 13 units sideways, and the walk
 * stops a few units off the unit centre (4, up to 10 when it stalls). */
#define TRK_CAST_YAW_ERR 0x500
#define TRK_CAST_POS_ERR 8.0f

static struct {
    int valid;
    u32 key;          /* the fish entry walked to */
    int sx, sz;       /* stand unit */
} s_fish_plan;

/* The live fish of a tracker key (slot and size must still match), or NULL. */
static aGYO_CTRL_ACTOR* fish_for_key(const PCAFrame* f, u32 key) {
    GAME_PLAY* play = (GAME_PLAY*)f->play;
    int slot = (int)((key & 0x0FFFFFFFu) >> 8);
    aGYO_CTRL_ACTOR* fc;
    ACTOR* c;

    if ((key >> 28) != TRK_K_FISH || play == NULL || slot >= aGYO_MAX_GYOEI) {
        return NULL;
    }
    c = Actor_info_name_search(&play->actor_info, mAc_PROFILE_GYOEI, ACTOR_PART_CONTROL);
    if (c == NULL || c->ct_proc != NULL || c->mv_proc == NULL) {
        return NULL;
    }
    fc = &((GYOEI_ACTOR*)c)->ctrl[slot];
    if (fc->exist != TRUE || ((u32)fc->size_type & 0xFFu) != (key & 0xFFu)) {
        return NULL;
    }
    return fc;
}

static float fish_scare_dist(const aGYO_CTRL_ACTOR* fc) {
    return (fc->size_type == aGYO_SIZE_XXS || fc->size_type == aGYO_SIZE_XS) ? 17.0f : 22.0f;
}

/* Where the cast lands from world (px, pz) facing yaw. */
static void cast_point(float px, float pz, s16 yaw, float* lx, float* lz) {
    float r = (float)yaw * (2.0f * TRK_PI / 65536.0f);

    *lx = px + TRK_CAST_REACH * sinf(r);
    *lz = pz + TRK_CAST_REACH * cosf(r);
}

/* PCA_CAST_* for a cast from world (x, z), standing at height y, facing yaw:
 * the mech module's copy of the game's water test and fish notice test, so
 * the spot End picks and the cast lines heard there agree. */
static int cast_check(float x, float y, float z, s16 yaw) {
    int x0, z0, x1, z1;
    float lx, lz;

    cast_point(x, z, yaw, &lx, &lz);
    /* the landing point and its 10-unit probes inside the field */
    if (!pca_world_field_bounds(&x0, &z0, &x1, &z1) || lx < 10.0f || lz < 10.0f || w2u(lx + 10.0f) > x1 ||
        w2u(lz + 10.0f) > z1) {
        return PCA_CAST_DRY;
    }
    return pca_mech_cast_predict(x, y, z, yaw, NULL, 0);
}

/* Does the cast from world (cx, cz) facing yaw still land in water, clear
 * of the fish at (fx, fz) by min_d and scaring no other shadow, from every
 * point and facing the arrival may really end at (TRK_CAST_POS_ERR on each
 * axis, TRK_CAST_YAW_ERR either way)? A spot that passes only from the exact
 * centre often fails on arrival (pt4 f2: five dry arrivals, two too close). */
static int cast_robust(float cx, float cy, float cz, s16 yaw, float fx, float fz, float min_d) {
    static const s8 off[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };

    for (int i = 0; i < 6; i++) {
        float px = cx + off[i][0] * TRK_CAST_POS_ERR, pz = cz + off[i][1] * TRK_CAST_POS_ERR;
        s16 y = (s16)(yaw + off[i][2] * TRK_CAST_YAW_ERR);
        float lx, lz;
        int code;

        cast_point(px, pz, y, &lx, &lz);
        if ((lx - fx) * (lx - fx) + (lz - fz) * (lz - fz) < min_d * min_d) {
            return 0;
        }
        code = cast_check(px, cy, pz, y);
        if (code == PCA_CAST_DRY || code == PCA_CAST_NONE || code == PCA_CAST_SCARE) {
            return 0;
        }
    }
    return 1;
}

/* A unit to stand on and one of the 8 facings from which the cast lands in
 * the water about TRK_CAST_AIM in front of the fish's nose, reachable on foot
 * and robust to where the walk really stops (cast_robust), preferring a cast
 * a shadow would notice (mech's test, per species), the fish facing the
 * landing point, the aimed distance, a short walk, then a straight facing.
 * A spot on the player's own side beats one behind a long way round (a
 * 57-step walk over the bridge for a fish 3 tiles off: it is gone on
 * arrival). 0 when none (a fish far out at sea). */
static int fish_plan_spot(const PCAFrame* f, const aGYO_CTRL_ACTOR* fc, int* sx, int* sz, u16* syaw) {
    const ACTOR* fa = &fc->tools_class.actor_class;
    float fx = fa->world.position.x, fz = fa->world.position.z;
    float near_d = fish_scare_dist(fc) + 6.0f; /* aimed outside the splash radius with room to spare */
    float best[2] = { 1e9f, 1e9f };            /* [0] a direct walk, [1] a long way round */
    int bx[2] = { 0, 0 }, bz[2] = { 0, 0 }, found[2] = { 0, 0 };
    u16 byaw[2] = { 0, 0 };
    int cux = w2u(fx), cuz = w2u(fz), t;

    for (int dz = -TRK_CAST_RANGE; dz <= TRK_CAST_RANGE; dz++) {
        for (int dx = -TRK_CAST_RANGE; dx <= TRK_CAST_RANGE; dx++) {
            int x = cux + dx, z = cuz + dz, walk, straight, tier;
            xyz_t c;
            float gy;

            if (!pca_world_unit_walkable(x, z) || (walk = pca_nav_path_distance(x, z)) < 0) {
                continue;
            }
            straight = abs(x - f->ux) > abs(z - f->uz) ? abs(x - f->ux) : abs(z - f->uz);
            tier = walk > 2 * straight + 8;
            c.x = x * 40.0f + 20.0f;
            c.y = 0.0f;
            c.z = z * 40.0f + 20.0f;
            gy = mCoBG_GetBgY_OnlyCenter_FromWpos2(c, 0.0f);
            for (int k = 0; k < 8; k++) {
                s16 yaw = (s16)(k * 0x2000);
                float lx, lz, ddx, ddz, d, score;
                s16 to_landing;
                int nose, code;

                cast_point(c.x, c.z, yaw, &lx, &lz);
                ddx = lx - fx;
                ddz = lz - fz;
                d = sqrtf(ddx * ddx + ddz * ddz);
                if (d < near_d || d > TRK_CAST_FAR) {
                    continue;
                }
                /* off the fish's nose, in 256ths of a turn */
                to_landing = (s16)(int)(atan2f(ddx, ddz) * (32768.0f / TRK_PI));
                nose = abs((s16)(to_landing - fa->shape_info.rotation.y)) >> 8;
                score = (float)nose * 2.0f + fabsf(d - TRK_CAST_AIM) + (float)walk * 0.5f + ((k & 1) ? 4.0f : 0.0f);
                if (score - 100.0f >= best[tier]) {
                    continue; /* can't win even if noticed */
                }
                code = cast_check(c.x, gy, c.z, yaw);
                if (code == PCA_CAST_SEEN) {
                    score -= 100.0f; /* a shadow would notice it from here */
                } else if (code != PCA_CAST_WATER && code != PCA_CAST_UNSEEN) {
                    continue; /* dry, or the splash scares another shadow */
                }
                if (score >= best[tier] || !cast_robust(c.x, gy, c.z, yaw, fx, fz, fish_scare_dist(fc) + 2.0f)) {
                    continue;
                }
                best[tier] = score;
                bx[tier] = x;
                bz[tier] = z;
                byaw[tier] = (u16)yaw;
                found[tier] = 1;
            }
        }
    }
    t = found[0] ? 0 : 1;
    if (!found[t]) {
        return 0;
    }
    *sx = bx[t];
    *sz = bz[t];
    *syaw = byaw[t];
    return 1;
}

/* After the walk to a fish: where the cast lands from here, against the live
 * fish (it may have swum on). */
static void fish_arrival(const PCAFrame* f) {
    const PCKeybindings* kb = &g_pc_keybindings;
    aGYO_CTRL_ACTOR* fc = fish_for_key(f, s_walk_key);
    Private_c* pr = Common_Get(now_private);
    int planned = s_fish_plan.valid && s_fish_plan.key == s_walk_key;
    int rod = pr != NULL && (pr->equipment == ITM_ROD || pr->equipment == ITM_GOLDEN_ROD);
    float lx, lz, dx, dz, d;
    char act[96];
    int code;

    s_fish_plan.valid = 0;
    if (planned && (f->ux != s_fish_plan.sx || f->uz != s_fish_plan.sz)) {
        return; /* stopped on the way */
    }
    if (fc == NULL) {
        pca_say("The fish swam away", 0);
        return;
    }
    cast_point(f->px, f->pz, f->yaw, &lx, &lz);
    dx = lx - fc->tools_class.actor_class.world.position.x;
    dz = lz - fc->tools_class.actor_class.world.position.z;
    d = sqrtf(dx * dx + dz * dz);
    if (!planned && d > 3.0f * TRK_CAST_REACH) {
        return; /* stopped far from it */
    }
    if (rod) {
        snprintf(act, sizeof(act), "Press %s to cast", bind_name(kb->a));
    } else {
        snprintf(act, sizeof(act), "Equip the fishing rod, then press %s to cast", bind_name(kb->a));
    }
    code = cast_check(f->px, f->py, f->pz, f->yaw);
    pca_log("TRACK fish arrival: landing %d from the fish, planned=%d cast=%d", (int)d, planned, code);
    if (code == PCA_CAST_DRY || code == PCA_CAST_NONE) {
        pca_say(planned ? "The cast would miss the water now. Press End again" : "No water where the cast would land",
                0);
    } else if (d < fish_scare_dist(fc) + 2.0f || code == PCA_CAST_SCARE) {
        pca_say("Too close to cast: the bobber would land on the fish. Step back one tile", 0);
    } else if (d > 45.0f && code != PCA_CAST_SEEN) {
        /* (a shadow that would notice the bobber is fine at any distance:
         * species with a wide notice range, pt4 f2 caught one at 47) */
        pca_say(planned ? "The fish moved. Press End again for a new spot"
                        : "The fish is out of casting range from here",
                0);
    } else if (pca_verbosity() >= 1) {
        pca_sayf(0, "Facing %s. %s", yaw_compass((u16)f->yaw), act);
    } else {
        pca_say(act, 0);
    }
}

/* The insect of a tracker bug key: 1 and *out when it is still there and
 * not fleeing, 0 when it left, -1 for keys this can't check (ants and
 * cockroaches are BG actors). */
static int bug_for_key(const PCAFrame* f, u32 key, aINS_INSECT_ACTOR** out) {
    GAME_PLAY* play = (GAME_PLAY*)f->play;
    u32 v = key & 0x0FFFFFFFu;
    int slot = (int)(v >> 8);
    ACTOR* c;

    if ((key >> 28) != TRK_K_BUG || play == NULL || (v & 0x30000u) != 0 || slot >= aINS_ACTOR_NUM) {
        return -1;
    }
    c = Actor_info_name_search(&play->actor_info, mAc_PROFILE_INSECT, ACTOR_PART_CONTROL);
    if (c != NULL && c->ct_proc == NULL && c->mv_proc != NULL) {
        aINS_INSECT_ACTOR* ins = &((aINS_CTRL_ACTOR*)c)->insect_actor[slot];
        if (ins->exist_flag == TRUE && ((u32)ins->type & 0xFFu) == (v & 0xFFu) && !ins->insect_flags.bit_1) {
            if (out != NULL) {
                *out = ins;
            }
            return 1;
        }
    }
    return 0;
}

/* After a walk to a bug: it may have flown off on the way. Returns 1 when
 * that was said (in place of nav's "Arrived", which pca_tracker_arrival_quiet
 * held back). */
static int bug_arrival(const PCAFrame* f) {
    aINS_INSECT_ACTOR* ins = NULL;
    char nm[TRK_NAME];
    int live = bug_for_key(f, s_walk_key, &ins);

    if (live < 0) {
        return 0;
    }
    if (live) {
        if (s_walk_face && pca_verbosity() >= 1) {
            /* two units out from a tree bug, the way to catch it from here.
             * Every step within three units adds to its stress whatever the
             * speed, standing still drains it (aINS_calc_patience, flees above
             * 90); the step in from here alone adds about 70, so a bug the
             * walk already stirred up needs a moment first */
            if (ins->patience > 15.0f) {
                pca_sayf(0, "It's nervous. Stand still a moment, then hold %s, creep one step, and release",
                         bind_name(g_pc_keybindings.a));
            } else {
                pca_sayf(0, "Hold %s, creep one step, then release", bind_name(g_pc_keybindings.a));
            }
            pca_log("TRACK bug arrival: patience %.0f", ins->patience);
        }
        return 0;
    }
    plain_name(s_walk_label, nm, sizeof(nm));
    pca_sayf(PCA_F_INTERRUPT, "%s flew away", nm[0] ? nm : "The bug");
    pca_log("TRACK arrive: bug %08X gone", (unsigned)s_walk_key);
    return 1;
}

static void go_selected(const PCAFrame* f) {
    char prefix[96];
    int idx;
    TrkObj* o = selection_for_use(f, prefix, sizeof(prefix), &idx);

    if (!o) {
        say_no_selection(prefix);
        return;
    }
    if ((s_walking && s_walk_key == o->key && pca_nav_active()) || s_ap.active) {
        int was_nav = pca_nav_active();
        pca_nav_cancel("Stopped"); /* speaks only when a walk was running */
        ap_stop(0, "cancelled");
        s_walking = 0;
        s_tb_key = 0;
        if (!was_nav) {
            pca_say("Stopped", PCA_F_INTERRUPT | PCA_F_USER);
        }
        return;
    }
    if (prefix[0]) {
        pca_say(prefix, PCA_F_INTERRUPT | PCA_F_USER);
    }
    if (o->cat == PCA_CAT_FISH) {
        /* a shadow far out in the water is still in reach of a cast */
        aGYO_CTRL_ACTOR* fc = fish_for_key(f, o->key);
        int sx, sz;
        u16 yaw;

        s_fish_plan.valid = 0;
        if (fc != NULL && fish_plan_spot(f, fc, &sx, &sz, &yaw)) {
            pca_log("TRACK casting spot for %s: (%d,%d) facing %04X", o->name, sx, sz, (unsigned)yaw);
            if (start_walk(f, sx, sz, 0, "casting spot", o->key, o->cat, NULL, NULL, o->oflags, yaw)) {
                s_fish_plan.valid = 1;
                s_fish_plan.key = o->key;
                s_fish_plan.sx = sx;
                s_fish_plan.sz = sz;
            }
            return;
        }
        pca_log("TRACK no casting spot for %s: walking next to it", o->name);
    }
    if (o->dist == -1) {
        pc_access_cue(PC_ACCESS_CUE_FAIL, 0.0f);
        pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "%s is not reachable on foot", o->name);
        return;
    }
    if (o->cat == PCA_CAT_VILLAGER || o->cat == PCA_CAT_SPECIAL_NPC) {
        char who[TRK_NAME], label[TRK_NAME + 24];
        const char* lab = o->name;

        who[0] = '\0';
        if (o->anm >= 1 && o->anm <= ANIMAL_NUM_MAX) {
            npc_name_id_cached(Save_Get(animals[o->anm - 1]).id.npc_id, who, sizeof(who));
        } else if ((o->key >> 28) == TRK_K_VILLAGER) {
            npc_name_id_cached((u16)(o->key & 0xFFFFu), who, sizeof(who)); /* live villager: key = npc id */
        }
        if (!who[0]) {
            char* cut;
            snprintf(who, sizeof(who), "%s", o->name);
            /* follow lines use the plain name, without add_obj's place suffix */
            if ((cut = strstr(who, ", on the island")) != NULL || (cut = strstr(who, ", in town")) != NULL) {
                *cut = '\0';
            }
        }
        /* an out-of-sight villager: say honestly where the walk goes */
        if (o->oflags & TRK_OF_LOST) {
            snprintf(label, sizeof(label), "%s's house", who);
            lab = label;
        } else if (o->oflags & TRK_OF_NEAR_HOME) {
            snprintf(label, sizeof(label), "%s's home acre", who);
            lab = label;
        } else if (o->oflags & TRK_OF_OUT) {
            snprintf(label, sizeof(label), "%s's last known spot", who);
            lab = label;
        }
        if (o->face) {
            /* a set spot in front of someone who stays put (Katrina's table):
             * no following, which would walk to her nearest side */
            if (start_walk(f, o->gx, o->gz, 0, lab, o->key, o->cat, &o->ap, NULL, o->oflags, (int)o->face_yaw)) {
                s_walk_talk = 1;
            }
            return;
        }
        start_walk(f, o->gx, o->gz, o->adjacent, lab, o->key, o->cat, &o->ap, who, o->oflags, -1);
        return;
    }
    if (o->cat == PCA_CAT_BUG) {
        char nm[TRK_NAME];
        aINS_INSECT_ACTOR* ins = NULL;

        plain_name(o->name, nm, sizeof(nm)); /* "Walking to Evening cicada", not its place too */
        if (o->face && bug_for_key(f, o->key, &ins) > 0) {
            /* a tree bug: every step taken near it adds to its stress, at any
             * speed (aINS_get_stress_sub, ac_insect_move.c_inc:117-150, from
             * 120 units in, ten times as much inside 40), so the route keeps
             * clear of the trunk and comes in only for the last tile */
            const ACTOR* ia = &ins->tools_actor.actor_class;

            pca_nav_avoid_next(ia->world.position.x, ia->world.position.z, 70.0f);
        }
        if (!start_walk(f, o->gx, o->gz, o->adjacent, nm, o->key, o->cat, &o->ap, NULL, o->oflags,
                        o->face ? (int)o->face_yaw : -1)) {
            pca_nav_avoid_next(0.0f, 0.0f, 0.0f); /* not taken by a walk: don't leave it for the next one */
        }
        return;
    }
    start_walk(f, o->gx, o->gz, o->adjacent, o->name, o->key, o->cat, &o->ap, NULL, o->oflags,
               o->face ? (int)o->face_yaw : -1);
}

/* ------------------------------------------------------------------------- */
/* Markers: actions                                                          */
/* ------------------------------------------------------------------------- */

static int marker_action(int slot, const PCAFrame* f) {
    int tap = pca_tap_count();
    char label[24], buf[256];
    int idx;

    snprintf(label, sizeof(label), "Marker %d", slot + 1);
    if (!tracker_usable(f) || !mFI_CheckFieldData()) {
        pca_say("Markers are not available here", PCA_F_INTERRUPT | PCA_F_USER);
        return 1;
    }
    ap_stop(0, "marker key");
    place_refresh(f);
    idx = mark_find(slot);

    if (tap >= 3) {
        if (s_mark_pending == slot) {
            s_mark_pending = -1;
        }
        if (idx >= 0) {
            memmove(&s_marks[idx], &s_marks[idx + 1], (size_t)(s_nmarks - idx - 1) * sizeof(s_marks[0]));
            s_nmarks--;
            marks_save();
            s_dirty = 1;
            pca_log("TRACK %s cleared", label);
        }
        pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "%s cleared", label);
        return 1;
    }

    if (tap == 2) {
        if (idx < 0) {
            TrkMark* m;
            if (s_nmarks >= TRK_MARK_MAX) {
                pca_say("Marker storage is full", PCA_F_INTERRUPT | PCA_F_USER);
                return 1;
            }
            m = &s_marks[s_nmarks++];
            snprintf(m->town, sizeof(m->town), "%s", s_place.town);
            m->land_id = s_place.land_id;
            m->player = (s16)s_place.player;
            m->scene = (s16)s_place.scene;
            m->field = s_place.field;
            m->slot = (s16)slot;
            m->ux = (s16)f->ux;
            m->uz = (s16)f->uz;
            marks_save();
            s_dirty = 1;
            pca_log("TRACK %s saved at (%d,%d) scene=%d", label, f->ux, f->uz, f->scene);
            pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "%s saved here", label);
        } else if (s_marks[idx].ux == f->ux && s_marks[idx].uz == f->uz) {
            pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "You are at %s", label);
        } else {
            /* wait briefly: a third tap clears instead */
            s_mark_pending = slot;
            s_mark_pending_at = f->ticks + TRK_MARK_WALK_MS;
        }
        return 1;
    }

    /* single tap: read */
    if (idx < 0) {
        if (pca_verbosity() >= 1) {
            pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "%s empty. Double tap %s to save this spot", label,
                     pca_action_key_name(PCA_ACT_MARK_1 + slot));
        } else {
            pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "%s empty", label);
        }
        return 1;
    } else {
        TrkObj tmp;
        char full[256];
        memset(&tmp, 0, sizeof(tmp));
        tmp.ux = tmp.gx = s_marks[idx].ux;
        tmp.uz = tmp.gz = s_marks[idx].uz;
        tmp.adjacent = 0;
        snprintf(tmp.name, sizeof(tmp.name), "%s", label);
        describe_full(f, &tmp, obj_path_dist(&tmp), full, sizeof(full));
        snprintf(buf, sizeof(buf), "%s", full);
        pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
        pca_set_context_text(buf);
    }
    return 1;
}

static void marker_pending_update(const PCAFrame* f) {
    char label[24];
    int slot, idx;

    if (s_mark_pending < 0 || (Sint32)(f->ticks - s_mark_pending_at) < 0) {
        return;
    }
    slot = s_mark_pending;
    s_mark_pending = -1;
    idx = mark_find(slot);
    if (idx < 0) {
        return;
    }
    snprintf(label, sizeof(label), "Marker %d", slot + 1);
    start_walk(f, s_marks[idx].ux, s_marks[idx].uz, 0, label, TRK_KEY(TRK_K_MARK, slot), PCA_CAT_MARK, NULL, NULL, 0,
               -1);
}

/* ------------------------------------------------------------------------- */
/* Target beacon and radar                                                   */
/* ------------------------------------------------------------------------- */

/* During a walk to a character: re-plan when it moved more than two tiles
 * from the goal (one when the player is close), or when it comes into sight
 * while the walk heads for its house or last known spot. */
static void follow_update(const PCAFrame* f) {
    ACTOR* a;
    int ux, uz, dg, dp;

    if (!s_walk_follow || !f->player_free || s_walk_replans >= TRK_FOLLOW_MAX ||
        (Uint32)(f->ticks - s_walk_replan_at) < TRK_FOLLOW_MS) {
        return;
    }
    a = npc_actor_for_key(f, s_walk_key);
    if (a == NULL) {
        return;
    }
    ux = w2u(a->world.position.x);
    uz = w2u(a->world.position.z);
    dg = abs(ux - s_walk_gx) > abs(uz - s_walk_gz) ? abs(ux - s_walk_gx) : abs(uz - s_walk_gz);
    dp = abs(ux - f->ux) > abs(uz - f->uz) ? abs(ux - f->ux) : abs(uz - f->uz);
    /* more than two tiles off (two once close: a one-tile drift is left to
     * the arrival check, so nav does not re-announce every step) */
    if (s_walk_live && !(dg > 2 || (dg >= 2 && dp <= 3))) {
        return;
    }
    if (pca_nav_path_distance(ux, uz) < 0) {
        /* across water or fenced off: a re-plan would fail and cancel the
         * walk, so keep the current one (the arrival check reports it) */
        s_walk_replan_at = f->ticks;
        pca_log("TRACK follow %s: (%d,%d) not reachable, keeping the walk", s_walk_who, ux, uz);
        return;
    }
    follow_replan(f, a, s_walk_live ? "moved" : "came into sight", -1);
}

/* How a walk to a character ends (arrive_character; nav asks first through
 * pca_tracker_arrival_quiet whether its "Arrived" stands). */
enum {
    TRK_ARR_NONE = 0, /* nothing to add (a door approach may follow) */
    TRK_ARR_TALK,     /* in talk range, facing them: "Press Space to talk" after "Arrived" */
    TRK_ARR_REPLAN,   /* walk on to them: they moved, just came into sight, or aren't faced yet */
    TRK_ARR_MOVED,    /* "X moved, 2 north" in place of "Arrived" */
    TRK_ARR_STEP,     /* "Step toward X" after "Arrived" */
    TRK_ARR_QUIET,    /* stopped well out of range, no line */
    TRK_ARR_GONE,     /* "X went home" / "X is out of sight" in place of "Arrived" */
    TRK_ARR_NOT_HERE, /* "X is not in sight here" after "Arrived" */
};

/* The end of the walk to a character: in talk range (the game's own test,
 * weight_of_talk_position: distance and facing), else follow again a few
 * times, else say where they went. *pa: the live actor, or NULL. */
static int char_outcome(const PCAFrame* f, ACTOR** pa, int log) {
    ACTOR* a = npc_actor_for_key(f, s_walk_key);
    float ax, az, d, range;
    int ux, uz, moved, yd, in_range;

    *pa = a;
    if (a == NULL) {
        if (s_walk_live) {
            return TRK_ARR_GONE;
        }
        if (s_walk_ap.mode != TRK_AP_NONE) {
            return TRK_ARR_NONE; /* at home: the door approach follows */
        }
        return s_walk_out ? TRK_ARR_NOT_HERE : TRK_ARR_NONE;
    }
    ax = a->world.position.x;
    az = a->world.position.z;
    d = sqrtf((ax - f->px) * (ax - f->px) + (az - f->pz) * (az - f->pz));
    range = a->talk_distance > 1.0f ? a->talk_distance : TRK_TALK_DIST;
    yd = abs((s16)(f->yaw - yaw_to(f, ax, az)));
    ux = w2u(ax);
    uz = w2u(az);
    moved = ux != s_walk_gx || uz != s_walk_gz;
    if (log) {
        pca_log("TRACK arrive at %s: dist=%d range=%d yaw off=%04X moved=%d", s_walk_who, (int)d, (int)range, yd,
                moved);
    }
    /* small margin only: a gyroid's talk_distance is 43 (ac_haniwa.c), barely
     * more than one tile */
    in_range = d <= range - 2.0f;
    if (in_range && yd < TRK_TALK_YAW) {
        return TRK_ARR_TALK;
    }
    /* in_range here means not facing them: nav's re-plan turns the player */
    if (s_walk_tries < TRK_FOLLOW_TRIES && f->player_free && (moved || !s_walk_live || in_range)) {
        return TRK_ARR_REPLAN;
    }
    return moved ? TRK_ARR_MOVED : d < range + 40.0f ? TRK_ARR_STEP : TRK_ARR_QUIET;
}

/* The walk to a character ended (char_outcome). Returns 1 when handled. */
static int arrive_character(const PCAFrame* f) {
    ACTOR* a;
    int out = char_outcome(f, &a, 1);
    char off[64];

    switch (out) {
        case TRK_ARR_GONE: {
            int home = 0;
            if ((s_walk_key >> 28) == TRK_K_VILLAGER) {
                /* a villager who vanished on the way in is usually indoors now */
                for (int i = 0; i < ANIMAL_NUM_MAX; i++) {
                    Animal_c* an = Save_GetPointer(animals[i]);
                    if (TRK_KEY(TRK_K_VILLAGER, an->id.npc_id) == s_walk_key) {
                        mNPS_schedule_c* sc = mNPS_get_schedule_area(&an->id);
                        home = sc != NULL && (sc->current_type == mNPS_SCHED_IN_HOUSE ||
                                              sc->current_type == mNPS_SCHED_SLEEP);
                        break;
                    }
                }
            }
            pca_sayf(PCA_F_INTERRUPT, "%s %s", s_walk_who, home ? "went home" : "is out of sight");
            pca_log("TRACK arrive: %s out of sight (home=%d)", s_walk_who, home);
            return 1;
        }
        case TRK_ARR_NOT_HERE:
            pca_sayf(0, "%s is not in sight here", s_walk_who);
            pca_log("TRACK arrive: %s not in sight", s_walk_who);
            return 1;
        case TRK_ARR_TALK:
            if (pca_verbosity() >= 1) {
                pca_say("Press Space to talk", 0); /* queued after nav's "Arrived" */
            }
            return 1;
        case TRK_ARR_REPLAN:
            /* nav kept its "Arrived" back; a re-plan of a step or two starts
             * quietly, so only the real arrival is heard */
            s_walk_tries++;
            follow_replan(f, a, "arrived out of range", 2);
            return 1;
        case TRK_ARR_MOVED:
        case TRK_ARR_STEP:
            offset_text(w2u(a->world.position.x) - f->ux, w2u(a->world.position.z) - f->uz, off, sizeof(off));
            if (out == TRK_ARR_MOVED) {
                pca_sayf(PCA_F_INTERRUPT, "%s moved, %s", s_walk_who, off); /* in place of nav's "Arrived" */
            } else {
                pca_sayf(0, "Step toward %s, %s", s_walk_who, off); /* stopped just out of talk range */
            }
            return 1;
        case TRK_ARR_QUIET:
            return 1;
        default:
            return 0;
    }
}

/* Nav asks this right before "Arrived": 1 when this module says what
 * happened instead, this same frame or as soon as walk_update takes the end
 * of the walk (the bug flew off, the character moved or is walked to again,
 * went out of sight). Two interrupting lines in one frame would cut nav's
 * off unheard. Mirrors walk_update's tests. */
int pca_tracker_arrival_quiet(void) {
    const PCAFrame* f = &g_pca;
    ACTOR* a;
    int dx, dz, near, out;

    if (!s_walking || !f->player_free || f->fading || pca_pad_user_stick()) {
        return 0;
    }
    /* this walk's goal (not some other module's walk that ended) */
    dx = abs(f->ux - s_walk_gx);
    dz = abs(f->uz - s_walk_gz);
    near = s_walk_adj ? (dx <= 1 && dz <= 1 && (dx | dz) != 0) : (dx == 0 && dz == 0);
    if (!near) {
        return 0;
    }
    if ((s_walk_key >> 28) == TRK_K_BUG) {
        return bug_for_key(f, s_walk_key, NULL) == 0;
    }
    if (!s_walk_follow) {
        return 0;
    }
    out = char_outcome(f, &a, 0);
    return out == TRK_ARR_REPLAN || out == TRK_ARR_MOVED || out == TRK_ARR_GONE;
}

static void walk_update(const PCAFrame* f) {
    int dx, dz, near;
    TrkObj* o;

    if (!s_walking) {
        return;
    }
    if (pca_nav_active()) {
        follow_update(f);
        return;
    }
    if (f->ticks - s_walk_start < 300) {
        return;
    }
    s_walking = 0;
    if (!f->player_free || f->fading || pca_pad_user_stick()) {
        if (s_tb_key == s_walk_key) {
            s_tb_key = 0;
        }
        return;
    }
    /* only after a real arrival: on the goal, or next to it for adjacent walks
     * (a walk stopped with Backspace, which nav takes, or stuck ends elsewhere) */
    dx = abs(f->ux - s_walk_gx);
    dz = abs(f->uz - s_walk_gz);
    near = s_walk_adj ? (dx <= 1 && dz <= 1 && (dx | dz) != 0) : (dx == 0 && dz == 0);
    if (s_walk_follow && near && arrive_character(f)) {
        if (!s_walking && s_tb_key == s_walk_key) {
            s_tb_key = 0; /* done; a re-plan (s_walking again) keeps the beacon */
        }
        return;
    }
    if (s_tb_key == s_walk_key) {
        s_tb_key = 0; /* arrived or stopped: nav gives its own cue */
    }
    if ((s_walk_key >> 28) == TRK_K_FISH) {
        fish_arrival(f); /* where the cast lands from here */
        return;
    }
    if ((s_walk_key >> 28) == TRK_K_BUG) {
        bug_arrival(f); /* flew off on the way? */
        return;
    }
    if (s_walk_talk) {
        s_walk_talk = 0;
        if (near && pca_verbosity() >= 1) {
            pca_say("Press Space to talk", 0); /* queued after nav's "Arrived" */
        }
        return;
    }
    if (s_walk_ap.mode == TRK_AP_NONE) {
        return;
    }
    if (!near) {
        pca_log("TRACK walk ended at (%d,%d), goal (%d,%d): no approach", f->ux, f->uz, s_walk_gx, s_walk_gz);
        return;
    }
    /* door points follow the loaded actor: take the latest scan's approach */
    o = find_obj_key(s_walk_key);
    if (o != NULL && o->ap.mode == s_walk_ap.mode) {
        s_walk_ap = o->ap;
    }
    ap_start(f, &s_walk_ap);
}

static void target_beacon_update(const PCAFrame* f) {
    int walking = s_walking && s_walk_key == s_tb_key;
    TrkObj* o;

    if (!s_tb_key) {
        return;
    }
    if (!walking && (Sint32)(f->ticks - s_tb_until) >= 0) {
        s_tb_key = 0;
        return;
    }
    if (f->paused || f->menu_open || f->msg_open || f->fading || (Sint32)(f->ticks - s_tb_next) < 0) {
        return;
    }
    s_tb_next = f->ticks + TRK_TB_PERIOD_MS;
    o = find_obj_cat_key(s_tb_cat, s_tb_key);
    if (o) {
        ping_unit(f, o->cat, o->ux, o->uz);
    }
}

static int radar_cat_ok(int cat, int indoors) {
    switch (cat) {
        case PCA_CAT_VILLAGER:
        case PCA_CAT_SPECIAL_NPC:
        case PCA_CAT_BUILDING:
        case PCA_CAT_ITEM:
        case PCA_CAT_ROCK:
        case PCA_CAT_BURIED:
        case PCA_CAT_SIGN:
        case PCA_CAT_BUG:
        case PCA_CAT_FISH:
        case PCA_CAT_DANGER:
        case PCA_CAT_POI:
        case PCA_CAT_MARK:
            return 1;
        case PCA_CAT_FURNITURE:
            return indoors;
        default:
            return 0;
    }
}

static void radar_update(const PCAFrame* f) {
    struct {
        int i;
        float d2;
    } best[TRK_RADAR_COUNT];
    int nbest = 0;
    const float r2 = TRK_RADAR_RANGE * TRK_RADAR_RANGE;

    if (!g_pc_settings.access_beacons) {
        s_nping = 0;
        return;
    }
    /* fire staggered pings that are due */
    for (int i = 0; i < s_nping;) {
        if ((Sint32)(f->ticks - s_ping[i].at) >= 0) {
            ping_unit(f, s_ping[i].cat, s_ping[i].ux, s_ping[i].uz);
            memmove(&s_ping[i], &s_ping[i + 1], (size_t)(s_nping - i - 1) * sizeof(s_ping[0]));
            s_nping--;
        } else {
            i++;
        }
    }
    if (f->paused || f->menu_open || f->msg_open || f->fading || s_tb_key || s_nping > 0) {
        return;
    }
    if ((Sint32)(f->ticks - s_radar_next) < 0) {
        return;
    }
    s_radar_next = f->ticks + TRK_RADAR_MS;

    /* nearest notable objects within range */
    for (int i = 0; i < s_nobj; i++) {
        const TrkObj* o = &s_obj[i];
        float dx, dz, d2;
        int j;

        if (!radar_cat_ok(o->cat, f->indoors)) {
            continue;
        }
        dx = (o->ux * 40.0f + 20.0f - f->px) / 40.0f;
        dz = (o->uz * 40.0f + 20.0f - f->pz) / 40.0f;
        d2 = dx * dx + dz * dz;
        if (d2 > r2) {
            continue;
        }
        if (nbest == TRK_RADAR_COUNT && d2 >= best[nbest - 1].d2) {
            continue;
        }
        if (nbest < TRK_RADAR_COUNT) {
            nbest++;
        }
        for (j = nbest - 1; j > 0 && best[j - 1].d2 > d2; j--) {
            best[j] = best[j - 1];
        }
        best[j].i = i;
        best[j].d2 = d2;
    }
    for (int k = 0; k < nbest; k++) {
        const TrkObj* o = &s_obj[best[k].i];
        s_ping[k].cat = o->cat;
        s_ping[k].ux = o->ux;
        s_ping[k].uz = o->uz;
        s_ping[k].at = f->ticks + (Uint32)(k * TRK_RADAR_GAP_MS);
    }
    s_nping = nbest;
}

/* ------------------------------------------------------------------------- */
/* Module entry points                                                       */
/* ------------------------------------------------------------------------- */

/* Forget everything tied to the current scene (selection category is kept). */
static void reset_scene_state(void) {
    ap_stop(0, "scene change");
    memset(&s_walk_ap, 0, sizeof(s_walk_ap));
    s_nobj = 0;
    s_nstruct = 0;
    s_nwarp = 0;
    s_valid = 0;
    s_dirty = 1;
    memset(s_cat_first, 0, sizeof(s_cat_first));
    memset(s_cat_count, 0, sizeof(s_cat_count));
    memset(s_sel_key, 0, sizeof(s_sel_key));
    memset(s_sel_idx, 0, sizeof(s_sel_idx));
    memset(s_sel_name, 0, sizeof(s_sel_name));
    s_intro_presel = 0; /* selections are gone: choose a house again if still choosing */
    cache_clear();
    s_walking = 0;
    s_walk_key = 0;
    s_walk_label[0] = '\0';
    s_walk_follow = 0;
    s_walk_live = 0;
    s_walk_out = 0;
    s_walk_tries = 0;
    s_walk_replans = 0;
    s_walk_who[0] = '\0';
    s_tb_key = 0;
    s_nping = 0;
    s_radar_next = 0;
    s_mark_pending = -1;
    s_place.valid = 0;
    s_water.valid = 0;
    s_fish_plan.valid = 0;
}

/* Free roam in a play scene with nothing on top (where Backspace and F1 are
 * about walking, not a menu or conversation). */
static int tracker_free_context(const PCAFrame* f) {
    return f->game_class == PCA_GAME_PLAY && f->play && f->player && !f->menu_open && !f->msg_open && !f->paused &&
           !f->title_demo;
}

/* F1 while lining up after a walk (tap 1 only; nav answers during the walk).
 * During the intro's house choice F1 once is the scenes module's explanation;
 * F1 twice says how the tracker finds the houses (three times: all keys). */
static int tracker_help(const PCAFrame* f, int tap) {
    /* s_intro_houses is from the last scan (up to 0.5 s old, or a scene ago
     * while fading): confirm the choice is still running */
    if (tap == 2 && s_intro_houses && !s_ap.active && tracker_free_context(f) && !f->indoors &&
        intro_choosing_house(f)) {
        pca_say("The houses are in the object tracker under Buildings and doors, and each says if it is free. Page Up "
                "and Page Down choose one, Home says where it is, End walks to its door and lines you up, then press "
                "Space to look inside. F1 three times: all tracker keys.", PCA_F_INTERRUPT | PCA_F_USER);
        pca_log("TRACK help: intro houses");
        return 1;
    }
    if (tap != 1 || !s_ap.active || !tracker_free_context(f)) {
        return 0;
    }
    pca_sayf(PCA_F_INTERRUPT | PCA_F_USER,
             "Lining up with %s. Backspace, a movement key or Space stops. F1 twice: tracker and toggle keys.",
             s_walk_label[0] ? s_walk_label : "the target");
    pca_log("TRACK help: approach");
    return 1;
}

/* Backspace when nav is not walking (nav claims it only during a walk): stop
 * the post-walk push or a marker walk about to start, else "Not walking". */
static int tracker_cancel(const PCAFrame* f) {
    if (s_ap.active || s_mark_pending >= 0) {
        ap_stop(0, "Backspace");
        s_mark_pending = -1;
        s_walking = 0;
        s_tb_key = 0;
        pca_say("Stopped", PCA_F_INTERRUPT | PCA_F_USER);
        return 1;
    }
    if (!tracker_free_context(f)) {
        return 0; /* not ours in menus and conversations: stay silent */
    }
    pca_say("Not walking", PCA_F_INTERRUPT | PCA_F_USER);
    return 1;
}

void pca_tracker_init(void) {
    for (int c = 0; c < PCA_CAT_COUNT; c++) {
        s_cat_rank[c] = -1;
        s_log_count[c] = 0;
    }
    for (int r = 0; r < TRK_NUM_ORDER; r++) {
        s_cat_rank[(int)s_cat_order[r]] = r;
    }
    reset_scene_state();
    s_sel_cat = -1;
    s_sort_alpha = 0;
    marks_load();
    pca_register_help(tracker_help);
}

void pca_tracker_invalidate(void) {
    s_dirty = 1;
}

int pca_tracker_lining_up(void) {
    return s_ap.active || (s_walking && s_walk_ap.mode != TRK_AP_NONE && !pca_nav_active());
}

void pca_tracker_update(const PCAFrame* f) {
    if (f->game_class != PCA_GAME_PLAY || !f->play || f->nes_active) {
        /* includes the NES emulator, where no stick override may stay (G13) */
        if (s_valid || s_nobj || s_ap.active || s_ap.owned || s_walking) {
            if (f->game_class == PCA_GAME_FAMICOM || f->nes_active) {
                pca_log("TRACK reset: NES game");
            }
            reset_scene_state();
        }
        return;
    }
    if (f->game_changed) {
        reset_scene_state();
    }
    if (!f->player || f->title_demo) {
        ap_stop(0, "no player");
        s_nping = 0;
        s_mark_pending = -1;
        return;
    }
    if (!f->paused && !f->fading && (s_dirty || !s_valid || f->ticks - s_last_scan >= TRK_SCAN_MS)) {
        scan(f);
    }
    marker_pending_update(f);
    walk_update(f);
    approach_update(f);
    target_beacon_update(f);
    radar_update(f);
}

/* Actions arrive between frames: make sure the snapshot's play instance is
 * still the live game (a scene can end between the snapshot and the key). */
static int tracker_usable(const PCAFrame* f) {
    return f->game_class == PCA_GAME_PLAY && f->play && f->player && !f->title_demo && gamePT != NULL &&
           (GAME*)f->game == gamePT && (GAME*)f->play == gamePT;
}

int pca_tracker_action(int action, const PCAFrame* f) {
    if (action >= PCA_ACT_MARK_1 && action <= PCA_ACT_MARK_10) {
        return marker_action(action - PCA_ACT_MARK_1, f);
    }
    if (action == PCA_ACT_NAV_CANCEL) {
        return tracker_cancel(f);
    }
    switch (action) {
        case PCA_ACT_TRACK_CAT_PREV:
        case PCA_ACT_TRACK_CAT_NEXT:
        case PCA_ACT_TRACK_PREV:
        case PCA_ACT_TRACK_NEXT:
        case PCA_ACT_TRACK_READ:
        case PCA_ACT_TRACK_GO:
        case PCA_ACT_TRACK_SORT:
            break;
        default:
            return 0;
    }
    if (!tracker_usable(f)) {
        pca_say("Object tracker is not available here", PCA_F_INTERRUPT | PCA_F_USER);
        return 1;
    }
    ensure_fresh(f);
    switch (action) {
        case PCA_ACT_TRACK_CAT_PREV:
            change_category(f, -1);
            break;
        case PCA_ACT_TRACK_CAT_NEXT:
            change_category(f, 1);
            break;
        case PCA_ACT_TRACK_PREV:
            move_object(f, -1);
            break;
        case PCA_ACT_TRACK_NEXT:
            move_object(f, 1);
            break;
        case PCA_ACT_TRACK_READ:
            read_selected(f);
            break;
        case PCA_ACT_TRACK_GO:
            go_selected(f);
            break;
        case PCA_ACT_TRACK_SORT:
            s_sort_alpha = !s_sort_alpha;
            scan(f);
            pca_say(s_sort_alpha ? "Sorted alphabetically" : "Sorted by distance", PCA_F_INTERRUPT | PCA_F_USER);
            pca_log("TRACK sort alpha=%d", s_sort_alpha);
            break;
        default:
            break;
    }
    return 1;
}
