/*
    SPDX-FileCopyrightText: 2026 CommonUI contributors
    SPDX-License-Identifier: GPL-3.0-or-later

    Synthetic pointer clicks are not delivered to Qt Quick scenes on the
    offscreen platform used by the test run, so the interesting paths are
    driven by keyboard activation and by the signals the scene wires up.
*/

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Window
import QtTest
import ".."

TestCase {
    name: "PinnedThumbnailPicker"
    when: windowShown
    width: 640
    height: 480

    ListModel {
        id: pinnedWindowModel
        ListElement {
            windowId: "22222222-2222-2222-2222-222222222222"
            caption: "Browser"
            pinned: true
            minimized: true
        }
    }

    ListModel {
        id: unpinnedWindowModel
        ListElement {
            windowId: "11111111-1111-1111-1111-111111111111"
            caption: "Editor"
            pinned: false
            minimized: false
        }
    }

    QtObject {
        id: windowModels

        property var pinnedModel: pinnedWindowModel
        property var unpinnedModel: unpinnedWindowModel
    }

    QtObject {
        id: controller

        property var windowModel: windowModels
        property var toggledIds: []
        property int closeCount: 0

        function togglePin(windowId) {
            toggledIds = toggledIds.concat([windowId]);
        }

        function closePicker() {
            closeCount += 1;
        }
    }

    Item {
        id: host
        anchors.fill: parent
    }

    Component {
        id: pickerComponent
        PickerOverlay {}
    }

    function init() {
        controller.toggledIds = [];
        controller.closeCount = 0;
    }

    function createPicker() {
        const picker = pickerComponent.createObject(host, {
            controller: controller,
            width: 200,
            height: 150
        });
        verify(picker !== null);
        return picker;
    }

    function listOf(picker) {
        const list = findChild(picker, "windowList");
        verify(list !== null);
        tryCompare(list, "count", unpinnedWindowModel.count);
        wait(0);
        return list;
    }

    function pinnedListOf(picker) {
        const list = findChild(picker, "pinnedWindowList");
        verify(list !== null);
        tryCompare(list, "count", pinnedWindowModel.count);
        wait(0);
        return list;
    }

    function test_pinnedRowsAreListedSeparatelyAboveUnpinnedRows() {
        const picker = createPicker();
        const pinnedList = pinnedListOf(picker);
        const windowList = listOf(picker);
        tryVerify(function() {
            return pinnedList.itemAtIndex(0) !== null && windowList.itemAtIndex(0) !== null;
        });

        verify(pinnedList.y < windowList.y);
        const pinnedRow = pinnedList.itemAtIndex(0);
        const unpinnedRow = windowList.itemAtIndex(0);
        compare(pinnedRow.Accessible.name, "Browser");
        verify(pinnedRow.Accessible.checkable);
        verify(pinnedRow.Accessible.checked);
        compare(unpinnedRow.Accessible.name, "Editor");
        verify(!unpinnedRow.Accessible.checked);
        picker.destroy();
    }

    function test_activatingARowTogglesThatWindow() {
        const picker = createPicker();
        const list = listOf(picker);
        tryVerify(function() {
            return list.itemAtIndex(0) !== null;
        });

        const row = list.itemAtIndex(0);
        row.forceActiveFocus();
        tryVerify(function() {
            return row.activeFocus;
        });

        keyClick(Qt.Key_Space);

        compare(controller.toggledIds.length, 1);
        compare(controller.toggledIds[0], "11111111-1111-1111-1111-111111111111");
        picker.destroy();
    }

    function test_clickingARowRequestsThatWindowPin() {
        const picker = createPicker();
        const list = listOf(picker);
        tryVerify(function() {
            return list.itemAtIndex(0) !== null;
        });

        const row = list.itemAtIndex(0);
        verify(row instanceof QQC2.ItemDelegate);
        row.clicked();

        compare(controller.toggledIds.length, 1);
        compare(controller.toggledIds[0], "11111111-1111-1111-1111-111111111111");
        picker.destroy();
    }

    function test_repeatedRowClicksKeepThePickerOpen() {
        const picker = createPicker();
        const pinnedList = pinnedListOf(picker);
        const list = listOf(picker);
        tryVerify(function() {
            return pinnedList.itemAtIndex(0) !== null && list.itemAtIndex(0) !== null;
        });

        const pinnedRow = pinnedList.itemAtIndex(0);
        pinnedRow.clicked();
        pinnedRow.clicked();
        list.itemAtIndex(0).clicked();

        compare(controller.closeCount, 0);
        compare(controller.toggledIds.length, 3);
        compare(controller.toggledIds[0], "22222222-2222-2222-2222-222222222222");
        compare(controller.toggledIds[1], "22222222-2222-2222-2222-222222222222");
        compare(controller.toggledIds[2], "11111111-1111-1111-1111-111111111111");
        picker.destroy();
    }

    function test_rowsExposePinnedStateToAssistiveTools() {
        const picker = createPicker();
        const pinnedList = pinnedListOf(picker);
        const list = listOf(picker);
        tryVerify(function() {
            return pinnedList.itemAtIndex(0) !== null && list.itemAtIndex(0) !== null;
        });

        const pinnedRow = pinnedList.itemAtIndex(0);
        compare(pinnedRow.Accessible.name, "Browser");
        verify(pinnedRow.Accessible.checkable);
        verify(pinnedRow.Accessible.checked);
        compare(pinnedRow.Accessible.description, "Minimized");

        const unpinnedRow = list.itemAtIndex(0);
        compare(unpinnedRow.Accessible.name, "Editor");
        verify(!unpinnedRow.Accessible.checked);
        picker.destroy();
    }

    function test_escapeClosesThePicker() {
        const picker = createPicker();
        const list = listOf(picker);
        list.forceActiveFocus();
        tryVerify(function() {
            return list.activeFocus;
        });

        keyClick(Qt.Key_Escape);

        compare(controller.closeCount, 1);
        picker.destroy();
    }

    function test_clickingTheBackdropClosesThePicker() {
        const picker = createPicker();
        listOf(picker);

        const backdrop = findChild(picker, "backdrop");
        verify(backdrop !== null);
        backdrop.clicked(null);

        compare(controller.closeCount, 1);
        // Dismissing the picker must not pin or unpin anything by itself.
        compare(controller.toggledIds.length, 0);
        picker.destroy();
    }

    function test_panelBackgroundSwallowsClicks() {
        const picker = createPicker();
        listOf(picker);

        const catcher = findChild(picker, "panelClickCatcher");
        verify(catcher !== null);
        const fakeMouse = { accepted: false };
        picker.handlePanelClick(fakeMouse);
        verify(fakeMouse.accepted);
        compare(controller.closeCount, 0);
        picker.destroy();
    }
}
