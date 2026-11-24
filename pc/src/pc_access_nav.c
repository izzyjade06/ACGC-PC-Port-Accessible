/* pc_access_nav.c - Pathfinding, auto-walk, step movement and the look cursor.
 *
 * Auto-walk: multi-goal A* over the current field's units (edges from
 * pca_world_can_step, diagonals only when both L-shaped detours are legal,
 * or along a diagonal wooden bridge or pier, whose corner units are half
 * water and never stood on: pca_world_bridge_diag), then the injected main
 * stick steers toward each unit centre with the
 * camera yaw compensated (player.md 9.1, 11.2). The game keeps doing all
 * collision, footsteps, doors and acre scrolling. When the player stops
 * making progress the unit ahead is marked blocked for a few seconds and the
 * path is planned again; five failures give up with "Path blocked".
 *
 * Step mode (F7): the real stick only picks a compass direction. A new press
 * turns in place when the player faces another way, otherwise it walks
 * exactly one unit (holding keeps walking unit by unit); toward the corner
 * of a diagonal bridge it walks one unit diagonally along the deck. A
 * blocked step plays the wall cue and names the blocker; holding on for a
 * moment pushes into it
 * (chairs, beds, furniture) without ever leaving the unit. While step mode is
 * on and the player is free, the stick stays overridden (zero when idle) so
 * the game never free-walks.
 *
 * Turning in place uses only the stick: it is held more than 90 degrees ahead
 * of the current facing, so the walk code rotates the player (at most 2500
 * per frame) with a target speed of zero (m_player_main_walk.c_inc:131-221).
 * No game state is written and the player does not drift.
 *
 * Arrival: the game targets doors, boards, signs, shop goods and police items
 * through a probe 20 units ahead of the player (item_in_front), which from a
 * unit centre lands exactly on the edge and misses targets to the north or
 * west (research gaps C9/G10/G14). So an adjacent walk ends pressed 12 units
 * toward the target (the wall stops the player if it is solid), and a walk to
 * an outdoor door unit (a villager house's door recess) ends pressed into the
 * building, ready for A. Targets that need the player south of them (boards,
 * signs, buildings, landmarks) and furniture (front side) prefer that side.
 *
 * Look cursor (Ctrl+arrows): a unit cursor that starts on the faced unit and
 * snaps back to it once the player moves or turns (Stardew Access tile viewer).
 *
 * F1 help (registered provider): while auto-walking, right after the look
 * cursor was used, and while step mode is in use. The last two answer only
 * while the player just stands or walks, so the help for fishing, a ready
 * net, sitting or holding furniture (mech) still gets F1. The NES emulator
 * never sees an override: entering it stops any walk and releases the stick
 * (gaps G13).
 */
#include "pc_access_internal.h"
#include "pc_settings.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <dolphin/pad.h>

#include "game.h"
#include "m_play.h"
#include "m_actor.h"
#include "m_player.h"
#include "m_field_info.h"
#include "m_field_make.h"
#include "m_name_table.h"
#include "m_room_type.h"
#include "ac_npc.h"

#define NAV_MAX_W       112
#define NAV_MAX_H       160
#define NAV_MAX_NODES   (NAV_MAX_W * NAV_MAX_H)
#define NAV_MAX_PATH    2048
#define NAV_NONE16      0xFFFF
#define NAV_COST_ORTHO  10
#define NAV_COST_DIAG   14
#define NAV_PI          3.14159265358979f

#define STICK_FULL      72        /* >= 61 is full tilt (mCon_calc clamps to 61) */
#define STICK_SLOW      14        /* just above the 9.9 dead zone */
#define WALK_SPEED      4.875f    /* full walk speed */
#define BRAKE_K         0.767f    /* braking distance = BRAKE_K * speed^2 (0.32625/frame decel, 0.5*speed move) */

#define WAYPOINT_RADIUS 14.0f     /* switch to the next unit this close to a centre */
#define ARRIVE_RADIUS   4.0f
#define STEP_EXTEND_D   16.0f     /* held step: extend to the next unit this close to the centre */
#define STUCK_MS        600
#define STUCK_GOAL_MS   200
#define MAX_FAILS       5
#define DYN_SLOTS       16
#define DYN_MS          3000
#define TURN_AHEAD      0x5800    /* > 90 deg + one 2500 step: walk target speed stays 0 */
#define TURN_MAX_FRAMES 45
#define STEP_REPEAT_MS  300       /* hold after a turn: wait before the first step */
#define STEP_PUSH_MS    400       /* hold into a blocked unit this long before pushing */
#define AMBIENT_PAUSE   400
#define PRESS_ORTHO     12.0f     /* adjacent stop: final point this far toward the target */
#define PRESS_DIAG      10.0f     /* per axis for a diagonal stop (talk distance 55 < 56.6) */
#define PRESS_DOOR      14.0f     /* door recess: into the building wall */
#define PRESS_MAG       32        /* move_pR 0.52 < 0.6: never sits on a chair or lies on a bed */
#define CURSOR_HELP_MS  20000     /* F1 explains the look cursor this long after it was used */
#define STEP_HELP_MS    8000      /* F1 explains step mode this long after a step, turn, bump or toggle */

enum { TURN_STEP = 1, TURN_ARRIVE = 2 };

static const int s_dx4[4] = { 0, 1, 0, -1 };   /* PCA_DIR_S, E, N, W */
static const int s_dz4[4] = { 1, 0, -1, 0 };
static const int s_dx8[8] = { 0, 1, 0, -1, 1, 1, -1, -1 };
static const int s_dz8[8] = { 1, 0, -1, 0, 1, -1, 1, -1 };
static const char* const s_dir_names[4] = { "south", "east", "north", "west" };

/* Shared between the nav and world modules only (same owner; not part of
 * pc_access_internal.h). pca_world_bridge_diag (pc_access_world.c): 1 when
 * the diagonal step from (ux, uz) by (sx, sz) follows a diagonal wooden
 * bridge or pier past its half-water corner units. pca_nav_arrival_name
 * (below): what the last "Arrived, X" named, so the facing reader does not
 * repeat it. */
int pca_world_bridge_diag(int ux, int uz, int sx, int sz);
const char* pca_nav_arrival_name(void);

/* ------------------------------------------------------------------------- */
/* Grid                                                                      */
/* ------------------------------------------------------------------------- */

typedef struct {
    int x0, z0, w, h;
} NavGrid;

static NavGrid s_grid;

/* Loads the current field's unit bounds; 0 when there is no field. */
static int grid_setup(void) {
    int x0, z0, x1, z1;

    if (g_pca.game_class != PCA_GAME_PLAY || !g_pca.play) {
        return 0;
    }
    if (!pca_world_field_bounds(&x0, &z0, &x1, &z1) || x1 < x0 || z1 < z0) {
        return 0;
    }
    s_grid.x0 = x0;
    s_grid.z0 = z0;
    s_grid.w = x1 - x0 + 1;
    s_grid.h = z1 - z0 + 1;
    if (s_grid.w > NAV_MAX_W) s_grid.w = NAV_MAX_W;
    if (s_grid.h > NAV_MAX_H) s_grid.h = NAV_MAX_H;
    return 1;
}

static int grid_in(int ux, int uz) {
    return ux >= s_grid.x0 && uz >= s_grid.z0 && ux < s_grid.x0 + s_grid.w && uz < s_grid.z0 + s_grid.h;
}

static int node_of(int ux, int uz) {
    return (uz - s_grid.z0) * s_grid.w + (ux - s_grid.x0);
}

static float unit_centre(int u) {
    return (float)u * 40.0f + 20.0f;
}

/* Raw layer-0 FG item of a unit in the current field (read-only); RSV_NO when
 * there is none. Same indexing as mFI_GetBlockNum. */
static mActor_name_t fg_item(int ux, int uz) {
    const mFM_fdinfo_c* fd = g_fdinfo;
    const mActor_name_t* items;
    int bx = ux >> 4, bz = uz >> 4;

    if (!mFI_CheckFieldData() || fd == NULL || fd->block_info == NULL || ux < 0 || uz < 0 ||
        bx >= fd->block_x_max || bz >= fd->block_z_max) {
        return RSV_NO;
    }
    items = fd->block_info[bx + bz * fd->block_x_max].fg_info.items_p;
    return items != NULL ? items[(uz & 15) * UT_X_NUM + (ux & 15)] : (mActor_name_t)RSV_NO;
}

/* ------------------------------------------------------------------------- */
/* Edge cache (valid for one frame, or until invalidated)                     */
/* ------------------------------------------------------------------------- */

static u8 s_edge[NAV_MAX_NODES];          /* bit d: pca_world_can_step(unit, d) */
static u32 s_edge_stamp[NAV_MAX_NODES];
static u32 s_edge_epoch = 1;
static u32 s_edge_frame = 0xFFFFFFFFu;

static void edge_epoch_refresh(void) {
    if (s_edge_frame != g_pca.frame) {
        s_edge_frame = g_pca.frame;
        s_edge_epoch++;
    }
}

static void edge_invalidate(void) {
    s_edge_epoch++;
}

static int node_edges(int n, int ux, int uz) {
    if (s_edge_stamp[n] != s_edge_epoch) {
        int mask = 0;
        for (int d = 0; d < 4; d++) {
            if (grid_in(ux + s_dx4[d], uz + s_dz4[d]) && pca_world_can_step(ux, uz, d)) {
                mask |= 1 << d;
            }
        }
        s_edge[n] = (u8)mask;
        s_edge_stamp[n] = s_edge_epoch;
    }
    return s_edge[n];
}

/* ------------------------------------------------------------------------- */
/* Temporary blocks (units we got stuck on: NPCs, unspawned objects)          */
/* ------------------------------------------------------------------------- */

static struct {
    int node;
    Uint32 until;
} s_dyn[DYN_SLOTS];
static u8 s_dyn_flag[NAV_MAX_NODES];

static void dyn_clear(void) {
    for (int i = 0; i < DYN_SLOTS; i++) {
        if (s_dyn[i].node >= 0 && s_dyn[i].node < NAV_MAX_NODES) {
            s_dyn_flag[s_dyn[i].node] = 0;
        }
        s_dyn[i].node = -1;
    }
}

static void dyn_add(int ux, int uz) {
    int slot = 0;
    int n;

    if (!grid_in(ux, uz)) {
        return;
    }
    n = node_of(ux, uz);
    for (int i = 0; i < DYN_SLOTS; i++) {
        if (s_dyn[i].node == n) {
            s_dyn[i].until = g_pca.ticks + DYN_MS; /* refresh: a second slot would clear the flag early */
            return;
        }
    }
    for (int i = 0; i < DYN_SLOTS; i++) {
        if (s_dyn[i].node < 0) {
            slot = i;
            break;
        }
        if ((Sint32)(s_dyn[i].until - s_dyn[slot].until) < 0) {
            slot = i; /* overwrite the one expiring first */
        }
    }
    if (s_dyn[slot].node >= 0) {
        s_dyn_flag[s_dyn[slot].node] = 0;
    }
    s_dyn[slot].node = n;
    s_dyn[slot].until = g_pca.ticks + DYN_MS;
    s_dyn_flag[n] = 1;
}

static void dyn_expire(Uint32 now) {
    for (int i = 0; i < DYN_SLOTS; i++) {
        if (s_dyn[i].node >= 0 && (Sint32)(now - s_dyn[i].until) >= 0) {
            s_dyn_flag[s_dyn[i].node] = 0;
            s_dyn[i].node = -1;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* A* / Dijkstra                                                             */
/* ------------------------------------------------------------------------- */

typedef struct {
    int n;
    int x[8], z[8];
} NavGoals;

static u32 s_g[NAV_MAX_NODES];
static u32 s_key[NAV_MAX_NODES];
static u16 s_par[NAV_MAX_NODES];
static u32 s_seen[NAV_MAX_NODES];
static u32 s_done[NAV_MAX_NODES];
static int s_hpos[NAV_MAX_NODES];
static u16 s_heap[NAV_MAX_NODES];
static int s_hn = 0;
static u32 s_search_id = 0;
static int s_start_node = -1;

static void heap_up(int i) {
    u16 n = s_heap[i];
    u32 k = s_key[n];

    while (i > 0) {
        int p = (i - 1) / 2;
        if (s_key[s_heap[p]] <= k) {
            break;
        }
        s_heap[i] = s_heap[p];
        s_hpos[s_heap[i]] = i;
        i = p;
    }
    s_heap[i] = n;
    s_hpos[n] = i;
}

static void heap_down(int i) {
    u16 n = s_heap[i];
    u32 k = s_key[n];

    for (;;) {
        int c = i * 2 + 1;
        if (c >= s_hn) {
            break;
        }
        if (c + 1 < s_hn && s_key[s_heap[c + 1]] < s_key[s_heap[c]]) {
            c++;
        }
        if (s_key[s_heap[c]] >= k) {
            break;
        }
        s_heap[i] = s_heap[c];
        s_hpos[s_heap[i]] = i;
        i = c;
    }
    s_heap[i] = n;
    s_hpos[n] = i;
}

static void heap_push(int n) {
    if (s_hpos[n] >= 0) {
        heap_up(s_hpos[n]);
        return;
    }
    s_heap[s_hn] = (u16)n;
    s_hpos[n] = s_hn;
    s_hn++;
    heap_up(s_hn - 1);
}

static int heap_pop(void) {
    int top = s_heap[0];

    s_hn--;
    if (s_hn > 0) {
        s_heap[0] = s_heap[s_hn];
        s_hpos[s_heap[0]] = 0;
        heap_down(0);
    }
    s_hpos[top] = -1;
    return top;
}

/* Zone the current walk keeps out of where it can (pca_nav_avoid_next): a
 * tree bug's trunk, where every step adds to its stress whatever the speed
 * (aINS_get_stress_sub, ac_insect_move.c_inc:117-150: x5 within 40 units,
 * x2 within 60), so routing round it matters and walking slower does not.
 * `next` is armed by the caller and taken by the next walk_start. */
#define AVOID_COST_NEAR 60        /* within the zone: six tiles of detour */
#define AVOID_COST_EDGE 8         /* within 20 units beyond it */
static struct {
    int active;
    float x, z, r;
} s_avoid, s_avoid_next;

/* Extra cost of standing on unit (ux, uz) for the current walk. */
static u32 avoid_cost(int ux, int uz) {
    float dx, dz, d2;

    if (!s_avoid.active) {
        return 0;
    }
    dx = unit_centre(ux) - s_avoid.x;
    dz = unit_centre(uz) - s_avoid.z;
    d2 = dx * dx + dz * dz;
    if (d2 < s_avoid.r * s_avoid.r) {
        return AVOID_COST_NEAR;
    }
    if (d2 < (s_avoid.r + 20.0f) * (s_avoid.r + 20.0f)) {
        return AVOID_COST_EDGE;
    }
    return 0;
}

/* Octile distance to the nearest goal (0 for a flood). */
static u32 heuristic(const NavGoals* g, int ux, int uz) {
    u32 best = 0xFFFFFFFFu;

    if (!g || g->n <= 0) {
        return 0;
    }
    for (int i = 0; i < g->n; i++) {
        int dx = abs(ux - g->x[i]), dz = abs(uz - g->z[i]);
        int mn = dx < dz ? dx : dz;
        u32 h = (u32)(NAV_COST_ORTHO * (dx + dz) + (NAV_COST_DIAG - 2 * NAV_COST_ORTHO) * mn);
        if (h < best) {
            best = h;
        }
    }
    return best;
}

static int is_goal(const NavGoals* g, int ux, int uz) {
    for (int i = 0; g && i < g->n; i++) {
        if (g->x[i] == ux && g->z[i] == uz) {
            return 1;
        }
    }
    return 0;
}

/* Multi-goal A* from (sx,sz). With goals == NULL it floods the whole reachable
 * area (Dijkstra) and returns -1. Returns the goal node reached, or -1. */
static int nav_search(int sx, int sz, const NavGoals* goals, int use_dyn) {
    int start;
    int start_mask = -1; /* edges out of a start unit that can't be stood on, -1: the normal ones */

    if (!grid_in(sx, sz)) {
        return -1;
    }
    edge_epoch_refresh();
    if (!pca_world_unit_walkable(sx, sz)) {
        /* standing in the low corner of a slanted unit (the countdown
         * board's front corners) or another unit the world calls blocked:
         * its own corners would make every edge a cliff, so leave it by any
         * edge with a corner at the player's height */
        start_mask = 0;
        for (int d = 0; d < 4; d++) {
            if (grid_in(sx + s_dx4[d], sz + s_dz4[d]) &&
                (pca_world_can_step(sx, sz, d) || pca_world_can_leave(sx, sz, d, g_pca.py))) {
                start_mask |= 1 << d;
            }
        }
    }
    s_search_id++;
    s_hn = 0;
    start = node_of(sx, sz);
    s_start_node = start;
    s_seen[start] = s_search_id;
    s_g[start] = 0;
    s_par[start] = NAV_NONE16;
    s_hpos[start] = -1;
    s_key[start] = heuristic(goals, sx, sz);
    heap_push(start);

    while (s_hn > 0) {
        int n = heap_pop();
        int ux = s_grid.x0 + n % s_grid.w;
        int uz = s_grid.z0 + n / s_grid.w;
        int mask;

        s_done[n] = s_search_id;
        if (goals && is_goal(goals, ux, uz)) {
            return n;
        }
        mask = (n == start && start_mask >= 0) ? start_mask : node_edges(n, ux, uz);
        for (int k = 0; k < 8; k++) {
            int nx = ux + s_dx8[k], nz = uz + s_dz8[k];
            int m, cost;
            u32 ng;

            if (k < 4) {
                if (!(mask & (1 << k))) {
                    continue;
                }
                cost = NAV_COST_ORTHO;
            } else {
                int dirx = s_dx8[k] > 0 ? PCA_DIR_E : PCA_DIR_W;
                int dirz = s_dz8[k] > 0 ? PCA_DIR_S : PCA_DIR_N;
                int na, nb;

                if (!grid_in(nx, nz)) {
                    continue;
                }
                /* acre borders are crossed straight (the wade trigger wants a straight push) */
                if (!g_pca.indoors && ((ux >> 4) != (nx >> 4) || (uz >> 4) != (nz >> 4))) {
                    continue;
                }
                na = node_of(nx, uz);
                nb = node_of(ux, nz);
                if (use_dyn && (s_dyn_flag[na] || s_dyn_flag[nb])) {
                    continue;
                }
                /* both L-shaped detours must be legal: never squeeze past a
                 * corner. Diagonal wooden bridges and piers have no legal
                 * detour (their corner units are half water): the world
                 * allows the step along the deck instead. */
                if (!((mask & (1 << dirx)) && (mask & (1 << dirz)) && (node_edges(na, nx, uz) & (1 << dirz)) &&
                      (node_edges(nb, ux, nz) & (1 << dirx))) &&
                    !pca_world_bridge_diag(ux, uz, s_dx8[k], s_dz8[k])) {
                    continue;
                }
                cost = NAV_COST_DIAG;
            }
            m = node_of(nx, nz);
            if (use_dyn && s_dyn_flag[m]) {
                continue;
            }
            if (s_done[m] == s_search_id) {
                continue;
            }
            if (goals && !is_goal(goals, nx, nz)) {
                cost += (int)avoid_cost(nx, nz); /* walks only: the distance flood stays true */
            }
            ng = s_g[n] + (u32)cost;
            if (s_seen[m] != s_search_id) {
                s_seen[m] = s_search_id;
                s_hpos[m] = -1;
                s_g[m] = ng;
                s_par[m] = (u16)n;
                s_key[m] = ng + heuristic(goals, nx, nz);
                heap_push(m);
            } else if (ng < s_g[m]) {
                s_g[m] = ng;
                s_par[m] = (u16)n;
                s_key[m] = ng + heuristic(goals, nx, nz);
                heap_push(m);
            }
        }
    }
    return -1;
}

/* ------------------------------------------------------------------------- */
/* Walking-distance flood for pca_nav_path_distance                           */
/* ------------------------------------------------------------------------- */

static u16 s_flood[NAV_MAX_NODES];
static struct {
    int ok;
    int ux, uz, scene;
    NavGrid grid;
    u32 hash;
} s_fl;

/* Hash of the current field's FG item and buried layers (once per frame). */
static u32 fg_hash(void) {
    static u32 hash = 0;
    static u32 hash_frame = 0xFFFFFFFFu;
    u32 h = 2166136261u;

    if (hash_frame == g_pca.frame) {
        return hash;
    }
    hash_frame = g_pca.frame;
    if (mFI_CheckFieldData() && g_fdinfo != NULL && g_fdinfo->block_info != NULL) {
        int nblk = g_fdinfo->block_x_max * g_fdinfo->block_z_max;
        for (int i = 0; i < nblk; i++) {
            const mFM_fg_info_c* fg = &g_fdinfo->block_info[i].fg_info;
            if (fg->items_p) {
                for (int j = 0; j < UT_TOTAL_NUM; j++) {
                    h = (h ^ fg->items_p[j]) * 16777619u;
                }
            }
            if (fg->deposit_p) {
                for (int j = 0; j < UT_Z_NUM; j++) {
                    h = (h ^ fg->deposit_p[j]) * 16777619u;
                }
            }
        }
    }
    hash = h;
    return h;
}

/* Recomputes the flood when the player unit, scene, field or FG changed. */
static int flood_ensure(const PCAFrame* f) {
    u32 h;
    int total;

    if (!grid_setup() || !grid_in(f->ux, f->uz)) {
        s_fl.ok = 0;
        return 0;
    }
    h = fg_hash();
    if (s_fl.ok && s_fl.ux == f->ux && s_fl.uz == f->uz && s_fl.scene == f->scene && s_fl.hash == h &&
        memcmp(&s_fl.grid, &s_grid, sizeof(s_grid)) == 0) {
        return 1;
    }
    nav_search(f->ux, f->uz, NULL, 0);
    total = s_grid.w * s_grid.h;
    for (int n = 0; n < total; n++) {
        s_flood[n] = (s_seen[n] == s_search_id && s_g[n] < NAV_NONE16) ? (u16)s_g[n] : (u16)NAV_NONE16;
    }
    s_fl.ok = 1;
    s_fl.ux = f->ux;
    s_fl.uz = f->uz;
    s_fl.scene = f->scene;
    s_fl.grid = s_grid;
    s_fl.hash = h;
    return 1;
}

/* Walking distance in tiles; an unwalkable unit (tree, rock, house) counts as
 * the distance to its nearest reachable neighbour plus one. A unit one can
 * stand on that the flood never reached is unreachable (a cliff top, the
 * far bank), however close a reached neighbour is. */
int pca_nav_path_distance(int ux, int uz) {
    const PCAFrame* f = &g_pca;
    int best = -1;
    int n;

    if (f->game_class != PCA_GAME_PLAY || !f->play || !f->player || !flood_ensure(f) || !grid_in(ux, uz)) {
        return -1;
    }
    n = node_of(ux, uz);
    if (s_flood[n] != NAV_NONE16) {
        return (s_flood[n] + 5) / 10;
    }
    if (pca_world_unit_walkable(ux, uz)) {
        return -1;
    }
    for (int k = 0; k < 8; k++) {
        int nx = ux + s_dx8[k], nz = uz + s_dz8[k];
        int c;
        if (!grid_in(nx, nz) || s_flood[node_of(nx, nz)] == NAV_NONE16) {
            continue;
        }
        c = s_flood[node_of(nx, nz)] + (k < 4 ? NAV_COST_ORTHO : NAV_COST_DIAG);
        if (best < 0 || c < best) {
            best = c;
        }
    }
    return best < 0 ? -1 : (best + 5) / 10;
}

/* ------------------------------------------------------------------------- */
/* Offsets                                                                   */
/* ------------------------------------------------------------------------- */

void pca_describe_offset(int dx, int dz, char* out, int size) {
    int n = 0;

    if (!out || size <= 0) {
        return;
    }
    out[0] = '\0';
    if (dx == 0 && dz == 0) {
        snprintf(out, size, "here");
        return;
    }
    if (dz != 0) {
        n = snprintf(out, size, "%d %s", abs(dz), dz < 0 ? "north" : "south");
        if (n < 0 || n >= size) {
            return;
        }
    }
    if (dx != 0) {
        snprintf(out + n, size - n, "%s%d %s", n ? ", " : "", abs(dx), dx > 0 ? "east" : "west");
    }
}

/* ------------------------------------------------------------------------- */
/* Stick                                                                     */
/* ------------------------------------------------------------------------- */

static struct {
    int active;
    s8 x, y;
} s_want;
static int s_stick_owned = 0;

/* Stick vector that makes the player head toward world_yaw (0 = south,
 * 0x4000 = east), compensating the camera yaw (player.md 11.2). */
static void want_stick(const PCAFrame* f, s16 world_yaw, int mag) {
    s16 cam = (s16)0x8000;
    s16 phi;
    float r;
    int x, y;

    if (f->play) {
        cam = ((GAME_PLAY*)f->play)->camera.direction.y;
    }
    phi = (s16)(world_yaw + 0x4000 - cam);
    r = (float)phi * (2.0f * NAV_PI / 65536.0f);
    x = (int)floorf(cosf(r) * (float)mag + 0.5f);
    y = (int)floorf(sinf(r) * (float)mag + 0.5f);
    if (x > 127) x = 127;
    if (x < -127) x = -127;
    if (y > 127) y = 127;
    if (y < -127) y = -127;
    s_want.active = 1;
    s_want.x = (s8)x;
    s_want.y = (s8)y;
}

static s16 yaw_to_point(const PCAFrame* f, float tx, float tz) {
    return (s16)(int)(atan2f(tx - f->px, tz - f->pz) * (32768.0f / NAV_PI));
}

/* Name of a villager or special NPC standing on (exact) or overlapping the
 * centre of a unit. The world's unit descriptions leave actors out, so this
 * explains a step that stalled although the edge was open, and names who
 * stands on the look cursor's unit. Read-only. */
static int npc_on_unit(const PCAFrame* f, int ux, int uz, int exact, char* out, int size) {
    GAME_PLAY* play;
    float cx = unit_centre(ux), cz = unit_centre(uz);

    out[0] = '\0';
    if (f->game_class != PCA_GAME_PLAY || !f->play) {
        return 0;
    }
    play = (GAME_PLAY*)f->play;
    for (ACTOR* a = play->actor_info.list[ACTOR_PART_NPC].actor; a != NULL; a = a->next_actor) {
        float dx, dz;

        /* same visibility rule as the world module (hidden NPCs are not "in the way") */
        if (a->ct_proc != NULL || a->mv_proc == NULL || (a->state_bitfield & ACTOR_STATE_INVISIBLE) ||
            ((NPC_ACTOR*)a)->condition_info.hide_flg || a->world.position.x < 0.0f || a->world.position.z < 0.0f) {
            continue;
        }
        if (exact) {
            /* standing on the unit, as the facing reader counts it */
            if ((int)(a->world.position.x / 40.0f) != ux || (int)(a->world.position.z / 40.0f) != uz) {
                continue;
            }
        } else {
            dx = a->world.position.x - cx;
            dz = a->world.position.z - cz;
            if (dx * dx + dz * dz > 30.0f * 30.0f) {
                continue;
            }
        }
        pca_text_npc_name(out, size, (struct actor_s*)a);
        if (!out[0]) {
            snprintf(out, size, "Someone");
        }
        return 1;
    }
    return 0;
}

/* Step mode holds the stick while the player can walk freely (not while
 * pushing/pulling furniture, sitting, in menus or talking). */
static int step_controllable(const PCAFrame* f) {
    return g_pc_settings.access_step_mode && f->game_class == PCA_GAME_PLAY && f->player != NULL &&
           f->player_free && f->main_index != mPlayer_INDEX_PUSH && f->main_index != mPlayer_INDEX_PULL;
}

/* Applies the frame's stick decision: the walk/turn vector, a zero stick in
 * step mode, or no override at all. */
static void stick_apply(const PCAFrame* f) {
    if (s_want.active) {
        pca_pad_set_stick(1, s_want.x, s_want.y);
        s_stick_owned = 1;
    } else if (step_controllable(f)) {
        pca_pad_set_stick(1, 0, 0);
        s_stick_owned = 1;
    } else if (s_stick_owned) {
        pca_pad_set_stick(0, 0, 0);
        s_stick_owned = 0;
    }
}

/* ------------------------------------------------------------------------- */
/* Walk / turn state                                                         */
/* ------------------------------------------------------------------------- */

static struct {
    int active;
    int step;               /* single unit step from step mode */
    int step_dir;
    int adjacent;
    int tx, tz;             /* requested target unit */
    int gx, gz;             /* unit the path ends on */
    int prefer;             /* adjacent: preferred side of the target (PCA_DIR_*), -1 any */
    int press_dir;          /* plain walk to a door unit: press into the building (PCA_DIR_*), -1 none */
    int press;              /* final point is offset from the last unit centre */
    float pox, poz;         /* that offset in world units */
    char label[96];
    s16 px[NAV_MAX_PATH], pz[NAV_MAX_PATH];
    int len, idx, partial;
    float best_d;
    Uint32 progress_ticks;
    int fails, adv_since_fail;
    int near;               /* the target unit itself is unreachable: the path stops close to it */
    int near_retried;       /* a "near" arrival close to the target was planned once more */
    int face;               /* turn to face_yaw on arrival (pca_nav_walk_to_facing) */
    s16 face_yaw;
} s_walk;

static struct {
    int active, kind, frames;
    s16 target, prev_yaw;
    int prev_diff;
} s_turn;

static int s_nav_scene = -1;

static struct {
    int dir;                /* direction held on the real stick, -1 none */
    int latched;            /* direction that must be released before it acts */
    int fresh;              /* new press not processed yet */
    int blocked_said;       /* blocked feedback already given for this hold */
    int stuck_said;         /* a step stalled (NPC in the way) and was reported */
    Uint32 wait_until;      /* held repeat waits until then */
    Uint32 blocked_ticks;   /* when the blocked feedback was given */
    int push_ux, push_uz;   /* unit the blocked push started in */
    int push_ok;            /* a held push may lean into the blocker (furniture, building wall) */
    Uint32 used_ticks;      /* last toggle-on, step, turn or bump (F1 help context) */
} s_step;

static struct {
    int valid, x, z, scene, bx, bz;
    int pux, puz, pdir;     /* player unit and facing at the last cursor action */
    Uint32 ticks;           /* time of the last cursor action (F1 help context) */
    int help;               /* F1 may explain the cursor (cleared once an auto-walk starts) */
} s_cur;

static void step_begin(const PCAFrame* f, int dir, int nx, int nz);

static void nav_stop(const char* reason) {
    int was = s_walk.active || s_turn.active;

    s_walk.active = 0;
    s_turn.active = 0;
    s_want.active = 0;
    if (was) {
        pca_log("NAV stop%s%s", reason ? ": " : "", reason ? reason : "");
    }
    stick_apply(&g_pca);
    if (was && reason && *reason) {
        pca_say(reason, PCA_F_INTERRUPT | PCA_F_USER);
    }
}

void pca_nav_cancel(const char* reason) {
    nav_stop(reason);
}

int pca_nav_active(void) {
    return (s_walk.active && !s_walk.step) || (s_turn.active && s_turn.kind == TURN_ARRIVE);
}

int pca_nav_step_mode(void) {
    return g_pc_settings.access_step_mode != 0;
}

static void turn_start(const PCAFrame* f, s16 yaw, int kind) {
    s_turn.active = 1;
    s_turn.kind = kind;
    s_turn.frames = 0;
    s_turn.target = yaw;
    s_turn.prev_yaw = f->yaw;
    s_turn.prev_diff = 0;
    s_nav_scene = f->scene;
}

static char s_arrived_name[128]; /* what the last "Arrived, X" named ("" if nothing) */

const char* pca_nav_arrival_name(void) {
    return s_arrived_name;
}

static void announce_arrival(void) {
    char name[128];
    char buf[192];

    name[0] = '\0';
    s_arrived_name[0] = '\0';
    if (pca_tracker_arrival_quiet()) {
        /* the tracker says what happened instead, this same frame ("Evening
         * cicada flew away", a character who moved is walked to again): two
         * interrupting lines would cut this one off unheard */
        pca_log("NAV arrival line left to the tracker");
        return;
    }
    if (s_walk.label[0]) {
        snprintf(name, sizeof(name), "%s", s_walk.label);
    } else if (s_walk.adjacent) {
        pca_world_describe_unit(s_walk.tx, s_walk.tz, name, sizeof(name));
    }
    pc_access_cue(PC_ACCESS_CUE_ARRIVED, 0.0f);
    if (s_walk.near) {
        snprintf(buf, sizeof(buf), name[0] ? "Arrived near %s" : "Arrived as close as possible", name);
    } else if (name[0] && pca_verbosity() > 0) {
        snprintf(buf, sizeof(buf), "Arrived, %s", name);
    } else {
        snprintf(buf, sizeof(buf), "Arrived");
        name[0] = '\0';
    }
    snprintf(s_arrived_name, sizeof(s_arrived_name), "%s", name);
    pca_say(buf, PCA_F_INTERRUPT);
}

static void turn_finish(void) {
    int kind = s_turn.kind;

    s_turn.active = 0;
    pca_log("NAV turn done yaw target %04x after %d frames", (unsigned)(u16)s_turn.target, s_turn.frames);
    if (kind == TURN_ARRIVE) {
        announce_arrival();
    }
}

/* Rotates in place: stick held TURN_AHEAD past the facing, toward the target. */
static void turn_update(const PCAFrame* f) {
    int diff = (s16)(s_turn.target - f->yaw);
    int moved = abs((s16)(f->yaw - s_turn.prev_yaw));
    int tol = 1400;

    if (moved / 2 + 300 > tol) {
        tol = moved / 2 + 300; /* bigger per-frame steps at low frame rates */
    }
    if (tol > 0x1800) {
        tol = 0x1800;
    }
    if (abs(diff) <= tol || s_turn.frames >= TURN_MAX_FRAMES ||
        (s_turn.frames > 0 && s_turn.prev_diff != 0 && (diff > 0) != (s_turn.prev_diff > 0) && abs(diff) < 0x2000)) {
        turn_finish();
        return;
    }
    want_stick(f, (s16)(f->yaw + (diff > 0 ? TURN_AHEAD : -TURN_AHEAD)), STICK_FULL);
    s_turn.prev_yaw = f->yaw;
    s_turn.prev_diff = diff;
    s_turn.frames++;
}

/* Goals for adjacent=1: stage 0 the preferred side only, stage 1 orthogonal
 * neighbours, stage 2 diagonals. */
static void build_adjacent_goals(int tx, int tz, int stage, int use_dyn, NavGoals* g) {
    int k0 = stage == 2 ? 4 : 0;
    int k1 = k0 + 4;

    if (stage == 0) {
        if (s_walk.prefer < 0 || s_walk.prefer > 3) {
            g->n = 0;
            return;
        }
        k0 = s_walk.prefer; /* s_dx8/s_dz8 0..3 follow PCA_DIR_* */
        k1 = k0 + 1;
    }
    g->n = 0;
    for (int k = k0; k < k1; k++) {
        int x = tx + s_dx8[k], z = tz + s_dz8[k];
        int own = x == g_pca.ux && z == g_pca.uz;
        if (!grid_in(x, z)) {
            continue;
        }
        if (!own && (!pca_world_unit_walkable(x, z) || (use_dyn && s_dyn_flag[node_of(x, z)]))) {
            continue;
        }
        g->x[g->n] = x;
        g->z[g->n] = z;
        g->n++;
    }
}

/* Copies the search result (start excluded) into s_walk.px/pz. */
static int store_path(int goal) {
    int cnt = 0, i, n;

    for (n = goal; n != s_start_node; n = s_par[n]) {
        if (n == NAV_NONE16 || cnt > NAV_MAX_NODES) {
            return 0;
        }
        cnt++;
    }
    s_walk.partial = cnt > NAV_MAX_PATH;
    s_walk.len = cnt > NAV_MAX_PATH ? NAV_MAX_PATH : cnt;
    i = cnt - 1;
    for (n = goal; n != s_start_node; n = s_par[n], i--) {
        if (i < NAV_MAX_PATH) {
            s_walk.px[i] = (s16)(s_grid.x0 + n % s_grid.w);
            s_walk.pz[i] = (s16)(s_grid.z0 + n / s_grid.w);
        }
    }
    s_walk.gx = s_grid.x0 + goal % s_grid.w;
    s_walk.gz = s_grid.z0 + goal / s_grid.w;
    return 1;
}

/* Offset of the final point from the last unit centre (see the header): an
 * adjacent stop leans toward the target, a door unit into the building. */
static void walk_press_setup(void) {
    s_walk.press = 0;
    s_walk.pox = 0.0f;
    s_walk.poz = 0.0f;
    if (s_walk.step || s_walk.partial) {
        return;
    }
    if (s_walk.adjacent || (s_walk.near && abs(s_walk.tx - s_walk.gx) <= 1 && abs(s_walk.tz - s_walk.gz) <= 1)) {
        int dx = s_walk.tx - s_walk.gx, dz = s_walk.tz - s_walk.gz;
        float k;

        dx = dx > 0 ? 1 : dx < 0 ? -1 : 0;
        dz = dz > 0 ? 1 : dz < 0 ? -1 : 0;
        if (dx == 0 && dz == 0) {
            return;
        }
        k = (dx != 0 && dz != 0) ? PRESS_DIAG : PRESS_ORTHO;
        s_walk.pox = (float)dx * k;
        s_walk.poz = (float)dz * k;
        s_walk.press = 1;
    } else if (s_walk.press_dir >= 0 && s_walk.press_dir <= 3 && s_walk.gx == s_walk.tx && s_walk.gz == s_walk.tz) {
        s_walk.pox = (float)s_dx4[s_walk.press_dir] * PRESS_DOOR;
        s_walk.poz = (float)s_dz4[s_walk.press_dir] * PRESS_DOOR;
        s_walk.press = 1;
    }
}

/* The target unit itself can't be reached (a raised shop door, a building
 * footprint, a fenced or cliff-top spot): aim for its neighbours, then for
 * the reachable units closest to it (up to 8 units away). */
static int plan_nearest(int sx, int sz, int use_dyn) {
    NavGoals g;
    int found = -1;

    if (!s_walk.adjacent) {
        for (int stage = 1; stage <= 2 && found < 0; stage++) {
            build_adjacent_goals(s_walk.tx, s_walk.tz, stage, use_dyn, &g);
            if (g.n > 0) {
                found = nav_search(sx, sz, &g, use_dyn);
            }
        }
        if (found >= 0) {
            return found;
        }
    }
    if (!flood_ensure(&g_pca)) {
        return -1;
    }
    for (int r = 1; r <= 8 && found < 0; r++) {
        g.n = 0;
        for (int dz = -r; dz <= r && g.n < 8; dz++) {
            for (int dx = -r; dx <= r && g.n < 8; dx++) {
                int x = s_walk.tx + dx, z = s_walk.tz + dz;
                if ((abs(dx) > abs(dz) ? abs(dx) : abs(dz)) != r || !grid_in(x, z)) {
                    continue; /* only the ring at distance r */
                }
                if (s_flood[node_of(x, z)] == NAV_NONE16 || (use_dyn && s_dyn_flag[node_of(x, z)])) {
                    continue;
                }
                g.x[g.n] = x;
                g.z[g.n] = z;
                g.n++;
            }
        }
        if (g.n > 0) {
            found = nav_search(sx, sz, &g, use_dyn);
        }
    }
    return found;
}

/* Plans from (sx,sz) to the walk's target. Keeps the failure counters. */
static int walk_plan(int sx, int sz, int use_dyn) {
    NavGoals g;
    int found = -1;

    if (!grid_setup()) {
        return 0;
    }
    if (!s_walk.adjacent) {
        g.n = 1;
        g.x[0] = s_walk.tx;
        g.z[0] = s_walk.tz;
        found = nav_search(sx, sz, &g, use_dyn);
    } else {
        for (int stage = 0; stage <= 2 && found < 0; stage++) {
            build_adjacent_goals(s_walk.tx, s_walk.tz, stage, use_dyn, &g);
            if (g.n > 0) {
                found = nav_search(sx, sz, &g, use_dyn);
            }
        }
    }
    s_walk.near = 0;
    if (found < 0) {
        found = plan_nearest(sx, sz, use_dyn);
        s_walk.near = found >= 0;
    }
    if (found < 0 || !store_path(found)) {
        return 0;
    }
    s_walk.idx = 0;
    s_walk.best_d = 1e9f;
    s_walk.progress_ticks = g_pca.ticks;
    walk_press_setup();
    return 1;
}

/* Final point of waypoint i: the unit centre, offset on the last unit when
 * pressing. */
static void walk_point(int i, float* x, float* z) {
    *x = unit_centre(s_walk.px[i]);
    *z = unit_centre(s_walk.pz[i]);
    if (s_walk.press && i == s_walk.len - 1 && !s_walk.partial) {
        *x += s_walk.pox;
        *z += s_walk.poz;
    }
}

/* An empty path that still has to press (already next to the target or on
 * the door unit) becomes a one-unit path to the player's own unit. */
static void walk_press_own_unit(const PCAFrame* f) {
    if (s_walk.len == 0 && s_walk.press) {
        s_walk.px[0] = (s16)f->ux;
        s_walk.pz[0] = (s16)f->uz;
        s_walk.len = 1;
        s_walk.idx = 0;
        s_walk.best_d = 1e9f;
        s_walk.progress_ticks = f->ticks;
    }
}

static void walk_fail(const char* reason) {
    pca_log("NAV failed: %s", reason);
    s_walk.active = 0;
    s_turn.active = 0;
    s_want.active = 0;
    stick_apply(&g_pca);
    pc_access_cue(PC_ACCESS_CUE_FAIL, 0.0f);
    pca_say(reason, PCA_F_INTERRUPT);
}

static void walk_arrive(const PCAFrame* f) {
    s_walk.active = 0;
    pca_log("NAV reached %d,%d%s", s_walk.gx, s_walk.gz, s_walk.step ? " (step)" : "");
    if (s_walk.step) {
        s_step.stuck_said = 0;
        return;
    }
    if (s_walk.near && !s_walk.near_retried && abs(s_walk.tx - f->ux) <= 3 && abs(s_walk.tz - f->uz) <= 3) {
        /* stopped short because the goal looked unreachable from afar (an
         * unspawned building blocks its whole footprint): things near the
         * player have spawned by now, so plan once more from here */
        int ok;

        s_walk.near_retried = 1;
        edge_invalidate();
        ok = walk_plan(f->ux, f->uz, 0);
        if (ok && !s_walk.near && s_walk.len > 0) {
            pca_log("NAV re-planned on arrival: %d,%d len=%d", s_walk.gx, s_walk.gz, s_walk.len);
            s_walk.active = 1;
            return;
        }
        if (!ok) {
            s_walk.near = 1; /* no path from here either: arrive near, as before */
        }
    }
    if (s_walk.face) {
        turn_start(f, s_walk.face_yaw, TURN_ARRIVE);
        return;
    }
    if (s_walk.adjacent || s_walk.near) {
        turn_start(f, yaw_to_point(f, unit_centre(s_walk.tx), unit_centre(s_walk.tz)), TURN_ARRIVE);
        return;
    }
    if (s_walk.press && s_walk.press_dir >= 0 && s_walk.press_dir <= 3) {
        turn_start(f, (s16)(s_walk.press_dir * 0x4000), TURN_ARRIVE);
        return;
    }
    {
        int sx;
        int sz;

        /* a plain walk stops facing the way it went, often a little off the
         * axis, and the shovel then digs a diagonal unit (it picks the
         * neighbour whose centre is nearest in angle, seen from where the
         * player stands, mPlib_Check_scoop_after): turn to face the centre of
         * the straight neighbour nearest the facing, so Space digs the unit
         * straight ahead */
        if (pca_mech_scoop_unit(&sx, &sz) && sx != f->ux && sz != f->uz) {
            int d = (int)((((u16)f->yaw + 0x2000) & 0xFFFF) >> 14); /* 0 = south, as PCA_DIR_* */

            pca_log("NAV squaring up for the shovel (target %d,%d)", sx, sz);
            turn_start(f, yaw_to_point(f, unit_centre(f->ux + s_dx4[d]), unit_centre(f->uz + s_dz4[d])),
                       TURN_ARRIVE);
            return;
        }
    }
    announce_arrival();
}

static void walk_advance(int idx) {
    s_walk.idx = idx;
    s_walk.best_d = 1e9f;
    s_walk.progress_ticks = g_pca.ticks;
    if (++s_walk.adv_since_fail >= 4) {
        s_walk.fails = 0;
    }
}

/* Feedback for a step that cannot be taken. Returns 1 when a held push may
 * lean into the blocker: indoors (chairs, beds), or outdoors into a building
 * (door recesses need A against the wall, shops are entered by walking in);
 * never into trees, rocks or cliffs, where the player would slide around. */
static int step_blocked(int dir, int nx, int nz, int edge) {
    char desc[128];
    const char* name;
    float pan = dir == PCA_DIR_E ? 0.6f : dir == PCA_DIR_W ? -0.6f : 0.0f;
    int cat, walkable, push;

    if (edge) {
        pc_access_cue(PC_ACCESS_CUE_EDGE, pan);
        pca_say("Edge of map", PCA_F_INTERRUPT | PCA_F_USER);
        pca_log("STEP %s: edge of map", s_dir_names[dir & 3]);
        return 0;
    }
    desc[0] = '\0';
    cat = pca_world_describe_unit(nx, nz, desc, sizeof(desc));
    walkable = pca_world_unit_walkable(nx, nz);
    push = g_pca.indoors || (!walkable && (cat == PCA_CAT_BUILDING || cat == PCA_CAT_DOOR || cat == PCA_CAT_POI ||
                                           (cat == PCA_CAT_NONE && desc[0])));
    if (desc[0] && (!walkable || cat == PCA_CAT_VILLAGER || cat == PCA_CAT_SPECIAL_NPC)) {
        name = desc;
    } else if (walkable) {
        name = "Ledge"; /* the unit is fine, the edge between is not (cliff, bank, rail) */
    } else {
        pca_world_terrain_name(nx, nz, desc, sizeof(desc));
        name = desc[0] ? desc : "Blocked";
    }
    pc_access_cue(PC_ACCESS_CUE_WALL, pan);
    pca_say(name, PCA_F_INTERRUPT | PCA_F_USER);
    pca_log("STEP %s blocked at %d,%d: %s%s", s_dir_names[dir & 3], nx, nz, name, push ? " (push ok)" : "");
    return push;
}

/* Feedback for a step that stalled although the edge was open: a villager or
 * something else the world model does not know about. */
static void step_stalled(const PCAFrame* f, int dir, int nx, int nz) {
    char who[96];
    char buf[128];
    float pan = dir == PCA_DIR_E ? 0.6f : dir == PCA_DIR_W ? -0.6f : 0.0f;

    if (npc_on_unit(f, nx, nz, 0, who, sizeof(who))) {
        snprintf(buf, sizeof(buf), "%s in the way", who);
    } else {
        snprintf(buf, sizeof(buf), "Blocked");
    }
    pc_access_cue(PC_ACCESS_CUE_WALL, pan);
    pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
    pca_log("STEP %s stalled at %d,%d: %s", s_dir_names[dir & 3], nx, nz, buf);
}

/* No progress: skip a reached waypoint, or block the unit ahead and re-plan. */
static void walk_stuck(const PCAFrame* f) {
    int i = s_walk.idx;
    int on_target = f->ux == s_walk.px[i] && f->uz == s_walk.pz[i];
    int last = i >= s_walk.len - 1;

    if (on_target && last && !s_walk.partial) {
        walk_arrive(f);
        return;
    }
    if (on_target && !last) {
        walk_advance(i + 1);
        return;
    }
    if (s_walk.step) {
        int dir = s_walk.step_dir;
        s_walk.active = 0;
        if (!s_step.stuck_said) {
            step_stalled(f, dir, s_walk.px[0], s_walk.pz[0]);
            s_step.stuck_said = 1;
        }
        s_step.wait_until = f->ticks + STUCK_MS; /* do not hammer a villager standing there */
        return;
    }
    s_walk.fails++;
    s_walk.adv_since_fail = 0;
    pca_log("NAV stuck at %d,%d toward %d,%d (failure %d)", f->ux, f->uz, s_walk.px[i], s_walk.pz[i], s_walk.fails);
    if (s_walk.fails >= MAX_FAILS) {
        char who[96];
        char buf[160];

        if (npc_on_unit(f, s_walk.px[i], s_walk.pz[i], 0, who, sizeof(who))) {
            snprintf(buf, sizeof(buf), "Path blocked, %s in the way", who);
            walk_fail(buf);
        } else {
            walk_fail("Path blocked");
        }
        return;
    }
    /* route around the unit that stopped us (keep the only goal of a plain walk) */
    if (!last || s_walk.adjacent) {
        dyn_add(s_walk.px[i], s_walk.pz[i]);
    }
    edge_invalidate();
    if (!walk_plan(f->ux, f->uz, 1) && !walk_plan(f->ux, f->uz, 0)) {
        walk_fail("Path blocked");
        return;
    }
    if (s_walk.len == 0) {
        walk_arrive(f);
        return;
    }
    if (s_walk.fails == 1 && pca_verbosity() >= 2) {
        pca_say("Rerouting", PCA_F_INTERRUPT);
    }
}

/* Unit a step in `dir` from (ux, uz) goes to. A step toward the half-water
 * corner of a diagonal wooden bridge or pier follows the deck to the unit
 * diagonally past it, so step mode crosses those bridges with one key.
 * 0 when blocked. */
static int step_target(int ux, int uz, int dir, int* nx, int* nz) {
    int fx = ux + s_dx4[dir & 3], fz = uz + s_dz4[dir & 3];

    if (!grid_in(fx, fz)) {
        return 0;
    }
    if (pca_world_can_step(ux, uz, dir & 3)) {
        *nx = fx;
        *nz = fz;
        return 1;
    }
    for (int side = -1; side <= 1; side += 2) {
        int sx = s_dx4[dir & 3] != 0 ? s_dx4[dir & 3] : side;
        int sz = s_dz4[dir & 3] != 0 ? s_dz4[dir & 3] : side;

        if (!grid_in(ux + sx, uz + sz) || ((ux >> 4) != ((ux + sx) >> 4) || (uz >> 4) != ((uz + sz) >> 4))) {
            continue; /* acre borders are crossed straight (as in the search) */
        }
        if (pca_world_bridge_diag(ux, uz, sx, sz)) {
            *nx = ux + sx;
            *nz = uz + sz;
            return 1;
        }
    }
    return 0;
}

/* Held step: keep walking into the next unit instead of stopping. */
static int step_extend(const PCAFrame* f) {
    int dir = s_walk.step_dir;
    int gx = s_walk.px[0], gz = s_walk.pz[0];
    int nx, nz;

    if (s_walk.len != 1 || s_step.dir != dir || s_step.latched == dir || !step_controllable(f)) {
        return 0;
    }
    if (!step_target(gx, gz, dir, &nx, &nz)) {
        return 0;
    }
    s_walk.px[0] = (s16)nx;
    s_walk.pz[0] = (s16)nz;
    s_walk.gx = s_walk.tx = nx;
    s_walk.gz = s_walk.tz = nz;
    s_walk.best_d = 1e9f;
    s_walk.progress_ticks = f->ticks;
    return 1;
}

/* Steers toward the current waypoint; advances, arrives, detects stalls. */
static void walk_update(const PCAFrame* f) {
    float dx, dz, d, wx, wz;
    int last, mag, on_goal;
    Uint32 limit;

    if (f->main_index == mPlayer_INDEX_WADE) {
        /* acre scroll: the game walks the player into the next acre */
        s_walk.best_d = 1e9f;
        s_walk.progress_ticks = f->ticks;
        return;
    }
    /* standing on a later path unit already (after a wade or a cut corner) */
    for (int k = s_walk.idx + 1; k < s_walk.len && k <= s_walk.idx + 8; k++) {
        if (s_walk.px[k] == f->ux && s_walk.pz[k] == f->uz) {
            walk_advance(k + 1 < s_walk.len ? k + 1 : k);
            break;
        }
    }
    for (;;) {
        last = s_walk.idx >= s_walk.len - 1;
        walk_point(s_walk.idx, &wx, &wz);
        dx = wx - f->px;
        dz = wz - f->pz;
        d = sqrtf(dx * dx + dz * dz);
        if (!last && d < WAYPOINT_RADIUS) {
            walk_advance(s_walk.idx + 1);
            continue;
        }
        break;
    }
    if (last && s_walk.step && d < STEP_EXTEND_D && step_extend(f)) {
        walk_point(0, &wx, &wz);
        dx = wx - f->px;
        dz = wz - f->pz;
        d = sqrtf(dx * dx + dz * dz);
    }
    if (last && d <= ARRIVE_RADIUS) {
        if (!s_walk.partial) {
            walk_arrive(f);
            return;
        }
        if (!walk_plan(f->ux, f->uz, 0)) {
            walk_fail("Path blocked");
            return;
        }
        walk_press_own_unit(f);
        if (s_walk.len == 0) {
            walk_arrive(f);
        }
        return;
    }

    /* full tilt, slowing on the last unit so the brake ends on the centre */
    on_goal = f->ux == s_walk.px[s_walk.idx] && f->uz == s_walk.pz[s_walk.idx];
    mag = STICK_FULL;
    if (last) {
        float s = 0.85f * sqrtf(d / BRAKE_K);
        if (s < WALK_SPEED) {
            mag = (int)(s / WALK_SPEED * 61.0f);
        }
        if (s_walk.press && on_goal && mag > PRESS_MAG) {
            mag = PRESS_MAG; /* gentle lean: no sitting, no bed, no slide around a tree */
        }
        if (mag < STICK_SLOW) {
            mag = STICK_SLOW;
        }
    }
    want_stick(f, yaw_to_point(f, wx, wz), mag);

    if (d < s_walk.best_d - 1.0f) {
        s_walk.best_d = d;
        s_walk.progress_ticks = f->ticks;
        return;
    }
    /* on the last unit a stall means "arrived" (a press stops at the wall) */
    limit = (last && on_goal && (d <= 10.0f || s_walk.press)) ? STUCK_GOAL_MS : STUCK_MS;
    if ((Uint32)(f->ticks - s_walk.progress_ticks) > limit) {
        s_want.active = 0;
        walk_stuck(f);
    }
}

/* ------------------------------------------------------------------------- */
/* Public walk entry                                                         */
/* ------------------------------------------------------------------------- */

/* Side of an adjacent target to stop on (PCA_DIR_* of the neighbour), -1 any.
 * Furniture: its front (FTR_GET_ROTATION, mRmTp_DIRECT_* = S,E,N,W like
 * PCA_DIR_*). Boards and signs only work from the south facing north
 * (m_submenu.c:296-300, ac_sign.c:321-325), buildings have their doors there,
 * so those (and landmarks, structure footprints) prefer the south side. Dig
 * spots prefer the north side. */
static int target_prefer(const PCAFrame* f, int tx, int tz) {
    char desc[128];
    mActor_name_t it;
    int cat;

    if (f->indoors) {
        it = fg_item(tx, tz);
        if (ITEM_IS_FTR(it)) {
            return FTR_GET_ROTATION(it);
        }
    }
    desc[0] = '\0';
    cat = pca_world_describe_unit(tx, tz, desc, sizeof(desc));
    switch (cat) {
        case PCA_CAT_SIGN:
        case PCA_CAT_BUILDING:
        case PCA_CAT_DOOR:
        case PCA_CAT_POI:
            return PCA_DIR_S;
        case PCA_CAT_BURIED:
            /* digging something up turns you to face south
             * (m_player_main_get_scoop.c_inc:81-85): from the north the hole
             * is still in front of you afterwards, ready to fill */
            return PCA_DIR_N;
        case PCA_CAT_NONE:
            return (desc[0] && !pca_world_unit_walkable(tx, tz)) ? PCA_DIR_S : -1;
        default:
            return -1;
    }
}

/* A plain walk to an outdoor door unit (a villager house's door recess, where
 * A only works pressed against the wall, gaps G10) ends leaning into the
 * building: the blocked side, north first. -1 when not a door. */
static int door_press_dir(const PCAFrame* f, int tx, int tz) {
    static const int order[4] = { PCA_DIR_N, PCA_DIR_W, PCA_DIR_E, PCA_DIR_S };
    char desc[128];

    if (f->indoors || !pca_world_unit_walkable(tx, tz) ||
        pca_world_describe_unit(tx, tz, desc, sizeof(desc)) != PCA_CAT_DOOR) {
        return -1;
    }
    for (int i = 0; i < 4; i++) {
        int d = order[i];
        if (grid_in(tx + s_dx4[d], tz + s_dz4[d]) && !pca_world_unit_walkable(tx + s_dx4[d], tz + s_dz4[d])) {
            return d;
        }
    }
    return -1;
}

static int walk_start(int ux, int uz, int adjacent, const char* label, int face, s16 face_yaw, int quiet_len);

int pca_nav_walk_to(int ux, int uz, int adjacent, const char* label) {
    return walk_start(ux, uz, adjacent, label, 0, 0, -1);
}

int pca_nav_walk_to_facing(int ux, int uz, s16 yaw, const char* label) {
    return walk_start(ux, uz, 0, label, 1, yaw, -1);
}

int pca_nav_walk_to_quiet(int ux, int uz, int adjacent, const char* label, int quiet_len) {
    return walk_start(ux, uz, adjacent, label, 0, 0, quiet_len);
}

void pca_nav_avoid_next(float x, float z, float r) {
    s_avoid_next.active = r > 0.0f;
    s_avoid_next.x = x;
    s_avoid_next.z = z;
    s_avoid_next.r = r;
}

/* quiet_len >= 0: a route that short starts without "Walking to X" (a
 * re-plan after the target moved a step: only the arrival is news). */
static int walk_start(int ux, int uz, int adjacent, const char* label, int face, s16 face_yaw, int quiet_len) {
    const PCAFrame* f = &g_pca;
    char buf[192];
    int empty;

    /* the avoid zone armed for this walk (if any); any other walk has none */
    s_avoid = s_avoid_next;
    s_avoid_next.active = 0;
    if (f->game_class != PCA_GAME_PLAY || !f->play || !f->player || !grid_setup()) {
        pca_say("Can't walk here", PCA_F_INTERRUPT | PCA_F_USER);
        return 0;
    }
    if (!f->player_free) {
        pca_say("Can't walk now", PCA_F_INTERRUPT | PCA_F_USER);
        return 0;
    }
    nav_stop(NULL);
    s_arrived_name[0] = '\0';
    if (!grid_in(ux, uz)) {
        pc_access_cue(PC_ACCESS_CUE_FAIL, 0.0f);
        pca_say("No path", PCA_F_INTERRUPT | PCA_F_USER);
        return 0;
    }
    memset(s_walk.label, 0, sizeof(s_walk.label));
    if (label && *label) {
        snprintf(s_walk.label, sizeof(s_walk.label), "%s", label);
    }
    s_walk.step = 0;
    s_walk.step_dir = -1;
    s_walk.adjacent = adjacent ? 1 : 0;
    s_walk.tx = ux;
    s_walk.tz = uz;
    s_walk.fails = 0;
    s_walk.adv_since_fail = 0;
    s_walk.near_retried = 0;
    s_walk.face = face;
    s_walk.face_yaw = face_yaw;
    s_walk.prefer = s_walk.adjacent ? target_prefer(f, ux, uz) : -1;
    s_walk.press_dir = (s_walk.adjacent || face) ? -1 : door_press_dir(f, ux, uz);
    s_nav_scene = f->scene;
    dyn_clear();
    edge_invalidate();

    if (!walk_plan(f->ux, f->uz, 0)) {
        pca_log("NAV no path %d,%d -> %d,%d adj=%d", f->ux, f->uz, ux, uz, adjacent);
        pc_access_cue(PC_ACCESS_CUE_FAIL, 0.0f);
        if (s_walk.label[0]) {
            pca_sayf(PCA_F_INTERRUPT | PCA_F_USER, "No path to %s", s_walk.label);
        } else {
            pca_say("No path", PCA_F_INTERRUPT | PCA_F_USER);
        }
        return 0;
    }
    pca_log("NAV start %d,%d -> %d,%d adj=%d stop %d,%d len=%d%s%s%s", f->ux, f->uz, ux, uz, adjacent, s_walk.gx,
            s_walk.gz, s_walk.len, s_walk.partial ? " (partial)" : "", s_walk.press ? " (press)" : "",
            s_walk.near ? " (near: target unreachable)" : "");
    /* the latest movement is an auto-walk now: F1 no longer explains stepping
     * or the look cursor (the tracker's lining-up help or the general help
     * follows the walk, even when the player only leans or turns in place) */
    s_step.used_ticks = 0;
    s_cur.help = 0;
    empty = s_walk.len == 0;
    walk_press_own_unit(f); /* already there: still lean toward the target */
    if (s_walk.len == 0) {
        if (s_walk.face) {
            turn_start(f, s_walk.face_yaw, TURN_ARRIVE);
        } else if (s_walk.adjacent || s_walk.near) {
            turn_start(f, yaw_to_point(f, unit_centre(ux), unit_centre(uz)), TURN_ARRIVE);
        } else {
            pca_say("Already here", PCA_F_INTERRUPT | PCA_F_USER);
        }
        return 1;
    }
    s_walk.active = 1;
    pca_ambient_pause_ms(AMBIENT_PAUSE);
    if (empty) {
        return 1; /* a short lean; the arrival line follows at once */
    }
    if (s_walk.len <= quiet_len) {
        pca_log("NAV quiet start (%d steps)", s_walk.len);
        return 1;
    }
    if (pca_verbosity() == 0) {
        snprintf(buf, sizeof(buf), "Walking");
    } else if (s_walk.label[0]) {
        snprintf(buf, sizeof(buf), "Walking to %s, %d step%s", s_walk.label, s_walk.len, s_walk.len == 1 ? "" : "s");
    } else {
        snprintf(buf, sizeof(buf), "Walking, %d step%s", s_walk.len, s_walk.len == 1 ? "" : "s");
    }
    pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Step mode                                                                 */
/* ------------------------------------------------------------------------- */

/* Compass direction of the raw stick (up = north), with hysteresis. */
static int stick_dir(int x, int y, int prev) {
    int ax = abs(x), ay = abs(y);
    int m = ax > ay ? ax : ay;

    if (m < (prev >= 0 ? 25 : 45)) {
        return -1;
    }
    if (prev >= 0) {
        /* keep the held direction near a diagonal (analog sticks, W+D) */
        int along = prev == PCA_DIR_N ? y : prev == PCA_DIR_S ? -y : prev == PCA_DIR_E ? x : -x;
        int across = (prev == PCA_DIR_N || prev == PCA_DIR_S) ? ax : ay;
        if (along > 0 && along * 5 >= across * 4) {
            return prev;
        }
    }
    if (ay >= ax) {
        return y > 0 ? PCA_DIR_N : PCA_DIR_S;
    }
    return x > 0 ? PCA_DIR_E : PCA_DIR_W;
}

static int raw_stick_dir(void) {
    int x, y;
    pca_pad_user_stick_xy(&x, &y);
    return stick_dir(x, y, -1);
}

static void step_turn(const PCAFrame* f, int dir) {
    turn_start(f, (s16)(dir * 0x4000), TURN_STEP);
    pc_access_cue(PC_ACCESS_CUE_STEP, dir == PCA_DIR_E ? 0.5f : dir == PCA_DIR_W ? -0.5f : 0.0f);
    s_step.wait_until = f->ticks + STEP_REPEAT_MS;
    s_step.used_ticks = f->ticks;
    pca_log("STEP turn %s", s_dir_names[dir & 3]);
}

/* Blocked feedback once per hold; remembers where a held push started. */
static void step_mark_blocked(const PCAFrame* f, int dir, int nx, int nz, int edge) {
    if (!s_step.blocked_said) {
        s_step.push_ok = step_blocked(dir, nx, nz, edge);
        s_step.blocked_ticks = f->ticks;
        s_step.push_ux = f->ux;
        s_step.push_uz = f->uz;
    }
    s_step.blocked_said = 1;
    s_step.used_ticks = f->ticks;
}

/* Walks one unit in `dir` (diagonally along a diagonal bridge); returns 0
 * when blocked. */
static int step_try(const PCAFrame* f, int dir) {
    int nx = f->ux + s_dx4[dir], nz = f->uz + s_dz4[dir];
    int tx, tz;

    if (!grid_setup() || !grid_in(nx, nz)) {
        step_mark_blocked(f, dir, nx, nz, 1);
        return 0;
    }
    if (!step_target(f->ux, f->uz, dir, &tx, &tz)) {
        step_mark_blocked(f, dir, nx, nz, 0);
        return 0;
    }
    step_begin(f, dir, tx, tz);
    return 1;
}

/* Starts a single-unit walk (step mode) to the centre of (nx, nz). */
static void step_begin(const PCAFrame* f, int dir, int nx, int nz) {
    s_step.blocked_said = 0;
    s_walk.active = 1;
    s_walk.step = 1;
    s_walk.step_dir = dir;
    s_walk.adjacent = 0;
    s_walk.label[0] = '\0';
    s_walk.tx = s_walk.gx = nx;
    s_walk.tz = s_walk.gz = nz;
    s_walk.prefer = -1;
    s_walk.press_dir = -1;
    s_walk.press = 0;
    s_walk.face = 0;
    s_walk.near = 0;
    s_walk.px[0] = (s16)nx;
    s_walk.pz[0] = (s16)nz;
    s_walk.len = 1;
    s_walk.idx = 0;
    s_walk.partial = 0;
    s_walk.best_d = 1e9f;
    s_walk.progress_ticks = f->ticks;
    s_walk.fails = 0;
    s_nav_scene = f->scene;
    s_step.used_ticks = f->ticks;
    pca_log("STEP %s to %d,%d", s_dir_names[dir & 3], nx, nz);
}

/* Holding a blocked direction keeps pushing into it (sit on a chair, lie in a
 * bed, lean on furniture, press against a house door, walk into a shop) but
 * never lets the player wander out of the unit. */
static void step_push(const PCAFrame* f, int dir) {
    /* not into trees, rocks or cliffs: a held push slides the player around
     * them into a neighbouring column (see step_blocked) */
    if (!s_step.push_ok || !s_step.blocked_said || (Uint32)(f->ticks - s_step.blocked_ticks) < STEP_PUSH_MS) {
        return;
    }
    if (f->ux != s_step.push_ux || f->uz != s_step.push_uz) {
        s_step.blocked_said = 0; /* it moved after all: back to unit steps */
        return;
    }
    want_stick(f, (s16)(dir * 0x4000), STICK_FULL);
}

static void step_update(const PCAFrame* f) {
    int x, y, dir;

    if (!g_pc_settings.access_step_mode) {
        s_step.dir = -1;
        s_step.latched = -1;
        s_step.fresh = 0;
        return;
    }
    pca_pad_user_stick_xy(&x, &y);
    dir = stick_dir(x, y, s_step.dir);
    if (dir != s_step.dir) {
        s_step.dir = dir;
        s_step.fresh = dir >= 0;
        s_step.blocked_said = 0;
        s_step.stuck_said = 0;
        s_step.wait_until = f->ticks;
    }
    if (dir < 0) {
        s_step.latched = -1;
        return;
    }
    if (!step_controllable(f)) {
        if (f->main_index == mPlayer_INDEX_WADE) {
            return; /* acre scroll mid-step: a held direction keeps walking afterwards */
        }
        /* a key held in a menu or conversation must be released first */
        s_step.latched = dir;
        s_step.fresh = 0;
        return;
    }
    if (s_step.latched == dir || s_walk.active || s_turn.active) {
        return;
    }
    if (s_step.fresh) {
        s_step.fresh = 0;
        if (f->dir4 != dir) {
            step_turn(f, dir);
        } else {
            step_try(f, dir);
        }
        return;
    }
    if ((Sint32)(f->ticks - s_step.wait_until) < 0) {
        return;
    }
    if (f->dir4 != dir) {
        step_turn(f, dir);
        return;
    }
    if (!step_try(f, dir)) {
        step_push(f, dir);
    }
}

static void step_toggle(void) {
    int on = !g_pc_settings.access_step_mode;

    g_pc_settings.access_step_mode = on;
    pc_settings_save();
    if (!on && ((s_walk.active && s_walk.step) || (s_turn.active && s_turn.kind == TURN_STEP))) {
        nav_stop(NULL);
    }
    s_step.dir = raw_stick_dir();
    s_step.latched = s_step.dir; /* a key held while toggling does not step */
    s_step.fresh = 0;
    s_step.blocked_said = 0;
    s_step.stuck_said = 0;
    s_step.used_ticks = on ? g_pca.ticks : 0;
    stick_apply(&g_pca);
    pc_access_cue(on ? PC_ACCESS_CUE_TOGGLE_ON : PC_ACCESS_CUE_TOGGLE_OFF, 0.0f);
    pca_say(on ? (pca_verbosity() > 0 ? "Step movement on. F1 explains it" : "Step movement on") : "Step movement off",
            PCA_F_INTERRUPT | PCA_F_USER);
    pca_log("STEP mode %s", on ? "on" : "off");
}

/* ------------------------------------------------------------------------- */
/* Look cursor                                                               */
/* ------------------------------------------------------------------------- */

static int cursor_ready(const PCAFrame* f) {
    return f->game_class == PCA_GAME_PLAY && f->play && f->player && grid_setup();
}

static void cursor_to_facing(const PCAFrame* f) {
    s_cur.x = f->ux + s_dx4[f->dir4 & 3];
    s_cur.z = f->uz + s_dz4[f->dir4 & 3];
    if (!grid_in(s_cur.x, s_cur.z)) {
        s_cur.x = f->ux;
        s_cur.z = f->uz;
    }
    s_cur.valid = 1;
    s_cur.scene = f->scene;
    s_cur.bx = s_cur.x >> 4;
    s_cur.bz = s_cur.z >> 4;
}

/* Remembers where the player stood when the cursor was last used. */
static void cursor_mark_player(const PCAFrame* f) {
    s_cur.pux = f->ux;
    s_cur.puz = f->uz;
    s_cur.pdir = f->dir4;
    s_cur.ticks = f->ticks;
    s_cur.help = 1;
}

/* What the look cursor's unit holds, classified like the facing reader: a
 * character standing there first, then the world's description (counters
 * and walls indoors included), then walkability and the ground. */
typedef struct {
    char name[128];   /* description, character name, or "" */
    char terr[64];    /* ground word ("grass", "floor") */
    int cat;          /* PCA_CAT_* of the description */
    int actor;        /* name is a character standing there */
    int walkable;
} CurInfo;

static void cursor_info(const PCAFrame* f, CurInfo* ci) {
    memset(ci, 0, sizeof(*ci));
    ci->walkable = pca_world_unit_walkable(s_cur.x, s_cur.z);
    pca_world_terrain_name(s_cur.x, s_cur.z, ci->terr, sizeof(ci->terr));
    if (npc_on_unit(f, s_cur.x, s_cur.z, 1, ci->name, sizeof(ci->name))) {
        ci->actor = 1;
        ci->cat = PCA_CAT_SPECIAL_NPC;
        return;
    }
    ci->cat = pca_world_describe_unit(s_cur.x, s_cur.z, ci->name, sizeof(ci->name));
}

/* A name that already says why nobody stands there (water, a wall or
 * counter indoors, a character): no ", blocked" after it. */
static int cursor_name_blocks(const CurInfo* ci) {
    return ci->actor || ci->cat == PCA_CAT_WATER ||
           (ci->cat == PCA_CAT_TERRAIN && (strcmp(ci->name, "Wall") == 0 || strcmp(ci->name, "Counter") == 0));
}

static void cap_first(char* s) {
    if (s[0] >= 'a' && s[0] <= 'z') {
        s[0] = (char)(s[0] - 'a' + 'A');
    }
}

/* Short cursor line "<Name or Empty>[, blocked], <offset>". Returns the
 * snprintf length. */
static int cursor_line(const PCAFrame* f, const CurInfo* ci, char* text, int size) {
    char off[64];
    char name[128];

    pca_describe_offset(s_cur.x - f->ux, s_cur.z - f->uz, off, sizeof(off));
    if (ci->name[0]) {
        snprintf(name, sizeof(name), "%s", ci->name);
        cap_first(name);
        return snprintf(text, size, "%s%s, %s", name, (ci->walkable || cursor_name_blocks(ci)) ? "" : ", blocked",
                        off);
    }
    if (ci->walkable) {
        /* plain grass and any floor are "Empty"; other ground outdoors says
         * what it is (stone pavement can't be dug, sand, dirt) */
        if (!f->indoors && ci->terr[0] && strcmp(ci->terr, "grass") != 0) {
            snprintf(name, sizeof(name), "%s", ci->terr);
            cap_first(name);
            return snprintf(text, size, "%s, %s", name, off);
        }
        return snprintf(text, size, "Empty, %s", off);
    }
    if (ci->terr[0]) {
        snprintf(name, sizeof(name), "%s", ci->terr);
        cap_first(name);
        return snprintf(text, size, "%s, blocked, %s", name, off);
    }
    return snprintf(text, size, "Blocked, %s", off);
}

/* "<Name or Empty>[, blocked], <offset>" plus a detailed C re-read. */
static void cursor_speak(const PCAFrame* f) {
    CurInfo ci;
    char off[64], acre[32], text[384], ctx[640];
    int dist, n;
    int bx = s_cur.x >> 4, bz = s_cur.z >> 4;

    acre[0] = '\0';
    cursor_info(f, &ci);
    pca_describe_offset(s_cur.x - f->ux, s_cur.z - f->uz, off, sizeof(off));
    n = cursor_line(f, &ci, text, sizeof(text));
    if (!f->indoors && (bx != s_cur.bx || bz != s_cur.bz)) {
        pca_world_acre_label(bx, bz, acre, sizeof(acre));
        if (acre[0] && pca_verbosity() > 0 && n > 0 && n < (int)sizeof(text)) {
            snprintf(text + n, sizeof(text) - n, ", acre %s", acre);
        }
    }
    s_cur.bx = bx;
    s_cur.bz = bz;
    pca_say(text, PCA_F_INTERRUPT | PCA_F_USER);

    /* C: "<Name or Nothing>, on <ground>, walkable|blocked, <offset>,
     * <N steps away|unreachable>, [acre B-3,] column C, row R" (the same
     * column and row words as Alt+G) */
    dist = pca_nav_path_distance(s_cur.x, s_cur.z);
    n = snprintf(ctx, sizeof(ctx), "%s", ci.name[0] ? ci.name : "Nothing");
    cap_first(ctx);
    /* no ground word after a name that is the ground itself ("Counter, on
     * floor", "River, on river") */
    if (ci.terr[0] && (ci.actor || (ci.cat != PCA_CAT_TERRAIN && ci.cat != PCA_CAT_WATER)) && n > 0 &&
        n < (int)sizeof(ctx)) {
        n += snprintf(ctx + n, sizeof(ctx) - n, ", on %s", ci.terr);
    }
    if (!ci.actor && n > 0 && n < (int)sizeof(ctx)) {
        n += snprintf(ctx + n, sizeof(ctx) - n, ", %s", ci.walkable ? "walkable" : "blocked");
    }
    if (n > 0 && n < (int)sizeof(ctx)) {
        n += snprintf(ctx + n, sizeof(ctx) - n, ", %s", off);
    }
    if (n > 0 && n < (int)sizeof(ctx)) {
        if (dist >= 0) {
            n += snprintf(ctx + n, sizeof(ctx) - n, ", %d step%s away", dist, dist == 1 ? "" : "s");
        } else {
            n += snprintf(ctx + n, sizeof(ctx) - n, ", unreachable");
        }
    }
    if (n > 0 && n < (int)sizeof(ctx)) {
        if (!f->indoors) {
            pca_world_acre_label(bx, bz, acre, sizeof(acre));
            snprintf(ctx + n, sizeof(ctx) - n, ", acre %s, column %d, row %d", acre[0] ? acre : "?",
                     (s_cur.x & 15) + 1, (s_cur.z & 15) + 1);
        } else {
            char pos[96];

            /* room interior rows and columns, as Alt+G says them */
            if (pca_world_room_pos_text(s_cur.x, s_cur.z, 0, pos, sizeof(pos))) {
                pos[0] = (char)(pos[0] - 'A' + 'a');
                snprintf(ctx + n, sizeof(ctx) - n, ", %s", pos);
            } else {
                snprintf(ctx + n, sizeof(ctx) - n, ", column %d, row %d", (s_cur.x & 15) + 1, (s_cur.z & 15) + 1);
            }
        }
    }
    pca_set_context_text(ctx);
    pca_log("CURSOR %d,%d", s_cur.x, s_cur.z);
}

/* The cursor starts on the faced unit. With snap, it also goes back there
 * once the player has moved or turned since it was last used (Stardew Access
 * TileViewer), except while an auto-walk runs. Walking to the cursor never
 * snaps: it goes where the cursor was left. */
static int cursor_check(const PCAFrame* f, int snap) {
    if (!cursor_ready(f)) {
        pca_say("No map here", PCA_F_INTERRUPT | PCA_F_USER);
        return 0;
    }
    if (!s_cur.valid || s_cur.scene != f->scene || !grid_in(s_cur.x, s_cur.z) ||
        (snap && !pca_nav_active() && (f->ux != s_cur.pux || f->uz != s_cur.puz || f->dir4 != s_cur.pdir))) {
        cursor_to_facing(f);
    }
    cursor_mark_player(f);
    return 1;
}

static int cursor_move(const PCAFrame* f, int dx, int dz) {
    int nx, nz;

    if (!cursor_check(f, 1)) {
        return 1;
    }
    nx = s_cur.x + dx;
    nz = s_cur.z + dz;
    if (!grid_in(nx, nz)) {
        pc_access_cue(PC_ACCESS_CUE_EDGE, (float)dx * 0.6f);
        pca_say("Edge of map", PCA_F_INTERRUPT | PCA_F_USER);
        return 1;
    }
    s_cur.x = nx;
    s_cur.z = nz;
    cursor_speak(f);
    return 1;
}

/* Things the player acts on while facing them: items to pick up, buy or claim
 * (shop goods, Redd's goods, lost and found), flowers, weeds, cracks, signs,
 * exhibits, furniture and characters. They are approached from a neighbour
 * even when their own unit is walkable, so the press toward the target puts
 * the A probe (20 units ahead) and the B pickup probe on them. */
static int cursor_wants_adjacent(int cat, int walkable) {
    switch (cat) {
        case PCA_CAT_ITEM:
        case PCA_CAT_FLOWER:
        case PCA_CAT_WEED:
        case PCA_CAT_BURIED:
        case PCA_CAT_SIGN:
        case PCA_CAT_FURNITURE:
        case PCA_CAT_VILLAGER:
        case PCA_CAT_SPECIAL_NPC:
        case PCA_CAT_DANGER:
            return 1;
        case PCA_CAT_DOOR:
            return 0; /* walk onto it: exits indoors, door recess press outdoors */
        default:
            return !walkable;
    }
}

static int cursor_go(const PCAFrame* f) {
    CurInfo ci;
    int adjacent;

    if (!cursor_check(f, 0)) {
        return 1;
    }
    if (s_cur.x == f->ux && s_cur.z == f->uz) {
        pca_say("Already here", PCA_F_INTERRUPT | PCA_F_USER);
        return 1;
    }
    cursor_info(f, &ci); /* a character on the unit is walked up to, not onto */
    adjacent = cursor_wants_adjacent(ci.cat, ci.walkable);
    if (pca_nav_walk_to(s_cur.x, s_cur.z, adjacent, ci.name[0] ? ci.name : NULL) && pca_nav_active()) {
        /* the player walks off: the next cursor key starts from the faced
         * unit again, even back on this unit (and F1 explains the walk) */
        s_cur.pux = s_cur.puz = -32768;
    }
    return 1;
}

static int cursor_reset(const PCAFrame* f) {
    if (!cursor_ready(f)) {
        pca_say("No map here", PCA_F_INTERRUPT | PCA_F_USER);
        return 1;
    }
    cursor_to_facing(f);
    cursor_mark_player(f);
    cursor_speak(f);
    return 1;
}

/* ------------------------------------------------------------------------- */
/* F1 help                                                                   */
/* ------------------------------------------------------------------------- */

/* The player is free and just standing or walking: not casting, holding a
 * ready net, sitting, in a pitfall or pushing a snowball, where the mech
 * module's help for that activity must answer F1. */
static int help_player_idle(const PCAFrame* f) {
    int idx = f->main_index;

    return f->player_free && (idx == mPlayer_INDEX_WAIT || idx == mPlayer_INDEX_WALK || idx == mPlayer_INDEX_RUN ||
                              idx == mPlayer_INDEX_DASH || idx == mPlayer_INDEX_TURN_DASH);
}

/* The look cursor was used moments ago, no auto-walk started since, and the
 * player has not moved or turned (it would snap back to the faced unit) nor
 * started doing something else. */
static int cursor_help_due(const PCAFrame* f) {
    return s_cur.valid && s_cur.help && s_cur.scene == f->scene &&
           (Uint32)(f->ticks - s_cur.ticks) < CURSOR_HELP_MS && f->ux == s_cur.pux && f->uz == s_cur.puz &&
           f->dir4 == s_cur.pdir && help_player_idle(f) && grid_setup() && grid_in(s_cur.x, s_cur.z);
}

/* Step mode is on and in use: a step, turn, bump or the toggle moments ago
 * (an auto-walk since then clears it), with the player walking or standing
 * (not holding furniture, fishing...). After a few quiet seconds F1 goes back
 * to the help for what the player is doing (tools, furniture, key list). */
static int step_help_due(const PCAFrame* f) {
    return g_pc_settings.access_step_mode && s_step.used_ticks != 0 &&
           (Uint32)(f->ticks - s_step.used_ticks) < STEP_HELP_MS && help_player_idle(f);
}

/* F1 provider (tap 1 only, so F1 twice still reaches core's tracker and
 * toggle keys): auto-walk, then the look cursor, then step mode. */
static int nav_help(const PCAFrame* f, int tap) {
    char buf[512], line[256];

    if (tap != 1 || f->game_class != PCA_GAME_PLAY || f->play == NULL || f->player == NULL || f->paused ||
        f->menu_open || f->msg_open || f->title_demo) {
        return 0;
    }
    if (pca_nav_active()) {
        const char* to = s_walk.label[0] ? s_walk.label : NULL;

        if (s_walk.active) {
            int left = s_walk.len - s_walk.idx;
            if (left < 1) {
                left = 1;
            }
            snprintf(line, sizeof(line), "Walking%s%s, %d step%s left.", to ? " to " : "", to ? to : "", left,
                     left == 1 ? "" : "s");
        } else {
            snprintf(line, sizeof(line), "Arrived%s%s, turning to face it.", to ? " at " : "", to ? to : "");
        }
        snprintf(buf, sizeof(buf), "%s Backspace or a movement key stops. Space or Left Shift also stops, and the "
                 "game gets the press. F1 twice: tracker and toggle keys.", line);
        pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
        pca_log("NAV help: walking");
        return 1;
    }
    if (cursor_help_due(f)) {
        CurInfo ci;

        cursor_info(f, &ci);
        cursor_line(f, &ci, line, sizeof(line));
        snprintf(buf, sizeof(buf), "Look cursor: %s. Ctrl+arrows move it one tile, Ctrl+Enter walks there, "
                 "Ctrl+Backspace puts it back on the tile you face, C reads details. It returns to you when you "
                 "move or turn. F1 twice: tracker and toggle keys.", line);
        pca_say(buf, PCA_F_INTERRUPT | PCA_F_USER);
        pca_log("NAV help: cursor");
        return 1;
    }
    if (step_help_due(f)) {
        pca_say("Step movement. W A S D: a new direction turns you to face it, the direction you face walks one "
                "tile, holding keeps walking tile by tile. A bump and a name mean the way is blocked; keep holding to "
                "sit on a chair, get into bed or push against a door. F7 turns step movement off. Stand still a few "
                "seconds and F1 helps with what you are doing.", PCA_F_INTERRUPT | PCA_F_USER);
        pca_log("NAV help: step mode");
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Module entry points                                                       */
/* ------------------------------------------------------------------------- */

void pca_nav_init(void) {
    memset(&s_walk, 0, sizeof(s_walk));
    memset(&s_turn, 0, sizeof(s_turn));
    memset(&s_cur, 0, sizeof(s_cur));
    memset(&s_fl, 0, sizeof(s_fl));
    memset(&s_want, 0, sizeof(s_want));
    memset(s_dyn_flag, 0, sizeof(s_dyn_flag));
    s_arrived_name[0] = '\0';
    for (int i = 0; i < DYN_SLOTS; i++) {
        s_dyn[i].node = -1;
    }
    s_step.dir = -1;
    s_step.latched = -1;
    s_step.fresh = 0;
    s_step.blocked_said = 0;
    s_step.stuck_said = 0;
    s_step.wait_until = 0;
    s_step.used_ticks = 0;
    s_stick_owned = 0;
    s_nav_scene = -1;
    pca_register_help(nav_help);
}

/* NES emulator (gaps G13): its exit combo is an exact button match, so no
 * override may stay set. Stops any walk or turn and releases the stick; a
 * movement key still held on the way back must be released before it steps. */
static void nav_famicom(void) {
    if (s_walk.active || s_turn.active) {
        s_walk.active = 0;
        s_turn.active = 0;
        pca_log("NAV stop: NES game");
    }
    s_want.active = 0;
    if (s_stick_owned) {
        pca_pad_set_stick(0, 0, 0);
        s_stick_owned = 0;
    }
    s_step.dir = raw_stick_dir();
    s_step.latched = s_step.dir;
    s_step.fresh = 0;
    s_step.blocked_said = 0;
    s_step.used_ticks = 0;
    s_cur.valid = 0;
    s_cur.help = 0;
}

/* Silent stop reasons (menu, message, fade, scene change, A/B press) or
 * "Stopped" for real stick input outside step mode. Returns 1 if stopped. */
static int nav_check_cancel(const PCAFrame* f) {
    int step_kind = (s_walk.active && s_walk.step) || (s_turn.active && s_turn.kind == TURN_STEP);

    if (f->game_class != PCA_GAME_PLAY || !f->play || !f->player || f->game_changed || f->scene != s_nav_scene ||
        f->paused || f->menu_open || f->msg_open || f->fading || f->title_demo) {
        nav_stop(NULL);
        return 1;
    }
    if (pca_pad_user_pressed() & (PAD_BUTTON_A | PAD_BUTTON_B)) {
        nav_stop(NULL); /* the press goes through to the game (talk, pick up) */
        return 1;
    }
    if (!step_kind && pca_pad_user_stick()) {
        if (g_pc_settings.access_step_mode) {
            s_step.latched = raw_stick_dir();
        }
        nav_stop("Stopped");
        return 1;
    }
    if (!f->player_free && f->main_index != mPlayer_INDEX_WADE) {
        nav_stop(NULL);
        return 1;
    }
    return 0;
}

void pca_nav_update(const PCAFrame* f) {
    if (f->game_class == PCA_GAME_FAMICOM || f->nes_active) {
        nav_famicom();
        return;
    }
    s_want.active = 0;
    dyn_expire(f->ticks);
    if (f->game_changed) {
        s_cur.valid = 0;
        s_fl.ok = 0;
        dyn_clear();
    }
    if (s_walk.active || s_turn.active) {
        nav_check_cancel(f);
    }
    step_update(f);
    if (s_turn.active) {
        turn_update(f);
    } else if (s_walk.active) {
        walk_update(f);
    }
    if (pca_nav_active()) {
        pca_ambient_pause_ms(AMBIENT_PAUSE);
    }
    stick_apply(f);
}

int pca_nav_action(int action, const PCAFrame* f) {
    switch (action) {
        case PCA_ACT_NAV_CANCEL:
            if (s_walk.active || s_turn.active) {
                nav_stop("Stopped");
                return 1;
            }
            /* not walking: the tracker may still be lining up after a walk
             * (it stops that, or says "Not walking") */
            return 0;
        case PCA_ACT_CURSOR_UP:
            return cursor_move(f, 0, -1);
        case PCA_ACT_CURSOR_DOWN:
            return cursor_move(f, 0, 1);
        case PCA_ACT_CURSOR_LEFT:
            return cursor_move(f, -1, 0);
        case PCA_ACT_CURSOR_RIGHT:
            return cursor_move(f, 1, 0);
        case PCA_ACT_CURSOR_GO:
            return cursor_go(f);
        case PCA_ACT_CURSOR_RESET:
            return cursor_reset(f);
        case PCA_ACT_STEP_TOGGLE:
            step_toggle();
            return 1;
        default:
            return 0;
    }
}
