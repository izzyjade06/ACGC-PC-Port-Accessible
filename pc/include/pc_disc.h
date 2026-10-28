/* pc_disc.h - GameCube disc image reader (CISO/ISO/GCM) */
#ifndef PC_DISC_H
#define PC_DISC_H

#include "types.h"

/* Initialize disc image reader. Searches for .ciso/.iso/.gcm in
 * current dir, orig/, rom/. Parses GCM filesystem into lookup table.
 * Returns 1 on success, 0 if no disc image found. */
int pc_disc_init(void);

/* Check if a disc image is open. */
int pc_disc_is_open(void);

/* Find a file in the disc FST by path (e.g., "COPYDATE", "audiores/banks/bank0.aw").
 * Leading '/' is stripped automatically. Returns 1 if found. */
int pc_disc_find_file(const char* path, u32* disc_offset, u32* file_size);

/* Read bytes from a logical disc offset. Returns 1 on success. */
int pc_disc_read(u32 offset, void* dest, u32 size);

/* Extract DOL and REL as malloc'd buffers (for pc_assets.c). */
u8* pc_disc_extract_dol(void);
u8* pc_disc_extract_rel(void); /* handles Yaz0 decompression */

/* Close disc image and free resources. */
void pc_disc_shutdown(void);

/* Check that path (UTF-8) is a disc image of Animal Crossing (USA), revision 0, the only
 * version this port runs. Returns 1 if so; otherwise 0 with a reason that completes the
 * sentence "That file ..." in why (e.g. "is the European version of Animal Crossing"). */
int pc_disc_check_image(const char* path, char* why, int why_size);

/* Why pc_disc_init skipped a disc image it found, as "<file> <reason>"; "" if none. */
const char* pc_disc_rejected(void);

/* Check path and copy it into rom/ as "Animal Crossing (USA).<ext>", calling progress
 * (may be NULL) between chunks. Returns 1 on success; otherwise 0 with the reason in why. */
int pc_disc_import(const char* path, void (*progress)(void), char* why, int why_size);

#endif /* PC_DISC_H */
