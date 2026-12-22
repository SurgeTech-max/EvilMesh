#!/bin/bash
# Cross-checks NightGlass's private-message crypto against Python's cryptography package (test-only; not in the
# firmware). Usage: tools/meshtastic/pki_check/run.sh [rounds]
set -e
cd "$(dirname "$0")/../../.."
mkdir -p ${MT_TEST_OUT:-/tmp/evil_mt_tests}/pki_check
g++ -O2 -std=c++17 -Wall -Wextra -fsanitize=address,undefined -Isrc/modules/mesh/meshtastic/core tools/meshtastic/pki_check/driver.cpp src/modules/mesh/meshtastic/core/x25519.cpp src/modules/mesh/meshtastic/core/scratch.cpp \
    src/modules/mesh/meshtastic/core/aesccm.cpp src/modules/mesh/meshtastic/core/aes.cpp src/modules/mesh/meshtastic/core/sha256.cpp src/modules/mesh/meshtastic/core/mtpki.cpp src/modules/mesh/meshtastic/core/ed25519.cpp -o ${MT_TEST_OUT:-/tmp/evil_mt_tests}/pki_check/driver
${PYTHON:-python3} tools/meshtastic/pki_check/check.py ${MT_TEST_OUT:-/tmp/evil_mt_tests}/pki_check/driver "${1:-300}"
