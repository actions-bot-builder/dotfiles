#!/usr/bin/env python3
"""Real qBittorrent lifecycle test against a watchlistd protected folder.

Run from the repository checkout after building watchlistd:

    python3 watchlistd/protection/integration/qbittorrent_lifecycle.py

The test re-executes itself in a private user/mount/network namespace, starts
an isolated qBittorrent profile and Xvfb, seeds local torrents with
python3-libtorrent, and exercises qBittorrent's normal download, pause/resume,
completion rename, recheck, partial cancel, collision and completed-move flows.
It never touches the user's qBittorrent profile, watchlistd service or media.
"""

from __future__ import annotations

import base64
import hashlib
import http.server
import json
import os
import secrets
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import warnings
from pathlib import Path

try:
    import libtorrent as lt
    import requests
except ImportError as error:  # pragma: no cover - environment guard
    print(f"missing qBittorrent test dependency: {error}", file=sys.stderr)
    sys.exit(77)

warnings.filterwarnings("ignore", message="create_torrent constructor from file_storage is deprecated")

REPO_ROOT = Path(__file__).resolve().parents[3]
WATCHLISTD = Path(os.environ.get("WATCHLISTD_BIN", REPO_ROOT / "watchlistd/build/watchlistd"))
PROTECTCTL = Path(os.environ.get("PROTECTCTL_BIN", REPO_ROOT / "watchlistd/build/omnitray-protectctl"))
QBT_BIN = shutil.which("qbittorrent")
XVFB_BIN = shutil.which("Xvfb")

CHUNK_SIZE = 64 * 1024


def bencode(value) -> bytes:
    if isinstance(value, bool):
        value = int(value)
    if isinstance(value, int):
        return b"i" + str(value).encode() + b"e"
    if isinstance(value, str):
        value = value.encode()
    if isinstance(value, bytes):
        return str(len(value)).encode() + b":" + value
    if isinstance(value, list):
        return b"l" + b"".join(bencode(item) for item in value) + b"e"
    if isinstance(value, dict):
        items = sorted(value.items(), key=lambda item: item[0] if isinstance(item[0], bytes) else str(item[0]).encode())
        return b"d" + b"".join(bencode(key) + bencode(val) for key, val in items) + b"e"
    raise TypeError(f"cannot bencode {type(value)!r}")


class LocalTracker(http.server.BaseHTTPRequestHandler):
    peers: dict[bytes, tuple[str, int]] = {}
    torrents: dict[str, bytes] = {}
    lock = threading.Lock()

    def log_message(self, fmt, *args):
        return

    def do_GET(self):
        parsed = urllib.parse.urlsplit(self.path)
        if parsed.path.endswith(".torrent"):
            name = parsed.path.rsplit("/", 1)[-1]
            with self.lock:
                payload = self.torrents.get(name)
            if payload is None:
                self.send_response(404)
                self.end_headers()
                return
            self.send_response(200)
            self.send_header("Content-Type", "application/x-bittorrent")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
            return
        query = urllib.parse.parse_qs(parsed.query)
        peer_id = query.get("peer_id", [b""])[0]
        if isinstance(peer_id, str):
            peer_id = peer_id.encode()
        port = int(query.get("port", ["0"])[0])
        event = query.get("event", [""])[0]
        with self.lock:
            if event == "stopped":
                self.peers.pop(peer_id, None)
            elif port > 0:
                self.peers[peer_id] = (self.client_address[0], port)
            compact = b"".join(
                socket.inet_aton(ip) + struct.pack(">H", p)
                for pid, (ip, p) in self.peers.items()
                if pid != peer_id
            )
        body = bencode({"interval": 2, "peers": compact})
        self.send_response(200)
        self.send_header("Content-Type", "text/plain")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


class Seeder:
    def __init__(self, port: int, host: str = "127.0.0.1"):
        self.host = host
        settings = {
            "listen_interfaces": f"{host}:{port}",
            "enable_dht": False,
            "enable_lsd": False,
            "enable_upnp": False,
            "enable_natpmp": False,
            "allow_multiple_connections_per_ip": True,
            "alert_mask": 0,
        }
        self.session = lt.session(settings)
        deadline = time.monotonic() + 5
        while not self.session.is_listening():
            if time.monotonic() >= deadline:
                raise AssertionError("local seeder did not start listening")
            time.sleep(0.02)
        self.handles = []

    def add(self, torrent_bytes: bytes, source_dir: Path):
        info = lt.torrent_info(lt.bdecode(torrent_bytes))
        params = lt.add_torrent_params()
        params.ti = info
        params.save_path = str(source_dir)
        handle = self.session.add_torrent(params)
        self.handles.append(handle)
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline:
            status = handle.status()
            if status.is_seeding:
                return handle
            time.sleep(0.1)
        raise AssertionError("local seeder did not finish hashing/start seeding")

    def force_reannounce(self):
        for handle in self.handles:
            handle.force_reannounce()

    def stop(self):
        for handle in self.handles:
            self.session.remove_torrent(handle)
        self.handles.clear()


def deterministic_bytes(seed: int, length: int) -> bytes:
    chunks = []
    counter = 0
    remaining = length
    while remaining > 0:
        block = hashlib.sha256(f"{seed}:{counter}".encode()).digest() * 1024
        take = min(remaining, len(block))
        chunks.append(block[:take])
        remaining -= take
        counter += 1
    return b"".join(chunks)


def wait_until(description: str, predicate, timeout: float = 25.0, interval: float = 0.1):
    deadline = time.monotonic() + timeout
    last_error = None
    while time.monotonic() < deadline:
        try:
            result = predicate()
            if result:
                return result
        except Exception as error:  # pragma: no cover - diagnostic path
            last_error = error
        time.sleep(interval)
    raise AssertionError(f"timed out waiting for {description}; last error: {last_error}")


class QbtClient:
    def __init__(self, base_url: str):
        self.base = base_url.rstrip("/")
        self.session = requests.Session()
        self.session.trust_env = False

    def login(self, username: str, password: str):
        response = self.session.post(
            self.base + "/api/v2/auth/login",
            data={"username": username, "password": password},
            timeout=5,
        )
        if response.status_code not in (200, 204):
            raise AssertionError(f"WebUI login failed: {response.status_code} {response.text}")

    def get(self, path, **kwargs):
        return self.session.get(self.base + path, timeout=10, **kwargs)

    def post(self, path, **kwargs):
        return self.session.post(self.base + path, timeout=15, **kwargs)

    def info(self):
        response = self.get("/api/v2/torrents/info")
        response.raise_for_status()
        return response.json()

    def preferences(self):
        response = self.get("/api/v2/app/preferences")
        response.raise_for_status()
        return response.json()

    def set_preferences(self, prefs: dict):
        response = self.post("/api/v2/app/setPreferences", data={"json": json.dumps(prefs)})
        if response.status_code not in (200, 204):
            raise AssertionError(f"setPreferences failed: {response.status_code} {response.text}")

    def set_download_limit(self, limit: int):
        response = self.post("/api/v2/transfer/setDownloadLimit", data={"limit": str(limit)})
        if response.status_code not in (200, 204):
            raise AssertionError(f"setDownloadLimit failed: {response.status_code} {response.text}")

    def add_torrent(self, name: str, torrent_bytes: bytes, save_path: Path):
        response = self.post(
            "/api/v2/torrents/add",
            data={
                "savepath": str(save_path),
                "paused": "false",
                "autoTMM": "false",
                "skip_checking": "false",
            },
            files={"torrents": (name + ".torrent", torrent_bytes, "application/x-bittorrent")},
        )
        if response.status_code != 200:
            raise AssertionError(f"torrent add failed: {response.status_code} {response.text}")
        try:
            result = response.json()
        except ValueError:
            result = None
        if result is None:
            if "Ok" not in response.text:
                raise AssertionError(f"torrent add failed: {response.status_code} {response.text}")
        elif result.get("success_count", 0) < 1:
            raise AssertionError(f"torrent add failed: {response.status_code} {response.text}")
        return wait_until(
            f"torrent {name} to appear",
            lambda: next((item for item in self.info() if item["name"] == name), None),
            10,
        )

    def torrent(self, torrent_hash: str):
        return next((item for item in self.info() if item["hash"] == torrent_hash), None)

    def stop_torrent(self, torrent_hash: str):
        response = self.post("/api/v2/torrents/stop", data={"hashes": torrent_hash})
        if response.status_code not in (200, 204):
            raise AssertionError(f"stop torrent failed: {response.status_code} {response.text}")

    def start_torrent(self, torrent_hash: str):
        response = self.post("/api/v2/torrents/start", data={"hashes": torrent_hash})
        if response.status_code not in (200, 204):
            raise AssertionError(f"start torrent failed: {response.status_code} {response.text}")

    def delete_torrent(self, torrent_hash: str, delete_files: bool):
        response = self.post(
            "/api/v2/torrents/delete",
            data={"hashes": torrent_hash, "deleteFiles": "true" if delete_files else "false"},
        )
        if response.status_code not in (200, 204):
            raise AssertionError(f"delete torrent failed: {response.status_code} {response.text}")

    def recheck(self, torrent_hash: str):
        response = self.post("/api/v2/torrents/recheck", data={"hashes": torrent_hash})
        if response.status_code not in (200, 204):
            raise AssertionError(f"recheck torrent failed: {response.status_code} {response.text}")

    def reannounce(self, torrent_hash: str):
        response = self.post("/api/v2/torrents/reannounce", data={"hashes": torrent_hash})
        if response.status_code not in (200, 204):
            raise AssertionError(f"reannounce torrent failed: {response.status_code} {response.text}")

    def add_peers(self, torrent_hash: str, peers: str):
        response = self.post(
            "/api/v2/torrents/addPeers",
            data={"hashes": torrent_hash, "peers": peers},
        )
        if response.status_code not in (200, 204):
            raise AssertionError(f"addPeers failed: {response.status_code} {response.text}")

    def set_location(self, torrent_hash: str, location: Path):
        return self.post(
            "/api/v2/torrents/setLocation",
            data={"hashes": torrent_hash, "location": str(location)},
        )


def set_loopback_throttle(enabled: bool):
    if enabled:
        result = subprocess.run(
            ["tc", "qdisc", "replace", "dev", "lo", "root", "tbf", "rate", "512kbit", "burst", "64kbit", "latency", "100ms"],
            capture_output=True,
            text=True,
        )
    else:
        result = subprocess.run(
            ["tc", "qdisc", "del", "dev", "lo", "root"],
            capture_output=True,
            text=True,
        )
    if result.returncode != 0 and "Cannot delete qdisc with handle of zero" not in result.stderr and "No such file or directory" not in result.stderr:
        raise AssertionError(f"tc throttle toggle failed: {result.stderr.strip()}")


def clear_loopback_throttle():
    subprocess.run(
        ["tc", "qdisc", "del", "dev", "lo", "root"],
        capture_output=True,
        text=True,
    )


def ensure_removed_by_fuse(path: Path):
    try:
        os.unlink(path)
    except PermissionError:
        return
    raise AssertionError(f"ordinary unlink unexpectedly succeeded for {path}")


def run_in_namespace(argv: list[str]) -> int:
    root = Path(tempfile.mkdtemp(prefix="omnitray-qbt-", dir="/dev/shm"))
    home = root / "home"
    config = root / "config"
    data = root / "data"
    cache = root / "cache"
    state = root / "state"
    runtime = root / "run"
    profile = root / "profile"
    protected = root / "protected"
    outside = root / "outside"
    source_root = root / "source"
    for directory in (home, config / "mymedia" / "events", data, cache, state, runtime, profile / "qBittorrent" / "config", protected, outside, source_root):
        directory.mkdir(parents=True, exist_ok=True)
    os.chmod(runtime, 0o700)

    subprocess.run(["ip", "link", "set", "lo", "up"], check=True)
    watchlistd_log = root / "watchlistd.log"
    qbt_log = root / "qbt.log"
    xvfb_log = root / "xvfb.log"
    watchlistd_process = None
    qbt_process = None
    xvfb_process = None
    tracker = None
    seeder = None
    extra_seeders = []
    qbt_port = 16890
    seeder_port = 16891
    webui_port = 18090
    display = f":{200 + (os.getpid() % 400)}"
    env = os.environ.copy()
    env.update(
        HOME=str(home),
        XDG_CONFIG_HOME=str(config),
        XDG_DATA_HOME=str(data),
        XDG_CACHE_HOME=str(cache),
        XDG_STATE_HOME=str(state),
        XDG_RUNTIME_DIR=str(runtime),
        DOTFILES_SYNC_REPO="",
        WATCHLISTD_URL="http://127.0.0.1:8787",
    )

    def dump_logs():
        for title, path in (("watchlistd", watchlistd_log), ("qbt", qbt_log), ("xvfb", xvfb_log), ("qbt-log", profile / "qBittorrent/data/logs/qbittorrent.log")):
            if path.exists():
                print(f"--- {title} tail ---", file=sys.stderr)
                print("\n".join(path.read_text(errors="replace").splitlines()[-30:]), file=sys.stderr)

    try:
        if not WATCHLISTD.is_file() or not PROTECTCTL.is_file():
            raise AssertionError(f"watchlistd binaries missing: {WATCHLISTD} {PROTECTCTL}")
        if not QBT_BIN or not XVFB_BIN:
            raise AssertionError("qbittorrent and Xvfb are required for this integration test")
        marker = config / "mymedia" / "marked_folders.json"
        marker.write_text(json.dumps([str(protected)]) + "\n")
        keep = protected / "Keep.mkv"
        keep.write_bytes(b"keep-me")

        api = requests.Session()
        api.trust_env = False
        with watchlistd_log.open("wb") as log:
            watchlistd_process = subprocess.Popen([str(WATCHLISTD)], env=env, stdout=log, stderr=subprocess.STDOUT)
        wait_until(
            "watchlistd protection API",
            lambda: api.get("http://127.0.0.1:8787/api/protection/status", timeout=1).status_code == 200,
            15,
        )
        status = wait_until(
            "marked folder to become protected",
            lambda: next(
                (
                    item
                    for item in api.get("http://127.0.0.1:8787/api/protection/folders", timeout=1).json().get("folders", [])
                    if item.get("canonical_path") == str(protected) and item.get("protected")
                ),
                None,
            ),
            15,
        )
        assert status["state"] == "PROTECTED", status
        assert keep.exists(), "existing protected file missing after activation"

        password = "testpass123"
        salt = secrets.token_bytes(16)
        digest = hashlib.pbkdf2_hmac("sha512", password.encode(), salt, 100000, 64)
        password_hash = f"@ByteArray({base64.b64encode(salt).decode()}:{base64.b64encode(digest).decode()})"
        (profile / "qBittorrent" / "config" / "qBittorrent.conf").write_text(
            "[BitTorrent]\n"
            f"Session\\Port={qbt_port}\n"
            "Session\\QueueingSystemEnabled=false\n"
            "Session\\UseIncompleteFilesExtension=true\n"
            f"Session\\DefaultSavePath={protected}\n"
            "Session\\TempPathEnabled=false\n\n"
            "[LegalNotice]\nAccepted=true\n\n"
            "[Preferences]\n"
            "WebUI\\Enabled=true\n"
            "WebUI\\Address=127.0.0.1\n"
            f"WebUI\\Port={webui_port}\n"
            "WebUI\\Username=admin\n"
            f'WebUI\\Password_PBKDF2="{password_hash}"\n'
            "WebUI\\LocalHostAuth=false\n"
            "WebUI\\CSRFProtection=false\n"
        )

        with xvfb_log.open("wb") as log:
            xvfb_process = subprocess.Popen(
                [XVFB_BIN, display, "-screen", "0", "1024x768x24", "-nolisten", "tcp"],
                stdout=log,
                stderr=subprocess.STDOUT,
            )
        wait_until(
            "Xvfb socket",
            lambda: (Path("/tmp/.X11-unix") / f"X{display.lstrip(':')}").exists(),
            5,
        )
        qbt_env = env.copy()
        qbt_env["DISPLAY"] = display
        with qbt_log.open("wb") as log:
            qbt_process = subprocess.Popen(
                [QBT_BIN, f"--profile={profile}", "--confirm-legal-notice", "--no-splash"],
                env=qbt_env,
                stdout=log,
                stderr=subprocess.STDOUT,
            )
        client = QbtClient(f"http://127.0.0.1:{webui_port}")
        wait_until(
            "qBittorrent WebUI",
            lambda: client.get("/api/v2/app/version").status_code == 200,
            20,
        )
        client.login("admin", password)
        client.set_preferences(
            {
                "save_path": str(protected),
                "temp_path_enabled": False,
                "incomplete_files_ext": True,
                "preallocate_all": False,
                "queueing_enabled": False,
                "auto_tmm_enabled": False,
                "dht": False,
                "lsd": False,
                "pex": False,
                "listen_port": qbt_port,
            }
        )
        prefs = client.preferences()
        assert prefs["save_path"] == str(protected), prefs["save_path"]
        assert prefs["temp_path_enabled"] is False
        assert prefs["incomplete_files_ext"] is True, "qBittorrent incomplete extension not enabled"
        assert prefs["dht"] is False and prefs["lsd"] is False and prefs["pex"] is False
        assert prefs["preallocate_all"] is False

        tracker_server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), LocalTracker)
        tracker_port = tracker_server.server_address[1]
        tracker_thread = threading.Thread(target=tracker_server.serve_forever, daemon=True)
        tracker_thread.start()
        tracker = tracker_server
        announcer = f"http://127.0.0.1:{tracker_port}/announce"
        seeder = Seeder(seeder_port)

        single_source = source_root / "single"
        single_files = {"Movie.mkv": deterministic_bytes(1, 3 * 1024 * 1024 + 137)}
        (single_source / "Movie.mkv").parent.mkdir(parents=True, exist_ok=True)
        (single_source / "Movie.mkv").write_bytes(single_files["Movie.mkv"])
        fs = lt.file_storage()
        fs.add_file("Movie.mkv", len(single_files["Movie.mkv"]))
        creator = lt.create_torrent(fs, CHUNK_SIZE)
        creator.add_tracker(announcer)
        lt.set_piece_hashes(creator, str(single_source))
        single_torrent = lt.bencode(creator.generate())
        seeder.add(single_torrent, single_source)

        def download_single():
            set_loopback_throttle(True)
            item = client.add_torrent("Movie.mkv", single_torrent, protected)
            torrent_hash = item["hash"]
            temp_path = protected / "Movie.mkv.!qB"
            wait_until(
                "qBittorrent incomplete .!qB file with partial data",
                lambda: temp_path.exists() and (client.torrent(torrent_hash) or {}).get("progress", 0) > 0.01,
                15,
            )
            client.stop_torrent(torrent_hash)
            wait_until(
                "torrent paused",
                lambda: (client.torrent(torrent_hash) or {}).get("state", "").startswith(("paused", "stopped")),
                10,
            )
            paused_item = client.torrent(torrent_hash) or {}
            assert paused_item.get("progress", 0) < 0.999, paused_item.get("progress")
            assert temp_path.exists(), "paused partial temp file missing"
            assert not (protected / "Movie.mkv").exists(), "final file appeared before completion"
            assert keep.exists()
            set_loopback_throttle(False)
            resume_seeder = Seeder(seeder_port + 2, host="127.0.0.2")
            extra_seeders.append(resume_seeder)
            resume_seeder.add(single_torrent, single_source)
            resume_peer = f"127.0.0.2:{seeder_port + 2}"
            client.start_torrent(torrent_hash)
            wait_until(
                "torrent resumed",
                lambda: (lambda state: bool(state) and not state.startswith(("paused", "stopped")))(
                    (client.torrent(torrent_hash) or {}).get("state", "")
                ),
                10,
            )
            client.reannounce(torrent_hash)
            client.add_peers(torrent_hash, resume_peer)
            resume_seeder.force_reannounce()
            deadline = time.monotonic() + 30
            last_reconnect = time.monotonic()
            while time.monotonic() < deadline:
                item = client.torrent(torrent_hash) or {}
                if item.get("progress", 0) >= 0.999 and item.get("state", "") in (
                    "uploading", "stalledUP", "forcedUP", "pausedUP", "queuedUP",
                ):
                    break
                if time.monotonic() - last_reconnect >= 2:
                    client.reannounce(torrent_hash)
                    client.add_peers(torrent_hash, resume_peer)
                    resume_seeder.force_reannounce()
                    last_reconnect = time.monotonic()
                time.sleep(0.25)
            else:
                raise AssertionError(f"timed out waiting for single-file torrent completion: {client.torrent(torrent_hash)}")
            wait_until("completion rename", lambda: (protected / "Movie.mkv").exists() and not temp_path.exists(), 5)
            assert (protected / "Movie.mkv").read_bytes() == single_files["Movie.mkv"]
            ensure_removed_by_fuse(protected / "Movie.mkv")
            client.recheck(torrent_hash)
            time.sleep(0.3)
            wait_until(
                "recheck finishes",
                lambda: (lambda t: t and t.get("state", "") not in ("checkingUP", "checkingDL", "checkingResumeData", "allocating"))(client.torrent(torrent_hash)),
                20,
            )
            wait_until(
                "torrent active after recheck",
                lambda: (client.torrent(torrent_hash) or {}).get("state", "") in ("uploading", "stalledUP", "forcedUP", "queuedUP"),
                15,
            )
            assert (protected / "Movie.mkv").read_bytes() == single_files["Movie.mkv"]
            return torrent_hash

        single_hash = download_single()

        # Moving a completed torrent to another filesystem cannot remove the
        # protected source. qBittorrent may copy the readable media to the new
        # location and then fail to delete the source; protection must keep the
        # original byte-identical and in place.
        move_response = client.set_location(single_hash, outside)
        time.sleep(3)
        assert (protected / "Movie.mkv").exists(), "move removed completed protected media"
        assert (protected / "Movie.mkv").read_bytes() == single_files["Movie.mkv"]
        ensure_removed_by_fuse(protected / "Movie.mkv")
        assert (protected / "Movie.mkv").exists()
        if (outside / "Movie.mkv").exists():
            assert (outside / "Movie.mkv").read_bytes() == single_files["Movie.mkv"]
        if move_response.status_code not in (200, 204):
            assert move_response.status_code >= 400, move_response.text

        # Partially downloaded multi-file torrent: cancel with deleteFiles=true.
        # qBittorrent must clean up .!qB temporary files, while any file that
        # already completed and was renamed to its final name remains protected.
        cancel_source = source_root / "cancel"
        cancel_files = {
            "CancelPack/partial-a.mkv": deterministic_bytes(5, 2 * 1024 * 1024 + 3),
            "CancelPack/subs/partial-b.mkv": deterministic_bytes(6, 1024 * 1024 + 5),
            "CancelPack/Extras/partial-c.mkv": deterministic_bytes(7, 512 * 1024 + 7),
        }
        fs = lt.file_storage()
        for rel_path in sorted(cancel_files):
            (cancel_source / rel_path).parent.mkdir(parents=True, exist_ok=True)
            (cancel_source / rel_path).write_bytes(cancel_files[rel_path])
            fs.add_file(rel_path, len(cancel_files[rel_path]))
        creator = lt.create_torrent(fs, CHUNK_SIZE)
        creator.add_tracker(announcer)
        lt.set_piece_hashes(creator, str(cancel_source))
        cancel_torrent = lt.bencode(creator.generate())
        seeder.add(cancel_torrent, cancel_source)

        set_loopback_throttle(True)
        cancel_item = client.add_torrent("CancelPack", cancel_torrent, protected)
        cancel_hash = cancel_item["hash"]
        cancel_temp_files = [protected / (rel_path + ".!qB") for rel_path in cancel_files]
        wait_until(
            "partial multi-file temp file with partial data",
            lambda: any(path.exists() for path in cancel_temp_files)
            and (client.torrent(cancel_hash) or {}).get("progress", 0) > 0.005,
            15,
        )
        client.stop_torrent(cancel_hash)
        wait_until(
            "partial multi-file torrent paused",
            lambda: (client.torrent(cancel_hash) or {}).get("state", "").startswith(("paused", "stopped")),
            10,
        )
        assert any(path.exists() for path in cancel_temp_files), "no partial temp file remained after pause"
        completed_before_cancel = [
            rel_path for rel_path in cancel_files if (protected / rel_path).exists()
        ]
        for rel_path in completed_before_cancel:
            assert (protected / rel_path).read_bytes() == cancel_files[rel_path]
        set_loopback_throttle(False)
        client.delete_torrent(cancel_hash, delete_files=True)
        wait_until("partial multi-file deletion", lambda: client.torrent(cancel_hash) is None, 10)
        wait_until(
            "qBittorrent partial temp cleanup",
            lambda: not any(path.exists() for path in cancel_temp_files),
            15,
        )
        assert keep.exists(), "cancelling partial torrent touched unrelated media"
        for rel_path in cancel_files:
            final = protected / rel_path
            if rel_path in completed_before_cancel:
                assert final.exists(), f"completed file was deleted during partial cancel: {rel_path}"
                assert final.read_bytes() == cancel_files[rel_path]
            else:
                assert not final.exists(), f"unfinished file was not cleaned up: {rel_path}"
        if completed_before_cancel:
            ensure_removed_by_fuse(protected / completed_before_cancel[0])
            assert (protected / "CancelPack").exists()
        else:
            wait_until(
                "empty CancelPack directory cleanup",
                lambda: not (protected / "CancelPack").exists(),
                10,
            )

        # Full multi-file torrent completion: every nested file is renamed from
        # .!qB to its final name and protected afterwards.
        multi_source = source_root / "multi"
        multi_files = {
            "MultiPack/Episode 1.mkv": deterministic_bytes(2, 2 * 1024 * 1024 + 11),
            "MultiPack/subs/Episode 1.srt": deterministic_bytes(3, 4096),
            "MultiPack/Extras/Extra.mkv": deterministic_bytes(4, 1024 * 1024 + 9),
        }
        fs = lt.file_storage()
        for rel_path in sorted(multi_files):
            (multi_source / rel_path).parent.mkdir(parents=True, exist_ok=True)
            (multi_source / rel_path).write_bytes(multi_files[rel_path])
            fs.add_file(rel_path, len(multi_files[rel_path]))
        creator = lt.create_torrent(fs, CHUNK_SIZE)
        creator.add_tracker(announcer)
        lt.set_piece_hashes(creator, str(multi_source))
        multi_torrent = lt.bencode(creator.generate())
        seeder.add(multi_torrent, multi_source)

        set_loopback_throttle(True)
        multi_item = client.add_torrent("MultiPack", multi_torrent, protected)
        multi_hash = multi_item["hash"]
        multi_temp_files = [protected / (rel_path + ".!qB") for rel_path in multi_files]
        wait_until(
            "multi-file incomplete temp file with partial data",
            lambda: any(path.exists() for path in multi_temp_files)
            and (client.torrent(multi_hash) or {}).get("progress", 0) > 0.005,
            15,
        )
        set_loopback_throttle(False)
        wait_until(
            "multi-file torrent completed",
            lambda: (lambda t: t and t.get("progress", 0) >= 0.999 and t.get("state", "") in ("uploading", "stalledUP", "forcedUP", "pausedUP", "queuedUP"))(client.torrent(multi_hash)),
            45,
        )
        for rel_path, expected in multi_files.items():
            final = protected / rel_path
            wait_until(f"final file {rel_path}", final.exists, 10)
            assert final.read_bytes() == expected, rel_path
            assert not (protected / (rel_path + ".!qB")).exists()
        assert not any(path.exists() for path in multi_temp_files)
        ensure_removed_by_fuse(protected / "MultiPack/Episode 1.mkv")
        assert (protected / "MultiPack/Episode 1.mkv").exists()
        assert keep.exists()

        # Completion rename collision: existing destination must never be
        # overwritten and the temp file must remain.
        collision_name = "Collision.mkv"
        collision_existing = deterministic_bytes(9, 2 * 1024 * 1024 + 77)
        collision_download = deterministic_bytes(10, len(collision_existing))
        assert collision_existing != collision_download
        collision_source = source_root / "collision"
        fs = lt.file_storage()
        (collision_source / collision_name).parent.mkdir(parents=True, exist_ok=True)
        (collision_source / collision_name).write_bytes(collision_download)
        fs.add_file(collision_name, len(collision_download))
        creator = lt.create_torrent(fs, CHUNK_SIZE)
        creator.add_tracker(announcer)
        lt.set_piece_hashes(creator, str(collision_source))
        collision_torrent = lt.bencode(creator.generate())
        seeder.add(collision_torrent, collision_source)
        (protected / collision_name).write_bytes(collision_existing)
        set_loopback_throttle(True)
        collision_item = client.add_torrent(collision_name, collision_torrent, protected)
        collision_hash = collision_item["hash"]
        collision_temp = protected / (collision_name + ".!qB")
        wait_until(
            "collision temp file with partial data",
            lambda: collision_temp.exists() and (client.torrent(collision_hash) or {}).get("progress", 0) > 0.01,
            15,
        )
        assert (client.torrent(collision_hash) or {}).get("progress", 0) < 0.999
        assert (protected / collision_name).read_bytes() == collision_existing
        set_loopback_throttle(False)
        # Let qBittorrent finish downloading and attempt to replace the existing
        # destination through its completion rename.
        deadline = time.monotonic() + 25
        final_state = ""
        while time.monotonic() < deadline:
            assert (protected / collision_name).read_bytes() == collision_existing, "existing destination was overwritten"
            item = client.torrent(collision_hash) or {}
            final_state = item.get("state", "")
            if item.get("progress", 0) >= 0.999 or final_state in ("uploading", "stalledUP", "forcedUP", "queuedUP", "error", "missingFiles"):
                break
            time.sleep(0.2)
        time.sleep(1)
        assert (protected / collision_name).read_bytes() == collision_existing, "existing destination was overwritten"
        assert collision_temp.exists(), f"collision temp file disappeared (state={final_state})"
        assert collision_temp.read_bytes() == collision_download, f"collision temp content mismatch (state={final_state})"
        assert keep.exists()

        print("qbittorrent-lifecycle-test: PASS")
        return 0
    except Exception:
        dump_logs()
        raise
    finally:
        try:
            clear_loopback_throttle()
        except Exception:
            pass
        for process in (qbt_process, xvfb_process):
            if process is not None and process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=3)
        if seeder is not None:
            try:
                seeder.stop()
            except Exception:
                pass
        for extra in extra_seeders:
            try:
                extra.stop()
            except Exception:
                pass
        if tracker is not None:
            tracker.shutdown()
            tracker.server_close()
        if watchlistd_process is not None and watchlistd_process.poll() is None:
            watchlistd_process.terminate()
            try:
                watchlistd_process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                watchlistd_process.kill()
                watchlistd_process.wait(timeout=3)
        # Ensure no synthetic FUSE mount remains before deleting the directory.
        subprocess.run(["fusermount3", "-u", str(protected)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        shutil.rmtree(root, ignore_errors=True)
        if root.exists():
            print(f"warning: leftover test directory {root}", file=sys.stderr)


def main() -> int:
    if os.environ.get("OMNITRAY_QBT_IN_NS") == "1":
        return run_in_namespace(sys.argv[1:])
    env = os.environ.copy()
    env["OMNITRAY_QBT_IN_NS"] = "1"
    command = ["unshare", "-Urnm", sys.executable, str(Path(__file__).resolve()), *sys.argv[1:]]
    result = subprocess.run(command, env=env)
    return result.returncode


if __name__ == "__main__":
    sys.exit(main())
