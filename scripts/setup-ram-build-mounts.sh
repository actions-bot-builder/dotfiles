#!/usr/bin/env bash
# Install and enable the no-swap tmpfs mounts used by RAM builds and compiler
# caches. The mount units are tracked under systemd/system/ so they can be
# linked from this checkout instead of copied.
set -euo pipefail

APP_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"

if [[ "${EUID:-$(id -u)}" -ne 0 ]]; then
	echo "setup-ram-build-mounts.sh must run as root (sudo bash $0)" >&2
	exit 1
fi

unit_dir=/etc/systemd/system
for where in /tmp/ram-build /tmp/ram-cache; do
	unit="$(systemd-escape --path --suffix=mount "$where")"
	source="$APP_ROOT/systemd/system/$unit"
	destination="$unit_dir/$unit"
	if [[ ! -f "$source" ]]; then
		echo "missing tmpfs mount unit: $source" >&2
		exit 1
	fi
	if [[ -L "$where" || (-e "$where" && ! -d "$where") ]]; then
		echo "refusing unsafe tmpfs mountpoint: $where" >&2
		exit 1
	fi
	if [[ -L "$destination" ]] && [[ "$(readlink -f "$destination")" == "$(readlink -f "$source")" ]]; then
		mkdir -p "$where"
		continue
	fi
	if [[ -e "$destination" || -L "$destination" ]]; then
		stamp="$(date +%Y%m%d-%H%M%S)"
		backup="$destination.pre-dotfiles-$stamp"
		backup_suffix=0
		while [[ -e "$backup" || -L "$backup" ]]; do
			backup_suffix=$((backup_suffix + 1))
			backup="$destination.pre-dotfiles-$stamp-$backup_suffix"
		done
		mv -- "$destination" "$backup"
	fi
	ln -s "$source" "$destination"
	mkdir -p "$where"
done

systemctl daemon-reload

for where in /tmp/ram-build /tmp/ram-cache; do
	unit="$(systemd-escape --path --suffix=mount "$where")"
	if mountpoint -q "$where"; then
		# Do not remount an active filesystem from setup; enabling it keeps
		# the configured unit in place for the next boot.
		systemctl enable "$unit"
	elif [[ -n "$(find "$where" -mindepth 1 -print -quit 2>/dev/null)" ]]; then
		# Mounting over a populated /tmp directory would hide active build
		# data until unmount. Enable it now and let the next boot mount an
		# empty tmpfs instead.
		systemctl enable "$unit"
		echo "enabled $unit; existing $where contents will be covered after reboot"
	else
		systemctl enable --now "$unit"
	fi
done
