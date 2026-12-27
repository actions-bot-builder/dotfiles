#!/usr/bin/env python3
"""Structural contract for the musicplayer Plasma widgets.

The widgets are QML packages, so most behaviour is covered by the shared
qmltestrunner suite. These checks protect the packaging contract that cannot be
seen from a unit test: ids match directory names, the taskbar remains
album-art-only, and both widgets render the same shared panel instead of two
hand-maintained copies.
"""

from __future__ import annotations

import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
PLASMOIDS = ROOT.parent / "plasmoids"
TASKBAR = PLASMOIDS / "org.commonui.musicplayer-taskbar"
CONTROL = PLASMOIDS / "org.commonui.musicplayer-control"
PANEL = PLASMOIDS / "common" / "MusicPlayerPanel.qml"


def fail(message: str) -> None:
    print(f"FAIL: {message}")
    raise SystemExit(1)


def read(path: pathlib.Path) -> str:
    if not path.is_file():
        fail(f"missing {path.relative_to(ROOT)}")
    return path.read_text(encoding="utf-8")


def metadata(package: pathlib.Path, expected_id: str) -> None:
    data = json.loads(read(package / "metadata.json"))
    plugin = data.get("KPlugin", {})
    if plugin.get("Id") != expected_id:
        fail(f"{package.name} KPlugin.Id is {plugin.get('Id')!r}, expected {expected_id!r}")
    if data.get("KPackageStructure") != "Plasma/Applet":
        fail(f"{package.name} is not a Plasma applet package")


def main() -> None:
    if (PLASMOIDS / "com.user.qlstatus").exists():
        fail("old com.user.qlstatus package still exists")

    metadata(TASKBAR, "org.commonui.musicplayer-taskbar")
    metadata(CONTROL, "org.commonui.musicplayer-control")

    taskbar = read(TASKBAR / "contents/ui/main.qml")
    for required in (
        "preferredRepresentation: compactRepresentation",
        "implicitWidth: artSize",
        "implicitHeight: artSize",
        "Shared.PlayerBridge",
        "noCoverSource",
        "bridge.startMinimized()",
        "onWheel",
        "seekRelative",
        "sourceSize.width",
        "compactMouse.artSize * Screen.devicePixelRatio",
        "Shared.MusicPlayerPanel",
    ):
        if required not in taskbar:
            fail(f"taskbar main.qml is missing {required!r}")
    if "UI.WaveformBar" in taskbar or "QListView" in taskbar:
        fail("taskbar main.qml must not carry its own panel layout")
    if "root.expanded = true" not in taskbar:
        fail("the taskbar empty icon does not open its popup while starting the player")

    control = read(CONTROL / "contents/ui/main.qml")
    for required in (
        "preferredRepresentation: fullRepresentation",
        "Shared.PlayerBridge",
        "Shared.MusicPlayerPanel",
        "implicitWidth: UI.Theme.controlHeight",
        "implicitHeight: UI.Theme.controlHeight",
        "compactMouse.implicitWidth * Screen.devicePixelRatio",
    ):
        if required not in control:
            fail(f"control main.qml is missing {required!r}")
    if "UI.WaveformBar" in control:
        fail("control main.qml must not carry its own panel layout")

    no_cover = PLASMOIDS / "common" / "nocover.svg"
    if not no_cover.is_file():
        fail("common/nocover.svg is missing")
    if read(no_cover) != read(ROOT / "resources" / "nocover.svg"):
        fail("common/nocover.svg drifted from the musicplayer placeholder")
    for label, source in (("taskbar", taskbar), ("control", control)):
        if 'Qt.resolvedUrl("../../../common/nocover.svg")' not in source:
            fail(f"{label} main.qml does not point noCoverSource at the shared disc")

    panel = read(PANEL)
    for required in (
        "UI.WaveformBar",
        "audioFile: root.player ? root.player.currentFilePath",
        "rangeSelectionEnabled: false",
        "onSeekRequested",
        "media-skip-backward",
        "media-playback-start",
        "media-skip-forward",
        "player.togglePlayPause()",
        "player.nextTrack()",
        "player.prevTrack()",
        "UI.SegmentedButtonGroup",
        "root.player.setRepeatMode(index)",
        "player.showLibrary()",
        "player.selectPlaylist(",
        "player.playTrackByPath(",
        "onDoubleClicked:",
        "root.selectedTrackPath = String(trackRow.modelData.p || \"\")",
        "root.player.setLibrarySort(",
        "root.player.setSearchQuery(",
        "qsTr(\"All Tracks\")",
        "PLAYLISTS",
        "ARTIST",
        "TITLE",
        "sourceSize.width",
        "root.artworkSize * Screen.devicePixelRatio",
    ):
        if required not in panel:
            fail(f"common/MusicPlayerPanel.qml is missing {required!r}")
    if "settingsButton" in panel:
        fail("common/MusicPlayerPanel.qml must not include a settings button")
    if "UI.SeekBar" in panel:
        fail("the panel must use the waveform, not a second seekbar")
    if "searchArtist(" in panel:
        fail("artist text or links still generate an artist search filter")
    if "PlayerUtils.filterTracks" in panel or "filterTracks(" in panel:
        fail("panel filters app rows locally; the C++ proxy owns search and artist aliases")
    utils = read(PLASMOIDS / "common/PlayerUtils.js")
    if "function filterTracks" in utils or "searchTokens" in utils:
        fail("PlayerUtils duplicates the app's track filter instead of using LibraryFilterProxy")

    bridge = read(PLASMOIDS / "common/PlayerBridge.qml")
    for required in ("--minimized", "function openWindow", "SignalWatcher",
                     "function requestStatus", "function requestTracks", "plasmoidTracksJson",
                     "plasmoidStatusJson", "plasmoidStatusChanged", "plasmoidTracksChanged",
                     "function dbusplasmoidStatusChanged", "function dbusplasmoidTracksChanged",
                     "function dbusplasmoidArtistLinksChanged", "function dbusplasmoidArtworkReady",
                     "function dbusNameOwnerChanged",
                     "function playerMessage", "new DBus.dbusMessage",
                     "interface: iface",
                     "bridgeEnabled",
                     "/org/dotfiles/musicplayer",
                     "function togglePlayPause", "function stopPlayback",
                     "function setRepeatMode",
                     "bridge.callPlayer(\"startPlayback\", [])",
                     "function startMinimized", "playerStartRequested",
                     "function openSettings",
                     "function anchorClock", "function advanceClock",
                     "function holdLocalState", "function nextLoopState"):
        if required not in bridge:
            fail(f"PlayerBridge.qml is missing {required!r}")
    player_watchers = [
        match.group("body")
        for match in re.finditer(r"DBus\.SignalWatcher\s*\{(?P<body>.*?)\n    \}", bridge, re.S)
        if 'service: "org.dotfiles.musicplayer"' in match.group("body")
    ]
    if len(player_watchers) != 1:
        fail(
            "PlayerBridge.qml must use exactly one musicplayer SignalWatcher; "
            "duplicate watchers warn about each other's signals"
        )
    for handler in ("dbusplasmoidStatusChanged", "dbusplasmoidTracksChanged",
                    "dbusplasmoidArtistLinksChanged", "dbusplasmoidArtworkReady"):
        if f"function {handler}" not in player_watchers[0]:
            fail(f"the musicplayer SignalWatcher is missing handler {handler!r}")
    if "dbus-send" in bridge or "qdbus" in bridge or "status.json" in bridge or "tracks.json" in bridge:
        fail("PlayerBridge.qml still polls runtime files or invokes D-Bus through shell commands")
    if "--headless" in bridge or "startInBackground" in bridge:
        fail("PlayerBridge.qml still launches the removed daemon mode")
    if "function onReceivedSignal" in bridge:
        fail("PlayerBridge.qml uses a non-matching handler for Plasma D-Bus signals")
    if "DBus.DBusMessage" in bridge or "DBus.INT32" in bridge or "DBus.INT64" in bridge:
        fail("PlayerBridge.qml uses constructors unavailable in the installed Plasma DBus module")
    if "QtWebSockets" in bridge or "WebSocket {" in bridge:
        fail("PlayerBridge.qml must use D-Bus without QML sockets")
    if "/org/mpris/MediaPlayer2/Player" in bridge:
        fail("PlayerBridge.qml still targets the nonexistent MPRIS /Player object")

    header = read(ROOT / "src/ui/mainwindow.h")
    for required in ("void togglePlayPause();", "void startPlayback();", "void stopPlayback();",
                     "void setRepeatMode(int mode);",
                     "void openSettings();",
                     "QString plasmoidStatusJson();",
                     "void setPlasmoidLibrarySort(int column, int order);",
                     "void setPlasmoidSearchQuery(const QString &query);",
                     "void plasmoidStatusChanged(const QString &statusJson);",
                     "void plasmoidTracksChanged(const QString &tracksJson);"):
        if required not in header:
            fail(f"mainwindow.h does not export {required!r} to D-Bus")

    main = read(ROOT / "src/main.cpp")
    if "--headless" in main or "startHidden" in main:
        fail("musicplayer main still enables the removed background backend")
    if (
        'QStringLiteral("minimized")' not in main
        or "parser.isSet(minimizedOption)" not in main
        or "prepareMinimizedStartup()" not in main
        or "options.makeWindow = [startMinimized]" not in main
    ):
        fail("musicplayer does not set minimized state before its first show")
    if "mainWindow->startPlayback()" not in main:
        fail("musicplayer --play still toggles instead of starting playback")

    makefile = read(ROOT / "Makefile")
    if "$(MAKE) -C $(CURDIR) test-plasmoids" not in makefile:
        fail("the standalone test target does not run the plasmoid checks")

    print("ok: musicplayer plasmoid packaging")


if __name__ == "__main__":
    main()
    sys.exit(0)
