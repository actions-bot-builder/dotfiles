// Legacy QML/JS keeps var declarations in block scope; changing to let would alter closure semantics.
// qmllint disable block-scope-var-declaration
// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../../code/config-utils.js" as ConfigUtils
import Qt.labs.qmlmodels
import org.kde.kirigami as Kirigami
import org.kde.kcmutils as KCM
import Watchers.Native 1.0 as Native

KCM.SimpleKCM {
    id: generalConfigPage

    property alias cfg_reloadIntervalMin: reloadIntervalMin.value
    property string cfg_places
    property int cfg_placeIndex: 0
    property alias cfg_debugLogging: debugLogging.checked
    property double defaultFontPixelSize: Kirigami.Theme.defaultFont.pixelSize
    property var loadedPlaces: []
    property var locationNames: []
    readonly property string externalConfigPath: jsonStore.configPath("weather-widget", "config.json")

    Native.NativeJsonStore {
        id: jsonStore
    }

    Component.onCompleted: {
        var loaded = jsonStore.loadConfig(externalConfigPath, {})
        var configObj = (loaded && loaded.ok && loaded.value) ? loaded.value : ({})
        var sourcePlaces = ConfigUtils.getPlacesArray()
        if (configObj.places && typeof configObj.places.length === "number" && configObj.places.length > 0) {
            var mappedPlaces = []
            for (var i = 0; i < configObj.places.length; i++) {
                var p = configObj.places[i]
                if (!p) continue
                var identifier = p.placeIdentifier
                if (!identifier && p.lat !== undefined && p.lon !== undefined) {
                    identifier = "latitude=" + p.lat + "&longitude=" + p.lon + "&altitude=0"
                }
                var alias = p.placeAlias || p.name || ""
                if (!identifier || !alias) continue
                mappedPlaces.push({
                    providerId: p.providerId || "om",
                    placeIdentifier: String(identifier),
                    placeAlias: String(alias),
                    timezoneID: p.timezoneID !== undefined ? parseInt(p.timezoneID) : 146
                })
            }
            if (mappedPlaces.length > 0) {
                sourcePlaces = mappedPlaces
            }
        }

        loadedPlaces = sourcePlaces
        var names = []
        var selectedIndex = -1
        for (var j = 0; j < sourcePlaces.length; j++) {
            var placeObj = sourcePlaces[j]
            placesModel.appendRow({
                providerId: placeObj.providerId || "om",
                placeAlias: placeObj.placeAlias || "",
                timezoneID: (placeObj.timezoneID !== undefined) ? placeObj.timezoneID : -1,
            })
            names.push(placeObj.placeAlias || placeObj.placeIdentifier || "")
            if (typeof configObj.currentLocation === "string" && configObj.currentLocation.length > 0 &&
                (placeObj.placeAlias === configObj.currentLocation ||
                 placeObj.placeIdentifier === configObj.currentLocation)) {
                selectedIndex = j
            }
        }
        locationNames = names
        if (selectedIndex < 0 && typeof configObj.placeIndex === "number" &&
            isFinite(configObj.placeIndex) && Math.floor(configObj.placeIndex) === configObj.placeIndex &&
            configObj.placeIndex >= 0 && configObj.placeIndex < sourcePlaces.length) {
            selectedIndex = configObj.placeIndex
        }
        if (selectedIndex < 0 && cfg_placeIndex >= 0 && cfg_placeIndex < sourcePlaces.length) {
            selectedIndex = cfg_placeIndex
        }
        if (selectedIndex < 0 && sourcePlaces.length > 0) {
            selectedIndex = 0
        }
        currentLocationComboBox.currentIndex = selectedIndex
    }

    function placesModelChanged() {
        var newPlacesArray = []
        for (var i = 0; i < placesModel.rowCount; i++) {
            var placeObj = placesModel.getRow(i)
            var existing = loadedPlaces[i] || {}
            newPlacesArray.push({
                providerId: placeObj.providerId,
                placeIdentifier: existing.placeIdentifier || placeObj.placeIdentifier || "",
                placeAlias: placeObj.placeAlias,
                timezoneID: (placeObj.timezoneID !== undefined) ? placeObj.timezoneID : -1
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
            text: i18n("Current Locations (Loaded from ~/.config/weather-widget/config.json at startup)")
            font.bold: true
        }

        RowLayout {
            Layout.fillWidth: true
            Label { text: i18n("Current location") + ":" }
            ComboBox {
                id: currentLocationComboBox
                Layout.fillWidth: true
                model: generalConfigPage.locationNames
                enabled: generalConfigPage.locationNames.length > 0
                onActivated: function (index) {
                    generalConfigPage.cfg_placeIndex = index
                }
            }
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
            text: i18n("Note: To add or remove locations permanently, edit ~/.config/weather-widget/config.json directly.")
        }

        CheckBox {
            id: debugLogging
            text: "Debug Logging"
        }
    }
}
