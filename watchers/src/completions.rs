//! Static bash completion script printed by `watchers completion bash`.
//!
//! The script completes commands, subcommands and options, and asks
//! `watchers mail accounts` for configured Gmail account names so account
//! arguments complete without parsing JSONC in shell code.

pub fn bash_completion() -> &'static str {
    r#"_watchers_complete() {
  local cur prev cmd sub cmd_idx sub_idx i arg_count accounts bin
  local -a global_flags
  COMPREPLY=()
  cur="${COMP_WORDS[COMP_CWORD]}"
  prev="${COMP_WORDS[COMP_CWORD-1]}"
  bin="${COMP_WORDS[0]:-watchers}"

  global_flags=(-d --debug -h --help -V --version)

  case "$prev" in
    --state-file)
      COMPREPLY=( $(compgen -f -- "$cur") )
      return 0
      ;;
    --fallback-interval|--class|--pname|--caption|--name|--pid|--hours)
      return 0
      ;;
  esac

  cmd=""
  cmd_idx=-1
  i=1
  while (( i < COMP_CWORD )); do
    case "${COMP_WORDS[i]}" in
      -d|--debug|-h|--help|-V|--version)
        (( i += 1 ))
        continue
        ;;
    esac
    cmd="${COMP_WORDS[i]}"
    cmd_idx=$i
    break
  done

  if [[ -z "$cmd" ]]; then
    if [[ "$cur" == -* ]]; then
      COMPREPLY=( $(compgen -W "${global_flags[*]}" -- "$cur") )
    else
      COMPREPLY=( $(compgen -W "daemon focus app taskbar hydration diskio mail gmail media music chrome-cache openlinkhub logitech plasmoids userscripts media-menu --media toggle vol+ vol-up vol- vol-down completion version help" -- "$cur") )
    fi
    return 0
  fi

  sub=""
  sub_idx=-1
  i=$((cmd_idx + 1))
  while (( i < COMP_CWORD )); do
    case "${COMP_WORDS[i]}" in
      -d|--debug|-h|--help)
        (( i += 1 ))
        continue
        ;;
      --state-file|--fallback-interval|--class|--pname|--caption|--name|--pid|--hours)
        (( i += 2 ))
        continue
        ;;
      -*)
        (( i += 1 ))
        continue
        ;;
    esac
    sub="${COMP_WORDS[i]}"
    sub_idx=$i
    break
  done

  case "$cmd" in
    focus)
      if [[ -z "$sub" ]]; then
        COMPREPLY=( $(compgen -W "daemon notify decide help -h --help" -- "$cur") )
      elif [[ "$sub" == "decide" && "$cur" == -* ]]; then
        COMPREPLY=( $(compgen -W "--class --pname --caption --name --pid" -- "$cur") )
      fi
      ;;
    app)
      if [[ -z "$sub" ]]; then
        COMPREPLY=( $(compgen -W "daemon toggle vol+ vol- vol-up vol-down help -h --help" -- "$cur") )
      fi
      ;;
    taskbar)
      if [[ -z "$sub" && "$cur" != -* ]]; then
        COMPREPLY=( $(compgen -W "daemon watch once status doctor self-test help" -- "$cur") )
      elif [[ "$cur" == -* ]]; then
        COMPREPLY=( $(compgen -W "--state-file --fallback-interval --dry-run --json" -- "$cur") )
      fi
      ;;
    hydration)
      if [[ -z "$sub" && "$cur" != -* ]]; then
        COMPREPLY=( $(compgen -W "daemon status trigger help" -- "$cur") )
      fi
      ;;
    diskio)
      if [[ -z "$sub" && "$cur" != -* ]]; then
        COMPREPLY=( $(compgen -W "daemon once help" -- "$cur") )
      fi
      ;;
    mail|gmail)
      if [[ -z "$sub" ]]; then
        if [[ "$cur" == -* ]]; then
          COMPREPLY=( $(compgen -W "-d --debug -h --help" -- "$cur") )
        else
          COMPREPLY=( $(compgen -W "daemon view accounts help" -- "$cur") )
        fi
      elif [[ "$cur" == -* ]]; then
        COMPREPLY=( $(compgen -W "-d --debug -h --help" -- "$cur") )
      elif [[ "$sub" == "view" ]]; then
        arg_count=0
        i=$((sub_idx + 1))
        while (( i < COMP_CWORD )); do
          case "${COMP_WORDS[i]}" in
            -d|--debug|-h|--help) ;;
            -*) ;;
            *) arg_count=$((arg_count + 1)) ;;
          esac
          (( i += 1 ))
        done
        if (( arg_count == 0 )); then
          accounts="$("$bin" mail accounts 2>/dev/null | tr '\n' ' ')"
          COMPREPLY=( $(compgen -W "$accounts" -- "$cur") )
        fi
      fi
      ;;
    media)
      if [[ -z "$sub" && "$cur" != -* ]]; then
        COMPREPLY=( $(compgen -W "daemon bridge menu list cmd install-host help" -- "$cur") )
      fi
      ;;
    music)
      if [[ -z "$sub" && "$cur" != -* ]]; then
        COMPREPLY=( $(compgen -W "import-v1 status" -- "$cur") )
      elif [[ "$sub" == "import-v1" ]]; then
        COMPREPLY=( $(compgen -f -- "$cur") )
      fi
      ;;
    chrome-cache)
      if [[ -z "$sub" && "$cur" != -* ]]; then
        COMPREPLY=( $(compgen -W "daemon once help" -- "$cur") )
      fi
      ;;
    openlinkhub)
      if [[ -z "$sub" && "$cur" != -* ]]; then
        COMPREPLY=( $(compgen -W "daemon once help" -- "$cur") )
      fi
      ;;
    logitech)
      if [[ -z "$sub" && "$cur" != -* ]]; then
        COMPREPLY=( $(compgen -W "daemon once rgb help" -- "$cur") )
      elif [[ "$sub" == "rgb" && "$cur" != -* ]]; then
        COMPREPLY=( $(compgen -W "off default" -- "$cur") )
      fi
      ;;
    completion)
      if [[ -z "$sub" && "$cur" != -* ]]; then
        COMPREPLY=( $(compgen -W "bash" -- "$cur") )
      fi
      ;;
  esac
}
complete -F _watchers_complete watchers
"#
}
