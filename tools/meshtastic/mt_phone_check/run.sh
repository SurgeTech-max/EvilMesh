#!/bin/sh
# Builds the harness (with the memory checkers) and runs session.py against it. $1: the compiled Meshtastic classes.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
L="$HERE/../../../src/modules/mesh/meshtastic/core"
mkdir -p "${MT_TEST_OUT:-/tmp/evil_mt_tests}"
g++ -std=c++17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -I"$L" "$HERE/harness.cpp" \
    "$L/mtphone.cpp" "$L/mtmesh.cpp" "$L/mtstore.cpp" "$L/mtnode.cpp" "$L/pb.cpp" "$L/aes.cpp" \
    "$L/mtpki.cpp" "$L/mtchan.cpp" "$L/mtradio.cpp" "$L/mttele.cpp" "$L/x25519.cpp" "$L/scratch.cpp" "$L/ed25519.cpp" "$L/aesccm.cpp" "$L/sha256.cpp" "$L/quicktext.cpp" "$L/mtmqtt.cpp" -o "${MT_TEST_OUT:-/tmp/evil_mt_tests}/mt_harness"
${PYTHON:-python3} "$HERE/session.py" "${1:-$MT_PB}" "${MT_TEST_OUT:-/tmp/evil_mt_tests}/mt_harness"
