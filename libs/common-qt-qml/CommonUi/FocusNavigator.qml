pragma ComponentBehavior: Bound

import QtQuick
import QtQml

// Host-routed counterpart of CommonQt::FocusNavigator. Attach handleSourceKey()
// and handleListKey() from the corresponding Keys.onPressed handlers.
QtObject {
    id: control

    property var search: null
    property var listView: null
    property var inlineCompleter: null
    property var focusSources: []
    property var lastFocusSource: null

    property bool searchTabToList: true
    property bool listTabToSearch: true
    property bool searchDownToList: true
    property bool listUpToSearch: true
    property bool typeToSearch: true
    property bool selectFirstRowWhenFocusing: false

    function addFocusSource(source) {
        if (!source || focusSources.indexOf(source) !== -1)
            return false
        focusSources = focusSources.concat([source])
        return true
    }

    function setSearch(source) {
        search = source
        if (source && focusSources.indexOf(source) === -1)
            focusSources = [source].concat(focusSources)
        if (!lastFocusSource)
            lastFocusSource = source
    }

    function noteFocus(source) {
        if (source && focusSources.indexOf(source) !== -1)
            lastFocusSource = source
    }

    function focusList(source) {
        if (!listView)
            return false
        lastFocusSource = source || search
        if (selectFirstRowWhenFocusing && rowCount() > 0)
            listView.currentIndex = 0
        listView.forceActiveFocus(Qt.TabFocusReason)
        return true
    }

    function focusSearch(source) {
        const target = source || lastFocusSource || search
        if (!target)
            return false
        target.forceActiveFocus(Qt.TabFocusReason)
        return true
    }

    function rowCount() {
        return listView && typeof listView.count === "number" ? listView.count : 0
    }

    function accept(event) {
        event.accepted = true
        return true
    }

    function handleSourceKey(source, event) {
        if (!source || !event)
            return false
        noteFocus(source)
        if (searchTabToList && source === search
                && (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab)) {
            if (event.key === Qt.Key_Tab && inlineCompleter
                    && String(inlineCompleter.ghostText || "").length > 0)
                return false
            focusList(source)
            return accept(event)
        }
        if (searchDownToList && event.key === Qt.Key_Down) {
            focusList(source)
            return accept(event)
        }
        return false
    }

    function handleListKey(event) {
        if (!event || !listView)
            return false
        if (listTabToSearch
                && (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab)) {
            focusSearch(search)
            return accept(event)
        }
        if (listUpToSearch && event.key === Qt.Key_Up
                && Number(listView.currentIndex) === 0) {
            focusSearch(lastFocusSource || search)
            return accept(event)
        }
        const blocked = Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier
        const typed = String(event.text || "")
        if (typeToSearch && search && typed.length > 0
                && (event.modifiers & blocked) === 0) {
            search.forceActiveFocus(Qt.OtherFocusReason)
            search.text = String(search.text || "") + typed
            if (typeof search.cursorPosition === "number")
                search.cursorPosition = search.text.length
            return accept(event)
        }
        return false
    }

    onSearchChanged: {
        if (search && focusSources.indexOf(search) === -1)
            focusSources = [search].concat(focusSources)
        if (!lastFocusSource)
            lastFocusSource = search
    }
}
