#!/usr/bin/env bash
# Keep the package-local CommonUI theme in sync with the shared QML module.
# Plasma may copy a package during installation, so the widget cannot rely on
# a relative import that reaches outside its contents directory.
#
#   sync-theme.sh            copy current shared files into the package
#   sync-theme.sh --check    fail if the package copy has drifted
#   sync-theme.sh --install  also refresh the installed package copy
set -euo pipefail

here="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
apps_root="${APP_ROOT:-${DOTFILES_APPS_REPO:-$(cd -- "$here/../.." && pwd)}}"
source_dir="$apps_root/libs/common-qt-qml/CommonUi"
destination_dir="$here/contents/ui/theme"
data_home="${XDG_DATA_HOME:-$HOME/.local/share}"
installed_dir="$data_home/plasma/plasmoids/org.kde.plasma.eventcalendarfork/contents/ui/theme"
files=(Tokens.qml Theme.qml ThemeAliases.js Button.qml CheckBox.qml ComboBox.qml ScrollBar.qml
       TextArea.qml TextField.qml ToolTip.qml EditorUnderline.qml)

check=0
install=0
for argument in "$@"; do
    case "$argument" in
        --check) check=1 ;;
        --install) install=1 ;;
        *) echo "usage: $0 [--check] [--install]" >&2; exit 2 ;;
    esac
done

status=0
for file in "${files[@]}"; do
    if [[ ! -f "$source_dir/$file" ]]; then
        echo "missing CommonUI module file: $source_dir/$file" >&2
        exit 1
    fi
    if grep -qE 'import "\.\./' "$source_dir/$file"; then
        echo "CommonUI module file $file imports outside its directory" >&2
        exit 1
    fi

    if (( check )); then
        if ! cmp -s -- "$source_dir/$file" "$destination_dir/$file"; then
            echo "drifted: $destination_dir/$file" >&2
            status=1
        fi
    else
        mkdir -p "$destination_dir"
        cp -- "$source_dir/$file" "$destination_dir/$file"
    fi
done

if (( check )); then
    if grep -rnE 'import "(\.\./|/|[[:alpha:]][[:alnum:]+.-]*:)|common-ui' "$destination_dir" --include='*.qml' \
        | grep -vE ':[[:space:]]*import Qt' >/dev/null; then
        echo "the package-local theme must not import files outside its directory:" >&2
        grep -rnE 'import "(\.\./|/|[[:alpha:]][[:alnum:]+.-]*:)|common-ui' "$destination_dir" --include='*.qml' \
            | grep -vE ':[[:space:]]*import Qt' >&2
        status=1
    fi
    if (( status == 0 )); then
        echo "ok: $destination_dir matches $source_dir"
    fi
    exit "$status"
fi

if (( install )); then
    if [[ "$(realpath -m -- "$installed_dir")" == "$(realpath -m -- "$destination_dir")" ]]; then
        echo "installed package already uses the checkout copy: $installed_dir"
    else
        mkdir -p "$installed_dir"
        for file in "${files[@]}"; do
            cp -- "$destination_dir/$file" "$installed_dir/$file"
        done
        echo "updated installed package theme: $installed_dir"
    fi
fi
