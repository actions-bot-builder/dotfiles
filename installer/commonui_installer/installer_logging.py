"""Append-only installer diagnostics shared by the GUI and its process output."""

from __future__ import annotations

import os
import sys
import threading
from datetime import datetime
from pathlib import Path
from typing import TextIO


class InstallerLog:
    def __init__(self, path: Path, *, stdout: TextIO | None = None) -> None:
        self.path = Path(path)
        self.stdout = stdout
        self._lock = threading.Lock()

    def write(self, level: str, message: object) -> str:
        timestamp = datetime.now().astimezone().isoformat(timespec="seconds")
        lines = str(message).splitlines() or [""]
        rendered = "".join(
            f"{timestamp} {level.upper():7} {line}\n" for line in lines
        )
        with self._lock:
            try:
                self.path.parent.mkdir(parents=True, exist_ok=True)
                flags = os.O_WRONLY | os.O_APPEND | os.O_CREAT
                flags |= getattr(os, "O_NOFOLLOW", 0)
                descriptor = os.open(self.path, flags, 0o600)
                try:
                    os.fchmod(descriptor, 0o600)
                    with os.fdopen(descriptor, "a", encoding="utf-8") as stream:
                        descriptor = -1
                        stream.write(rendered)
                        stream.flush()
                finally:
                    if descriptor >= 0:
                        os.close(descriptor)
            except OSError as error:
                rendered += (
                    f"{timestamp} ERROR   Could not append installer log "
                    f"{self.path}: {error}\n"
                )

            output = self.stdout if self.stdout is not None else sys.stdout
            if output is not None:
                try:
                    output.write(rendered)
                    output.flush()
                except (AttributeError, OSError, ValueError):
                    pass
        return rendered

    def read_all(self) -> str:
        try:
            if self.path.is_symlink():
                return f"Refusing to read installer log symlink: {self.path}\n"
            return self.path.read_text(encoding="utf-8", errors="replace")
        except FileNotFoundError:
            return "No installer log has been written yet.\n"
        except OSError as error:
            return f"Could not read installer log {self.path}: {error}\n"
