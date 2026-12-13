#!/usr/bin/env bash
# Fetch third-party sources into firmware/third_party.
#   Tremor (integer Ogg Vorbis decoder, BSD-3)  - xiph.org, "lowmem" branch
#   FatFs R0.15a (FAT/exFAT filesystem, BSD-1)   - elm-chan.org
#   minimp3 (MP3 decoder, CC0)                    - github.com/lieff/minimp3
#   dr_flac (FLAC decoder, public domain/MIT-0)   - github.com/mackron/dr_libs
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p third_party
cd third_party

# retry <cleanup_path> <command...>: up to 5 tries, 15 s apart, removing
# whatever a failed try left behind (servers such as gitlab.xiph.org are
# sometimes briefly down).
retry() {
  local clean=$1; shift
  for i in 1 2 3 4 5; do
    "$@" && return 0
    rm -rf "$clean"
    [ "$i" = 5 ] && break
    echo "retrying in 15 s ($i/5): $*" >&2
    sleep 15
  done
  echo "failed: $*" >&2
  return 1
}

TREMOR_REV=89a7534bf2e70112e0354452b17a78675ca92dbf   # lowmem branch
if [ ! -d tremor ]; then
  retry tremor git clone -q -b lowmem https://gitlab.xiph.org/xiph/tremor.git tremor
  git -C tremor checkout -q "$TREMOR_REV"
fi

MINIMP3_REV=48e3a085f0e1a99446b34614e1e7f17f09dc2e82
if [ ! -f minimp3/minimp3.h ]; then
  mkdir -p minimp3
  retry minimp3/minimp3.h curl -sSfL -o minimp3/minimp3.h "https://raw.githubusercontent.com/lieff/minimp3/$MINIMP3_REV/minimp3.h"
fi

DRLIBS_REV=dfbebc36e7a17a0f9511798c1bd77d96f0e74413
if [ ! -f dr_libs/dr_flac.h ]; then
  mkdir -p dr_libs
  retry dr_libs/dr_flac.h curl -sSfL -o dr_libs/dr_flac.h "https://raw.githubusercontent.com/mackron/dr_libs/$DRLIBS_REV/dr_flac.h"
fi

if [ ! -d fatfs ]; then
  retry ff15a.zip curl -sSfL -o ff15a.zip https://elm-chan.org/fsw/ff/arc/ff15a.zip
  mkdir -p fatfs && (cd fatfs && unzip -q ../ff15a.zip) && rm ff15a.zip
fi
# FatFs configuration for this project: long UTF-8 file names, exFAT (64 GB
# SDXC cards ship exFAT-formatted), thread-safe across both RP2350 cores.
FFCONF=fatfs/source/ffconf.h
if ! grep -q "by scripts/fetch_deps.sh" "$FFCONF"; then
  sed -i \
    -e 's/^#define FF_USE_LFN\t\t0/#define FF_USE_LFN\t\t3/' \
    -e 's/^#define FF_LFN_UNICODE\t0/#define FF_LFN_UNICODE\t2/' \
    -e 's/^#define FF_CODE_PAGE\t932/#define FF_CODE_PAGE\t437/' \
    -e 's/^#define FF_FS_EXFAT\t\t0/#define FF_FS_EXFAT\t\t1/' \
    -e 's/^#define FF_FS_NORTC\t\t0/#define FF_FS_NORTC\t\t1/' \
    -e 's/^#define FF_FS_REENTRANT\t0/#define FF_FS_REENTRANT\t1/' \
    "$FFCONF"
  echo "/* patched for riPod by scripts/fetch_deps.sh */" >> "$FFCONF"
fi
echo "third_party ready: $(ls)"
