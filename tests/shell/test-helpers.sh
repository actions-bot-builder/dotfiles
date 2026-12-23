#!/usr/bin/env bash
# Helpers shared by app-owned shell integration tests.

GREEN='\033[0;32m'
RED='\033[0;31m'
YELLOW='\033[0;33m'
GRAY='\033[0;90m'
NC='\033[0m'

format_duration() {
	local start="${1//,/.}" end="${2//,/.}"
	local s_sec="${start%.*}" e_sec="${end%.*}"
	local s_frac="${start#*.}" e_frac="${end#*.}"
	[[ "$s_frac" == "$s_sec" ]] && s_frac=0
	[[ "$e_frac" == "$e_sec" ]] && e_frac=0
	s_frac="${s_frac}000"; s_frac="${s_frac:0:3}"
	e_frac="${e_frac}000"; e_frac="${e_frac:0:3}"
	local total_ms=$(( (e_sec - s_sec) * 1000 + 10#$e_frac - 10#$s_frac ))
	(( total_ms < 0 )) && total_ms=0
	printf '%d.%02ds' "$((total_ms / 1000))" "$(((total_ms % 1000) / 10))"
}

assert_equals() {
	local expected="$1" actual="$2" description="${3:-values are equal}"
	if [[ "$expected" != "$actual" ]]; then
		printf ' ✗ %s: expected <%s>, got <%s>\n' "$description" "$expected" "$actual" >&2
		return 1
	fi
}

assert_contains() {
	local haystack="$1" needle="$2" description="${3:-string contains value}"
	if [[ "$haystack" != *"$needle"* ]]; then
		printf ' ✗ %s: expected <%s> in:\n%s\n' "$description" "$needle" "$haystack" >&2
		return 1
	fi
}

assert_contains_literal() {
	local haystack="$1" needle="$2" description="${3:-string contains literal value}"
	if [[ "$haystack" != *"$needle"* ]]; then
		printf ' ✗ %s: expected <%s> in:\n%s\n' "$description" "$needle" "$haystack" >&2
		return 1
	fi
}

assert_not_contains() {
	local haystack="$1" needle="$2" description="${3:-string does not contain value}"
	if [[ "$haystack" == *"$needle"* ]]; then
		printf ' ✗ %s: unexpected <%s> in:\n%s\n' "$description" "$needle" "$haystack" >&2
		return 1
	fi
}

assert_content_equal() {
	local expected="$1" actual="$2" description="${3:-file contents are equal}"
	if ! cmp -s -- "$expected" "$actual"; then
		printf ' ✗ %s: file contents differ (%s, %s)\n' "$description" "$expected" "$actual" >&2
		return 1
	fi
}

assert_file_exists() {
	[[ -e "$1" ]] || { printf ' ✗ expected file to exist: %s\n' "$1" >&2; return 1; }
}

assert_file_not_exists() {
	[[ ! -e "$1" && ! -L "$1" ]] || { printf ' ✗ expected file to be absent: %s\n' "$1" >&2; return 1; }
}

run_all_tests_and_summarize_failures() {
	local func failed=0 passed=0 output start end duration
	while read -r func; do
		[[ -n "$func" ]] || continue
		start="${EPOCHREALTIME:-$(date +%s)}"
		if output=$("$func" 2>&1); then
			end="${EPOCHREALTIME:-$(date +%s)}"
			duration=$(format_duration "$start" "$end")
			passed=$((passed + 1))
			printf ' ✓ PASS: %s %s\n' "$func" "$duration"
		else
			end="${EPOCHREALTIME:-$(date +%s)}"
			duration=$(format_duration "$start" "$end")
			failed=$((failed + 1))
			printf '\n--- Failed: %s (%s) ---\n%s\n' "$func" "$duration" "$output" >&2
		fi
	done < <(declare -F | awk '{print $3}' | grep '^test_')
	if (( failed )); then
		printf '✗ %s/%s tests failed.\n' "$failed" "$((failed + passed))" >&2
		return 1
	fi
	printf '✓ All %s tests passed!\n' "$passed"
}
