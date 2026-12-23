# Source this file from ~/.bashrc to complete the root Makefile's APP, CPU, and
# DEV assignments (make build APP=<Tab>, make test CPU=<Tab>) while keeping
# bash-completion's standard make target and option completion intact.

_DOTFILES_MAKE_REPO_ROOT="$(cd -P -- "$(dirname -- "${BASH_SOURCE[0]}")/.." 2>/dev/null && pwd)"

_dotfiles_make_load_upstream() {
	if declare -F _comp_cmd_make >/dev/null || declare -F _make >/dev/null; then
		return 0
	fi
	if [[ -n "${_dotfiles_make_upstream_attempted:-}" ]]; then
		return 1
	fi
	_dotfiles_make_upstream_attempted=1

	if declare -F _comp_load >/dev/null; then
		_comp_load make || true
	elif declare -F __load_completion >/dev/null; then
		__load_completion make || true
	elif declare -F _completion_loader >/dev/null; then
		_completion_loader make || true
	fi

	# Loading the upstream make completion runs `complete -F ... make`, so
	# re-attach our wrapper right afterward.
	complete -F _dotfiles_make_complete make

	declare -F _comp_cmd_make >/dev/null || declare -F _make >/dev/null
}

_dotfiles_make_is_root_makefile() {
	local repo_root="$1"
	[[ -n "$repo_root" ]] || return 1

	local make_dir="."
	local make_file=""
	local i=1
	while ((i < COMP_CWORD)); do
		case "${COMP_WORDS[i]}" in
		-C | --directory)
			if ((i + 1 < COMP_CWORD)); then
				if [[ "${COMP_WORDS[i + 1]}" == "=" && $((i + 2)) -lt COMP_CWORD ]]; then
					make_dir="${COMP_WORDS[i + 2]}"
					((i += 3))
					continue
				fi
				make_dir="${COMP_WORDS[i + 1]}"
				((i += 2))
				continue
			fi
			;;
		-C*)
			make_dir="${COMP_WORDS[i]#-C}"
			;;
		--directory=*)
			make_dir="${COMP_WORDS[i]#--directory=}"
			;;
		-f | --file | --makefile)
			if ((i + 1 < COMP_CWORD)); then
				if [[ "${COMP_WORDS[i + 1]}" == "=" && $((i + 2)) -lt COMP_CWORD ]]; then
					make_file="${COMP_WORDS[i + 2]}"
					((i += 3))
					continue
				fi
				make_file="${COMP_WORDS[i + 1]}"
				((i += 2))
				continue
			fi
			;;
		-f*)
			make_file="${COMP_WORDS[i]#-f}"
			;;
		--file=* | --makefile=*)
			make_file="${COMP_WORDS[i]#*=}"
			;;
		esac
		((i++))
	done

	if [[ "$make_dir" == "~" ]]; then
		make_dir="$HOME"
	elif [[ "$make_dir" == "~/"* ]]; then
		make_dir="$HOME/${make_dir#~/}"
	fi

	local resolved_dir
	resolved_dir="$(cd -P -- "$make_dir" 2>/dev/null && pwd)" || return 1

	if [[ -n "$make_file" ]]; then
		if [[ "$make_file" == "~" ]]; then
			make_file="$HOME"
		elif [[ "$make_file" == "~/"* ]]; then
			make_file="$HOME/${make_file#~/}"
		elif [[ "$make_file" != /* ]]; then
			make_file="$resolved_dir/$make_file"
		fi
		local resolved_file_dir
		resolved_file_dir="$(cd -P -- "$(dirname -- "$make_file")" 2>/dev/null && pwd)" || return 1
		[[ "$resolved_file_dir/$(basename -- "$make_file")" == "$repo_root/Makefile" ]]
		return
	fi

	[[ "$resolved_dir" == "$repo_root" ]]
}

_dotfiles_make_complete() {
	local line="${COMP_LINE:0:${COMP_POINT:-${#COMP_LINE}}}"
	local current="${line##*[[:space:]]}"
	local repo_root="${_DOTFILES_MAKE_REPO_ROOT:-$(cd -P -- "$(dirname -- "${BASH_SOURCE[0]}")/.." 2>/dev/null && pwd)}"
	local assign_prefix=""
	local raw_val list_prefix item_prefix value
	local -a apps=()
	COMPREPLY=()

	# If '=' is in COMP_WORDBREAKS (bash default), readline breaks the word at
	# '=' and expects COMPREPLY values WITHOUT the 'VAR=' prefix; otherwise it
	# replaces the whole 'VAR=...' token and needs the prefix included.
	if [[ "$COMP_WORDBREAKS" != *=* ]]; then
		assign_prefix="${current%%=*}="
	fi

	if _dotfiles_make_is_root_makefile "$repo_root"; then
		case "$current" in
		APP=*)
			raw_val="${current#APP=}"
			if [[ "$raw_val" == *,* ]]; then
				item_prefix="${raw_val##*,}"
				list_prefix="${raw_val%"$item_prefix"}"
			else
				item_prefix="$raw_val"
				list_prefix=""
			fi
			mapfile -t apps < <(
				python3 "$repo_root/scripts/app_build.py" list --all 2>/dev/null |
					cut -f1
			)
			for value in "${apps[@]}"; do
				[[ -n "$list_prefix" && ",$list_prefix" == *",$value,"* ]] && continue
				[[ "$value" == "$item_prefix"* ]] && COMPREPLY+=("${assign_prefix}${list_prefix}${value}")
			done
			return 0
			;;
		CPU=*)
			raw_val="${current#CPU=}"
			for value in native intel13 intel11 amd5700u; do
				[[ "$value" == "$raw_val"* ]] && COMPREPLY+=("${assign_prefix}${value}")
			done
			return 0
			;;
		DEV=*)
			raw_val="${current#DEV=}"
			for value in 0 1; do
				[[ "$value" == "$raw_val"* ]] && COMPREPLY+=("${assign_prefix}${value}")
			done
			return 0
			;;
		esac
	fi

	if _dotfiles_make_load_upstream; then
		if declare -F _comp_cmd_make >/dev/null; then
			_comp_cmd_make "$@"
		elif declare -F _make >/dev/null; then
			_make "$@"
		fi
	fi

	if _dotfiles_make_is_root_makefile "$repo_root"; then
		case "$current" in
		A | AP | APP) COMPREPLY+=("APP=") ;;
		C | CP | CPU) COMPREPLY+=("CPU=") ;;
		D | DE | DEV) COMPREPLY+=("DEV=") ;;
		esac
		if [[ ${#COMPREPLY[@]} -eq 1 && "${COMPREPLY[0]}" == *= ]]; then
			compopt -o nospace 2>/dev/null || true
		fi
	fi
}

_dotfiles_make_load_upstream >/dev/null 2>&1 || true
complete -F _dotfiles_make_complete make
