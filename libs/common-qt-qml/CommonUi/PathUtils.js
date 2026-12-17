.pragma library
.import QtCore 6.2 as QtCore
.import Watchers.Native 1.0 as Native

// Environment is passed in by the host because QML exposes no general
// process-environment API. The rest of the path normalization stays here;
// canonicalizePath can be overridden in tests or by a host bridge.

function expandHome(path, homePath) {
    const value = String(path || "")
    const home = homePath === undefined ? defaultHomePath() : String(homePath || "")
    if (value === "~")
        return home
    if (value.startsWith("~/"))
        return home + value.slice(1)
    return value
}

function expandUserPath(rawPath, homePath) {
    let path = String(rawPath === undefined || rawPath === null ? "" : rawPath).trim()
    if (path.length === 0)
        return ""
    if (/^file:\/\//i.test(path))
        path = localFilePath(path)
    return expandHome(path, homePath)
}

function expand(rawPath, environment, homePath, canonicalizePath) {
    const userPath = expandUserPath(rawPath, homePath)
    if (userPath.length === 0)
        return ""
    const expanded = expandEnvironmentVariables(userPath, environment)
    return cleanCanonical(expanded, canonicalizePath)
}

function toDisplay(absolutePath, homePath) {
    const path = String(absolutePath === undefined || absolutePath === null
                       ? "" : absolutePath).trim()
    if (path.length === 0)
        return ""
    const home = homePath === undefined ? defaultHomePath() : String(homePath || "")
    if (home.length === 0)
        return path
    if (path === home)
        return "~"
    if (path.startsWith(home + "/"))
        return "~" + path.slice(home.length)
    return path
}

function cleanCanonical(path, canonicalizePath) {
    const cleaned = cleanPath(String(path === undefined || path === null ? "" : path).trim())
    if (cleaned.length === 0)
        return ""

    try {
        if (typeof canonicalizePath === "function") {
            const canonical = canonicalizePath(cleaned)
            return canonical === undefined || canonical === null || String(canonical).length === 0
                    ? cleaned : toForwardSeparators(String(canonical))
        }
        const result = Native.NativeShell.validatePath(cleaned, "either")
        return result && result.expandedPath
                ? toForwardSeparators(String(result.expandedPath)) : cleaned
    } catch (error) {
        return cleaned
    }
}

function toForwardSeparators(path) {
    return String(path).replace(/\\/g, "/")
}

function formatBytes(bytes) {
    const value = Math.max(0, Math.floor(Number(bytes) || 0))
    const kb = 1024
    const mb = kb * 1024
    const gb = mb * 1024
    if (value < kb)
        return value + " B"
    if (value < mb)
        return (value / kb).toFixed(1) + " KB"
    if (value < gb)
        return (value / mb).toFixed(1) + " MB"
    return (value / gb).toFixed(2) + " GB"
}

function cleanPath(path) {
    const value = String(path || "").replace(/\\/g, "/")
    if (value.length === 0)
        return ""

    const drive = /^[A-Za-z]:/.test(value) ? value.slice(0, 2) : ""
    const rest = drive.length > 0 ? value.slice(2) : value
    const absolute = rest.startsWith("/")
    const parts = []
    for (const segment of rest.split("/")) {
        if (segment.length === 0 || segment === ".")
            continue
        if (segment === ".." && parts.length > 0 && parts[parts.length - 1] !== "..") {
            parts.pop()
        } else if (segment !== ".." || !absolute) {
            parts.push(segment)
        }
    }

    const prefix = drive.length > 0 ? drive + "/" : (absolute ? "/" : "")
    const joined = prefix + parts.join("/")
    return joined.length > 0 ? joined : (absolute || drive.length > 0 ? prefix : ".")
}

function expandEnvironmentVariables(path, environment) {
    const source = String(path || "")
    return source.replace(/\$(\w+)|\$\{([^}]+)\}/g, function(match, bareName, bracedName) {
        const name = bareName || bracedName
        let value = ""
        if (typeof environment === "function") {
            value = environment(name)
        } else if (environment !== undefined && environment !== null) {
            if (Object.prototype.hasOwnProperty.call(environment, name))
                value = environment[name]
        } else if (Native.NativeShell
                   && typeof Native.NativeShell.environmentVariable === "function") {
            value = Native.NativeShell.environmentVariable(name)
        }
        return value === undefined || value === null ? "" : String(value)
    })
}

function defaultHomePath() {
    try {
        const location = QtCore.StandardPaths.writableLocation(QtCore.StandardPaths.HomeLocation)
        return location && typeof location.toLocalFile === "function"
                ? location.toLocalFile() : String(location || "")
    } catch (error) {
        return ""
    }
}

function localFilePath(url) {
    const remainder = String(url).slice("file://".length)
    let local = remainder
    if (!local.startsWith("/")) {
        const slash = local.indexOf("/")
        const host = slash < 0 ? local : local.slice(0, slash)
        const tail = slash < 0 ? "" : local.slice(slash)
        local = host.toLowerCase() === "localhost" ? tail : "//" + host + tail
    }
    try {
        return decodeURIComponent(local)
    } catch (error) {
        return local
    }
}
