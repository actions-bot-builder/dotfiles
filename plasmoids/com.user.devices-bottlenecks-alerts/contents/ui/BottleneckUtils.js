.pragma library

// Pure helpers for the Bottleneck widget's device icons and SSD write-churn
// list. Kept free of Plasma imports so qmltestrunner can pin the mapping and
// formatting.

function churnEntriesFrom(document) {
    let raw = document && Array.isArray(document.entries) ? document.entries : []
    let cleaned = []
    for (let i = 0; i < raw.length; ++i) {
        let entry = raw[i]
        if (!entry || typeof entry !== "object" || typeof entry.label !== "string" || entry.label.length === 0)
            continue
        cleaned.push({
            label: entry.label,
            rate: Number(entry.mb_per_min) || 0,
            written: Number(entry.written_bytes) || 0,
            span: Number(entry.span_secs) || 0,
            detectedAt: Number(entry.detected_at_ms) || 0,
            units: Array.isArray(entry.units) ? entry.units.map(String) : [],
            mounts: Array.isArray(entry.mounts) ? entry.mounts.map(String) : []
        })
    }
    return cleaned
}

function churnRateText(entry) {
    if (entry.rate >= 1024)
        return (entry.rate / 1024).toFixed(1) + " GiB/min"
    return Math.round(entry.rate) + " MiB/min"
}

function churnAgeText(detectedAt, nowMs) {
    if (detectedAt <= 0)
        return ""
    const now = nowMs === undefined ? Date.now() : nowMs
    let minutes = Math.round((now - detectedAt) / 60000)
    if (minutes < 1)
        return "just now"
    if (minutes < 60)
        return minutes + " min ago"
    let hours = Math.floor(minutes / 60)
    if (hours < 24)
        return hours + " h ago"
    return Math.floor(hours / 24) + " d ago"
}

function humanBytes(bytes) {
    const units = ["B", "KiB", "MiB", "GiB", "TiB"]
    let value = bytes
    let unit = 0
    while (value >= 1024 && unit < units.length - 1) {
        value /= 1024
        ++unit
    }
    return (unit === 0 ? value + " " : value.toFixed(1) + " ") + units[unit]
}

function churnTooltip(entry) {
    let lines = [humanBytes(entry.written) + " written over " + Math.round(entry.span) + " s"]
    if (entry.units.length > 0)
        lines.push("Units: " + entry.units.join(", "))
    if (entry.mounts.length > 0)
        lines.push("Mounts: " + entry.mounts.join(", "))
    return lines.join("\n")
}

function deviceIconType(modelName) {
    const lower = String(modelName || "").toLowerCase()
    if (lower.indexOf("headset") !== -1 ||
        lower.indexOf("headphones") !== -1 ||
        lower.indexOf("headphone") !== -1 ||
        lower.indexOf("ear") !== -1 ||
        lower.indexOf("arctis") !== -1 ||
        lower.indexOf("hs") !== -1 ||
        lower.indexOf("xm5") !== -1 ||
        lower.indexOf("audio") !== -1) {
        return "headset"
    }
    if (lower.indexOf("mouse") !== -1 ||
        lower.indexOf("mice") !== -1 ||
        lower.indexOf("g502") !== -1 ||
        lower.indexOf("superlight") !== -1 ||
        lower.indexOf("mx ") !== -1 ||
        lower.indexOf("mous") !== -1 ||
        lower.indexOf("pointer") !== -1) {
        return "mouse"
    }
    return "battery"
}

function deviceIconSource(iconType, fillColor) {
    let path = ""
    if (iconType === "headset") {
        path = "M12 2c-4.97 0-9 4.03-9 9v7c0 1.1.9 2 2 2h3v-8H5v-1c0-3.87 3.13-7 7-7s7 3.13 7 7v1h-3v8h3c1.1 0 2-.9 2-2v-7c0-4.97-4.03-9-9-9z"
    } else if (iconType === "mouse") {
        path = "M13 1.07V9h7c0-4.08-3.05-7.44-7-7.93z M4 15c0 4.42 3.58 8 8 8s8-3.58 8-8v-4H4v4z M11 1.07C7.05 1.56 4 4.92 4 9h7V1.07z"
    } else {
        path = "M9 2h6v2h1a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2H8a2 2 0 0 1-2-2V6a2 2 0 0 1 2-2h1V2z"
    }
    const svg = '<svg viewBox="0 0 24 24" xmlns="http://www.w3.org/2000/svg"><path d="' + path + '" fill="' + fillColor + '"/></svg>'
    return "data:image/svg+xml;utf8," + encodeURIComponent(svg)
}

function installerAlertActive(data) {
    return !!(data && data.alert === true)
}

function installerAlertMessagesFrom(data) {
    if (!installerAlertActive(data))
        return []
    let raw = Array.isArray(data.messages) ? data.messages : []
    let cleaned = []
    for (let i = 0; i < raw.length; ++i) {
        let text = String(raw[i] === undefined || raw[i] === null ? "" : raw[i]).trim()
        if (text.length > 0)
            cleaned.push(text)
    }
    if (cleaned.length === 0)
        cleaned.push("CommonUI installer reported an error.")
    return cleaned
}
