#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Runs every driver in the simulator, 7 at a time, carrying on past any that crash or hang.
#   devices/test/run.sh echo|silent > results.txt
exe="$(dirname "$0")/../../build/PhotophoreDevicesTest.exe"; mode=${1:-echo}; jobs=7
total=$("$exe" count 2>/dev/null | tr -d '\r')
tmp=$(mktemp -d)
for ((j = 0; j < jobs; j++)); do (
    next=$j
    while ((next < total)); do
        "$exe" run $next "$mode" $jobs 2>/dev/null | tr -d '\r' >> "$tmp/$j"
        last=$(tail -1 "$tmp/$j" 2>/dev/null | cut -f1)
        [ -n "$last" ] && ((last >= next)) && next=$((last + jobs)) || next=$((next + jobs))
    done ) & done
wait
cat "$tmp"/* | sort -n; rm -r "$tmp"
