"""Exercise the authenticated follow commands without contacting Spotify."""

import contextlib
import importlib.util
import io
import json
import os
import sys
import types
import unittest
from pathlib import Path
from unittest.mock import patch


BRIDGE_PATH = Path(sys.argv.pop(1))


class FakeLibrary:
    def __init__(self) -> None:
        self.calls: list[tuple[str, tuple[str, ...]]] = []

    async def follow_artists(self, *artists: str) -> None:
        self.calls.append(("follow", artists))

    async def unfollow_artists(self, *artists: str) -> None:
        self.calls.append(("unfollow", artists))


class FakeAccount:
    def __init__(self, library: FakeLibrary) -> None:
        self.library = library

    async def __aenter__(self) -> "FakeAccount":
        return self

    async def __aexit__(self, *_: object) -> None:
        return None


class FakePrivate:
    library = FakeLibrary()
    cookies: list[str] = []

    @classmethod
    def from_cookies(cls, cookie: str) -> FakeAccount:
        cls.cookies.append(cookie)
        return FakeAccount(cls.library)


fake_spotapi = types.ModuleType("spotapi")
fake_spotapi.Private = FakePrivate
sys.modules["spotapi"] = fake_spotapi
spec = importlib.util.spec_from_file_location("spotify_bridge_under_test", BRIDGE_PATH)
assert spec is not None and spec.loader is not None
bridge = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bridge)


class SpotifyBridgeTest(unittest.TestCase):
    def setUp(self) -> None:
        FakePrivate.library.calls.clear()
        FakePrivate.cookies.clear()

    def run_action(self, action: str) -> tuple[int, str]:
        output = io.StringIO()
        with patch.dict(os.environ, {"SPOTIFY_COOKIE": "mock-session"}), patch.object(
            sys, "argv", [str(BRIDGE_PATH), action, "artist-id"]
        ), contextlib.redirect_stdout(output):
            result = bridge.main()
        return result, output.getvalue()

    def test_follow_calls_spotapi_and_reports_artist(self) -> None:
        result, output = self.run_action("follow")

        self.assertEqual(result, 0)
        self.assertEqual(FakePrivate.cookies, ["mock-session"])
        self.assertEqual(FakePrivate.library.calls, [("follow", ("artist-id",))])
        self.assertEqual(
            json.loads(output), {"ok": True, "followed_artist_id": "artist-id"}
        )

    def test_unfollow_calls_spotapi_and_reports_artist(self) -> None:
        result, output = self.run_action("unfollow")

        self.assertEqual(result, 0)
        self.assertEqual(FakePrivate.cookies, ["mock-session"])
        self.assertEqual(FakePrivate.library.calls, [("unfollow", ("artist-id",))])
        self.assertEqual(
            json.loads(output), {"ok": True, "unfollowed_artist_id": "artist-id"}
        )


if __name__ == "__main__":
    unittest.main()
