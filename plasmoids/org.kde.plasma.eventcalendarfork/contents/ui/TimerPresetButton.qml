import QtQuick
import QtQuick.Layouts
import org.kde.plasma.components as PlasmaComponents3
import "./theme" as UI

// https://github.com/KDE/plasma-framework/blob/master/src/declarativeimports/plasmacomponents3/Button.qml#L35
UI.Button {
	// UI.Button already sets Layout.minimumWidth since KF5 v5.68
	Layout.preferredWidth: appletConfig.timerButtonWidth
}
