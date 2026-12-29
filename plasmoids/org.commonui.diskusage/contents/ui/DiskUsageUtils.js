.pragma library

// Percentage thresholds shared by the usage meter/text colouring.
function usageTone(percent) {
    const value = Number(percent);
    if (!isFinite(value))
        return "text";
    if (value >= 90)
        return "danger";
    if (value >= 80)
        return "warning";
    return "text";
}

function firstMountPath(disk) {
    if (!disk)
        return ""

    // A delegate model hands nested JSON lists over as list-like sequences,
    // where Array.isArray() is false, so index by length instead.
    const mounts = disk.mounts
    if (!mounts || typeof mounts === "string" || mounts instanceof String
            || typeof mounts.length !== "number")
        return ""

    for (let i = 0; i < mounts.length; ++i) {
        const path = mounts[i]
        if (typeof path === "string" && path.startsWith("/"))
            return path
    }
    return ""
}

function parseIdList(raw) {
    let parsed = raw
    if (typeof raw === "string") {
        try {
            parsed = JSON.parse(raw || "[]")
        } catch (e) {
            return []
        }
    }
    // Reject JSON string values here: iterating a string's length would turn
    // one serialized id into a list of single-character ids.
    if (!parsed || typeof parsed !== "object" || typeof parsed.length !== "number")
        return []
    const result = []
    const seen = {}
    for (let i = 0; i < parsed.length; ++i) {
        const value = parsed[i]
        if (typeof value !== "string")
            continue
        const id = value.trim()
        if (id.length === 0 || seen[id])
            continue
        seen[id] = true
        result.push(id)
    }
    return result
}

function setIdInList(list, diskId, present) {
    const next = parseIdList(list)
    const id = typeof diskId === "string" ? diskId.trim() : ""
    if (id.length === 0)
        return next
    const idx = next.indexOf(id)
    if (present && idx === -1)
        next.push(id)
    else if (!present && idx !== -1)
        next.splice(idx, 1)
    return next
}

function normalizeKnownDisk(entry, previous) {
    if (!entry || typeof entry !== "object")
        return null
    const id = typeof entry.id === "string" ? entry.id.trim() : ""
    if (id.length === 0)
        return null
    const total = typeof entry.total === "number" && Number.isFinite(entry.total) && entry.total >= 0
        ? entry.total
        : (previous && typeof previous.total === "number" ? previous.total : 0)
    const autoExternal = entry.autoExternal !== undefined
        ? Boolean(entry.autoExternal)
        : (entry.auto_external !== undefined
            ? Boolean(entry.auto_external)
            : Boolean(previous && previous.autoExternal))
    return {
        id: id,
        name: String(entry.name || (previous && previous.name) || entry.device || id),
        device: String(entry.device || (previous && previous.device) || ""),
        fstype: String(entry.fstype || (previous && previous.fstype) || ""),
        model: String(entry.model || (previous && previous.model) || ""),
        total: total,
        autoExternal: autoExternal
    }
}

function parseKnownDisks(raw) {
    let parsed = raw
    if (typeof raw === "string") {
        try {
            parsed = JSON.parse(raw || "[]")
        } catch (e) {
            return []
        }
    }
    if (!parsed || typeof parsed !== "object" || typeof parsed.length !== "number")
        return []
    const result = []
    const seen = {}
    for (let i = 0; i < parsed.length; ++i) {
        const normalized = normalizeKnownDisk(parsed[i], null)
        if (!normalized || seen[normalized.id])
            continue
        seen[normalized.id] = true
        result.push(normalized)
    }
    return result
}

function mergeDiscoveredDisks(existingKnown, liveDisks) {
    const result = parseKnownDisks(existingKnown)
    const indexById = {}
    for (let i = 0; i < result.length; ++i)
        indexById[result[i].id] = i

    if (!liveDisks || typeof liveDisks.length !== "number")
        return result

    for (let i = 0; i < liveDisks.length; ++i) {
        const live = liveDisks[i]
        const id = live && typeof live.id === "string" ? live.id.trim() : ""
        if (id.length === 0)
            continue
        const idx = indexById[id]
        const previous = idx !== undefined ? result[idx] : null
        const normalized = normalizeKnownDisk(live, previous)
        if (!normalized)
            continue
        if (idx !== undefined) {
            result[idx] = normalized
        } else {
            indexById[id] = result.length
            result.push(normalized)
        }
    }
    return result
}

function buildConfigDisks(knownDisks, liveDisks, externalIds) {
    const merged = mergeDiscoveredDisks(knownDisks, liveDisks)
    const extList = parseIdList(externalIds)
    const liveById = {}
    if (liveDisks && typeof liveDisks.length === "number") {
        for (let i = 0; i < liveDisks.length; ++i) {
            const live = liveDisks[i]
            const id = live && typeof live.id === "string" ? live.id.trim() : ""
            if (id.length > 0 && liveById[id] === undefined)
                liveById[id] = live
        }
    }

    const entries = []
    for (let i = 0; i < merged.length; ++i) {
        const item = merged[i]
        const live = liveById[item.id] || null
        const userExternal = extList.indexOf(item.id) !== -1
        const autoExternal = live && live.auto_external !== undefined
            ? Boolean(live.auto_external)
            : Boolean(item.autoExternal)
        entries.push({
            id: item.id,
            name: live && live.name ? String(live.name) : item.name,
            device: live && live.device ? String(live.device) : item.device,
            fstype: live && live.fstype ? String(live.fstype) : item.fstype,
            model: live && live.model ? String(live.model) : item.model,
            total: live && typeof live.total === "number" && Number.isFinite(live.total) ? live.total : item.total,
            connected: live !== null,
            mounted: live ? Boolean(live.mounted) : false,
            autoExternal: autoExternal,
            userExternal: userExternal,
            external: userExternal || autoExternal || Boolean(live && live.external)
        })
    }
    return entries
}
