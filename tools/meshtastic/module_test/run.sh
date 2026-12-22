#!/bin/bash
# The whole module on the computer (see test.cpp): keys, screens, files, a second node in place of the radio.
set -e
cd "$(dirname "$0")/../../.."
OUT="${MT_TEST_OUT:-/tmp/evil_mt_tests}/module"; M=src/modules/mesh/meshtastic; T=tools/meshtastic/module_test
mkdir -p "$OUT/card"
g++ -std=c++20 -O1 -g -Wall -Wextra -Wno-unused-function -fsanitize=address,undefined -I$T/shim -I$M -I$M/core \
    $T/test.cpp $M/meshtastic.cpp $M/meshnode.cpp $M/meshservice.cpp $M/core/*.cpp -o "$OUT/test"
"$OUT/test" "$OUT/card"
