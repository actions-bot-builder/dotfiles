from pathlib import Path

from scripts.collect_snapshot_artifacts import collect_snapshot_artifacts


def test_collects_all_comparison_files_and_logs_from_snapshot_failures(tmp_path: Path):
    temp_root = tmp_path / "runner-temp"
    workspace = tmp_path / "workspace"
    failure = temp_root / "dotfiles-snapshot-tmp" / "debugger-snapshot-tab-123"
    failure.mkdir(parents=True)
    workspace.mkdir()
    for filename in ("actual.png", "baseline.png", "cpp-reference.png", "fixture.qml", "render.qml", "render.log"):
        (failure / filename).write_text(filename, encoding="utf-8")
    unrelated = workspace / "normal-build-output"
    unrelated.mkdir()
    (unrelated / "output.txt").write_text("not a snapshot", encoding="utf-8")

    output = workspace / ".snapshot-failures"
    copied = collect_snapshot_artifacts([temp_root, workspace], output)

    assert len(copied) == 1
    copied_failure = output / "runner-temp" / "dotfiles-snapshot-tmp" / failure.name
    assert {path.name for path in copied_failure.iterdir()} == {
        "actual.png",
        "baseline.png",
        "cpp-reference.png",
        "fixture.qml",
        "render.qml",
        "render.log",
    }
    for source in failure.iterdir():
        assert (copied_failure / source.name).read_text(encoding="utf-8") == source.name

    # A second collection represents a CI rerun and must not absorb the prior
    # staging directory while scanning the workspace root.
    copied_again = collect_snapshot_artifacts([temp_root, workspace], output)
    assert len(copied_again) == 1


def test_collection_removes_stale_output_when_no_failures_remain(tmp_path: Path):
    root = tmp_path / "runner-temp"
    root.mkdir()
    output = tmp_path / "workspace" / ".snapshot-failures"
    stale = output / "old" / "debugger-snapshot-stale"
    stale.mkdir(parents=True)
    (stale / "actual.png").write_text("old", encoding="utf-8")

    assert collect_snapshot_artifacts([root], output) == []
    assert not output.exists()


def test_collects_each_snapshot_harness_directory_family(tmp_path: Path):
    root = tmp_path / "artifacts"
    directory_names = (
        "commonui-snapshot-test",
        "commonui-item-snapshot-test",
        "commonui-item-diff-test",
        "style-gallery-snapshot-test",
        "debugger-snapshot-test",
        "debugger-reference-test",
        "slint-snapshot-test",
        "slint-reference-test",
        "slint-item-diff-test",
        "commonui-wails-color-diff-test",
    )
    for name in directory_names:
        artifact = root / name
        artifact.mkdir(parents=True)
        (artifact / "comparison.txt").write_text(name, encoding="utf-8")

    copied = collect_snapshot_artifacts([root], tmp_path / "collected")

    assert len(copied) == len(directory_names)
    assert {path.name for path in copied} == set(directory_names)
