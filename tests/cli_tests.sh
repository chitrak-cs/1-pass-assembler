#!/bin/sh
# CLI tests for the one-pass tool.  Usage: sh tests/cli_tests.sh ./onepass
BIN=${1:-./onepass}
HERE=$(cd "$(dirname "$0")" && pwd)
EX="$HERE/../examples"
fail=0
check() { # name, condition-exit-status
    if [ "$2" -eq 0 ]; then echo "cli: $1 ... ok"; else echo "cli: $1 ... FAILED"; fail=1; fi
}

out=$("$BIN" calc "(7+3)*4" % 6); rc=$?
[ $rc -eq 0 ] && echo "$out" | grep -q "= 4"; check "calc with split arguments" $?

out=$("$BIN" calc -- "-17 % 5"); echo "$out" | grep -q "= -2"; check "calc negative expression" $?

out=$("$BIN" run "$EX/calc_ops.asm"); echo "$out" | grep -q "47 % 5 = 2"; check "example calc_ops.asm" $?

out=$("$BIN" run "$EX/loop_sum.asm"); echo "$out" | grep -q "sum is 55" && echo "$out" | grep -q "AX=0037"; check "example loop_sum.asm" $?

bad=$(mktemp); echo "JMP nowhere" > "$bad"
err=$("$BIN" asm "$bad" 2>&1 >/dev/null); rc=$?
[ $rc -eq 1 ] && echo "$err" | grep -q "undefined symbol"; check "asm error exit code" $?
rm -f "$bad"

tmp=$(mktemp -d)
"$BIN" asm "$EX/loop_sum.asm" -o "$tmp/o.com" --lst "$tmp/o.lst" >/dev/null
[ -s "$tmp/o.com" ] && [ -s "$tmp/o.lst" ]; check "asm writes .com and .lst" $?
rm -rf "$tmp"

exit $fail
