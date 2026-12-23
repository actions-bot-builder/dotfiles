#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 3 ]]; then
  echo "Usage: $0 <commonqt-bindings-build-dir> <commonqt-bindings-source-dir> <system-python>" >&2
  exit 2
fi

build_dir=$1
source_dir=$2
system_python=$3

python_info=$(PYTHONNOUSERSITE=1 "$system_python" - <<'PY'
import site
import sysconfig

print(";".join((site.getusersitepackages(), sysconfig.get_config_var("EXT_SUFFIX"))))
PY
)
IFS=';' read -r install_dir extension_suffix <<<"$python_info"
if [[ -z "$install_dir" || -z "$extension_suffix" ]]; then
  echo "CommonQt bindings: could not determine the system Python install directory/extension suffix" >&2
  exit 1
fi

install_if_changed() {
  local source=$1 destination=$2 mode=$3
  if [[ ! -f "$source" ]]; then
    echo "CommonQt bindings: build artifact is missing: $source" >&2
    exit 1
  fi
  if [[ -f "$destination" ]] && cmp -s "$source" "$destination"; then
    echo "  $(basename "$destination"): unchanged"
    return
  fi

  local destination_dir temporary
  destination_dir=$(dirname "$destination")
  mkdir -p "$destination_dir"
  temporary=$(mktemp "$destination_dir/.$(basename "$destination").XXXXXX")
  trap 'rm -f "$temporary"' RETURN
  install -m "$mode" "$source" "$temporary"
  mv -fT "$temporary" "$destination"
  trap - RETURN
  echo "  $(basename "$destination"): installed"
}

echo "=== Installing CommonQt Python bindings to $install_dir ==="
install_if_changed "$build_dir/commonui_widgets$extension_suffix" \
  "$install_dir/commonui_widgets$extension_suffix" 755
install_if_changed "$build_dir/commonui_widgets.pyi" "$install_dir/commonui_widgets.pyi" 644
install_if_changed "$source_dir/py.typed" "$install_dir/py.typed" 644
install_if_changed "$source_dir/python_commonui.py" "$install_dir/commonui.py" 644
install_if_changed "$source_dir/commonui_plugin.py" "$install_dir/commonui_plugin.py" 644
install_if_changed "$source_dir/commonui_style_contract.py" "$install_dir/commonui_style_contract.py" 644
install_if_changed "$source_dir/commonui_tokens.py" "$install_dir/commonui_tokens.py" 644
