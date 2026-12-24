// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Controls as QQC2
import org.kde.kirigami as Kirigami
import CommonUi 1.0 as UI

Kirigami.FormLayout {
    id: generalPage

    property alias cfg_showAnimation: showAnimationCheckbox.checked
    property alias cfg_counterColor: colorCombo.currentValue
    property alias cfg_incrementStep: incrementSpinBox.value
    property alias cfg_maxValue: maxValueSpinBox.value

    UI.CheckBox {
        id: showAnimationCheckbox
        Kirigami.FormData.label: i18n("Appearance:")
        text: i18n("Show animation")
    }

    UI.ComboBox {
        id: colorCombo
        Kirigami.FormData.label: i18n("Counter color:")
        model: [
            { text: i18n("Theme color"), value: "" },
            { text: i18n("Red"), value: UI.Theme.danger.toString() },
            { text: i18n("Green"), value: UI.Theme.success.toString() },
            { text: i18n("Blue"), value: UI.Theme.info.toString() }
        ]
        textRole: "text"
        valueRole: "value"
        onActivated: cfg_counterColor = currentValue
    }

    QQC2.SpinBox {
        id: incrementSpinBox
        Kirigami.FormData.label: i18n("Increment step:")
        from: 1
        to: 100
    }

    QQC2.SpinBox {
        id: maxValueSpinBox
        Kirigami.FormData.label: i18n("Maximum value:")
        from: 1
        to: 9999
    }
}
