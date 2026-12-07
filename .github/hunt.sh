#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Runs the unit tests over and over, several loops at once, and when a run
# outlives its limit dumps every thread's stack of the stuck process into
# the log before killing it.
#   hunt.sh <full|range> <seconds to keep looping> <loops at once> <limit per run, seconds>
set -uo pipefail

mode=$1
budget=$2
loops=$3
limit=$4
bin=$PWD/Binaries/alpha_tests
out=${RUNNER_TEMP:-/tmp}/hunt
mkdir -p "$out"
rm -f "$out"/*

filter=()
if [ "$mode" = range ]; then
    filter=(--source-file='*/tests/app/project_*,*/tests/app/public_api*,*/tests/assets/*,*/tests/core/async_io*,*/tests/core/audio*,*/tests/core/dense_pool*,*/tests/core/event_bus*,*/tests/core/guid*,*/tests/core/half*,*/tests/core/input*,*/tests/core/job_pool*')
fi
export ALPHAENGINE_TESTS_TRACE_CASES=1
# The in-process watchdog would end the run before the stacks are taken.
export ALPHAENGINE_TESTS_CASE_TIMEOUT=0

end=$((SECONDS + budget))

dump()
{
    local pid=$1 log=$2 label=$3 file
    file=$out/dump-$label.txt
    {
        echo "=================== HANG: $label, pid $pid, over ${limit}s"
        echo "--- the last cases it started:"
        grep '^\[case\]' "$log" | tail -5
        echo "--- the last other lines:"
        grep -v '^\[case\]' "$log" | tail -20
        echo "--- threads (ps -M):"
        ps -M -p "$pid"
        echo "--- lldb thread backtrace all:"
        sudo lldb -p "$pid" --batch -o "thread backtrace all" -o "process detach" 2>&1 | head -1500
        echo "--- sample:"
        sudo sample "$pid" 2 -file "$out/sample-$label.txt" > /dev/null 2>&1
        head -400 "$out/sample-$label.txt"
    } > "$file" 2>&1
    cat "$file"
}

worker()
{
    local w=$1 i=0 log pid start status
    while [ $SECONDS -lt $end ]; do
        i=$((i + 1))
        log=$out/w$w-$i.log
        "$bin" "${filter[@]}" > "$log" 2>&1 &
        pid=$!
        start=$SECONDS
        local hung=0
        while kill -0 "$pid" 2> /dev/null; do
            if [ $((SECONDS - start)) -ge "$limit" ]; then
                dump "$pid" "$log" "w$w-r$i"
                kill -9 "$pid" 2> /dev/null
                hung=1
                break
            fi
            sleep 1
        done
        wait "$pid"
        status=$?
        echo "w$w r$i status=$status hung=$hung secs=$((SECONDS - start))" >> "$out/runs"
        if [ $hung -eq 1 ]; then
            echo "w$w-r$i" >> "$out/hangs"
        elif [ $status -ne 0 ]; then
            echo "w$w-r$i" >> "$out/failures"
            {
                echo "=================== FAILURE: w$w-r$i exited $status after $((SECONDS - start))s"
                grep -v '^\[case\]' "$log" | tail -80
                echo "--- the last cases it started:"
                grep '^\[case\]' "$log" | tail -3
            } > "$out/failure-w$w-r$i.txt"
            cat "$out/failure-w$w-r$i.txt"
        else
            rm -f "$log"
        fi
    done
}

for w in $(seq 1 "$loops"); do
    worker "$w" &
done
wait

runs=$(wc -l < "$out/runs" | tr -d ' ')
hangs=$( [ -f "$out/hangs" ] && wc -l < "$out/hangs" | tr -d ' ' || echo 0)
failures=$( [ -f "$out/failures" ] && wc -l < "$out/failures" | tr -d ' ' || echo 0)
echo "=================== SUMMARY: mode=$mode runs=$runs hangs=$hangs failures=$failures"
awk '{ split($5, s, "="); t += s[2]; if (s[2] > m) m = s[2] } END { if (NR) printf "mean %.1fs, longest %ds\n", t / NR, m }' "$out/runs"
