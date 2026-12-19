.pragma library
.import QtQml 2.15 as Qml

// qmldir scripts and singleton imports are resolved even when the caller
// needs only Theme. Keep optional plugin imports behind first use, once per
// engine. These wrappers only hold references to engine-owned singletons.
var helpers = null
var text = null

function load(name) {
    const component = Qt.createComponent(Qt.resolvedUrl(name), Qml.Component.PreferSynchronous)
    if (component.status !== Qml.Component.Ready)
        throw new Error(component.errorString())
    return component.createObject(null)
}

function utilities() {
    if (!helpers)
        helpers = load("HelperAccess.qml")
    return helpers.service
}

function textUtils() {
    if (!text)
        text = load("TextAccess.qml")
    return text.service
}
