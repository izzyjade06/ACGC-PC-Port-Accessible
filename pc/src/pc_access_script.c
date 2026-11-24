/* pc_access_script.c - Scripted input playback for testing the accessibility
 * layer without sight of the screen.
 *
 *   AnimalCrossing.exe --access-script test.txt [--access-mute] [--no-framelimit]
 *
 * One command per line ('#' starts a comment):
 *   wait N                       wait N frames
 *   wait_speech "text" [N]       wait until something spoken contains text
 *                                (case-insensitive), at most N frames (default 1800); a line
 *                                said since the previous command began counts too (the menu
 *                                line a "press DOWN" just caused)
 *   press BUTTON [N]             press A B X Y START Z L R UP DOWN LEFT RIGHT for N frames (default 2)
 *   hold BUTTON N                hold BUTTON for N frames without waiting: the next commands (wait,
 *                                stick, action, wait_speech ...) run while it is held, e.g.
 *                                "hold A 150", "wait 30", "stick 0 80 40" grabs furniture and pushes
 *                                it north. A press or hold given meanwhile starts after it ends
 *   release                      end a hold early (also drops presses still queued)
 *   mash BUTTON INTERVAL "text" [MAX]
 *                                press BUTTON every INTERVAL frames until something spoken
 *                                contains text (at most MAX presses, default 100)
 *   stick X Y N                  hold the main stick at X,Y (-80..80) for N frames
 *   action NAME                  run an accessibility hotkey action (TIME, MONEY, REPEAT, ...)
 *   mash_action NAME "text" [MAX] run the action every 20 frames until something spoken contains
 *                                text (at most MAX times, default 60), e.g. picking a tracker target
 *   log "text"                   write a marker into access_log.txt
 *   walk_to X Z [ADJ] [N]        start an auto-walk to unit X,Z (ADJ=1: stop next to it) and wait
 *                                until it ends (at most N frames, default 3600); logs the result
 *   give ITEM [COUNT]            put item ITEM (hex like 0x2203 or decimal, see m_name_table.h)
 *                                into free pocket slots, COUNT times (test setup only)
 *   bells N                      set the wallet to N Bells (test setup only)
 *   plan_test [N]                plan (and immediately cancel) auto-walks to up to N far units the
 *                                walking-distance flood calls reachable; logs every disagreement
 *   dump_map                     write the current field's walkability, reachability from the
 *                                player, collision attributes and blocked edges to the log
 *   quit                         exit the game
 * Everything spoken and every script step is written to access_log.txt.
 */
#include "pc_access_internal.h"
#include <ctype.h>
#include <dolphin/pad.h>
#include "m_field_info.h"
#include "m_collision_bg.h"
#include "m_common_data.h"
#include "m_private.h"

#define MAX_LINES 1024
#define LINE_LEN 192

static char s_lines[MAX_LINES][LINE_LEN];
static int s_count = 0;
static int s_pc = 0;
static int s_active = 0;
static int s_wait = 0;              /* frames left in a wait/press/stick */
static int s_stick_frames = 0;
static char s_want[LINE_LEN];       /* wait_speech target (lowercase) */
static int s_want_frames = 0;
static int s_heard = 0;
static u16 s_mash_bits = 0;         /* mash: button, interval, presses left */
static int s_mash_interval = 0;
static int s_mash_left = 0;
static int s_mash_timer = 0;
static int s_mash_action = 0;       /* mash_action: action id instead of a button */
static int s_walk_frames = 0;       /* walk_to: frames left while the auto-walk runs */
static int s_walk_x = 0, s_walk_z = 0;
/* The last lines spoken (lowercase), so wait_speech also hears what the
 * previous command already caused: s_batch_seq is s_recent_seq when the
 * commands now running began. */
#define RECENT_MAX 16
static char s_recent[RECENT_MAX][PC_ACCESS_SPEECH_MAX];
static int s_recent_seq = 0;
static int s_batch_seq = 0;

static const struct {
    const char* name;
    int action;
} s_action_names[] = {
    { "REPEAT", PCA_ACT_REPEAT }, { "READ_CONTEXT", PCA_ACT_READ_CONTEXT }, { "HELP", PCA_ACT_HELP },
    { "TIME", PCA_ACT_TIME }, { "MONEY", PCA_ACT_MONEY }, { "LOCATION", PCA_ACT_LOCATION },
    { "COORDS", PCA_ACT_COORDS }, { "HELD", PCA_ACT_HELD }, { "POCKETS", PCA_ACT_POCKETS },
    { "VILLAGERS", PCA_ACT_VILLAGERS }, { "EVENTS", PCA_ACT_EVENTS }, { "MAIL", PCA_ACT_MAIL },
    { "MUSEUM", PCA_ACT_MUSEUM }, { "QUESTS", PCA_ACT_QUESTS }, { "READ_FACING", PCA_ACT_READ_FACING },
    { "READ_STANDING", PCA_ACT_READ_STANDING }, { "SCAN_NEARBY", PCA_ACT_SCAN_NEARBY },
    { "TRACK_CAT_PREV", PCA_ACT_TRACK_CAT_PREV }, { "TRACK_CAT_NEXT", PCA_ACT_TRACK_CAT_NEXT },
    { "TRACK_PREV", PCA_ACT_TRACK_PREV }, { "TRACK_NEXT", PCA_ACT_TRACK_NEXT },
    { "TRACK_READ", PCA_ACT_TRACK_READ }, { "TRACK_GO", PCA_ACT_TRACK_GO }, { "TRACK_SORT", PCA_ACT_TRACK_SORT },
    { "MARK_1", PCA_ACT_MARK_1 }, { "NAV_CANCEL", PCA_ACT_NAV_CANCEL },
    { "CURSOR_UP", PCA_ACT_CURSOR_UP }, { "CURSOR_DOWN", PCA_ACT_CURSOR_DOWN },
    { "CURSOR_LEFT", PCA_ACT_CURSOR_LEFT }, { "CURSOR_RIGHT", PCA_ACT_CURSOR_RIGHT },
    { "CURSOR_GO", PCA_ACT_CURSOR_GO }, { "CURSOR_RESET", PCA_ACT_CURSOR_RESET },
    { "STEP_TOGGLE", PCA_ACT_STEP_TOGGLE }, { "TOGGLE_FACING", PCA_ACT_TOGGLE_FACING },
    { "TOGGLE_BEACONS", PCA_ACT_TOGGLE_BEACONS }, { "TOGGLE_HRTF", PCA_ACT_TOGGLE_HRTF },
    { "VERBOSITY", PCA_ACT_VERBOSITY },
};

static const struct {
    const char* name;
    u16 bits;
} s_buttons[] = {
    { "A", PAD_BUTTON_A }, { "B", PAD_BUTTON_B }, { "X", PAD_BUTTON_X }, { "Y", PAD_BUTTON_Y },
    { "START", PAD_BUTTON_START }, { "Z", PAD_TRIGGER_Z }, { "L", PAD_TRIGGER_L }, { "R", PAD_TRIGGER_R },
    { "UP", PAD_BUTTON_UP }, { "DOWN", PAD_BUTTON_DOWN }, { "LEFT", PAD_BUTTON_LEFT }, { "RIGHT", PAD_BUTTON_RIGHT },
};

/* Pad bits of a button name (case-insensitive), 0 if unknown. */
static u16 button_bits(const char* name) {
    char up[16];
    int j = 0;

    for (; name[j] && j < 15; j++) up[j] = (char)toupper((unsigned char)name[j]);
    up[j] = '\0';
    for (int i = 0; i < (int)(sizeof(s_buttons) / sizeof(s_buttons[0])); i++) {
        if (strcmp(up, s_buttons[i].name) == 0) {
            return s_buttons[i].bits;
        }
    }
    return 0;
}

static void lower_copy(char* dst, const char* src, int size) {
    int i = 0;
    for (; src[i] && i < size - 1; i++) {
        dst[i] = (char)tolower((unsigned char)src[i]);
    }
    dst[i] = '\0';
}

/* Extracts a "quoted" argument (or the rest of the line) into out. */
static const char* quoted_arg(const char* p, char* out, int size) {
    int n = 0;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '"') {
        p++;
        while (*p && *p != '"' && n < size - 1) out[n++] = *p++;
        if (*p == '"') p++;
    } else {
        while (*p && *p != ' ' && *p != '\t' && n < size - 1) out[n++] = *p++;
    }
    out[n] = '\0';
    return p;
}

void pca_script_load(const char* path) {
    FILE* fp = fopen(path, "r");
    char line[LINE_LEN];

    if (!fp) {
        pca_log("SCRIPT cannot open %s", path);
        return;
    }
    s_count = 0;
    while (fgets(line, sizeof(line), fp) && s_count < MAX_LINES) {
        char* p = line;
        int n;
        while (*p == ' ' || *p == '\t') p++;
        n = (int)strlen(p);
        while (n > 0 && (p[n - 1] == '\n' || p[n - 1] == '\r' || p[n - 1] == ' ')) p[--n] = '\0';
        if (*p == '\0' || *p == '#') continue;
        snprintf(s_lines[s_count++], LINE_LEN, "%s", p);
    }
    fclose(fp);
    s_pc = 0;
    s_active = s_count > 0;
    pca_log("SCRIPT loaded %d commands from %s", s_count, path);
}

int pca_script_active(void) {
    return s_active;
}

void pca_script_on_speech(const char* text) {
    char* low;
    if (!s_active) {
        return;
    }
    low = s_recent[s_recent_seq % RECENT_MAX];
    lower_copy(low, text, PC_ACCESS_SPEECH_MAX);
    s_recent_seq++;
    if (s_want[0] && strstr(low, s_want)) {
        s_heard = 1;
    }
}

/* Was s_want in a line spoken since line number `since`? */
static int heard_since(int since) {
    int first = s_recent_seq - RECENT_MAX;

    if (since > first) {
        first = since;
    }
    for (int i = first < 0 ? 0 : first; i < s_recent_seq; i++) {
        if (strstr(s_recent[i % RECENT_MAX], s_want)) {
            return 1;
        }
    }
    return 0;
}

/* Debug map of the current field for diagnosing navigation:
 *   MAPW: '@' player, '.' walkable and reachable, 'o' walkable but unreachable, '#' blocked
 *   MAPA: collision attribute per unit (2 hex digits)
 *   EDGE: walkable neighbours the world module says can't be stepped between */
static void dump_map(void) {
    int x0, z0, x1, z1;
    char line[1024];
    int reach = 0, unreach = 0, blocked_edges = 0;

    if (!pca_world_field_bounds(&x0, &z0, &x1, &z1)) {
        pca_log("MAP no field");
        return;
    }
    pca_log("MAP bounds %d,%d .. %d,%d player %d,%d scene %d", x0, z0, x1, z1, g_pca.ux, g_pca.uz, g_pca.scene);
    for (int z = z0; z <= z1; z++) {
        int n = 0;
        for (int x = x0; x <= x1 && n < (int)sizeof(line) - 2; x++) {
            char c;
            if (x == g_pca.ux && z == g_pca.uz) {
                c = '@';
            } else if (!pca_world_unit_walkable(x, z)) {
                c = '#';
            } else if (pca_nav_path_distance(x, z) >= 0) {
                c = '.';
                reach++;
            } else {
                c = 'o';
                unreach++;
            }
            line[n++] = c;
        }
        line[n] = '\0';
        pca_log("MAPW %3d %s", z, line);
    }
    for (int z = z0; z <= z1; z++) {
        int n = 0;
        for (int x = x0; x <= x1 && n < (int)sizeof(line) - 3; x++) {
            mCoBG_Collision_u* col = mFI_UtNum2UtCol(x, z);
            n += snprintf(line + n, sizeof(line) - n, "%02X", col ? (unsigned)col->data.unit_attribute : 0xFFu);
        }
        pca_log("MAPA %3d %s", z, line);
    }
    for (int z = z0; z <= z1; z++) {
        for (int x = x0; x <= x1; x++) {
            if (!pca_world_unit_walkable(x, z)) {
                continue;
            }
            for (int d = 1; d <= 2; d++) { /* PCA_DIR_E = 1, PCA_DIR_N = 2 */
                int nx = x + (d == 1 ? 1 : 0), nz = z + (d == 2 ? -1 : 0);
                mCoBG_Collision_u* a;
                mCoBG_Collision_u* b;
                if (nx > x1 || nz < z0 || !pca_world_unit_walkable(nx, nz) || pca_world_can_step(x, z, d)) {
                    continue;
                }
                a = mFI_UtNum2UtCol(x, z);
                b = mFI_UtNum2UtCol(nx, nz);
                if (blocked_edges++ < 600 && a && b) {
                    pca_log("EDGE %d,%d %s attr %02X->%02X base %d/%d corners %d%d%d%d -> %d%d%d%d slate %d/%d",
                            x, z, d == 1 ? "E" : "N", (unsigned)a->data.unit_attribute,
                            (unsigned)b->data.unit_attribute, (int)mFI_UtNum2BaseHeight(x, z),
                            (int)mFI_UtNum2BaseHeight(nx, nz), a->data.top_left, a->data.top_right,
                            a->data.bot_left, a->data.bot_right, b->data.top_left, b->data.top_right,
                            b->data.bot_left, b->data.bot_right, a->data.slate_flag, b->data.slate_flag);
                }
            }
        }
    }
    pca_log("MAP reachable %d, walkable-unreachable %d, blocked edges between walkable units %d", reach, unreach,
            blocked_edges);
}

/* Consistency test between the reachability flood and the walk planner. */
static void plan_test(int max) {
    int x0, z0, x1, z1;
    int tested = 0, failed = 0;

    if (!pca_world_field_bounds(&x0, &z0, &x1, &z1)) {
        pca_log("PLAN no field");
        return;
    }
    for (int z = z0; z <= z1 && tested < max; z += 5) {
        for (int x = x0 + (z % 3); x <= x1 && tested < max; x += 7) {
            int d;
            if (!pca_world_unit_walkable(x, z)) {
                continue;
            }
            d = pca_nav_path_distance(x, z);
            if (d < 20) {
                continue;
            }
            tested++;
            if (pca_nav_walk_to(x, z, 0, NULL)) {
                pca_nav_cancel(NULL);
                pca_log("PLAN ok %d,%d flood %d", x, z, d);
            } else {
                failed++;
                pca_log("PLAN FAIL %d,%d flood %d (player %d,%d)", x, z, d, g_pca.ux, g_pca.uz);
            }
        }
    }
    pca_log("PLAN tested %d, failed %d", tested, failed);
}

static void finish(void) {
    s_active = 0;
    pca_pad_set_stick(0, 0, 0);
    pca_log("SCRIPT finished");
}

void pca_script_update(const PCAFrame* f) {
    int since;

    (void)f;
    if (!s_active) {
        return;
    }
    if (s_walk_frames > 0) {
        if (pca_nav_active() && --s_walk_frames > 0) {
            return;
        }
        pca_log("SCRIPT walk_to %d,%d ended %s at %d,%d (distance %d)", s_walk_x, s_walk_z,
                pca_nav_active() ? "by TIMEOUT" : "", g_pca.ux, g_pca.uz,
                abs(g_pca.ux - s_walk_x) + abs(g_pca.uz - s_walk_z));
        if (pca_nav_active()) {
            pca_nav_cancel(NULL);
        }
        s_walk_frames = 0;
    }
    if (s_mash_left > 0) {
        if (s_heard) {
            pca_log("SCRIPT heard \"%s\" (mash)", s_want);
            s_want[0] = '\0';
            s_heard = 0;
            s_mash_left = 0;
        } else if (--s_mash_timer <= 0) {
            if (s_mash_action) {
                pca_dispatch_action(s_mash_action);
            } else {
                pca_pad_press(s_mash_bits, 2);
            }
            s_mash_timer = s_mash_interval;
            if (--s_mash_left == 0) {
                pca_log("SCRIPT TIMEOUT mashing for \"%s\"", s_want);
                s_want[0] = '\0';
            }
            return;
        } else {
            return;
        }
    }
    if (s_want[0]) {
        if (s_heard) {
            pca_log("SCRIPT heard \"%s\"", s_want);
            s_want[0] = '\0';
            s_heard = 0;
        } else if (--s_want_frames <= 0) {
            pca_log("SCRIPT TIMEOUT waiting for \"%s\"", s_want);
            s_want[0] = '\0';
        } else {
            return;
        }
    }
    if (s_stick_frames > 0) {
        if (--s_stick_frames == 0) {
            pca_pad_set_stick(0, 0, 0);
        }
        return;
    }
    if (s_wait > 0) {
        s_wait--;
        return;
    }

    since = s_batch_seq;
    s_batch_seq = s_recent_seq;
    while (s_pc < s_count) {
        char cmd[32], arg[LINE_LEN];
        const char* p = s_lines[s_pc++];
        int n = 0;

        while (*p && *p != ' ' && n < (int)sizeof(cmd) - 1) cmd[n++] = (char)tolower((unsigned char)*p++);
        cmd[n] = '\0';
        pca_log("SCRIPT> %s", s_lines[s_pc - 1]);

        if (strcmp(cmd, "wait") == 0) {
            s_wait = atoi(p);
            return;
        } else if (strcmp(cmd, "wait_speech") == 0) {
            p = quoted_arg(p, arg, sizeof(arg));
            lower_copy(s_want, arg, sizeof(s_want));
            s_want_frames = atoi(p) > 0 ? atoi(p) : 1800;
            /* said during the previous command (a press's own frames)? */
            s_heard = s_want[0] && heard_since(since);
            return;
        } else if (strcmp(cmd, "press") == 0) {
            int frames;
            u16 bits;
            p = quoted_arg(p, arg, sizeof(arg));
            frames = atoi(p) > 0 ? atoi(p) : 2;
            bits = button_bits(arg);
            if (bits) {
                pca_pad_press(bits, frames);
            }
            s_wait = frames + 2;
            return;
        } else if (strcmp(cmd, "hold") == 0) {
            /* queued like a press, but the script goes on: core's pad queue keeps the
             * button down while later commands move the stick */
            int frames;
            u16 bits;
            p = quoted_arg(p, arg, sizeof(arg));
            frames = atoi(p) > 0 ? atoi(p) : 60;
            bits = button_bits(arg);
            if (!bits) {
                pca_log("SCRIPT unknown button: %s", arg);
                continue;
            }
            pca_pad_press(bits, frames);
            pca_log("SCRIPT holding %s for %d frames", arg, frames);
        } else if (strcmp(cmd, "release") == 0) {
            /* a stick command blocks the script, so no stick override is active here */
            pca_pad_clear();
            pca_log("SCRIPT released held buttons");
        } else if (strcmp(cmd, "mash") == 0) {
            char name[16], text[LINE_LEN];
            int interval = 0, max = 0;
            p = quoted_arg(p, name, sizeof(name));
            while (*p == ' ') p++;
            interval = atoi(p);
            while (*p && *p != ' ') p++;
            p = quoted_arg(p, text, sizeof(text));
            max = atoi(p);
            s_mash_bits = button_bits(name);
            lower_copy(s_want, text, sizeof(s_want));
            s_heard = 0;
            s_mash_action = 0;
            s_mash_interval = interval > 4 ? interval : 60;
            s_mash_timer = 1;
            s_mash_left = max > 0 ? max : 100;
            return;
        } else if (strcmp(cmd, "mash_action") == 0) {
            char text[LINE_LEN];
            p = quoted_arg(p, arg, sizeof(arg));
            p = quoted_arg(p, text, sizeof(text));
            s_mash_action = 0;
            for (int i = 0; i < (int)(sizeof(s_action_names) / sizeof(s_action_names[0])); i++) {
                if (strcmp(arg, s_action_names[i].name) == 0) {
                    s_mash_action = s_action_names[i].action;
                }
            }
            if (!s_mash_action) {
                pca_log("SCRIPT unknown action: %s", arg);
                continue;
            }
            lower_copy(s_want, text, sizeof(s_want));
            s_heard = 0;
            s_mash_interval = 20;
            s_mash_timer = 1;
            s_mash_left = atoi(p) > 0 ? atoi(p) : 60;
            return;
        } else if (strcmp(cmd, "stick") == 0) {
            int x = 0, y = 0, frames = 0;
            sscanf(p, "%d %d %d", &x, &y, &frames);
            pca_pad_set_stick(1, (s8)x, (s8)y);
            s_stick_frames = frames > 0 ? frames : 1;
            return;
        } else if (strcmp(cmd, "action") == 0) {
            p = quoted_arg(p, arg, sizeof(arg));
            for (int i = 0; i < (int)(sizeof(s_action_names) / sizeof(s_action_names[0])); i++) {
                if (strcmp(arg, s_action_names[i].name) == 0) {
                    pca_dispatch_action(s_action_names[i].action);
                    break;
                }
            }
            s_wait = 1;
            return;
        } else if (strcmp(cmd, "log") == 0) {
            quoted_arg(p, arg, sizeof(arg));
            pca_log("SCRIPT LOG %s", arg);
        } else if (strcmp(cmd, "walk_to") == 0) {
            int x = 0, z = 0, adj = 0, frames = 0;
            sscanf(p, "%d %d %d %d", &x, &z, &adj, &frames);
            s_walk_x = x;
            s_walk_z = z;
            pca_log("SCRIPT walk_to %d,%d from %d,%d (adjacent %d)", x, z, g_pca.ux, g_pca.uz, adj);
            if (pca_nav_walk_to(x, z, adj, NULL)) {
                s_walk_frames = frames > 0 ? frames : 3600;
            } else {
                pca_log("SCRIPT walk_to %d,%d refused (no path or not free)", x, z);
            }
            s_wait = 2;
            return;
        } else if (strcmp(cmd, "give") == 0) {
            Private_c* pr = Common_Get(now_private);
            char* end = NULL;
            unsigned long item = strtoul(p, &end, 0);
            int count = end ? atoi(end) : 0;
            if (count < 1) count = 1;
            for (int i = 0; i < count && pr != NULL; i++) {
                int slot = mPr_SetFreePossessionItem(pr, (mActor_name_t)item, mPr_ITEM_COND_NORMAL);
                pca_log("SCRIPT give 0x%04lX -> pocket slot %d", item, slot);
            }
        } else if (strcmp(cmd, "bells") == 0) {
            Private_c* pr = Common_Get(now_private);
            if (pr != NULL) {
                pr->inventory.wallet = (u32)strtoul(p, NULL, 0);
                pca_log("SCRIPT bells %u", (unsigned)pr->inventory.wallet);
            }
        } else if (strcmp(cmd, "plan_test") == 0) {
            plan_test(atoi(p) > 0 ? atoi(p) : 40);
        } else if (strcmp(cmd, "dump_map") == 0) {
            dump_map();
        } else if (strcmp(cmd, "quit") == 0) {
            finish();
            g_pc_running = 0;
            return;
        } else {
            pca_log("SCRIPT unknown command: %s", cmd);
        }
    }
    finish();
}
