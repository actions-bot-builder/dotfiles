#!/usr/bin/env bash
# Idempotent management for the Watchers Spicetify integration.
#
#   setup      restore Spicetify, apply SpotX, then back up/apply and verify
#   apply      re-link, re-enable and re-apply after source changes
#   doctor     read-only checks with the exact recovery command for each problem
#   reconcile  run setup before launching a replaced or unpatched client
#   unlink     remove the symlinks without touching Spicetify config
#   uninstall  disable the entries, unlink, re-apply
#
# Doctor prints any required chmod commands. Setup uses the restricted,
# root-owned permissions helper; SpotX and Spicetify then run as the user.
set -euo pipefail

repo_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
watchers_dir="$(cd -- "$repo_dir/.." && pwd)"
config_dir="${SPICETIFY_CONFIG:-${SPICETIFY_CONFIG_DIR:-${XDG_CONFIG_HOME:-${HOME:?HOME is not set}/.config}/spicetify}}"
export SPICETIFY_CONFIG="$config_dir"
config_file="$config_dir/config-xpui.ini"
extension_name="watchers-sync.js"
custom_app_name="watchers-discovery"
api_url="http://127.0.0.1:8788/api/music"
api_origin="https://xpui.app.spotify.com"
spotx_bash_url="${SPOTX_BASH_URL:-https://raw.githubusercontent.com/SpotX-Official/SpotX-Bash/main/spotx.sh}"

failures=0

note() { printf '  %s\n' "$*"; }
ok() { printf 'ok    %s\n' "$*"; }
warn() { printf 'warn  %s\n' "$*"; }
bad() {
	printf 'fail  %s\n' "$*"
	failures=$((failures + 1))
}
die() {
	printf 'error: %s\n' "$*" >&2
	exit 1
}

require_cli() {
	command -v spicetify >/dev/null 2>&1 || die "spicetify is not on PATH"
}

read_key() {
	local key="$1"
	[[ -f "$config_file" ]] || return 0
	sed -n "s/^[[:space:]]*${key}[[:space:]]*=[[:space:]]*//p" "$config_file" | head -n1
}

read_section_key() {
	local section="$1" key="$2" file="${3:-$config_file}"
	[[ -f "$file" ]] || return 0
	awk -v section="[$section]" -v key="$key" '
		$0 == section { inside = 1; next }
		/^\[/ { inside = 0 }
		inside && $0 ~ "^[[:space:]]*" key "[[:space:]]*=" {
			sub(/^[^=]*=[[:space:]]*/, "")
			print
			exit
		}
	' "$file"
}

write_key() {
	local key="$1" value="$2" file="${3:-$config_file}" tmp
	[[ -f "$file" ]] || die "$file does not exist; start Spicetify once first"
	tmp="$(mktemp)"
	awk -v key="$key" -v value="$value" '
		$0 ~ "^[[:space:]]*" key "[[:space:]]*=" {
			printf "%-22s= %s\n", key, value
			done = 1
			next
		}
		{ print }
		END { exit(done ? 0 : 1) }
	' "$file" >"$tmp" || {
		rm -f "$tmp"
		die "$key is not present in $file"
	}
	cat "$tmp" >"$file"
	rm -f "$tmp"
}

list_has() {
	local list="$1" wanted="$2" entry
	local IFS='|'
	for entry in $list; do
		[[ "$entry" == "$wanted" ]] && return 0
	done
	return 1
}

enable_entry() {
	local key="$1" value="$2" current
	current="$(read_key "$key")"
	if list_has "$current" "$value"; then
		note "$key: $value already enabled"
		return 0
	fi
	write_key "$key" "${current:+$current|}$value"
	list_has "$(read_key "$key")" "$value" || die "could not enable $value in $key"
	note "$key: $value enabled"
}

disable_entry() {
	local key="$1" value="$2" current remaining="" entry
	current="$(read_key "$key")"
	if ! list_has "$current" "$value"; then
		note "$key: $value already disabled"
		return 0
	fi
	local IFS='|'
	for entry in $current; do
		[[ "$entry" == "$value" ]] && continue
		remaining="${remaining:+$remaining|}$entry"
	done
	unset IFS
	write_key "$key" "$remaining"
	note "$key: $value disabled"
}

spotify_root() {
	local path
	path="$(read_key spotify_path)"
	[[ -n "$path" ]] || path="/opt/spotify"
	printf '%s' "${path%/}"
}

apps_dir() { printf '%s/Apps' "$(spotify_root)"; }

backup_archive() {
	local state="${SPICETIFY_STATE:-${XDG_STATE_HOME:-$HOME/.local/state}/spicetify/Backup}"
	if [[ -f "$state/xpui.spa" ]]; then
		printf '%s/xpui.spa' "$state"
	else
		printf '%s/Backup/xpui.spa' "$config_dir"
	fi
}

symlink_points_to() {
	local target="$1" source="$2"
	[[ -L "$target" ]] || return 1
	[[ "$(readlink -f -- "$target" 2>/dev/null || true)" == "$(readlink -f -- "$source")" ]]
}

check_writable() {
	local root apps
	root="$(spotify_root)"
	apps="$(apps_dir)"
	if [[ -w "$root" ]]; then
		ok "$root is writable"
	else
		bad "$root is not writable (Spicetify cannot patch the client)"
		note "sudo chmod a+wr $root"
	fi
	if [[ -w "$apps" ]]; then
		ok "$apps is writable"
	else
		bad "$apps is not writable (Spicetify cannot patch the client)"
		note "sudo chmod a+wr $apps -R"
	fi
}

check_backup() {
	local backup current
	backup="$(read_section_key Backup version)"
	current="$(spotify_build_version "$(spotify_root)/spotify")" || current=""
	if [[ -n "$backup" && "$backup" == "$current" && -f "$(backup_archive)" ]]; then
		ok "Spicetify backup matches the installed build ($backup)"
	else
		bad "Spicetify backup (${backup:-missing}) does not match the installed build (${current:-unknown}), or its archive is missing"
		note "make install-spotify"
	fi
}

check_entries() {
	if list_has "$(read_key extensions)" "$extension_name"; then
		ok "extension enabled: $extension_name"
	else
		bad "extension not enabled: $extension_name"
		note "make install-spotify"
	fi
	if list_has "$(read_key custom_apps)" "$custom_app_name"; then
		ok "custom app enabled: $custom_app_name"
	else
		bad "custom app not enabled: $custom_app_name"
		note "make install-spotify"
	fi
}

check_links() {
	local extension_link="$config_dir/Extensions/$extension_name"
	local app_link="$config_dir/CustomApps/$custom_app_name"
	if symlink_points_to "$extension_link" "$repo_dir/Extensions/$extension_name"; then
		ok "linked: $extension_link"
	else
		bad "missing or foreign link: $extension_link"
		note "make link-spotify"
	fi
	if symlink_points_to "$app_link" "$repo_dir/CustomApps/$custom_app_name"; then
		ok "linked: $app_link"
	else
		bad "missing or foreign link: $app_link"
		note "make link-spotify"
	fi
}

check_bundles() {
	local xpui bundle route stale
	xpui="$(apps_dir)/xpui"
	bundle="$xpui/extensions/$extension_name"
	route="$xpui/spicetify-routes-$custom_app_name.js"

	if [[ -f "$bundle" ]]; then
		if [[ -n "$(find "$repo_dir/Extensions/$extension_name" -newer "$bundle" -print -quit 2>/dev/null)" ]]; then
			bad "extension bundle is older than its source"
			note "make -C watchers spotify-apply"
		else
			ok "extension bundle is up to date"
		fi
	else
		bad "extension bundle is missing from the patched client"
		note "make -C watchers spotify-apply"
	fi

	if [[ -f "$route" ]]; then
		stale="$(find "$repo_dir/CustomApps/$custom_app_name" -type f -newer "$route" -print -quit 2>/dev/null || true)"
		if [[ -n "$stale" ]]; then
			bad "custom app bundle is older than $stale"
			note "make -C watchers spotify-apply"
		else
			ok "custom app bundle is up to date"
		fi
	else
		bad "custom app bundle is missing from the patched client"
		note "make -C watchers spotify-apply"
	fi
}

check_api() {
	local code body played
	code="$(curl -s -o /dev/null -w '%{http_code}' --max-time 3 \
		-X POST -H "Origin: $api_origin" -H 'Content-Type: application/json' \
		--data '{"action":"status","payload":{}}' "$api_url" 2>/dev/null || true)"
	if [[ "$code" != "200" ]]; then
		if [[ "${1:-}" == "setup" ]]; then
			warn "Watchers music API is not answering at $api_url (HTTP ${code:-000})"
		else
			bad "Watchers music API is not answering at $api_url (HTTP ${code:-000})"
		fi
		note "systemctl --user status watchers  (or: make -C watchers install)"
		return
	fi
	body="$(curl -s --max-time 3 -X POST -H "Origin: $api_origin" -H 'Content-Type: application/json' \
		--data '{"action":"status","payload":{}}' "$api_url" 2>/dev/null || true)"
	played="$(printf '%s' "$body" | sed -n 's/.*"played_count":[[:space:]]*\([0-9]*\).*/\1/p')"
	ok "Watchers music API answers (${played:-?} listened tracks)"
}

doctor() {
	failures=0
	printf 'Watchers Spicetify doctor\n'
	require_cli
	ok "spicetify $(spicetify --version 2>/dev/null || echo present)"
	[[ -f "$config_file" ]] || die "$config_file does not exist; start Spicetify once first"
	ok "config: $config_file"
	check_writable
	check_backup
	check_entries
	check_links
	check_bundles
	if has_spotx_marker "$(apps_dir)/xpui"; then
		ok "SpotX marker present in the extracted client"
	else
		bad "SpotX marker missing from the extracted client"
		note "make install-spotify"
	fi
	# The daemon can be down during package reconciliation.
	check_api "${1:-}"
	printf '\n'
	if ((failures > 0)); then
		printf '%d check(s) need attention.\n' "$failures"
		return 1
	fi
	printf 'All checks passed. Restart the client after an apply: spicetify restart\n'
}

link_files() {
	SPICETIFY_CONFIG_DIR="$config_dir" bash "$repo_dir/install.sh"
}

require_apply_prereqs() {
	check_writable >/dev/null 2>&1 || {
		printf 'Spotify files are not writable; doctor reports the chmod commands.\n' >&2
		check_writable >&2
		exit 1
	}
	[[ -n "$(read_section_key Backup version)" ]] || die "no Spicetify backup yet; run: make install-spotify"
}

has_spotx_marker() {
	local source="$1" file marker='//# SpotX was here'
	for file in xpui.js xpui-snapshot.js; do
		if [[ -d "$source" ]]; then
			LC_ALL=C grep -aFxq -- "$marker" "$source/$file" 2>/dev/null && return 0
		elif [[ -f "$source" ]]; then
			# Consume the whole ZIP member so pipefail also checks unzip.
			unzip -p "$source" "$file" 2>/dev/null | LC_ALL=C grep -aFx -- "$marker" >/dev/null && return 0
		fi
	done
	return 1
}

is_stock_spotify_binary() {
	perl -ne '$found1 = 1 if /\x00\x73\x6C\x6F\x74\x73\x00/; $found2 = 1 if /\x2D\x70\x72\x65\x72\x6F\x6C\x6C/; END { print "true" if $found1 && $found2 }' "$1" | grep -qx true
}

spotify_build_version() {
	local version
	version=$(LC_ALL=C "$1" --version 2>/dev/null | perl -ne 'print $1 if /\b(1(?:\.[0-9]+){3}\.g[0-9a-f]+)\b/ && !$seen++') || return 1
	[[ -n "$version" ]] || return 1
	printf '%s\n' "$version"
}

spotify_running() {
	local binary="$1" pid executable
	for pid in $(pgrep -u "$UID" -x spotify); do
		executable="$(readlink -- "/proc/$pid/exe" 2>/dev/null)" || continue
		if [[ "$executable" == "$binary" || "$executable" == "$binary (deleted)" ]]; then
			grep -azq '^--type=' "/proc/$pid/cmdline" 2>/dev/null || return 0
		fi
	done
	return 1
}

installation_current() {
	local root="$1" build="$2"
	[[ ! -e "$root/Apps/xpui.spa" &&
		"$build" == "$(read_section_key Backup version)" &&
		-f "$(backup_archive)" &&
		-f "$root/Apps/xpui/extensions/$extension_name" &&
		-f "$root/Apps/xpui/spicetify-routes-$custom_app_name.js" ]]
}

reconcile_before_launch() {
	[[ -f "$config_file" ]] || return 0
	local root build
	root="$(spotify_root)"
	spotify_running "$root/spotify" && return 0
	build="$(spotify_build_version "$root/spotify")" || die "could not identify the Spotify build at $root; check the package and run 'make install-spotify'"
	if ! installation_current "$root" "$build"; then
		SPOTIFY_LAUNCH_RECONCILE=1 make -C "$watchers_dir" install-spotify ||
			die "Spotify patch setup failed. Resolve the error above, then run 'make -C watchers install-spotify' from this repository checkout."
	fi
}

spotx_partial_backup_matches_live_client() {
	local binary="$1" spa="$2" app_backup="$3" live_version backup_version
	[[ -f "$binary" && -x "$binary" && ! -L "$binary" ]] || return 1
	[[ -f "$spa" && ! -L "$spa" ]] || return 1
	[[ -f "$app_backup" && -x "$app_backup" && ! -L "$app_backup" ]] || return 1
	has_spotx_marker "$spa" || return 1
	is_stock_spotify_binary "$binary" && return 1
	is_stock_spotify_binary "$app_backup" || return 1
	live_version=$(spotify_build_version "$binary") || return 1
	backup_version=$(spotify_build_version "$app_backup") || return 1
	[[ "$live_version" == "$backup_version" ]]
}

archive_unneeded_spotx_backup() {
	local root="$1" binary="$1/spotify" spa="$1/Apps/xpui.spa"
	local app_backup="$1/spotify.bak" spa_backup="$1/Apps/xpui.bak" info_backup="$1/Apps/xpui.bak.info"
	local has_app=0 has_spa=0 has_info=0 archive
	[[ -e "$app_backup" || -L "$app_backup" ]] && has_app=1
	[[ -e "$spa_backup" || -L "$spa_backup" ]] && has_spa=1
	[[ -e "$info_backup" || -L "$info_backup" ]] && has_info=1
	(( has_app + has_spa + has_info == 0 )) && return 0
	if has_spotx_marker "$spa" || ! is_stock_spotify_binary "$binary"; then
		if (( has_app == 1 && has_spa == 0 && has_info == 0 )) &&
			spotx_partial_backup_matches_live_client "$binary" "$spa" "$app_backup"; then
			spotx_already_applied=1
			warn "SpotX is already active with a matching stock executable backup; preserving the incomplete backup and skipping SpotX reapplication."
			return 0
		fi
		(( has_app == 1 && has_spa == 1 )) || die "SpotX has an incomplete backup pair in $root. The live client is not confirmed stock; reinstall Spotify before retrying. Existing backup files were left untouched."
		return 0
	fi
	archive="$(mktemp -d "$root/.spotx-orphaned.XXXXXXXX")" || die "could not preserve the incomplete SpotX backup in $root"
	[[ "$has_app" == 0 ]] || mv -- "$app_backup" "$archive/spotify.bak" || die "could not preserve $app_backup"
	[[ "$has_spa" == 0 ]] || mv -- "$spa_backup" "$archive/xpui.bak" || die "could not preserve $spa_backup"
	[[ "$has_info" == 0 ]] || mv -- "$info_backup" "$archive/xpui.bak.info" || die "could not preserve $info_backup"
	printf 'Preserved an incomplete SpotX backup at %s\n' "$archive"
}

ensure_spotify_permissions() {
	local root="$1"
	[[ "$root" == /opt/spotify ]] || die "the passwordless Spotify permission helper is restricted to /opt/spotify; update the sudoers helper for $root"
	(( EUID != 0 )) || die "run 'make install-spotify' as your regular user, without sudo"
	sudo -n /usr/local/bin/dotfiles-spotify-permissions || die "dotfiles sudoers setup is missing; run 'make setup-sudoers' once"
}

run_spotx() (
	set -euo pipefail
	local root="$1" temp_dir script
	temp_dir="$(mktemp -d)"
	trap 'rm -rf -- "$temp_dir"' EXIT
	script="$temp_dir/spotx.sh"
	command -v curl >/dev/null 2>&1 || die "curl is required to download SpotX-Bash"
	printf 'Downloading SpotX-Bash\n'
	curl -q -fsSL --retry 3 "$spotx_bash_url" -o "$script" || die "could not download SpotX-Bash from $spotx_bash_url"
	[[ -s "$script" ]] || die "downloaded SpotX-Bash script is empty"
	printf 'Applying SpotX-Bash to %s\n' "$root"
	bash "$script" -f -P "$root"
)

spicetify_for_build() (
	local build="$1" command="$2" configured_prefs prefs prefs_build temporary original_config temporary_config directory
	configured_prefs="$(read_section_key Setting prefs_path)"
	prefs="${configured_prefs//\$HOME/$HOME}"
	if [[ -z "$prefs" ]]; then
		prefs="${XDG_CONFIG_HOME:-$HOME/.config}/spotify/prefs"
	fi
	prefs_build="$(sed -n 's/^app\.last-launched-version="\([^"]*\)".*/\1/p' "$prefs" 2>/dev/null)" || prefs_build=""
	if [[ "$prefs_build" == "$build" ]]; then
		if [[ "$command" == backup ]]; then
			spicetify --no-restart backup apply
		else
			spicetify --no-restart "$command"
		fi
		return
	fi

	# Spicetify reads the last launched version from prefs. Before the first
	# launch after an upgrade, give it the installed version in a temporary
	# config and keep Spotify's actual preferences intact.
	original_config="$(realpath -- "$config_file")"
	temporary="$(mktemp -d -- "$(dirname -- "$original_config")/.watchers-spotify.XXXXXXXX")"
	trap 'rm -rf -- "$temporary"' EXIT
	for directory in Extensions CustomApps Themes; do
		[[ ! -d "$config_dir/$directory" ]] || ln -s "$config_dir/$directory" "$temporary/$directory"
	done
	temporary_config="$temporary/config-xpui.ini"
	cp -- "$original_config" "$temporary_config"
	printf 'app.last-launched-version="%s"\n' "$build" >"$temporary/prefs"
	write_key prefs_path "$temporary/prefs" "$temporary_config"
	export SPICETIFY_CONFIG="$temporary"
	if [[ "$command" != backup ]]; then
		spicetify --no-restart "$command"
		return
	fi

	spicetify --no-restart backup
	[[ "$(read_section_key Backup version "$temporary_config")" == "$build" ]] || die "Spicetify did not record the installed build ($build)"
	# Commit backup metadata before applying, so an interrupted apply can
	# still restore the new build on the next setup.
	cp -- "$temporary_config" "$temporary/saved.ini"
	write_key prefs_path "$configured_prefs" "$temporary/saved.ini"
	chmod --reference="$original_config" "$temporary/saved.ini"
	mv -fT -- "$temporary/saved.ini" "$original_config"
	spicetify --no-restart apply
)

setup() {
	require_cli
	[[ -f "$config_file" ]] || die "$config_file does not exist; start Spicetify once first"
	local root apps backup_version current_version spotx_already_applied=0
	root="$(spotify_root)"
	apps="$root/Apps"
	backup_version="$(read_section_key Backup version)"
	[[ -x "$root/spotify" && -d "$apps" ]] || die "Spotify was not found at $root; check spotify_path in $config_file"
	current_version="$(spotify_build_version "$root/spotify")" || die "could not identify the Spotify build at $root"
	if [[ "${SPOTIFY_LAUNCH_RECONCILE:-}" == 1 ]]; then
		if spotify_running "$root/spotify" || installation_current "$root" "$current_version"; then
			return 0
		fi
	elif spotify_running "$root/spotify"; then
		die "Quit Spotify, then run 'make install-spotify' again"
	fi
	ensure_spotify_permissions "$root"
	if ! check_writable; then
		die "Spotify files are not writable; run the chmod commands above and retry"
	fi

	if [[ -n "$backup_version" ]]; then
		if [[ ! -f "$apps/xpui.spa" ]]; then
			[[ "$current_version" == "$backup_version" && -f "$(backup_archive)" ]] || die "Spotify's original archive is missing and its Spicetify backup cannot restore $current_version. Reinstall the current Spotify package and run 'make install-spotify'."
			printf 'Restoring the current Spicetify backup before SpotX\n'
			spicetify_for_build "$current_version" restore
		else
			printf 'Spotify is already restored; keeping its current client build\n'
		fi
	fi
	[[ -f "$apps/xpui.spa" ]] || die "Spotify's original Apps/xpui.spa is missing at $apps; reinstall Spotify before continuing"
	if ! check_writable; then
		die "Spotify files are not writable; run the chmod commands above and retry"
	fi
	archive_unneeded_spotx_backup "$root"
	if (( spotx_already_applied == 0 )) && ! has_spotx_marker "$apps/xpui.spa"; then
		run_spotx "$root"
	fi
	has_spotx_marker "$apps/xpui.spa" || die "SpotX's marker is missing in $apps/xpui.spa. Check the SpotX output, then run 'make install-spotify'."

	printf '\nLinking Watchers Spotify files\n'
	link_files
	printf 'Enabling Spicetify entries\n'
	enable_entry extensions "$extension_name"
	enable_entry custom_apps "$custom_app_name"
	if ! check_writable; then
		die "Spotify files are not writable; run the chmod commands above and retry"
	fi
	printf 'Backing up the SpotX client and applying Spicetify\n'
	spicetify_for_build "$current_version" backup
	printf '\nVerifying\n'
	doctor setup
	printf '\nRestart the client to load the changes: spicetify restart\n'
}

apply() {
	require_cli
	link_files >/dev/null
	enable_entry extensions "$extension_name" >/dev/null
	enable_entry custom_apps "$custom_app_name" >/dev/null
	require_apply_prereqs
	local build
	build="$(spotify_build_version "$(spotify_root)/spotify")" || die "could not identify the Spotify build; run 'make install-spotify'"
	[[ "$build" == "$(read_section_key Backup version)" && ! -f "$(apps_dir)/xpui.spa" ]] ||
		die "Spotify needs to be reconciled first. Run 'make install-spotify'."
	spicetify_for_build "$build" apply
	printf '\nVerifying\n'
	doctor
	printf '\nRestart the client to load the changes: spicetify restart\n'
}

unlink_files() {
	local target
	for target in "$config_dir/Extensions/$extension_name" "$config_dir/CustomApps/$custom_app_name"; do
		if [[ -L "$target" ]]; then
			rm -f -- "$target"
			note "removed $target"
		fi
	done
}

uninstall() {
	require_cli
	disable_entry extensions "$extension_name"
	disable_entry custom_apps "$custom_app_name"
	unlink_files
	if [[ -z "$(read_section_key Backup version)" ]] || ! check_writable >/dev/null 2>&1; then
		warn "skipped spicetify apply; run make install-spotify once the client is writable"
		return 0
	fi
	spicetify apply
	printf '\nDisabled Watchers Spotify integration. Restart: spicetify restart\n'
}

case "${1:-doctor}" in
doctor) doctor ;;
setup)
	[[ -d "$config_dir" ]] || die "Spicetify is not configured; run 'spicetify -c' first"
	exec {setup_lock}>"$config_dir/.watchers-spotify.lock"
	flock "$setup_lock"
	setup
	;;
reconcile) reconcile_before_launch ;;
apply) apply ;;
unlink) unlink_files ;;
uninstall) uninstall ;;
*)
	die "unknown command: ${1} (expected doctor|setup|reconcile|apply|unlink|uninstall)"
	;;
esac
