.pragma library
.import CommonUi.Helpers 1.0 as Helpers

function buildAsciiTree(paths) {
    return Helpers.Utilities.buildAsciiTree(Array.from(paths || []))
}

function buildIgnorePatterns(rootPaths, excludedPaths) {
    return Helpers.Utilities.buildIgnorePatterns(Array.from(rootPaths || []),
                                                 Array.from(excludedPaths || []))
}

function readDirectoryEntries(path) {
    return Helpers.Utilities.readDirectoryEntries(String(path || ""))
}
