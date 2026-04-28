#!/bin/bash
# CLI validation: invokes binaries with args and asserts exit codes.
set -u
cd "$(dirname "$0")/.."

PASS=0
FAIL=0

check_exit() {
    local name=$1 expected=$2
    shift 2
    "$@" >/dev/null 2>&1
    local got=$?
    if [ "$got" -eq "$expected" ]; then
        echo "  PASS $name"
        PASS=$((PASS + 1))
    else
        echo "  FAIL $name: expected exit $expected, got $got"
        FAIL=$((FAIL + 1))
    fi
}

# --- Server: missing or malformed args must exit 1 ---
check_exit "server no args"             1 ./kayles_server
check_exit "server missing -t"          1 ./kayles_server -r 1 -a 127.0.0.1 -p 0
check_exit "server missing -r"          1 ./kayles_server -a 127.0.0.1 -p 0 -t 5
check_exit "server missing -a"          1 ./kayles_server -r 1 -p 0 -t 5
check_exit "server missing -p"          1 ./kayles_server -r 1 -a 127.0.0.1 -t 5
check_exit "server -r first not 1"      1 ./kayles_server -r 01 -a 127.0.0.1 -p 0 -t 5
check_exit "server -r last not 1"       1 ./kayles_server -r 10 -a 127.0.0.1 -p 0 -t 5
check_exit "server -r bad char"         1 ./kayles_server -r 121 -a 127.0.0.1 -p 0 -t 5
check_exit "server -r empty"            1 ./kayles_server -r "" -a 127.0.0.1 -p 0 -t 5

PAWN_TOO_LONG=$(yes 1 | head -n 257 | tr -d '\n')
check_exit "server -r 257 chars"        1 ./kayles_server -r "$PAWN_TOO_LONG" -a 127.0.0.1 -p 0 -t 5

check_exit "server -t 0"                1 ./kayles_server -r 1 -a 127.0.0.1 -p 0 -t 0
check_exit "server -t 100"              1 ./kayles_server -r 1 -a 127.0.0.1 -p 0 -t 100
check_exit "server -t non-numeric"      1 ./kayles_server -r 1 -a 127.0.0.1 -p 0 -t abc
check_exit "server -p 65536"            1 ./kayles_server -r 1 -a 127.0.0.1 -p 65536 -t 5
check_exit "server -p negative"         1 ./kayles_server -r 1 -a 127.0.0.1 -p -1 -t 5

# --- Client: missing or malformed args must exit 1 ---
check_exit "client no args"             1 ./kayles_client
check_exit "client missing -m"          1 ./kayles_client -a 127.0.0.1 -p 1111 -t 3
check_exit "client -p 0"                1 ./kayles_client -a 127.0.0.1 -p 0    -m 0/1 -t 3
check_exit "client -p 65536"            1 ./kayles_client -a 127.0.0.1 -p 65536 -m 0/1 -t 3
check_exit "client -t 0"                1 ./kayles_client -a 127.0.0.1 -p 1111 -m 0/1 -t 0
check_exit "client -t 100"              1 ./kayles_client -a 127.0.0.1 -p 1111 -m 0/1 -t 100
check_exit "client -m player_id 0"      1 ./kayles_client -a 127.0.0.1 -p 1111 -m 0/0  -t 3
check_exit "client -m unknown type"     1 ./kayles_client -a 127.0.0.1 -p 1111 -m 5/1  -t 3
check_exit "client -m JOIN extra field" 1 ./kayles_client -a 127.0.0.1 -p 1111 -m 0/1/2 -t 3
check_exit "client -m MOVE missing p"   1 ./kayles_client -a 127.0.0.1 -p 1111 -m 1/1/0 -t 3
check_exit "client -m KEEP extra"       1 ./kayles_client -a 127.0.0.1 -p 1111 -m 3/1/0/0 -t 3
check_exit "client -m pawn 256"         1 ./kayles_client -a 127.0.0.1 -p 1111 -m 1/1/0/256 -t 3

echo "CLI summary: $PASS pass, $FAIL fail"
exit $FAIL
