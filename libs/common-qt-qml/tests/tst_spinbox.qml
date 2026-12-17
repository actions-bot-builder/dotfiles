import QtQuick
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "SpinBox"

    function createSpinBox(component) {
        const spinBox = component.createObject(testCase)
        verify(spinBox !== null, "did not instantiate CommonUi SpinBox")
        return spinBox
    }

    function test_decimalValuesBoundsStepsAndFormatting() {
        const spinBox = createSpinBox(decimalSpinBoxComponent)
        let modifiedCount = 0
        spinBox.valueModified.connect(() => ++modifiedCount)

        compare(spinBox.value, 1.25)
        compare(spinBox.displayText, "1.25")

        spinBox.stepBy(1)
        compare(spinBox.value, 1.5)
        compare(spinBox.displayText, "1.50")
        compare(modifiedCount, 1)

        spinBox.stepBy(-1)
        compare(spinBox.value, 1.25)
        compare(modifiedCount, 2)

        spinBox.value = 1.256
        compare(spinBox.value, 1.26)
        compare(spinBox.displayText, "1.26")

        spinBox.value = spinBox.to
        spinBox.stepBy(1)
        compare(spinBox.value, 2.5)
        verify(!spinBox.canStepUp)

        spinBox.value = spinBox.from
        spinBox.stepBy(-1)
        compare(spinBox.value, -1.5)
        verify(!spinBox.canStepDown)

        spinBox.destroy()
    }

    function test_decimalTextCommitsAndRejectsInvalidInput() {
        const spinBox = createSpinBox(decimalSpinBoxComponent)
        let modifiedCount = 0
        spinBox.valueModified.connect(() => ++modifiedCount)

        spinBox.editorItem.text = "-0.75"
        spinBox.inputDirty = true
        verify(spinBox.finishEditing())
        compare(spinBox.value, -0.75)
        compare(spinBox.editorItem.text, "-0.75")
        compare(modifiedCount, 1)

        spinBox.editorItem.text = "not a number"
        spinBox.inputDirty = true
        verify(!spinBox.finishEditing())
        compare(spinBox.value, -0.75)
        compare(spinBox.editorItem.text, "-0.75")

        spinBox.destroy()
    }

    function test_integerValuesRemainSupported() {
        const spinBox = createSpinBox(integerSpinBoxComponent)

        compare(spinBox.value, 2)
        compare(spinBox.displayText, "2")
        spinBox.stepBy(1)
        compare(spinBox.value, 3)
        spinBox.stepBy(10)
        compare(spinBox.value, 5)
        verify(!spinBox.canStepUp)

        spinBox.destroy()
    }

    function test_fractionalInitialValueSurvivesDeclarativePropertyOrder() {
        const valueFirst = Qt.createQmlObject(
                    "import CommonUi\nSpinBox { value: 75.5; decimals: 2; from: 0; to: 100;"
                            + " valueLocale: Qt.locale('en_US') }",
                    testCase, "spinbox-value-first")
        verify(valueFirst !== null)
        compare(valueFirst.value, 75.5)
        compare(valueFirst.displayText, "75.50")

        const decimalsFirst = Qt.createQmlObject(
                    "import CommonUi\nSpinBox { decimals: 2; from: 0; to: 100; value: 75.5;"
                            + " valueLocale: Qt.locale('en_US') }",
                    testCase, "spinbox-decimals-first")
        verify(decimalsFirst !== null)
        compare(decimalsFirst.value, 75.5)
        compare(decimalsFirst.displayText, "75.50")

        valueFirst.destroy()
        decimalsFirst.destroy()
    }

    function test_customTextConversionFunctionsRemainOverridable() {
        const spinBox = createSpinBox(formattedSpinBoxComponent)
        compare(spinBox.displayText, "$ 42")
        compare(spinBox.valueFromText("$ 43"), 43)

        spinBox.editorItem.text = "$ 43"
        spinBox.inputDirty = true
        verify(spinBox.finishEditing())
        compare(spinBox.value, 43)
        compare(spinBox.displayText, "$ 43")
        spinBox.destroy()
    }

    Component {
        id: decimalSpinBoxComponent

        SpinBox {
            from: -1.5
            to: 2.5
            value: 1.25
            stepSize: 0.25
            decimals: 2
            // Pin the decimal separator: the default is Qt.locale(), and a
            // comma-locale machine formatted "1,25" against this expectation.
            valueLocale: Qt.locale("en_US")
        }
    }

    Component {
        id: integerSpinBoxComponent

        SpinBox {
            from: 0
            to: 5
            value: 2
            stepSize: 1
        }
    }

    Component {
        id: formattedSpinBoxComponent

        SpinBox {
            from: 0
            to: 100
            value: 42
            textFromValue: function (value) { return "$ " + value }
            valueFromText: function (text) { return Number(text.replace("$", "").trim()) }
        }
    }
}
