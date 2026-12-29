#ifndef RCR_ZIP_H
#define RCR_ZIP_H
#include <stddef.h>
#include <stdint.h>

typedef void (*rcr_zip_progress)(unsigned long long done,
                                 unsigned long long total,
                                 const char *name, void *user);

/* Extract every file from a ZIP (the game OBB) into dest.  max_entries > 0
 * stops early (used by tests).  Returns 0 on success. */
int rcr_zip_extract(const char *zip_path, const char *dest,
                    rcr_zip_progress progress, void *user, int max_entries);

/* Read one named entry fully into memory (for setup artwork). */
uint8_t *rcr_zip_read(const char *zip_path, const char *entry, size_t *size);

#endif
