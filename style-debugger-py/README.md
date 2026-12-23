# Style Debugger (PySide6)

This Qt application and CommonUI are licensed under GPL-3.0-or-later; see
[`libs/common-qt/LICENSE`](../libs/common-qt/LICENSE) and its
[`THIRD_PARTY_NOTICES.md`](../libs/common-qt/THIRD_PARTY_NOTICES.md) for asset
and dependency notices.

A PySide6 application that exercises the same CommonQt style contract as the
C++ debugger. It builds its tabs and application windows in Python, loads the
shared `commonui` QStyle plugin, and uses Shiboken bindings for native
components such as `SearchLineEdit`, `MasterDetailView`, `TagChipEditor`,
`PathCompleter`, and `ResizableTextEdit`.

From this repository root, `make -C style-debugger-py install` builds and
installs the user plugin and gallery, and `make -C style-debugger-py test` runs
the in-tree integration tests:

```sh
make -C style-debugger-py install
style-debugger-py
make -C style-debugger-py test
```

Outside that checkout, install CommonUI and run `python3 main.py` against it (see
below). The developer install needs a Python with matching `qt6-base`,
`pyside6`, `shiboken6`, and `shiboken6-generator` packages (same major.minor as
Qt); Python tests require `python-pytest`. Rebuild after upgrading Python or
Qt/PySide6.

The gallery source can also run against a previously installed CommonUI wheel.
Build and install the wheel using the CommonQt package instructions, then run
the app with the matching distro Qt/PySide/KF6 runtime:

```sh
python3 main.py
```

The wheel is distribution-stack-specific, not a generic PyPI wheel. Its helper
adds the package-local style plugin before creating `QApplication`. The
`make -C libs/common-qt wheel-smoke` target checks the built wheel in a
temporary environment with the host's matching system Qt/PySide6 packages. The current tested stack is Qt, PySide6, and Shiboken 6.12.

Python applications can use the plugin and the reusable native components
separately. Set the Qt plugin path before constructing `QApplication` when
the user environment drop-in has not taken effect yet.

```python
import commonui
from PySide6.QtWidgets import QApplication
from commonui_widgets import SearchLineEdit

commonui.prepare_plugin_path()
app = QApplication([])
commonui.install(app)
search = SearchLineEdit("Search the library")
search.setDebounceInterval(200)
search.filterQueued.connect(lambda: print(search.text()))
```

App integration tests live in this repository's `tests/python`.
The CommonQt package runs its library C++ and Python tests independently.

The Python gallery includes the same live theme editor (preview, undo/redo,
reload, and reviewed save), widget tree, component picker, highlight overlay,
and runtime property viewer as the C++ debugger.
