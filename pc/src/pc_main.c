/* pc_main.c - PC entry point: SDL2/GL init and boot sequence */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE /* dladdr() / Dl_info for the ELF image range */
#endif
#include "pc_platform.h"
#include "pc_gx_internal.h"
#include "pc_texture_pack.h"
#include "pc_settings.h"
#include "pc_keybindings.h"
#include "pc_assets.h"
#include "pc_disc.h"
#include "pc_typing.h"
#include "pc_pause_menu.h"
#include "pc_settings_menu.h"
#include "pc_profiler.h"
#include "pc_access.h"
#include "pc_hrtf.h"
#include "m_kankyo.h"

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* prefer discrete GPU on laptops */
#ifdef _WIN32
__declspec(dllexport) unsigned long NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
#endif

#if defined(__linux__) && defined(__i386__)
/* No mapping may land below 0x10000000: emu64's seg2k0 reads
 * 0x03000000-0x0FFFFFFF as N64 segment addresses, and jaudio treats values
 * below 0x10000000 as offsets. The PIE build keeps the executable and its brk
 * heap high, but with an unlimited stack (ulimit -s unlimited) or
 * vm.legacy_va_layout the kernel puts mmaps (the arena, thread stacks, Mesa,
 * PulseAudio) there. This runs before main() and the game's other
 * constructors, when only the executable and the libraries it links are
 * mapped, and fills 0x00010000-0x0FFFFFFF (from the usual vm.mmap_min_addr)
 * with inaccessible, uncommitted pages, so later mmaps go above it. A block
 * something already uses, or the kernel refuses, is skipped. */
#ifdef MAP_FIXED_NOREPLACE
#define PC_LOW_RESERVE_FLAGS (MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE)
#else
#define PC_LOW_RESERVE_FLAGS (MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE)
#endif
__attribute__((constructor(101))) static void pc_reserve_low_memory(void) {
    uintptr_t a, size;

    for (a = 0x00010000u; a < 0x10000000u; a += size) {
        void* p;

        size = a < 0x00100000u ? 0x00010000u : 0x00100000u; /* 64 KB steps in the first MB */
        p = mmap((void*)a, size, PROT_NONE, PC_LOW_RESERVE_FLAGS, -1, 0);
        /* kernels before 4.17 take the address as a hint: give back a block
         * that landed elsewhere */
        if (p != MAP_FAILED && p != (void*)a) {
            munmap(p, size);
        }
    }
}
#endif

#ifndef _WIN32
/* Linux players install the 32-bit sound and OpenGL libraries by hand, and
 * without them the game ends before the accessibility layer starts, with
 * stdout/stderr already on /dev/null. Speech is started before the window
 * (main), so a failed start is spoken and printed to the original stderr. */
#define PC_NO_DESKTOP_TEXT "Animal Crossing could not start: no graphical desktop was found."
#define PC_GL_FAILED_TEXT \
    "Animal Crossing could not start the graphics. Install the 32-bit OpenGL drivers."
static int s_pc_stderr_fd = -1; /* stderr before the /dev/null redirect */

static void pc_startup_failed(const char* reason, const char* detail) {
    static int s_said = 0;

    dprintf(s_pc_stderr_fd >= 0 ? s_pc_stderr_fd : STDERR_FILENO, "%s (%s)\n", reason, detail);
    if (!s_said && pc_access_speak_startup_error(reason)) {
        s_said = 1;
        SDL_Delay(1500 + 60 * (Uint32)strlen(reason)); /* heard before the exit */
    }
}

/* Without an X11 or Wayland display SDL falls back to its offscreen driver,
 * and the window fails there for want of a desktop, not of GL drivers. */
static void pc_graphics_failed(const char* detail) {
    const char* driver = SDL_GetCurrentVideoDriver();

    if (driver && (strcmp(driver, "offscreen") == 0 || strcmp(driver, "dummy") == 0)) {
        pc_startup_failed(PC_NO_DESKTOP_TEXT, detail);
    } else {
        pc_startup_failed(PC_GL_FAILED_TEXT, detail);
    }
}

/* Mesa without its 32-bit DRI driver fails inside GLX with an X error, and
 * Xlib's default handler ends the process before SDL returns. While the
 * window and GL context are created, an X error is announced, then handled
 * as before (SDL's handler, which calls Xlib's default one and exits). */
typedef int (*PCXErrorHandler)(void* display, void* error_event);
typedef PCXErrorHandler (*PFN_XSetErrorHandler)(PCXErrorHandler handler);
static PFN_XSetErrorHandler s_x_set_error_handler = NULL;
static PCXErrorHandler s_x_prev_error_handler = NULL;

static int pc_x_error(void* display, void* error_event) {
    pc_startup_failed(PC_GL_FAILED_TEXT, "X error while starting OpenGL");
    return s_x_prev_error_handler ? s_x_prev_error_handler(display, error_event) : 0;
}

static void pc_x_errors_spoken(int on) {
    if (on) {
        const char* driver = SDL_GetCurrentVideoDriver();
        void* x11;

        if (!driver || strcmp(driver, "x11") != 0) {
            return;
        }
        x11 = dlopen("libX11.so.6", RTLD_LAZY | RTLD_NOLOAD); /* SDL's copy */
        if (!x11) {
            return;
        }
        s_x_set_error_handler = (PFN_XSetErrorHandler)dlsym(x11, "XSetErrorHandler");
        dlclose(x11);
        if (s_x_set_error_handler) {
            s_x_prev_error_handler = s_x_set_error_handler(pc_x_error);
        }
    } else if (s_x_set_error_handler) {
        s_x_set_error_handler(s_x_prev_error_handler);
        s_x_set_error_handler = NULL;
    }
}
#endif

SDL_Window*   g_pc_window = NULL;
SDL_GLContext  g_pc_gl_context = NULL;
int           g_pc_running = 1;
int           g_pc_frame_limit_override = -1;
int           g_pc_speedhack_enabled = 0;
int           g_pc_verbose = 0;
int           g_pc_window_hidden = 0;
int           g_pc_audio_muted = 0;
int           g_pc_time_override = -1; /* -1=system clock, 0-23=override hour */
int           g_pc_min_override = -1; /* -1=system clock, 0-59=override minute */
int           g_pc_sec_override = -1; /* -1=system clock, 0-59=override second */
int           g_pc_date_month = -1; /* -1=system clock, 1-12=override month */
int           g_pc_date_day = -1; /* -1=system clock, 1-31=override day */
int           g_pc_date_year = -1; /* -1=system clock, else override year */
int           g_pc_weather_override = -1;
int           g_pc_weather_intensity_override = mEnv_WEATHER_INTENSITY_HEAVY;
int           g_pc_window_w = PC_SCREEN_WIDTH;
int           g_pc_window_h = PC_SCREEN_HEIGHT;
int           g_pc_widescreen_stretch = 0;

/* exe image range -- used by seg2k0 to distinguish pointers from segment addresses */
unsigned int pc_image_base = 0;
unsigned int pc_image_end  = 0;

void pc_platform_init(void) {
#ifdef _WIN32
    SetProcessDPIAware();
    SDL_SetHint(SDL_HINT_WINDOWS_INTRESOURCE_ICON, "1");
#endif
#ifdef _WIN32
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_AUDIO | SDL_INIT_TIMER) < 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        exit(1);
    }
#else
    /* audio separately, to tell a missing sound library from a missing display */
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_TIMER) < 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        pc_startup_failed(PC_NO_DESKTOP_TEXT, SDL_GetError());
        exit(1);
    }
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        pc_startup_failed("Animal Crossing could not start: no sound device. "
                          "Install the 32-bit PulseAudio library.", SDL_GetError());
        SDL_Quit();
        exit(1);
    }
    pc_x_errors_spoken(1);
#endif

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
#ifdef PC_ENHANCEMENTS
    if (g_pc_settings.msaa > 0) {
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 1);
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, g_pc_settings.msaa);
    }
#endif

    {
        Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE |
                       (g_pc_window_hidden ? SDL_WINDOW_HIDDEN : SDL_WINDOW_SHOWN);
        int win_w = g_pc_settings.window_width;
        int win_h = g_pc_settings.window_height;
        if (g_pc_settings.fullscreen == 1) {
            flags |= SDL_WINDOW_FULLSCREEN;
        } else if (g_pc_settings.fullscreen == 2) {
            flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
        }
        g_pc_window = SDL_CreateWindow(
            PC_WINDOW_TITLE,
            SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
            win_w, win_h, flags
        );
    }
    if (!g_pc_window) {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
#ifndef _WIN32
        pc_graphics_failed(SDL_GetError());
#endif
        SDL_Quit();
        exit(1);
    }

    g_pc_gl_context = SDL_GL_CreateContext(g_pc_window);
    if (!g_pc_gl_context) {
        fprintf(stderr, "SDL_GL_CreateContext failed: %s\n", SDL_GetError());
#ifndef _WIN32
        pc_graphics_failed(SDL_GetError());
#endif
        SDL_DestroyWindow(g_pc_window);
        SDL_Quit();
        exit(1);
    }

    if (!gladLoadGL((GLADloadfunc)SDL_GL_GetProcAddress)) {
        fprintf(stderr, "gladLoadGL failed\n");
#ifndef _WIN32
        pc_graphics_failed("gladLoadGL failed");
#endif
        SDL_GL_DeleteContext(g_pc_gl_context);
        SDL_DestroyWindow(g_pc_window);
        SDL_Quit();
        exit(1);
    }

    SDL_GL_SetSwapInterval(g_pc_settings.vsync);
#ifndef _WIN32
    pc_x_errors_spoken(0);
#endif

    pc_platform_update_window_size();

#ifdef PC_ENHANCEMENTS
    if (g_pc_settings.msaa > 0) {
        glEnable(GL_MULTISAMPLE);
    }
#endif

    pc_gx_init();
    pc_texture_pack_init();
#ifdef PC_ENHANCEMENTS
    if (g_pc_settings.preload_textures) {
        pc_texture_pack_preload_all();
    }
#endif
}

extern void PADCleanup(void);

static void pc_speedhack_toggle(void) {
    g_pc_speedhack_enabled = !g_pc_speedhack_enabled;
    if (g_pc_window != NULL) {
        SDL_SetWindowTitle(g_pc_window, g_pc_speedhack_enabled ? "Animal Crossing [5x]" : PC_WINDOW_TITLE);
    }

    if (g_pc_verbose) {
        printf("[PC] speedhack %s\n", g_pc_speedhack_enabled ? "5x" : "off");
    }
}

void pc_platform_shutdown(void) {
    pc_audio_shutdown();
    pc_audio_mq_shutdown();
    PADCleanup();
    pc_texture_pack_shutdown();
    pc_gx_shutdown();

    if (g_pc_gl_context) {
        SDL_GL_DeleteContext(g_pc_gl_context);
        g_pc_gl_context = NULL;
    }
    if (g_pc_window) {
        SDL_DestroyWindow(g_pc_window);
        g_pc_window = NULL;
    }
    SDL_Quit();
}

void pc_platform_update_window_size(void) {
    SDL_GL_GetDrawableSize(g_pc_window, &g_pc_window_w, &g_pc_window_h);
    if (g_pc_window_w <= 0) g_pc_window_w = PC_SCREEN_WIDTH;
    if (g_pc_window_h <= 0) g_pc_window_h = PC_SCREEN_HEIGHT;
}

void pc_platform_swap_buffers(void) {
    pc_gx_draw_pending();
    SDL_GL_SwapWindow(g_pc_window);
}

int pc_platform_poll_events(void) {
    SDL_Event event;

    pc_typing_update();

    while (SDL_PollEvent(&event)) {
        switch (event.type) {
            case SDL_QUIT:
                g_pc_running = 0;
                return 0;
            case SDL_WINDOWEVENT:
                if (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
                    pc_platform_update_window_size();
                }
                break;
            case SDL_KEYDOWN:
                /* Keybinding capture eats all input first (works from both
                 * the pause menu and the title Options menu). */
                if (pc_settings_menu_capture_active()) {
                    pc_settings_menu_handle_capture_event(&event);
                    break;
                }
                /* Accessibility hotkeys (unbound keys and Ctrl/Alt chords only). */
                if (pc_access_handle_event(&event)) {
                    break;
                }
                if (event.key.keysym.sym == SDLK_F3 && !event.key.repeat) {
                    pc_speedhack_toggle();
                    break;
                }
                if (event.key.keysym.sym == SDLK_ESCAPE && !event.key.repeat) {
                    if (g_pc_paused) {
                        pc_pause_menu_handle_event(&event);
                    } else {
                        pc_pause_menu_toggle();
                    }
                    break;
                }
                if (g_pc_paused) {
                    pc_pause_menu_handle_event(&event);
                    break; /* swallow all keys while paused */
                }
                pc_typing_handle_event(&event);
                break;
            case SDL_MOUSEBUTTONDOWN:
                if (pc_settings_menu_capture_active()) {
                    pc_settings_menu_handle_capture_event(&event);
                }
                break;
            case SDL_CONTROLLERBUTTONDOWN:
                if (pc_settings_menu_capture_active()) {
                    pc_settings_menu_handle_capture_event(&event);
                    break;
                }
                if (g_pc_paused) {
                    pc_pause_menu_handle_event(&event);
                    break;
                }
                /* Back/Select opens the pause menu (controller Esc). */
                if (event.cbutton.button == SDL_CONTROLLER_BUTTON_BACK) {
                    pc_pause_menu_toggle();
                }
                break;
            case SDL_CONTROLLERAXISMOTION:
                if (pc_settings_menu_capture_active()) {
                    pc_settings_menu_handle_capture_event(&event);
                    break;
                }
                if (g_pc_paused) {
                    pc_pause_menu_handle_event(&event);
                }
                break;
            case SDL_TEXTINPUT:
                if (g_pc_paused) break;
                pc_typing_handle_event(&event);
                break;
        }
    }
    return 1;
}

/* game's main() renamed to ac_entry via -Dmain=ac_entry, boot.c's to boot_main */
extern void ac_entry(void);
extern int boot_main(int argc, const char** argv);

static int pc_parse_rain_intensity(const char* text) {
    if (strcmp(text, "light") == 0) {
        return mEnv_WEATHER_INTENSITY_LIGHT;
    }

    if (strcmp(text, "normal") == 0) {
        return mEnv_WEATHER_INTENSITY_NORMAL;
    }

    if (strcmp(text, "heavy") == 0) {
        return mEnv_WEATHER_INTENSITY_HEAVY;
    }

    return -1;
}

/* rom/, shaders/, save/ and the .ini files are relative to the working
 * directory. A Linux file manager or desktop launcher starts the game in
 * another folder (often $HOME), so move to the executable's folder when only
 * that one has rom/ (or, before a disc image was added, shaders/). A working
 * directory with its own rom/ is kept. */
static void pc_enter_game_dir(int argc, char* argv[]) {
#ifndef _WIN32
    static char paths[2][8192];
    struct stat st;
    char rom[4096];
    char shaders[4096];
    char cwd[4096];
    char* base;
    int i, n = 0;

    if (stat("rom", &st) == 0 && S_ISDIR(st.st_mode)) {
        return;
    }
    base = SDL_GetBasePath();
    if (!base) {
        return;
    }
    snprintf(rom, sizeof(rom), "%srom", base);
    snprintf(shaders, sizeof(shaders), "%sshaders", base);
    if ((stat(rom, &st) == 0 && S_ISDIR(st.st_mode)) ||
        (stat("shaders", &st) != 0 && stat(shaders, &st) == 0 && S_ISDIR(st.st_mode))) {
        /* --access-script F and --import-disc F are opened after the move:
         * keep a relative F relative to the folder the game was started from */
        for (i = 1; i + 1 < argc && n < 2; i++) {
            if (strcmp(argv[i], "--access-script") == 0 || strcmp(argv[i], "--import-disc") == 0) {
                i++;
                if (argv[i][0] != '/' && getcwd(cwd, sizeof(cwd))) {
                    snprintf(paths[n], sizeof(paths[n]), "%s/%s", cwd, argv[i]);
                    argv[i] = paths[n++];
                }
            }
        }
        if (chdir(base) != 0) {
            fprintf(stderr, "[PC] could not change to %s\n", base);
        }
    }
    SDL_free(base);
#endif
}

/* ---- Missing disc image: ask for the player's own copy ---- */

static const char* s_import_disc = NULL; /* --import-disc F */

static void pc_disc_pump(void) {
    SDL_PumpEvents(); /* keep the window responsive while a large image copies */
}

#ifdef _WIN32
#include <commdlg.h>
#include <SDL_syswm.h>

/* 1 = a file was chosen, 0 = cancelled */
static int pc_pick_disc_file(char* out, int size) {
    wchar_t file[1024] = L"";
    OPENFILENAMEW ofn;
    SDL_SysWMinfo info;

    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    SDL_VERSION(&info.version);
    if (g_pc_window && SDL_GetWindowWMInfo(g_pc_window, &info)) {
        ofn.hwndOwner = info.info.win.window;
    }
    ofn.lpstrFilter = L"GameCube disc image (*.iso, *.gcm, *.ciso)\0*.iso;*.gcm;*.ciso\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = 1024;
    ofn.lpstrTitle = L"Choose your Animal Crossing (USA) disc image";
    /* OFN_NOCHANGEDIR: rom/, save/ and settings stay relative to the game folder */
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&ofn)) {
        return 0;
    }
    return WideCharToMultiByte(CP_UTF8, 0, file, -1, out, size, NULL, NULL) > 0;
}

static void pc_disc_message(const char* text) {
    pc_access_speak(text, 1);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Animal Crossing", text, g_pc_window);
}
#else
static int pc_have_tool(const char* name) {
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "command -v %s > /dev/null 2>&1", name);
    return system(cmd) == 0;
}

/* text as one single-quoted sh word */
static void pc_shell_quote(char* out, int size, const char* text) {
    int o = 0;
    out[o++] = '\'';
    for (; *text && o < size - 6; text++) {
        if (*text == '\'') {
            memcpy(out + o, "'\\''", 4);
            o += 4;
        } else {
            out[o++] = *text;
        }
    }
    out[o++] = '\'';
    out[o] = '\0';
}

/* 1 = a file was chosen, 0 = cancelled, -1 = no file window available.
 * zenity (GTK) and kdialog (KDE) are both read by Orca. */
static int pc_pick_disc_file(char* out, int size) {
    const char* cmd;
    FILE* p;
    int status;

    if (pc_have_tool("zenity")) {
        cmd = "zenity --file-selection --title='Choose your Animal Crossing (USA) disc image' "
              "--file-filter='GameCube disc image | *.iso *.ISO *.gcm *.GCM *.ciso *.CISO' "
              "--file-filter='All files | *' 2> /dev/null";
    } else if (pc_have_tool("kdialog")) {
        cmd = "kdialog --title 'Choose your Animal Crossing (USA) disc image' --getopenfilename \"$HOME\" "
              "'*.iso *.ISO *.gcm *.GCM *.ciso *.CISO|GameCube disc image' 2> /dev/null";
    } else {
        return -1;
    }
    p = popen(cmd, "r");
    if (!p) {
        return -1;
    }
    if (!fgets(out, size, p)) {
        out[0] = '\0';
    }
    status = pclose(p);
    out[strcspn(out, "\n")] = '\0';
    return status == 0 && out[0] ? 1 : 0;
}

static void pc_disc_message(const char* text) {
    char quoted[1400], cmd[1600];

    pc_access_speak(text, 1);
    pc_shell_quote(quoted, sizeof(quoted), text);
    if (pc_have_tool("zenity")) {
        snprintf(cmd, sizeof(cmd), "zenity --info --no-markup --title='Animal Crossing' --text=%s 2> /dev/null",
                 quoted);
    } else if (pc_have_tool("kdialog")) {
        snprintf(cmd, sizeof(cmd), "kdialog --title 'Animal Crossing' --msgbox %s 2> /dev/null", quoted);
    } else {
        SDL_Delay(1500 + 60 * (Uint32)strlen(text)); /* let the speech finish */
        return;
    }
    if (system(cmd) != 0) {
        /* closed with Escape: same as OK */
    }
}
#endif

/* No usable disc image: explain, open a file window for the player's own copy,
 * check that it is Animal Crossing (USA) and copy it into rom/. Returns 1 when
 * one was added. Automated (--hidden) runs never wait on a dialog. */
static int pc_offer_disc_import(void) {
    const char* rejected = pc_disc_rejected();
    char path[4096], why[256], msg[1024];
    Uint32 full = g_pc_window ? (SDL_GetWindowFlags(g_pc_window) & SDL_WINDOW_FULLSCREEN_DESKTOP) : 0;
    struct stat st;
    int attempt, picked, added = 0;

    if (g_pc_window_hidden || stat("orig/GAFE01_00/sys/main.dol", &st) == 0) {
        return 0;
    }
#ifndef _WIN32
    if (!pc_have_tool("zenity") && !pc_have_tool("kdialog")) {
        snprintf(msg, sizeof(msg),
                 "%s%s%sNo file window is available. Install zenity, or copy your Animal Crossing (USA) "
                 "disc image into the rom folder next to the game, then start it again.",
                 rejected[0] ? "The disc image " : "", rejected, rejected[0] ? ". " : "");
        pc_disc_message(msg);
        return 0;
    }
#endif
    if (full) {
        SDL_SetWindowFullscreen(g_pc_window, 0); /* a fullscreen window would hide the dialog */
    }
    snprintf(msg, sizeof(msg),
             "%s%s%sAnimal Crossing needs your own disc image of the GameCube game, USA version. "
             "A file window opens next: choose the .iso, .gcm or .ciso file. "
             "You can also type its full path and press Enter.",
             rejected[0] ? "The disc image " : "", rejected, rejected[0] ? ". " : "");
    pc_disc_message(msg);
    for (attempt = 0; attempt < 5 && !added; attempt++) {
        picked = pc_pick_disc_file(path, sizeof(path));
        if (picked < 0) {
            pc_disc_message("No file window is available. Install zenity, or copy your Animal Crossing (USA) "
                            "disc image into the rom folder next to the game, then start it again.");
            break;
        }
        if (!picked) {
            break;
        }
        pc_access_speak("Checking and copying the disc image. This can take a minute.", 1);
        if (pc_disc_import(path, pc_disc_pump, why, sizeof(why))) {
            pc_access_speak("Disc image added to the rom folder. Starting the game.", 1);
            added = 1;
        } else {
            snprintf(msg, sizeof(msg), "That file %s. Choose another file.", why);
            pc_disc_message(msg);
        }
    }
    if (full) {
        SDL_SetWindowFullscreen(g_pc_window, full);
    }
    return added;
}

int main(int argc, char* argv[]) {
    pc_enter_game_dir(argc, argv);
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: AnimalCrossing [options]\n");
            printf("  --verbose, -v       Enable diagnostic output\n");
            printf("  --no-framelimit     Alias for --framelimit 0 (uncapped)\n");
            printf("  --framelimit N      Set the target frame rate (default 60, 0 = uncapped)\n");
            printf("  --profile [N]       Print frame profiler summary every N frames (default 120)\n");
            printf("  --model-viewer [N]  Launch model viewer (optional start index)\n");
            printf("  --time H[:M[:S]]    Override in-game time (e.g. 5, 17:30, 5:55:00)\n");
            printf("  --date M/D[/Y]      Override in-game date (e.g. 7/4, 12/24/2026)\n");
            printf("  --rain [intensity]  Force rainy weather; intensity is light, normal, or heavy\n");
            printf("  --uber-shader       Disable shader specialization (single uber shader)\n");
            printf("  --access-log        Write everything the accessibility layer speaks to access_log.txt\n");
            printf("  --access-script F   Play scripted input from file F (implies --access-log)\n");
            printf("  --access-mute       Log speech without sending it to the screen reader\n");
            printf("  --import-disc F     Check disc image F and copy it into rom/ (no file window)\n");
            printf("  --hidden            Run without showing the window (automated tests)\n");
            printf("  --mute              Silence all game and cue audio (automated tests)\n");
            printf("  --help, -h          Show this help message\n");
            return 0;
        } else if (strcmp(argv[i], "--framelimit") == 0) {
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                int v = atoi(argv[i + 1]);
                if (v > 0) {
                    g_pc_frame_limit_override = v;
                } else if (v == 0) {
                    g_pc_frame_limit_override = 0;
                }
                i++;
            }
        } else if (strcmp(argv[i], "--hidden") == 0) {
            g_pc_window_hidden = 1;
        } else if (strcmp(argv[i], "--mute") == 0) {
            g_pc_audio_muted = 1;
        } else if (strcmp(argv[i], "--no-framelimit") == 0) {
            g_pc_frame_limit_override = 0;
        } else if (strcmp(argv[i], "--uber-shader") == 0) {
            extern int g_pc_uber_shader_only;
            g_pc_uber_shader_only = 1;
        } else if (strcmp(argv[i], "--verbose") == 0 || strcmp(argv[i], "-v") == 0) {
            g_pc_verbose = 1;
        } else if (strcmp(argv[i], "--profile") == 0) {
            g_pc_profile_enabled = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                int interval = atoi(argv[i + 1]);
                if (interval > 0) g_pc_profile_interval = interval;
                i++;
            }
        } else if (strcmp(argv[i], "--model-viewer") == 0) {
            g_pc_model_viewer = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                g_pc_model_viewer_start = atoi(argv[i + 1]);
                i++;
            }
        } else if (strcmp(argv[i], "--time") == 0 && i + 1 < argc) {
            int h = -1, m = -1, s = -1;
            sscanf(argv[i + 1], "%d:%d:%d", &h, &m, &s);
            if (h >= 0 && h <= 23) g_pc_time_override = h;
            if (m >= 0 && m <= 59) g_pc_min_override = m;
            if (s >= 0 && s <= 59) g_pc_sec_override = s;
            i++;
        } else if (strcmp(argv[i], "--date") == 0 && i + 1 < argc) {
            int mo = -1, d = -1, y = -1;
            sscanf(argv[i + 1], "%d/%d/%d", &mo, &d, &y);
            if (mo >= 1 && mo <= 12 && d >= 1 && d <= 31) {
                g_pc_date_month = mo;
                g_pc_date_day = d;
                if (y >= 2000) g_pc_date_year = y;
            }
            i++;
        } else if (strcmp(argv[i], "--import-disc") == 0 && i + 1 < argc) {
            s_import_disc = argv[++i];
        } else if (strcmp(argv[i], "--rain") == 0) {
            g_pc_weather_override = mEnv_WEATHER_RAIN;
            g_pc_weather_intensity_override = mEnv_WEATHER_INTENSITY_HEAVY;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                int intensity = pc_parse_rain_intensity(argv[i + 1]);
                if (intensity >= 0) {
                    g_pc_weather_intensity_override = intensity;
                    i++;
                }
            }
        }
    }

    pc_access_parse_args(argc, argv);

    /* Redirect stdout/stderr to NUL unless verbose — unbuffered terminal writes
     * are extremely slow on Windows and tank FPS. */
    if (!g_pc_verbose && !g_pc_profile_enabled) {
#ifdef _WIN32
        freopen("NUL", "w", stdout);
        freopen("NUL", "w", stderr);
#else
        s_pc_stderr_fd = fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 0);
        freopen("/dev/null", "w", stdout);
        freopen("/dev/null", "w", stderr);
#endif
    } else {
        setvbuf(stdout, NULL, _IONBF, 0);
        setvbuf(stderr, NULL, _IONBF, 0);
    }

    /* exe image range for seg2k0 — BSS can overlap N64 segment addresses */
#ifdef _WIN32
    {
        HMODULE exe = GetModuleHandle(NULL);
        IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)exe;
        IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)((char*)exe + dos->e_lfanew);
        pc_image_base = (unsigned int)(uintptr_t)exe;
        pc_image_end = pc_image_base + nt->OptionalHeader.SizeOfImage;
    }
#else
    {
        Dl_info dl;
        if (dladdr((void*)main, &dl) && dl.dli_fbase) {
            pc_image_base = (unsigned int)(uintptr_t)dl.dli_fbase;
            Elf32_Ehdr* ehdr = (Elf32_Ehdr*)dl.dli_fbase;
            Elf32_Phdr* phdr = (Elf32_Phdr*)((char*)dl.dli_fbase + ehdr->e_phoff);
            unsigned int max_end = 0;
            for (int i = 0; i < ehdr->e_phnum; i++) {
                if (phdr[i].p_type == PT_LOAD) {
                    unsigned int seg_end = phdr[i].p_vaddr + phdr[i].p_memsz;
                    if (seg_end > max_end) max_end = seg_end;
                }
            }
            /* ET_EXEC: p_vaddr is absolute. ET_DYN (PIE): relative to load address. */
            if (ehdr->e_type == ET_DYN) {
                pc_image_end = pc_image_base + max_end;
            } else {
                pc_image_end = max_end;
            }
        }
    }
#endif

    SDL_SetMainReady();
    pc_settings_load();
    pc_keybindings_load();
#ifndef _WIN32
    pc_access_speech_init(); /* before the window, so a failed start is spoken */
#endif
    pc_platform_init();
    pc_access_init();   /* screen reader speech + cues, before anything can fail */
    pc_hrtf_init();     /* optional Steam Audio HRTF; no-op unless hrtf=1 */
    if (s_import_disc) {
        char why[256], said[512];
        if (pc_disc_import(s_import_disc, NULL, why, sizeof(why))) {
            snprintf(said, sizeof(said), "Disc image added to the rom folder.");
        } else {
            snprintf(said, sizeof(said), "That file %s.", why);
        }
        fprintf(stderr, "[PC] --import-disc %s: %s\n", s_import_disc, said);
        pc_access_speak(said, 1);
    }
    pc_disc_init();
    if (!pc_disc_is_open() && pc_offer_disc_import()) {
        pc_disc_init();
    }
    if (!pc_assets_init()) {
        const char* msg =
            "No game data found.\n\n"
            "Animal Crossing needs the original GameCube ROM to run.\n"
            "Place a disc image (.iso, .gcm, or .ciso) to the \"rom\" subfolder.";
        fprintf(stderr, "[PC] %s\n", msg);
        pc_access_speak("No game data found. Place an Animal Crossing (USA) disc image in the rom folder next to "
                        "the game, or start the game again to choose it.", 1);
        if (!g_pc_window_hidden) { /* automated runs never wait on a dialog */
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,
                                     "Animal Crossing - Missing ROM", msg, g_pc_window);
        }
        pc_access_shutdown();
        pc_platform_shutdown();
        return 1;
    }

    ac_entry();                         /* sets HotStartEntry = &entry */
    boot_main(argc, (const char**)argv); /* full init → HotStartEntry → game loop */

    pc_access_shutdown();
    pc_disc_shutdown();
    pc_platform_shutdown();
    return 0;
}
