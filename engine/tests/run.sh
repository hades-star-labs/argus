#!/system/bin/sh
# Runs pilot-tests in the android-userland container. A game exception aborts the process on NativeAOT
# (runtime/game.hpp), so a run that aborts goes on from the test after the one that aborted (each test prints its
# start, tests/bridge/main.cpp), and the aborted tests are listed at the end.
# Usage: run.sh <pilot-tests> <log> [doctest options]. With no options: the main pass, then suite "own hooks" alone
# (a method takes one hook, and those tests hook methods the pilot also hooks).
tests=$1 log=$2
shift 2
: > "$log"
part=/tmp/pilot-tests-part.log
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
if [ $# -gt 0 ]; then
  pass user "$@"
else
  pass main --test-suite-exclude='own hooks'
  pass hooks --test-suite='own hooks'
fi
[ -n "$aborted" ] && echo "aborted the process:$aborted"
exit 0
