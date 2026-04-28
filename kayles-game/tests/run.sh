#!/bin/bash
# Entry point for Kayles tests. Builds, then runs CLI and wire tests.
set -u
cd "$(dirname "$0")/.."

if ! make >/tmp/kayles_build.log 2>&1; then
    echo "build failed; see /tmp/kayles_build.log"
    exit 1
fi

echo "=== CLI tests ==="
bash tests/test_cli.sh
CLI=$?

echo
echo "=== Wire / protocol tests ==="
python3 tests/test_wire.py
WIRE=$?

echo
if [ $CLI -eq 0 ] && [ $WIRE -eq 0 ]; then
    echo "ALL OK"
    exit 0
fi
echo "FAILURES: cli=$CLI wire=$WIRE"
exit 1
