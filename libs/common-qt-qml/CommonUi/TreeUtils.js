.pragma library
.import Watchers.Native 1.0 as Native
.import "PathUtils.js" as PathUtils

function buildAsciiTree(paths) {
    const entries = Array.from(paths || [])
    if (entries.length === 0)
        return "No files selected"

    const root = treeNode("", false)
    for (const entry of entries) {
        if (!entry)
            continue
        const path = Array.isArray(entry) ? entry[0] : entry.path
        const isDirectory = Array.isArray(entry) ? entry[1] : entry.isDir
        insertPath(root, path, !!isDirectory)
    }
    compress(root)

    const lines = []
    renderLines(root, "", true, true, lines)
    return lines.length === 0 ? "No paths in tree" : lines.join("\n")
}

function buildIgnorePatterns(rootPaths, excludedPaths, directoryPredicate) {
    const patterns = []
    const seen = new Set()
    const roots = Array.from(rootPaths || []).map(path => cleanPath(path))
    const excluded = Array.from(excludedPaths || [])

    for (const rawPath of excluded) {
        const path = String(rawPath || "")
        const cleanExcluded = cleanPath(path)
        const fileName = basename(path)
        const isDirectory = pathIsDirectory(path, fileName, directoryPredicate)

        let bestRoot = ""
        let bestRootLength = -1
        let isExactMatch = false
        for (const cleanRoot of roots) {
            if (cleanExcluded === cleanRoot) {
                if (cleanRoot.length > bestRootLength) {
                    bestRoot = cleanRoot
                    bestRootLength = cleanRoot.length
                    isExactMatch = true
                }
            } else if (cleanExcluded.startsWith(cleanRoot + "/")) {
                if (cleanRoot.length > bestRootLength) {
                    bestRoot = cleanRoot
                    bestRootLength = cleanRoot.length
                    isExactMatch = false
                }
            }
        }

        let pattern = ""
        if (bestRootLength >= 0) {
            if (isExactMatch) {
                pattern = isDirectory ? fileName + "/**/*" : fileName
            } else {
                let relative = cleanExcluded.slice(bestRootLength + 1)
                while (relative.endsWith("/"))
                    relative = relative.slice(0, -1)
                if (relative.length > 0)
                    pattern = isDirectory ? relative + "/**/*" : relative
            }
        } else {
            const name = fileName.length > 0 ? fileName : path.replace(/\/+$/, "")
            pattern = isDirectory ? "**/" + name + "/**/*" : "**/" + name
        }

        if (pattern.length > 0 && !seen.has(pattern)) {
            seen.add(pattern)
            patterns.push(pattern)
        }
    }

    return patterns.sort()
}

function cleanPath(path) {
    return PathUtils.cleanPath(path) || "."
}

function insertPath(root, rawPath, isDirectory) {
    const clean = cleanPath(rawPath)
    const parts = clean.split("/").filter(part => part.length > 0)
    if (clean.startsWith("/"))
        parts.unshift("/")

    let current = root
    for (let index = 0; index < parts.length; ++index) {
        const part = parts[index]
        const isLast = index === parts.length - 1
        if (!Object.prototype.hasOwnProperty.call(current.children, part))
            current.children[part] = treeNode(part, isLast && !isDirectory)
        current = current.children[part]
    }
}

function compress(node) {
    const keys = Object.keys(node.children).sort()
    for (const key of keys)
        compress(node.children[key])

    const currentKeys = Object.keys(node.children).sort()
    if (!node.isFile && currentKeys.length === 1) {
        const child = node.children[currentKeys[0]]
        if (node.name === "/")
            node.name = "/" + child.name
        else if (node.name.length === 0)
            node.name = child.name
        else
            node.name += "/" + child.name
        node.isFile = child.isFile
        node.children = child.children
    }
}

function renderLines(node, prefix, isLast, isRoot, out) {
    if (!isRoot) {
        const branch = isLast ? "`-- " : "|-- "
        const suffix = node.isFile ? "" : "/"
        out.push(prefix + branch + node.name + suffix)
    }

    const nextPrefix = isRoot ? "" : prefix + (isLast ? "    " : "|   ")
    const keys = Object.keys(node.children).sort()
    for (let index = 0; index < keys.length; ++index)
        renderLines(node.children[keys[index]], nextPrefix, index === keys.length - 1, false, out)
}

function treeNode(name, isFile) {
    return { name: name, isFile: isFile, children: Object.create(null) }
}

function pathIsDirectory(path, fileName, directoryPredicate) {
    if (typeof directoryPredicate === "function")
        return !!directoryPredicate(path)
    try {
        const info = Native.NativeShell.validatePath(path, "either")
        if (info && info.exists)
            return !!info.isDirectory
    } catch (error) {
        // Continue with the same extensionless-path fallback as TreeUtils.
    }
    return !fileName.includes(".")
}

function basename(path) {
    const clean = String(path || "").replace(/\/+$/, "")
    const separator = clean.lastIndexOf("/")
    return separator < 0 ? clean : clean.slice(separator + 1)
}
