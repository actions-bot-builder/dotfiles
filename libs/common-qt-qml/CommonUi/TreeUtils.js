.pragma library
.import "Services.js" as Services

function buildAsciiTree(paths) {
    return Services.utilities().buildAsciiTree(Array.from(paths || []))
}

function buildIgnorePatterns(rootPaths, excludedPaths) {
    return Services.utilities().buildIgnorePatterns(Array.from(rootPaths || []),
                                                 Array.from(excludedPaths || []))
}

function readDirectoryEntries(path) {
    return Services.utilities().readDirectoryEntries(String(path || ""))
}
