#!/usr/bin/env bash
# Builds the simulator variants and runs the scripted checks.
#   ./run_tests.sh [work_dir]
set -euo pipefail
cd "$(dirname "$0")"
W=${1:-$(mktemp -d)}
mkdir -p "$W"
make -s -j8 && make -s -j8 fatsim && make -s -j8 LCD=HD66753
../tools/make_test_card.sh "$W/card" >/dev/null

echo "== UI walkthrough (TFT, POSIX files)"
./build-ST7789/ipodsim "$W/card" demo.script "$W/tft" | grep -E "produced|FAIL"
cp -r "$W/card/.ribanpod" "$W/db_ref"

echo "== full library playback"
./build-ST7789/ipodsim "$W/card" playall.script "$W/all" | grep -E "produced|FAIL"

echo "== sleep / wake / resume"
./build-ST7789/ipodsim "$W/card" sleep.script "$W/sleep" | grep -E "power off|FAIL"

echo "== splash screen from splash.txt (startup and wake)"
printf 'Test Splash\r\nline two\r\n' > "$W/card/splash.txt"
rm -rf "$W/splash"
./build-ST7789/ipodsim "$W/card" sleep.script "$W/splash" >/dev/null
rm "$W/card/splash.txt"
n=$(ls "$W/splash"/splash_*.ppm | wc -l)
[ "$n" -eq 2 ] && echo "2 splash screens" || { echo "FAIL: $n splash screens"; exit 1; }

echo "== Bluetooth menu (simulated headsets)"
./build-ST7789/ipodsim "$W/card" bt.script "$W/bt" | grep -E "bluetooth|FAIL"
echo "== AVRCP: headset buttons, absolute volume, track info"
./build-ST7789/ipodsim "$W/card" avrcp.script "$W/avrcp" | grep -E "headset (volume|play)|audio produced|FAIL"

echo "== external merge sort with 4-record runs == in-RAM sort"
make -s clean >/dev/null; make -s -j8 EXTRA=-DLIB_SORT_CHUNK=4
rm -rf "$W/card/.ribanpod"
printf 'wait 100\n' > "$W/scan.script"
./build-ST7789/ipodsim "$W/card" "$W/scan.script" "$W/scan" >/dev/null
for f in "$W"/db_ref/*.bin; do cmp "$f" "$W/card/.ribanpod/$(basename "$f")"; done && echo "databases identical"
make -s clean >/dev/null; make -s -j8 && make -s -j8 fatsim && make -s -j8 LCD=HD66753

echo "== exFAT and FAT32 images through FatFs"
rm -rf "$W/card/.ribanpod"
for fs in exfat fat32; do
  ./build-ST7789-fatfs/mkimage "$W/$fs.img" 64 "$W/card" $([ $fs = fat32 ] && echo fat32)
  ./build-ST7789-fatfs/ipodsim "$W/$fs.img" playall.script "$W/$fs" | grep -E "produced|FAIL"
done

echo "== original-LCD build (160x128, 4 grays)"
./build-HD66753/ipodsim "$W/card" demo.script "$W/mono" | grep -E "produced|FAIL"
echo "screenshots: $W/tft/*.ppm $W/mono/*.ppm"
