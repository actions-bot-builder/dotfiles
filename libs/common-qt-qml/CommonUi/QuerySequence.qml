import QtQuick

QtObject {
    id: control

    property var _sequence: 0
    readonly property var currentToken: _sequence

    function next() {
        _sequence += 1
        return _sequence
    }

    function isCurrent(token) {
        return token === _sequence
    }

    function current() {
        return _sequence
    }

    function invalidate() {
        _sequence += 1
    }
}
