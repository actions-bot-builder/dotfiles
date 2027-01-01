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

function selectionState(playerIds, selectedPlayerId, volumeSliderPlayerId, pipPlayerId) {
    const ids = Array.isArray(playerIds) ? playerIds : []
    if (ids.length === 0) {
        return {
            selectedIndex: 0,
            selectedPlayerId: "",
            volumeSliderPlayerId: "",
            pipPlayerId: ""
        }
    }
    let foundSelected = -1
    let foundVolume = false
    let foundPip = false
    for (let i = 0; i < ids.length; ++i) {
        if (ids[i] === selectedPlayerId)
            foundSelected = i
        if (ids[i] === volumeSliderPlayerId)
            foundVolume = true
        if (ids[i] === pipPlayerId)
            foundPip = true
    }
    return {
        selectedIndex: foundSelected >= 0 ? foundSelected : 0,
        selectedPlayerId: foundSelected >= 0 ? String(selectedPlayerId || "") : "",
        volumeSliderPlayerId: foundVolume ? String(volumeSliderPlayerId || "") : "",
        pipPlayerId: foundPip ? String(pipPlayerId || "") : ""
    }
}

function pipAspectRatio(mediaWidth, mediaHeight) {
    const w = Number(mediaWidth)
    const h = Number(mediaHeight)
    if (!isFinite(w) || !isFinite(h) || w <= 0 || h <= 0)
        return 16 / 9
    return Math.max(0.5, Math.min(2.5, w / h))
}

function pipAspectSize(mediaWidth, mediaHeight, targetWidth, minWidth, maxWidth, minHeight, maxHeight) {
    const ratio = pipAspectRatio(mediaWidth, mediaHeight)
    const minW = isFinite(Number(minWidth)) && Number(minWidth) > 0 ? Math.floor(Number(minWidth)) : 240
    const maxW = Math.max(minW, isFinite(Number(maxWidth)) && Number(maxWidth) > 0 ? Math.floor(Number(maxWidth)) : 960)
    const minH = isFinite(Number(minHeight)) && Number(minHeight) > 0 ? Math.floor(Number(minHeight)) : 135
    const maxH = Math.max(minH, isFinite(Number(maxHeight)) && Number(maxHeight) > 0 ? Math.floor(Number(maxHeight)) : 480)
    const wantedW = isFinite(Number(targetWidth)) && Number(targetWidth) > 0 ? Number(targetWidth) : 384
    let w = Math.max(minW, Math.min(maxW, Math.round(wantedW)))
    let h = Math.round(w / ratio)
    if (h < minH) {
        h = minH
        w = Math.max(minW, Math.min(maxW, Math.round(h * ratio)))
    } else if (h > maxH) {
        h = maxH
        w = Math.max(minW, Math.min(maxW, Math.round(h * ratio)))
    }
    return { width: w, height: h }
}

function clampPipGeometry(x, y, width, height, boundsX, boundsY, boundsWidth, boundsHeight, margin) {
    let w = isFinite(Number(width)) && Number(width) > 0 ? Math.round(Number(width)) : 384
    let h = isFinite(Number(height)) && Number(height) > 0 ? Math.round(Number(height)) : 216
    const bx = isFinite(Number(boundsX)) ? Math.round(Number(boundsX)) : 0
    const by = isFinite(Number(boundsY)) ? Math.round(Number(boundsY)) : 0
    const bw = Number(boundsWidth)
    const bh = Number(boundsHeight)
    const m = isFinite(Number(margin)) && Number(margin) >= 0 ? Math.round(Number(margin)) : 0
    if (isFinite(bw) && bw > 0 && isFinite(bh) && bh > 0) {
        w = Math.min(w, Math.max(1, Math.round(bw) - 2 * m))
        h = Math.min(h, Math.max(1, Math.round(bh) - 2 * m))
        const minX = bx + m
        const maxX = Math.max(minX, bx + Math.round(bw) - w - m)
        const minY = by + m
        const maxY = Math.max(minY, by + Math.round(bh) - h - m)
        const nx = isFinite(Number(x)) ? Math.round(x) : maxX
        const ny = isFinite(Number(y)) ? Math.round(y) : maxY
        return {
            x: Math.max(minX, Math.min(maxX, nx)),
            y: Math.max(minY, Math.min(maxY, ny)),
            width: w,
            height: h
        }
    }
    return {
        x: isFinite(Number(x)) ? Math.round(x) : 0,
        y: isFinite(Number(y)) ? Math.round(y) : 0,
        width: w,
        height: h
    }
}

function defaultPipPosition(width, height, boundsX, boundsY, boundsWidth, boundsHeight, margin) {
    const m = isFinite(Number(margin)) && Number(margin) >= 0 ? Math.round(Number(margin)) : 24
    const bx = isFinite(Number(boundsX)) ? Math.round(boundsX) : 0
    const by = isFinite(Number(boundsY)) ? Math.round(boundsY) : 0
    const bw = isFinite(Number(boundsWidth)) && Number(boundsWidth) > 0 ? Math.round(Number(boundsWidth)) : 1920
    const bh = isFinite(Number(boundsHeight)) && Number(boundsHeight) > 0 ? Math.round(Number(boundsHeight)) : 1080
    return clampPipGeometry(bx + bw - width - m, by + bh - height - m, width, height, bx, by, bw, bh, m)
}
