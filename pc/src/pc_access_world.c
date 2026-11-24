/* pc_access_world.c - World model for the accessibility layer.
 *
 * Classifies and names what occupies a unit (tile), decides walkability for
 * the pathfinder, names acres, scenes and locations, and runs the automatic
 * facing-tile reader with wall / water / edge cues.
 *
 * Diagonal wooden bridges and piers: their corner units (attributes 27-30)
 * are half deck, half water, so they are never stood on; nav crosses them
 * with diagonal steps (pca_world_bridge_diag) and the facing reader says
 * which way the deck leads. Indoors, units above the floor (counters, the
 * space behind walls) are "Counter" / "Wall" for every reader.
 *
 * The facing readers follow the 4-way facing, except at mailboxes, which
 * open only from a diagonal spot (they use the game's item_in_front probe
 * there), and with a shovel in hand, where they name the unit the shovel
 * acts on (diagonals included); the automatic reader stays quiet about units
 * the player only sweeps past while turning.
 *
 * Data sources (research world-grid.md, actors.md, gaps.md): the FG item
 * layer, the buried bitfield, the per-unit collision word (always read
 * through the .data bitfields), the DUMMY_* placeholders that spawned
 * structure actors write over their anchor unit, and the my_room / shop /
 * broker clips indoors. Nothing in this file writes game state.
 */
#include "pc_access_internal.h"
#include "pc_settings.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "game.h"
#include "m_play.h"
#include "m_actor.h"
#include "m_player.h"
#include "m_player_lib.h"
#include "m_common_data.h"
#include "m_field_info.h"
#include "m_field_make.h"
#include "m_collision_bg.h"
#include "m_name_table.h"
#include "m_random_field.h"
#include "m_scene_table.h"
#include "m_scene.h"
#include "m_room_type.h"
#include "m_house.h"
#include "m_private.h"
#include "m_npc.h"
#include "m_island.h"
#include "m_shop.h"
#include "m_museum_display.h"
#include "ac_my_room.h"
#include "ac_shop_design.h"
#include "ac_broker_design.h"
#include "ac_npc.h"
#include "ac_gyoei.h"
#include "ac_mailbox.h"
#include "ac_insect_h.h"

#define W_UX_MAX (BLOCK_X_NUM * UT_X_NUM) /* 112 units across the outdoor field */
#define W_UZ_MAX (BLOCK_Z_NUM * UT_Z_NUM) /* 160 units down */
#define W_NAME 128
#define W_PI 3.14159265f

static const int s_dx4[4] = { 0, 1, 0, -1 }; /* PCA_DIR_S, E, N, W */
static const int s_dz4[4] = { 1, 0, -1, 0 };
static const char* const s_dir_words[4] = { "south", "east", "north", "west" };

/* Shared between the world and nav modules only (both owned by the same
 * implementer; not part of pc_access_internal.h): diagonal steps along
 * wooden bridges and piers (defined below, used by nav's search and step
 * mode), and the name nav's last "Arrived, X" spoke (pc_access_nav.c). */
int pca_world_bridge_diag(int ux, int uz, int sx, int sz);
const char* pca_nav_arrival_name(void);

/* ------------------------------------------------------------------------- */
/* Names: categories, scenes                                                 */
/* ------------------------------------------------------------------------- */

static const char* const s_cat_names[PCA_CAT_COUNT] = {
    [PCA_CAT_NONE] = "Other",          [PCA_CAT_VILLAGER] = "Villagers", [PCA_CAT_SPECIAL_NPC] = "Characters",
    [PCA_CAT_BUILDING] = "Buildings",  [PCA_CAT_DOOR] = "Doors",         [PCA_CAT_ITEM] = "Items",
    [PCA_CAT_TREE] = "Trees",          [PCA_CAT_FLOWER] = "Flowers",     [PCA_CAT_WEED] = "Weeds",
    [PCA_CAT_ROCK] = "Rocks",          [PCA_CAT_BURIED] = "Dig spots",   [PCA_CAT_SIGN] = "Signs",
    [PCA_CAT_FURNITURE] = "Furniture", [PCA_CAT_BUG] = "Bugs",           [PCA_CAT_FISH] = "Fish",
    [PCA_CAT_WATER] = "Water",         [PCA_CAT_TERRAIN] = "Terrain",    [PCA_CAT_DANGER] = "Danger",
    [PCA_CAT_POI] = "Landmarks",       [PCA_CAT_MARK] = "Markers",
};

const char* pca_category_name(int cat) {
    if (cat < 0 || cat >= PCA_CAT_COUNT || s_cat_names[cat] == NULL) {
        return "Other";
    }
    return s_cat_names[cat];
}

static const char* const s_scene_names[SCENE_NUM] = {
    [SCENE_TEST1] = "Test field 1",
    [SCENE_TEST2] = "Test field 2",
    [SCENE_TEST3] = "Test field 3",
    [SCENE_WATER_TEST] = "Water test",
    [SCENE_FOOTPRINT_TEST] = "Footprint test",
    [SCENE_NPC_TEST] = "NPC test",
    [SCENE_NPC_HOUSE] = "Villager's house",
    [SCENE_FG] = "Town",
    [SCENE_RANDOM_NPC_TEST] = "Random NPC test",
    [SCENE_SHOP0] = "Nook's Cranny",
    [SCENE_BG_TEST_NO_RIVER] = "Background test",
    [SCENE_BG_TEST_RIVER] = "Background test",
    [SCENE_BROKER_SHOP] = "Crazy Redd's tent",
    [SCENE_FIELD_TOOL_INSIDE] = "Field tool",
    [SCENE_POST_OFFICE] = "Post office",
    [SCENE_START_DEMO] = "On the train",
    [SCENE_START_DEMO2] = "On the train",
    [SCENE_POLICE_BOX] = "Police station",
    [SCENE_BUGGY] = "Katrina's tent",
    [SCENE_PLAYERSELECT] = "First-time setup",
    [SCENE_MY_ROOM_S] = "House, main floor",
    [SCENE_MY_ROOM_M] = "House, main floor",
    [SCENE_MY_ROOM_L] = "House, main floor",
    [SCENE_CONVENI] = "Nook 'n' Go",
    [SCENE_SUPER] = "Nookway",
    [SCENE_DEPART] = "Nookington's, first floor",
    [SCENE_TEST5] = "Test 5",
    [SCENE_PLAYERSELECT_2] = "Start menu",
    [SCENE_PLAYERSELECT_3] = "Save data check",
    [SCENE_DEPART_2] = "Nookington's, second floor",
    [SCENE_EVENT_ANNOUNCEMENT] = "Event announcement",
    [SCENE_KAMAKURA] = "Igloo",
    [SCENE_FIELD_TOOL] = "Field tool",
    [SCENE_TITLE_DEMO] = "Title screen",
    [SCENE_PLAYERSELECT_SAVE] = "Save menu",
    [SCENE_MUSEUM_ENTRANCE] = "Museum entrance hall",
    [SCENE_MUSEUM_ROOM_PAINTING] = "Museum art gallery",
    [SCENE_MUSEUM_ROOM_FOSSIL] = "Museum fossil room",
    [SCENE_MUSEUM_ROOM_INSECT] = "Museum insect room",
    [SCENE_MUSEUM_ROOM_FISH] = "Museum aquarium",
    [SCENE_MY_ROOM_LL1] = "House, main floor",
    [SCENE_MY_ROOM_LL2] = "House, upstairs",
    [SCENE_MY_ROOM_BASEMENT_S] = "House, basement",
    [SCENE_MY_ROOM_BASEMENT_M] = "House, basement",
    [SCENE_MY_ROOM_BASEMENT_L] = "House, basement",
    [SCENE_MY_ROOM_BASEMENT_LL1] = "House, basement",
    [SCENE_NEEDLEWORK] = "Able Sisters",
    [SCENE_COTTAGE_MY] = "Island cottage",
    [SCENE_COTTAGE_NPC] = "Islander's cottage",
    [SCENE_START_DEMO3] = "On the train",
    [SCENE_LIGHTHOUSE] = "Lighthouse",
    [SCENE_TENT] = "Camper's tent",
};

const char* pca_scene_name(int scene) {
    if (scene < 0 || scene >= SCENE_NUM || s_scene_names[scene] == NULL) {
        return "Unknown place";
    }
    return s_scene_names[scene];
}

/* Scenes that are menus narrated by the scenes module, not places. */
static int scene_is_place(int scene) {
    switch (scene) {
        case SCENE_PLAYERSELECT:
        case SCENE_PLAYERSELECT_2:
        case SCENE_PLAYERSELECT_3:
        case SCENE_PLAYERSELECT_SAVE:
        case SCENE_TITLE_DEMO:
        case SCENE_EVENT_ANNOUNCEMENT:
            return 0;
        default:
            return scene >= 0 && scene < SCENE_NUM;
    }
}

/* ------------------------------------------------------------------------- */
/* Small string helpers                                                      */
/* ------------------------------------------------------------------------- */

static void w_copy(char* out, int size, const char* s) {
    int n = 0;

    if (!out || size <= 0) {
        return;
    }
    while (s && s[n] && n < size - 1) {
        out[n] = s[n];
        n++;
    }
    out[n] = '\0';
}

static void w_append(char* out, int size, const char* sep, const char* s) {
    int n;

    if (!out || size <= 0 || !s || !s[0]) {
        return;
    }
    n = (int)strlen(out);
    if (n > 0 && sep) {
        while (*sep && n < size - 1) {
            out[n++] = *sep++;
        }
    }
    while (*s && n < size - 1) {
        out[n++] = *s++;
    }
    out[n] = '\0';
}

static void w_capitalize(char* s) {
    if (s && s[0] >= 'a' && s[0] <= 'z') {
        s[0] = (char)(s[0] - 'a' + 'A');
    }
}

static int w_same_word(const char* a, const char* b) {
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a - 'A' + 'a') : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b - 'A' + 'a') : *b;
        if (ca != cb) {
            return 0;
        }
        a++;
        b++;
    }
    return *a == *b;
}

/* ------------------------------------------------------------------------- */
/* Game state access                                                         */
/* ------------------------------------------------------------------------- */

/* The current play scene, or NULL. Also verifies the snapshot is not stale
 * (actions can run between a scene switch and the next snapshot). */
static GAME_PLAY* cur_play(void) {
    GAME_PLAY* play = g_pca.play;

    if (g_pca.game_class != PCA_GAME_PLAY || play == NULL) {
        return NULL;
    }
    if (gamePT != (GAME*)play || gamePT->exec != play_main) {
        return NULL;
    }
    return play;
}

static int world_ready(void) {
    return cur_play() != NULL && mFI_CheckFieldData();
}

static PLAYER_ACTOR* cur_player(void) {
    GAME_PLAY* play = cur_play();

    if (play == NULL || !Common_Get(player_actor_exists)) {
        return NULL;
    }
    return get_player_actor_withoutCheck(play);
}

/* Player unit from the live actor (actions may run between snapshots). */
static int player_unit(int* ux, int* uz, s16* yaw) {
    PLAYER_ACTOR* p = cur_player();
    ACTOR* a;

    if (p == NULL) {
        return 0;
    }
    a = (ACTOR*)p;
    if (a->world.position.x < 0.0f || a->world.position.z < 0.0f) {
        return 0;
    }
    *ux = (int)(a->world.position.x / mFI_UT_WORLDSIZE_X_F);
    *uz = (int)(a->world.position.z / mFI_UT_WORLDSIZE_Z_F);
    if (yaw) {
        *yaw = a->shape_info.rotation.y;
    }
    return 1;
}

static int yaw_dir4(s16 yaw) {
    return ((u16)(yaw + 0x2000)) >> 14;
}

/* Indoor rooms (and the train / demo fields) are 1x1-block fields. */
static int field_is_room(void) {
    return mFI_CheckFieldData() && mFI_GET_TYPE(mFI_GetFieldId()) != mFI_FIELD_FG;
}

/* FG item at a global unit; RSV_NO outside the field. Direct read of the
 * block's item pointer (same data as mFI_UtNum2UtFG, cheaper for scans). */
static mActor_name_t fg_at(int ux, int uz) {
    const mFM_fdinfo_c* fd = g_fdinfo;
    const mActor_name_t* items;
    int bx;
    int bz;

    if (fd == NULL || fd->block_info == NULL || ux < 0 || uz < 0) {
        return RSV_NO;
    }
    bx = ux >> 4;
    bz = uz >> 4;
    if (bx >= fd->block_x_max || bz >= fd->block_z_max) {
        return RSV_NO;
    }
    items = fd->block_info[bx + bz * fd->block_x_max].fg_info.items_p;
    if (items == NULL) {
        return RSV_NO;
    }
    return items[(uz & 15) * UT_X_NUM + (ux & 15)];
}

static int unit_in_field(int ux, int uz) {
    int bxmax;
    int bzmax;

    if (!mFI_CheckFieldData()) {
        return 0;
    }
    bxmax = mFI_GetBlockXMax();
    bzmax = mFI_GetBlockZMax();
    if (!mFI_UtNumCheck(ux, uz, bxmax, bzmax)) {
        return 0;
    }
    return mFI_BlockCheck(ux >> 4, uz >> 4);
}

/* Town-level acre kind bits (valid indoors too); 0 for rooms / outside. */
static u32 block_kind(int bx, int bz) {
    if (bx < 0 || bz < 0 || bx >= BLOCK_X_NUM || bz >= BLOCK_Z_NUM || g_block_kind_p == NULL) {
        return 0;
    }
    return (u32)g_block_kind_p[bz * BLOCK_X_NUM + bx];
}

/* Owner of player house idx: 0 empty, 1 another player (name set), 2 yours. */
static int house_owner(int idx, char* name, int size) {
    mHm_hs_c* home;
    int mine = 0;

    w_copy(name, size, "");
    if (idx < 0 || idx >= PLAYER_NUM) {
        return 0;
    }
    home = Save_GetPointer(homes[idx]);
    if (mPr_NullCheckPersonalID(&home->ownerID)) {
        return 0;
    }
    if (Common_Get(player_no) < PLAYER_NUM && mHS_get_arrange_idx(Common_Get(player_no)) == idx) {
        mine = 1;
    }
    pca_text_from_game(name, size, home->ownerID.player_name, PLAYER_NAME_LEN, PCA_TXT_TRIM);
    return mine ? 2 : 1;
}

static void owned_name(int idx, const char* what, char* out, int size) {
    char nm[48];
    int owner = house_owner(idx, nm, sizeof(nm));

    if (owner == 2) {
        snprintf(out, size, "Your %s", what);
    } else if (owner == 1 && nm[0]) {
        snprintf(out, size, "%s's %s", nm, what);
    } else if (!strcmp(what, "house")) {
        w_copy(out, size, "Empty house");
    } else {
        snprintf(out, size, "%s", what);
        w_capitalize(out);
    }
}

static void villager_named(u16 npc_id, const char* what, const char* fallback, char* out, int size) {
    char nm[48];

    nm[0] = '\0';
    if (ITEM_NAME_GET_TYPE(npc_id) == NAME_TYPE_NPC) {
        pca_text_npc_name_id(nm, sizeof(nm), npc_id);
    }
    if (nm[0]) {
        snprintf(out, size, "%s's %s", nm, what);
    } else {
        w_copy(out, size, fallback);
    }
}

static void item_name(mActor_name_t item, char* out, int size) {
    pca_text_item_name(out, size, item);
    if (!out[0]) {
        w_copy(out, size, "item");
    }
    w_capitalize(out);
}

/* ------------------------------------------------------------------------- */
/* Structures (buildings, landmarks) and their footprints                    */
/* ------------------------------------------------------------------------- */

enum {
    SF_CORNERS = 1,         /* footprint rectangle skips its four corners */
    SF_BLOCK_UNSPAWNED = 2, /* footprint blocks walking while the actor is not spawned (collision not raised yet) */
    SF_BLOCK_ANCHOR = 4,    /* the anchor unit itself always blocks */
    SF_NOTCH = 8,           /* the door unit is a walkable recess inside the footprint (villager houses) */
};

/* How a building is entered from its door unit (gaps G10, actors.md 7.3,
 * checked against each actor's *_check_player proc). */
enum { DK_NONE, DK_KNOCK, DK_A_NW, DK_A_NE, DK_WALK_N, DK_WALK_NE, DK_WALK_NW };

typedef struct {
    const char* name; /* NULL: built at runtime (owner names) */
    u8 cat;
    s8 x0, x1, z0, z1; /* footprint relative to the anchor unit (x east, z south) */
    u8 flags;
    s8 ddx, ddz;      /* door unit (holds the entry trigger point) relative to the anchor */
    u8 door;          /* DK_*, DK_NONE: no door */
    const u8* rows;   /* exact footprint, bit (x - x0) per row z0..z1; NULL: rectangle */
} WStructDef;

#define SI(id) [(id) - STRUCTURE_START]
#define SIR(a, b) [(a) - STRUCTURE_START ... (b) - STRUCTURE_START]
#define BU SF_BLOCK_UNSPAWNED
#define BA SF_BLOCK_ANCHOR

/* Exact raise footprints of Nook 'n' Go and Nookway / Nookington's (the
 * addX/addZ tables in ac_conveni/super/depart_move.c_inc). */
static const u8 s_rows_conveni[5] = { 0x06, 0x0F, 0x1F, 0x1E, 0x0C };      /* x -3..1, z -2..2 */
static const u8 s_rows_super[6] = { 0x0C, 0x1E, 0x3F, 0x3F, 0x1E, 0x0C }; /* x -3..2, z -3..2 */
/* Player houses (aMHS_make_bgOffset, ac_my_house_move.c_inc:288): the three
 * units on the door side's south-east (south-west) corner stay flat, the
 * door's approach among them. Door east: x -1..2; door west: x -2..1. */
static const u8 s_rows_house_e[4] = { 0x0F, 0x0F, 0x07, 0x03 }; /* z -1..2 */
static const u8 s_rows_house_w[4] = { 0x0F, 0x0F, 0x0E, 0x0C };

/* Footprints from the actors' collision raise tables (ac_*_move.c_inc). Door
 * units are the unit holding the entry point of each actor's check_player
 * proc, relative to the anchor (world positions shifted as in the actor ct). */
static const WStructDef s_struct_defs[STRUCTURE_END - STRUCTURE_START] = {
    SIR(HOUSE0, HOUSE3) = { NULL, PCA_CAT_BUILDING, -1, 2, -1, 2, BU | BA, 1, 1, DK_A_NW, s_rows_house_e },
    SI(SHOP0) = { "Nook's Cranny", PCA_CAT_BUILDING, -2, 1, -1, 2, SF_CORNERS | BU | BA, -1, 2, DK_WALK_NE, NULL },
    SI(SHOP1) = { "Nook 'n' Go", PCA_CAT_BUILDING, -3, 1, -2, 2, BU | BA, -1, 2, DK_WALK_NE, s_rows_conveni },
    SI(SHOP2) = { "Nookway", PCA_CAT_BUILDING, -3, 2, -3, 2, BU | BA, -1, 2, DK_WALK_NE, s_rows_super },
    SI(SHOP3) = { "Nookington's", PCA_CAT_BUILDING, -3, 2, -3, 2, BU | BA, -1, 2, DK_WALK_NE, s_rows_super },
    SI(POST_OFFICE) = { "Post office", PCA_CAT_BUILDING, -2, 1, -1, 2, SF_CORNERS | BU | BA, -1, 2, DK_A_NE, NULL },
    SI(TRAIN_STATION) = { "Train station", PCA_CAT_BUILDING, 0, 0, 0, 0, BA, 0, 0, DK_NONE, NULL },
    SIR(TRAIN0, TRAIN1) = { "Train", PCA_CAT_POI, 0, 0, 0, 0, 0, 0, 0, DK_NONE, NULL },
    SI(POLICE_STATION) = { "Police station", PCA_CAT_BUILDING, -1, 1, -1, 1, BU | BA, 1, 1, DK_WALK_NW, NULL },
    SIR(WATERFALL_SOUTH, WATERFALL_WEST) = { "Waterfall", PCA_CAT_POI, 0, 0, 0, 0, 0, 0, 0, DK_NONE, NULL },
    SIR(SIGN00, SIGN20) = { "Sign", PCA_CAT_SIGN, 0, 0, 0, 0, BA, 0, 0, DK_NONE, NULL },
    SI(WISHING_WELL) = { "Wishing well", PCA_CAT_POI, 0, 0, 0, 0, BA, 0, 0, DK_NONE, NULL },
    SI(BROKER_TENT) = { "Crazy Redd's tent", PCA_CAT_BUILDING, -1, 1, -1, 1, BU | BA, 0, 2, DK_WALK_N, NULL },
    SI(FORTUNE_TENT) = { "Katrina's tent", PCA_CAT_BUILDING, -1, 1, -1, 1, BU | BA, 0, 2, DK_WALK_N, NULL },
    SI(DESIGNER_CAR) = { "Gracie's car", PCA_CAT_POI, -1, 1, -1, 1, BU | BA, 0, 0, DK_NONE, NULL },
    SI(KAMAKURA) = { "Igloo", PCA_CAT_BUILDING, -1, 1, -1, 1, BU | BA, 0, 1, DK_WALK_N, NULL },
    SIR(SAKURA_TABLE0, SAKURA_TABLE1) = { "Picnic mat", PCA_CAT_POI, 0, 0, 0, 0, 0, 0, 0, DK_NONE, NULL },
    SI(AEROBICS_RADIO) = { "Aerobics radio", PCA_CAT_POI, 0, 0, 0, 0, BA, 0, 0, DK_NONE, NULL },
    SIR(FIREWORKS_STALL0, FIREWORKS_STALL1) = { "Festival stand", PCA_CAT_POI, 0, 0, 0, 0, BA, 0, 0, DK_NONE, NULL },
    SIR(NEWYEAR_SHRINE0, NEWYEAR_SHRINE1) = { "Festival table", PCA_CAT_POI, 0, 0, 0, 0, BA, 0, 0, DK_NONE, NULL },
    SI(NEWYEAR_TABLE) = { "Fortune table", PCA_CAT_POI, 0, 0, 0, 0, BA, 0, 0, DK_NONE, NULL },
    SIR(NEWYEAR_COUNTDOWN0, NEWYEAR_COUNTDOWN1) = { "Countdown board", PCA_CAT_POI, 0, 0, 0, 0, BA, 0, 0, DK_NONE,
                                                    NULL },
    SIR(SPORTSFAIR_BALLS_RED, SPORTSFAIR_BALLS_WHITE) = { "Ball toss balls", PCA_CAT_POI, 0, 0, 0, 0, 0, 0, 0,
                                                          DK_NONE, NULL },
    SIR(SPORTSFAIR_BASKET_RED, SPORTSFAIR_BASKET_WHITE) = { "Ball toss basket", PCA_CAT_POI, 0, 0, 0, 0, BA, 0, 0,
                                                            DK_NONE, NULL },
    SIR(FISHCHECK_STAND0, FISHCHECK_STAND1) = { "Fishing tourney stand", PCA_CAT_POI, 0, 0, 0, 0, BA, 0, 0, DK_NONE,
                                                NULL },
    SI(KOINOBORI_WINDSOCK) = { "Carp streamer", PCA_CAT_POI, 0, 0, 0, 0, BA, 0, 0, DK_NONE, NULL },
    SI(DUMP) = { "Dump", PCA_CAT_POI, -1, 1, -1, 0, BU | BA, 0, 0, DK_NONE, NULL },
    SIR(WINDMILL0, WINDMILL4) = { "Windmill", PCA_CAT_POI, -1, 1, -1, 1, BU | BA, 0, 0, DK_NONE, NULL },
    SI(LOTUS) = { "Lotus pond", PCA_CAT_POI, 0, 0, 0, 0, 0, 0, 0, DK_NONE, NULL },
    SI(MIKANBOX) = { "Orange crate", PCA_CAT_POI, 0, 0, 0, 0, BA, 0, 0, DK_NONE, NULL },
    SI(DOUZOU) = { "Statue", PCA_CAT_POI, 0, 0, 0, 0, BA, 0, 0, DK_NONE, NULL },
    SI(TOUDAI) = { "Lighthouse", PCA_CAT_BUILDING, -1, 0, -1, 0, BU | BA, 0, 0, DK_NONE, NULL },
    SI(GHOG) = { "Groundhog Day stand", PCA_CAT_POI, 0, 0, 0, 0, BA, 0, 0, DK_NONE, NULL },
    SIR(HTABLE0, HTABLE2) = { "Harvest Festival table", PCA_CAT_POI, 0, 0, 0, 0, BA, 0, 0, DK_NONE, NULL },
    SI(TENT) = { "Camper's tent", PCA_CAT_BUILDING, -1, 1, -1, 1, BU | BA, 0, 1, DK_WALK_N, NULL },
    SI(MUSEUM) = { "Museum", PCA_CAT_BUILDING, -3, 3, -2, 2, BU | BA, 0, 3, DK_WALK_N, NULL },
    SIR(BRIDGE_A0, BRIDGE_A1) = { "Bridge", PCA_CAT_POI, 0, 0, 0, 0, 0, 0, 0, DK_NONE, NULL },
    SI(NEEDLEWORK_SHOP) = { "Able Sisters", PCA_CAT_BUILDING, -2, 1, -1, 2, SF_CORNERS | BU | BA, -1, 2, DK_A_NE,
                            NULL },
    SI(FLAG) = { "Island flag", PCA_CAT_POI, 0, 0, 0, 0, BA, 0, 0, DK_NONE, NULL }, /* island only, m_island.c:293 */
    SI(BOAT) = { "Kapp'n's boat", PCA_CAT_POI, 0, 0, 0, 0, BA, 0, 0, DK_NONE, NULL },
    SI(COTTAGE_MY) = { "Island cottage", PCA_CAT_BUILDING, -1, 2, -1, 2, BU | BA, 1, 1, DK_A_NW, NULL },
    SI(COTTAGE_NPC) = { NULL, PCA_CAT_BUILDING, -1, 1, -1, 1, BU | BA | SF_NOTCH, 0, 1, DK_KNOCK, NULL },
    SI(PORT_SIGN) = { "Dock sign", PCA_CAT_SIGN, 0, 0, 0, 0, BA, 0, 0, DK_NONE, NULL },
};

#undef SI
#undef SIR
#undef BU
#undef BA

typedef struct {
    int n;       /* index into s_struct_defs; -1 for a villager house */
    int arg;     /* villager index (villager house) or house index (player house) */
    int spawned; /* anchor holds the DUMMY placeholder: the actor exists and raised the collision */
    int cat;
    int x0, x1, z0, z1;
    int flags;
    int ddx, ddz; /* door unit relative to the anchor */
    int door;     /* DK_* */
    const u8* rows;
} WStructInfo;

/* Maps a DUMMY_* placeholder to its structure index, -1 if not a structure. */
static int dummy_struct_index(mActor_name_t it, int ax, int az) {
    if (it >= DUMMY_HOUSE0 && it <= DUMMY_HOUSE3) {
        return HOUSE0 - STRUCTURE_START + (it - DUMMY_HOUSE0);
    }
    if (it >= DUMMY_SHOP0 && it <= DUMMY_SHOP3) {
        return SHOP0 - STRUCTURE_START + (it - DUMMY_SHOP0);
    }
    switch (it) {
        case DUMMY_POST_OFFICE: /* same value as DUMMY_NEEDLEWORK_SHOP: Able Sisters sit on the tailor acre */
            if (block_kind(ax >> 4, az >> 4) & mRF_BLOCKKIND_TAILORS) {
                return NEEDLEWORK_SHOP - STRUCTURE_START;
            }
            return POST_OFFICE - STRUCTURE_START;
        case DUMMY_STATION:
            return TRAIN_STATION - STRUCTURE_START;
        case DUMMY_POLICE_STATION:
            return POLICE_STATION - STRUCTURE_START;
        case DUMMY_RESERVE:
            return SIGN00 - STRUCTURE_START;
        case DUMMY_SHRINE:
            return WISHING_WELL - STRUCTURE_START;
        case DUMMY_BROKER_SHOP:
            return BROKER_TENT - STRUCTURE_START;
        case DUMMY_BUGGY:
            return FORTUNE_TENT - STRUCTURE_START;
        case DUMMY_CAR:
            return DESIGNER_CAR - STRUCTURE_START;
        case DUMMY_KAMAKURA:
            return KAMAKURA - STRUCTURE_START;
        case DUMMY_GOZA:
            return SAKURA_TABLE0 - STRUCTURE_START;
        case DUMMY_RADIO:
            return AEROBICS_RADIO - STRUCTURE_START;
        case DUMMY_YATAI: /* == DUMMY_TUKIMI */
            return FIREWORKS_STALL0 - STRUCTURE_START;
        case DUMMY_MIKUJI:
            return NEWYEAR_TABLE - STRUCTURE_START;
        case DUMMY_COUNT:
            return NEWYEAR_COUNTDOWN0 - STRUCTURE_START;
        case DUMMY_COUNT02:
            return NEWYEAR_COUNTDOWN1 - STRUCTURE_START;
        case DUMMY_TAMA:
            return SPORTSFAIR_BALLS_RED - STRUCTURE_START;
        case DUMMY_TURI:
            return FISHCHECK_STAND0 - STRUCTURE_START;
        case DUMMY_KOINOBORI:
            return KOINOBORI_WINDSOCK - STRUCTURE_START;
        case DUMMY_DUMP:
            return DUMP - STRUCTURE_START;
        case DUMMY_WINDMILL:
            return WINDMILL0 - STRUCTURE_START;
        case DUMMY_LOTUS:
            return LOTUS - STRUCTURE_START;
        case DUMMY_MIKANBOX:
            return MIKANBOX - STRUCTURE_START;
        case DUMMY_DOUZOU:
            return DOUZOU - STRUCTURE_START;
        case DUMMY_MUSEUM:
            return MUSEUM - STRUCTURE_START;
        case DUMMY_BRIDGE:
            return BRIDGE_A0 - STRUCTURE_START;
        case DUMMY_FLAG:
            return FLAG - STRUCTURE_START;
        case DUMMY_COTTAGE_MY:
            return COTTAGE_MY - STRUCTURE_START;
        case DUMMY_COTTAGE_NPC:
            return COTTAGE_NPC - STRUCTURE_START;
        case DUMMY_GHOG:
            return GHOG - STRUCTURE_START;
        case DUMMY_HTABLE:
            return HTABLE0 - STRUCTURE_START;
        case DUMMY_TENT:
            return TENT - STRUCTURE_START;
        case DUMMY_BOAT: /* == RSV_POLICE_ITEM_0, but structures only exist outdoors */
            return BOAT - STRUCTURE_START;
        default:
            return -1;
    }
}

/* Is `it` (at anchor unit ax, az) a structure anchor? Outdoors only. */
static int struct_classify(mActor_name_t it, int ax, int az, WStructInfo* si) {
    const WStructDef* def;
    int n;

    if (ITEM_IS_NPC_HOUSE(it) || ITEM_IS_DUMMY_NPC_HOUSE(it)) {
        /* 3x3 raised +7 except the door recess (0, +1) (ac_house_move.c_inc:321-369) */
        memset(si, 0, sizeof(*si));
        si->n = -1;
        si->spawned = ITEM_IS_DUMMY_NPC_HOUSE(it);
        si->arg = si->spawned ? it - DUMMY_NPC_HOUSE_START : it - NPC_HOUSE_START;
        si->cat = PCA_CAT_BUILDING;
        si->x0 = -1;
        si->x1 = 1;
        si->z0 = -1;
        si->z1 = 1;
        si->flags = SF_BLOCK_UNSPAWNED | SF_BLOCK_ANCHOR | SF_NOTCH;
        si->ddx = 0;
        si->ddz = 1;
        si->door = DK_KNOCK;
        si->rows = NULL;
        return 1;
    }
    if (it >= STRUCTURE_START && it < STRUCTURE_END) {
        n = it - STRUCTURE_START;
        si->spawned = 0;
    } else if (ITEM_NAME_GET_TYPE(it) == NAME_TYPE_PAD15 && (n = dummy_struct_index(it, ax, az)) >= 0) {
        si->spawned = 1;
    } else {
        return 0;
    }
    def = &s_struct_defs[n];
    if (def->cat == PCA_CAT_NONE) {
        return 0;
    }
    si->n = n;
    si->arg = n;
    si->cat = def->cat;
    si->x0 = def->x0;
    si->x1 = def->x1;
    si->z0 = def->z0;
    si->z1 = def->z1;
    si->flags = def->flags;
    si->ddx = def->ddx;
    si->ddz = def->ddz;
    si->door = def->door;
    si->rows = def->rows;
    if (n <= HOUSE3 - STRUCTURE_START && (n == 1 || n == 3)) {
        /* right-hand houses extend west and have their door on the west side,
         * entered facing north-east (ac_my_house_move.c_inc:161-190, 320-352) */
        si->x0 = -2;
        si->x1 = 1;
        si->ddx = -1;
        si->door = DK_A_NE;
        si->rows = s_rows_house_w;
    }
    return 1;
}

static int struct_contains(const WStructInfo* si, int rx, int rz) {
    if (rx < si->x0 || rx > si->x1 || rz < si->z0 || rz > si->z1) {
        return 0;
    }
    if (si->rows != NULL) {
        return (si->rows[rz - si->z0] >> (rx - si->x0)) & 1;
    }
    if ((si->flags & SF_CORNERS) && (rx == si->x0 || rx == si->x1) && (rz == si->z0 || rz == si->z1)) {
        return 0;
    }
    return 1;
}

/* Spoken hint for entering through a door: `at` = standing on the door unit.
 * Buttons are named by their default keyboard keys (Space = A). */
static const char* door_hint(int door, int at) {
    switch (door) {
        case DK_KNOCK:
            return at ? "press Space to go in" : "step in, then press Space facing north";
        case DK_A_NW:
            return "press Space facing north-west";
        case DK_A_NE:
            return "press Space facing north-east";
        case DK_WALK_N:
            return at ? "keep walking north" : "walk in facing north";
        case DK_WALK_NE:
            return "walk in facing north-east";
        case DK_WALK_NW:
            return "walk in facing north-west";
        default:
            return NULL;
    }
}

/* Reading spots (boards, museum exhibits) answer A only from the unit
 * directly south, facing north (m_submenu.c:286-310, gaps G4/G14). Unit
 * descriptions carry the first form; desc_unit swaps in the second when the
 * player is not on that unit. */
static const char s_hint_north[] = "press Space facing north";
static const char s_hint_north_away[] = "from its south side, press Space facing north";

static void struct_name(const WStructInfo* si, char* out, int size) {
    if (si->n < 0) {
        villager_named((u16)NPC_HOUSE_ID_TO_NPC_ID(NPC_HOUSE_START + si->arg), "house", "Villager's house", out, size);
    } else if (si->n <= HOUSE3 - STRUCTURE_START) {
        owned_name(si->n, "house", out, size);
    } else if (si->n == COTTAGE_NPC - STRUCTURE_START) {
        villager_named(Save_Get(island).animal.id.npc_id, "cottage", "Islander's cottage", out, size);
    } else {
        w_copy(out, size, s_struct_defs[si->n].name);
    }
}

/* ------------------------------------------------------------------------- */
/* Collision attributes                                                      */
/* ------------------------------------------------------------------------- */

enum { FB_N = 1, FB_E = 2, FB_S = 4, FB_W = 8 };

static int attr_is_water(int a) {
    return (a >= mCoBG_ATTRIBUTE_WATER && a <= mCoBG_ATTRIBUTE_RIVER_NE) || a == mCoBG_ATTRIBUTE_SEA;
}

/* Attributes with a diagonal wall inside the unit (bridge corners, wave
 * corners, river bank corners, cliff corners): treated as not standable
 * (the unit centre lies on the wall). Bridge corners are crossed diagonally
 * instead (pca_world_bridge_diag). */
static int attr_is_diagonal(int a) {
    return (a >= 27 && a <= 30) || (a >= 37 && a <= 42) || (a >= 55 && a <= 58);
}

/* Wooden bridge and pier corner units (attributes 27-30) keep one corner at
 * water level behind a diagonal attribute wall; the other half is deck at
 * the height of the bridge centre (31), its wooden ends (23) and the banks.
 * 27 cuts the north-west corner, 28 south-west, 29 south-east, 30 north-east
 * (forbid vectors 4-7, m_collision_bg.c:82-99; acre data in bg_data.c and
 * the event bridge in ac_bridge_a.c:34-41 agree). Returns the cut corner as
 * an index into WUnit.h (0 NW, 1 NE, 2 SW, 3 SE), -1 for other attributes. */
static int bridge_cut(int a) {
    switch (a) {
        case 27:
            return 0;
        case 28:
            return 2;
        case 29:
            return 3;
        case 30:
            return 1;
        default:
            return -1;
    }
}

/* Corner index into WUnit.h: bit 0 east, bit 1 south. */
#define W_CORNER(east, south) (((south) ? 2 : 0) | ((east) ? 1 : 0))

static int attr_is_shore(int a) {
    return a == mCoBG_ATTRIBUTE_WAVE || a == 25 || a == 26 || (a >= 36 && a <= 38);
}

/* Attribute ("forbid") walls on the unit's edges (world-grid 3.5). */
static int attr_forbid(int a) {
    switch (a) {
        case 32: case 43: case 47:
            return FB_N;
        case 33: case 44: case 48:
            return FB_E;
        case 35: case 36: case 46: case 50:
            return FB_S;
        case 34: case 45: case 49:
            return FB_W;
        case 51: case 59:
            return FB_N | FB_W;
        case 52: case 60:
            return FB_S | FB_W;
        case 53: case 61:
            return FB_S | FB_E;
        case 54: case 62:
            return FB_N | FB_E;
        default:
            return 0;
    }
}

/* ------------------------------------------------------------------------- */
/* Per-unit walkability cache                                                */
/* ------------------------------------------------------------------------- */

enum {
    WU_VALID = 1,   /* inside the current field */
    WU_BLOCKED = 2, /* cannot be stood on */
    WU_COLUMN = 4,  /* FG column obstacle (tree, rock, hole, sign...) */
    WU_SLATE = 8,   /* diagonally split collision */
    WU_WATER = 16,
    WU_FTR = 32,    /* furniture occupies it (indoors) */
    WU_NOTCH = 64,  /* villager house door recess */
    WU_RAISED = 128 /* center differs from the original height (raised by an actor) */
};

enum { WR_NONE, WR_EDGE, WR_WATER, WR_OBSTACLE, WR_WALL, WR_BUILDING, WR_FURNITURE, WR_SLANT, WR_CLIFF, WR_DROP };

#define W_NO_ANCHOR 0x7F

typedef struct {
    u16 gen;
    u8 attr;
    u8 flags;
    s16 h[4]; /* absolute corner heights: NW, NE, SW, SE */
    u8 reason;
    s8 adx; /* offset from this unit to the owning structure anchor, W_NO_ANCHOR if none */
    s8 adz;
    u8 center;
    s8 ddx; /* offset from this door unit to its structure anchor, W_NO_ANCHOR if not a door */
    s8 ddz;
} WUnit;

static WUnit s_units[W_UZ_MAX][W_UX_MAX];
static u16 s_gen = 1;
static const void* s_gen_field = NULL;
static mActor_name_t s_gen_field_id = 0;
static const void* s_gen_game = NULL;
static const WUnit s_edge_unit = { 0, 0, WU_BLOCKED, { 0, 0, 0, 0 }, WR_EDGE, W_NO_ANCHOR, W_NO_ANCHOR, 0,
                                   W_NO_ANCHOR, W_NO_ANCHOR };

static void cache_invalidate_all(void) {
    s_gen++;
    if (s_gen == 0) {
        memset(s_units, 0, sizeof(s_units));
        s_gen = 1;
    }
}

static void cache_invalidate_rect(int ux0, int uz0, int ux1, int uz1) {
    if (ux0 < 0) ux0 = 0;
    if (uz0 < 0) uz0 = 0;
    if (ux1 >= W_UX_MAX) ux1 = W_UX_MAX - 1;
    if (uz1 >= W_UZ_MAX) uz1 = W_UZ_MAX - 1;
    for (int z = uz0; z <= uz1; z++) {
        for (int x = ux0; x <= ux1; x++) {
            s_units[z][x].gen = 0;
        }
    }
}

/* The field info can be reallocated at the same address for the next scene,
 * so the field id and the game instance are part of the cache key too. */
static void cache_check_field(void) {
    const void* fd = (const void*)g_fdinfo;
    const void* game = (const void*)gamePT;
    mActor_name_t id = fd != NULL ? g_fdinfo->field_id : 0;

    if (fd != s_gen_field || id != s_gen_field_id || game != s_gen_game) {
        s_gen_field = fd;
        s_gen_field_id = id;
        s_gen_game = game;
        cache_invalidate_all();
    }
}

/* Furniture covering a room unit. Uses the live my_room clip when the room has
 * furniture layers, else expands the FG anchors with their size tables. */
static int room_ftr_at(int ux, int uz, mActor_name_t* item, int* anchor) {
    mActor_name_t it = fg_at(ux, uz);

    *anchor = 0;
    if (ITEM_IS_FTR(it)) {
        *item = it;
        *anchor = 1;
        return 1;
    }
    if (ux < 0 || uz < 0 || ux >= UT_X_NUM || uz >= UT_Z_NUM) {
        return 0;
    }
    if (aMR_CLIP != NULL && aMR_CLIP->unitNum2ftrItemNoftrId_proc != NULL &&
        mFI_BkNum2UtFGTop_layer(0, 0, mCoBG_LAYER0) != NULL) {
        mActor_name_t ftr = RSV_NO;
        int id = 0;

        if (aMR_CLIP->unitNum2ftrItemNoftrId_proc(&ftr, &id, ux, uz, mCoBG_LAYER0) && ITEM_IS_FTR(ftr)) {
            *item = ftr;
            return 1;
        }
        return 0;
    }
    for (int dz = -1; dz <= 1; dz++) {
        for (int dx = -1; dx <= 1; dx++) {
            mRmTp_FtrPlaceInfoOne_t place[mRmTp_FTR_UNIT_MAX];
            mActor_name_t a;

            if (dx == 0 && dz == 0) {
                continue;
            }
            a = fg_at(ux + dx, uz + dz);
            if (!ITEM_IS_FTR(a)) {
                continue;
            }
            mRmTp_GetFurnitureData(a, ux + dx, uz + dz, place);
            for (int i = 0; i < mRmTp_FTR_UNIT_MAX; i++) {
                if (place[i].exists && place[i].ut_x == ux && place[i].ut_z == uz) {
                    *item = a;
                    return 1;
                }
            }
        }
    }
    return 0;
}

/* IS_ITEM_TREE_STUMP without the header macro's precedence warnings. */
static int is_stump(mActor_name_t it) {
    return (it >= TREE_STUMP001 && it <= TREE_STUMP004) || (it >= TREE_PALM_STUMP001 && it <= TREE_PALM_STUMP004) ||
           (it >= CEDAR_TREE_STUMP001 && it <= CEDAR_TREE_STUMP004) ||
           (it >= GOLD_TREE_STUMP001 && it <= GOLD_TREE_STUMP004);
}

/* Static FG obstacle in the unit itself (column or raised item). */
static int item_obstacle(mActor_name_t it, int* column) {
    *column = 0;
    if (it == EMPTY_NO || it == RSV_NO) {
        return WR_NONE;
    }
    if (IS_ITEM_HITTABLE_TREE(it) || it == RSV_TREE || is_stump(it) || IS_ITEM_ROCK(it) ||
        ITEM_IS_HOLE(it) || it == HOLE_SHINE || it == RSV_HOLE || ITEM_IS_SIGN(it) || it == RSV_SIGNBOARD ||
        ITEM_IS_DUMMY_MAILBOX(it) || it == DUMMY_KOINOBORI || it == DUMMY_FLAG) {
        *column = 1;
        return WR_OBSTACLE;
    }
    if (it == FENCE0 || it == FENCE1 || it == WOOD_FENCE || it == MESSAGE_BOARD0 || it == MESSAGE_BOARD1 ||
        (it >= MAP_BOARD0 && it <= MUSIC_BOARD1)) {
        return WR_OBSTACLE;
    }
    if (it == RSV_WALL_NO) {
        return WR_WALL;
    }
    if ((it >= ACTOR_PROP_MAILBOX0 && it <= SNOWMAN8) || it == ACTOR_PROP_VILLAGER_SIGNBOARD ||
        it == DUMMY_NAMEPLATE || (it >= DUMMY_HANIWA0 && it <= DUMMY_HANIWA3)) {
        return WR_OBSTACLE;
    }
    return WR_NONE;
}

/* Finds the structure whose footprint covers (ux, uz); 1 when found. */
static int find_owner(int ux, int uz, WStructInfo* out, int* adx, int* adz) {
    int best = 99;

    for (int dz = -3; dz <= 3; dz++) {
        for (int dx = -3; dx <= 3; dx++) {
            WStructInfo si;
            int ax = ux + dx;
            int az = uz + dz;
            int d = (dx < 0 ? -dx : dx) + (dz < 0 ? -dz : dz);

            if (d >= best) {
                continue;
            }
            if (!struct_classify(fg_at(ax, az), ax, az, &si)) {
                continue;
            }
            if (!struct_contains(&si, -dx, -dz)) {
                continue;
            }
            *out = si;
            *adx = dx;
            *adz = dz;
            best = d;
        }
    }
    return best < 99;
}

static int display_stand_at(int ux, int uz);

static void unit_compute(int ux, int uz, WUnit* u) {
    mCoBG_Collision_u* col;
    mActor_name_t it;
    int base;
    int column = 0;
    int reason;
    int room;

    memset(u, 0, sizeof(*u));
    u->gen = s_gen;
    u->adx = W_NO_ANCHOR;
    u->adz = W_NO_ANCHOR;
    u->ddx = W_NO_ANCHOR;
    u->ddz = W_NO_ANCHOR;
    if (!unit_in_field(ux, uz)) {
        u->flags = WU_BLOCKED;
        u->reason = WR_EDGE;
        return;
    }
    col = mFI_UtNum2UtCol(ux, uz);
    base = (int)mFI_UtNum2BaseHeight(ux, uz);
    if (base >= 10000) {
        base = 0;
    }
    u->attr = (u8)col->data.unit_attribute;
    u->center = (u8)col->data.center;
    u->h[0] = (s16)(col->data.top_left * 10 + base);
    u->h[1] = (s16)(col->data.top_right * 10 + base);
    u->h[2] = (s16)(col->data.bot_left * 10 + base);
    u->h[3] = (s16)(col->data.bot_right * 10 + base);
    u->flags = WU_VALID;
    if (col->data.slate_flag) {
        u->flags |= WU_SLATE;
    }
    if (mFI_UtNum2UtKeepH(ux, uz) != u->center) {
        u->flags |= WU_RAISED;
    }
    room = field_is_room();

    if (attr_is_water(u->attr)) {
        u->flags |= WU_WATER | WU_BLOCKED;
        u->reason = WR_WATER;
    } else if (attr_is_diagonal(u->attr) || (u->flags & WU_SLATE)) {
        u->flags |= WU_BLOCKED;
        u->reason = WR_SLANT;
    }

    it = fg_at(ux, uz);
    reason = item_obstacle(it, &column);
    if (reason != WR_NONE && !(u->flags & WU_BLOCKED)) {
        u->flags |= WU_BLOCKED;
        u->reason = (u8)reason;
    }
    if (column) {
        u->flags |= WU_COLUMN;
    }

    if (room) {
        mActor_name_t ftr;
        int anchor;

        if (it == RSV_FE1F || room_ftr_at(ux, uz, &ftr, &anchor) ||
            (cur_play() != NULL && cur_play()->scene_id == SCENE_NEEDLEWORK && display_stand_at(ux, uz) >= 0)) {
            u->flags |= WU_FTR;
            if (!(u->flags & WU_BLOCKED)) {
                u->flags |= WU_BLOCKED;
                u->reason = WR_FURNITURE;
            }
        }
        return;
    }

    /* outdoors: structure footprints */
    {
        WStructInfo si;
        int adx;
        int adz;

        if (find_owner(ux, uz, &si, &adx, &adz)) {
            int is_anchor = adx == 0 && adz == 0;

            u->adx = (s8)adx;
            u->adz = (s8)adz;
            if ((si.flags & SF_NOTCH) && -adx == si.ddx && -adz == si.ddz) {
                u->flags |= WU_NOTCH;
            } else if ((is_anchor && (si.flags & SF_BLOCK_ANCHOR)) ||
                       (!si.spawned && (si.flags & SF_BLOCK_UNSPAWNED))) {
                if (!(u->flags & WU_BLOCKED)) {
                    u->flags |= WU_BLOCKED;
                    u->reason = WR_BUILDING;
                }
            }
        }
        /* door units: every door lies 1..3 units south and at most 1 unit
         * east or west of its anchor (s_struct_defs) */
        for (int dz = 1; dz <= 3 && u->ddx == W_NO_ANCHOR; dz++) {
            for (int dx = -1; dx <= 1; dx++) {
                int ax = ux - dx;
                int az = uz - dz;

                if (struct_classify(fg_at(ax, az), ax, az, &si) && si.door != DK_NONE && si.ddx == dx &&
                    si.ddz == dz) {
                    u->ddx = (s8)-dx;
                    u->ddz = (s8)-dz;
                    break;
                }
            }
        }
    }
}

static const WUnit* unit_get(int ux, int uz) {
    WUnit* u;

    if (ux < 0 || uz < 0 || ux >= W_UX_MAX || uz >= W_UZ_MAX || !mFI_CheckFieldData()) {
        return &s_edge_unit;
    }
    cache_check_field();
    u = &s_units[uz][ux];
    if (u->gen != s_gen) {
        unit_compute(ux, uz, u);
    }
    return u;
}

/* Can the player move from (ux, uz) to its neighbour in dir4? Sets *reason
 * (WR_*) when not. */
static int step_check(int ux, int uz, int dir4, int* reason) {
    const WUnit* a;
    const WUnit* b;
    int nx;
    int nz;
    int fa = 0;
    int fb;
    int ea0, ea1, eb0, eb1; /* shared edge corners: A side, B side */
    int forbid;

    *reason = WR_NONE;
    if (dir4 < 0 || dir4 > 3) {
        *reason = WR_EDGE;
        return 0;
    }
    nx = ux + s_dx4[dir4];
    nz = uz + s_dz4[dir4];
    a = unit_get(ux, uz);
    b = unit_get(nx, nz);
    if (!(b->flags & WU_VALID)) {
        *reason = WR_EDGE;
        return 0;
    }
    if (b->flags & WU_BLOCKED) {
        *reason = b->reason ? b->reason : WR_OBSTACLE;
        return 0;
    }
    if (!(a->flags & WU_VALID)) {
        return 1; /* standing somewhere odd: only the target matters */
    }
    fa = attr_forbid(a->attr);
    fb = attr_forbid(b->attr);
    switch (dir4) {
        case PCA_DIR_E:
            forbid = (fa & FB_E) || (fb & FB_W);
            ea0 = a->h[1]; ea1 = a->h[3]; eb0 = b->h[0]; eb1 = b->h[2];
            break;
        case PCA_DIR_W:
            forbid = (fa & FB_W) || (fb & FB_E);
            ea0 = a->h[0]; ea1 = a->h[2]; eb0 = b->h[1]; eb1 = b->h[3];
            break;
        case PCA_DIR_S:
            forbid = (fa & FB_S) || (fb & FB_N);
            ea0 = a->h[2]; ea1 = a->h[3]; eb0 = b->h[0]; eb1 = b->h[1];
            break;
        default: /* north */
            forbid = (fa & FB_N) || (fb & FB_S);
            ea0 = a->h[0]; ea1 = a->h[1]; eb0 = b->h[2]; eb1 = b->h[3];
            break;
    }
    if ((ea0 != eb0 || ea1 != eb1) &&
        !((a->flags & WU_RAISED) && !(a->flags & WU_SLATE) && ea0 >= eb0 && ea1 >= eb1 && ea0 - eb0 <= 90 &&
          ea1 - eb1 <= 90)) {
        /* (a platform an actor raised over the ground, such as the New
         * Year's Eve countdown board's (aCOU_set_bgOffset, 9 steps up), can
         * be walked off: the wall along a height step only stops whoever
         * comes from the lower side, mCoBG_SearchWallFlag turning its normal
         * toward the lower unit) */
        *reason = (eb0 + eb1 > ea0 + ea1) ? WR_CLIFF : WR_DROP;
        return 0;
    }
    if (forbid) {
        *reason = WR_DROP;
        return 0;
    }
    return 1;
}

/* Diagonal step from (ux, uz) to (ux + sx, uz + sz) on a diagonal wooden
 * bridge or pier. The step passes the shared corner point of the two units
 * it cuts past; each of them must be either a bridge corner whose deck half
 * surrounds that point (its cut corner is the far one, at deck height
 * there) or an ordinary detour that is legal both ways, and at least one
 * must be a bridge corner (plain corner cutting is nav's L-shaped rule).
 * Example (fixture town, run7 dump): end (73,37) -> centre (74,36) passes
 * (74,37) attr 29 and (73,36) attr 27; then on to the end (75,35). The
 * player walks the middle of the deck strip, 28 units from each wall. */
int pca_world_bridge_diag(int ux, int uz, int sx, int sz) {
    const WUnit* p;
    const WUnit* q;
    const WUnit* l[2];
    int cp;
    int h;
    int bridge = 0;
    int reason;

    if ((sx != 1 && sx != -1) || (sz != 1 && sz != -1) || !mFI_CheckFieldData()) {
        return 0;
    }
    /* cheap test first: nav asks this for every diagonal its corner rule refuses */
    l[0] = unit_get(ux + sx, uz); /* east / west neighbour */
    l[1] = unit_get(ux, uz + sz); /* south / north neighbour */
    if ((bridge_cut(l[0]->attr) < 0 && bridge_cut(l[1]->attr) < 0) || !world_ready()) {
        return 0;
    }
    p = unit_get(ux, uz);
    q = unit_get(ux + sx, uz + sz);
    if (!(p->flags & WU_VALID) || !(q->flags & WU_VALID) || (q->flags & WU_BLOCKED)) {
        return 0;
    }
    cp = W_CORNER(sx > 0, sz > 0);
    h = p->h[cp];
    if (q->h[3 - cp] != h) {
        return 0;
    }
    /* no attribute wall on the edges that meet at the shared corner */
    if ((attr_forbid(p->attr) & ((sx > 0 ? FB_E : FB_W) | (sz > 0 ? FB_S : FB_N))) ||
        (attr_forbid(q->attr) & ((sx > 0 ? FB_W : FB_E) | (sz > 0 ? FB_N : FB_S)))) {
        return 0;
    }
    for (int i = 0; i < 2; i++) {
        /* the shared corner point seen from this neighbour */
        int c = i == 0 ? W_CORNER(sx < 0, sz > 0) : W_CORNER(sx > 0, sz < 0);
        int cut = bridge_cut(l[i]->attr);
        int ok;

        if (cut >= 0 && (l[i]->flags & WU_VALID) && cut == 3 - c && l[i]->h[c] == h) {
            bridge = 1;
            continue;
        }
        if (i == 0) {
            ok = step_check(ux, uz, sx > 0 ? PCA_DIR_E : PCA_DIR_W, &reason) &&
                 step_check(ux + sx, uz, sz > 0 ? PCA_DIR_S : PCA_DIR_N, &reason);
        } else {
            ok = step_check(ux, uz, sz > 0 ? PCA_DIR_S : PCA_DIR_N, &reason) &&
                 step_check(ux, uz + sz, sx > 0 ? PCA_DIR_E : PCA_DIR_W, &reason);
        }
        if (!ok) {
            return 0;
        }
    }
    return bridge;
}

/* A bridge corner faced from (ux, uz) in dir4 that the deck continues past
 * diagonally: the step to take (*sx, *sz). 0 when the faced unit is not
 * such a corner. */
static int bridge_lead(int ux, int uz, int dir4, int* sx, int* sz) {
    int fx = ux + s_dx4[dir4 & 3];
    int fz = uz + s_dz4[dir4 & 3];

    if (bridge_cut(unit_get(fx, fz)->attr) < 0) {
        return 0;
    }
    for (int side = -1; side <= 1; side += 2) {
        int dx = s_dx4[dir4 & 3] != 0 ? s_dx4[dir4 & 3] : side;
        int dz = s_dz4[dir4 & 3] != 0 ? s_dz4[dir4 & 3] : side;

        if (pca_world_bridge_diag(ux, uz, dx, dz)) {
            *sx = dx;
            *sz = dz;
            return 1;
        }
    }
    return 0;
}

static const char* diag_word(int sx, int sz) {
    if (sz > 0) {
        return sx > 0 ? "south-east" : "south-west";
    }
    return sx > 0 ? "north-east" : "north-west";
}

/* Rooms are flat: the unit the player stands on gives the floor height.
 * 0 outdoors, without a player, or on a stair ramp. */
static int room_floor(s16* floor) {
    const WUnit* u;
    int ux;
    int uz;

    if (!field_is_room() || !player_unit(&ux, &uz, NULL)) {
        return 0;
    }
    u = unit_get(ux, uz);
    if (!(u->flags & WU_VALID) || u->h[0] != u->h[1] || u->h[0] != u->h[2] || u->h[0] != u->h[3]) {
        return 0;
    }
    *floor = u->h[0];
    return 1;
}

/* Scenes whose low raised units are serving counters. */
static int scene_has_counters(void) {
    GAME_PLAY* play = cur_play();

    if (play == NULL) {
        return 0;
    }
    switch (play->scene_id) {
        case SCENE_POST_OFFICE:
        case SCENE_POLICE_BOX:
        case SCENE_SHOP0:
        case SCENE_CONVENI:
        case SCENE_SUPER:
        case SCENE_DEPART:
        case SCENE_DEPART_2:
        case SCENE_NEEDLEWORK:
        case SCENE_BROKER_SHOP:
        case SCENE_BUGGY:
            return 1;
        default:
            return 0;
    }
}

/* A flat room unit above the floor: post office and shop counters, museum
 * displays, the space behind the walls (room data in bg_data.c: floors at
 * 4, counters and tables at 6-9 (one Nookway counter mixes 6, 7, 8 and 9,
 * Katrina's table is 8), corner decorations at 10-12, walls at 16 or 31;
 * stair ramps are sloped and stay walkable). The facing reader can't step
 * onto it; every reader names it the same way: 1 counter (up to 5 steps
 * high in a shop, post office, police station or tent), 2 wall, 0 not
 * raised. */
static int room_raised(const WUnit* u) {
    s16 floor;

    if (!(u->flags & WU_VALID) || u->h[0] != u->h[1] || u->h[0] != u->h[2] || u->h[0] != u->h[3] ||
        !room_floor(&floor) || u->h[0] <= floor) {
        return 0;
    }
    return (u->h[0] - floor <= 50 && scene_has_counters()) ? 1 : 2;
}

/* The room's interior: the bounding box of the rows with at least three
 * units at floor height. The entrance alcove in front of the door is two
 * wide, so a starter house is rows 1-4 with the alcove below
 * (mRmTp_SoundStepWalkSE: 4, 6 or 8 rows). Furniture stands on the floor
 * collision and does not shrink it. 0 outdoors or with no floor found. */
static int room_interior(int* x0, int* z0, int* x1, int* z1) {
    s16 floor;
    int found = 0;

    if (!field_is_room()) {
        return 0;
    }
    if (!room_floor(&floor)) {
        /* on a stair ramp: the lowest flat level is the floor */
        int any = 0;

        for (int z = 0; z < UT_Z_NUM; z++) {
            for (int x = 0; x < UT_X_NUM; x++) {
                const WUnit* u = unit_get(x, z);

                if ((u->flags & WU_VALID) && u->h[0] == u->h[1] && u->h[0] == u->h[2] && u->h[0] == u->h[3] &&
                    (!any || u->h[0] < floor)) {
                    floor = u->h[0];
                    any = 1;
                }
            }
        }
        if (!any) {
            return 0;
        }
    }
    *x0 = *z0 = UT_X_NUM;
    *x1 = *z1 = -1;
    for (int z = 0; z < UT_Z_NUM; z++) {
        int n = 0;
        int lo = UT_X_NUM;
        int hi = -1;

        for (int x = 0; x < UT_X_NUM; x++) {
            const WUnit* u = unit_get(x, z);

            if (!(u->flags & WU_VALID) || u->h[0] != floor || u->h[1] != floor || u->h[2] != floor ||
                u->h[3] != floor || fg_at(x, z) == RSV_WALL_NO) {
                continue;
            }
            n++;
            if (x < lo) lo = x;
            if (x > hi) hi = x;
        }
        if (n < 3) {
            continue;
        }
        found = 1;
        if (z < *z0) *z0 = z;
        *z1 = z;
        if (lo < *x0) *x0 = lo;
        if (hi > *x1) *x1 = hi;
    }
    return found;
}

/* A room unit counted from the interior's north-west corner: "Row 3 of 4,
 * column 2 of 4" (sizes = 1) or "Row 3, column 2"; in the entrance below it
 * "Entrance, 1 south of row 4, column 2 of 4". 0 outdoors, with no clear
 * interior, or for a unit elsewhere (callers keep the 16 by 16 grid). */
int pca_world_room_pos_text(int ux, int uz, int sizes, char* out, int size) {
    int x0;
    int z0;
    int x1;
    int z1;

    if (!out || size <= 0 || !world_ready() || !room_interior(&x0, &z0, &x1, &z1) || ux < x0 || ux > x1 ||
        uz < z0 || uz > z1 + 3) {
        return 0;
    }
    if (uz > z1) {
        const WUnit* u = unit_get(ux, uz);

        if (!(u->flags & WU_VALID) || room_raised(u) || fg_at(ux, uz) == RSV_WALL_NO) {
            return 0; /* the wall below the room, not the way in */
        }
        if (sizes) {
            snprintf(out, size, "Entrance, %d south of row %d, column %d of %d", uz - z1, z1 - z0 + 1, ux - x0 + 1,
                     x1 - x0 + 1);
        } else {
            snprintf(out, size, "Entrance, %d south of row %d, column %d", uz - z1, z1 - z0 + 1, ux - x0 + 1);
        }
    } else if (sizes) {
        snprintf(out, size, "Row %d of %d, column %d of %d", uz - z0 + 1, z1 - z0 + 1, ux - x0 + 1, x1 - x0 + 1);
    } else {
        snprintf(out, size, "Row %d, column %d", uz - z0 + 1, ux - x0 + 1);
    }
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Public walkability API                                                    */
/* ------------------------------------------------------------------------- */

int pca_world_unit_walkable(int ux, int uz) {
    const WUnit* u;

    if (!world_ready()) {
        return 0;
    }
    u = unit_get(ux, uz);
    return (u->flags & WU_VALID) && !(u->flags & WU_BLOCKED) && !room_raised(u);
}

int pca_world_can_step(int ux, int uz, int dir4) {
    int reason;

    if (!world_ready()) {
        return 0;
    }
    return step_check(ux, uz, dir4, &reason);
}

/* A step out of a unit the player stands on although it can't be stood on:
 * the low corner of a slanted unit, such as the corners the New Year's Eve
 * countdown board raises around itself (aCOU_set_bgOffset: a 3x2 block 90
 * units up, its two front corner units slanted down to the ground). The
 * neighbour must be standable with no attribute wall between, and one corner
 * of the shared edge must be at the player's height y on both sides. */
int pca_world_can_leave(int ux, int uz, int dir4, float y) {
    static const int edge[4][4] = {
        /* A-side corners, then the B-side corners they meet (NW, NE, SW, SE) */
        { 2, 3, 0, 1 }, /* south */
        { 1, 3, 0, 2 }, /* east */
        { 0, 1, 2, 3 }, /* north */
        { 0, 2, 1, 3 }, /* west */
    };
    const WUnit* a;
    const WUnit* b;
    int fa;
    int fb;
    int wall;

    if (!world_ready() || dir4 < 0 || dir4 > 3) {
        return 0;
    }
    a = unit_get(ux, uz);
    b = unit_get(ux + s_dx4[dir4], uz + s_dz4[dir4]);
    if (!(a->flags & WU_VALID) || !(b->flags & WU_VALID) || (b->flags & WU_BLOCKED) || room_raised(b)) {
        return 0;
    }
    fa = attr_forbid(a->attr);
    fb = attr_forbid(b->attr);
    wall = dir4 == PCA_DIR_S   ? ((fa & FB_S) || (fb & FB_N))
           : dir4 == PCA_DIR_E ? ((fa & FB_E) || (fb & FB_W))
           : dir4 == PCA_DIR_N ? ((fa & FB_N) || (fb & FB_S))
                               : ((fa & FB_W) || (fb & FB_E));
    if (wall) {
        return 0;
    }
    for (int k = 0; k < 2; k++) {
        int ha = a->h[edge[dir4][k]];
        int hb = b->h[edge[dir4][k + 2]];

        if (ha == hb && fabsf((float)ha - y) < 12.0f) {
            return 1;
        }
    }
    return 0;
}

int pca_world_field_bounds(int* ux0, int* uz0, int* ux1, int* uz1) {
    int xmax;
    int zmax;

    if (!world_ready()) {
        return 0;
    }
    xmax = mFI_GetBlockXMax() * UT_X_NUM - 1;
    zmax = mFI_GetBlockZMax() * UT_Z_NUM - 1;
    if (xmax < 0 || zmax < 0) {
        return 0;
    }
    if (xmax >= W_UX_MAX) xmax = W_UX_MAX - 1;
    if (zmax >= W_UZ_MAX) zmax = W_UZ_MAX - 1;
    if (ux0) *ux0 = 0;
    if (uz0) *uz0 = 0;
    if (ux1) *ux1 = xmax;
    if (uz1) *uz1 = zmax;
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Terrain                                                                   */
/* ------------------------------------------------------------------------- */

/* Town ponds are still water (mCoBG_ATTRIBUTE_WATER) inside a rim of
 * flowing-water units; rivers never hold still water. */
static int near_still_water(int ux, int uz) {
    for (int dz = -2; dz <= 2; dz++) {
        for (int dx = -2; dx <= 2; dx++) {
            if (unit_get(ux + dx, uz + dz)->attr == mCoBG_ATTRIBUTE_WATER) {
                return 1;
            }
        }
    }
    return 0;
}

static const char* water_word(int attr, int ux, int uz) {
    u32 kind;

    if (attr == mCoBG_ATTRIBUTE_WATERFALL) {
        return "waterfall";
    }
    if (!field_is_room() && (attr == mCoBG_ATTRIBUTE_WATER ||
                             (attr >= mCoBG_ATTRIBUTE_RIVER_N && attr <= mCoBG_ATTRIBUTE_RIVER_NE &&
                              near_still_water(ux, uz)))) {
        return "pond";
    }
    if (attr >= mCoBG_ATTRIBUTE_RIVER_N && attr <= mCoBG_ATTRIBUTE_RIVER_NE) {
        return "river";
    }
    if (attr == mCoBG_ATTRIBUTE_SEA) {
        return "ocean";
    }
    kind = field_is_room() ? 0 : block_kind(ux >> 4, uz >> 4);
    if (kind & mRF_BLOCKKIND_POOL) {
        return "pond";
    }
    if (kind & mRF_BLOCKKIND_RIVER) {
        return "river";
    }
    if (kind & (mRF_BLOCKKIND_MARINE | mRF_BLOCKKIND_OCEAN)) {
        return "ocean";
    }
    return "water";
}

static const char* terrain_word(const WUnit* u, int ux, int uz) {
    int a = u->attr;

    if (!(u->flags & WU_VALID)) {
        return "edge of the area";
    }
    if (attr_is_water(a)) {
        return water_word(a, ux, uz);
    }
    if (field_is_room()) {
        return a == mCoBG_ATTRIBUTE_WOOD ? "wooden floor" : "floor";
    }
    switch (a) {
        case mCoBG_ATTRIBUTE_SOIL0:
        case mCoBG_ATTRIBUTE_SOIL1:
            return "dirt";
        case mCoBG_ATTRIBUTE_SOIL2:
            return "dirt path";
        case mCoBG_ATTRIBUTE_STONE:
            return "stone";
        case mCoBG_ATTRIBUTE_FLOOR:
            return "floor";
        case mCoBG_ATTRIBUTE_SAND:
            return "sand";
        case mCoBG_ATTRIBUTE_WOOD:
            return "wood";
        case mCoBG_ATTRIBUTE_WAVE:
        case 25:
        case 26:
        case 36:
        case 37:
        case 38:
            return "wet sand";
        case 27: case 28: case 29: case 30: case 31:
            return "wooden bridge";
        case 32: case 33: case 34: case 35:
            return "stone bridge";
        case 39: case 40: case 41: case 42: case 43: case 44: case 45: case 46:
        case 59: case 60: case 61: case 62:
            return "riverbank";
        case 47: case 48: case 49: case 50: case 55: case 56: case 57: case 58:
            return "cliff edge";
        case 51: case 52: case 53: case 54:
            return "tunnel";
        case 63:
            return "slope";
        default:
            return "grass";
    }
}

void pca_world_terrain_name(int ux, int uz, char* out, int size) {
    if (!out || size <= 0) {
        return;
    }
    if (!world_ready()) {
        w_copy(out, size, "");
        return;
    }
    w_copy(out, size, terrain_word(unit_get(ux, uz), ux, uz));
}

static int unit_flat(const WUnit* u) {
    return u->h[0] == u->h[1] && u->h[0] == u->h[2] && u->h[0] == u->h[3];
}

/* Notable terrain at a unit with nothing on it; PCA_CAT_NONE for plain ground. */
static int describe_terrain(const WUnit* u, int ux, int uz, char* out, int size) {
    int a = u->attr;

    if (attr_is_water(a)) {
        w_copy(out, size, water_word(a, ux, uz));
        w_capitalize(out);
        return PCA_CAT_WATER;
    }
    if (field_is_room()) {
        return PCA_CAT_NONE;
    }
    if (a >= 27 && a <= 30) {
        /* half deck, half water: never stood on (a pier tip, the side of a
         * diagonal bridge); the facing reader says "Bridge, leads ..." when
         * the deck continues past it */
        w_copy(out, size, "Bridge edge");
        return PCA_CAT_TERRAIN;
    }
    if (a >= 31 && a <= 35) {
        w_copy(out, size, "Bridge");
        return PCA_CAT_TERRAIN;
    }
    if ((a >= 47 && a <= 50) || (a >= 55 && a <= 58)) {
        w_copy(out, size, "Cliff edge");
        return PCA_CAT_TERRAIN;
    }
    if (a >= 51 && a <= 54) {
        w_copy(out, size, "Tunnel");
        return PCA_CAT_TERRAIN;
    }
    if (a >= 39 && a <= 42) {
        w_copy(out, size, "Riverbank");
        return PCA_CAT_TERRAIN;
    }
    if (attr_is_shore(a)) {
        w_copy(out, size, "Shoreline");
        return PCA_CAT_TERRAIN;
    }
    if (a == mCoBG_ATTRIBUTE_SAND) {
        w_copy(out, size, "Beach");
        return PCA_CAT_TERRAIN;
    }
    if ((a == mCoBG_ATTRIBUTE_STONE || a == mCoBG_ATTRIBUTE_WOOD) && u->center >= 5 && u->center <= 7 &&
        (block_kind(ux >> 4, uz >> 4) & mRF_BLOCKKIND_RAILROAD)) {
        w_copy(out, size, "Railroad tracks");
        return PCA_CAT_TERRAIN;
    }
    if (a == 63 || (!unit_flat(u) && !(u->flags & (WU_SLATE | WU_RAISED)) && !(a >= 43 && a <= 46) &&
                    !(a >= 59 && a <= 62))) {
        w_copy(out, size, "Slope");
        return PCA_CAT_TERRAIN;
    }
    return PCA_CAT_NONE;
}

/* ------------------------------------------------------------------------- */
/* Naming FG items                                                           */
/* ------------------------------------------------------------------------- */

static const char* const s_flower_names[9] = {
    "white pansies", "purple pansies", "yellow pansies", "white cosmos",  "pink cosmos",
    "blue cosmos",   "red tulips",     "white tulips",   "yellow tulips",
};

/* stage: 0 sapling, 1 small, 2 medium, 3 large, 4 grown, 5 grown with fruit */
static void tree_stage_name(char* out, int size, const char* sp, int stage) {
    const char* sep = sp[0] ? " " : "";

    switch (stage) {
        case 0:
            snprintf(out, size, "%s%ssapling", sp, sep);
            break;
        case 1:
            snprintf(out, size, "small %s%stree", sp, sep);
            break;
        case 2:
            snprintf(out, size, "medium %s%stree", sp, sep);
            break;
        case 3:
            snprintf(out, size, "large %s%stree", sp, sep);
            break;
        case 5:
            snprintf(out, size, "%s%stree with fruit", sp, sep);
            break;
        default:
            snprintf(out, size, "%s%stree", sp, sep);
            if (stage == 6 && pca_verbosity() >= 2) {
                w_append(out, size, ", ", "no fruit");
            }
            break;
    }
    w_capitalize(out);
}

static void tree_name(mActor_name_t it, char* out, int size) {
    static const struct {
        mActor_name_t base;
        const char* name;
    } fruit_trees[] = {
        { TREE_APPLE_SAPLING, "apple" }, { TREE_ORANGE_SAPLING, "orange" }, { TREE_PEACH_SAPLING, "peach" },
        { TREE_PEAR_SAPLING, "pear" },   { TREE_CHERRY_SAPLING, "cherry" },
    };
    static const mActor_name_t money_trees[] = {
        TREE_1000BELLS_SAPLING, TREE_10000BELLS_SAPLING, TREE_30000BELLS_SAPLING, TREE_100BELLS_SAPLING,
    };
    int spoil = g_pc_settings.access_spoilers;
    const char* s = NULL;

    switch (it) {
        case TREE_BEES:
            s = spoil ? "Tree with a beehive" : "Tree";
            break;
        case TREE_FTR:
            s = spoil ? "Tree hiding furniture" : "Tree";
            break;
        case TREE_PRESENT:
            s = spoil ? "Tree with a present" : "Tree";
            break;
        case TREE_BELLS:
            s = spoil ? "Tree hiding bells" : "Tree";
            break;
        case TREE_LIGHTS:
            s = "Tree with festive lights";
            break;
        case CEDAR_TREE_BEES:
            s = spoil ? "Cedar tree with a beehive" : "Cedar tree";
            break;
        case CEDAR_TREE_FTR:
            s = spoil ? "Cedar tree hiding furniture" : "Cedar tree";
            break;
        case CEDAR_TREE_BELLS:
            s = spoil ? "Cedar tree hiding bells" : "Cedar tree";
            break;
        case CEDAR_TREE_LIGHTS:
            s = "Cedar tree with festive lights";
            break;
        case GOLD_TREE_BEES:
            s = spoil ? "Golden tree with a beehive" : "Golden tree";
            break;
        case GOLD_TREE_FTR:
            s = spoil ? "Golden tree hiding furniture" : "Golden tree";
            break;
        case GOLD_TREE_BELLS:
            s = spoil ? "Golden tree hiding bells" : "Golden tree";
            break;
        case GOLD_TREE_SHOVEL:
            s = "Golden tree with a golden shovel";
            break;
        case GOLD_TREE:
            s = "Golden tree";
            break;
        case TREE_PALM_FRUIT:
            s = "Palm tree with coconuts";
            break;
        case DEAD_SAPLING:
            s = "Withered sapling";
            break;
        case DEAD_PALM_SAPLING:
            s = "Withered palm sapling";
            break;
        case DEAD_CEDAR_SAPLING:
            s = "Withered cedar sapling";
            break;
        case DEAD_GOLD_SAPLING:
            s = "Withered golden sapling";
            break;
        default:
            break;
    }
    if (s) {
        w_copy(out, size, s);
        return;
    }
    if (it >= TREE_SAPLING && it <= TREE) {
        tree_stage_name(out, size, "", it - TREE_SAPLING);
        return;
    }
    for (int i = 0; i < (int)(sizeof(fruit_trees) / sizeof(fruit_trees[0])); i++) {
        int off = it - fruit_trees[i].base;
        if (off >= 0 && off <= 7) {
            tree_stage_name(out, size, fruit_trees[i].name, off <= 3 ? off : (off == 7 ? 5 : 6));
            return;
        }
    }
    for (int i = 0; i < (int)(sizeof(money_trees) / sizeof(money_trees[0])); i++) {
        int off = it - money_trees[i];
        if (off >= 0 && off <= 4) {
            if (off == 4) {
                w_copy(out, size, "Money tree with bells");
            } else {
                tree_stage_name(out, size, spoil ? "money" : "", off);
            }
            return;
        }
    }
    if (it >= TREE_PALM_SAPLING && it <= TREE_PALM_NOFRUIT_2) {
        int off = it - TREE_PALM_SAPLING;
        tree_stage_name(out, size, "palm", off <= 3 ? off : 6);
        return;
    }
    if (it >= CEDAR_TREE_SAPLING && it <= CEDAR_TREE) {
        tree_stage_name(out, size, "cedar", it - CEDAR_TREE_SAPLING);
        return;
    }
    if (it >= GOLD_TREE_SAPLING && it <= GOLD_TREE_S2) {
        tree_stage_name(out, size, "golden", it - GOLD_TREE_SAPLING);
        return;
    }
    w_copy(out, size, "Tree");
}

static void signboard_name(mActor_name_t it, char* out, int size) {
    int no = it - SIGNBOARD_START;
    char pat[48];
    char who[32];
    Private_c* pr;

    w_copy(out, size, "Signboard");
    if (it == SIGNBOARD || no < 0 || no >= PLAYER_NUM * mPr_ORIGINAL_DESIGN_COUNT || pca_verbosity() < 1) {
        return;
    }
    pr = Save_GetPointer(private_data[no / mPr_ORIGINAL_DESIGN_COUNT]);
    pca_text_from_game(pat, sizeof(pat), pr->my_org[no % mPr_ORIGINAL_DESIGN_COUNT].name,
                       mNW_ORIGINAL_DESIGN_NAME_LEN, PCA_TXT_TRIM);
    if (!pat[0]) {
        return;
    }
    w_append(out, size, ", ", pat);
    if (pca_verbosity() >= 2 && !mPr_NullCheckPersonalID(&pr->player_ID)) {
        pca_text_from_game(who, sizeof(who), pr->player_ID.player_name, PLAYER_NAME_LEN, PCA_TXT_TRIM);
        if (who[0]) {
            w_append(out, size, " by ", who);
        }
    }
}

/* Scenery (ITEM0). Returns the category, or -1 when not handled. */
static int describe_item0(mActor_name_t it, char* out, int size) {
    int spoil = g_pc_settings.access_spoilers;

    if (IS_ITEM_GRASS(it)) {
        w_copy(out, size, "Weeds");
        return PCA_CAT_WEED;
    }
    if (IS_ITEM_GROWN_FLOWER(it)) {
        w_copy(out, size, s_flower_names[it - FLOWER_PANSIES0]);
        w_capitalize(out);
        return PCA_CAT_FLOWER;
    }
    if (IS_ITEM_FLOWER(it)) {
        snprintf(out, size, "%s sprouts", s_flower_names[it - FLOWER_LEAVES_PANSIES0]);
        w_capitalize(out);
        return PCA_CAT_FLOWER;
    }
    if (it == FLOWER_SEED) {
        w_copy(out, size, "Flower seed");
        return PCA_CAT_FLOWER;
    }
    if (it >= TREE_STUMP001 && it <= TREE_STUMP004) {
        w_copy(out, size, "Tree stump");
        return PCA_CAT_TREE;
    }
    if (it >= TREE_PALM_STUMP001 && it <= TREE_PALM_STUMP004) {
        w_copy(out, size, "Palm stump");
        return PCA_CAT_TREE;
    }
    if (it >= CEDAR_TREE_STUMP001 && it <= CEDAR_TREE_STUMP004) {
        w_copy(out, size, "Cedar stump");
        return PCA_CAT_TREE;
    }
    if (it >= GOLD_TREE_STUMP001 && it <= GOLD_TREE_STUMP004) {
        w_copy(out, size, "Golden tree stump");
        return PCA_CAT_TREE;
    }
    if (IS_ITEM_STONE_TC(it)) {
        w_copy(out, size, spoil ? "Money rock" : "Rock");
        return PCA_CAT_ROCK;
    }
    if (IS_ITEM_STONE(it)) {
        w_copy(out, size, "Rock");
        return PCA_CAT_ROCK;
    }
    if (ITEM_IS_HOLE(it) || it == HOLE_SHINE) {
        w_copy(out, size, "Hole");
        return PCA_CAT_BURIED;
    }
    if (ITEM_IS_BURIED_PITFALL_HOLE(it) || ITEM_IS_BURIED_PITFALL_HOLE_RSV(it)) {
        /* drawn as the same crack as buried items (gaps C3) */
        if (spoil) {
            w_copy(out, size, "Pitfall");
            return PCA_CAT_DANGER;
        }
        w_copy(out, size, "Buried spot");
        return PCA_CAT_BURIED;
    }
    if (it == SHINE_SPOT) {
        w_copy(out, size, "Glowing spot");
        return PCA_CAT_BURIED;
    }
    if (it == FENCE0 || it == FENCE1) {
        w_copy(out, size, "Fence");
        return PCA_CAT_TERRAIN;
    }
    if (it == WOOD_FENCE) {
        w_copy(out, size, "Wooden fence");
        return PCA_CAT_TERRAIN;
    }
    if (it == MESSAGE_BOARD0 || it == MESSAGE_BOARD1) {
        w_copy(out, size, "Bulletin board");
        return PCA_CAT_SIGN;
    }
    if (it == MAP_BOARD0 || it == MAP_BOARD1) {
        w_copy(out, size, "Town map");
        return PCA_CAT_SIGN;
    }
    if (it == MUSIC_BOARD0 || it == MUSIC_BOARD1) {
        w_copy(out, size, "Town tune board");
        return PCA_CAT_SIGN;
    }
    if (ITEM_IS_SIGNBOARD(it)) {
        signboard_name(it, out, size);
        return PCA_CAT_SIGN;
    }
    if (it == HONEYCOMB) {
        w_copy(out, size, "Honeycomb");
        return PCA_CAT_ITEM;
    }
    if (IS_ITEM_TREE(it) || IS_ITEM_GROWN_TREE(it)) {
        tree_name(it, out, size);
        return PCA_CAT_TREE;
    }
    return -1;
}

/* Villager whose nameplate stands at (ux, uz), 0 if none. */
static u16 nameplate_owner(int ux, int uz) {
    for (int i = 0; i < ANIMAL_NUM_MAX; i++) {
        Animal_c* a = Save_GetPointer(animals[i]);
        Anmhome_c* h = &a->home_info;

        if (ITEM_NAME_GET_TYPE(a->id.npc_id) != NAME_TYPE_NPC || h->block_x == 0xFF) {
            continue;
        }
        if (h->block_x * UT_X_NUM + h->ut_x - 1 == ux && h->block_z * UT_Z_NUM + h->ut_z == uz) {
            return a->id.npc_id;
        }
    }
    return 0;
}

/* Props and their spawned placeholders. Returns the category or -1. */
static int describe_prop(mActor_name_t it, int ux, int uz, char* out, int size) {
    if (it >= ACTOR_PROP_MAILBOX0 && it <= ACTOR_PROP_MAILBOX3) {
        owned_name(it - ACTOR_PROP_MAILBOX0, "mailbox", out, size);
        return PCA_CAT_SIGN;
    }
    if (ITEM_IS_DUMMY_MAILBOX(it)) {
        owned_name(it - DUMMY_MAILBOX0, "mailbox", out, size);
        return PCA_CAT_SIGN;
    }
    if ((it >= ACTOR_PROP_HANIWA0 && it <= ACTOR_PROP_HANIWA3) || (it >= DUMMY_HANIWA0 && it <= DUMMY_HANIWA3)) {
        w_copy(out, size, pca_verbosity() >= 2 ? "Gyroid, save point" : "Gyroid");
        return PCA_CAT_SIGN;
    }
    if (it >= SNOWMAN0 && it <= SNOWMAN8) {
        w_copy(out, size, "Snowman");
        return PCA_CAT_SIGN;
    }
    if (it == ETC_SNOWMAN_BALL_A || it == ETC_SNOWMAN_BALL_B) {
        w_copy(out, size, "Snowball");
        return PCA_CAT_SIGN;
    }
    if (it == ACTOR_PROP_VILLAGER_SIGNBOARD || it == DUMMY_NAMEPLATE) {
        u16 npc = nameplate_owner(ux, uz);
        if (npc) {
            villager_named(npc, "nameplate", "Nameplate", out, size);
        } else {
            w_copy(out, size, "Nameplate");
        }
        return PCA_CAT_SIGN;
    }
    return -1;
}

static const char* floor_word(int floor) {
    switch (floor) {
        case 1:
            return "upstairs";
        case 2:
            return "basement";
        default:
            return "main floor";
    }
}

/* ------------------------------------------------------------------------- */
/* Museum exhibits (gaps G4): only the fossil room keeps them in FG          */
/* ------------------------------------------------------------------------- */

/* Painting units (aMP_art_data_table, ac_museum_picture.c:69-83). The talk
 * point is the north edge of unit (x + 1, z + 1), facing north (:119-144),
 * so the faced unit (x + 1, z) names the painting. */
static const u8 s_art_pos[mMmd_ART_NUM][2] = {
    { 7, 1 }, { 1, 9 }, { 11, 5 }, { 9, 1 },  { 5, 9 },  { 3, 1 },  { 3, 9 }, { 1, 5 },
    { 3, 5 }, { 11, 9 }, { 11, 1 }, { 13, 5 }, { 13, 9 }, { 9, 5 }, { 5, 1 },
};

/* Info sign standing units (kanban_pos, ac_museum_fish.c:654-667 and
 * ac_museum_insect.c:734-745): stand on them facing north and press A. */
static const u8 s_fish_sign[5][2] = { { 6, 7 }, { 11, 7 }, { 6, 13 }, { 11, 13 }, { 12, 1 } };
static const u8 s_insect_sign[6][2] = { { 3, 1 }, { 10, 1 }, { 5, 7 }, { 9, 7 }, { 4, 13 }, { 8, 13 } };

/* Which fish / insects each sign lists (Museum_*_Set_Msg*Info). */
static const s8 s_fish_groups[5][10] = {
    { aGYO_TYPE_CRUCIAN_CARP, aGYO_TYPE_BROOK_TROUT, aGYO_TYPE_CARP, aGYO_TYPE_KOI, aGYO_TYPE_BARBEL_STEED,
      aGYO_TYPE_BITTERLING, aGYO_TYPE_EEL, aGYO_TYPE_GOLDFISH, aGYO_TYPE_POPEYED_GOLDFISH, aGYO_TYPE_KILLIFISH },
    { aGYO_TYPE_CATFISH, aGYO_TYPE_GIANT_CATFISH, aGYO_TYPE_LOACH, aGYO_TYPE_BLUEGILL, aGYO_TYPE_SMALL_BASS,
      aGYO_TYPE_BASS, aGYO_TYPE_LARGE_BASS, aGYO_TYPE_FRESHWATER_GOBY, aGYO_TYPE_FROG, -1 },
    { aGYO_TYPE_DACE, aGYO_TYPE_PALE_CHUB, aGYO_TYPE_POND_SMELT, aGYO_TYPE_SWEETFISH, aGYO_TYPE_CHERRY_SALMON,
      aGYO_TYPE_RAINBOW_TROUT, aGYO_TYPE_LARGE_CHAR, aGYO_TYPE_STRINGFISH, aGYO_TYPE_CRAWFISH, -1 },
    { aGYO_TYPE_GIANT_SNAKEHEAD, aGYO_TYPE_GUPPY, aGYO_TYPE_ANGELFISH, aGYO_TYPE_PIRANHA, aGYO_TYPE_AROWANA,
      aGYO_TYPE_ARAPAIMA, -1, -1, -1, -1 },
    { aGYO_TYPE_SALMON, aGYO_TYPE_COELACANTH, aGYO_TYPE_JELLYFISH, aGYO_TYPE_SEA_BASS, aGYO_TYPE_RED_SNAPPER,
      aGYO_TYPE_BARRED_KNIFEJAW, -1, -1, -1, -1 },
};
static const s8 s_insect_groups[6][7] = {
    { 22, 4, 21, 29, 38, 20, 7 }, { 31, 30, 19, 5, 23, 6, -1 }, { 0, 25, 26, 1, 27, 2, -1 },
    { 32, 34, 37, 3, 24, 39, -1 }, { 35, 8, 33, 9, 10, 11, 12 }, { 15, 16, 18, 17, 13, 14, 36 },
};

/* Names a museum exhibit faced from its reading spot; fills `hint` with how
 * to read it. Returns the category, or -1. Read-only (mMmd_*Info). */
static int museum_exhibit(int scene, int ux, int uz, char* out, int size, char* hint, int hsize) {
    char nm[64];
    int shown = 0;
    int total = 0;

    if (scene == SCENE_MUSEUM_ROOM_PAINTING) {
        for (int i = 0; i < mMmd_ART_NUM; i++) {
            if (ux != s_art_pos[i][0] + 1 || uz != s_art_pos[i][1]) {
                continue;
            }
            if (mMmd_IS_DONATED(mMmd_ArtInfo(i))) {
                pca_text_item_name(nm, sizeof(nm), (u16)(FTR_START(FTR_SUM_ART01) + FTR_NO_2_IDX(i)));
                w_copy(out, size, nm[0] ? nm : "Painting");
                w_capitalize(out);
            } else {
                /* numbered as the tracker lists it, so an arrival there and
                 * this read name it the same way */
                snprintf(out, size, "Empty frame %d", i + 1);
            }
            w_copy(hint, hsize, s_hint_north);
            return PCA_CAT_SIGN;
        }
        return -1;
    }
    if (scene == SCENE_MUSEUM_ROOM_FISH) {
        for (int i = 0; i < 5; i++) {
            if (ux != s_fish_sign[i][0] || uz != s_fish_sign[i][1] - 1) {
                continue;
            }
            for (int j = 0; j < 10 && s_fish_groups[i][j] >= 0; j++) {
                total++;
                shown += mMmd_FishInfo(s_fish_groups[i][j]) != 0;
            }
            snprintf(out, size, "Fish tank sign %d, %d of %d on display", i + 1, shown, total);
            w_copy(hint, hsize, s_hint_north);
            return PCA_CAT_SIGN;
        }
        return -1;
    }
    if (scene == SCENE_MUSEUM_ROOM_INSECT) {
        for (int i = 0; i < 6; i++) {
            if (ux != s_insect_sign[i][0] || uz != s_insect_sign[i][1] - 1) {
                continue;
            }
            for (int j = 0; j < 7 && s_insect_groups[i][j] >= 0; j++) {
                total++;
                shown += mMmd_InsectInfo(s_insect_groups[i][j]) != 0;
            }
            snprintf(out, size, "Insect display sign %d, %d of %d on display", i + 1, shown, total);
            w_copy(hint, hsize, s_hint_north);
            return PCA_CAT_SIGN;
        }
    }
    return -1;
}

/* Undonated fossil stands are placeholder furniture (m_museum_display.c:240-306). */
static int is_fossil_dummy(mActor_name_t ftr) {
    return ftr >= FTR_START(FTR_DIN_TRIKERA_DUMMY) && ftr <= FTR_END(FTR_DIN_DUMMY);
}

/* Direction the front of the furniture covering (ux, uz) faces (PCA_DIR_*,
 * same order as mRmTp_DIRECT_*), from its FG anchor's rotation; -1 unknown. */
static int ftr_front_dir(int ux, int uz, mActor_name_t ftr) {
    for (int dz = -1; dz <= 1; dz++) {
        for (int dx = -1; dx <= 1; dx++) {
            mRmTp_FtrPlaceInfoOne_t place[mRmTp_FTR_UNIT_MAX];
            mActor_name_t a = fg_at(ux + dx, uz + dz);

            if (!ITEM_IS_FTR(a) || (a & ~3) != (ftr & ~3)) {
                continue;
            }
            mRmTp_GetFurnitureData(a, ux + dx, uz + dz, place);
            for (int i = 0; i < mRmTp_FTR_UNIT_MAX; i++) {
                if (place[i].exists && place[i].ut_x == ux && place[i].ut_z == uz) {
                    return FTR_GET_ROTATION(a) & 3;
                }
            }
        }
    }
    return -1;
}

/* Fossil stands, same index as mMmd_FossilInfo. fg: the stand's FG anchor
 * (mMmd_museum_fossil_data, m_museum_display.c:240-273); talk: the unit A
 * reads it at and the side it is read from (aMF_fossil_data_table,
 * ac_museum_fossil.c:43-55): within 42.5 of the talk unit's centre, facing
 * north for a south stand, east for a west one, west for an east one
 * (mRmTp_CheckTalkAble, m_room_type.c:2167). The tracker keeps the same
 * talk table. */
static const u8 s_fossil_fg[mMmd_FOSSIL_NUM][2] = {
    { 5, 2 },  { 1, 2 },  { 3, 2 },  { 9, 2 },   { 13, 2 },  { 11, 2 },  { 5, 10 }, { 1, 10 }, { 3, 10 },
    { 10, 6 }, { 13, 5 }, { 11, 5 }, { 6, 6 },   { 6, 5 },   { 6, 7 },   { 9, 10 }, { 11, 10 }, { 13, 10 },
    { 2, 7 },  { 2, 5 },  { 6, 8 },  { 7, 8 },   { 8, 8 },   { 9, 8 },   { 10, 8 },
};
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

/* Fossil stand whose furniture covers (ux, uz), -1 when none. */
static int fossil_stand_at(int ux, int uz) {
    for (int i = 0; i < mMmd_FOSSIL_NUM; i++) {
        mRmTp_FtrPlaceInfoOne_t place[mRmTp_FTR_UNIT_MAX];
        int ax = s_fossil_fg[i][0];
        int az = s_fossil_fg[i][1];
        mActor_name_t a;

        if (abs(ax - ux) > 2 || abs(az - uz) > 2) {
            continue;
        }
        a = fg_at(ax, az);
        if (!ITEM_IS_FTR(a)) {
            continue;
        }
        if (ax == ux && az == uz) {
            return i;
        }
        mRmTp_GetFurnitureData(a, ax, az, place);
        for (int k = 0; k < mRmTp_FTR_UNIT_MAX; k++) {
            if (place[k].exists && place[k].ut_x == ux && place[k].ut_z == uz) {
                return i;
            }
        }
    }
    return -1;
}

/* "T. rex skull", or "T. rex skull stand, empty" (each empty stand shows the
 * outline of the fossil it waits for); hint: where A reads it. */
static void fossil_describe(int i, char* out, int size, char* hint, int hsize) {
    static const char* const side[4] = { "south", "east", "north", "west" }; /* mRmTp_DIRECT_* */
    static const char* const face[4] = { "north", "west", "south", "east" };
    int dir = s_fossil_talk[i][2] & 3;
    int sx = s_fossil_talk[i][0] + s_dx4[dir];
    int sz = s_fossil_talk[i][1] + s_dz4[dir];
    const ACTOR* pa = (const ACTOR*)cur_player();
    char nm[64];
    int ux;
    int uz;
    s16 yaw = 0;

    pca_text_item_name(nm, sizeof(nm), (u16)(FTR_DINO_START + (i << 2)));
    if (!nm[0]) {
        snprintf(nm, sizeof(nm), "fossil %d", i + 1);
    }
    if (mMmd_IS_DONATED(mMmd_FossilInfo(i))) {
        w_copy(out, size, nm);
    } else {
        snprintf(out, size, "%s stand, empty", nm);
    }
    w_capitalize(out);
    if (hint == NULL || hsize <= 0) {
        return;
    }
    if (pa != NULL && player_unit(&ux, &uz, &yaw) && ux == sx && uz == sz) {
        float dx = s_fossil_talk[i][0] * 40.0f + 20.0f - pa->world.position.x;
        float dz = s_fossil_talk[i][1] * 40.0f + 20.0f - pa->world.position.z;

        if (dx * dx + dz * dz >= 42.5f * 42.5f) {
            snprintf(hint, hsize, "walk up to it facing %s, then press Space", face[dir]);
        } else if (abs((s16)(yaw - (s16)(((dir + 2) & 3) * 0x4000))) < 0x1000) {
            w_copy(hint, hsize, "press Space to read"); /* inside the game's 22.5-degree sector */
        } else {
            snprintf(hint, hsize, "face %s, then press Space", face[dir]);
        }
    } else if (pa != NULL && player_unit(&ux, &uz, &yaw) &&
               ((dir == mRmTp_DIRECT_SOUTH || dir == mRmTp_DIRECT_NORTH) ? (uz == sz && abs(ux - sx) <= 2)
                                                                         : (ux == sx && abs(uz - sz) <= 2))) {
        /* already on the reading side, in front of the stand's other half:
         * A works only within 42.5 of the talk unit, so say where to step */
        char off[32];

        pca_describe_offset(sx - ux, sz - uz, off, sizeof(off));
        snprintf(hint, hsize, "step %s, then press Space facing %s", off, face[dir]);
    } else {
        snprintf(hint, hsize, "read from its %s side, facing %s", side[dir], face[dir]);
    }
}

/* Able Sisters' display stands are collision only (aNI_SetMoveBg,
 * ac_needlework_indoor.c:74-112): mannequins at units 4-7 of row 2,
 * umbrella stands at units 4-7 of row 4, numbered west to east. Returns
 * 0-3 mannequins, 4-7 umbrella stands, -1 none. */
static int display_stand_at(int ux, int uz) {
    if (CLIP(needlework_indoor_clip) == NULL || ux < 4 || ux > 7 || (uz != 2 && uz != 4)) {
        return -1;
    }
    return (uz == 4 ? mNW_CLOTH_DESIGN_NUM : 0) + (ux - 4);
}

/* "Mannequin 2 of 4, <design>" (the designs on show are the shop's saved
 * ones, aNI_CopyAllData). */
static void display_stand_name(int i, char* out, int size) {
    char nm[48];

    nm[0] = '\0';
    pca_text_from_game(nm, sizeof(nm), Save_Get(needlework).original_design[i & 7].name,
                       mNW_ORIGINAL_DESIGN_NAME_LEN, PCA_TXT_TRIM);
    snprintf(out, size, "%s %d of 4%s%s", i < mNW_CLOTH_DESIGN_NUM ? "Mannequin" : "Umbrella stand", (i & 3) + 1,
             nm[0] ? ", " : "", nm);
}

/* Every house size's door data lists the basement, but the stairs exist only
 * in the medium and larger main floors of a house that has one
 * (aMI_MakeStepData, ac_my_indoor.c:321-327): 0 for a door to nowhere. */
int pca_world_warp_present(u16 it) {
    GAME_PLAY* play = cur_play();
    mActor_name_t field;
    int n = it - DOOR_START;
    int next;
    int cur;

    if (ITEM_NAME_GET_TYPE(it) != NAME_TYPE_WARP || it >= EXIT_DOOR || play == NULL ||
        play->door_info.door_data_p == NULL || n < 0 || n >= play->door_info.num_doors) {
        return 1;
    }
    next = play->door_info.door_data_p[n].next_scene_id;
    cur = play->scene_id;
    if (mFI_GetPlayerHouseFloorNo(next) != 2 || mFI_GetPlayerHouseFloorNo(cur) == 2) {
        return 1;
    }
    if (cur != SCENE_MY_ROOM_M && cur != SCENE_MY_ROOM_L && cur != SCENE_MY_ROOM_LL1) {
        return 0;
    }
    field = mFI_GetFieldId();
    if (!mFI_IS_PLAYER_ROOM(field)) {
        return 1; /* not a player room field: leave it to the game */
    }
    return Save_Get(homes[mFI_GET_PLAYER_ROOM_NO(field) & 3]).flags.has_basement != 0;
}

/* Indoor stairs, doors and exits (WARP units). */
static void warp_name(mActor_name_t it, char* out, int size) {
    GAME_PLAY* play = cur_play();
    int n = it - DOOR_START;

    if (it >= EXIT_DOOR) {
        w_copy(out, size, "Exit");
        return;
    }
    if (play == NULL || play->door_info.door_data_p == NULL || n < 0 || n >= play->door_info.num_doors) {
        w_copy(out, size, "Door");
        return;
    }
    {
        int next = play->door_info.door_data_p[n].next_scene_id;
        int cur = play->scene_id;
        int cf = mFI_GetPlayerHouseFloorNo(cur);
        int nf = mFI_GetPlayerHouseFloorNo(next);

        if (cf >= 0 && nf >= 0 && cf != nf) {
            /* floors: 0 main, 1 upstairs, 2 basement */
            if (nf == 1) {
                w_copy(out, size, "Stairs up to the second floor");
            } else if (nf == 2) {
                w_copy(out, size, "Stairs down to the basement");
            } else {
                w_copy(out, size, cf == 2 ? "Stairs up to the main floor" : "Stairs down to the main floor");
            }
        } else if (cur == SCENE_DEPART && next == SCENE_DEPART_2) {
            w_copy(out, size, "Stairs up to the second floor");
        } else if (cur == SCENE_DEPART_2 && next == SCENE_DEPART) {
            w_copy(out, size, "Stairs down to the first floor");
        } else if (next >= 0 && next < SCENE_NUM && next != SCENE_TEST2) {
            snprintf(out, size, "Door to %s", pca_scene_name(next));
        } else {
            w_copy(out, size, "Door");
        }
    }
}

/* "switched on" / "switched off" for a lamp or TV on room unit (ux, uz) (the
 * pieces a tap flips, which start off when placed: aMR_GetSwitchBit), NULL
 * for anything else or without the room's TARGET_PC accessor. */
static const char* ftr_switch_word(int ux, int uz) {
#ifdef aMR_PC_FTR_INFO
    mActor_name_t ftr = RSV_NO;
    int id = -1;
    u16 inter = 0;
    int on = 0;
    int code = 0;

    if (aMR_CLIP == NULL || aMR_CLIP->unitNum2ftrItemNoftrId_proc == NULL || ux < 0 || uz < 0 ||
        ux >= UT_X_NUM || uz >= UT_Z_NUM || mFI_BkNum2UtFGTop_layer(0, 0, mCoBG_LAYER0) == NULL ||
        !aMR_CLIP->unitNum2ftrItemNoftrId_proc(&ftr, &id, ux, uz, mCoBG_LAYER0) || !ITEM_IS_FTR(ftr) ||
        !aMR_PcFtrInfo(id, &inter, &on, &code)) {
        return NULL;
    }
    if (aFTR_CHECK_INTERACTION(inter, aFTR_INTERACTION_TYPE_TOGGLE) ||
        aFTR_CHECK_INTERACTION(inter, aFTR_INTERACTION_TYPE_START_DISABLED)) {
        return on ? "switched on" : "switched off";
    }
#else
    (void)ux;
    (void)uz;
#endif
    return NULL;
}

/* Shop goods with price, Redd's goods, lost and found, museum exhibits,
 * furniture. Returns the category or -1 when nothing room-specific is there. */
static int describe_room(int ux, int uz, mActor_name_t it, char* out, int size, char* hint, int hsize) {
    GAME_PLAY* play = cur_play();
    char nm[64];
    char price[32];
    mActor_name_t ftr;
    int anchor;
    int cat;

    if (ux < 0 || uz < 0 || ux >= UT_X_NUM || uz >= UT_Z_NUM) {
        return -1;
    }
    if (play != NULL && mSc_IS_SCENE_MUSEUM_ROOM(play->scene_id) &&
        (cat = museum_exhibit(play->scene_id, ux, uz, out, size, hint, hsize)) >= 0) {
        return cat;
    }
    if (it >= RSV_SHOP_SOLD_PAPER && it <= RSV_SHOP_SOLD_SIGNBOARD) {
        w_copy(out, size, "Sold out");
        return PCA_CAT_ITEM;
    }
    if (CLIP(shop_design_clip) != NULL && CLIP(shop_design_clip)->unitNum2ItemNo_proc != NULL) {
        mActor_name_t goods = CLIP(shop_design_clip)->unitNum2ItemNo_proc(ux, uz);

        if (goods != EMPTY_NO && goods != RSV_NO) {
            item_name(goods, nm, sizeof(nm));
            if (Common_Get(tanuki_shop_status) == mSP_TANUKI_SHOP_STATUS_FUKUBIKI) {
                /* raffle days: the floor holds only the prizes and A on any of
                 * them starts the raffle talk, not a sale (ac_shop_design.c:283,
                 * ac_npc_shop_common.c:1211) */
                snprintf(out, size, "%s, raffle prize", nm);
            } else {
                /* what Nook quotes (aNSC_set_item_str) */
                pca_fmt_bells(price, sizeof(price), mSP_ItemNo2ItemPrice(goods));
                snprintf(out, size, "%s, %s", nm, price);
            }
            return PCA_CAT_ITEM;
        }
    }
    if (CLIP(broker_design_clip) != NULL && CLIP(broker_design_clip)->get_no_proc != NULL) {
        mActor_name_t goods = CLIP(broker_design_clip)->get_no_proc(ux, uz);

        if (ITEM_IS_FTR(goods)) {
            item_name(goods, nm, sizeof(nm));
            pca_fmt_bells(price, sizeof(price), mSP_ItemNo2ItemPrice(goods) * 4);
            snprintf(out, size, "%s, %s", nm, price);
            return PCA_CAT_ITEM;
        }
    }
    if (play && play->scene_id == SCENE_POLICE_BOX && ITEM_IS_RSVPOLICE(it)) {
        int slot = it - RSV_POLICE_ITEM_0;
        mActor_name_t lost = slot < mPB_POLICE_BOX_ITEM_STORAGE_COUNT ? Save_Get(police_box).keep_items[slot] : EMPTY_NO;

        if (lost == EMPTY_NO || lost == RSV_NO) {
            return PCA_CAT_NONE;
        }
        item_name(lost, nm, sizeof(nm));
        snprintf(out, size, "%s, lost and found", nm);
        return PCA_CAT_ITEM;
    }
    if (ITEM_NAME_GET_TYPE(it) == NAME_TYPE_WARP) {
        if (!pca_world_warp_present(it)) {
            return -1; /* no stairs built there: the wall or floor it is */
        }
        warp_name(it, out, size);
        return PCA_CAT_DOOR;
    }
    if (it == RSV_WALL_NO) {
        w_copy(out, size, "Wall");
        return PCA_CAT_TERRAIN;
    }
    if (play != NULL && play->scene_id == SCENE_MUSEUM_ROOM_FOSSIL && (cat = fossil_stand_at(ux, uz)) >= 0) {
        fossil_describe(cat, out, size, hint, hsize);
        return PCA_CAT_SIGN; /* every unit of a stand, as the tracker lists it */
    }
    if (play != NULL && play->scene_id == SCENE_NEEDLEWORK && (cat = display_stand_at(ux, uz)) >= 0) {
        display_stand_name(cat, out, size);
        if (hint != NULL) {
            /* A with the stand ahead (forward_ut_pos) calls Mabel over about
             * that design (player_buy, ac_npc_needlework_schedule.c_inc:58) */
            w_copy(hint, hsize, "press Space to ask Mabel about it");
        }
        return PCA_CAT_ITEM;
    }
    if (room_ftr_at(ux, uz, &ftr, &anchor)) {
        mActor_name_t* top = mFI_BkNum2UtFGTop_layer(0, 0, mCoBG_LAYER1);
        const char* sw;
        int front;

        if (is_fossil_dummy(ftr)) {
            w_copy(out, size, "Empty fossil stand");
            return anchor ? PCA_CAT_FURNITURE : PCA_CAT_NONE;
        }
        item_name(ftr, out, size);
        /* the front side matters for using furniture (gaps G5) */
        front = ftr_front_dir(ux, uz, ftr);
        if (front >= 0 && hint != NULL) {
            snprintf(hint, hsize, "front faces %s", s_dir_words[front]);
        }
        /* lit or dark is plain to see; only F and C say it (the hint), so a
         * tap's own "Snowman lamp off" is not followed by a facing read */
        sw = hint != NULL ? ftr_switch_word(ux, uz) : NULL;
        if (sw != NULL) {
            char tmp[64];

            if (hint[0]) {
                snprintf(tmp, sizeof(tmp), "%s, %s", sw, hint);
            } else {
                snprintf(tmp, sizeof(tmp), "%s", sw);
            }
            w_copy(hint, hsize, tmp);
        }
        if (top != NULL) {
            mActor_name_t on = top[uz * UT_X_NUM + ux];
            if (on != EMPTY_NO && on != RSV_NO && (ITEM_IS_FTR(on) || ITEM_IS_ITEM1(on))) {
                pca_text_item_name(nm, sizeof(nm), on);
                if (nm[0]) {
                    w_append(out, size, ", with ", nm);
                    w_append(out, size, " ", "on top");
                }
            }
        }
        return anchor ? PCA_CAT_FURNITURE : PCA_CAT_NONE;
    }
    if (ITEM_IS_ITEM1(it)) {
        item_name(it, out, size);
        return PCA_CAT_ITEM;
    }
    return -1;
}

/* Any FG value. Returns the category or -1 when it names nothing. */
static int describe_item(mActor_name_t it, int ux, int uz, char* out, int size) {
    WStructInfo si;
    int cat;

    if (it == EMPTY_NO || it == RSV_NO) {
        return -1;
    }
    switch (ITEM_NAME_GET_TYPE(it)) {
        case NAME_TYPE_ITEM0:
            return describe_item0(it, out, size);
        case NAME_TYPE_FTR0:
        case NAME_TYPE_FTR1:
            item_name(it, out, size);
            return IS_ITEM_HANIWA(it) ? PCA_CAT_SIGN : PCA_CAT_ITEM;
        case NAME_TYPE_ITEM1:
            item_name(it, out, size);
            return PCA_CAT_ITEM;
        case NAME_TYPE_WARP:
            if (!pca_world_warp_present(it)) {
                return -1;
            }
            warp_name(it, out, size);
            return PCA_CAT_DOOR;
        case NAME_TYPE_ITEM2:
        case NAME_TYPE_PROPS:
            return describe_prop(it, ux, uz, out, size);
        default:
            break;
    }
    if (!field_is_room() && struct_classify(it, ux, uz, &si)) {
        struct_name(&si, out, size);
        return si.cat;
    }
    cat = describe_prop(it, ux, uz, out, size);
    if (cat >= 0) {
        return cat;
    }
    switch (it) {
        case RSV_TREE:
            w_copy(out, size, "Tree");
            return PCA_CAT_TREE;
        case RSV_HOLE:
            w_copy(out, size, "Hole");
            return PCA_CAT_BURIED;
        case RSV_SIGNBOARD:
            w_copy(out, size, "Signboard");
            return PCA_CAT_SIGN;
        case RSV_BRIDGE0:
        case RSV_BRIDGE1:
            w_copy(out, size, "Bridge");
            return PCA_CAT_POI;
        case RSV_WALL_NO:
            w_copy(out, size, "Wall");
            return PCA_CAT_TERRAIN;
        default:
            return -1;
    }
}

/* Name of the structure whose door unit (ux, uz) is, plus its DK_* kind; 0
 * when the unit is not a door. */
static int door_at(int ux, int uz, char* out, int size, int* kind) {
    const WUnit* u = unit_get(ux, uz);
    WStructInfo si;
    int ax;
    int az;

    if (u->ddx == W_NO_ANCHOR || field_is_room()) {
        return 0;
    }
    ax = ux + u->ddx;
    az = uz + u->ddz;
    if (!struct_classify(fg_at(ax, az), ax, az, &si) || si.door == DK_NONE) {
        return 0;
    }
    struct_name(&si, out, size);
    w_append(out, size, " ", "door");
    if (kind) {
        *kind = si.door;
    }
    return 1;
}

/* Full description of a unit. Returns the category; PCA_CAT_NONE with a
 * non-empty name for secondary units of multi-unit things (the far half of a
 * bed) so scanners can skip them. Outdoor structure footprint units (blank
 * FG) return the structure's category (BUILDING / POI) with its name. `hint`
 * (may be NULL) receives how to use the thing: reading spots, doors,
 * furniture front. */
static int describe_unit_hint(int ux, int uz, char* out, int size, char* hint, int hsize) {
    const WUnit* u = unit_get(ux, uz);
    char tmp[64];
    mActor_name_t it;
    int room;
    int cat;
    int kind = DK_NONE;

    out[0] = '\0';
    if (hint == NULL || hsize <= 0) {
        hint = tmp;
        hsize = sizeof(tmp);
    }
    hint[0] = '\0';
    if (!(u->flags & WU_VALID)) {
        return PCA_CAT_NONE;
    }
    room = field_is_room();
    it = fg_at(ux, uz);
    if (room) {
        cat = describe_room(ux, uz, it, out, size, hint, hsize);
        if (cat >= 0) {
            return cat;
        }
        hint[0] = '\0';
    } else if (it != EMPTY_NO && it != RSV_NO && mFI_UtNum2DepositGet(ux, uz)) {
        /* buried: the game shows only a crack */
        w_copy(out, size, "Buried spot");
        if (g_pc_settings.access_spoilers) {
            char nm[64];
            item_name(it, nm, sizeof(nm));
            w_append(out, size, ", ", nm);
        }
        return PCA_CAT_BURIED;
    }
    cat = describe_item(it, ux, uz, out, size);
    if (cat >= 0) {
        if (it == MESSAGE_BOARD0 || it == MESSAGE_BOARD1 || (it >= MAP_BOARD0 && it <= MUSIC_BOARD1)) {
            /* boards open only facing north (m_submenu.c:286-310, gaps G14) */
            w_copy(hint, hsize, s_hint_north);
        }
        return cat;
    }
    out[0] = '\0';
    if (!room && door_at(ux, uz, out, size, &kind)) {
        w_copy(hint, hsize, door_hint(kind, 0));
        return PCA_CAT_DOOR;
    }
    out[0] = '\0';
    if (u->adx != W_NO_ANCHOR) {
        WStructInfo si;
        int ax = ux + u->adx;
        int az = uz + u->adz;

        if (struct_classify(fg_at(ax, az), ax, az, &si)) {
            struct_name(&si, out, size);
            /* footprints hold RSV_NO: report the structure's own category so
             * nav treats the unit as part of the building. The tracker skips
             * blank outdoor units, so it never lists these twice; any other
             * FG value here stays a secondary unit (NONE) for it to skip. */
            return (it == EMPTY_NO || it == RSV_NO) ? si.cat : PCA_CAT_NONE;
        }
    }
    if (room) {
        int raised = room_raised(u);

        if (raised) {
            /* the same word the facing reader uses for a step it can't take */
            w_copy(out, size, raised == 1 ? "Counter" : "Wall");
            return PCA_CAT_TERRAIN;
        }
    }
    return describe_terrain(u, ux, uz, out, size);
}

/* Goods on display indoors (shop and Redd's goods, sold-out spots, lost and
 * found): they sit on raised tables, so no ground or wall word follows
 * their name. */
static int room_goods_at(int ux, int uz) {
    GAME_PLAY* play = cur_play();
    mActor_name_t it;

    if (!field_is_room() || ux < 0 || uz < 0 || ux >= UT_X_NUM || uz >= UT_Z_NUM) {
        return 0;
    }
    it = fg_at(ux, uz);
    if (it >= RSV_SHOP_SOLD_PAPER && it <= RSV_SHOP_SOLD_SIGNBOARD) {
        return 1;
    }
    if (CLIP(shop_design_clip) != NULL && CLIP(shop_design_clip)->unitNum2ItemNo_proc != NULL) {
        mActor_name_t goods = CLIP(shop_design_clip)->unitNum2ItemNo_proc(ux, uz);
        if (goods != EMPTY_NO && goods != RSV_NO) {
            return 1;
        }
    }
    if (CLIP(broker_design_clip) != NULL && CLIP(broker_design_clip)->get_no_proc != NULL &&
        ITEM_IS_FTR(CLIP(broker_design_clip)->get_no_proc(ux, uz))) {
        return 1;
    }
    if (play != NULL && play->scene_id == SCENE_NEEDLEWORK && display_stand_at(ux, uz) >= 0) {
        return 1; /* designs on show at Able Sisters */
    }
    return play != NULL && play->scene_id == SCENE_POLICE_BOX && ITEM_IS_RSVPOLICE(it);
}

static int describe_unit(int ux, int uz, char* out, int size) {
    return describe_unit_hint(ux, uz, out, size, NULL, 0);
}

int pca_world_describe_unit(int ux, int uz, char* out, int size) {
    if (!out || size <= 0) {
        return PCA_CAT_NONE;
    }
    out[0] = '\0';
    if (!world_ready()) {
        return PCA_CAT_NONE;
    }
    return describe_unit(ux, uz, out, size);
}

/* ------------------------------------------------------------------------- */
/* Actors standing on units (villagers, special NPCs, snowmen)               */
/* ------------------------------------------------------------------------- */

static int npc_visible(ACTOR* a) {
    if (a->ct_proc != NULL || a->mv_proc == NULL) {
        return 0;
    }
    if (a->state_bitfield & ACTOR_STATE_INVISIBLE) {
        return 0;
    }
    if (((NPC_ACTOR*)a)->condition_info.hide_flg) {
        return 0;
    }
    return a->world.position.x >= 0.0f && a->world.position.z >= 0.0f;
}

/* Name of a visible actor on (ux, uz); returns its category or -1. */
static int actor_at(int ux, int uz, char* out, int size) {
    GAME_PLAY* play = cur_play();

    if (play == NULL) {
        return -1;
    }
    for (ACTOR* a = play->actor_info.list[ACTOR_PART_NPC].actor; a != NULL; a = a->next_actor) {
        if (!npc_visible(a)) {
            continue;
        }
        if ((int)(a->world.position.x / mFI_UT_WORLDSIZE_X_F) != ux ||
            (int)(a->world.position.z / mFI_UT_WORLDSIZE_Z_F) != uz) {
            continue;
        }
        pca_text_npc_name(out, size, (struct actor_s*)a);
        if (!out[0]) {
            w_copy(out, size, "Someone");
        }
        return ITEM_NAME_GET_TYPE(a->npc_id) == NAME_TYPE_NPC ? PCA_CAT_VILLAGER : PCA_CAT_SPECIAL_NPC;
    }
    for (ACTOR* a = play->actor_info.list[ACTOR_PART_BG].actor; a != NULL; a = a->next_actor) {
        if (a->ct_proc != NULL || a->mv_proc == NULL) {
            continue;
        }
        if (!((a->npc_id >= SNOWMAN0 && a->npc_id <= SNOWMAN8) || a->npc_id == ETC_SNOWMAN_BALL_A ||
              a->npc_id == ETC_SNOWMAN_BALL_B)) {
            continue;
        }
        if (a->world.position.x < 0.0f || a->world.position.z < 0.0f ||
            (int)(a->world.position.x / mFI_UT_WORLDSIZE_X_F) != ux ||
            (int)(a->world.position.z / mFI_UT_WORLDSIZE_Z_F) != uz) {
            continue;
        }
        w_copy(out, size, (a->npc_id >= SNOWMAN0 && a->npc_id <= SNOWMAN8) ? "Snowman" : "Snowball");
        return PCA_CAT_SIGN;
    }
    return -1;
}

/* ------------------------------------------------------------------------- */
/* Acres and locations                                                       */
/* ------------------------------------------------------------------------- */

void pca_world_acre_label(int bx, int bz, char* out, int size) {
    if (!out || size <= 0) {
        return;
    }
    if (bx >= 1 && bx <= FG_BLOCK_X_NUM && bz >= 1 && bz <= FG_BLOCK_Z_NUM) {
        snprintf(out, size, "%c-%d", 'A' + bz - 1, bx);
    } else if (bz == mISL_BLOCK_Z && bx == mISL_BLOCK_X0) {
        w_copy(out, size, "island west");
    } else if (bz == mISL_BLOCK_Z && bx == mISL_BLOCK_X1) {
        w_copy(out, size, "island east");
    } else if (bz >= FG_BLOCK_Z_NUM + 1) {
        w_copy(out, size, "ocean");
    } else {
        w_copy(out, size, "border");
    }
}

static int add_part(char parts[][48], int n, int max, const char* s) {
    if (n >= max || !s || !s[0]) {
        return n;
    }
    for (int i = 0; i < n; i++) {
        if (w_same_word(parts[i], s)) {
            return n;
        }
    }
    snprintf(parts[n], 48, "%s", s);
    return n + 1;
}

/* What is in an acre: buildings first, then terrain features. */
static void acre_landmark(int bx, int bz, char* out, int size, int max_items) {
    static const struct {
        u32 bit;
        const char* word;
    } features[] = {
        { mRF_BLOCKKIND_DOCK, "dock" },         { mRF_BLOCKKIND_POOL, "pond" },
        { mRF_BLOCKKIND_WATERFALL, "waterfall" }, { mRF_BLOCKKIND_BRIDGE, "bridge" },
        { mRF_BLOCKKIND_RIVER, "river" },       { mRF_BLOCKKIND_SLOPE, "slope" },
        { mRF_BLOCKKIND_CLIFF, "cliff" },       { mRF_BLOCKKIND_RAILROAD, "railroad" },
        { mRF_BLOCKKIND_TUNNEL, "tunnel" },     { mRF_BLOCKKIND_ISLAND, "island" },
        { mRF_BLOCKKIND_OCEAN, "ocean" },
    };
    char parts[8][48];
    int n = 0;
    u32 kind;
    mActor_name_t* fg;

    w_copy(out, size, "");
    if (max_items <= 0 || field_is_room()) {
        return;
    }
    if (max_items > 8) {
        max_items = 8;
    }
    kind = block_kind(bx, bz);
    if (kind & mRF_BLOCKKIND_PLAYER) {
        n = add_part(parts, n, max_items, "player houses");
    }
    fg = mFI_BkNumtoUtFGTop(bx, bz);
    for (int pass = 0; pass < 2 && fg != NULL; pass++) {
        for (int i = 0; i < UT_TOTAL_NUM; i++) {
            WStructInfo si;
            char nm[48];
            int ax = bx * UT_X_NUM + (i & 15);
            int az = bz * UT_Z_NUM + (i >> 4);

            if (!struct_classify(fg[i], ax, az, &si)) {
                continue;
            }
            if (si.cat != (pass == 0 ? PCA_CAT_BUILDING : PCA_CAT_POI)) {
                continue;
            }
            if (si.n >= 0 && si.n <= HOUSE3 - STRUCTURE_START) {
                continue; /* covered by "player houses" */
            }
            struct_name(&si, nm, sizeof(nm));
            n = add_part(parts, n, max_items, nm);
        }
    }
    if ((kind & mRF_BLOCKKIND_MARINE) && !(kind & mRF_BLOCKKIND_OCEAN)) {
        n = add_part(parts, n, max_items, "beach");
    }
    for (int i = 0; i < (int)(sizeof(features) / sizeof(features[0])); i++) {
        if (features[i].bit == mRF_BLOCKKIND_ISLAND && bz == mISL_BLOCK_Z) {
            continue; /* the island acres' own label already says "island" */
        }
        if (kind & features[i].bit) {
            n = add_part(parts, n, max_items, features[i].word);
        }
    }
    for (int i = 0; i < n; i++) {
        w_append(out, size, ", ", parts[i]);
    }
}

static int landmark_items(void) {
    int v = pca_verbosity();
    return v <= 0 ? 0 : (v == 1 ? 2 : 6);
}

void pca_world_location_name(char* out, int size) {
    GAME_PLAY* play;
    int scene;
    char nm[64];

    if (!out || size <= 0) {
        return;
    }
    out[0] = '\0';
    play = cur_play();
    if (play == NULL) {
        if (g_pca.game_class == PCA_GAME_FAMICOM) {
            w_copy(out, size, "NES game");
        }
        return;
    }
    scene = play->scene_id;
    if (scene == SCENE_FG) {
        int ux;
        int uz;
        char acre[24];

        if (player_unit(&ux, &uz, NULL)) {
            int bx = ux >> 4;
            int bz = uz >> 4;

            pca_world_acre_label(bx, bz, acre, sizeof(acre));
            if (bz == mISL_BLOCK_Z && (bx == mISL_BLOCK_X0 || bx == mISL_BLOCK_X1)) {
                snprintf(out, size, "Island, %s acre", bx == mISL_BLOCK_X0 ? "west" : "east");
                return;
            }
            pca_text_town_name(nm, sizeof(nm));
            if (!nm[0]) {
                w_copy(nm, sizeof(nm), "Town");
            }
            if (bx >= 1 && bx <= FG_BLOCK_X_NUM && bz >= 1 && bz <= FG_BLOCK_Z_NUM) {
                snprintf(out, size, "%s, acre %s", nm, acre);
            } else {
                snprintf(out, size, "%s, %s", nm, acre);
            }
            return;
        }
        pca_text_town_name(out, size);
        if (!out[0]) {
            w_copy(out, size, "Town");
        }
        return;
    }
    if (scene == SCENE_NPC_HOUSE) {
        villager_named(Common_Get(house_owner_name), "house", "Villager's house", out, size);
        return;
    }
    if (scene == SCENE_COTTAGE_NPC) {
        villager_named(Save_Get(island).animal.id.npc_id, "cottage", "Islander's cottage", out, size);
        return;
    }
    if (mSc_IS_SCENE_PLAYER_HOUSE_ROOM(scene)) {
        mActor_name_t field = mFI_GetFieldId();
        int idx = mFI_IS_PLAYER_ROOM(field) ? mFI_GET_PLAYER_ROOM_NO(field) : (Common_Get(house_owner_name) & 3);
        int floor = mFI_GetPlayerHouseFloorNo(scene);

        owned_name(idx, "house", out, size);
        if (floor > 0 || pca_verbosity() >= 2) {
            w_append(out, size, ", ", floor_word(floor));
        }
        return;
    }
    w_copy(out, size, pca_scene_name(scene));
}

/* ------------------------------------------------------------------------- */
/* Facing unit description (shared by the auto reader and the F key)         */
/* ------------------------------------------------------------------------- */

typedef struct {
    char name[W_NAME];
    char hint[64];  /* how to use it: "press Space facing north", "front faces south" (furniture) */
    int cat;
    int is_actor;
    int terrainish; /* terrain, water or a secondary unit of a big thing: dedup by name */
    int at_door;    /* the player stands on a door unit and faces into its building */
    int goods;      /* goods on display indoors: no ground / wall word, no wall cue */
    int raised;     /* a counter or wall indoors: its name already says why you can't step there */
    int lead;       /* a bridge corner the deck continues past diagonally (name says which way) */
    int mbx;        /* MBX_* when the faced unit is a mailbox */
} WDesc;

/* Mailboxes open with A (aMBX_check_take_mail, ac_mailbox_move.c_inc:21-52)
 * only when item_in_front is the DUMMY_MAILBOX unit, i.e. the unit 20 world
 * units ahead (Player_actor_check_forward), and the player stands within 38
 * degrees of the mailbox's rotation - 45: south-east of mailboxes 0 and 2
 * (rotated 90), south-west of 1 and 3 (rotated 0, ac_mailbox.c:92-110). That
 * spot is diagonal to the mailbox, where the 4-way facing never points, so
 * the facing readers check the game's own probe for mailboxes. */
enum {
    MBX_NONE = 0,
    MBX_SIDE,  /* facing it from a side it doesn't open from (or not yours) */
    MBX_NEAR,  /* on its opening side and facing it, one push too far for A */
    MBX_READY, /* A opens it now */
};

/* Mailbox index (0-3) at a unit, -1 when none. */
static int mailbox_at(int ux, int uz) {
    mActor_name_t it = fg_at(ux, uz);

    if (ITEM_IS_DUMMY_MAILBOX(it)) {
        return it - DUMMY_MAILBOX0;
    }
    if (it >= ACTOR_PROP_MAILBOX0 && it <= ACTOR_PROP_MAILBOX3) {
        return it - ACTOR_PROP_MAILBOX0;
    }
    return -1;
}

/* Angle from (x0, z0) to (x1, z1), 0 = south, 0x4000 = east (search_position_angleY). */
static s16 w_angle_to(float x0, float z0, float x1, float z1) {
    return (s16)(int)(atan2f(x1 - x0, z1 - z0) * (32768.0f / W_PI));
}

/* The unit item_in_front reads: 20 world units ahead (Player_actor_check_forward). */
static void probe_unit(float px, float pz, s16 yaw, int* ux, int* uz) {
    float r = (float)yaw * (2.0f * W_PI / 65536.0f);
    float x = px + 20.0f * sinf(r);
    float z = pz + 20.0f * cosf(r);

    *ux = x < 0.0f ? -1 : (int)(x / mFI_UT_WORLDSIZE_X_F);
    *uz = z < 0.0f ? -1 : (int)(z / mFI_UT_WORLDSIZE_Z_F);
}

/* Is (px, pz) on the side mailbox `idx` at (mux, muz) opens from? */
static int mailbox_side_ok(int idx, int mux, int muz, float px, float pz) {
    s16 open = (idx & 1) ? (s16)-0x2000 : (s16)0x2000; /* rotation - 45 degrees */
    s16 a = w_angle_to(mux * 40.0f + 20.0f, muz * 40.0f + 20.0f, px, pz);

    return abs((s16)(a - open)) < aMBX_PLAYER_OPEN_ANGLE;
}

/* MBX_* for the faced mailbox `idx` at (mux, muz). */
static int mailbox_state(int idx, int mux, int muz, float px, float pz, s16 yaw) {
    int qx;
    int qz;

    if (!mailbox_side_ok(idx, mux, muz, px, pz)) {
        return MBX_SIDE;
    }
    probe_unit(px, pz, yaw, &qx, &qz);
    return (qx == mux && qz == muz) ? MBX_READY : MBX_NEAR;
}

/* How to open a faced mailbox; only its owner can (pl_no == player_no). */
static void mailbox_hint(int state, int idx, char* hint, int hsize) {
    char nm[48];

    hint[0] = '\0';
    if (house_owner(idx, nm, sizeof(nm)) != 2) {
        /* not "blocked": it is there, it just won't open for you */
        w_copy(hint, hsize, "not yours");
        return;
    }
    if (state == MBX_READY) {
        w_copy(hint, hsize, "press Space to open");
    } else if (state == MBX_NEAR) {
        w_copy(hint, hsize, "walk up to it, then press Space");
    } else {
        w_copy(hint, hsize, (idx & 1) ? "opens from the south-west" : "opens from the south-east");
    }
}

static int shovel_equipped(void) {
    Private_c* pr = Common_Get(now_private);

    return pr != NULL && (pr->equipment == ITM_SHOVEL || pr->equipment == ITM_GOLDEN_SHOVEL);
}

/* The unit a shovel acts on: a read-only copy of the choice in
 * mPlib_Check_scoop_after (m_player_lib.c:2975-3102). Of the 8 neighbours,
 * the one whose centre is closest in angle to the facing; a diagonal one only
 * when its centre is within 63.2 units and the two straight units beside it
 * are not both walls, else the closest straight one. (The game's own function
 * is not called: its dig check moves the golden shovel's bell spot.) */
static void scoop_unit(int ux, int uz, float px, float pz, s16 yaw, int* fux, int* fuz) {
    static const s8 add[8][2] = {
        { -1, -1 }, { 0, -1 }, { 1, -1 }, { -1, 0 }, { 1, 0 }, { -1, 1 }, { 0, 1 }, { 1, 1 },
    };
    int diff[8];
    int idx = 0;
    int best = 0x10000;

    for (int i = 0; i < 8; i++) {
        float cx = (ux + add[i][0]) * 40.0f + 20.0f;
        float cz = (uz + add[i][1]) * 40.0f + 20.0f;

        diff[i] = abs((s16)(atans_table(cz - pz, cx - px) - yaw)); /* the game's angle table */
        if (diff[i] < best) {
            best = diff[i];
            idx = i;
        }
    }
    if (idx == 0 || idx == 2 || idx == 5 || idx == 7) {
        /* the two straight units beside each diagonal */
        static const s8 beside[8][2] = { [0] = { 1, 3 }, [2] = { 1, 4 }, [5] = { 3, 6 }, [7] = { 4, 6 } };
        float dx = (ux + add[idx][0]) * 40.0f + 20.0f - px;
        float dz = (uz + add[idx][1]) * 40.0f + 20.0f - pz;
        int walls = 0;
        xyz_t dp;
        float base;

        dp.x = (ux + add[idx][0]) * 40.0f + 20.0f;
        dp.y = 0.0f;
        dp.z = (uz + add[idx][1]) * 40.0f + 20.0f;
        base = unit_in_field(ux + add[idx][0], uz + add[idx][1]) ? mCoBG_GetBgY_OnlyCenter_FromWpos2(dp, 0.0f) : 0.0f;
        for (int k = 0; k < 2; k++) {
            int c = beside[idx][k];
            int cx = ux + add[c][0];
            int cz = uz + add[c][1];
            xyz_t cp;
            float g1;

            if (!unit_in_field(cx, cz)) {
                continue;
            }
            cp.x = cx * 40.0f + 20.0f;
            cp.y = 0.0f;
            cp.z = cz * 40.0f + 20.0f;
            g1 = mCoBG_Wpos2BgUtCenterHeight_AddColumn(cp);
            if (mCoBG_GetBgY_OnlyCenter_FromWpos2(cp, 0.0f) != g1 && base < g1) {
                walls++;
            }
        }
        if (walls == 2 || dx * dx + dz * dz >= 63.245553f * 63.245553f) {
            static const int straight[4] = { 1, 3, 4, 6 };
            best = 0x10000;
            for (int k = 0; k < 4; k++) {
                if (diff[straight[k]] < best) {
                    best = diff[straight[k]];
                    idx = straight[k];
                }
            }
        }
    }
    *fux = ux + add[idx][0];
    *fuz = uz + add[idx][1];
}

/* The unit the facing readers describe: the 4-way neighbour, unless the
 * player faces a mailbox diagonally (the game's probe is on it, or the player
 * stands one diagonal step away on its opening side and faces it within 22
 * degrees: a diagonal key pair from almost anywhere in that unit, but not
 * walking straight north or east past it, which never comes within 22
 * degrees of it except in the unit's corner beside it), or holds a shovel
 * (the unit Space digs or fills, diagonals included). */
static void facing_target(int ux, int uz, int dir4, float px, float pz, s16 yaw, int* fux, int* fuz) {
    int qx;
    int qz;

    *fux = ux + s_dx4[dir4 & 3];
    *fuz = uz + s_dz4[dir4 & 3];
    if (field_is_room()) {
        return;
    }
    probe_unit(px, pz, yaw, &qx, &qz);
    if ((qx != ux || qz != uz) && mailbox_at(qx, qz) >= 0) {
        *fux = qx;
        *fuz = qz;
        return;
    }
    if (shovel_equipped()) {
        const ACTOR* pa = (const ACTOR*)cur_player();

        /* the live facing: the mech module's copy of the game's pick, so F
         * names the unit its shovel lines speak about; a turn still under
         * way (player_turning asks about the stick's yaw) uses the local copy */
        if (pa != NULL && pa->shape_info.rotation.y == yaw && pa->world.position.x == px &&
            pa->world.position.z == pz && pca_mech_scoop_unit(fux, fuz)) {
            return;
        }
        scoop_unit(ux, uz, px, pz, yaw, fux, fuz);
        return;
    }
    if (abs(qx - ux) + abs(qz - uz) == 1) {
        /* a door entered facing north-east or north-west (the post office,
         * the right-hand houses): its approach faces the corner between two
         * straight units, so the 4-way facing flips between the door and the
         * wall beside it; name the door when the unit the game looks at, 20
         * units ahead, is that door */
        char nm[W_NAME];
        int kind = DK_NONE;

        if (door_at(qx, qz, nm, sizeof(nm), &kind) && (kind == DK_A_NE || kind == DK_A_NW)) {
            *fux = qx;
            *fuz = qz;
            return;
        }
    }
    /* k = 0: mailbox north-west of the player (0/2 open south-east);
     * k = 1: north-east (1/3 open south-west) */
    for (int k = 0; k < 2; k++) {
        int mx = ux + (k ? 1 : -1);
        int mz = uz - 1;
        int idx = mailbox_at(mx, mz);

        if (idx < 0 || (idx & 1) != k || !mailbox_side_ok(idx, mx, mz, px, pz)) {
            continue;
        }
        if (abs((s16)(yaw - w_angle_to(px, pz, mx * 40.0f + 20.0f, mz * 40.0f + 20.0f))) < 0x1000) {
            *fux = mx;
            *fuz = mz;
            return;
        }
    }
}

/* Can the player step onto the faced unit? A straight neighbour gets the
 * step check; a diagonal shovel target has no step to judge (*diag = 1, no
 * "blocked", its direction is named instead); a mailbox faced diagonally
 * counts as the obstacle it is. */
static int facing_can(int ux, int uz, int fux, int fuz, int* reason, int* diag) {
    *diag = 0;
    *reason = WR_NONE;
    for (int k = 0; k < 4; k++) {
        if (ux + s_dx4[k] == fux && uz + s_dz4[k] == fuz) {
            return step_check(ux, uz, k, reason);
        }
    }
    if (abs(fux - ux) == 1 && abs(fuz - uz) == 1 && mailbox_at(fux, fuz) < 0) {
        *diag = 1;
        return 1;
    }
    *reason = WR_OBSTACLE;
    return 0;
}

/* Faced unit (fux, fuz) seen from the player's unit (pux, puz); the player
 * stands at world (px, pz) facing yaw (mailboxes depend on the exact spot). */
static void desc_unit(int pux, int puz, int fux, int fuz, float px, float pz, s16 yaw, WDesc* d) {
    const WUnit* pu;
    int cat;
    int mbx;

    memset(d, 0, sizeof(*d));
    cat = actor_at(fux, fuz, d->name, sizeof(d->name));
    if (cat >= 0) {
        d->cat = cat;
        d->is_actor = 1;
        return;
    }
    d->cat = describe_unit_hint(fux, fuz, d->name, sizeof(d->name), d->hint, sizeof(d->hint));
    if (field_is_room()) {
        d->goods = room_goods_at(fux, fuz);
        d->raised = room_raised(unit_get(fux, fuz)) != 0;
    } else {
        int dir = -1;
        int sx;
        int sz;

        for (int k = 0; k < 4; k++) {
            if (pux + s_dx4[k] == fux && puz + s_dz4[k] == fuz) {
                dir = k;
            }
        }
        if (dir >= 0 && bridge_lead(pux, puz, dir, &sx, &sz)) {
            snprintf(d->name, sizeof(d->name), "Bridge, leads %s", diag_word(sx, sz));
            d->cat = PCA_CAT_TERRAIN;
            d->hint[0] = '\0';
            d->lead = 1;
        }
    }
    /* a reading spot faced from the side or from behind: say where to read it */
    if (strcmp(d->hint, s_hint_north) == 0 && !(pux == fux && puz == fuz + 1)) {
        w_copy(d->hint, sizeof(d->hint), s_hint_north_away);
    }
    /* a mailbox: whether A opens it from here, or where to stand */
    mbx = field_is_room() ? -1 : mailbox_at(fux, fuz);
    if (mbx >= 0) {
        d->mbx = mailbox_state(mbx, fux, fuz, px, pz, yaw);
        mailbox_hint(d->mbx, mbx, d->hint, sizeof(d->hint));
    }
    /* standing on a door unit (villager house recess, museum doorstep) and
     * facing the building: say how to go in instead of the wall's name */
    pu = unit_get(pux, puz);
    if (pu->ddx != W_NO_ANCHOR && d->cat != PCA_CAT_DOOR && !field_is_room() && mbx < 0) {
        const WUnit* fu = unit_get(fux, fuz);
        int ax = pux + pu->ddx;
        int az = puz + pu->ddz;
        int kind = DK_NONE;
        char nm[W_NAME];

        /* a villager house opens only facing its anchor (item_in_front must be
         * the house, gaps G10): the recess's side walls are just walls */
        if (((fux == ax && fuz == az) || (fu->adx != W_NO_ANCHOR && fux + fu->adx == ax && fuz + fu->adz == az)) &&
            door_at(pux, puz, nm, sizeof(nm), &kind) && (kind != DK_KNOCK || (fux == ax && fuz == az))) {
            w_copy(d->name, sizeof(d->name), nm);
            w_copy(d->hint, sizeof(d->hint), door_hint(kind, 1));
            d->cat = PCA_CAT_DOOR;
            d->at_door = 1;
        }
    }
    /* big or continuous things (river, building walls, a bed's two halves)
     * are announced once per name instead of once per unit */
    d->terrainish = d->name[0] && (d->cat == PCA_CAT_NONE || d->cat == PCA_CAT_TERRAIN || d->cat == PCA_CAT_WATER ||
                                   d->cat == PCA_CAT_BUILDING || d->cat == PCA_CAT_POI ||
                                   d->cat == PCA_CAT_FURNITURE);
}

/* Case-insensitive substring test (ASCII). */
static int w_contains(const char* hay, const char* needle) {
    int n = (int)strlen(needle);

    for (; *hay; hay++) {
        int i = 0;
        while (i < n && hay[i]) {
            char a = (hay[i] >= 'A' && hay[i] <= 'Z') ? (char)(hay[i] - 'A' + 'a') : hay[i];
            char b = (needle[i] >= 'A' && needle[i] <= 'Z') ? (char)(needle[i] - 'A' + 'a') : needle[i];
            if (a != b) {
                break;
            }
            i++;
        }
        if (i == n) {
            return 1;
        }
    }
    return 0;
}

/* Word for what stops a step; `building` = the faced unit belongs to a
 * structure footprint (its raised collision is a wall, not a cliff). */
static const char* block_word(int reason, int verbose, int building) {
    switch (reason) {
        case WR_CLIFF:
            return (field_is_room() || building) ? "wall" : "cliff";
        case WR_DROP:
            return "drop";
        case WR_EDGE:
            return "edge";
        case WR_WATER:
            return "water";
        case WR_WALL:
            return "wall";
        default:
            return verbose ? "blocked" : NULL;
    }
}

static float dir_pan(int dir4) {
    return dir4 == PCA_DIR_E ? 0.6f : (dir4 == PCA_DIR_W ? -0.6f : 0.0f);
}

static void obstacle_cue(int reason, int dir4) {
    PCAccessCue cue = PC_ACCESS_CUE_WALL;

    if (reason == WR_WATER) {
        cue = PC_ACCESS_CUE_WATER;
    } else if (reason == WR_DROP || reason == WR_EDGE) {
        cue = PC_ACCESS_CUE_EDGE;
    }
    pc_access_cue(cue, dir_pan(dir4));
}

/* ------------------------------------------------------------------------- */
/* Module state                                                              */
/* ------------------------------------------------------------------------- */

static int s_loc_pending = 0;
static u32 s_loc_frame = 0;
static int s_loc_prev_scene = -1, s_loc_prev_bx = -1, s_loc_prev_bz = -1; /* where the last play instance was */
static int s_announce_back = 0; /* the last instance was an event announcement */
static int s_announce_scene = -1, s_announce_bx = -1, s_announce_bz = -1; /* where the player was before it */
static int s_acre_bx = -1, s_acre_bz = -1;
static int s_acre_cand_bx = -1, s_acre_cand_bz = -1, s_acre_cand_count = 0;

static int s_face_valid = 0;
static int s_face_x = 0, s_face_z = 0;
static int s_cand_x = -1, s_cand_z = -1, s_cand_count = 0;
static int s_facing_dirty = 0;
static Uint32 s_facing_hold_until = 0;
static Uint32 s_last_cue_ticks = 0;
static char s_last_terrain[W_NAME];
static int s_face_named_obj = 0; /* the last facing read named an object (hole, tree), not ground or terrain */
static int s_ground_pending = 0; /* plain ground came into view mid-push after an object: name it on the stop */

static int s_still_frames = 0;
static Uint32 s_last_bump_ticks = 0;
static int s_in_water = 0;

static int s_nav_was_active = 0;
static Uint32 s_after_nav_until = 0; /* first facing read after an arrival queues behind "Arrived" */
static int s_after_nav_x = -1, s_after_nav_z = -1; /* player's unit at the first read; -1 until then */
static char s_face_suppress[W_NAME + 112]; /* tile key "Arrived, X" already named; until the facing changes */
static Uint32 s_after_nav_t0 = 0; /* ticks when that auto-walk ended */
static s16 s_prev_yaw = 0;
static int s_turn_quiet = 0; /* frames in a row the player was not turning */

/* Frames a new faced unit must hold before it is read: normally 2. While
 * the player is still turning (player_turning) it is not read at all, up to
 * a cap that lets a very slow analog turn still name what it passes: a
 * 180-degree keyboard turn sweeps the side unit in about 6 frames (2500 per
 * frame, m_player_main_walk.c_inc:153), the tracker's gentler approach turn
 * (stick 30) in about 12. */
#define W_FACE_SETTLE 2
#define W_TURN_SETTLE 24
#define W_TURN_STEP 0x300   /* without a stick: yaw change per frame that counts as turning */
#define W_APPROACH_MS 1500  /* the tracker's push up to a mailbox after an arrival (600 ms + turning) */

static void reset_facing(void) {
    s_face_valid = 0;
    s_cand_count = 0;
    s_cand_x = s_cand_z = -1;
    s_last_terrain[0] = '\0';
    s_face_suppress[0] = '\0';
    s_face_named_obj = 0;
    s_ground_pending = 0;
    pca_channel_reset(PCA_CH_TILE);
}

/* Rough time to speak an announcement, so the facing reader (which
 * interrupts) does not cut location / acre announcements off. */
static Uint32 speech_hold_ms(const char* text) {
    Uint32 ms = 700 + 55 * (Uint32)strlen(text);
    return ms > 4000 ? 4000 : ms;
}

/* ------------------------------------------------------------------------- */
/* Automatic narration                                                       */
/* ------------------------------------------------------------------------- */

static void location_update(const PCAFrame* f) {
    char buf[256];
    char lm[160];

    if (!s_loc_pending) {
        return;
    }
    if (f->scene == SCENE_FG && f->player == NULL && f->frame - s_loc_frame < 60) {
        return; /* wait for the player so the acre is known */
    }
    s_loc_pending = 0;
    if (!scene_is_place(f->scene) || f->title_demo) {
        return;
    }
    if (Common_Get(event_notification_active)) {
        /* an event's town announcement (ac_event_manager.c:2184 reloads the
         * town around a spot of the event's choosing for the PA message,
         * event_title_flag_on in m_play.c): the player has not moved */
        s_announce_back = 1;
        s_announce_scene = s_loc_prev_scene;
        s_announce_bx = s_loc_prev_bx;
        s_announce_bz = s_loc_prev_bz;
        if (f->player) {
            s_acre_bx = f->bx;
            s_acre_bz = f->bz;
        }
        pca_log("WORLD location: event announcement, not announced (scene %d)", f->scene);
        return;
    }
    if (s_announce_back) {
        /* back from the announcement: only a real change of place is news */
        s_announce_back = 0;
        if (f->player && f->scene == s_announce_scene && f->bx == s_announce_bx && f->bz == s_announce_bz) {
            s_acre_bx = f->bx;
            s_acre_bz = f->bz;
            pca_log("WORLD location: back from the event announcement, same acre");
            return;
        }
    }
    pca_world_location_name(buf, sizeof(buf));
    if (f->scene == SCENE_FG && f->player && pca_verbosity() >= 2) {
        acre_landmark(f->bx, f->bz, lm, sizeof(lm), 3);
        w_append(buf, sizeof(buf), ", ", lm);
    }
    if (buf[0]) {
        pca_log("WORLD location: %s (scene %d)", buf, f->scene);
        /* a greeting that opened on the same frame must not be cut off */
        pca_say(buf, f->msg_open ? 0 : PCA_F_INTERRUPT);
        s_facing_hold_until = f->ticks + speech_hold_ms(buf);
    }
    if (f->player) {
        s_acre_bx = f->bx;
        s_acre_bz = f->bz;
    }
}

static void acre_update(const PCAFrame* f) {
    char buf[200];
    char label[24];
    char lm[160];

    if (f->scene != SCENE_FG || f->player == NULL || f->title_demo || f->fading) {
        s_acre_cand_count = 0;
        return;
    }
    if (s_acre_bx < 0) {
        s_acre_bx = f->bx;
        s_acre_bz = f->bz;
        return;
    }
    if (f->bx == s_acre_bx && f->bz == s_acre_bz) {
        s_acre_cand_count = 0;
        return;
    }
    if (f->msg_open || f->main_index == mPlayer_INDEX_TALK) {
        /* a conversation opened (or is starting) before the new acre was
         * announced, typically right after an auto-walk that held the line
         * back: it would land between the pages, so take the acre silently
         * (G still says where you are) */
        s_acre_bx = f->bx;
        s_acre_bz = f->bz;
        s_acre_cand_count = 0;
        pca_log("WORLD acre %d,%d: not announced (conversation)", f->bx, f->bz);
        return;
    }
    if (f->bx == s_acre_cand_bx && f->bz == s_acre_cand_bz) {
        s_acre_cand_count++;
    } else {
        s_acre_cand_bx = f->bx;
        s_acre_cand_bz = f->bz;
        s_acre_cand_count = 1;
    }
    if (s_acre_cand_count < 20) {
        return; /* hysteresis: walking along an acre border must not chatter */
    }
    if (pca_ambient_paused() || f->menu_open || f->paused) {
        /* an auto-walk drops ambient speech (and a menu talks itself):
         * announce the acre once it ends */
        s_acre_cand_count = 20;
        return;
    }
    s_acre_bx = f->bx;
    s_acre_bz = f->bz;
    s_acre_cand_count = 0;
    pca_world_acre_label(f->bx, f->bz, label, sizeof(label));
    if (f->bx >= 1 && f->bx <= FG_BLOCK_X_NUM && f->bz >= 1 && f->bz <= FG_BLOCK_Z_NUM) {
        snprintf(buf, sizeof(buf), "Acre %s", label);
    } else {
        w_copy(buf, sizeof(buf), label);
        w_capitalize(buf);
    }
    acre_landmark(f->bx, f->bz, lm, sizeof(lm), landmark_items());
    w_append(buf, sizeof(buf), ", ", lm);
    pca_log("WORLD acre %d,%d: %s", f->bx, f->bz, buf);
    pca_say(buf, PCA_F_AMBIENT);
    s_facing_hold_until = f->ticks + speech_hold_ms(buf);
}

/* An auto-walk pauses ambient speech; when it ends, forget what the tile
 * channel holds so the faced tile is announced afresh. World updates before
 * nav, so this sees the end one frame after nav's "Arrived". */
static void nav_end_update(const PCAFrame* f) {
    static Uint32 s_nav_last_ticks = 0; /* the last frame the walk was still running */
    int nav = pca_nav_active();

    if (nav) {
        s_nav_last_ticks = f->ticks;
    }
    if (s_nav_was_active && !nav) {
        pca_channel_reset(PCA_CH_TILE);
        s_last_terrain[0] = '\0';
        s_face_suppress[0] = '\0';
        s_facing_dirty = 1;
        /* only an arrival faces its target on purpose; a walk stopped by the
         * stick, a menu, a conversation or a scene change reads normally */
        if (f->player_free && !pca_pad_user_stick()) {
            /* long enough to queue behind "Arrived" plus a deferred acre line;
             * turning or moving ends it at once (facing_update) */
            s_after_nav_until = f->ticks + 6000;
        } else {
            s_after_nav_until = 0;
        }
        /* nav ended (and the tracker may have hinted, "Press Space to read")
         * during that earlier frame, after this module had run */
        s_after_nav_t0 = s_nav_last_ticks;
        s_after_nav_x = s_after_nav_z = -1;
        pca_log("WORLD auto-walk ended: facing reader reset%s", s_after_nav_until ? " (arrival)" : "");
    }
    s_nav_was_active = nav;
}

static void unit_details(int ux, int uz, const WDesc* d, char* out, int size);

/* C re-reads the details of what the facing reader last named. */
static void facing_context(int fux, int fuz, const WDesc* d) {
    char ctx[384];

    unit_details(fux, fuz, d, ctx, sizeof(ctx));
    pca_set_context_text(ctx);
}

/* The first facing read after an arrival would only repeat "Arrived, X". */
static int arrival_named(const char* text) {
    const char* name = pca_nav_arrival_name();

    return name != NULL && name[0] && w_same_word(name, text);
}

/* "Cliff edge, diagonal south-west" and "Cliff edge": the same terrain word
 * before any ", diagonal ..." the facing reader added. */
static int terrain_base_same(const char* a, const char* b) {
    const char* da = strstr(a, ", diagonal ");
    const char* db = strstr(b, ", diagonal ");
    size_t na = da ? (size_t)(da - a) : strlen(a);
    size_t nb = db ? (size_t)(db - b) : strlen(b);

    return na > 0 && na == nb && strncmp(a, b, na) == 0;
}

/* Is the player still turning, so the faced unit (fux, fuz) is only passed
 * on the way (the wall beside a door when turning round to leave)? The game
 * turns the player toward the stick it read this frame (gamePT->mcon, so the
 * player's keys, a script and the tracker's pushes alike):
 * Player_actor_Get_ControllerAngle = 270 + move_angle + camera yaw
 * (m_player_common.c_inc:2261). Turning = the yaw is still moving and the
 * unit faced at that angle is another one. add_calc_short_angle2 moves at
 * least 1 per frame and snaps onto the target, so a finished or blocked turn
 * stops counting at once. Pushing or pulling furniture keeps the facing
 * whatever the stick says; then, and with no stick, only a fast yaw change
 * counts. */
static int player_turning(const PCAFrame* f, int fux, int fuz, int yaw_step) {
    GAME* game = (GAME*)f->play;

    if (game != NULL && game == gamePT && f->main_index != mPlayer_INDEX_PUSH &&
        f->main_index != mPlayer_INDEX_PULL && game->mcon.move_pR > 0.0f) {
        s16 want = (s16)(0xC000 + game->mcon.move_angle + ((GAME_PLAY*)game)->camera.direction.y);
        int wx;
        int wz;

        if (yaw_step == 0 || f->yaw == want) {
            return 0;
        }
        facing_target(f->ux, f->uz, yaw_dir4(want), f->px, f->pz, want, &wx, &wz);
        return wx != fux || wz != fuz;
    }
    return yaw_step >= W_TURN_STEP;
}

static void facing_update(const PCAFrame* f) {
    WDesc d;
    char key[W_NAME + 112];
    char text[W_NAME + 72];
    int fux;
    int fuz;
    int changed;
    int reason = WR_NONE;
    int can;
    int diag;
    int after_nav;
    int flags;
    int yaw_step = abs((s16)(f->yaw - s_prev_yaw));

    s_prev_yaw = f->yaw;
    if (!f->player_free || (pca_nav_active() && !pca_nav_step_mode())) {
        s_cand_count = 0;
        s_turn_quiet = 0;
        return;
    }
    facing_target(f->ux, f->uz, f->dir4 & 3, f->px, f->pz, f->yaw, &fux, &fuz);
    if (fux == s_cand_x && fuz == s_cand_z) {
        if (s_cand_count < 1000) {
            s_cand_count++;
        }
    } else {
        s_cand_x = fux;
        s_cand_z = fuz;
        s_cand_count = 1;
    }
    /* settle: a unit passed while turning (the wall beside a door when
     * turning round to leave) stays quiet; the turn must have been over for
     * 2 frames, so one odd frame mid-turn doesn't read the passing unit */
    if (player_turning(f, fux, fuz, yaw_step)) {
        s_turn_quiet = 0;
    } else if (s_turn_quiet < 1000) {
        s_turn_quiet++;
    }
    if (s_cand_count < (s_turn_quiet < 2 ? W_TURN_SETTLE : W_FACE_SETTLE)) {
        return;
    }
    changed = !s_face_valid || fux != s_face_x || fuz != s_face_z;
    if (!changed && !s_facing_dirty && (f->frame & 7) != 0) {
        return;
    }
    s_facing_dirty = 0;

    desc_unit(f->ux, f->uz, fux, fuz, f->px, f->pz, f->yaw, &d);
    can = facing_can(f->ux, f->uz, fux, fuz, &reason, &diag);
    if (diag && d.name[0] && !d.lead) {
        /* the shovel's diagonal target: say which way it is */
        w_append(d.name, sizeof(d.name), ", diagonal ", diag_word(fux - f->ux, fuz - f->uz));
    }
    after_nav = s_after_nav_until != 0 && (Sint32)(s_after_nav_until - f->ticks) > 0;
    if (after_nav) {
        if (s_after_nav_x < 0) {
            s_after_nav_x = f->ux;
            s_after_nav_z = f->uz;
        } else if (f->ux != s_after_nav_x || f->uz != s_after_nav_z || pca_pad_user_stick()) {
            /* the player moved or took the stick: normal cues and
             * interrupting reads. Turning alone doesn't end it: the
             * tracker's approach turns the player to face the target after
             * "Arrived", and that read must queue behind it. */
            after_nav = 0;
            s_after_nav_until = 0;
        }
    }
    if (after_nav && d.mbx == MBX_NEAR && f->ticks - s_after_nav_t0 < W_APPROACH_MS) {
        /* the tracker is still pushing up to the mailbox: wait for "press
         * Space"; if its push stalls, "walk up to it" follows after this */
        return;
    }
    if (changed) {
        s_face_valid = 1;
        s_face_x = fux;
        s_face_z = fuz;
        s_face_suppress[0] = '\0';
        /* a door ahead is the way in and goods on a table are for sale, not
         * obstacles; a bridge corner leads on diagonally; a mailbox you can
         * open is the thing to use; an auto-walk that just ended faces its
         * target on purpose */
        if (!can && !d.is_actor && d.cat != PCA_CAT_DOOR && !d.goods && !d.lead && d.mbx != MBX_READY &&
            d.mbx != MBX_NEAR && !after_nav && f->ticks - s_last_cue_ticks >= 150) {
            obstacle_cue(reason, f->dir4 & 3);
            s_last_cue_ticks = f->ticks;
        }
    }
    if (!g_pc_settings.access_facing_read || (Sint32)(s_facing_hold_until - f->ticks) > 0) {
        return;
    }
    /* pca_say drops ambient speech while it is paused (auto-walk), but the
     * channel would still remember the text and never say it: wait instead
     * (the 8-frame recheck above picks it up when the pause ends) */
    if (pca_ambient_paused()) {
        return;
    }
    /* right after an auto-walk, queue behind its "Arrived" instead of cutting it off */
    flags = PCA_F_AMBIENT | PCA_F_NO_HISTORY | (after_nav ? 0 : PCA_F_INTERRUPT);
    if (!d.name[0] && !can) {
        /* unnamed edge: say what stops you (cliff, drop) once per kind */
        const char* w = block_word(reason, 0, unit_get(fux, fuz)->adx != W_NO_ANCHOR);
        if (w && reason != WR_WATER) {
            w_copy(d.name, sizeof(d.name), w);
            w_capitalize(d.name);
            d.terrainish = 1;
            d.cat = PCA_CAT_TERRAIN;
        }
    }
    if (!d.name[0]) {
        /* plain ground stays quiet while walking; but standing with a shovel,
         * after a hole or other object was the last thing named (the player
         * slid off a hole, turned away from it), name the ground once, so
         * "Hole" is never the stale last word before Space digs elsewhere.
         * A change made while still pushing at speed waits for the stop (the
         * 8-frame recheck finds it). */
        int standing = f->main_index == mPlayer_INDEX_WAIT ||
                       (f->main_index == mPlayer_INDEX_WALK && ((ACTOR*)f->player)->speed < 0.5f);

        if (changed && s_face_named_obj && shovel_equipped() && !standing) {
            s_ground_pending = 1;
        }
        if ((changed || s_ground_pending) && s_face_named_obj && shovel_equipped() && standing) {
            s_ground_pending = 0;
            w_copy(text, sizeof(text), terrain_word(unit_get(fux, fuz), fux, fuz));
            w_capitalize(text);
            if (diag) {
                w_append(text, sizeof(text), ", diagonal ", diag_word(fux - f->ux, fuz - f->uz));
            }
            snprintf(key, sizeof(key), "g%d,%d:%s", fux, fuz, text);
            s_face_named_obj = 0;
            s_last_terrain[0] = '\0';
            s_face_suppress[0] = '\0';
            if (pca_say_checked(PCA_CH_TILE, text, key, flags)) {
                facing_context(fux, fuz, &d);
            }
            return;
        }
        pca_channel_reset(PCA_CH_TILE);
        s_last_terrain[0] = '\0';
        s_face_suppress[0] = '\0';
        return;
    }
    s_ground_pending = 0; /* something named is ahead again */
    if (d.terrainish) {
        if (strcmp(d.name, s_last_terrain) == 0) {
            return;
        }
        if (diag && !mCoBG_CheckHole_OrgAttr(unit_get(fux, fuz)->attr) && terrain_base_same(d.name, s_last_terrain)) {
            /* sliding along a cliff: "Cliff edge" then "Cliff edge, diagonal
             * south-west" a few frames later; the shovel's diagonal only
             * matters on ground it can dig (F still says it) */
            return;
        }
        w_copy(text, sizeof(text), d.name);
        snprintf(key, sizeof(key), "t:%s", d.name);
    } else if (d.hint[0] && (d.cat == PCA_CAT_DOOR || d.cat == PCA_CAT_SIGN) && pca_verbosity() >= 1) {
        /* doors and reading spots say how to use them (not furniture
         * fronts: F does); the hint is part of the key: stepping round to a
         * board's reading spot keeps facing the same unit but changes what
         * to do */
        snprintf(text, sizeof(text), "%s, %s", d.name, d.hint);
        snprintf(key, sizeof(key), "u%d,%d:%s", fux, fuz, text);
    } else {
        w_copy(text, sizeof(text), d.name);
        if (d.is_actor) {
            /* someone walking ahead of the player is named once, not per unit */
            snprintf(key, sizeof(key), "a:%s", d.name);
        } else {
            snprintf(key, sizeof(key), "u%d,%d:%s", fux, fuz, d.name);
        }
    }
    if (s_face_suppress[0] && strcmp(key, s_face_suppress) == 0) {
        return;
    }
    if (!d.is_actor && pca_mech_unit_named(fux, fuz)) {
        /* "Buried a fossil", "Placed classic chair 1 north", "Put tape deck on
         * the classic table" was just said: no "Buried spot" / "Classic chair"
         * after it; the key counts as said until the facing changes */
        w_copy(s_face_suppress, sizeof(s_face_suppress), key);
        if (d.terrainish) {
            w_copy(s_last_terrain, sizeof(s_last_terrain), d.name);
        }
        s_face_named_obj = !d.terrainish;
        facing_context(fux, fuz, &d);
        pca_log("WORLD facing read skipped, mech named it: %s", text);
        return;
    }
    if (after_nav && d.hint[0] && strcmp(text, d.name) != 0 && pca_tracker_hinted_since(s_after_nav_t0)) {
        /* the tracker's "Press Space to read" after this walk already said
         * how, whatever it called the target: no second press hint */
        w_copy(text, sizeof(text), d.name);
    }
    if (after_nav && d.hint[0] && strcmp(text, d.name) != 0 && arrival_named(d.name)) {
        if (pca_tracker_lining_up()) {
            return; /* the tracker's push or turn is still running; it ends with how to use it */
        }
        if (pca_tracker_hinted_since(s_after_nav_t0)) {
            /* its "Press Space to read" already said how: nothing to add */
            w_copy(text, sizeof(text), d.name);
        } else {
            /* "Arrived, Your mailbox" named it: add only how to use it ("Press
             * Space to open"); the key stays the full line, so it isn't repeated */
            w_copy(text, sizeof(text), d.hint);
            w_capitalize(text);
        }
    }
    if (after_nav && arrival_named(text)) {
        /* "Arrived, Gyroid" was just said: no second "Gyroid" */
        w_copy(s_face_suppress, sizeof(s_face_suppress), key);
        if (d.terrainish) {
            w_copy(s_last_terrain, sizeof(s_last_terrain), d.name);
        }
        s_face_named_obj = !d.terrainish && !d.is_actor;
        s_after_nav_until = 0;
        facing_context(fux, fuz, &d);
        pca_log("WORLD facing read skipped, the arrival named it: %s", text);
        return;
    }
    if (pca_say_checked(PCA_CH_TILE, text, key, flags)) {
        if (d.terrainish) {
            w_copy(s_last_terrain, sizeof(s_last_terrain), d.name);
        }
        s_face_named_obj = !d.terrainish && !d.is_actor;
        s_after_nav_until = 0;
        /* C now details this tile, not whatever was read before it */
        facing_context(fux, fuz, &d);
    }
}

/* Wall bump (stick pushed, no movement) and water entry cues. */
static void bump_update(const PCAFrame* f) {
    ACTOR* a;
    float dx;
    float dz;
    float moved;
    int hit;
    int walking;
    int in_water;

    if (f->player == NULL) {
        s_still_frames = 0;
        s_in_water = 0;
        return;
    }
    a = (ACTOR*)f->player;
    in_water = a->bg_collision_check.result.is_in_water;
    if (in_water && !s_in_water && f->player_free) {
        pc_access_cue(PC_ACCESS_CUE_WATER, 0.0f);
        pca_log("WORLD entered water");
    }
    s_in_water = in_water;

    if (!f->player_free || !pca_pad_user_stick() || pca_nav_active() || pca_nav_step_mode() ||
        f->main_index == mPlayer_INDEX_PUSH || f->main_index == mPlayer_INDEX_PULL) {
        s_still_frames = 0;
        return;
    }
    dx = a->world.position.x - a->last_world_position.x;
    dz = a->world.position.z - a->last_world_position.z;
    moved = sqrtf(dx * dx + dz * dz);
    hit = a->bg_collision_check.result.hit_wall;
    walking = f->main_index == mPlayer_INDEX_WALK || f->main_index == mPlayer_INDEX_RUN ||
              f->main_index == mPlayer_INDEX_DASH;
    if (moved < 0.3f) {
        s_still_frames++;
    } else {
        s_still_frames = 0;
    }
    if ((((hit & mCoBG_HIT_WALL_FRONT) && moved < 1.0f && walking) || s_still_frames >= 12) &&
        f->ticks - s_last_bump_ticks >= 450) {
        float pan = sinf((float)(u16)f->yaw * (6.2831853f / 65536.0f)) * 0.8f;
        pc_access_cue(PC_ACCESS_CUE_WALL, pan);
        s_last_bump_ticks = f->ticks;
        pca_log("WORLD bump at %d,%d facing %s", f->ux, f->uz, s_dir_words[f->dir4 & 3]);
    }
}

/* ------------------------------------------------------------------------- */
/* Hotkeys                                                                   */
/* ------------------------------------------------------------------------- */

static int act_not_here(void) {
    pca_say("Not available here", PCA_F_INTERRUPT | PCA_F_USER);
    return 1;
}

static void unit_details(int ux, int uz, const WDesc* d, char* out, int size) {
    char tmp[64];
    const WUnit* u = unit_get(ux, uz);

    w_copy(out, size, d->name[0] ? d->name : "Nothing");
    if (d->hint[0]) {
        w_append(out, size, ", ", d->hint);
    }
    if (d->name[0]) {
        snprintf(tmp, sizeof(tmp), "Category %s", pca_category_name(d->cat));
        w_append(out, size, ". ", tmp);
    }
    /* "On floor", not "Ground floor" (which sounds like a storey); nothing
     * after a name that is the ground itself ("Counter", "River") */
    if (!d->name[0] || d->is_actor || (d->cat != PCA_CAT_TERRAIN && d->cat != PCA_CAT_WATER)) {
        snprintf(tmp, sizeof(tmp), "On %s", terrain_word(u, ux, uz));
        w_append(out, size, ". ", tmp);
    }
    if (!d->is_actor && !d->lead && (!(u->flags & WU_VALID) || (u->flags & WU_BLOCKED) || room_raised(u))) {
        w_append(out, size, ". ", "Cannot stand there");
    }
    /* the same position words as Alt+G */
    if (field_is_room()) {
        if (!pca_world_room_pos_text(ux, uz, 0, tmp, sizeof(tmp))) {
            snprintf(tmp, sizeof(tmp), "Column %d, row %d", (ux & 15) + 1, (uz & 15) + 1);
        }
    } else {
        snprintf(tmp, sizeof(tmp), "Tile %d, %d", ux, uz);
    }
    w_append(out, size, ". ", tmp);
}

static int act_read_facing(void) {
    WDesc d;
    char buf[256];
    char ctx[384];
    int ux;
    int uz;
    s16 yaw;
    int dir;
    int fux;
    int fuz;
    int reason = WR_NONE;
    int can;
    int diag;
    const ACTOR* pa;

    if (!world_ready() || !player_unit(&ux, &uz, &yaw)) {
        return act_not_here();
    }
    pa = (const ACTOR*)cur_player();
    dir = yaw_dir4(yaw);
    facing_target(ux, uz, dir, pa->world.position.x, pa->world.position.z, yaw, &fux, &fuz);
    desc_unit(ux, uz, fux, fuz, pa->world.position.x, pa->world.position.z, yaw, &d);
    can = facing_can(ux, uz, fux, fuz, &reason, &diag);
    if (diag && !d.lead) {
        /* the shovel's diagonal target: name it (ground too) and say which way */
        if (!d.name[0]) {
            w_copy(d.name, sizeof(d.name), terrain_word(unit_get(fux, fuz), fux, fuz));
            w_capitalize(d.name);
        }
        w_append(d.name, sizeof(d.name), ", diagonal ", diag_word(fux - ux, fuz - uz));
        d.terrainish = 1; /* no ground word after the direction */
    }
    if (d.hint[0] && d.name[0] && !d.is_actor) {
        /* doors, reading spots, mailboxes, furniture: how to use it replaces "blocked" */
        w_copy(buf, sizeof(buf), d.name);
        w_append(buf, sizeof(buf), ", ", d.hint);
    } else if (d.name[0] && (d.lead || d.goods || d.raised)) {
        /* the name says it all: which way the bridge goes, goods on their
         * table (no "wall" or floor word), a counter or wall */
        w_copy(buf, sizeof(buf), d.name);
    } else if (!can && !d.is_actor) {
        const char* w = block_word(reason, 1, unit_get(fux, fuz)->adx != W_NO_ANCHOR);
        if (!d.name[0]) {
            w_copy(buf, sizeof(buf), w ? w : "blocked");
            w_capitalize(buf);
        } else {
            w_copy(buf, sizeof(buf), d.name);
            if (d.cat != PCA_CAT_WATER && reason != WR_WATER && !(w && w_contains(d.name, w))) {
                w_append(buf, sizeof(buf), ", ", w ? w : "blocked");
            }
        }
    } else {
        const char* t = terrain_word(unit_get(fux, fuz), fux, fuz);
        if (d.name[0]) {
            w_copy(buf, sizeof(buf), d.name);
            if (pca_verbosity() >= 1 && !d.terrainish && !d.is_actor) {
                w_append(buf, sizeof(buf), ", ", t);
            }
        } else {
            w_copy(buf, sizeof(buf), t);
            w_capitalize(buf);
        }
    }
    if (pca_verbosity() >= 2) {
        char dw[24];
        snprintf(dw, sizeof(dw), "you face %s", s_dir_words[dir]);
        w_append(buf, sizeof(buf), ", ", dw);
    }
    pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
    unit_details(fux, fuz, &d, ctx, sizeof(ctx));
    pca_set_context_text(ctx);
    return 1;
}

static int act_read_standing(void) {
    WDesc d;
    char buf[256];
    char ctx[384];
    char acre[24];
    int ux;
    int uz;
    s16 yaw = 0;

    if (!world_ready() || !player_unit(&ux, &uz, &yaw)) {
        return act_not_here();
    }
    memset(&d, 0, sizeof(d));
    d.cat = describe_unit_hint(ux, uz, d.name, sizeof(d.name), d.hint, sizeof(d.hint));
    if (strcmp(d.hint, s_hint_north) == 0) {
        w_copy(d.hint, sizeof(d.hint), s_hint_north_away); /* standing on it, not south of it */
    }
    if (d.cat == PCA_CAT_DOOR) {
        /* on a door unit: how to go in from here */
        int kind = DK_NONE;
        char nm[W_NAME];
        if (door_at(ux, uz, nm, sizeof(nm), &kind)) {
            if (kind == DK_KNOCK && yaw_dir4(yaw) != PCA_DIR_N) {
                w_copy(d.hint, sizeof(d.hint), "face north, then press Space");
            } else {
                w_copy(d.hint, sizeof(d.hint), door_hint(kind, 1));
            }
        }
    }
    w_copy(buf, sizeof(buf), d.name);
    if (d.hint[0] && d.name[0]) {
        w_append(buf, sizeof(buf), ", ", d.hint);
    }
    if (!buf[0] || pca_verbosity() >= 1) {
        const char* t = terrain_word(unit_get(ux, uz), ux, uz);
        if (!w_same_word(t, d.name)) {
            w_append(buf, sizeof(buf), ", ", t);
        }
    }
    w_capitalize(buf);
    if (!field_is_room() && pca_verbosity() >= 1) {
        char tmp[40];
        pca_world_acre_label(ux >> 4, uz >> 4, acre, sizeof(acre));
        snprintf(tmp, sizeof(tmp), "acre %s", acre);
        w_append(buf, sizeof(buf), ", ", tmp);
    }
    pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
    unit_details(ux, uz, &d, ctx, sizeof(ctx));
    pca_set_context_text(ctx);
    return 1;
}

typedef struct {
    char name[64];
    int dx, dz;
    int d2;
    int count;
    int merge; /* terrain-like: never counted */
} WScan;

#define W_SCAN_MAX 64
#define W_SCAN_RADIUS 3

static void scan_add(WScan* list, int* n, const char* name, int cat, int dx, int dz) {
    int d2 = dx * dx + dz * dz;
    int merge = cat == PCA_CAT_NONE || cat == PCA_CAT_TERRAIN || cat == PCA_CAT_WATER || cat == PCA_CAT_BUILDING ||
                cat == PCA_CAT_POI;

    for (int i = 0; i < *n; i++) {
        if (strcmp(list[i].name, name) != 0) {
            continue;
        }
        if (!merge && !list[i].merge) {
            list[i].count++;
        }
        if (d2 < list[i].d2) {
            list[i].dx = dx;
            list[i].dz = dz;
            list[i].d2 = d2;
        }
        return;
    }
    if (*n >= W_SCAN_MAX) {
        return;
    }
    snprintf(list[*n].name, sizeof(list[*n].name), "%s", name);
    list[*n].dx = dx;
    list[*n].dz = dz;
    list[*n].d2 = d2;
    list[*n].count = 1;
    list[*n].merge = merge;
    (*n)++;
}

/* Bugs within the scan square (insect actors: the units under them read as
 * the tree or flower they sit on). Not the one in the net, nor (without
 * spoilers) a pill bug under its rock or a bagworm or spider still in its
 * tree. */
static void scan_insects_nearby(GAME_PLAY* play, int ux, int uz, WScan* list, int* n) {
    ACTOR* c = Actor_info_name_search(&play->actor_info, mAc_PROFILE_INSECT, ACTOR_PART_CONTROL);
    u32 netted = 0;

    if (c == NULL || c->ct_proc != NULL || c->mv_proc == NULL) {
        return;
    }
    if (cur_player() != NULL) {
        netted = mPlib_Get_item_net_catch_label();
    }
    for (int i = 0; i < aINS_ACTOR_NUM; i++) {
        aINS_INSECT_ACTOR* ins = &((aINS_CTRL_ACTOR*)c)->insect_actor[i];
        ACTOR* ia = &ins->tools_actor.actor_class;
        char nm[64];
        u16 item = ins->item;
        int dx;
        int dz;

        if (ins->exist_flag != TRUE || (netted != 0 && netted == (u32)(uintptr_t)ia) ||
            ia->world.position.x < 0.0f || ia->world.position.z < 0.0f) {
            continue;
        }
        if (!g_pc_settings.access_spoilers &&
            ((ins->type == aINS_INSECT_TYPE_PILL_BUG && ins->action == 3) ||
             ((ins->type == aINS_INSECT_TYPE_BAGWORM || ins->type == aINS_INSECT_TYPE_SPIDER) && ins->action == 2))) {
            continue; /* same hidden states as the tracker (ac_ins_dango.c, ac_ins_mino.c) */
        }
        dx = (int)(ia->world.position.x / mFI_UT_WORLDSIZE_X_F) - ux;
        dz = (int)(ia->world.position.z / mFI_UT_WORLDSIZE_Z_F) - uz;
        if (dx < -W_SCAN_RADIUS || dx > W_SCAN_RADIUS || dz < -W_SCAN_RADIUS || dz > W_SCAN_RADIUS) {
            continue;
        }
        if (item == EMPTY_NO && ins->type >= 0 && ins->type < aINS_INSECT_TYPE_NUM) {
            item = (u16)(ITM_INSECT_START + ins->type);
        }
        nm[0] = '\0';
        if (item != EMPTY_NO) {
            pca_text_item_name(nm, sizeof(nm), item);
        }
        if (!nm[0]) {
            w_copy(nm, sizeof(nm), "bug");
        }
        w_capitalize(nm);
        scan_add(list, n, nm, PCA_CAT_BUG, dx, dz);
    }
}

static int act_scan_nearby(void) {
    static WScan list[W_SCAN_MAX];
    GAME_PLAY* play = cur_play();
    char buf[PC_ACCESS_SPEECH_MAX];
    char off[64];
    char item[128];
    int n = 0;
    int ux;
    int uz;
    int limit;
    u32 stands = 0; /* fossil stands listed */

    if (!world_ready() || play == NULL || !player_unit(&ux, &uz, NULL)) {
        return act_not_here();
    }
    for (int dz = -W_SCAN_RADIUS; dz <= W_SCAN_RADIUS; dz++) {
        for (int dx = -W_SCAN_RADIUS; dx <= W_SCAN_RADIUS; dx++) {
            char nm[W_NAME];
            int cat;
            int stand;

            if (dx == 0 && dz == 0) {
                continue;
            }
            cat = describe_unit(ux + dx, uz + dz, nm, sizeof(nm));
            if (nm[0] && cat == PCA_CAT_SIGN && play->scene_id == SCENE_MUSEUM_ROOM_FOSSIL &&
                (stand = fossil_stand_at(ux + dx, uz + dz)) >= 0) {
                /* a stand covers several units: list it once, nearest unit */
                if (stands & (1u << stand)) {
                    for (int i = 0; i < n; i++) {
                        if (strcmp(list[i].name, nm) == 0 && dx * dx + dz * dz < list[i].d2) {
                            list[i].dx = dx;
                            list[i].dz = dz;
                            list[i].d2 = dx * dx + dz * dz;
                        }
                    }
                    continue;
                }
                stands |= 1u << stand;
            }
            if (nm[0]) {
                scan_add(list, &n, nm, cat, dx, dz);
            }
        }
    }
    scan_insects_nearby(play, ux, uz, list, &n);
    for (ACTOR* a = play->actor_info.list[ACTOR_PART_NPC].actor; a != NULL; a = a->next_actor) {
        char nm[64];
        int ax;
        int az;

        if (!npc_visible(a)) {
            continue;
        }
        ax = (int)(a->world.position.x / mFI_UT_WORLDSIZE_X_F) - ux;
        az = (int)(a->world.position.z / mFI_UT_WORLDSIZE_Z_F) - uz;
        if (ax < -W_SCAN_RADIUS || ax > W_SCAN_RADIUS || az < -W_SCAN_RADIUS || az > W_SCAN_RADIUS) {
            continue;
        }
        pca_text_npc_name(nm, sizeof(nm), (struct actor_s*)a);
        if (nm[0]) {
            scan_add(list, &n, nm, PCA_CAT_VILLAGER, ax, az);
        }
    }
    if (n == 0) {
        pca_say("Nothing nearby", PCA_F_INTERRUPT | PCA_F_USER);
        pca_set_context_text("Nothing within 3 tiles");
        return 1;
    }
    /* insertion sort by distance */
    for (int i = 1; i < n; i++) {
        WScan t = list[i];
        int j = i - 1;
        while (j >= 0 && list[j].d2 > t.d2) {
            list[j + 1] = list[j];
            j--;
        }
        list[j + 1] = t;
    }
    buf[0] = '\0';
    limit = pca_verbosity() >= 2 ? 16 : 10;
    for (int i = 0; i < n && i < limit; i++) {
        pca_describe_offset(list[i].dx, list[i].dz, off, sizeof(off));
        w_copy(item, sizeof(item), list[i].name);
        w_append(item, sizeof(item), ", ", off);
        if (list[i].count > 1) {
            char more[24];
            snprintf(more, sizeof(more), "plus %d more", list[i].count - 1);
            w_append(item, sizeof(item), ", ", more);
        }
        w_append(buf, sizeof(buf), ". ", item);
    }
    if (n > limit) {
        snprintf(item, sizeof(item), "%d more", n - limit);
        w_append(buf, sizeof(buf), ". ", item);
    }
    pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
    pca_set_context_text(buf);
    pca_log("WORLD scan: %d groups", n);
    return 1;
}

static int act_location(const PCAFrame* f) {
    char buf[320];
    char lm[200];
    int ux;
    int uz;

    if (cur_play() == NULL) {
        return 0; /* let the info module answer outside play */
    }
    pca_world_location_name(buf, sizeof(buf));
    if (!buf[0]) {
        return 0;
    }
    if (f->scene == SCENE_FG && world_ready() && player_unit(&ux, &uz, NULL)) {
        int items = landmark_items();
        acre_landmark(ux >> 4, uz >> 4, lm, sizeof(lm), items < 3 ? 3 : items);
        w_append(buf, sizeof(buf), ". ", lm);
    }
    pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
    pca_set_context_text(buf);
    return 1;
}

/* Eight-way compass word for yaw (0 = south, 0x4000 = east), the tracker's
 * and mech's words for a casting or shovel facing. */
static const char* yaw_word8(s16 yaw) {
    static const char* const names[8] = { "south", "south-east", "east", "north-east",
                                          "north", "north-west", "west", "south-west" };
    return names[(((u16)yaw + 0x1000) >> 13) & 7];
}

/* A rod, net or shovel in hand: its use follows the exact facing (a cast or
 * swing goes diagonally, the shovel picks diagonal units), so Alt+G says
 * the facing in eight directions, as the tracker's casting spot does. */
static int tool_in_hand(void) {
    Private_c* pr = Common_Get(now_private);
    u16 eq = pr != NULL ? pr->equipment : EMPTY_NO;

    return eq == ITM_ROD || eq == ITM_GOLDEN_ROD || eq == ITM_NET || eq == ITM_GOLDEN_NET || eq == ITM_SHOVEL ||
           eq == ITM_GOLDEN_SHOVEL;
}

static int act_coords(void) {
    char buf[200];
    char acre[24];
    char pos[96];
    GAME_PLAY* play = cur_play();
    int ux;
    int uz;
    s16 yaw;

    if (!world_ready()) {
        return 0;
    }
    if (play != NULL && (g_pca.title_demo || !scene_is_place(play->scene_id))) {
        /* the title screen's demo town has an actor, but it is not you: say
         * where you are, as G does */
        pca_world_location_name(buf, sizeof(buf));
        if (!buf[0]) {
            return act_not_here();
        }
        pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
        pca_set_context_text(buf);
        return 1;
    }
    if (!player_unit(&ux, &uz, &yaw)) {
        return act_not_here();
    }
    if (field_is_room()) {
        /* rows and columns of the room's interior, with its size */
        if (pca_world_room_pos_text(ux, uz, 1, pos, sizeof(pos))) {
            snprintf(buf, sizeof(buf), "%s, facing %s", pos, s_dir_words[yaw_dir4(yaw)]);
        } else {
            snprintf(buf, sizeof(buf), "Column %d, row %d, facing %s", (ux & 15) + 1, (uz & 15) + 1,
                     s_dir_words[yaw_dir4(yaw)]);
        }
    } else {
        pca_world_acre_label(ux >> 4, uz >> 4, acre, sizeof(acre));
        snprintf(buf, sizeof(buf), "Acre %s, column %d, row %d. Tile %d, %d, facing %s", acre, (ux & 15) + 1,
                 (uz & 15) + 1, ux, uz, tool_in_hand() ? yaw_word8(yaw) : s_dir_words[yaw_dir4(yaw)]);
    }
    pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
    pca_set_context_text(buf);
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Module entry points                                                       */
/* ------------------------------------------------------------------------- */

void pca_on_fg_changed(int ux, int uz) {
    /* a structure anchor change affects its footprint up to 3 units away */
    cache_invalidate_rect(ux - 3, uz - 3, ux + 3, uz + 3);
    s_facing_dirty = 1;
    pca_tracker_invalidate();
}

void pca_world_init(void) {
    memset(s_units, 0, sizeof(s_units));
    s_gen = 1;
    s_gen_field = NULL;
    s_loc_pending = 0;
    s_loc_prev_scene = s_loc_prev_bx = s_loc_prev_bz = -1;
    s_announce_back = 0;
    s_acre_bx = s_acre_bz = -1;
    s_acre_cand_count = 0;
    s_facing_hold_until = 0;
    s_still_frames = 0;
    s_in_water = 0;
    s_nav_was_active = 0;
    s_after_nav_until = 0;
    s_after_nav_x = s_after_nav_z = -1;
    reset_facing();
}

void pca_world_update(const PCAFrame* f) {
    if (f->game_class != PCA_GAME_PLAY || f->play == NULL) {
        s_loc_pending = 0;
        return;
    }
    if (f->game_changed) {
        cache_invalidate_all();
        reset_facing();
        s_loc_prev_scene = f->prev_scene;
        s_loc_prev_bx = s_acre_bx;
        s_loc_prev_bz = s_acre_bz;
        s_acre_bx = s_acre_bz = -1;
        s_acre_cand_count = 0;
        s_still_frames = 0;
        s_in_water = 0;
        s_after_nav_until = 0;
        s_loc_pending = 1;
        s_loc_frame = f->frame;
    }
    nav_end_update(f);
    if (!mFI_CheckFieldData()) {
        return;
    }
    cache_check_field();
    /* actors near the player raise collision and swap placeholders without
     * always going through the FG hook: refresh the neighbourhood regularly */
    if ((f->frame % 30) == 0 && f->player) {
        cache_invalidate_rect(f->ux - 24, f->uz - 24, f->ux + 24, f->uz + 24);
    }
    if ((f->frame % 1800) == 0) {
        cache_invalidate_all(); /* safety net for writes that bypass the FG hook */
    }
    location_update(f);
    acre_update(f);
    facing_update(f);
    bump_update(f);
}

int pca_world_action(int action, const PCAFrame* f) {
    switch (action) {
        case PCA_ACT_READ_FACING:
            return act_read_facing();
        case PCA_ACT_READ_STANDING:
            return act_read_standing();
        case PCA_ACT_SCAN_NEARBY:
            return act_scan_nearby();
        case PCA_ACT_LOCATION:
            return act_location(f);
        case PCA_ACT_COORDS:
            return act_coords();
        default:
            return 0;
    }
}
