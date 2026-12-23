#!/bin/sh
# Relay stress test (1.44): the real role CLIENT code (src/modules/mesh/meshtastic/core/mtmesh.cpp) of several Cardputers in modelled Meshtastic
# meshes with stock nodes and a hostile one. See the top of tools/meshtastic/mt_relay_stress.cpp for the model and the checks.
#   tools/meshtastic/mt_relay_stress.sh [runs per layout] [first seed]
#   tools/meshtastic/mt_relay_stress.sh mutate      builds five copies of the code broken on purpose (no history, no hop taken off,
#                                        no giving up, no airtime budget, (1.45) signatures judged after passing on,
#                                        (1.45.3) tries going on after the real ack, tries too close together); each
#                                        must fail
# Exit status 1 if any check fails, or (mutate) if a broken copy passes.
set -e
cd "$(dirname "$0")/../.."
export MT_TEST_OUT="${MT_TEST_OUT:-/tmp/evil_mt_tests}"; mkdir -p $MT_TEST_OUT/stress
CXX="g++ -std=gnu++17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all"
SRC="src/modules/mesh/meshtastic/core/aes.cpp src/modules/mesh/meshtastic/core/aesccm.cpp src/modules/mesh/meshtastic/core/sha256.cpp src/modules/mesh/meshtastic/core/mtnode.cpp src/modules/mesh/meshtastic/core/mtchan.cpp src/modules/mesh/meshtastic/core/mtpki.cpp src/modules/mesh/meshtastic/core/mtradio.cpp src/modules/mesh/meshtastic/core/mttele.cpp src/modules/mesh/meshtastic/core/mtphone.cpp src/modules/mesh/meshtastic/core/x25519.cpp src/modules/mesh/meshtastic/core/scratch.cpp src/modules/mesh/meshtastic/core/ed25519.cpp src/modules/mesh/meshtastic/core/pb.cpp src/modules/mesh/meshtastic/core/quicktext.cpp src/modules/mesh/meshtastic/core/mtmqtt.cpp"
MUTANTS="history hop cancel budget verdict acked spacing"
if [ "$1" = "mutate" ] && [ -z "$2" ]; then                 # (1.46) four at a time: they share nothing
    echo $MUTANTS | tr ' ' '\n' | xargs -P "${MT_JOBS:-4}" -I{} tools/meshtastic/mt_relay_stress.sh mutate {}
    exit $?
fi
if [ "$1" = "mutate" ]; then
    bad=0
    for m in $2; do
        d=${MT_TEST_OUT:-/tmp/evil_mt_tests}/stress/mut_$m
        rm -rf $d && mkdir -p $d && cp src/modules/mesh/meshtastic/core/*.h $d/ && cp src/modules/mesh/meshtastic/core/mtmesh.cpp $d/
        case $m in
            history) python3 - "$d/mtmesh.cpp" <<'PY'
import sys; p=sys.argv[1]; s=open(p).read()
a='    MtHist* h = histFind(m, a->from, a->id);\n    if (!h) {                                                // the first copy'
assert s.count(a)==1; s=s.replace(a,'    MtHist* h = nullptr;\n    if (!h) {                                                // the first copy'); open(p,'w').write(s)
PY
            ;;
            hop) python3 - "$d/mtmesh.cpp" <<'PY'
import sys; p=sys.argv[1]; s=open(p).read()
a='    q->hop = (uint8_t)(a->hopLimit - 1);'
assert s.count(a)==1; s=s.replace(a,'    q->hop = (uint8_t)(a->hopLimit);'); open(p,'w').write(s)
PY
            ;;
            cancel) python3 - "$d/mtmesh.cpp" <<'PY'
import sys; p=sys.argv[1]; s=open(p).read()
a='''            q->used = false;
            m->relayCancelled++;
        }
        return;'''
assert s.count(a)==1; s=s.replace(a,'''        }
        return;'''); open(p,'w').write(s)
PY
            ;;
            budget) python3 - "$d/mtmesh.cpp" <<'PY'
import sys; p=sys.argv[1]; s=open(p).read()
a='mtDutyUsedMs(&m->relayAir, nowMs) + air > mtmRelayBudgetMs()'
assert s.count(a)==1; s=s.replace(a,'false'); open(p,'w').write(s)
PY
            ;;
            verdict) python3 - "$d/mtmesh.cpp" <<'PY'
import sys; p=sys.argv[1]; s=open(p).read()
a='''        if (!sigCheck(m, &a, &d, nowMs, &sigOk)) return MTR_REFUSED;   // (1.45) before it is passed on or remembered
'''
b='''        if (!m->mqttIn) relayHeard(m, f, n, &a, snr, nowMs, true);   // (1.44) role CLIENT: passed on? (every copy is looked at)
'''
assert s.count(a)==1 and s.count(b)==1
s=s.replace(a,'').replace(b,b+'''        if (!sigCheck(m, &a, &d, nowMs, &sigOk)) return MTR_REFUSED;
'''); open(p,'w').write(s)
PY
            ;;
            acked) python3 - "$d/mtmesh.cpp" <<'PY'
import sys; p=sys.argv[1]; s=open(p).read()
a='''    if (!implicit) doneAdd(m, t, MTC_DELIVERED);             // (1.45.2) a copy of the ack is then no stray
    t->used = false;'''
assert s.count(a)==1; s=s.replace(a,'''    if (!implicit) doneAdd(m, t, MTC_DELIVERED);             // (1.45.2) a copy of the ack is then no stray
    if (implicit) t->used = false;'''); open(p,'w').write(s)
PY
            ;;
            spacing) python3 - "$d/mtmesh.cpp" <<'PY'
import sys; p=sys.argv[1]; s=open(p).read()
a='''            t->nextMs = nowMs + mtmRetryMs(m, b, nowMs) +
                        (t->to == MT_BROADCAST ? 0 : t->d.portnum == MT_PORT_ROUTING ? t->jitter : MT_TRY_EXTRA_MS + t->jitter);'''
assert s.count(a)==1; s=s.replace(a,'''            t->nextMs = nowMs + 2000u + t->jitter;'''); open(p,'w').write(s)
PY
            ;;
        esac
        $CXX -I$d tools/meshtastic/mt_relay_stress.cpp $d/mtmesh.cpp $(echo $SRC) -o $d/stress
        case $m in history) want=R3 ;; hop) want=R2 ;; cancel) want=R7 ;; budget) want=R4 ;; verdict) want=R9 ;; acked) want=R10 ;; spacing) want=R10 ;; esac
        $d/stress 4 1 > $d/out.txt 2>&1 || true
        if grep -q "FAIL seed [0-9]*: $want " $d/out.txt; then echo "mutation $m: caught by $want ($(grep -m1 "FAIL seed [0-9]*: $want " $d/out.txt | cut -c3-110))"
        else echo "mutation $m: NOT caught by $want"; bad=1; fi
    done
    exit $bad
fi
$CXX -Isrc/modules/mesh/meshtastic/core tools/meshtastic/mt_relay_stress.cpp src/modules/mesh/meshtastic/core/mtmesh.cpp $(echo $SRC) -o ${MT_TEST_OUT:-/tmp/evil_mt_tests}/stress/mt_relay_stress
${MT_TEST_OUT:-/tmp/evil_mt_tests}/stress/mt_relay_stress "${1:-8}" "${2:-1}"
