from pathlib import Path


APP_ROOT = Path(__file__).resolve().parents[2]
PLASMOID = APP_ROOT / "rclone-go/plasmoids/com.user.mytoolbox-widget/contents/ui/main.qml"


def test_mytoolbox_sections_and_actions_are_visible_in_order():
    qml = PLASMOID.read_text(encoding="utf-8")
    sections = [
        "Dotfiles Sync",
        "L4D2 Servers",
        "Twitch Live",
        "Shared Links",
        "Rclone Remotes",
    ]
    markers = [f'text: "{section}"' for section in sections]
    positions = [qml.index(marker) for marker in markers]
    assert positions == sorted(positions)
    assert "Utils.linkUrl(linkRow.modelData)" in qml
    assert "Qt.openUrlExternally" in qml
    assert "Utils.twitchUrl(streamRow.login)" in qml


def test_mytoolbox_twitch_card_is_a_toggleable_accordion():
    qml = PLASMOID.read_text(encoding="utf-8")
    assert "property bool twitchExpanded: true" in qml
    assert "onClicked: root.twitchExpanded = !root.twitchExpanded" in qml
    assert "onTapped: root.twitchExpanded = true" in qml
    assert "visible: !root.twitchExpanded" in qml
    assert "visible: root.twitchExpanded" in qml
    assert "Utils.avatarRowStep(" in qml
    assert "x: index * twitchAvatarRow.avatarStep" in qml


def test_mytoolbox_has_one_scroll_surface_and_collapsed_file_accordions():
    qml = PLASMOID.read_text(encoding="utf-8")
    assert qml.count("Flickable {") == 1
    assert qml.count("ScrollBar.vertical") == 1
    assert qml.count("clip: true") == 1
    assert "property bool filesExpanded: false" in qml
    assert "onClicked: remoteRow.filesExpanded = !remoteRow.filesExpanded" in qml
    assert "visible: remoteRow.filesExpanded && remoteRow.files.length > 0" in qml
    assert "interactive: !removed" in qml
    assert "clickable: !removed" in qml
