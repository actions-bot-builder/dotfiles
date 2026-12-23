pragma ComponentBehavior: Bound

import QtQuick
import QtQml

// Host-routed counterpart of CommonQt::PanelFocusController. Register search
// fields and views, then pass the focused item and key event to handleKey().
QtObject {
    id: control

    property var searchSources: []
    property var panels: [] // { view: ItemView, activateOnEnter: bool }
    property var typeTarget: null
    property var focusedTarget: null
    property var inlineCompleter: null
    property bool tabCyclesPanels: true
    property bool downEntersFirstPanel: true

    readonly property var search: searchSources.length > 0
                                      ? searchSources[searchSources.length - 1] : null
    readonly property var focusedPanel: {
        const index = panelIndexOf(focusedTarget)
        return index >= 0 ? panels[index].view : null
    }

    signal searchSubmitted()
    signal panelActivated(var view)

    function addSearchSource(source) {
        if (!source)
            return false
        searchSources = searchSources.concat([source])
        typeTarget = source
        return true
    }

    function addPanel(view, activateOnEnter) {
        if (!view)
            return false
        const next = panels.slice(0)
        next.push({ view: view, activateOnEnter: activateOnEnter !== false })
        panels = next
        return true
    }

    function setTypeTarget(target) {
        typeTarget = target || search
    }

    function noteFocus(target) {
        focusedTarget = target
        return true
    }

    function panelIndexOf(target) {
        for (let index = 0; index < panels.length; ++index) {
            if (panels[index].view === target)
                return index
        }
        return -1
    }

    function rowCount(view) {
        return view && typeof view.count === "number" ? view.count : 0
    }

    function focusPanel(index) {
        if (index < 0 || index >= panels.length)
            return false
        const view = panels[index].view
        if (Number(view.currentIndex) < 0 && rowCount(view) > 0)
            view.currentIndex = 0
        if (rowCount(view) > 0 && typeof view.positionViewAtIndex === "function")
            view.positionViewAtIndex(Math.max(0, Number(view.currentIndex)), ListView.Contain)
        view.forceActiveFocus(Qt.OtherFocusReason)
        focusedTarget = view
        return true
    }

    function focusNext(delta) {
        const count = panels.length
        if (count === 0)
            return false
        const currentPanel = panelIndexOf(focusedTarget)
        if (!search) {
            const nextPanel = currentPanel < 0
                    ? (delta >= 0 ? 0 : count - 1)
                    : ((currentPanel + delta) % count + count) % count
            return focusPanel(nextPanel)
        }

        const stops = count + 1
        const currentStop = currentPanel >= 0 ? currentPanel + 1 : 0
        const nextStop = ((currentStop + delta) % stops + stops) % stops
        if (nextStop === 0) {
            search.forceActiveFocus(Qt.OtherFocusReason)
            if (typeof search.selectAll === "function")
                search.selectAll()
            focusedTarget = search
            return true
        }
        return focusPanel(nextStop - 1)
    }

    function handleKey(source, event) {
        if (!source || !event)
            return false
        focusedTarget = source

        if (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) {
            if (event.key === Qt.Key_Tab && inlineCompleter
                    && String(inlineCompleter.ghostText || "").length > 0)
                return false
            if (!tabCyclesPanels)
                return false
            if (focusNext(event.key === Qt.Key_Backtab ? -1 : 1)) {
                event.accepted = true
                return true
            }
        }

        const panelIndex = panelIndexOf(source)
        if (panelIndex >= 0) {
            const panel = panels[panelIndex]
            if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                if (!panel.activateOnEnter)
                    return false
                panelActivated(panel.view)
                event.accepted = true
                return true
            }
            const blocked = Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier
            const typed = String(event.text || "")
            if (typeTarget && event.key !== Qt.Key_Space && typed.length > 0
                    && (event.modifiers & blocked) === 0) {
                typeTarget.forceActiveFocus(Qt.OtherFocusReason)
                typeTarget.text = String(typeTarget.text || "") + typed
                if (typeof typeTarget.cursorPosition === "number")
                    typeTarget.cursorPosition = typeTarget.text.length
                focusedTarget = typeTarget
                event.accepted = true
                return true
            }
            return false
        }

        if (searchSources.indexOf(source) !== -1) {
            if (downEntersFirstPanel && event.key === Qt.Key_Down && panels.length > 0) {
                focusPanel(0)
                event.accepted = true
                return true
            }
            if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                searchSubmitted()
                event.accepted = true
                return true
            }
        }
        return false
    }
}
