#!/usr/bin/env bash
set -eu
export PATH=/usr/bin:/bin
cd "$(dirname "$0")"
run() {
  local rev=$1 name=$2 delay=$3 expected=$4 rc=0
  shift 4
  bash private-cosmic.sh "$@" "$PWD/build/$rev" source "$PWD/$name" "$delay" >"$name.log" 2>&1 || rc=$?
  cat "$name.log"
  if [[ $rc != "$expected" ]]; then echo "$name: expected $expected, got $rc" >&2; return 1; fi
}
case ${1:-all} in
 normal) run after normal 0 0 ;;
 delayed) run before before 650 1 && run after after 650 0 ;;
 timeout) run after timeout -1 0 ;;
 fallback) run after fallback 0 0 --sway-control ;;
 all) for scenario in normal delayed timeout fallback; do bash check.sh "$scenario"; done ;;
 *) exit 2 ;;
esac
