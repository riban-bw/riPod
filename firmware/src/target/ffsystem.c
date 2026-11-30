/* FatFs OS glue: heap for LFN buffers and per-volume mutexes shared by
 * both RP2350 cores. (Replaces third_party/fatfs/source/ffsystem.c.) */
#include <stdlib.h>
#include "ff.h"

void *ff_memalloc(UINT msize) { return malloc(msize); }
void  ff_memfree(void *p)     { free(p); }

#if FF_FS_REENTRANT
#ifdef FATFS_HOST_TEST
int  ff_mutex_create(int vol) { (void)vol; return 1; }
void ff_mutex_delete(int vol) { (void)vol; }
int  ff_mutex_take(int vol)   { (void)vol; return 1; }
void ff_mutex_give(int vol)   { (void)vol; }
#else
#include "pico/mutex.h"
static mutex_t mtx[FF_VOLUMES + 1];

int  ff_mutex_create(int vol) { if (!mutex_is_initialized(&mtx[vol])) mutex_init(&mtx[vol]); return 1; }
void ff_mutex_delete(int vol) { (void)vol; }
int  ff_mutex_take(int vol)   { return mutex_enter_timeout_ms(&mtx[vol], FF_FS_TIMEOUT); }
void ff_mutex_give(int vol)   { mutex_exit(&mtx[vol]); }
#endif
#endif
