import QtQuick
import QtQuick.Window
import QtTest

TestCase {
    id: testCase
    name: "CommonUiPreviewDialog"
    when: windowShown

    Component {
        id: hostComponent

        Window {
            width: 1600
            height: 1200
            visible: true
        }
    }

    property var host

    function init() {
        host = hostComponent.createObject(testCase)
        verify(host !== null)
        tryVerify(() => host.active)
    }

    function cleanup() {
        if (host)
            host.destroy()
        host = null
    }

    function createPreview(properties) {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/PreviewDialog.qml"))
        if (component.status === Component.Loading)
            tryVerify(() => component.status !== Component.Loading, 3000)
        verify(component.status === Component.Ready, component.errorString())
        const preview = component.createObject(host.contentItem, properties || ({}))
        verify(preview !== null, component.errorString())
        return preview
    }

    function sampleImage() {
        return "data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='300' height='200'%3E%3Crect width='300' height='200' fill='red'/%3E%3C/svg%3E"
    }

    function test_showPreviewScalesToBoundsAndPreservesAspectRatio() {
        const preview = createPreview()
        const source = sampleImage()
        let openedCount = 0
        preview.previewOpened.connect(() => ++openedCount)

        verify(preview.showPreview(source))
        tryCompare(preview.previewImage, "status", Image.Ready, 3000)
        verify(preview.isOpen)
        compare(preview.imageSource.toString(), source)
        compare(openedCount, 1)
        verify(preview.previewImageWidth <= 960.01)
        verify(preview.previewImageHeight <= 1100.01)
        verify(preview.previewImageWidth <= preview.width * 0.82 + 0.01)
        verify(preview.previewImageHeight <= preview.height * 0.88 + 0.01)
        verify(Math.abs(preview.previewImageWidth / preview.previewImageHeight - 1.5) < 0.01)
        preview.destroy()
    }

    function test_clickingImageOrBackdropDismissesPreview() {
        const preview = createPreview()
        const closedReasons = []
        preview.previewClosed.connect(reason => closedReasons.push(reason))
        verify(preview.showPreview(sampleImage()))
        tryCompare(preview.previewImage, "status", Image.Ready, 3000)

        mouseClick(preview, preview.width / 2, preview.height / 2, Qt.LeftButton)
        tryVerify(() => !preview.isOpen)
        compare(closedReasons, ["click"])

        verify(preview.showPreview())
        tryCompare(preview.previewImage, "status", Image.Ready, 3000)
        mouseClick(preview, 5, 5, Qt.LeftButton)
        tryVerify(() => !preview.isOpen)
        compare(closedReasons, ["click", "click"])
        preview.destroy()
    }

    function test_hostWindowDeactivationDismissesPreview() {
        const preview = createPreview()
        const closedReasons = []
        preview.previewClosed.connect(reason => closedReasons.push(reason))
        verify(preview.showPreview(sampleImage()))
        tryCompare(preview.previewImage, "status", Image.Ready, 3000)

        host.visible = false
        tryVerify(() => !preview.isOpen)
        compare(closedReasons, ["window-deactivated"])
        preview.destroy()
    }

    function test_escapeClosesAndPreviewCanBeReopenedAndClosedExplicitly() {
        const preview = createPreview({ imageSource: sampleImage() })
        let openedCount = 0
        const closedReasons = []
        preview.previewOpened.connect(() => ++openedCount)
        preview.previewClosed.connect(reason => closedReasons.push(reason))

        verify(preview.showPreview())
        tryCompare(preview.previewImage, "status", Image.Ready, 3000)
        keyClick(Qt.Key_Escape)
        tryVerify(() => !preview.isOpen)
        compare(closedReasons, ["escape"])

        verify(preview.showPreview())
        tryVerify(() => preview.isOpen)
        compare(openedCount, 2)
        verify(preview.closePreview())
        tryVerify(() => !preview.isOpen)
        compare(closedReasons, ["escape", "programmatic"])
        verify(!preview.closePreview())
        compare(closedReasons.length, 2)
        preview.destroy()
    }

    function test_emptySourceDoesNotOpen() {
        const preview = createPreview()
        let openedCount = 0
        preview.previewOpened.connect(() => ++openedCount)

        verify(!preview.showPreview())
        verify(!preview.isOpen)
        compare(openedCount, 0)
        preview.destroy()
    }
}
