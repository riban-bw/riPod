/* FatFs OS glue for FreeRTOS: heap for LFN buffers and per-volume mutexes
 * shared by both cores. (Replaces third_party/fatfs/source/ffsystem.c.) */
#include <stdlib.h>
#include "ff.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

void *ff_memalloc(UINT msize) { return malloc(msize); }
void  ff_memfree(void *p)     { free(p); }

#if FF_FS_REENTRANT
static SemaphoreHandle_t mtx[FF_VOLUMES + 1];

/* Mutexes are kept across unmount/remount (disk mode), as on the RP2350. */
int  ff_mutex_create(int vol) { if (!mtx[vol]) mtx[vol] = xSemaphoreCreateMutex(); return mtx[vol] != NULL; }
void ff_mutex_delete(int vol) { (void)vol; }
int  ff_mutex_take(int vol)   { return xSemaphoreTake(mtx[vol], pdMS_TO_TICKS(FF_FS_TIMEOUT)) == pdTRUE; }
void ff_mutex_give(int vol)   { xSemaphoreGive(mtx[vol]); }
#endif
