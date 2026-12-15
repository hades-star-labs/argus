#!/bin/sh
# Lists every #include "x.hpp" that reaches a module the including file's module may not use (README.md, Layers).
# A module may use common, its own group, and the groups below its own: runtime < game < jobs, observe < control <
# service < app. jobs and observe may not use each other. Exits 1 when any include breaks the rule.
cd "$(dirname "$0")"
rank() {
  case $1 in
    common) echo 0 ;; runtime) echo 1 ;; game) echo 2 ;; jobs|observe) echo 3 ;; control) echo 4 ;; service) echo 5 ;;
    app) echo 6 ;; *) echo 99 ;;
  esac
}
# header name -> its group
find runtime common game jobs observe control service app -name '*.hpp' | awk -F/ '{print $NF, $1}' > /tmp/layers-map
# Known exceptions, each to be removed by moving code down: file, then the header it may still include.
EXCEPTIONS="observe/views/home_view.cpp mining.hpp"
bad=0
for f in $(find runtime common game jobs observe control service app -name '*.cpp' -o -name '*.hpp'); do
  group=${f%%/*}
  mine=$(rank "$group")
  for h in $(grep -h '^#include "' "$f" | sed 's/#include "\(.*\)".*/\1/'); do
    target=$(awk -v h="$h" '$1 == h {print $2}' /tmp/layers-map)
    [ -z "$target" ] && continue
    [ "$target" = "$group" ] || [ "$target" = common ] && continue
    case " $EXCEPTIONS " in *" $f $h "*) continue ;; esac
    theirs=$(rank "$target")
    if [ "$theirs" -ge "$mine" ]; then
      echo "$f ($group) includes $h ($target)"
      bad=1
    fi
  done
done
exit $bad
