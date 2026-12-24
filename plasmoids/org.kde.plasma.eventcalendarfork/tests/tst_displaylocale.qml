import QtQuick
import QtTest

import "../contents/ui/DisplayLocale.js" as DisplayLocale

TestCase {
	name: "DisplayLocale"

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
		compare(actual.dateFormat(Locale.LongFormat),
			expected.dateFormat(Locale.LongFormat))
	}

	function test_formatDateAndDateTimeUseDisplayLocale() {
		const expected = expectedDisplayLocale()
		const date = new Date(2026, 11, 24)

		compare(DisplayLocale.formatDate(date, "dddd"),
			expected.dayName(4, Locale.LongFormat))
		compare(DisplayLocale.formatDate(date, "MMMM"),
			expected.standaloneMonthName(11, Locale.LongFormat))

		const formatted = DisplayLocale.formatDateTime(date, "dddd, MMMM d, yyyy")
		verify(formatted.indexOf(expected.dayName(4, Locale.LongFormat)) >= 0)
		verify(formatted.indexOf(expected.standaloneMonthName(11, Locale.LongFormat)) >= 0)
	}
}
