/* Third-party decoder implementations, compiled once here (warnings off:
 * not our code). minimp3: CC0. dr_flac: public domain or MIT-0. */
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3            /* layer III only: smaller */
#include "minimp3.h"

#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO            /* streams come through our callbacks */
#define DR_FLAC_NO_OGG
#define DR_FLAC_NO_WCHAR
#include "dr_flac.h"
