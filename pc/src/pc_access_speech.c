/* pc_access_speech.c - Screen reader / TTS output through Prism.
 *
 * Prism (https://github.com/ethindp/prism, MPL-2.0) is loaded at runtime from
 * prism.dll next to the executable so the game still runs without it. Prism
 * picks the best available backend (NVDA, JAWS, ... falling back to SAPI or
 * OneCore voices). All calls happen on the game thread.
 */
#include "pc_access.h"
#include "pc_platform.h"


typedef struct PrismContext PrismContext;
typedef struct PrismBackend PrismBackend;

typedef PrismContext* (__cdecl* PFN_prism_init)(void* cfg);
typedef void (__cdecl* PFN_prism_shutdown)(PrismContext* ctx);
typedef PrismBackend* (__cdecl* PFN_prism_registry_acquire_best)(PrismContext* ctx);
typedef const char* (__cdecl* PFN_prism_backend_name)(PrismBackend* backend);
typedef int (__cdecl* PFN_prism_backend_output)(PrismBackend* backend, const char* text, bool interrupt);
typedef int (__cdecl* PFN_prism_backend_speak)(PrismBackend* backend, const char* text, bool interrupt);
typedef int (__cdecl* PFN_prism_backend_stop)(PrismBackend* backend);
typedef void (__cdecl* PFN_prism_backend_free)(PrismBackend* backend);

static struct {
    HMODULE dll;
    PFN_prism_init init;
    PFN_prism_shutdown shutdown;
    PFN_prism_registry_acquire_best acquire_best;
    PFN_prism_backend_name backend_name;
    PFN_prism_backend_output output;
    PFN_prism_backend_speak speak;
    PFN_prism_backend_stop stop;
    PFN_prism_backend_free backend_free;
    PrismContext* ctx;
    PrismBackend* backend;
} s_prism;

/* Spoken-text history for "repeat last" (newest at s_hist_head - 1). */
#define HIST_COUNT 32
static char s_history[HIST_COUNT][PC_ACCESS_SPEECH_MAX];
static int s_hist_head = 0;
static int s_hist_len = 0;
static int s_hist_cursor = 0;

static void* load_sym(const char* name) {
    return (void*)GetProcAddress(s_prism.dll, name);
}

static int acquire_backend(void) {
    if (!s_prism.ctx) {
        return 0;
    }
    if (s_prism.backend) {
        s_prism.backend_free(s_prism.backend);
        s_prism.backend = NULL;
    }
    s_prism.backend = s_prism.acquire_best(s_prism.ctx);
    if (s_prism.backend) {
        printf("[access] speech backend: %s\n", s_prism.backend_name(s_prism.backend));
        return 1;
    }
    printf("[access] no speech backend available\n");
    return 0;
}

void pc_access_speech_init(void) {
    memset(&s_prism, 0, sizeof(s_prism));
    s_prism.dll = LoadLibraryA("prism.dll");
    if (!s_prism.dll) {
        printf("[access] prism.dll not found; speech disabled\n");
        return;
    }
    s_prism.init = (PFN_prism_init)load_sym("prism_init");
    s_prism.shutdown = (PFN_prism_shutdown)load_sym("prism_shutdown");
    s_prism.acquire_best = (PFN_prism_registry_acquire_best)load_sym("prism_registry_acquire_best");
    s_prism.backend_name = (PFN_prism_backend_name)load_sym("prism_backend_name");
    s_prism.output = (PFN_prism_backend_output)load_sym("prism_backend_output");
    s_prism.speak = (PFN_prism_backend_speak)load_sym("prism_backend_speak");
    s_prism.stop = (PFN_prism_backend_stop)load_sym("prism_backend_stop");
    s_prism.backend_free = (PFN_prism_backend_free)load_sym("prism_backend_free");
    if (!s_prism.init || !s_prism.shutdown || !s_prism.acquire_best || !s_prism.backend_name ||
        !s_prism.output || !s_prism.speak || !s_prism.stop || !s_prism.backend_free) {
        printf("[access] prism.dll is missing exports; speech disabled\n");
        FreeLibrary(s_prism.dll);
        s_prism.dll = NULL;
        return;
    }
    /* NULL config: default registry, no background availability thread. */
    s_prism.ctx = s_prism.init(NULL);
    if (!s_prism.ctx) {
        printf("[access] prism_init failed; speech disabled\n");
        return;
    }
    acquire_backend();
}

void pc_access_speech_shutdown(void) {
    if (s_prism.backend) {
        s_prism.backend_free(s_prism.backend);
        s_prism.backend = NULL;
    }
    if (s_prism.ctx) {
        s_prism.shutdown(s_prism.ctx);
        s_prism.ctx = NULL;
    }
    /* prism.dll is left loaded: its worker threads may still be unwinding. */
}

void pc_access_speech_redetect(void) {
    if (acquire_backend()) {
        pc_access_speech_output("Speech restarted", 1, 0);
    }
}

static void history_push(const char* text) {
    if (s_hist_len > 0) {
        int last = (s_hist_head + HIST_COUNT - 1) % HIST_COUNT;
        if (strcmp(s_history[last], text) == 0) {
            s_hist_cursor = 0;
            return;
        }
    }
    snprintf(s_history[s_hist_head], PC_ACCESS_SPEECH_MAX, "%s", text);
    s_hist_head = (s_hist_head + 1) % HIST_COUNT;
    if (s_hist_len < HIST_COUNT) {
        s_hist_len++;
    }
    s_hist_cursor = 0;
}

void pc_access_speech_output(const char* text, int interrupt, int history) {
    if (!text || !*text) {
        return;
    }
    if (history) {
        history_push(text);
    }
    if (!s_prism.backend) {
        return;
    }
    if (s_prism.output(s_prism.backend, text, interrupt != 0) != 0) {
        /* Backend went away (e.g. NVDA closed): pick the next best one. */
        if (acquire_backend()) {
            s_prism.output(s_prism.backend, text, interrupt != 0);
        }
    }
}

void pc_access_silence(void) {
    if (s_prism.backend) {
        s_prism.stop(s_prism.backend);
    }
}

/* Repeat history: first press repeats the newest line, each further press
 * within the window steps one line older. */
void pc_access_speech_repeat(int step_older) {
    int idx;

    if (s_hist_len == 0) {
        pc_access_speech_output("Nothing spoken yet", 1, 0);
        return;
    }
    if (step_older) {
        if (s_hist_cursor < s_hist_len - 1) {
            s_hist_cursor++;
        }
    } else {
        s_hist_cursor = 0;
    }
    idx = (s_hist_head + HIST_COUNT - 1 - s_hist_cursor) % HIST_COUNT;
    pc_access_speech_output(s_history[idx], 1, 0);
}

int pc_access_speech_available(void) {
    return s_prism.backend != NULL;
}
