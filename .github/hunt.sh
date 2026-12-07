#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Runs a unit test binary over and over, several loops at once, and when a
# run outlives its limit dumps every thread's stack of the stuck process
# into the log before killing it.
#   hunt.sh <label> <binary> <seconds to keep looping> <loops at once> <limit per run, seconds> [doctest options...]
set -o pipefail

label=$1
bin=$2
budget=$3
loops=$4
limit=$5
shift 5
out=${RUNNER_TEMP:-/tmp}/hunt-$label
mkdir -p "$out"
rm -f "$out"/*

export ALPHAENGINE_TESTS_TRACE_CASES=1
# The in-process watchdog would end the run before the stacks are taken.
export ALPHAENGINE_TESTS_CASE_TIMEOUT=0

end=$((SECONDS + budget))

dump()
{
    local pid=$1 log=$2 name=$3 file
    file=$out/dump-$name.txt
    {
        echo "=================== HANG [$label]: $name, pid $pid, over ${limit}s"
        echo "--- the last cases it started:"
        grep '^\[case\]' "$log" | tail -5
        echo "--- the last other lines:"
        grep -v '^\[case\]' "$log" | tail -20
        echo "--- lldb thread backtrace all:"
        sudo lldb -p "$pid" --batch -o "thread backtrace all" -o "process detach" 2>&1 | head -1500
    } > "$file" 2>&1
    cat "$file"
}

worker()
{
    local w=$1 i=0 log pid start status hung
    while [ $SECONDS -lt $end ]; do
        i=$((i + 1))
        log=$out/w$w-$i.log
        "$bin" "$@" > "$log" 2>&1 &
        pid=$!
        start=$SECONDS
        hung=0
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
            echo "=================== FAILURE [$label]: w$w-r$i exited $status after $((SECONDS - start))s"
            grep -v '^\[case\]' "$log" | tail -60
            echo "--- the last cases it started:"
            grep '^\[case\]' "$log" | tail -3
        else
            rm -f "$log"
        fi
    done
}

for w in $(seq 1 "$loops"); do
    worker "$w" "$@" &
done
wait

count()
{
    if [ -f "$1" ]; then wc -l < "$1" | tr -d ' '; else echo 0; fi
}
echo "=================== SUMMARY [$label]: runs=$(count "$out/runs") hangs=$(count "$out/hangs") failures=$(count "$out/failures")"
awk '{ split($5, s, "="); t += s[2]; if (s[2] > m) m = s[2] } END { if (NR) printf "mean %.1fs, longest %ds\n", t / NR, m }' "$out/runs"
