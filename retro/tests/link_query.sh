#!/bin/sh
# --link-query (common/README.md) on the fake core: one LINK line per code in the order asked, the mode the fake
# core's px_link_mode gives (tests/fake_core.c), none for anything that is not 4 characters of [A-Z0-9], the escapes,
# the exit status, nothing else written, and no file or display touched.
#   tests/link_query.sh build/pixelado-core-fake
set -eu
BIN=${1:?the frontend built with the fake core}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
export PIXELADO_CORE_CONFIG="$T/conf"
fail=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fail=1; fi; }

rc=0
"$BIN" --link-query TSTR TSTP ABCD tstr ABC 'A B' 'A=BC' TSTA TSTB TSTR > "$T/out" 2> "$T/err" || rc=$?
check "exit 0 ($rc)" '[ "$rc" = 0 ]'
check "nothing on stderr" '[ ! -s "$T/err" ]'
check "the header: LINKQ proto=1 core=fake version=<the build's>" \
    'head -n 1 "$T/out" | grep -q "^LINKQ proto=1 core=fake version=[^ ]*$"'
cat > "$T/want" <<'WANT'
LINK code=TSTR mode=rfu
LINK code=TSTP mode=mul_poke
LINK code=ABCD mode=none
LINK code=tstr mode=none
LINK code=ABC mode=none
LINK code=A%20B mode=none
LINK code=A%3DBC mode=none
LINK code=TSTA mode=mul_aw1
LINK code=TSTB mode=mul_aw2
LINK code=TSTR mode=rfu
LINK_END n=10
WANT
sed 1d "$T/out" > "$T/got"
check "one LINK line per code, in order, escaped, then LINK_END n=10" 'cmp -s "$T/want" "$T/got"'
check "nothing else on stdout: 12 lines, the header, 10 LINK, LINK_END" '[ "$(wc -l < "$T/out" | tr -d " ")" = 12 ]'

# the limits: 256 codes are answered, none or more than 256 is a usage error that writes nothing on stdout
codes=
i=0
while [ $i -lt 256 ]; do codes="$codes TSTR"; i=$((i + 1)); done
rc=0
# shellcheck disable=SC2086
"$BIN" --link-query $codes > "$T/out256" 2> /dev/null || rc=$?
check "256 codes: exit 0, LINK_END n=256" '[ "$rc" = 0 ] && tail -n 1 "$T/out256" | grep -qx "LINK_END n=256"'
rc=0
# shellcheck disable=SC2086
"$BIN" --link-query $codes TSTR > "$T/out257" 2> "$T/err257" || rc=$?
check "257 codes: exit non-zero, nothing on stdout" '[ "$rc" != 0 ] && [ ! -s "$T/out257" ] && [ -s "$T/err257" ]'
rc=0
"$BIN" --link-query > "$T/out0" 2> /dev/null || rc=$?
check "no code: exit non-zero, nothing on stdout" '[ "$rc" != 0 ] && [ ! -s "$T/out0" ]'

# only as the first argument: after other options it is an unknown option, and nothing is answered
rc=0
"$BIN" --video null --link-query TSTR > "$T/outx" 2> /dev/null || rc=$?
check "not the first argument: exit non-zero, no LINKQ" '[ "$rc" != 0 ] && ! grep -q LINKQ "$T/outx"'

# the query touches no file (the settings folder, the log) and starts nothing
rc=0
"$BIN" --link-query TSTR --log "$T/log" > "$T/out" 2> /dev/null || rc=$?
check "the query leaves no file behind (conf, log)" '[ ! -e "$T/conf" ] && [ ! -e "$T/log" ]'

[ $fail = 0 ] && echo "link_query: all passed" || echo "link_query: FAILED"
exit $fail
