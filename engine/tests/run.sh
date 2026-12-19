#!/system/bin/sh
# Runs pilot-tests in the android-userland container. A game exception aborts the process on NativeAOT
# (runtime/game.hpp), so a run that aborts goes on from the test after the one that aborted (each test prints its
# start, tests/bridge/main.cpp), and the aborted tests are listed at the end.
# Usage: run.sh <pilot-tests> <log> [doctest options]. With no options: the main pass, then suite "own hooks" alone
# (a method takes one hook, and those tests hook methods the pilot also hooks). SHARDS=<n> splits the main pass over
# n processes at once, each test given to the least loaded by its time in the last run (<log folder>/durations.txt,
# rewritten after each main pass; a test not in it counts a second).
tests=$1 log=$2
shift 2
: > "$log"
part=/tmp/pilot-tests-part.log
durations=$(dirname "$log")/durations.txt
aborted=""
pass() {
  name=$1
  shift
  first=1
  while true; do
    "$tests" "$@" --first=$first > $part 2>&1
    code=$?
    cat $part >> "$log"
    if grep -q '^\[doctest\] test cases:' $part; then
      grep -E '^\[doctest\] (test cases|assertions):' $part | sed "s/^/$name from $first: /"
      return
    fi
    last=$(grep -E '^\[aot-test\] start ' $part | tail -1)
    if [ -z "$last" ]; then
      echo "$name from $first: no test started (exit $code)"
      tail -20 $part
      return
    fi
    rest=${last#\[aot-test\] start }
    k=${rest%% *}
    aborted="$aborted
  ${rest#$k }"
    echo "$name from $first: aborted in test $((first + k - 1)): ${rest#$k } (exit $code)"
    first=$((first + k))
  done
}

# The main pass over SHARDS processes: each runs its tests as a filter of their names (a comma, which separates
# filters, matched by ?), into its own log, joined into the log after.
sharded() {
  shards=$1
  "$tests" --list-test-cases --test-suite-exclude='own hooks' 2>/dev/null |
    grep -v -e '^\[' -e '^=' -e '^$' > /tmp/names
  awk -v durations="$durations" -v n="$shards" '
    BEGIN { while ((getline line < durations) > 0) { i = index(line, " "); took[substr(line, i + 1)] = substr(line, 1, i - 1) } }
    { print (($0 in took) ? took[$0] : 1) "\t" $0 }' /tmp/names |
    sort -t "$(printf '\t')" -k1,1 -rn |
    awk -F '\t' -v n="$shards" '{
      least = 0
      for (i = 1; i < n; i++) if (load[i] < load[least]) least = i
      load[least] += $1
      print least "\t" $2 }' > /tmp/shards
  i=0
  while [ $i -lt "$shards" ]; do
    filter=$(awk -F '\t' -v i=$i '$1 == i { gsub(/,/, "?", $2); printf "%s%s", sep, $2; sep = "," }' /tmp/shards)
    if [ -n "$filter" ]; then
      (
        log=/tmp/shard-$i.log part=/tmp/shard-$i-part.log aborted=""
        : > "$log"
        pass "main $((i + 1)) of $shards" --test-case="$filter" --duration=true
        [ -n "$aborted" ] && echo "aborted the process:$aborted"
      ) > /tmp/shard-$i.out 2>&1 &
    fi
    i=$((i + 1))
  done
  wait
  i=0
  while [ $i -lt "$shards" ]; do
    if [ -f /tmp/shard-$i.out ]; then
      cat /tmp/shard-$i.log >> "$log"
      cat /tmp/shard-$i.out
    fi
    i=$((i + 1))
  done
  # Each shard's runs, added up: every test runs in exactly one of them.
  cat /tmp/shard-*.out | grep '\[doctest\] test cases:' |
    awk -F '|' '{ split($1, c, ":"); cases += c[3]; split($2, p, " "); passed += p[1]; split($3, f, " "); failed += f[1] }
      END { printf "main, all shards: %d test cases | %d passed | %d failed\n", cases, passed, failed }'
  grep -E '^[0-9.]+ s: ' "$log" | sed 's/ s: / /' > "$durations.new" && mv "$durations.new" "$durations"
}

if [ $# -gt 0 ]; then
  pass user "$@"
elif [ "${SHARDS:-1}" -gt 1 ]; then
  sharded "$SHARDS"
  pass hooks --test-suite='own hooks'
else
  pass main --test-suite-exclude='own hooks' --duration=true
  grep -E '^[0-9.]+ s: ' "$log" | sed 's/ s: / /' > "$durations.new" && mv "$durations.new" "$durations"
  pass hooks --test-suite='own hooks'
fi
[ -n "$aborted" ] && echo "aborted the process:$aborted"
exit 0
