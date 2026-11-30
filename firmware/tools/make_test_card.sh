#!/usr/bin/env bash
# Generates a small test "SD card" directory of Ogg Vorbis / WAV files that
# exercises the tag parser: tagged, untagged (folder fallback), mono,
# 48 kHz, compilation (Various Artists), 80 KB embedded cover art, WAV.
# Requires: sox, oggenc (vorbis-tools).
set -euo pipefail
C=${1:?usage: make_test_card.sh <out_dir>}
rm -rf "$C"; mkdir -p "$C/Music"
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT

mk() { # path artist album title track genre freq secs [rate] [channels] [extra oggenc args...]
  local p="$C/Music/$1"; mkdir -p "$(dirname "$p")"
  sox -n -r "${9:-44100}" -c "${10:-2}" -b 16 "$TMP/t.wav" synth "$8" sine "$7" vol 0.3
  oggenc -Q -q 3 ${2:+-a "$2"} ${3:+-l "$3"} ${4:+-t "$4"} ${5:+-N "$5"} ${6:+-G "$6"} "${@:11}" -o "$p" "$TMP/t.wav"
}
mk "The Beatles/Abbey Road/01 Come Together.ogg" "The Beatles" "Abbey Road" "Come Together" 1 Rock 440 4
mk "The Beatles/Abbey Road/02 Something.ogg" "The Beatles" "Abbey Road" "Something" 2 Rock 494 4
mk "The Beatles/Help!/01 Help!.ogg" "The Beatles" "Help!" "Help!" 1 Rock 523 3
mk "Björk/Homogenic/01 Hunter.ogg" "Björk" "Homogenic" "Hunter" 1 Electronic 330 3 48000
mk "Miles Davis/Kind of Blue/01 So What.ogg" "Miles Davis" "Kind of Blue" "So What" 1 Jazz 262 3 44100 1
mk "Miles Davis/Kind of Blue/02 Freddie Freeloader.ogg" "Miles Davis" "Kind of Blue" "Freddie Freeloader" 2 Jazz 294 3
mk "Compilation/Now 99/01 A.ogg" "Artist One" "Now 99" "Track A" 1 Pop 600 2
mk "Compilation/Now 99/02 B.ogg" "Artist Two" "Now 99" "Track B with a very long title that should be truncated nicely" 2 Pop 620 2
mk "Untagged Artist/Untagged Album/03 - Folder Named Song.ogg" "" "" "" "" "" 700 2
mk "Zed/Art/01 Big Cover.ogg" Zed Art "Big Cover" 1 Ambient 350 2 44100 2 \
   -c "METADATA_BLOCK_PICTURE=$(head -c 80000 /dev/urandom | base64 -w0)"
mkdir -p "$C/Music/Wav Band/Raw"
sox -n -r 44100 -c 2 -b 16 "$C/Music/Wav Band/Raw/01 Raw Wave.wav" synth 2 sine 800 vol 0.3
for i in $(seq 1 14); do
  mk "Many/Hits/$(printf %02d "$i") Hit $i.ogg" Many Hits "Hit number $i" "$i" Pop $((300 + i * 20)) 1
done
echo "test card: $(find "$C" -type f | wc -l) files in $C"
