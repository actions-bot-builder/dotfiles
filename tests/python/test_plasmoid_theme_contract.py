from __future__ import annotations

import re
from pathlib import Path


APP_ROOT = Path(__file__).resolve().parents[2]
PLASMOIDS_ROOT = APP_ROOT / "plasmoids"
HEX_COLOR = re.compile(r"(?<![A-Za-z0-9_])#[0-9A-Fa-f]{3,8}(?![A-Za-z0-9_])")
NAMED_COLOR_PROPERTY = re.compile(
    r"(?:property\s+color\s+\w+|(?:border\.)?color|fillColor|backgroundColor|lineColor)"
    r"\s*:\s*['\"](?:black|white|red|green|blue|yellow|cyan|magenta|gray|grey)['\"]",
    re.IGNORECASE,
)
LITERAL_COLOR_FUNCTION = re.compile(
    r"\bQt\.(?:rgba|hsva|hsla)\(\s*"
    r"(?:\d+(?:\.\d*)?|\.\d+)\s*,\s*"
    r"(?:\d+(?:\.\d*)?|\.\d+)\s*,\s*"
    r"(?:\d+(?:\.\d*)?|\.\d+)\s*,"
)


def strip_qml_comments(source: str) -> str:
    """Remove QML comments while preserving quoted text and line numbers."""
    output: list[str] = []
    index = 0
    quote: str | None = None
    while index < len(source):
        char = source[index]
        if quote:
            output.append(char)
            if char == "\\" and index + 1 < len(source):
                index += 1
                output.append(source[index])
            elif char == quote:
                quote = None
        elif char in {"'", '"'}:
            quote = char
            output.append(char)
        elif source.startswith("//", index):
            newline = source.find("\n", index)
            if newline == -1:
                break
            output.append("\n")
            index = newline
        elif source.startswith("/*", index):
            end = source.find("*/", index + 2)
            if end == -1:
                break
            output.extend("\n" for char in source[index : end + 2] if char == "\n")
            index = end + 1
        else:
            output.append(char)
        index += 1
    return "".join(output)


def _qml_presentation_files() -> list[Path]:
    files = list(PLASMOIDS_ROOT.glob("*/contents/ui/**/*.qml"))
    files.extend((PLASMOIDS_ROOT / "common").glob("*.qml"))
    return sorted(path for path in files if "theme" not in path.relative_to(PLASMOIDS_ROOT).parts)


def test_plasmoid_qml_uses_theme_colors_instead_of_literals() -> None:
    problems: list[str] = []
    for path in _qml_presentation_files():
        source = strip_qml_comments(path.read_text(encoding="utf-8"))
        # This is an input-format hint for a configurable calendar color, not a
        # color painted by the widget.
        source = source.replace("#AARRGGBB", "")
        matches = [
            *HEX_COLOR.finditer(source),
            *NAMED_COLOR_PROPERTY.finditer(source),
            *LITERAL_COLOR_FUNCTION.finditer(source),
        ]
        for match in matches:
            line = source.count("\n", 0, match.start()) + 1
            problems.append(f"{path.relative_to(APP_ROOT)}:{line}: {match.group(0)}")

    assert not problems, "Use a CommonUi theme role instead of hardcoded QML colors:\n" + "\n".join(problems)


def test_plasmoid_entry_points_follow_the_shared_theme() -> None:
    shared_theme = (APP_ROOT / "libs/common-qt-qml/CommonUi/ThemePalette.qml").read_text(
        encoding="utf-8"
    )
    assert re.search(
        r'property\s+color\s+window\s*:\s*configuredColor\('
        r'"window",\s*Tokens\.colorSurfaceWindow\)',
        shared_theme,
    )
    assert "ThemeBridge.NativeTheme.colors" in shared_theme

    entries = sorted(PLASMOIDS_ROOT.glob("*/contents/ui/main.qml"))
    assert entries
    for entry in entries:
        source = entry.read_text(encoding="utf-8")
        package = entry.relative_to(PLASMOIDS_ROOT).parts[0]
        if package == "org.kde.plasma.eventcalendarfork":
            popup = (entry.parent / "PopupView.qml").read_text(encoding="utf-8")
            assert "Plasmoid.backgroundHints: PlasmaCore.Types.NoBackground" in source
            assert "UI.Theme.window" in popup
            assert 'import CommonUi 1.0 as UI' in popup
            assert not (PLASMOIDS_ROOT / package / "contents/ui/theme").exists()
        else:
            assert "import CommonUi 1.0" in source, entry
            assert " as UI" in source, entry
            assert "PlasmaCore.Types.NoBackground" in source, entry


def test_media_session_card_uses_a_non_conflicting_volume_signal() -> None:
    ui = PLASMOIDS_ROOT / "org.commonui.media" / "contents" / "ui"
    card = (ui / "MediaSessionCard.qml").read_text(encoding="utf-8")
    main = (ui / "main.qml").read_text(encoding="utf-8")

    # QML synthesizes `volumeChanged` for the required `volume` property.
    # Declaring that signal again makes MediaSessionCard uncreatable.
    assert "required property double volume" in card
    assert "signal volumeChangeRequested(double value)" in card
    assert "signal volumeChanged(" not in card
    assert "root.volumeChangeRequested(frac)" in card
    assert "onVolumeChangeRequested:" in main


def test_weather_tray_and_desktop_modes_share_qml_components() -> None:
    weather_ui = PLASMOIDS_ROOT / "com.weather-widget" / "contents" / "ui"
    main = (weather_ui / "main.qml").read_text(encoding="utf-8")
    compact = (weather_ui / "CompactRepresentation.qml").read_text(encoding="utf-8")
    compact_item = (weather_ui / "CompactItem.qml").read_text(encoding="utf-8")
    full_tray = (weather_ui / "FullRepresentationInTray.qml").read_text(encoding="utf-8")

    assert "CompactRepresentation { trayMode: true }" in main
    assert "property bool trayMode" in compact
    assert "trayMode: true" in compact
    assert "CompactItem {" in compact
    assert "reverseOrder: true" in compact
    assert "property bool trayMode" in compact_item
    assert "property bool reverseOrder" in compact_item
    assert "Meteogram {" in full_tray
    assert "trayMode: true" in full_tray
    assert "WeatherFooter {" in (weather_ui / "FullRepresentation.qml").read_text(
        encoding="utf-8"
    )
    assert "WeatherFooter {" in full_tray
    assert "formatFullRepresentationTitle()" in main
    assert "main.formatFullRepresentationTitle()" in (
        weather_ui / "FullRepresentation.qml"
    ).read_text(encoding="utf-8")
    assert "main.formatFullRepresentationTitle()" in full_tray
    footer = (weather_ui / "WeatherFooter.qml").read_text(encoding="utf-8")
    assert "property string creditLabel" in footer
    assert "property string creditUrl" in footer
    assert "property bool trayMode" in footer
    for duplicate in (
        "CompactRepresentationInTray.qml",
        "CompactIteminTray.qml",
        "CompactItemReverse.qml",
        "MeteogramInTray.qml",
        "NextDayItem.qml",
        "NextDayItemInTray.qml",
        "NextDayPeriodItemInTray.qml",
    ):
        assert not (weather_ui / duplicate).exists(), duplicate
