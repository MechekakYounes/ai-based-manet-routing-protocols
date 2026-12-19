#!/usr/bin/env bash
# Run AOMDV with and without Q-learning over 5 seeds.
# Put this file in the ns-3 root folder (next to ./ns3).
set -u
set -o pipefail

SEEDS="1 2 3 4 5"
NFLOWS=${NFLOWS:-1}
SIMTIME=${SIMTIME:-60}
OUT=results.csv
LOGDIR=logs

mkdir -p "$LOGDIR"
echo "qlearning,seed,tx,rx,pdr,delay_ms" > "$OUT"

for ql in true false; do
    for seed in $SEEDS; do
        log="$LOGDIR/ql-${ql}_seed-${seed}.log"
        echo "Running qlearning=$ql seed=$seed ..."

        args="aomdv.cc --qlearning=$ql --seed=$seed --nFlows=$NFLOWS --simTime=$SIMTIME"
        args="$args --enableLog=false --logMetrics=false"

        if ./ns3 run --no-build "$args" > "$log" 2>&1 && grep -q '^RESULT,' "$log"; then
            values=$(grep '^RESULT,' "$log" | tail -n 1 | cut -d, -f2-)
            echo "$ql,$seed,$values" >> "$OUT"
        else
            echo "  FAILED, see $log"
        fi
    done
done

echo "Done. Results are in $OUT"