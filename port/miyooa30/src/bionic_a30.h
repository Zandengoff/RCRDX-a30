/* bionic_a30.h -- bionic (armeabi-v7a) type layouts used by bionic_a30.c.
 *
 * The A30 host is 32-bit ARM glibc.  The engine was built for Android and
 * passes bionic's structs across the libc boundary.  These are the exact
 * layouts the engine sees, pinned with static assertions.  The public shim
 * entry points themselves are declared in a30.h.
 */
#ifndef A30_BIONIC_A30_H
#define A30_BIONIC_A30_H

#include <stddef.h>
#include <stdint.h>

/* bionic's 32-bit FILE is 84 bytes; __sF[0..2] are stdin/stdout/stderr. */
#define RCR_BIONIC_FILE_SIZE 84

/* ARM __STAT64_BODY: 104 bytes.  st_blocks is 8-byte aligned, so blksize at
 * 56 is followed by four bytes of padding and the three timespecs land at
 * 72/80/88. */
typedef struct {
  uint64_t st_dev;
  uint8_t __pad0[4];
  uint32_t __st_ino;
  uint32_t st_mode;
  uint32_t st_nlink;
  uint32_t st_uid;
  uint32_t st_gid;
  uint64_t st_rdev;
  uint8_t __pad3[4];
  int64_t st_size;
  uint32_t st_blksize;
  uint32_t __pad4;
  uint64_t st_blocks;
  struct {
    int32_t tv_sec;
    int32_t tv_nsec;
  } st_atim, st_mtim, st_ctim;
  uint64_t st_ino;
} rcr_b_stat;

_Static_assert(sizeof(rcr_b_stat) == 104, "bionic struct stat is 104 bytes");
_Static_assert(offsetof(rcr_b_stat, st_mode) == 16, "bionic st_mode offset");
_Static_assert(offsetof(rcr_b_stat, st_nlink) == 20, "bionic st_nlink offset");
_Static_assert(offsetof(rcr_b_stat, st_uid) == 24, "bionic st_uid offset");
_Static_assert(offsetof(rcr_b_stat, st_gid) == 28, "bionic st_gid offset");
_Static_assert(offsetof(rcr_b_stat, st_size) == 48, "bionic st_size offset");
_Static_assert(offsetof(rcr_b_stat, st_blksize) == 56, "bionic st_blksize offset");
_Static_assert(offsetof(rcr_b_stat, st_blocks) == 64, "bionic st_blocks offset");
_Static_assert(offsetof(rcr_b_stat, st_atim) == 72, "bionic st_atim offset");
_Static_assert(offsetof(rcr_b_stat, st_mtim) == 80, "bionic st_mtim offset");
_Static_assert(offsetof(rcr_b_stat, st_ctim) == 88, "bionic st_ctim offset");
_Static_assert(offsetof(rcr_b_stat, st_ino) == 96, "bionic st_ino offset");

/* bionic's 32-bit struct dirent: 280 bytes (padded past d_name). */
typedef struct {
  uint64_t d_ino;
  int64_t d_off;
  unsigned short d_reclen;
  unsigned char d_type;
  char d_name[256];
} rcr_b_dirent;

_Static_assert(sizeof(rcr_b_dirent) == 280, "bionic struct dirent is 280 bytes");
_Static_assert(offsetof(rcr_b_dirent, d_name) == 19, "bionic d_name offset");

/* bionic's struct timespec on 32-bit ARM: two 32-bit words. */
typedef struct {
  int32_t tv_sec;
  int32_t tv_nsec;
} rcr_b_timespec;

_Static_assert(sizeof(rcr_b_timespec) == 8, "bionic timespec is 8 bytes");

/* dcr_path.h declares this too; repeated here so bionic_a30.c needs no extra
 * include order. */
const char *dcr_game_root(void);

#endif /* A30_BIONIC_A30_H */
