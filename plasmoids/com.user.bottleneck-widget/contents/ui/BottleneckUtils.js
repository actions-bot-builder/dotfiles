.pragma library

// Pure helpers for the Bottleneck widget's SSD write-churn list. Kept free of
// Plasma imports so qmltestrunner can pin the schema mapping and formatting.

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
