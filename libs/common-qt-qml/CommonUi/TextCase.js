.pragma library
.import Watchers.Native 1.0 as Native

// QString::toCaseFolded() maps final sigma and long s beyond lowercase. The
// native text bridge implements the full mapping; the JavaScript fallback
// mirrors its common special cases.
function caseFold(value) {
    try {
        const native = Native.NativeTextUtils
        if (native && typeof native.caseFold === "function")
            return native.caseFold(String(value))
    } catch (error) {
        // Use the JavaScript fallback if an older host plugin lacks the helper.
    }
    return String(value).toLowerCase()
            .replace(/\u03c2/g, "\u03c3")
            .replace(/\u017f/g, "s")
}
