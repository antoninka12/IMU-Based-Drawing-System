#!/usr/bin/env bash
set -euo pipefail
repo_dir="$(cd "$(dirname "$0")/.." && pwd)"
output="$(mktemp "$repo_dir/.snmp_test_XXXXXX")"
trap 'rm -f "$output"' EXIT
gcc -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -g \
    -I"$repo_dir/components/snmp_monitor" \
    -I"$repo_dir/components/diagnostics/include" \
    "$repo_dir/components/snmp_monitor/snmp_protocol.c" \
    "$repo_dir/components/diagnostics/diagnostics.c" \
    "$repo_dir/tests/snmp_protocol_test.c" -o "$output"
"$output"
