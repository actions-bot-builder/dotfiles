/*
 * Copyright 2015  Martin Kotelnik <clearmartin@seznam.cz>
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; either version 2 of
 * the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http: //www.gnu.org/licenses/>.
 */
// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Layouts
import org.kde.plasma.components as PlasmaComponents
import org.kde.kirigami as Kirigami
import Qt5Compat.GraphicalEffects
import CommonUi 1.0 as UI

GridLayout {
    id: iconAndText

    anchors.fill: parent

    property bool vertical: main.vertical
    property bool trayMode: false
    property bool reverseOrder: false
    property int layoutType: main.layoutType
    property int iconSizeMode: main.iconSizeMode
    property int textSizeMode: plasmoid.configuration.textSizeMode
    property int leftOuterMargin: plasmoid.configuration.leftOuterMargin
    property int rightOuterMargin: plasmoid.configuration.rightOuterMargin
    property int innerMargin: plasmoid.configuration.innerMargin
    property int topOuterMargin: plasmoid.configuration.topOuterMargin
    property int bottomOuterMargin: plasmoid.configuration.bottomOuterMargin
    property bool iconVisible: plasmoid.configuration.iconVisible
    property bool textVisible: plasmoid.configuration.textVisible
    property int widgetFontSize: plasmoid.configuration.widgetFontSize
    property int widgetIconSize: plasmoid.configuration.widgetIconSize
    property string widgetFontName: plasmoid.configuration.widgetFontName === "" ? UI.Theme.fontFamily : plasmoid.configuration.widgetFontName
    property string iconNameStr: main.iconNameStr.length > 0 ? main.iconNameStr : "\uf07b"
    property string temperatureStr: main.temperatureStr.length > 0 ? main.temperatureStr : "--"

    readonly property bool stackedLayout: !trayMode && layoutType === 1
    readonly property int iconColumnSpacing: trayMode
        ? (iconVisible && textVisible ? (vertical ? innerMargin - 17 : innerMargin - 19) : innerMargin)
        : (iconVisible && textVisible
            ? (vertical && layoutType === 0 ? innerMargin + (reverseOrder ? 2 : 3)
                : layoutType === 0 ? innerMargin + 8
                : vertical && layoutType === 1 ? innerMargin + (reverseOrder ? -11 : -1)
                : vertical ? innerMargin - 17
                : layoutType === 2 ? innerMargin - 13 : innerMargin)
            : innerMargin)

    uniformCellHeights: !trayMode && layoutType === 1 && vertical
    columnSpacing: iconColumnSpacing
    rowSpacing: !trayMode && layoutType === 1 ? innerMargin - 2 : 0
    rows: stackedLayout ? 2 : 1
    columns: stackedLayout ? 1 : 2

    Item {
        id: iconCell
        visible: compactWeatherIcon.text.length > 0

        Layout.row: iconAndText.stackedLayout ? (iconAndText.reverseOrder ? 1 : 0) : 0
        Layout.column: iconAndText.stackedLayout ? 0 : (iconAndText.reverseOrder ? 1 : 0)
        Layout.alignment: Qt.AlignCenter
        Layout.fillWidth: iconAndText.vertical
        Layout.fillHeight: !iconAndText.vertical
        Layout.minimumWidth: iconAndText.iconVisible
            ? (iconAndText.vertical ? 0 : compactWeatherIcon.paintedWidth) : 0
        Layout.maximumWidth: iconAndText.vertical ? Infinity : Layout.minimumWidth
        Layout.minimumHeight: iconAndText.iconVisible
            ? (iconAndText.vertical ? compactWeatherIcon.paintedHeight : 0) : 0
        Layout.maximumHeight: iconAndText.vertical ? Layout.minimumHeight : Infinity
        Layout.leftMargin: iconAndText.trayMode
            ? (iconAndText.vertical
                ? (iconAndText.width < 34 ? iconAndText.leftOuterMargin + 3 : iconAndText.width > 44 ? iconAndText.leftOuterMargin + 11 : iconAndText.width > 40 ? iconAndText.leftOuterMargin + 9 : iconAndText.width > 38 ? iconAndText.leftOuterMargin + 7 : iconAndText.leftOuterMargin + 5)
                : iconAndText.leftOuterMargin - 1)
            : iconAndText.reverseOrder
                ? (iconAndText.layoutType === 1
                    ? (iconAndText.vertical ? iconAndText.leftOuterMargin + 3 : iconAndText.leftOuterMargin)
                    : undefined)
                : (iconAndText.layoutType === 1
                    ? (iconAndText.vertical ? Kirigami.Units.smallSpacing + iconAndText.leftOuterMargin - 1 : Kirigami.Units.smallSpacing + iconAndText.leftOuterMargin - 6)
                    : iconAndText.vertical
                        ? (iconAndText.layoutType === 2 ? Kirigami.Units.smallSpacing + iconAndText.leftOuterMargin - 1 : Kirigami.Units.smallSpacing + iconAndText.leftOuterMargin - 3)
                        : iconAndText.layoutType === 2 ? iconAndText.leftOuterMargin + 1 : iconAndText.leftOuterMargin)
        Layout.topMargin: iconAndText.trayMode
            ? (iconAndText.vertical ? iconAndText.topOuterMargin - 7 : iconAndText.topOuterMargin + 1)
            : iconAndText.reverseOrder
                ? (iconAndText.vertical && iconAndText.layoutType === 0
                    ? iconAndText.topOuterMargin
                    : iconAndText.height < 22 && iconAndText.layoutType === 0
                        ? iconAndText.topOuterMargin + 1
                        : iconAndText.layoutType === 0 ? undefined
                        : iconAndText.layoutType === 2 ? iconAndText.topOuterMargin : undefined)
                : (iconAndText.vertical
                    ? iconAndText.topOuterMargin + 1
                    : iconAndText.layoutType === 1 ? iconAndText.topOuterMargin - 2 : iconAndText.layoutType === 2 ? iconAndText.topOuterMargin : iconAndText.height < 22 ? iconAndText.topOuterMargin + 1 : iconAndText.topOuterMargin)
        Layout.rightMargin: iconAndText.trayMode
            ? (iconAndText.vertical ? iconAndText.rightOuterMargin : undefined)
            : iconAndText.reverseOrder
                ? (iconAndText.vertical
                    ? (iconAndText.layoutType === 1 ? iconAndText.rightOuterMargin + 2 : iconAndText.layoutType === 2 ? iconAndText.rightOuterMargin + 3 : iconAndText.rightOuterMargin + 2)
                    : iconAndText.layoutType === 0 ? iconAndText.rightOuterMargin + 1 : iconAndText.layoutType === 2 ? iconAndText.rightOuterMargin + 1 : iconAndText.rightOuterMargin + 1)
                : iconAndText.layoutType === 1
                    ? (iconAndText.vertical ? iconAndText.rightOuterMargin + 3 : iconAndText.rightOuterMargin)
                    : undefined
        Layout.bottomMargin: iconAndText.trayMode
            ? (iconAndText.vertical ? iconAndText.bottomOuterMargin : iconAndText.bottomOuterMargin + 1)
            : iconAndText.reverseOrder
                ? (iconAndText.layoutType === 1
                    ? (iconAndText.vertical ? iconAndText.bottomOuterMargin + 1 : iconAndText.bottomOuterMargin - 1)
                    : iconAndText.vertical ? iconAndText.bottomOuterMargin
                    : iconAndText.layoutType === 0 ? iconAndText.bottomOuterMargin
                    : iconAndText.height < 22 ? iconAndText.bottomOuterMargin + 1 : iconAndText.bottomOuterMargin + 1)
                : (iconAndText.vertical && iconAndText.layoutType === 2 ? iconAndText.bottomOuterMargin + 5
                    : iconAndText.layoutType === 2 ? iconAndText.bottomOuterMargin - 1
                    : iconAndText.vertical && iconAndText.layoutType === 0 ? iconAndText.bottomOuterMargin - 1
                    : undefined)

        PlasmaComponents.Label {
            id: compactWeatherIcon
            visible: iconAndText.iconVisible
            color: UI.Theme.accent
            font {
                weight: Font.Normal
                family: "weathericons"
                pixelSize: iconAndText.trayMode && !iconAndText.vertical ? iconAndText.widgetIconSize * 0.69 : iconAndText.widgetIconSize
                pointSize: 0
            }
            minimumPixelSize: Math.round(Kirigami.Units.gridUnit / 2)
            fontSizeMode: iconAndText.iconSizeMode === 0
                ? (iconAndText.vertical ? Text.HorizontalFit : Text.VerticalFit) : Text.FixedSize
            wrapMode: Text.NoWrap
            verticalAlignment: iconAndText.trayMode || (iconAndText.reverseOrder && iconAndText.vertical && iconAndText.layoutType !== 2)
                ? Text.AlignVCenter
                : iconAndText.vertical && iconAndText.layoutType === 1 || iconAndText.layoutType === 2 ? Text.AlignTop : Text.AlignVCenter
            horizontalAlignment: Text.AlignHCenter
            text: iconAndText.iconNameStr
            anchors.fill: parent
        }

        DropShadow {
            anchors.fill: compactWeatherIcon
            radius: 3
            samples: 16
            spread: 0.8
            fast: true
            color: UI.Theme.pressed
            source: compactWeatherIcon
            visible: iconAndText.iconVisible && plasmoid.configuration.iconDropShadow
        }
    }

    Item {
        id: temperatureCell
        visible: temperatureText.text.length > 0

        Layout.row: iconAndText.stackedLayout ? (iconAndText.reverseOrder ? 0 : 1) : 0
        Layout.column: iconAndText.stackedLayout ? 0 : (iconAndText.reverseOrder ? 0 : 1)
        Layout.alignment: !iconAndText.trayMode && !iconAndText.reverseOrder && iconAndText.layoutType === 2
            ? Qt.AlignBottom
            : iconAndText.reverseOrder && iconAndText.layoutType === 2
                ? (iconAndText.vertical ? Qt.AlignCenter : Qt.AlignTop) : Qt.AlignCenter
        Layout.fillWidth: iconAndText.vertical
        Layout.fillHeight: !iconAndText.vertical
        Layout.minimumWidth: iconAndText.textVisible
            ? (iconAndText.vertical ? 0 : (iconAndText.trayMode ? iconAndText.width * 0.84 : temperatureText.paintedWidth)) : 0
        Layout.maximumWidth: iconAndText.vertical ? Infinity
            : iconAndText.trayMode ? iconAndText.width * 0.84 : Layout.minimumWidth
        Layout.minimumHeight: iconAndText.textVisible
            ? (iconAndText.vertical ? (iconAndText.trayMode ? iconAndText.height * 0.84 : temperatureText.paintedHeight) : 0) : 0
        Layout.maximumHeight: iconAndText.vertical
            ? (iconAndText.trayMode ? iconAndText.height * 0.84 : Layout.minimumHeight)
            : !iconAndText.trayMode && iconAndText.layoutType === 2 ? iconAndText.height * 0.69 : Infinity
        Layout.leftMargin: iconAndText.trayMode
            ? (iconAndText.vertical ? iconAndText.leftOuterMargin : undefined)
            : iconAndText.reverseOrder
                ? (iconAndText.layoutType === 1
                    ? (iconAndText.vertical ? Kirigami.Units.smallSpacing + iconAndText.leftOuterMargin - 1 : Kirigami.Units.smallSpacing + iconAndText.leftOuterMargin - 5)
                    : iconAndText.vertical
                        ? (iconAndText.layoutType === 2 ? Kirigami.Units.smallSpacing + iconAndText.leftOuterMargin - 1 : Kirigami.Units.smallSpacing + iconAndText.leftOuterMargin - 2)
                        : iconAndText.layoutType === 2 ? iconAndText.leftOuterMargin + 1 : iconAndText.leftOuterMargin - 1)
                : iconAndText.layoutType === 1
                    ? (iconAndText.vertical ? iconAndText.leftOuterMargin + 3 : iconAndText.leftOuterMargin)
                    : undefined
        Layout.topMargin: iconAndText.trayMode
            ? (iconAndText.vertical ? iconAndText.topOuterMargin : iconAndText.topOuterMargin + 3)
            : iconAndText.reverseOrder
                ? (iconAndText.vertical
                    ? (iconAndText.layoutType === 1 ? iconAndText.topOuterMargin - 4 : iconAndText.layoutType === 2 ? iconAndText.topOuterMargin : iconAndText.topOuterMargin - 1)
                    : iconAndText.layoutType === 1 ? iconAndText.topOuterMargin - 2 : iconAndText.layoutType === 2 ? iconAndText.topOuterMargin : iconAndText.height < 22 ? iconAndText.topOuterMargin + 1 : iconAndText.topOuterMargin)
                : iconAndText.vertical && iconAndText.layoutType === 0
                    ? iconAndText.topOuterMargin - 1
                    : iconAndText.layoutType === 0 ? undefined
                    : iconAndText.layoutType === 2 ? iconAndText.topOuterMargin : undefined
        Layout.rightMargin: iconAndText.trayMode
            ? (iconAndText.vertical
                ? (iconAndText.width < 34 ? iconAndText.rightOuterMargin + 3 : iconAndText.width > 44 ? iconAndText.rightOuterMargin + 11 : iconAndText.width > 40 ? iconAndText.rightOuterMargin + 9 : iconAndText.width > 38 ? iconAndText.rightOuterMargin + 7 : iconAndText.rightOuterMargin + 5)
                : iconAndText.rightOuterMargin - 2)
            : iconAndText.reverseOrder
                ? (iconAndText.layoutType === 1
                    ? (iconAndText.vertical ? iconAndText.rightOuterMargin + 3 : iconAndText.rightOuterMargin)
                    : undefined)
            : iconAndText.vertical
                ? (iconAndText.layoutType === 1 ? iconAndText.rightOuterMargin + 2 : iconAndText.layoutType === 2 ? iconAndText.rightOuterMargin + 3 : iconAndText.rightOuterMargin + (iconAndText.reverseOrder ? 2 : 1))
                : iconAndText.layoutType === 2 ? iconAndText.rightOuterMargin + 1 : iconAndText.rightOuterMargin + 1
        Layout.bottomMargin: iconAndText.trayMode
            ? (iconAndText.vertical ? iconAndText.bottomOuterMargin - 13 : iconAndText.bottomOuterMargin - 5)
            : iconAndText.reverseOrder
                ? (iconAndText.vertical ? iconAndText.bottomOuterMargin : iconAndText.height < 22 && iconAndText.layoutType === 0 ? iconAndText.bottomOuterMargin + 1 : iconAndText.layoutType === 0 ? undefined : iconAndText.layoutType === 2 ? iconAndText.bottomOuterMargin : undefined)
                : (iconAndText.layoutType === 1
                    ? (iconAndText.vertical ? iconAndText.bottomOuterMargin - 4 : iconAndText.bottomOuterMargin - 1)
                    : iconAndText.vertical
                        ? (iconAndText.layoutType === 0 ? iconAndText.bottomOuterMargin - 2 : iconAndText.bottomOuterMargin)
                        : iconAndText.layoutType === 0
                            ? (iconAndText.height < 22 ? iconAndText.bottomOuterMargin + 2 : iconAndText.bottomOuterMargin)
                            : iconAndText.height < 22 ? iconAndText.bottomOuterMargin + 1 : iconAndText.bottomOuterMargin + 1)

        PlasmaComponents.Label {
            id: temperatureText
            visible: iconAndText.textVisible
            color: UI.Theme.text
            font {
                weight: Font.Normal
                family: iconAndText.widgetFontName
                pixelSize: iconAndText.widgetFontSize
                pointSize: 0
            }
            minimumPixelSize: Math.round(Kirigami.Units.gridUnit / 2)
            fontSizeMode: iconAndText.textSizeMode === 0
                ? (iconAndText.trayMode ? Text.Fit : iconAndText.vertical ? Text.HorizontalFit : Text.VerticalFit)
                : Text.FixedSize
            wrapMode: Text.NoWrap
            width: iconAndText.trayMode ? 0 : undefined
            height: iconAndText.trayMode ? 0 : undefined
            verticalAlignment: iconAndText.trayMode ? Text.AlignVCenter
                : iconAndText.layoutType === 0 ? Text.AlignVCenter
                : iconAndText.reverseOrder ? Text.AlignTop : Text.AlignBottom
            horizontalAlignment: Text.AlignHCenter
            text: iconAndText.temperatureStr
            anchors.fill: parent
        }

        DropShadow {
            anchors.fill: temperatureText
            radius: 3
            samples: 16
            spread: 0.8
            fast: true
            color: UI.Theme.pressed
            source: temperatureText
            visible: iconAndText.textVisible && plasmoid.configuration.textDropShadow
        }
    }
}
