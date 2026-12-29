.pragma library

// Pure helpers shared by the media widget and its session cards. Keeping the
// formatting and selection rules here lets qmltestrunner cover edge values
// without needing a live media daemon.

function formatMediaTime(seconds) {
    const value = Number(seconds)
    if (!isFinite(value) || value < 0)
        return "0:00"
    const total = Math.floor(value)
    const hrs = Math.floor(total / 3600)
    const mins = Math.floor((total % 3600) / 60)
    const secs = total % 60
    const pad = n => (n < 10 ? "0" : "") + n
    if (hrs > 0)
        return hrs + ":" + pad(mins) + ":" + pad(secs)
    return mins + ":" + pad(secs)
}

function formatVolumeDb(vol) {
    const value = Number(vol)
    if (!isFinite(value) || value <= 0)
        return "\u2212\u221e dB"
    const db = Math.max(-60, Math.min(0, 20 * Math.log10(value)))
    return db.toFixed(1) + " dB"
}

function stateLabel(live, playing) {
    if (live)
        return playing ? "LIVE" : "PAUSED"
    return playing ? "PLAYING" : "PAUSED"
}

function displayTitle(title, url) {
    const value = title === undefined || title === null ? "" : String(title)
    return value.length > 0 ? value : String(url || "")
}

function subtitleText(artist, site, isMpris) {
    const artistText = artist === undefined || artist === null ? "" : String(artist)
    const siteText = site === undefined || site === null ? "" : String(site)
    if (siteText.length > 0 && (artistText.length === 0 || !isMpris))
        return artistText.length === 0 ? siteText : artistText + " \u00b7 " + siteText
    return artistText
}

function wrapIndex(index, count) {
    const total = Math.floor(Number(count))
    if (!isFinite(total) || total <= 0)
        return 0
    const numeric = Number(index)
    const value = isFinite(numeric) ? Math.floor(numeric) : 0
    return ((value % total) + total) % total
}

function selectionState(playerIds, selectedPlayerId, volumeSliderPlayerId) {
    const ids = Array.isArray(playerIds) ? playerIds : []
    if (ids.length === 0) {
        return {
            selectedIndex: 0,
            selectedPlayerId: "",
            volumeSliderPlayerId: ""
        }
    }
    let foundSelected = -1
    let foundVolume = false
    for (let i = 0; i < ids.length; ++i) {
        if (ids[i] === selectedPlayerId)
            foundSelected = i
        if (ids[i] === volumeSliderPlayerId)
            foundVolume = true
    }
    return {
        selectedIndex: foundSelected >= 0 ? foundSelected : 0,
        selectedPlayerId: foundSelected >= 0 ? String(selectedPlayerId || "") : "",
        volumeSliderPlayerId: foundVolume ? String(volumeSliderPlayerId || "") : ""
    }
}
