#!/usr/bin/env python3
"""Run clang-tidy on changed files represented in the compile database."""

import json
from pathlib import Path
import subprocess
import sys

build = Path(sys.argv[1])
database = json.loads((build / "compile_commands.json").read_text())
compiled = {
    (Path(entry["directory"]) / entry["file"]).resolve() for entry in database
}
changed = [Path(line.strip()).resolve() for line in sys.stdin if line.strip()]
missing = [str(path.relative_to(Path.cwd())) for path in changed if path not in compiled]
if missing:
    sys.exit("Missing compile commands:\n" + "\n".join(missing))
if changed:
    subprocess.run(["clang-tidy", "-p", str(build), "--quiet", *changed], check=True)
