#!/usr/bin/env python3
"""Measure four desktop binaries in fresh, offline X11 sessions on Arch Linux."""

import argparse
import json
from pathlib import Path
from statistics import median
import subprocess
import sys
import time

APPS = ("musicplayer/musicplayer", "everything-search-gui/everything-search",
        "cliphist-gui/cliphist-gui", "mymedia/mymedia")


def memory(pid):
    fields = {}
    for line in Path(f"/proc/{pid}/smaps_rollup").read_text().splitlines():
        key, _, value = line.partition(":")
        if key in {"Pss", "Private_Dirty", "SwapPss"}:
            fields[key] = int(value.split()[0])
    return fields


def measure(apps):
    processes = {}
    windows = {}
    ready = {}
    try:
        start = time.monotonic()
        for app in apps:
            processes[app] = subprocess.Popen(["/apps/" + app], stdout=sys.stderr)
        while len(windows) < len(apps):
            for app, proc in processes.items():
                if proc.poll() is not None or time.monotonic() - start > 20:
                    raise RuntimeError(f"{app} exited or failed to show a window")
                if app in windows:
                    continue
                ids = subprocess.run(["xdotool", "search", "--onlyvisible", "--pid", str(proc.pid)],
                                     capture_output=True, text=True).stdout.split()
                if ids:
                    windows[app] = ids[-1]
                    ready[app] = round((time.monotonic() - start) * 1000)
            time.sleep(.025)
        time.sleep(3)
        rows = {app: dict(memory(proc.pid), ready_ms=ready[app]) for app, proc in processes.items()}
        for width in (960, 1200, 1000):
            for window in windows.values():
                subprocess.run(["xdotool", "windowsize", window, str(width), "720",
                                "mousemove", "--window", window, "125", "95"], check=True)
            time.sleep(.15)
        for app, proc in processes.items():
            rows[app]["resize_Pss"] = memory(proc.pid)["Pss"]
        print(json.dumps(rows))
    finally:
        for proc in processes.values():
            proc.terminate()
        for proc in processes.values():
            try:
                proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()


def sample(tree, apps):
    command = [
        "bwrap", "--unshare-all", "--die-with-parent", "--clearenv", "--ro-bind", "/usr", "/usr",
        "--ro-bind", "/etc", "/etc", "--symlink", "usr/bin", "/bin", "--symlink", "usr/lib", "/lib",
        "--symlink", "usr/lib", "/lib64", "--proc", "/proc", "--dev", "/dev", "--tmpfs", "/tmp",
        "--dir", "/var/lib/xkb", "--dir", "/dev/shm", "--dir", "/tmp/home", "--chdir", "/tmp/home", "--setenv", "HOME", "/tmp/home",
        "--setenv", "__EGL_VENDOR_LIBRARY_FILENAMES", "/usr/share/glvnd/egl_vendor.d/50_mesa.json",
        "--setenv", "LIBGL_ALWAYS_SOFTWARE", "1", "--dir", "/tmp/.X11-unix",
        "--setenv", "PATH", "/usr/bin", "--setenv", "LANG", "C.UTF-8", "--setenv", "QT_QPA_PLATFORM", "xcb",
        "--ro-bind", str(tree.resolve()), "/apps", "--ro-bind", str(Path(__file__).resolve()), "/sample.py",
        "/usr/bin/dbus-run-session", "--", "xvfb-run", "-a", "python3", "/sample.py", *apps,
    ]
    output = subprocess.check_output(command, timeout=50, text=True)
    return json.loads(next(line for line in output.splitlines() if line.startswith("{")))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trees", nargs="+", type=Path, help="staged superbuild directories")
    parser.add_argument("--runs", default=5, type=int)
    parser.add_argument("--solo", action="store_true", help="also measure each app alone")
    args = parser.parse_args()
    for apps in [APPS] + ([(a,) for a in APPS] if args.solo else []):
        runs = {tree: [] for tree in args.trees}
        for n in range(args.runs):
            for tree in (args.trees if n % 2 == 0 else reversed(args.trees)):
                rows = sample(tree, apps)
                runs[tree].append(rows)
                print(json.dumps(dict(tree=tree.name, run=n, apps=rows)), flush=True)
        for tree, samples in runs.items():
            totals = {key: median(reduce(row[key] for row in rows.values()) for rows in samples)
                      for key, reduce in (("Pss", sum), ("Private_Dirty", sum), ("SwapPss", sum),
                                          ("resize_Pss", sum), ("ready_ms", max))}
            print(json.dumps(dict(tree=tree.name, apps=apps, medians=totals)), flush=True)


if __name__ == "__main__":
    if Path(__file__) == Path("/sample.py"):
        measure(sys.argv[1:])
    else:
        main()
