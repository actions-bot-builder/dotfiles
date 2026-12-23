#!/usr/bin/env bash
set -euo pipefail

python_bin="${1:-python3}"
requirements="plasmoids/org.kde.plasma.eventcalendarfork/requirements-test.txt"

has_test_dependencies() {
	"$python_bin" -c 'import icalendar, recurring_ical_events' >/dev/null 2>&1
}

if has_test_dependencies; then
	exit 0
fi

fail_with_instructions() {
	printf 'Event Calendar tests need icalendar and recurring-ical-events for %s.\n' "$python_bin" >&2
	printf 'Install the Python requirements with: %s -m pip install -r %s\n' \
		"$python_bin" "$requirements" >&2
	exit 1
}

case "${CI:-0}" in
"" | 0 | false | no) ;;
*)
	printf 'Event Calendar Python test dependencies are missing in CI.\n' >&2
	fail_with_instructions
	;;
esac

if ! command -v pacman >/dev/null 2>&1; then
	fail_with_instructions
fi

if ! command -v sudo >/dev/null 2>&1; then
	printf 'sudo is required to install missing Event Calendar test dependencies with pacman.\n' >&2
	fail_with_instructions
fi

is_venv="$(
	"$python_bin" -c 'import sys; print(int(sys.prefix != sys.base_prefix))' 2>/dev/null
)" || fail_with_instructions
if [[ $is_venv == 1 ]]; then
	fail_with_instructions
fi

printf '=== Installing missing Event Calendar test dependencies: python-icalendar python-recurring-ical-events ===\n'
sudo pacman -S --needed --noconfirm python-icalendar python-recurring-ical-events

if ! has_test_dependencies; then
	printf 'pacman installed the packages, but %s still cannot import them.\n' "$python_bin" >&2
	fail_with_instructions
fi
