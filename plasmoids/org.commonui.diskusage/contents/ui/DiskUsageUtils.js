.pragma library

function firstMountPath(disk) {
    if (!disk)
        return ""

    // A delegate model hands nested JSON lists over as list-like sequences,
    // where Array.isArray() is false, so index by length instead.
    const mounts = disk.mounts
    if (!mounts || typeof mounts.length !== "number")
        return ""

    for (let i = 0; i < mounts.length; ++i) {
        const path = mounts[i]
        if (typeof path === "string" && path.startsWith("/"))
            return path
    }
    return ""
}
