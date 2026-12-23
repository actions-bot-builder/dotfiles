pragma Singleton

import QtQuick
import "Services.js" as Services

// Keep the QML API stable while tag palette math lives in CommonQt.
QtObject {
    function style(tag) { return Services.utilities().tagStyle(tag) }
    function background(tag) { return style(tag).background }
    function border(tag) { return style(tag).border }
    function text(tag) { return style(tag).text }
}
