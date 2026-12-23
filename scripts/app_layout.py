"""Resolve the repository root for scripts shipped inside the apps tree."""

from __future__ import annotations

import sys
from pathlib import Path


def repository_root_for_app_tree(apps_root: Path | str) -> Path:
    """Return the enclosing private root only for the known nested checkout.

    A flattened public checkout can itself be named ``apps``. The parent
    ``.agents/common/GUIDELINES.md`` marker distinguishes this repository's
    nested ``apps/`` directory without relying on the checkout's basename.
    """
    root = Path(apps_root).resolve()
    parent = root.parent
    nested_private_checkout = (
        (root / "AGENTS.md").is_file()
        and (root / "release-components.json").is_file()
        and (parent / ".agents/common/GUIDELINES.md").is_file()
    )
    return parent if nested_private_checkout else root


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("usage: app_layout.py APPS_ROOT")
    print(repository_root_for_app_tree(Path(sys.argv[1])))
