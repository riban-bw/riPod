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

echo "== decoders: MP3, FLAC, Ogg Vorbis, WAV (length, decode, seek, tags)"
make -s -j8 build/test_codec
./build/test_codec "$W/card"

echo "== Wi-Fi: search, click-wheel password, join; Wi-Fi Sync uploads, rescan"
./build/ipodsim "$W/card" wifi.script "$W/wifi" | grep -E "wifi|library|FAIL"
cmp "$W/card/Music/Zed/Art/01 Big Cover.ogg" "$W/card/Music/New Artist/First Album/01 Upload.ogg" && echo "upload identical"
[ ! -e "$W/card/escape.ogg" ] && [ ! -e "$W/card/Music/escape.ogg" ] || { echo "FAIL: escaped upload"; exit 1; }
rm -rf "$W/card/Music/New Artist" "$W/card/Music/Loose.ogg"

echo "== Media Servers (DLNA) against fake_dlna.py; Wi-Fi set up from wifi.txt"
S="$W/server"
rm -rf "$S" && mkdir -p "$S/Formats & Friends" "$S/Hits"
cp "$W/card/Music/Formats/Mixed/"* "$S/Formats & Friends/"
cp "$W/card/Music/The Beatles/Abbey Road/01 Come Together.ogg" "$S/Formats & Friends/04 Come Together.ogg"
head -c 2000 /dev/urandom > "$S/Formats & Friends/cover.jpg"     # not audio: hidden
cp "$W/card/Music/Many/Hits/"*.ogg "$S/Hits/"
HP=$((20000 + RANDOM % 20000)); UP=$((HP + 1))
python3 fake_dlna.py "$S" $HP $UP > "$W/dlna_server.log" &
SRV=$!
trap 'kill $SRV 2>/dev/null' EXIT
sleep 0.5
cp "$W/card/.ripod/settings.bin" "$W/settings.keep"
printf 'Cafe Free\n' > "$W/card/wifi.txt"
SIM_SSDP=127.0.0.1:$UP ./build/ipodsim "$W/card" dlna.script "$W/dlna" | grep -E "wifi|ssdp|produced|FAIL"
kill $SRV; trap - EXIT
rm "$W/card/wifi.txt"
cp "$W/settings.keep" "$W/card/.ripod/settings.bin"          # Wi-Fi off again
for want in "Browse 'Hits' from 7: 7 of 14" "GET redirect" "Lossless.flac from [1-9]"; do
  grep -q "$want" "$W/dlna_server.log" || { echo "FAIL: server never saw: $want"; exit 1; }
done
echo "paged browse, redirect and byte-range seek seen by the server"

echo "== firmware update over Wi-Fi: refusals, install, keep the previous, switch back"
read CRC CRC_BASE < <(../tools/make_test_uf2.py "$W/card/fw")
cp "$W/card/.ripod/settings.bin" "$W/settings.keep"
printf 'Cafe Free\n' > "$W/card/wifi.txt"
export SIM_FLASH="$W/flash.bin"
rm -f "$SIM_FLASH"
printf 'wait 3500\nshot after\n' > "$W/after.script"
fwrun() {   # <name> <script> [env...]: run, keep the log, fail on FAIL
    local name=$1 script=$2; shift 2
    env "$@" ./build/ipodsim "$W/card" "$script" "$W/$name" > "$W/$name.log" || { cat "$W/$name.log"; exit 1; }
    grep -E "PUT /firmware|firmware:" "$W/$name.log" | sed "s/^/  $name: /"
    if grep -q FAIL "$W/$name.log"; then cat "$W/$name.log"; exit 1; fi
}
want() { grep -q "$2" "$W/$1.log" || { echo "FAIL: $1: no '$2'"; exit 1; }; }
# 9.9.9 into B (after refusals and a cancel), then restart: nothing to keep yet.
fwrun fwup fwup.script
want fwup "partition B, .* crc32 $CRC"
[ -e "$W/card/.ripod/update.txt" ] && [ ! -e "$W/card/.ripod/update.uf2" ] || { echo "FAIL: update files"; exit 1; }
fwrun fw_r1 "$W/after.script"
want fw_r1 "started from partition B (flash update"
[ ! -e "$W/card/.ripod/update.txt" ] || { echo "FAIL: marker kept after the restart"; exit 1; }
# 1.0.0 into A, restart: 9.9.9 in B is kept as the previous firmware.
cp "$W/card/fw/base.uf2" "$W/card/fw/next.uf2"
fwrun fw_base fwnext.script
want fw_base "partition A, .* crc32 $CRC_BASE"
fwrun fw_r2 "$W/after.script"
want fw_r2 "previous image 9.9.9 retired"
# Settings > Previous Firmware: back to B, byte for byte; 1.0.0 is kept.
fwrun fw_prev fwprev.script
want fw_prev "previous image 9.9.9 restored"
want fw_prev "partition B, .* crc32 $CRC"
fwrun fw_r3 "$W/after.script"
want fw_r3 "previous image 1.0.0 retired"
# ...and forward again.
fwrun fw_prev2 fwprev.script
want fw_prev2 "partition A, .* crc32 $CRC_BASE"
fwrun fw_r4 "$W/after.script"
want fw_r4 "previous image 9.9.9 retired"
# An update that never starts: the bootrom stays on A, "Not updated".
cp "$W/card/fw/good.uf2" "$W/card/fw/next.uf2"
fwrun fw_bad fwnext.script
fwrun fw_r5 "$W/after.script" SIM_TRIAL_FAIL=1
want fw_r5 "the new image didn't start"
# A board without the partition table refuses firmware.
printf 'wait 1500\nscroll 3\nclick select\nscroll 7\nclick select\nscroll 1\nclick select\nput fw/good.uf2 /firmware 400\n' > "$W/nopt.script"
fwrun nopt "$W/nopt.script" SIM_NO_PT=1
want nopt "Load pt.uf2"
unset SIM_FLASH
rm -rf "$W/card/wifi.txt" "$W/card/fw" "$W/flash.bin"
cp "$W/settings.keep" "$W/card/.ripod/settings.bin"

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
