#!/usr/bin/env bash
# Builds and runs the worldserver-independent unit tests in tests/ (pure decision logic only).
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
out="$root/build-tests"
mkdir -p "$out"

"${CXX:-g++}" -std=c++17 -Wall -Wextra -Werror -I"$root/src/DungeonLead" \
    -DDL_DATA_DIR="\"$root/data\"" -DDL_FIXTURE_DIR="\"$root/tests/fixtures\"" \
    "$root"/tests/*.cpp -o "$out/run_tests"
"$out/run_tests"

# replay tools (tools/run_replay), the route validator (tools/validate_routes), the route tools
# (tools/route_insert, tools/check_route_sql) and the results table (tools/results_table) - Python,
# also worldserver-independent
# every tests/test_*.py module of the tree
(cd "$root" && python3 -m unittest $(cd tests && ls test_*.py | sed 's/^/tests./; s/\.py$//'))

# no route segment crosses a closed door that nothing opens (data/route_doors.tsv)
(cd "$root" && python3 tools/check_route_doors.py)
