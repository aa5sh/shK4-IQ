#!/bin/bash
# For the Mac tests on GitHub: runs beside ctest and writes down how long each
# test has run and how much memory it has. One that is slow gets a record of
# what it is doing, and one that would use up the memory is stopped.
#
#   tools/watch_tests.sh <build folder> <folder for the records>
BUILD="$(cd "$1" && pwd)"
mkdir -p "$2"
for ((s = 20; s <= 600; s += 20)); do
  sleep 20
  for p in $(pgrep -f "^$BUILD/[a-z_]*test"); do
    rss="$(ps -o rss= -p "$p" | tr -d ' ')"
    [[ -n "$rss" ]] || continue
    echo "[$s s] $((rss / 1024)) MB  $(ps -o etime=,command= -p "$p" | sed "s|$BUILD/||")"
    if ((s == 100 || rss > 2500000)); then sample "$p" 2 -file "$2/$p-$s.txt" >/dev/null 2>&1; fi
    if ((rss > 2500000)); then echo "Stopped: too much memory"; kill -9 "$p"; fi
  done
done
