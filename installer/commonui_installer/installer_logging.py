"""Append-only installer diagnostics shared by the GUI and its process output."""

from __future__ import annotations

import errno
import os
import stat
import sys
import threading
from datetime import datetime
from pathlib import Path
from typing import TextIO

MAX_LOG_BYTES = 5 * 1024 * 1024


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
                encoded = rendered.encode("utf-8")
                file_contents = encoded[-MAX_LOG_BYTES:]
                descriptor = self._open_regular(os.O_WRONLY | os.O_APPEND | os.O_CREAT)
                size = os.fstat(descriptor).st_size
                if size + len(file_contents) > MAX_LOG_BYTES:
                    os.close(descriptor)
                    descriptor = -1
                    info = self.path.lstat()
                    if not stat.S_ISREG(info.st_mode):
                        raise OSError("installer log must be a regular file")
                    rotated = self.path.with_name(self.path.name + ".1")
                    os.replace(self.path, rotated)
                    descriptor = self._open_regular(os.O_WRONLY | os.O_APPEND | os.O_CREAT)
                try:
                    view = memoryview(file_contents)
                    while view:
                        written = os.write(descriptor, view)
                        if written <= 0:
                            raise OSError("installer log write made no progress")
                        view = view[written:]
                finally:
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

    def _open_regular(self, access: int) -> int:
        flags = access | getattr(os, "O_NOFOLLOW", 0) | getattr(os, "O_NONBLOCK", 0)
        descriptor = os.open(self.path, flags, 0o600)
        try:
            if not stat.S_ISREG(os.fstat(descriptor).st_mode):
                raise OSError("installer log must be a regular file")
            os.fchmod(descriptor, 0o600)
            return descriptor
        except BaseException:
            os.close(descriptor)
            raise

    def read_all(self) -> str:
        try:
            descriptor = os.open(
                self.path,
                os.O_RDONLY
                | getattr(os, "O_NOFOLLOW", 0)
                | getattr(os, "O_NONBLOCK", 0),
            )
            try:
                if not stat.S_ISREG(os.fstat(descriptor).st_mode):
                    return f"Refusing to read non-regular installer log: {self.path}\n"
                with os.fdopen(descriptor, "r", encoding="utf-8", errors="replace") as stream:
                    descriptor = -1
                    return stream.read()
            finally:
                if descriptor >= 0:
                    os.close(descriptor)
        except FileNotFoundError:
            return "No installer log has been written yet.\n"
        except OSError as error:
            if error.errno == errno.ELOOP:
                return f"Refusing to read installer log symlink: {self.path}\n"
            return f"Could not read installer log {self.path}: {error}\n"
