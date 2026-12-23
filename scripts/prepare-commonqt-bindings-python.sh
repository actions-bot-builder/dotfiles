#!/usr/bin/env bash
# Prepare a Python venv with the generator matching the system Qt bindings.
set -euo pipefail

if [[ $# -ne 2 ]]; then
  echo "Usage: $0 <system-python> <venv-directory>" >&2
  exit 2
fi

system_python=$1
venv_dir=$2

if [[ ! -x "$system_python" ]]; then
  echo "CommonQt bindings: system Python is not executable: $system_python" >&2
  exit 1
fi

stack_info=$(PYTHONNOUSERSITE=1 "$system_python" - <<'PY'
import sysconfig

import PySide6
import shiboken6
from PySide6.QtCore import qVersion

qt_version = qVersion()
pyside_version = PySide6.__version__
shiboken_version = shiboken6.__version__
if len({qt_version, pyside_version, shiboken_version}) != 1:
    raise SystemExit(
        "CommonQt bindings require matching system Qt, PySide6, and Shiboken6; "
        f"found Qt {qt_version}, PySide6 {pyside_version}, Shiboken6 {shiboken_version}"
    )

print(";".join((qt_version, pyside_version, shiboken_version, sysconfig.get_config_var("SOABI"))))
PY
) || {
  echo "CommonQt bindings: could not read the system Qt/PySide6/Shiboken6 stack from $system_python" >&2
  exit 1
}

IFS=';' read -r qt_version pyside_version shiboken_version python_abi <<<"$stack_info"
if [[ -z "$python_abi" ]]; then
  echo "CommonQt bindings: Python ABI information is missing for $system_python" >&2
  exit 1
fi

mkdir -p "$(dirname "$venv_dir")"
if [[ ! -x "$venv_dir/bin/python" ]]; then
  PYTHONNOUSERSITE=1 "$system_python" -m venv --system-site-packages "$venv_dir"
fi

generator_version=$(PYTHONNOUSERSITE=1 "$venv_dir/bin/python" - <<'PY'
try:
    import shiboken6_generator
except ImportError:
    print("")
else:
    print(shiboken6_generator.__version__)
PY
)

if [[ "$generator_version" != "$qt_version" ]]; then
  echo "CommonQt bindings: selecting shiboken6-generator $qt_version for the system Qt/PySide6 $qt_version stack"
  env -u PIP_TARGET -u PIP_USER -u PIP_PREFIX \
    PYTHONNOUSERSITE=1 PIP_CONFIG_FILE=/dev/null PIP_REQUIRE_VIRTUALENV=1 \
    PIP_DISABLE_PIP_VERSION_CHECK=1 \
    "$venv_dir/bin/python" -m pip install --only-binary=:all: --no-deps --ignore-installed \
    "shiboken6-generator==$qt_version"
fi

PYTHONNOUSERSITE=1 "$venv_dir/bin/python" - <<PY
import pathlib
import site
import PySide6
import shiboken6
import shiboken6_generator
from PySide6.QtCore import qVersion

expected = "$qt_version"
actual = {
    "Qt": qVersion(),
    "PySide6": PySide6.__version__,
    "Shiboken6": shiboken6.__version__,
    "shiboken6-generator": shiboken6_generator.__version__,
}
if site.ENABLE_USER_SITE:
    raise SystemExit("CommonQt bindings: isolated Python environment unexpectedly enables user-site packages")
if any(version != expected for version in actual.values()):
    versions = ", ".join(f"{name} {version}" for name, version in actual.items())
    raise SystemExit(f"CommonQt bindings: expected all components at {expected}; found {versions}")
generator_path = pathlib.Path(shiboken6_generator.__file__).resolve()
venv_path = pathlib.Path("$venv_dir").resolve()
if not generator_path.is_relative_to(venv_path) and "/usr/" not in str(generator_path):
    raise SystemExit(f"CommonQt bindings: generator resolved outside the venv/system paths: {generator_path}")
print(f"CommonQt bindings: Qt/PySide6/Shiboken6/generator {expected}; Python ABI $python_abi")
print(f"CommonQt bindings: using {venv_path}/bin/python")
PY
