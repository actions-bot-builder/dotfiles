.pragma library

// Pure validation, formatting and filtering helpers for the RAM snapshot
// plasmoid. Kept free of Plasma imports so edge values can be tested directly.

function validateSnapshot(data) {
    if (!data || !Array.isArray(data.rows)
            || typeof data.swap_total !== "number" || !Number.isFinite(data.swap_total) || data.swap_total < 0
            || typeof data.swap_used !== "number" || !Number.isFinite(data.swap_used) || data.swap_used < 0)
        return "Invalid snapshot export: expected rows and swap totals"
    if ((data.ram_total !== undefined
                && (typeof data.ram_total !== "number" || !Number.isFinite(data.ram_total) || data.ram_total < 0))
            || (data.ram_used !== undefined
                && (typeof data.ram_used !== "number" || !Number.isFinite(data.ram_used) || data.ram_used < 0))
            || (data.ram_total !== undefined && data.ram_used === undefined)
            || (data.ram_used !== undefined && data.ram_total === undefined))
        return "Invalid snapshot export: malformed RAM totals"
    if (data.rows.some(row => !row || typeof row.name !== "string"
            || typeof row.application !== "string" || typeof row.executable !== "string"
            || typeof row.path !== "string"
            || typeof row.pss !== "number" || !Number.isFinite(row.pss) || row.pss < 0
            || typeof row.uss !== "number" || !Number.isFinite(row.uss) || row.uss < 0
            || typeof row.rss !== "number" || !Number.isFinite(row.rss) || row.rss < 0
            || typeof row.swap !== "number" || !Number.isFinite(row.swap) || row.swap < 0))
        return "Invalid snapshot export: malformed process row"
    return ""
}

function displayName(row) {
    if (!row)
        return ""
    if (row.application && row.executable && row.application !== row.executable)
        return row.application + " (" + row.executable + ")"
    return String(row.name || "")
}

function memory(kib) {
    const value = Number(kib)
    if (!isFinite(value) || value <= 0)
        return "0"
    return (value / 1048576).toFixed(2)
}

function usedRamText(ramTotalKib, ramUsedKib) {
    const total = Number(ramTotalKib)
    const used = Number(ramUsedKib)
    if (!isFinite(total) || total <= 0 || !isFinite(used))
        return "\u2014"
    return (Math.max(0, used) / 1048576).toFixed(1) + " GB"
}

function swapPercent(swapTotalKib, swapUsedKib) {
    const total = Number(swapTotalKib)
    const used = Number(swapUsedKib)
    if (!isFinite(total) || total <= 0 || !isFinite(used))
        return 0
    return Math.max(0, Math.min(100, Math.round(used * 100 / total)))
}

function totalPss(rows) {
    const list = Array.isArray(rows) ? rows : []
    let total = 0
    for (let i = 0; i < list.length; ++i) {
        const value = Number(list[i] && list[i].pss)
        if (isFinite(value))
            total += value
    }
    return total
}

function filterRows(rows, searchText) {
    const list = Array.isArray(rows) ? rows : []
    const query = String(searchText || "").trim().toLowerCase()
    if (!query)
        return list
    return list.filter(row => displayName(row).toLowerCase().includes(query))
}

function valueColumnSample(rows) {
    const list = Array.isArray(rows) ? rows : []
    let maxKib = 0
    for (let i = 0; i < list.length; ++i) {
        const row = list[i] || {}
        for (const key of ["uss", "pss", "rss", "swap"]) {
            const value = Number(row[key])
            if (isFinite(value))
                maxKib = Math.max(maxKib, value)
        }
    }
    const valueText = memory(maxKib)
    const digits = valueText.indexOf(".")
    return "0".repeat(Math.max(1, digits)) + ".00"
}

function snapshotText(rows) {
    const list = Array.isArray(rows) ? rows : []
    if (list.length === 0)
        return ""
    const lines = []
    for (let i = 0; i < list.length; ++i) {
        const row = list[i] || {}
        lines.push(displayName(row) + "\t"
            + memory(row.uss) + "\t"
            + memory(row.pss) + "\t"
            + memory(row.rss) + "\t"
            + memory(row.swap))
    }
    return lines.join("\n")
}
