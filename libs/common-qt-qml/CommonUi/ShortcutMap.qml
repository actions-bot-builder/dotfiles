pragma ComponentBehavior: Bound

import QtQml

// Shared shortcut registry. A window or item routes key sequences to
// dispatch(); keeping key event ownership with the host works in both Plasma
// and Qt Quick application windows.
QtObject {
    id: control

    property var _registrations: []

    readonly property var entries: _registrations
        .filter((entry) => entry.description.length > 0)
        .map((entry) => ({ key: entry.key, description: entry.description }))

    signal registrationChanged(string key)
    signal dispatched(string key)
    signal actionFailed(string key, string error)

    function keyParts(keySequence) {
        if (typeof keySequence !== "string")
            return null
        const source = keySequence.trim()
        if (source.length === 0)
            return null

        const labels = []
        const ids = []
        const chords = source.split(",")
        for (let i = 0; i < chords.length; ++i) {
            const tokens = chords[i].split("+").map((token) => token.trim()).filter((token) => token.length > 0)
            if (tokens.length === 0)
                return null

            const modifiers = []
            const keys = []
            for (let j = 0; j < tokens.length; ++j) {
                const lowered = tokens[j].toLowerCase()
                if (lowered === "ctrl" || lowered === "control")
                    modifiers.push({ id: "ctrl", label: "Ctrl", order: 0 })
                else if (lowered === "alt")
                    modifiers.push({ id: "alt", label: "Alt", order: 1 })
                else if (lowered === "shift")
                    modifiers.push({ id: "shift", label: "Shift", order: 2 })
                else if (lowered === "meta" || lowered === "cmd" || lowered === "command")
                    modifiers.push({ id: "meta", label: "Meta", order: 3 })
                else
                    keys.push(tokens[j])
            }
            if (keys.length !== 1)
                return null

            modifiers.sort((left, right) => left.order - right.order)
            const keyId = keys[0].toLowerCase()
            let keyLabel = keys[0]
            if (/^[a-z]$/i.test(keyLabel) || /^f\d{1,2}$/i.test(keyLabel))
                keyLabel = keyLabel.toUpperCase()
            else if (keyLabel.length > 0)
                keyLabel = keyLabel[0].toUpperCase() + keyLabel.slice(1)

            const idTokens = modifiers.map((modifier) => modifier.id)
            const labelTokens = modifiers.map((modifier) => modifier.label)
            idTokens.push(keyId)
            labelTokens.push(keyLabel)
            ids.push(idTokens.join("+"))
            labels.push(labelTokens.join("+"))
        }
        return { id: ids.join(","), label: labels.join(", ") }
    }

    function keyLabel(keySequence) {
        const parts = keyParts(keySequence)
        return parts ? parts.label : ""
    }

    function indexOfKey(keySequence) {
        const parts = keyParts(keySequence)
        if (!parts)
            return -1
        return _registrations.findIndex((entry) => entry.id === parts.id)
    }

    function add(keySequence, callback, description) {
        const parts = keyParts(keySequence)
        if (!parts || typeof callback !== "function")
            return false

        const next = _registrations.slice(0)
        const existingIndex = indexOfKey(keySequence)
        if (existingIndex >= 0)
            next.splice(existingIndex, 1)

        const entry = {
            id: parts.id,
            key: parts.label,
            description: String(description || ""),
            activate: function() { callback() }
        }
        next.push(entry)
        _registrations = next
        registrationChanged(parts.label)
        return true
    }

    // AbstractButton.click() toggles checkable buttons and emits clicked for
    // ordinary buttons, matching the C++ button overload.
    function addButton(keySequence, button, description) {
        if (!button || typeof button.click !== "function")
            return false
        return add(keySequence, function() {
            if (button.enabled !== false)
                button.click()
        }, description)
    }

    function contains(keySequence) {
        return indexOfKey(keySequence) >= 0
    }

    function remove(keySequence) {
        const index = indexOfKey(keySequence)
        if (index < 0)
            return false
        const key = _registrations[index].key
        const next = _registrations.slice(0)
        next.splice(index, 1)
        _registrations = next
        registrationChanged(key)
        return true
    }

    function clear() {
        if (_registrations.length === 0)
            return
        _registrations = []
        registrationChanged("")
    }

    function helpText() {
        return entries.map((entry) => entry.key + " — " + entry.description).join("\n")
    }

    // The host calls this when its key handling layer sees a registered
    // sequence. Returns false when no action matches.
    function dispatch(keySequence) {
        const index = indexOfKey(keySequence)
        if (index < 0)
            return false

        const entry = _registrations[index]
        try {
            entry.activate()
        } catch (error) {
            actionFailed(entry.key, String(error))
            return false
        }
        dispatched(entry.key)
        return true
    }
}
