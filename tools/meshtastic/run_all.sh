#!/bin/bash
# The ported core's computer-side tests, all at once (under a minute). Needs g++, and Python with
#   pip install cryptography protobuf grpcio-tools
# and, for the phone check, Meshtastic's compiled classes (see mt_phone_check/session.py) in $MT_PB; without them that
# check is skipped, and said so. PYTHON: the Python to use. Exit status 1 if anything failed.
cd "$(dirname "$0")/../.."
export MT_TEST_OUT="${MT_TEST_OUT:-/tmp/evil_mt_tests}" PYTHON="${PYTHON:-python3}"
mkdir -p "$MT_TEST_OUT"; rm -f "$MT_TEST_OUT"/*.status
T=tools/meshtastic
t() { local n=$1; shift; ( s=$SECONDS; "$@" > "$MT_TEST_OUT/$n.log" 2>&1; echo "$? $((SECONDS - s))" > "$MT_TEST_OUT/$n.status" ) & }
t crosscheck $PYTHON $T/crosscheck.py
t module_test bash $T/module_test/run.sh
t pki_check bash $T/pki_check/run.sh 300
[ -n "$MT_PB" ] && t phone_check sh $T/mt_phone_check/run.sh "$MT_PB"
# the 8 runs of each layout in two halves (seeds 1-4 and 5-8), each with a folder of its own
t relay_stress_1 env MT_TEST_OUT="$MT_TEST_OUT/a" sh $T/mt_relay_stress.sh 4 1
t relay_stress_2 env MT_TEST_OUT="$MT_TEST_OUT/b" sh $T/mt_relay_stress.sh 4 5
t dm_model env ONLY_NEW=1 bash $T/mt_dm_model.sh 100 1
[ "$1" = mutate ] && t relay_mutants sh $T/mt_relay_stress.sh mutate      # (four broken copies at a time: slower)
wait
bad=0
for f in "$MT_TEST_OUT"/*.status; do
    n=$(basename "$f" .status); read -r st secs < "$f"
    [ "$st" = 0 ] && r=passed || { r="FAILED (see $MT_TEST_OUT/$n.log)"; bad=1; }
    echo "$n: $r, $secs s"
done
[ -z "$MT_PB" ] && echo "phone_check: SKIPPED (MT_PB not set)"
exit $bad
