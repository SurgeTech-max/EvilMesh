#!/bin/bash
# Every computer-side check of NightSignal, to run before a release (the firmware: tools/build.sh cardputer).
#   tools/check_all.sh          on this computer, broken copies included
#   tools/check_all.sh linux    the same in a Linux container (Docker), and the module test with a second compiler, clang
# The compilers do not find the same faults: gcc 14 on Linux found one in 1.3.1 that macOS and gcc 13 let pass.
# RADIOLIB: RadioLib's folder. MT_PB: Meshtastic's compiled classes for the phone check (tools/meshtastic/run_all.sh).
cd "$(dirname "$0")/.."
R="${RADIOLIB:-$HOME/.arduino15/user/libraries/RadioLib}"
[ -f "$R/src/RadioLib.h" ] || { echo "RadioLib not found in $R (set RADIOLIB)"; exit 1; }
if [ "$1" = linux ]; then
    docker info > /dev/null 2>&1 || { echo "linux: the Docker engine is not running (colima start)"; exit 1; }
    docker build -q -t evilmesh-linux tools/linux > /dev/null || { echo "linux: the image did not build"; exit 1; }
    PB=(); [ -n "$MT_PB" ] && PB=(-v "$MT_PB":/pb:ro -e MT_PB=/pb)
    exec docker run --rm --cpus "${CHECK_CPUS:-3}" -v "$PWD":/src:ro -v "$R":/radiolib:ro "${PB[@]}" -e MT_JOBS -e RADIOLIB=/radiolib \
        -e PYTHON=/opt/venv/bin/python evilmesh-linux bash /src/tools/check_all.sh inside
fi
bad=0
[ "$1" = inside ] && export MT_JOBS="${MT_JOBS:-2}"      # (a compiler takes 0.3 GB, and Docker's machine may have 3 in all)
export RADIOLIB="$R" MT_TEST_OUT="${MT_TEST_OUT:-/tmp/evil_mt_tests}"
echo "on $(uname -sm), $(g++ --version | head -1)"
bash tools/meshtastic/run_all.sh mutate || bad=1
if [ "$1" = inside ]; then
    CXX=clang++ MT_TEST_OUT=/tmp/clang bash tools/meshtastic/module_test/run.sh > /tmp/clang.log 2>&1 && r=passed || { r=FAILED; bad=1; }
    echo "module_test with $(clang++ --version | head -1): $r"
fi
# (a finding of the sanitizer counts even where the test went on after it)
grep -lE "runtime error" "$MT_TEST_OUT"/*.log /tmp/clang.log 2>/dev/null && bad=1
if [ $bad != 0 ]; then
    grep -hE '^FAIL|runtime error|ERROR|error:|Killed|not caught|SURVIVED' "$MT_TEST_OUT"/*.log /tmp/clang.log 2>/dev/null | cut -c1-200 | head -40
    grep -qhE 'Killed' "$MT_TEST_OUT"/*.log /tmp/clang.log 2>/dev/null && echo "(Killed: out of memory, not a failed check. Free some, or MT_JOBS=1)"
    echo "SOME CHECKS FAILED"; exit 1
fi
echo "ALL CHECKS PASSED"
