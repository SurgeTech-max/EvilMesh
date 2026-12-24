#!/bin/bash
# The whole module on the computer: test.cpp (keys, screens, files, a second node in place of the radio) and boot_test.cpp
# (its start, with the real radio code and RadioLib on a simulated chip that does not behave). RADIOLIB: RadioLib's folder.
cd "$(dirname "$0")/../../.."
OUT="${MT_TEST_OUT:-/tmp/evil_mt_tests}/module"; M=src/modules/mesh/meshtastic; T=tools/meshtastic/module_test
RADIOLIB="${RADIOLIB:-$HOME/.arduino15/user/libraries/RadioLib}"; R="$RADIOLIB/src"
[ -f "$R/RadioLib.h" ] || { echo "RadioLib not found in $RADIOLIB (set RADIOLIB)"; exit 1; }
rm -rf "$OUT/o"; mkdir -p "$OUT/card" "$OUT/o"
# RadioLib as the firmware is built with it: with the patch of tools/build.sh, on a copy (the folder given stays as it is)
cp "$R/Module.cpp" "$OUT/o/Module.cpp"
grep -q 'evil: null source' "$OUT/o/Module.cpp" || patch -s "$OUT/o/Module.cpp" < patches/radiolib-null-source.patch || exit 1
sed -n '/^static const char\* kCfgPath/,/^}  \/\/ namespace evil/p' src/core/storage.cpp | sed '$d' > "$OUT/o/cfg.inc"   # (host.h)
grep -q cfgSetInt "$OUT/o/cfg.inc" || { echo "the settings' code was not found in src/core/storage.cpp"; exit 1; }
export OUT R CC="${CXX:-g++} -std=c++20 -O1 -g -Wall -Wextra -Wno-unused-function -Wno-unused-variable -fsanitize=address,undefined -fno-sanitize-recover=undefined -DARDUINO=10800 -DRADIOLIB_CUSTOM_ARDUINO -I$T/shim -I$M -I$M/core -I$OUT/o"
one() { local w=; case "$1" in "$R"/*|"$OUT"/*) w=-w;; esac; $CC $w -isystem "$R" -c "$1" -o "$OUT/o/$(basename "$1" .cpp).o"; }
export -f one
printf '%s\0' $T/*.cpp $M/*.cpp $M/core/*.cpp "$OUT/o/Module.cpp" "$R"/Hal.cpp "$R"/hal/Arduino/ArduinoHal.cpp "$R"/utils/*.cpp \
    "$R"/protocols/PhysicalLayer/PhysicalLayer.cpp "$R"/modules/SX126x/*.cpp | xargs -0 -n 1 -P "${MT_JOBS:-4}" bash -c 'one "$0"' || exit 1
ours="$OUT/o/meshtastic.o $OUT/o/meshnode.o $OUT/o/meshservice.o $OUT/o/meshsound.o"
for f in $M/core/*.cpp; do ours="$ours $OUT/o/$(basename "$f" .cpp).o"; done
chip="$OUT/o/meshradio.o $OUT/o/PhysicalLayer.o $OUT/o/ArduinoHal.o $OUT/o/Module.o $OUT/o/Hal.o"
for f in "$R"/utils/*.cpp "$R"/modules/SX126x/*.cpp; do chip="$chip $OUT/o/$(basename "$f" .cpp).o"; done
$CC "$OUT/o/test.o" $ours -o "$OUT/test" || exit 1
$CC "$OUT/o/boot_test.o" $ours $chip -o "$OUT/boot_test" || exit 1
$CC "$OUT/o/remote_test.o" -o "$OUT/remote_test" || exit 1
bad=0; pids=""
"$OUT/remote_test" & pids="$!"
"$OUT/test" "$OUT/card" & pids="$pids $!"
for s in good slow stuck silent midway aftertx diesup slowcard longturn leave bigfiles locked handoff handoffcard bounce hangstop hanggps hangback hangbeep txlog logfull wedge wedgelast wedgesilent refuses deaf brownout; do mkdir -p "$OUT/card_$s"; "$OUT/boot_test" "$OUT/card_$s" $s & pids="$pids $!"; done
for p in $pids; do wait $p || bad=1; done
exit $bad
