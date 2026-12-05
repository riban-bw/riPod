#!/usr/bin/env bash
# Builds the simulator variants and runs the scripted checks.
#   ./run_tests.sh [work_dir]
set -euo pipefail
cd "$(dirname "$0")"
W=${1:-$(mktemp -d)}
mkdir -p "$W"
make -s -j8 && make -s -j8 fatsim
../tools/make_test_card.sh "$W/card" >/dev/null

echo "== UI walkthrough (TFT, POSIX files)"
./build/ipodsim "$W/card" demo.script "$W/tft" | grep -E "produced|FAIL"
cp -r "$W/card/.ripod" "$W/db_ref"

echo "== full library playback"
./build/ipodsim "$W/card" playall.script "$W/all" | grep -E "produced|FAIL"

echo "== sleep / wake / resume"
./build/ipodsim "$W/card" sleep.script "$W/sleep" | grep -E "power off|FAIL"

echo "== splash screen from splash.txt (startup and wake)"
printf 'Test Splash\r\nline two\r\n' > "$W/card/splash.txt"
rm -rf "$W/splash"
./build/ipodsim "$W/card" sleep.script "$W/splash" >/dev/null
rm "$W/card/splash.txt"
n=$(ls "$W/splash"/splash_*.ppm | wc -l)
[ "$n" -eq 2 ] && echo "2 splash screens" || { echo "FAIL: $n splash screens"; exit 1; }

echo "== firmware update: menu, cancel, computer, picotool"
./build/ipodsim "$W/card" fw.script "$W/fw" | grep -E "reboot|FAIL"

echo "== Bluetooth menu (simulated headsets)"
./build/ipodsim "$W/card" bt.script "$W/bt" | grep -E "bluetooth|FAIL"
echo "== AVRCP: headset buttons, absolute volume, track info"
./build/ipodsim "$W/card" avrcp.script "$W/avrcp" | grep -E "headset (volume|play)|audio produced|FAIL"

echo "== Wi-Fi Sync: join, upload, unsafe names refused, rescan"
printf 'Test Network\r\nsecret\r\n' > "$W/card/wifi.txt"
./build/ipodsim "$W/card" wifi.script "$W/wifi" | grep -E "wifi|library|FAIL"
cmp "$W/card/Music/Zed/Art/01 Big Cover.ogg" "$W/card/Music/New Artist/First Album/01 Upload.ogg" && echo "upload identical"
[ ! -e "$W/card/escape.ogg" ] && [ ! -e "$W/card/Music/escape.ogg" ] || { echo "FAIL: escaped upload"; exit 1; }
rm -rf "$W/card/wifi.txt" "$W/card/Music/New Artist" "$W/card/Music/Loose.ogg"

echo "== external merge sort with 4-record runs == in-RAM sort"
make -s clean >/dev/null; make -s -j8 EXTRA=-DLIB_SORT_CHUNK=4
rm -rf "$W/card/.ripod"
printf 'wait 100\n' > "$W/scan.script"
./build/ipodsim "$W/card" "$W/scan.script" "$W/scan" >/dev/null
for f in "$W"/db_ref/*.bin; do cmp "$f" "$W/card/.ripod/$(basename "$f")"; done && echo "databases identical"
make -s clean >/dev/null; make -s -j8 && make -s -j8 fatsim

echo "== exFAT and FAT32 images through FatFs"
rm -rf "$W/card/.ripod"
for fs in exfat fat32; do
  ./build-fatfs/mkimage "$W/$fs.img" 64 "$W/card" $([ $fs = fat32 ] && echo fat32)
  ./build-fatfs/ipodsim "$W/$fs.img" playall.script "$W/$fs" | grep -E "produced|FAIL"
done
echo "screenshots: $W/tft/*.ppm"
