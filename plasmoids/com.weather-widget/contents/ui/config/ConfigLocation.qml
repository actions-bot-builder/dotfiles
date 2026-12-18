import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../../code/config-utils.js" as ConfigUtils
import "../../code/timezoneData.js" as TZData
import Qt.labs.qmlmodels
import org.kde.kirigami as Kirigami
import org.kde.kcmutils as KCM

KCM.SimpleKCM {
    id: generalConfigPage

    property alias cfg_reloadIntervalMin: reloadIntervalMin.value
    property string cfg_places
    property alias cfg_debugLogging: debugLogging.checked
    property double defaultFontPixelSize: Kirigami.Theme.defaultFont.pixelSize

    Component.onCompleted: {
        ConfigUtils.getPlacesArray().forEach(function (placeObj) {
            placesModel.appendRow({
                providerId: placeObj.providerId,
                placeAlias: placeObj.placeAlias,
                timezoneID: (placeObj.timezoneID !== undefined) ? placeObj.timezoneID : -1,
            })
        })
    }

    function placesModelChanged() {
        var newPlacesArray = []
        for (var i = 0; i < placesModel.rowCount; i++) {
            var placeObj = placesModel.getRow(i)
            newPlacesArray.push({
                providerId: placeObj.providerId,
                placeIdentifier: placeObj.placeIdentifier || ("latitude=36.6627&longitude=-6.2475&altitude=0"),
                placeAlias: placeObj.placeAlias,
                timezoneID: 146
            })
        }
        cfg_places = JSON.stringify(newPlacesArray)
    }

    TableModel {
        id: placesModel
        TableModelColumn { display: "providerId" }
        TableModelColumn { display: "placeAlias" }
        TableModelColumn { display: "timezoneID" }
    }

    ColumnLayout {
        width: parent.width
        spacing: 10

        Label {
            text: i18n("Current Locations (Loaded from ~/weather-widget/config.json at startup)")
            font.bold: true
        }

        ScrollView {
            Layout.fillWidth: true
            Layout.preferredHeight: 150
            TableView {
                id: mytableView
                anchors.fill: parent
                model: placesModel
                columnWidthProvider: function() { return parent.width / 3 }
                delegate: Rectangle {
                    implicitHeight: 30
                    border.color: Kirigami.Theme.alternateBackgroundColor
                    color: Kirigami.Theme.backgroundColor
                    Text {
                        anchors.centerIn: parent
                        text: display
                        color: Kirigami.Theme.textColor
                    }
                }
            }
        }

        RowLayout {
            Label { text: i18n("Reload interval") + ":" }
            SpinBox {
                id: reloadIntervalMin
                from: 10; to: 120; stepSize: 5
            }
            Label { text: i18nc("Abbreviation for minutes", "min") }
        }

        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            font.italic: true
            text: i18n("Note: To add or remove locations permanently, edit ~/weather-widget/config.json directly.")
        }

        CheckBox {
            id: debugLogging
            text: "Debug Logging"
        }
    }
}
