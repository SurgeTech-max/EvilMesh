#!/bin/bash
# Direct messages through relays (1.45.3): tools/meshtastic/mt_dm_model.cpp built against the code of 1.45.1, 1.45.2 and the
# working tree, run on the same seeds; prints the three columns. Needs the git history (the two releases' src/modules/mesh/meshtastic/core).
#   tools/meshtastic/mt_dm_model.sh [runs] [first seed]          (default 100 runs from seed 1: the seeds of the report)
#   tools/meshtastic/mt_dm_model.sh sweep [runs] [first seed]    the working tree with every setting of the grid below (default
#                                                     60 runs from seed 5001: other seeds than the report's); CSV lines
#   EXTRA="-DMT_DM_TRIES=4 ..." tools/meshtastic/mt_dm_model.sh  the working tree built with other settings (the sweep)
set -e
cd "$(dirname "$0")/../.."
if [ "$1" = "sweep" ]; then
    RUNS=${2:-60}; FIRST=${3:-5001}
    D=${MT_TEST_OUT:-/tmp/evil_mt_tests}/dmmodel/sweep; mkdir -p $D
    FILES="aes.cpp aesccm.cpp sha256.cpp mtnode.cpp mtchan.cpp mtpki.cpp mtradio.cpp mttele.cpp mtphone.cpp x25519.cpp scratch.cpp ed25519.cpp pb.cpp quicktext.cpp mtmqtt.cpp mtmesh.cpp"
    src=""; for f in $FILES; do src="$src src/modules/mesh/meshtastic/core/$f"; done
    jobs=0
    echo "tries,extra_ms,jitter_ms,relayed_wait_ms,CSV,version,sent,arrived,delivered,failed_arrived,failed_lost,relayed_arrived,relayed_lost,heard,air_all_ms,air_cp_ms"
    for tr in 3 4 5; do for ex in 0 2000 4000 8000 12000; do for ji in 2000 4000 8000; do for rw in 0 10000 15000 20000; do
        n=${tr}_${ex}_${ji}_${rw}
        ( g++ -std=gnu++17 -O2 -Isrc/modules/mesh/meshtastic/core -DMODEL_V=1453 -DMT_DM_TRIES=$tr -DMT_DM_EXTRA_MS=$ex -DMT_DM_JITTER_MS=$ji \
              -DMT_DM_RELAYED_WAIT_MS=$rw tools/meshtastic/mt_dm_model.cpp $src -o $D/m_$n && \
          echo "$tr,$ex,$ji,$rw,$($D/m_$n $RUNS $FIRST | grep '^CSV')" > $D/r_$n.txt; rm -f $D/m_$n ) &
        jobs=$((jobs + 1)); if [ $jobs -ge 8 ]; then wait; jobs=0; fi
    done; done; done; done
    wait
    cat $D/r_*.txt
    exit 0
fi
RUNS=${1:-100}
FIRST=${2:-1}
D=${MT_TEST_OUT:-/tmp/evil_mt_tests}/dmmodel
mkdir -p $D
CXX="g++ -std=gnu++17 -O2"
FILES="aes.cpp aesccm.cpp sha256.cpp mtnode.cpp mtchan.cpp mtpki.cpp mtradio.cpp mttele.cpp mtphone.cpp x25519.cpp scratch.cpp ed25519.cpp pb.cpp quicktext.cpp mtmqtt.cpp mtmesh.cpp"
build() {   # name, source folder, MODEL_V, extra flags
    src=""
    for f in $FILES; do [ -f $2/$f ] && src="$src $2/$f"; done   # (an older version has fewer files)
    $CXX -I$2 -DMODEL_V=$3 $4 tools/meshtastic/mt_dm_model.cpp $src -o $D/model_$1
}
if [ -z "$ONLY_NEW" ]; then
    for v in 1451:ff5abb9 1452:b411a48; do
        name=${v%%:*}; rev=${v##*:}
        if [ ! -f $D/src_$name/mtmesh.cpp ]; then
            rm -rf $D/src_$name && mkdir -p $D/src_$name
            git archive $rev src/modules/mesh/meshtastic/core | tar -x -C $D/src_$name --strip-components 2
            grep -q "FW_VERSION \"$(echo $name | sed 's/\(.\)\(..\)\(.\)/\1.\2.\3/')\"" <(git show $rev:src/version.h) || { echo "commit $rev is not $name"; exit 1; }
        fi
        build $name $D/src_$name $name ""
    done
fi
build 1453 src/modules/mesh/meshtastic/core 1453 "$EXTRA"
for v in $( [ -z "$ONLY_NEW" ] && echo 1451 1452 ) 1453; do
    $D/model_$v $RUNS $FIRST > $D/out_$v.txt &
done
wait
for v in $( [ -z "$ONLY_NEW" ] && echo 1451 1452 ) 1453; do cat $D/out_$v.txt; echo; done
