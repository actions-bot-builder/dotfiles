.pragma library
.import "Services.js" as Services

// Compatibility facade for callers that supply a test home, environment, or
// canonicalizer. Normal application paths go through CommonQt directly.
function expandHome(path, homePath) {
    const value = String(path || "")
    if (homePath === undefined)
        return Services.utilities().expandHome(value)
    const home = String(homePath || "")
    if (value === "~") return home
    if (value.startsWith("~/")) return home + value.slice(1)
    return value
}

function expandUserPath(rawPath, homePath) {
    if (homePath === undefined)
        return Services.utilities().expandUserPath(String(rawPath || ""))
    let path = String(rawPath === undefined || rawPath === null ? "" : rawPath).trim()
    if (!path) return ""
    if (/^file:\/\//i.test(path)) path = localFilePath(path)
    return expandHome(path, homePath)
}

function expand(rawPath, environment, homePath, canonicalizePath) {
    if (environment === undefined && homePath === undefined && canonicalizePath === undefined)
        return Services.utilities().expandPath(String(rawPath || ""))
    const expanded = expandEnvironmentVariables(
        expandUserPath(rawPath, homePath), environment)
    return cleanCanonical(expanded, canonicalizePath)
}

function toDisplay(absolutePath, homePath) {
    if (homePath === undefined)
        return Services.utilities().toDisplay(String(absolutePath || ""))
    const path = String(absolutePath || "").trim()
    const home = String(homePath || "")
    if (!path || !home) return path
    if (path === home) return "~"
    return path.startsWith(home + "/") ? "~" + path.slice(home.length) : path
}

function cleanCanonical(path, canonicalizePath) {
    const cleaned = cleanPath(String(path === undefined || path === null ? "" : path).trim())
    if (!cleaned) return ""
    if (typeof canonicalizePath === "function") {
        const canonical = canonicalizePath(cleaned)
        return canonical === undefined || canonical === null || String(canonical).length === 0
                ? cleaned : toForwardSeparators(String(canonical))
    }
    return Services.utilities().cleanCanonical(cleaned) || cleaned
}

function cleanPath(path) {
    return Services.utilities().cleanPath(String(path || ""))
}

function formatBytes(bytes) {
    return Services.utilities().formatBytes(Math.max(0, Math.floor(Number(bytes) || 0)))
}

function expandEnvironmentVariables(path, environment) {
    const source = String(path || "")
    return source.replace(/\$(\w+)|\$\{([^}]+)\}/g, function(match, bare, braced) {
        const name = bare || braced
        let value
        if (typeof environment === "function") value = environment(name)
        else if (environment !== undefined && environment !== null)
            value = Object.prototype.hasOwnProperty.call(environment, name) ? environment[name] : ""
        else value = Services.utilities().environmentVariable(name)
        return value === undefined || value === null ? "" : String(value)
    })
}

function defaultHomePath() { return Services.utilities().homePath() }

function localFilePath(url) {
    const remainder = String(url).slice("file://".length)
    let local = remainder
    if (!local.startsWith("/")) {
        const slash = local.indexOf("/")
        const host = slash < 0 ? local : local.slice(0, slash)
        const tail = slash < 0 ? "" : local.slice(slash)
        local = host.toLowerCase() === "localhost" ? tail : "//" + host + tail
    }
    try { return decodeURIComponent(local) }
    catch (error) { return local }
}

function toForwardSeparators(path) { return String(path).replace(/\\/g, "/") }
