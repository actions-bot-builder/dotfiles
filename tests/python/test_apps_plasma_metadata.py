import json
import subprocess
from pathlib import Path

APP_ROOT = Path(__file__).resolve().parents[2]
METADATA_ROOTS = (
    "kwin-plugins",
    "musicplayer/plasmoids",
    "rclone-go/plasmoids",
)

def tracked_metadata_files():
    try:
        result = subprocess.run(
            ["git", "ls-files", "-z", "--", *METADATA_ROOTS],
            cwd=APP_ROOT,
            check=True,
            capture_output=True,
        )
        paths = [
            APP_ROOT / path.decode("utf-8")
            for path in result.stdout.split(b"\0")
            if path and path.endswith(b"metadata.json")
        ]
        if paths:
            return paths
    except (subprocess.SubprocessError, FileNotFoundError):
        pass

    return [
        p for root in METADATA_ROOTS
        for p in (APP_ROOT / root).rglob("metadata.json")
        if p.is_file()
    ]

def test_plasma_metadata_is_valid_and_declared_entrypoints_exist():
    metadata_files = tracked_metadata_files()
    assert metadata_files, "No tracked Plasma/KWin metadata.json files found"

    for metadata_path in metadata_files:
        metadata = json.loads(metadata_path.read_text(encoding="utf-8"))
        assert isinstance(metadata, dict), f"Metadata root must be an object: {metadata_path}"

        plugin = metadata.get("KPlugin", {})
        assert isinstance(plugin, dict), f"KPlugin must be an object: {metadata_path}"
        plugin_id = plugin.get("Id")
        assert plugin_id is None or isinstance(plugin_id, str), (
            f"KPlugin.Id must be a string when present: {metadata_path}"
        )

        entrypoint = metadata.get("X-Plasma-MainScript") or plugin.get("MainScript")
        if entrypoint:
            candidates = (
                metadata_path.parent / "contents" / entrypoint,
                metadata_path.parent / entrypoint,
                metadata_path.parent.parent / "contents" / entrypoint,
            )
            assert any(path.is_file() for path in candidates), (
                f"Declared entrypoint {entrypoint!r} is missing for {metadata_path}"
            )
