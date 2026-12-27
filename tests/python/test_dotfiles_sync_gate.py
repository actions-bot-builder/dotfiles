import fcntl
import json
import os
from pathlib import Path
import shlex
import shutil
import signal
import subprocess
import sys
import time

import pytest

REPO_ROOT = Path(__file__).resolve().parents[2]
GATE_SCRIPT = REPO_ROOT / "scripts" / "dotfiles_sync_gate.py"
STATE_DIRECTORY = "commonui-apps-launcher"
MARKER_FILENAME = "dotfiles-sync-ready.json"
REAL_GIT = shutil.which("git") or "git"

def base_env():
    environment = os.environ.copy()
    environment.update(
        {
            "GIT_AUTHOR_NAME": "Gate Test",
            "GIT_AUTHOR_EMAIL": "gate-test@example.invalid",
            "GIT_COMMITTER_NAME": "Gate Test",
            "GIT_COMMITTER_EMAIL": "gate-test@example.invalid",
            "XDG_SESSION_ID": "synthetic-session",
        }
    )
    return environment

def run_git(cwd, *args, env=None, check=True):
    result = subprocess.run(
        [REAL_GIT, "-C", str(cwd), *args],
        env=base_env() if env is None else env,
        capture_output=True,
        text=True,
        check=False,
    )
    if check and result.returncode != 0:
        raise AssertionError(
            f"git {' '.join(args)} failed in {cwd}: {result.stdout}\n{result.stderr}"
        )
    return result.stdout.strip()

def init_repo(tmp_path, *, files=None):
    environment = base_env()
    remote = tmp_path / "remote.git"
    repo = tmp_path / "repo"
    run_git(tmp_path, "init", "--bare", "-q", str(remote), env=environment)
    run_git(tmp_path, "clone", "-q", str(remote), str(repo), env=environment)
    run_git(repo, "checkout", "-q", "-b", "main", env=environment)
    for name, contents in (files or {"data.txt": "base\n"}).items():
        target = repo / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(contents, encoding="utf-8")
    run_git(repo, "add", "-A", env=environment)
    run_git(repo, "commit", "-q", "-m", "initial", env=environment)
    run_git(repo, "push", "-q", "-u", "origin", "main", env=environment)
    return remote, repo, environment

def update_remote(tmp_path, remote, relative, contents, *, env):
    other = tmp_path / "other"
    if not other.exists():
        run_git(tmp_path, "clone", "-q", str(remote), str(other), env=env)
        run_git(other, "checkout", "-q", "-B", "main", "origin/main", env=env)
    target = other / relative
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(contents, encoding="utf-8")
    run_git(other, "add", "-A", env=env)
    run_git(other, "commit", "-q", "-m", "remote update", env=env)
    run_git(other, "push", "-q", "origin", "main", env=env)
    return run_git(other, "rev-parse", "HEAD", env=env)

def marker_path(environment):
    return Path(environment["XDG_STATE_HOME"]) / STATE_DIRECTORY / MARKER_FILENAME

def write_marker(environment, payload):
    path = marker_path(environment)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(payload), encoding="utf-8")
    return path

def actual_boot_id():
    return Path("/proc/sys/kernel/random/boot_id").read_text(encoding="ascii").strip()

def gate_env(repo=None, **updates):
    environment = base_env()
    if repo is not None:
        environment["DOTFILES_SYNC_REPO"] = str(repo)
    environment.update(updates)
    return environment

def gate_command(repo, *arguments):
    command = [sys.executable, str(GATE_SCRIPT), "--app", "gate-test"]
    if repo is not None:
        command.extend(["--repo", str(repo)])
    command.extend(arguments)
    return command

def run_gate(repo, *arguments, env=None, timeout=30):
    return subprocess.run(
        gate_command(repo, *arguments),
        env=gate_env(repo) if env is None else env,
        capture_output=True,
        text=True,
        timeout=timeout,
        check=False,
    )

def sentinel_command(sentinel):
    code = (
        "import pathlib, sys; "
        f"pathlib.Path({str(sentinel)!r}).write_text('ran', encoding='utf-8')"
    )
    return ["--", sys.executable, "-c", code]

def fake_git_dir(tmp_path, body):
    directory = tmp_path / "fake-bin"
    directory.mkdir(exist_ok=True)
    script = directory / "git"
    script.write_text(
        "#!/bin/sh\n"
        f"REAL_GIT={shlex.quote(REAL_GIT)}\n"
        + body
        + '\nexec "$REAL_GIT" "$@"\n',
        encoding="utf-8",
    )
    script.chmod(0o755)
    return directory

def with_fake_git(environment, fake_dir):
    updated = environment.copy()
    updated["PATH"] = f"{fake_dir}{os.pathsep}{updated.get('PATH', os.defpath)}"
    return updated

def test_gate_syncs_before_exec_and_pushes_local_changes(tmp_path):
    remote, repo, environment = init_repo(tmp_path)
    remote_revision = update_remote(
        tmp_path, remote, "data.txt", "remote\n", env=environment
    )
    (repo / "local.txt").write_text("local\n", encoding="utf-8")
    (repo / "keep.txt").write_text("preserved\n", encoding="utf-8")
    output = tmp_path / "exec-observed.json"
    code = (
        "import json, os, pathlib, sys\n"
        "repo = pathlib.Path(os.environ['DOTFILES_SYNC_REPO'])\n"
        "marker = pathlib.Path(os.environ['XDG_STATE_HOME']) / "
        f"{STATE_DIRECTORY!r} / {MARKER_FILENAME!r}\n"
        "payload = {\n"
        "  'data': (repo / 'data.txt').read_text().strip(),\n"
        "  'local': (repo / 'local.txt').read_text().strip(),\n"
        "  'keep': (repo / 'keep.txt').read_text().strip(),\n"
        "  'marker': json.loads(marker.read_text()),\n"
        "  'args': sys.argv[1:],\n"
        "}\n"
        "pathlib.Path(os.environ['GATE_OUTPUT']).write_text(json.dumps(payload))\n"
    )
    env = gate_env(
        repo,
        XDG_SESSION_ID="synthetic-session",
        GATE_OUTPUT=str(output),
    )
    result = subprocess.run(
        [
            sys.executable,
            str(GATE_SCRIPT),
            "--app",
            "mymedia",
            "--repo",
            str(repo),
            "--timeout",
            "20",
            "--",
            sys.executable,
            "-c",
            code,
            "tail-arg",
        ],
        env=env,
        capture_output=True,
        text=True,
        check=False,
        timeout=30,
    )
    assert result.returncode == 0, result.stderr
    observed = json.loads(output.read_text(encoding="utf-8"))
    head = run_git(repo, "rev-parse", "HEAD", env=environment)
    assert observed["data"] == "remote"
    assert observed["local"] == "local"
    assert observed["keep"] == "preserved"
    assert observed["args"] == ["tail-arg"]
    assert observed["marker"]["result"] == "success"
    assert observed["marker"]["revision"] == head
    assert observed["marker"]["repo"] == str(repo)
    assert observed["marker"]["boot_id"] == actual_boot_id()
    assert observed["marker"]["session_id"] == "synthetic-session"
    assert observed["marker"]["schema_version"] == 1
    assert head != remote_revision
    assert run_git(tmp_path, "--git-dir", str(remote), "rev-parse", "main", env=environment) == head
    assert run_git(repo, "status", "--porcelain", env=environment) == ""
    assert "Auto-sync from" in run_git(repo, "log", "-1", "--format=%s", env=environment)

def test_successful_boot_sync_caches_readiness_for_later_launches(tmp_path):
    remote, repo, _environment = init_repo(tmp_path)
    count_file = tmp_path / "fetch-count"
    fake = fake_git_dir(
        tmp_path,
        'if [ "$1" = "-C" ] && [ "$3" = "fetch" ]; then\n'
        '  echo fetch >> "$GATE_COUNT_FILE"\n'
        "fi",
    )
    environment = with_fake_git(
        gate_env(repo, XDG_SESSION_ID="session-one", GATE_COUNT_FILE=str(count_file)),
        fake,
    )
    first_child = tmp_path / "first-child"
    first = run_gate(
        repo,
        "--timeout",
        "20",
        *sentinel_command(first_child),
        env=environment,
    )
    assert first.returncode == 0, first.stderr
    assert first_child.exists()
    assert count_file.read_text(encoding="utf-8").splitlines() == ["fetch"]

    failing_fake = fake_git_dir(
        tmp_path,
        'if [ "$1" = "-C" ] && [ "$3" = "fetch" ]; then\n'
        '  echo fetch >> "$GATE_COUNT_FILE"\n'
        '  echo "fatal: Could not resolve host: github.com" >&2\n'
        "  exit 128\n"
        "fi",
    )
    later_environment = with_fake_git(
        gate_env(repo, XDG_SESSION_ID="session-two", GATE_COUNT_FILE=str(count_file)),
        failing_fake,
    )
    (repo / "local-note.txt").write_text("uncommitted local edit\n", encoding="utf-8")
    dirty_child = tmp_path / "dirty-child"
    dirty = run_gate(
        repo,
        "--timeout",
        "20",
        *sentinel_command(dirty_child),
        env=later_environment,
    )
    assert dirty.returncode == 0, dirty.stderr
    assert dirty_child.exists()
    assert (repo / "local-note.txt").read_text(encoding="utf-8") == "uncommitted local edit\n"
    assert count_file.read_text(encoding="utf-8").splitlines() == ["fetch"]

    run_git(repo, "config", "user.name", "Gate Test", env=environment)
    run_git(repo, "config", "user.email", "gate-test@example.invalid", env=environment)
    run_git(repo, "add", "local-note.txt", env=environment)
    run_git(repo, "commit", "-q", "-m", "local commit", env=environment)
    ahead_child = tmp_path / "ahead-child"
    ahead = run_gate(
        repo,
        "--timeout",
        "20",
        *sentinel_command(ahead_child),
        env=later_environment,
    )
    assert ahead.returncode == 0, ahead.stderr
    assert ahead_child.exists()
    assert count_file.read_text(encoding="utf-8").splitlines() == ["fetch"]
    marker = json.loads(marker_path(later_environment).read_text(encoding="utf-8"))
    assert marker["result"] == "success"
    assert marker["boot_id"] == actual_boot_id()

def test_concurrent_launchers_coalesce_into_one_sync(tmp_path, monkeypatch):
    remote, repo, _environment = init_repo(tmp_path)
    fake = fake_git_dir(
        tmp_path,
        'if [ "$1" = "-C" ] && [ "$3" = "fetch" ]; then\n'
        '  echo fetch >> "$GATE_COUNT_FILE"\n'
        "  sleep 1.2\n"
        "fi",
    )
    count_file = tmp_path / "fetch-count"
    environment = with_fake_git(
        gate_env(repo, GATE_COUNT_FILE=str(count_file)),
        fake,
    )
    processes = [
        subprocess.Popen(
            gate_command(repo, "--timeout", "20"),
            env=environment,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        for _ in range(3)
    ]
    results = [process.communicate(timeout=30) + (process.returncode,) for process in processes]
    for stdout, stderr, returncode in results:
        assert returncode == 0, stderr
        assert stdout == ""
    lines = count_file.read_text(encoding="utf-8").splitlines()
    assert len(lines) == 1, f"expected one shared fetch, got {lines}"
    marker = json.loads(marker_path(environment).read_text(encoding="utf-8"))
    assert marker["result"] == "success"
    assert len(marker["revision"]) == 40

@pytest.mark.parametrize(
    ("name", "body", "expected"),
    [
        (
            "authentication",
            'if [ "$1" = "-C" ] && [ "$3" = "fetch" ]; then\n'
            '  echo "fatal: Authentication failed for https://example.invalid/repo.git" >&2\n'
            "  exit 128\n"
            "fi",
            "Authentication failed",
        ),
        (
            "network",
            'if [ "$1" = "-C" ] && [ "$3" = "fetch" ]; then\n'
            '  echo "fatal: unable to access https://example.invalid/repo.git/: Could not resolve host: example.invalid" >&2\n'
            "  exit 128\n"
            "fi",
            "Could not resolve host",
        ),
        (
            "timeout",
            'if [ "$1" = "-C" ] && [ "$3" = "fetch" ]; then\n'
            "  sleep 5\n"
            "fi",
            "timed out",
        ),
    ],
)
def test_sync_failures_block_exec_and_preserve_working_tree(tmp_path, name, body, expected):
    remote, repo, _environment = init_repo(tmp_path)
    (repo / "keep.txt").write_text("preserve me\n", encoding="utf-8")
    before = run_git(repo, "rev-parse", "HEAD")
    fake = fake_git_dir(tmp_path, body)
    environment = with_fake_git(gate_env(repo), fake)
    sentinel = tmp_path / f"{name}-ran"
    arguments = ["--timeout", "20"]
    if name == "timeout":
        arguments.extend(["--network-timeout", "0.4"])
    started = time.monotonic()
    result = run_gate(
        repo,
        *arguments,
        *sentinel_command(sentinel),
        env=environment,
    )
    elapsed = time.monotonic() - started
    assert result.returncode != 0
    assert not sentinel.exists(), "child command must not start after a failed sync"
    assert expected in result.stderr
    assert str(repo) in result.stderr
    assert "Repository:" in result.stderr
    assert "Retry:" in result.stderr
    assert (repo / "keep.txt").read_text(encoding="utf-8") == "preserve me\n"
    assert run_git(repo, "rev-parse", "HEAD") == before
    marker = json.loads(marker_path(environment).read_text(encoding="utf-8"))
    assert marker["result"] == "failure"
    assert expected in marker["error"]
    assert marker["repo"] == str(repo)
    if name == "timeout":
        assert elapsed < 4.0

def test_stale_and_mismatched_markers_force_new_sync_and_preserve_unknown_keys(tmp_path):
    remote, repo, _environment = init_repo(tmp_path)
    fake = fake_git_dir(
        tmp_path,
        'if [ "$1" = "-C" ] && [ "$3" = "fetch" ]; then\n'
        '  echo fetch >> "$GATE_COUNT_FILE"\n'
        "fi",
    )
    count_file = tmp_path / "fetch-count"
    environment = with_fake_git(
        gate_env(repo, GATE_COUNT_FILE=str(count_file)),
        fake,
    )
    head = run_git(repo, "rev-parse", "HEAD", env=environment)
    now = time.time_ns()
    future = now + 10**12
    base_marker = {
        "schema_version": 1,
        "repo": str(repo),
        "boot_id": actual_boot_id(),
        "session_id": "synthetic-session",
        "app": "old",
        "attempt_started_ns": now,
        "completed_ns": future,
        "result": "success",
        "revision": head,
        "branch": "main",
        "error": None,
        "retry_command": "old",
    }
    variants = [
        ("stale-boot", {**base_marker, "boot_id": "old-boot"}),
        ("other-repo", {**base_marker, "repo": str(tmp_path / "other-repo")}),
        ("stale-time", {**base_marker, "completed_ns": 1}),
        (
            "old-failure",
            {
                **base_marker,
                "result": "failure",
                "completed_ns": 1,
                "revision": None,
                "branch": None,
                "error": "old failure",
            },
        ),
        (
            "running",
            {
                **base_marker,
                "result": "running",
                "completed_ns": None,
                "revision": None,
                "branch": None,
                "error": None,
                "future_setting": {"preserve": True},
            },
        ),
    ]
    for index, (name, marker_payload) in enumerate(variants, start=1):
        write_marker(environment, marker_payload)
        result = run_gate(repo, "--timeout", "20", env=environment)
        assert result.returncode == 0, f"{name}: {result.stderr}"
        lines = count_file.read_text(encoding="utf-8").splitlines()
        assert len(lines) == index, f"{name}: expected a fresh fetch"
        marker = json.loads(marker_path(environment).read_text(encoding="utf-8"))
        assert marker["result"] == "success"
        assert marker["revision"] == head
        assert marker["repo"] == str(repo)
        if name == "running":
            assert marker["future_setting"] == {"preserve": True}

def test_invalid_marker_is_quarantined_and_future_schema_is_not_overwritten(tmp_path):
    remote, repo, _environment = init_repo(tmp_path)
    fake = fake_git_dir(
        tmp_path,
        'if [ "$1" = "-C" ] && [ "$3" = "fetch" ]; then\n'
        '  echo fetch >> "$GATE_COUNT_FILE"\n'
        "fi",
    )
    count_file = tmp_path / "fetch-count"
    environment = with_fake_git(
        gate_env(repo, GATE_COUNT_FILE=str(count_file)),
        fake,
    )
    marker = marker_path(environment)
    marker.parent.mkdir(parents=True, exist_ok=True)
    marker.write_bytes(b"{not valid json")
    result = run_gate(repo, "--timeout", "20", env=environment)
    assert result.returncode == 0, result.stderr
    quarantined = list(marker.parent.glob(f"{MARKER_FILENAME}.invalid-*"))
    assert len(quarantined) == 1
    assert quarantined[0].read_bytes() == b"{not valid json"
    assert json.loads(marker.read_text(encoding="utf-8"))["result"] == "success"

    for index, payload in enumerate(
        (
            {"schema_version": 2, "future_data": {"keep": True}, "result": "success"},
            {"schema_version": "corrupt", "future_data": {"keep": True}, "result": "success"},
        ),
        start=1,
    ):
        raw = (json.dumps(payload) + "\n").encode("utf-8")
        marker.write_bytes(raw)
        count_file.unlink(missing_ok=True)
        child = tmp_path / f"future-child-{index}"
        refused = run_gate(
            repo,
            "--timeout",
            "20",
            *sentinel_command(child),
            env=environment,
        )
        assert refused.returncode != 0
        assert "newer schema_version" in refused.stderr
        assert "Retry:" in refused.stderr
        assert not child.exists()
        assert marker.read_bytes() == raw
        assert not count_file.exists()

def test_newer_failed_attempt_marker_blocks_without_counting_as_success(tmp_path):
    remote, repo, _environment = init_repo(tmp_path)
    fake = fake_git_dir(
        tmp_path,
        'if [ "$1" = "-C" ] && [ "$3" = "fetch" ]; then\n'
        '  echo fetch >> "$GATE_COUNT_FILE"\n'
        "fi",
    )
    count_file = tmp_path / "fetch-count"
    environment = with_fake_git(
        gate_env(repo, GATE_COUNT_FILE=str(count_file)),
        fake,
    )
    now = time.time_ns()
    payload = {
        "schema_version": 1,
        "repo": str(repo),
        "boot_id": actual_boot_id(),
        "session_id": "synthetic-session",
        "app": "other",
        "attempt_started_ns": now,
        "completed_ns": now + 10**12,
        "result": "failure",
        "revision": None,
        "branch": None,
        "error": "newer attempt failed on auth",
        "retry_command": "old",
    }
    marker = write_marker(environment, payload)
    child = tmp_path / "blocked-child"
    result = run_gate(
        repo,
        "--timeout",
        "20",
        *sentinel_command(child),
        env=environment,
    )
    assert result.returncode != 0
    assert "newer attempt failed on auth" in result.stderr
    assert "Retry:" in result.stderr
    assert not child.exists()
    assert not count_file.exists()
    assert json.loads(marker.read_text(encoding="utf-8"))["result"] == "failure"

def test_repository_lock_contention_blocks_until_holder_releases(tmp_path):
    remote, repo, _environment = init_repo(tmp_path)
    (repo / "local.txt").write_text("still here\n", encoding="utf-8")
    environment = gate_env(repo)
    lock_path = repo / ".git" / "dotfiles-sync.lock"
    descriptor = os.open(lock_path, os.O_CREAT | os.O_RDWR, 0o600)
    try:
        fcntl.flock(descriptor, fcntl.LOCK_EX | fcntl.LOCK_NB)
        child = tmp_path / "locked-child"
        result = run_gate(
            repo,
            "--timeout",
            "0.8",
            *sentinel_command(child),
            env=environment,
        )
        assert result.returncode != 0
        assert "timed out waiting for dotfiles-sync repository lock" in result.stderr
        assert "Retry:" in result.stderr
        assert not child.exists()
        assert (repo / "local.txt").read_text(encoding="utf-8") == "still here\n"
        marker = json.loads(marker_path(environment).read_text(encoding="utf-8"))
        assert marker["result"] == "failure"
    finally:
        fcntl.flock(descriptor, fcntl.LOCK_UN)
        os.close(descriptor)
    retry = run_gate(
        repo,
        "--timeout",
        "20",
        *sentinel_command(tmp_path / "retry-child"),
        env=environment,
    )
    assert retry.returncode == 0, retry.stderr
    assert (tmp_path / "retry-child").exists()

def test_merge_conflict_aborts_rebase_and_preserves_local_contents(tmp_path):
    remote, repo, environment = init_repo(
        tmp_path, files={"shared.txt": "base\n"}
    )
    update_remote(tmp_path, remote, "shared.txt", "remote\n", env=environment)
    (repo / "shared.txt").write_text("local\n", encoding="utf-8")
    (repo / "local-note.txt").write_text("local note\n", encoding="utf-8")
    child = tmp_path / "conflict-child"
    result = run_gate(
        repo,
        "--timeout",
        "20",
        *sentinel_command(child),
        env=gate_env(repo),
    )
    assert result.returncode != 0
    assert "conflict" in result.stderr.lower()
    assert "Retry:" in result.stderr
    assert not child.exists()
    assert (repo / "shared.txt").read_text(encoding="utf-8") == "local\n"
    assert (repo / "local-note.txt").read_text(encoding="utf-8") == "local note\n"
    assert not (repo / ".git" / "rebase-merge").exists()
    assert not (repo / ".git" / "rebase-apply").exists()
    assert not (repo / ".git" / "REBASE_HEAD").exists()
    assert not (repo / ".git" / "dotfiles-sync.rebase").exists()
    assert run_git(repo, "status", "--porcelain", env=environment) == ""
    assert "Auto-sync from" in run_git(repo, "log", "-1", "--format=%s", env=environment)
    assert (
        run_git(
            tmp_path,
            "--git-dir",
            str(remote),
            "show",
            "main:shared.txt",
            env=environment,
        )
        == "remote"
    )
    marker = json.loads(marker_path(gate_env(repo)).read_text(encoding="utf-8"))
    assert marker["result"] == "failure"
    assert "conflict" in marker["error"].lower()

def test_interrupted_sync_releases_locks_and_retry_succeeds(tmp_path):
    remote, repo, _environment = init_repo(tmp_path)
    pid_file = tmp_path / "git-child.pid"
    fake = fake_git_dir(
        tmp_path,
        'if [ "$1" = "-C" ] && [ "$3" = "fetch" ]; then\n'
        '  echo $$ > "$GATE_CHILD_PID_FILE"\n'
        "  sleep 30\n"
        "fi",
    )
    environment = with_fake_git(
        gate_env(repo, GATE_CHILD_PID_FILE=str(pid_file)),
        fake,
    )
    child = tmp_path / "interrupted-child"
    process = subprocess.Popen(
        gate_command(
            repo,
            "--timeout",
            "30",
            *sentinel_command(child),
        ),
        env=environment,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    deadline = time.monotonic() + 8
    while not pid_file.exists() and time.monotonic() < deadline:
        if process.poll() is not None:
            stdout, stderr = process.communicate()
            pytest.fail(f"gate exited before interruption: {process.returncode} {stdout} {stderr}")
        time.sleep(0.05)
    assert pid_file.exists(), "fake git fetch did not start"
    child_pid = int(pid_file.read_text(encoding="ascii").strip())
    process.send_signal(signal.SIGTERM)
    stdout, stderr = process.communicate(timeout=15)
    assert process.returncode == 128 + signal.SIGTERM, f"{process.returncode}: {stdout} {stderr}"
    assert "interrupted" in stderr.lower()
    assert not child.exists()
    marker = json.loads(marker_path(environment).read_text(encoding="utf-8"))
    assert marker["result"] == "failure"
    assert "interrupted" in marker["error"].lower()

    lock_deadline = time.monotonic() + 5
    while Path(f"/proc/{child_pid}").exists() and time.monotonic() < lock_deadline:
        time.sleep(0.05)
    assert not Path(f"/proc/{child_pid}").exists(), "interrupted git child was not reaped"

    for lock in (
        Path(environment["XDG_STATE_HOME"]) / STATE_DIRECTORY / "dotfiles-sync-coordination.lock",
        repo / ".git" / "dotfiles-sync.lock",
    ):
        descriptor = os.open(lock, os.O_CREAT | os.O_RDWR, 0o600)
        try:
            fcntl.flock(descriptor, fcntl.LOCK_EX | fcntl.LOCK_NB)
            fcntl.flock(descriptor, fcntl.LOCK_UN)
        finally:
            os.close(descriptor)

    retry_child = tmp_path / "retry-child"
    retry = run_gate(
        repo,
        "--timeout",
        "20",
        *sentinel_command(retry_child),
        env=gate_env(repo),
    )
    assert retry.returncode == 0, retry.stderr
    assert retry_child.exists()
    assert json.loads(marker_path(environment).read_text(encoding="utf-8"))["result"] == "success"

def test_missing_repo_policy_fails_closed_with_retry_instructions(tmp_path):
    environment = base_env()
    environment.pop("DOTFILES_SYNC_REPO", None)
    child = tmp_path / "missing-child"
    result = subprocess.run(
        [sys.executable, str(GATE_SCRIPT), "--app", "mymedia", *sentinel_command(child)],
        env=environment,
        capture_output=True,
        text=True,
        check=False,
    )
    assert result.returncode != 0
    assert "DOTFILES_SYNC_REPO is not configured" in result.stderr
    assert "Repository: (not configured)" in result.stderr
    assert "Retry:" in result.stderr
    assert not child.exists()
    log = Path(environment["XDG_STATE_HOME"]) / STATE_DIRECTORY / "dotfiles-sync-gate.log"
    assert log.is_file()
    assert "result=failure" in log.read_text(encoding="utf-8")

    missing_repo = tmp_path / "does-not-exist"
    result = run_gate(
        missing_repo,
        "--timeout",
        "5",
        *sentinel_command(child),
        env=gate_env(missing_repo),
    )
    assert result.returncode != 0
    assert str(missing_repo) in result.stderr
    assert "Retry:" in result.stderr
    assert not child.exists()
    marker = json.loads(marker_path(gate_env(missing_repo)).read_text(encoding="utf-8"))
    assert marker["result"] == "failure"
    assert "does not exist" in marker["error"]


def test_launch_path_configuration_covers_desktop_services_and_dev_targets():
    for name in (
        "mymedia.desktop",
        "bookmark-viewer.desktop",
        "mpv-browser.desktop",
        "watchlist-viewer.desktop",
    ):
        contents = (REPO_ROOT / "mymedia" / name).read_text(encoding="utf-8")
        exec_line = next(
            line for line in contents.splitlines() if line.startswith("Exec=")
        )
        assert exec_line.startswith("Exec=dotfiles-sync-gate --app mymedia -- mymedia")

    watchers_desktop = (REPO_ROOT / "watchers" / "watchers.desktop").read_text(
        encoding="utf-8"
    )
    watchers_exec = next(
        line for line in watchers_desktop.splitlines() if line.startswith("Exec=")
    )
    assert watchers_exec.startswith(
        "Exec=dotfiles-sync-gate --app watchers -- watchers gmail view"
    )

    for relative, app in (
        ("watchlistd/watchlistd.service", "watchlistd"),
        ("watchers/watchers.service", "watchers"),
        ("rclone-go/mytoolbox/mytoolbox.service", "mytoolbox"),
    ):
        unit = (REPO_ROOT / relative).read_text(encoding="utf-8")
        exec_pre = next(
            line for line in unit.splitlines() if line.startswith("ExecStartPre=/bin/sh")
        )
        assert "%h/.local/bin/dotfiles-sync-gate" in exec_pre
        assert "/usr/bin/dotfiles-sync-gate" in exec_pre
        assert f"--app {app}" in exec_pre

    for relative in (
        "mymedia/Makefile",
        "watchlistd/Makefile",
        "watchers/Makefile",
    ):
        makefile = (REPO_ROOT / relative).read_text(encoding="utf-8")
        install_rule = makefile[makefile.index("install:") :]
        assert "install_sync_gate" in install_rule
    watchers_makefile = (REPO_ROOT / "watchers/Makefile").read_text(encoding="utf-8")
    watchers_install = watchers_makefile[watchers_makefile.index("install:") :]
    assert "install_symlink,$(BIN).desktop" in watchers_install
    assert "refresh_desktop_database" in watchers_install
    assert (REPO_ROOT / "watchers/watchers.desktop").is_file()
    mymedia_makefile = (REPO_ROOT / "mymedia/Makefile").read_text(encoding="utf-8")
    assert "dotfiles_sync_gate.py --app mymedia -- $(APP)" in mymedia_makefile
    mytoolbox_makefile = (REPO_ROOT / "rclone-go/mytoolbox/Makefile").read_text(
        encoding="utf-8"
    )
    assert "dotfiles_sync_gate.py --app mytoolbox -- ./$(BIN_NAME)" in mytoolbox_makefile
    mytoolbox_install = (REPO_ROOT / "rclone-go/mytoolbox/install.sh").read_text(
        encoding="utf-8"
    )
    assert "dotfiles-sync-gate" in mytoolbox_install
    assert "dotfiles_sync_gate.py" in mytoolbox_install
