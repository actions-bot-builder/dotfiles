#!/usr/bin/env -S uv run --script
# /// script
# dependencies = ["spotapi"]
# ///

import asyncio
import contextlib
import json
import os
import sys

from spotapi import Private


async def list_followed_artists() -> list[str]:
    cookie = os.environ.get("SPOTIFY_COOKIE", "").strip()
    if not cookie:
        raise RuntimeError("SPOTIFY_COOKIE is not set")

    artist_ids: set[str] = set()
    async with Private.from_cookies(cookie) as account:
        async for item in account.library.items():
            if item.kind != "artist" or not item.uri.startswith("spotify:artist:"):
                continue
            artist_ids.add(item.uri.removeprefix("spotify:artist:"))

    return sorted(artist_ids)


async def follow_artist_by_id(artist_id: str) -> None:
    cookie = os.environ.get("SPOTIFY_COOKIE", "").strip()
    if not cookie:
        raise RuntimeError("SPOTIFY_COOKIE is not set")

    async with Private.from_cookies(cookie) as account:
        await account.library.follow_artists(artist_id)


async def unfollow_artist_by_id(artist_id: str) -> None:
    cookie = os.environ.get("SPOTIFY_COOKIE", "").strip()
    if not cookie:
        raise RuntimeError("SPOTIFY_COOKIE is not set")

    async with Private.from_cookies(cookie) as account:
        await account.library.unfollow_artists(artist_id)


def main() -> int:
    if len(sys.argv) == 2 and sys.argv[1] == "list":
        command = "list"
    elif len(sys.argv) == 3 and sys.argv[1] == "follow":
        command = "follow"
        artist_id = sys.argv[2]
    elif len(sys.argv) == 3 and sys.argv[1] == "unfollow":
        command = "unfollow"
        artist_id = sys.argv[2]
    else:
        print("usage: spotify_bridge.py list | follow <artist_id> | unfollow <artist_id>",
              file=sys.stderr)
        return 2

    try:
        with contextlib.redirect_stdout(sys.stderr):
            if command == "list":
                artist_ids = asyncio.run(list_followed_artists())
            elif command == "follow":
                asyncio.run(follow_artist_by_id(artist_id))
            else:
                asyncio.run(unfollow_artist_by_id(artist_id))
    except Exception as error:
        print(f"spotify bridge failed: {error}", file=sys.stderr)
        return 1
    if command == "list":
        print(json.dumps({"ok": True, "followed_artist_ids": artist_ids}))
    elif command == "follow":
        print(json.dumps({"ok": True, "followed_artist_id": artist_id}))
    else:
        print(json.dumps({"ok": True, "unfollowed_artist_id": artist_id}))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
