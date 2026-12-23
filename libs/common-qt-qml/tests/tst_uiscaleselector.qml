import QtQuick
import QtTest

TestCase {
    id: testCase
    name: "CommonUiUiScaleSelector"

    function createSelector(properties) {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/UiScaleSelector.qml"))
        if (component.status === Component.Loading)
            tryVerify(() => component.status !== Component.Loading, 3000)
        verify(component.status === Component.Ready, component.errorString())
        const selector = component.createObject(testCase, properties || ({}))
        verify(selector !== null, component.errorString())
        wait(10)
        return selector
    }

    function test_defaultRangeStepSuffixAndFactorMatchCppContract() {
        const selector = createSelector()
        compare(selector.percent, 75)
        compare(selector.scaleFactor, 0.75)
        compare(selector.spinBox.from, 75)
        compare(selector.spinBox.to, 300)
        compare(selector.spinBox.stepSize, 1)
        compare(selector.spinBox.suffix, "%")
        compare(selector.spinBox.displayText, "75%")

        selector.setPercent(125)
        compare(selector.percent, 125)
        compare(selector.scaleFactor, 1.25)
        compare(selector.spinBox.value, 125)
        selector.spinBox.stepBy(1)
        compare(selector.percent, 126)
        compare(selector.spinBox.value, 126)
        selector.destroy()
    }

    function test_percentClampsAndReportsChangesThroughCallbackAndSignal() {
        let callbackPercent = -1
        const selector = createSelector({
            percent: 125,
            setPercentCallback: function(value) { callbackPercent = value }
        })
        let selectedPercent = -1
        let selectionCount = 0
        selector.percentSelected.connect(value => {
            selectedPercent = value
            ++selectionCount
        })

        selector.setPercent(50)
        compare(selector.percent, 75)
        compare(callbackPercent, 75)
        compare(selectedPercent, 75)
        compare(selectionCount, 1)
        selector.percent = 400
        compare(selector.percent, 300)
        compare(callbackPercent, 300)
        compare(selectedPercent, 300)
        compare(selectionCount, 2)
        selector.destroy()
    }

    function test_injectedCurrentProviderInitializesWithoutWritingBack() {
        let appPercent = 175
        let writes = 0
        const selector = createSelector({
            percent: 100,
            currentPercentProvider: function() { return appPercent },
            setPercentCallback: function(value) {
                ++writes
                appPercent = value
            }
        })

        compare(selector.percent, 175)
        compare(selector.spinBox.value, 175)
        compare(selector.scaleFactor, 1.75)
        compare(writes, 0)

        appPercent = 225
        verify(selector.refreshCurrentPercent())
        compare(selector.percent, 225)
        compare(selector.spinBox.value, 225)
        compare(writes, 0)

        selector.setPercent(200)
        compare(appPercent, 200)
        compare(writes, 1)
        selector.destroy()
    }

    function test_acceleratedArrowHoldRepeatsStepsAndStops() {
        const selector = createSelector({
            percent: 100,
            accelerationDelayMs: 30,
            accelerationIntervalMs: 25,
            minimumRepeatIntervalMs: 10,
            accelerationAfterMs: 60
        })
        verify(selector.beginStepRepeat(1))
        compare(selector.percent, 101)
        wait(130)
        selector.stopStepRepeat()
        verify(selector.percent >= 104)
        const stoppedAt = selector.percent
        wait(50)
        compare(selector.percent, stoppedAt)

        selector.accelerated = false
        verify(!selector.beginStepRepeat(-1))
        compare(selector.percent, stoppedAt)
        selector.destroy()
    }
}
