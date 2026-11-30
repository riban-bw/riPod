#!/usr/bin/env bash
# Fetch third-party sources into firmware/third_party.
#   Tremor (integer Ogg Vorbis decoder, BSD-3)  - xiph.org, "lowmem" branch
#   FatFs R0.15a (FAT/exFAT filesystem, BSD-1)   - elm-chan.org
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p third_party
cd third_party

TREMOR_REV=89a7534bf2e70112e0354452b17a78675ca92dbf   # lowmem branch
if [ ! -d tremor ]; then
  git clone -q -b lowmem https://gitlab.xiph.org/xiph/tremor.git tremor
  git -C tremor checkout -q "$TREMOR_REV"
fi

if [ ! -d fatfs ]; then
  curl -sSL -o ff15a.zip https://elm-chan.org/fsw/ff/arc/ff15a.zip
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
  echo "/* patched for iPod Click Wheel Micro by scripts/fetch_deps.sh */" >> "$FFCONF"
fi
echo "third_party ready: $(ls)"
