pub fn bash_completion() -> &'static str {
    r#"_commonui_installer_complete() {
  local cur prev cmd i
  local -a global_flags pass_opts
  COMPREPLY=()
  cur="${COMP_WORDS[COMP_CWORD]}"
  prev="${COMP_WORDS[COMP_CWORD-1]}"

  global_flags=(--repo --data-home --install-dir --apps-root --manifest --release-script --github-api-base --skip-release-check --version --help)

  case "$prev" in
    --data-home|--install-dir|--apps-root|--manifest|--release-script|--private|--sync|--zettelkasten)
      COMPREPLY=( $(compgen -d -- "$cur") )
      return 0
      ;;
    --repo|--hours|--github-api-base)
      return 0
      ;;
  esac

  cmd=""
  pass_opts=()
  i=1
  while (( i < COMP_CWORD )); do
    case "${COMP_WORDS[i]}" in
      --repo|--data-home|--install-dir|--apps-root|--manifest|--release-script|--github-api-base)
        if (( i + 1 < COMP_CWORD )); then
          pass_opts+=("${COMP_WORDS[i]}" "${COMP_WORDS[i+1]}")
        fi
        (( i += 2 ))
        continue
        ;;
      --repo=*|--data-home=*|--install-dir=*|--apps-root=*|--manifest=*|--release-script=*|--github-api-base=*)
        pass_opts+=("${COMP_WORDS[i]}")
        ;;
      --skip-release-check)
        ;;
      -*)
        ;;
      *)
        if [[ -z "$cmd" ]]; then
          cmd="${COMP_WORDS[i]}"
        fi
        ;;
    esac
    (( i += 1 ))
  done

  if [[ -z "$cmd" ]]; then
    local commands="install-self daemon sync install check-updates reinstall-all update self-update updates available-updates status refresh stop list-apps logs save-paths set-login-check add-missing-env setup-plasmoids setup-themes sync-desktop sudo-password completion launch-app version help"
    if [[ "$cur" == -* ]]; then
      COMPREPLY=( $(compgen -W "${global_flags[*]}" -- "$cur") )
    else
      COMPREPLY=( $(compgen -W "$commands" -- "$cur") )
    fi
    return 0
  fi

  case "$cmd" in
    sync)
      local apps
      apps="$(commonui-installer "${pass_opts[@]}" list-apps 2>/dev/null | tr '\n' ' ')"
      COMPREPLY=( $(compgen -W "all outdated updates reinstall-all ${apps}" -- "$cur") )
      ;;
    install)
      local apps
      apps="$(commonui-installer "${pass_opts[@]}" list-apps 2>/dev/null | tr '\n' ' ')"
      COMPREPLY=( $(compgen -W "${apps}" -- "$cur") )
      ;;
    install-self)
      COMPREPLY=( $(compgen -W "--no-systemd --force" -- "$cur") )
      ;;
    updates|available-updates)
      COMPREPLY=( $(compgen -W "--json --refresh --standalone" -- "$cur") )
      ;;
    update|self-update)
      COMPREPLY=( $(compgen -W "--check-only --force --standalone" -- "$cur") )
      ;;
    setup-plasmoids)
      COMPREPLY=( $(compgen -W "--dry-run --repair" -- "$cur") )
      ;;
    setup-themes)
      COMPREPLY=( $(compgen -W "--dry-run --replace-foreign-links" -- "$cur") )
      ;;
    logs)
      COMPREPLY=( $(compgen -W "--hours --all" -- "$cur") )
      ;;
    sudo-password)
      COMPREPLY=( $(compgen -W "set status clear" -- "$cur") )
      ;;
    save-paths)
      COMPREPLY=( $(compgen -W "--private --sync --zettelkasten" -- "$cur") )
      ;;
    set-login-check)
      COMPREPLY=( $(compgen -W "on off" -- "$cur") )
      ;;
    completion)
      COMPREPLY=( $(compgen -W "bash" -- "$cur") )
      ;;
    daemon)
      COMPREPLY=( $(compgen -W "${global_flags[*]}" -- "$cur") )
      ;;
  esac
}
complete -F _commonui_installer_complete commonui-installer
"#
}
