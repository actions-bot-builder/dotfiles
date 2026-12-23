#!/usr/bin/env python3
"""Compatibility entry point for the CommonQt API documentation generator."""

from __future__ import annotations

import sys
from pathlib import Path

COMMON_QT_SCRIPTS = Path(__file__).resolve().parents[1] / "libs" / "common-qt" / "scripts"
sys.path.insert(0, str(COMMON_QT_SCRIPTS))

from gen_api_docs import main  # noqa: E402


if __name__ == "__main__":
    sys.exit(main())
