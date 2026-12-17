pragma Singleton

import QtQuick
import Watchers.Native 1.0 as Native

// QML counterpart of CommonUi::AudioEffects. QML has no value structs, so an
// effect set is a plain object `{ gains, preampDb, tempoPercent, pitchPercent }`
// and these helpers take and return those objects. `gains` holds one dB value
// per `bands` entry; `pitchPercent` is a percentage (12 means 1.12x).
QtObject {
    id: control

    readonly property Native.NativeMediaUtilities mediaUtilities: Native.NativeMediaUtilities {}
    readonly property int pendingRenderCount: mediaUtilities.pendingRequestCount

    // Completion mirrors the C++ render result and keeps FFmpeg off the QML
    // thread. `succeeded` is false when probing or encoding fails.
    signal renderFinished(int requestId, bool succeeded, string error, bool cancelled)

    property Connections renderConnection: Connections {
        target: control.mediaUtilities
        function onOperationFinished(requestId, operation, result, error, cancelled) {
            if (operation === "renderAudio")
                control.renderFinished(requestId, !!result, error, cancelled)
        }
    }

    // Below this a gain is treated as silence, like the C++ kSilentGainDb.
    readonly property real silentGainDb: 0.01

    // The player's bands, low to high: the ten frequencies of the classic
    // ten-band graphical equalizer.
    readonly property var bands: [
        { frequencyHz: 60, label: "60" },
        { frequencyHz: 170, label: "170" },
        { frequencyHz: 310, label: "310" },
        { frequencyHz: 600, label: "600" },
        { frequencyHz: 1000, label: "1k" },
        { frequencyHz: 3000, label: "3k" },
        { frequencyHz: 6000, label: "6k" },
        { frequencyHz: 12000, label: "12k" },
        { frequencyHz: 14000, label: "14k" },
        { frequencyHz: 16000, label: "16k" }
    ]

    function frequencies() {
        const result = []
        for (let i = 0; i < bands.length; ++i)
            result.push(bands[i].frequencyHz)
        return result
    }

    function labels() {
        const result = []
        for (let i = 0; i < bands.length; ++i)
            result.push(bands[i].label)
        return result
    }

    function flat() {
        const gains = []
        for (let i = 0; i < bands.length; ++i)
            gains.push(0)
        return { gains: gains, preampDb: 0, tempoPercent: 100, pitchPercent: 0 }
    }

    function gainAt(effects, index) {
        const gains = effects && effects.gains ? effects.gains : []
        return index >= 0 && index < gains.length ? Number(gains[index]) : 0
    }

    function preamp(effects) {
        return effects && effects.preampDb !== undefined ? Number(effects.preampDb) : 0
    }

    function tempoPercent(effects) {
        return effects && effects.tempoPercent !== undefined ? Number(effects.tempoPercent) : 100
    }

    function pitchPercent(effects) {
        return effects && effects.pitchPercent !== undefined ? Number(effects.pitchPercent) : 0
    }

    function equalizerIsFlat(effects) {
        if (Math.abs(preamp(effects)) >= silentGainDb)
            return false
        const gains = effects && effects.gains ? effects.gains : []
        for (let i = 0; i < gains.length; ++i) {
            if (Math.abs(Number(gains[i])) >= silentGainDb)
                return false
        }
        return true
    }

    function hasPitchOrTempo(effects) {
        return tempoPercent(effects) !== 100 || pitchPercent(effects) !== 0
    }

    function isDefault(effects) {
        return equalizerIsFlat(effects) && !hasPitchOrTempo(effects)
    }

    function pitchScale(effects) {
        return 1.0 + pitchPercent(effects) / 100.0
    }

    function tempoScale(effects) {
        return tempoPercent(effects) / 100.0
    }

    function number(value, decimals) {
        return Number(value).toFixed(decimals)
    }

    // The per-band and preamp filters shared by the mpv chain and the render
    // graph, in the same order as the C++ effectFilters().
    function effectFilters(effects) {
        const filters = []
        if (Math.abs(preamp(effects)) >= silentGainDb)
            filters.push("volume=" + number(preamp(effects), 1) + "dB")
        for (let i = 0; i < bands.length; ++i) {
            const gain = gainAt(effects, i)
            if (Math.abs(gain) < silentGainDb)
                continue
            filters.push("equalizer=frequency=" + bands[i].frequencyHz
                         + ":width_type=o:width=1:gain=" + number(gain, 1))
        }
        return filters
    }

    // mpv's `af` chain, empty when no filter is needed. Tempo is not part of it:
    // mpv's speed property changes tempo while keeping the pitch.
    function mpvAudioFilter(effects, lowCpuPitch) {
        const filters = []
        const equalizer = effectFilters(effects)
        if (equalizer.length > 0)
            filters.push("lavfi=[" + equalizer.join(",") + "]")
        if (pitchPercent(effects) !== 0)
            filters.push("rubberband=pitch-scale=" + number(pitchScale(effects), 3)
                         + (lowCpuPitch ? ":engine=faster" : ""))
        return filters.join(",")
    }

    // The `-filter_complex` graph used to bake the effects into a file.
    function renderAudioFilter(effects) {
        const filters = []
        if (hasPitchOrTempo(effects))
            filters.push("rubberband=tempo=" + number(tempoScale(effects), 3)
                         + ":pitch=" + number(pitchScale(effects), 3)
                         + ":pitchq=quality:formant=preserved:smoothing=on")
        const equalizer = effectFilters(effects)
        for (let i = 0; i < equalizer.length; ++i)
            filters.push(equalizer[i])
        if (filters.length === 0)
            filters.push("anull")
        return "[0:a]" + filters.join(",") + "[aout]"
    }

    // Complete ffmpeg argument list. `codecArgs` is the encoder tail from
    // NativeMediaUtilities.ffmpegCodecArgs(); the C++ version probes the input
    // for it, and a QML caller already owns that asynchronous probe.
    function renderAudioArgs(effects, inputFile, outputFile, codecArgs) {
        const args = ["-y", "-i", inputFile, "-filter_complex", renderAudioFilter(effects),
                      "-map", "[aout]", "-map", "0:v?", "-c:v", "copy", "-map_metadata", "0"]
        const tail = codecArgs || []
        for (let i = 0; i < tail.length; ++i)
            args.push(tail[i])
        args.push(outputFile)
        return args
    }

    // Async counterpart of CommonUi::renderAudioFile(). It probes source
    // format and encodes via the native process adapter without blocking QML.
    function renderAudioAsync(effects, inputFile, outputFile, timeoutMs) {
        return mediaUtilities.renderAudioAsync(effects || flat(), inputFile, outputFile,
                                               timeoutMs === undefined ? 600000 : timeoutMs)
    }

    function cancelRender(requestId) {
        return mediaUtilities.cancelRequest(requestId)
    }
}
