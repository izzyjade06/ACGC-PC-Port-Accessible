/* pc_typing.h - Keyboard typing mode for the in-game text editor */
#ifndef PC_TYPING_H
#define PC_TYPING_H

#include "pc_platform.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifdef KEYBOARD_TYPING

#define PC_TYPING_QUEUE_SIZE 32

/* Command signals for the typing queue (above 255 to avoid collision with character codes) */
#define PC_TYPING_CMD_BACKSPACE 256
#define PC_TYPING_CMD_LEFT      257
#define PC_TYPING_CMD_RIGHT     258
#define PC_TYPING_CMD_UP        259
#define PC_TYPING_CMD_DOWN      260
#define PC_TYPING_CMD_ENTER     261  /* new line in multi-line fields, finish in single-line fields */
#define PC_TYPING_CMD_FINISH    262  /* finish editing (same as the Start button) */
#define PC_TYPING_CMD_EXCHANGE  263  /* cycle the accent of the character before the caret (X button) */

/* Editor state reported by m_editor_ovl.c from its move procs. */
enum {
    PC_TYPING_EDITOR_CLOSED = 0, /* editor gone (mED_move_End) */
    PC_TYPING_EDITOR_ACCEPTING,  /* editor in PLAY: typed keys go to the editor */
    PC_TYPING_EDITOR_SUSPENDED,  /* editor waiting under a warning or frozen under the address book:
                                    the keyboard drives the game pad again, typing mode stays on */
};

typedef struct {
    int entries[PC_TYPING_QUEUE_SIZE];
    int head;
    int tail;
    int count;
} PCTypingQueue;

extern int g_pc_typing_mode;    /* Tab toggles; 1 = the keyboard types text */
extern int g_pc_editor_active;  /* 1 while typed keys belong to the editor (keyboard pad mapping is off
                                   when this and g_pc_typing_mode are both set) */
extern int g_pc_editor_open;    /* editor overlay exists (accepting or suspended) */
extern PCTypingQueue g_pc_typing_queue;

void pc_typing_queue_clear(void);
void pc_typing_queue_push(int code);
int  pc_typing_queue_pop(int* out);
int  pc_utf8_to_game_code(const char* text);
void pc_typing_handle_event(const SDL_Event* event);
void pc_typing_update(void);

/* Called by the editor overlay every frame of its move procs (PC_TYPING_EDITOR_*). */
void pc_typing_set_editor_state(int state);
int  pc_typing_editor_state(void);
/* Last typed character that has no game glyph (UTF-8). Returns 1 and clears it when one is pending. */
int  pc_typing_take_dropped(char* out, int size);

#else

#define g_pc_typing_mode   0
#define g_pc_editor_active 0
#define g_pc_editor_open   0
static inline void pc_typing_handle_event(const SDL_Event* event) { (void)event; }
static inline void pc_typing_update(void) {}
static inline void pc_typing_set_editor_state(int state) { (void)state; }
static inline int  pc_typing_editor_state(void) { return 0; }
static inline int  pc_typing_take_dropped(char* out, int size) { (void)out; (void)size; return 0; }

#endif /* KEYBOARD_TYPING */

#ifdef __cplusplus
}
#endif

#endif /* PC_TYPING_H */
