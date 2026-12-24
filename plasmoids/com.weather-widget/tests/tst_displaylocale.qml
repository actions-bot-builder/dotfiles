import QtQuick
import QtTest

import "../contents/code/display-locale.js" as DisplayLocale

TestCase {
    name: "WeatherDisplayLocale"

    function expectedDisplayLocale() {
        const raw = Qt.locale()
        const candidates = []
        if (typeof Qt.uiLanguage === "string" && Qt.uiLanguage.length > 0)
            candidates.push(Qt.uiLanguage)
        if (raw && raw.uiLanguages) {
            for (let i = 0; i < raw.uiLanguages.length; ++i)
                candidates.push(raw.uiLanguages[i])
        }
        for (let j = 0; j < candidates.length; ++j) {
            const candidate = Qt.locale(String(candidates[j] || "").trim())
            if (candidate && candidate.name && candidate.name.length > 0)
                return candidate
        }
        return raw
    }

    function test_usesExplicitUiLanguageLocale() {
        const expected = expectedDisplayLocale()
        const actual = DisplayLocale.displayLocale()

        compare(actual.name, expected.name)
        compare(actual.dayName(4, Locale.LongFormat),
                expected.dayName(4, Locale.LongFormat))
        compare(actual.standaloneMonthName(11, Locale.LongFormat),
                expected.standaloneMonthName(11, Locale.LongFormat))
    }

    function test_shortDayNamesUseDisplayLocale() {
        const expected = expectedDisplayLocale()
        const actual = DisplayLocale.displayLocale()

        for (let day = 0; day < 7; ++day) {
            compare(actual.dayName(day, Locale.ShortFormat),
                    expected.dayName(day, Locale.ShortFormat))
        }
    }
}
