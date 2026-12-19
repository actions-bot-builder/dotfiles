pragma Singleton

import QtQuick
import CommonUi.Helpers 1.0 as Helpers

// Keep the QML API stable while tag palette math lives in CommonQt.
QtObject {
    function style(tag) { return Helpers.Utilities.tagStyle(tag) }
    function background(tag) { return style(tag).background }
    function border(tag) { return style(tag).border }
    function text(tag) { return style(tag).text }
}
