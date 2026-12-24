.pragma library

// Day and month names follow the UI language (LANGUAGE/LC_MESSAGES/LANG),
// not the regional format locale (LC_TIME). Qt.locale() uses the LC_TIME
// formatting data, so a Spanish region with an English UI would otherwise
// produce Spanish names.
function displayLocale() {
	var locale = Qt.locale()
	var candidates = []
	if (typeof Qt.uiLanguage === "string" && Qt.uiLanguage.length > 0) {
		candidates.push(Qt.uiLanguage)
	}
	if (locale && locale.uiLanguages) {
		for (var i = 0; i < locale.uiLanguages.length; ++i) {
			candidates.push(locale.uiLanguages[i])
		}
	}
	for (var j = 0; j < candidates.length; ++j) {
		var name = String(candidates[j] || "").trim()
		if (name.length === 0) {
			continue
		}
		var candidate = Qt.locale(name)
		if (candidate && candidate.name && candidate.name.length > 0) {
			return candidate
		}
	}
	return locale
}

function formatDate(date, format) {
	return date.toLocaleDateString(displayLocale(), format)
}

function formatDateTime(date, format) {
	return date.toLocaleString(displayLocale(), format)
}
