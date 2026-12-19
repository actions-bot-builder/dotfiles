pragma Singleton

import QtQuick

// Stable QML face for the shared C++ AudioEffects contract. The native media
// object also owns asynchronous renders so FFmpeg never blocks the QML thread.
QtObject {
    id: control

    readonly property QtObject mediaUtilities: {
        const component = Qt.createComponent("Watchers.Native", "NativeMediaUtilities")
        if (component.status !== Component.Ready)
            throw new Error(component.errorString())
        return component.createObject(control)
    }
    readonly property var bands: mediaUtilities.bands
    readonly property real silentGainDb: mediaUtilities.silentGainDb
    readonly property int pendingRenderCount: mediaUtilities.pendingRequestCount

    signal renderFinished(int requestId, bool succeeded, string error, bool cancelled)

    property Connections renderConnection: Connections {
        target: control.mediaUtilities
        function onOperationFinished(requestId, operation, result, error, cancelled) {
            if (operation === "renderAudio")
                control.renderFinished(requestId, !!result, error, cancelled)
        }
    }

    function frequencies() { return mediaUtilities.frequencies() }
    function labels() { return mediaUtilities.labels() }
    function flat() { return mediaUtilities.flatEffects() }
    function gainAt(effects, index) { return mediaUtilities.gainAt(effects || flat(), index) }
    function preamp(effects) { return mediaUtilities.preamp(effects || flat()) }
    function tempoPercent(effects) { return mediaUtilities.tempoPercent(effects || flat()) }
    function pitchPercent(effects) { return mediaUtilities.pitchPercent(effects || flat()) }
    function equalizerIsFlat(effects) { return mediaUtilities.equalizerIsFlat(effects || flat()) }
    function hasPitchOrTempo(effects) { return mediaUtilities.hasPitchOrTempo(effects || flat()) }
    function isDefault(effects) { return mediaUtilities.isDefault(effects || flat()) }
    function pitchScale(effects) { return mediaUtilities.pitchScale(effects || flat()) }
    function tempoScale(effects) { return mediaUtilities.tempoScale(effects || flat()) }
    function mpvAudioFilter(effects, lowCpuPitch) {
        return mediaUtilities.mpvAudioFilter(effects || flat(), !!lowCpuPitch)
    }
    function renderAudioFilter(effects) {
        return mediaUtilities.renderAudioFilter(effects || flat())
    }

    // Keep the host-supplied codec tail contract while sharing the graph and
    // filter generation with CommonQt.
    function renderAudioArgs(effects, inputFile, outputFile, codecArgs) {
        const args = ["-y", "-i", inputFile, "-filter_complex", renderAudioFilter(effects),
                      "-map", "[aout]", "-map", "0:v?", "-c:v", "copy", "-map_metadata", "0"]
        for (const argument of codecArgs || []) args.push(argument)
        args.push(outputFile)
        return args
    }

    function renderAudioAsync(effects, inputFile, outputFile, timeoutMs) {
        return mediaUtilities.renderAudioAsync(effects || flat(), inputFile, outputFile,
                                               timeoutMs === undefined ? 600000 : timeoutMs)
    }
    function cancelRender(requestId) { return mediaUtilities.cancelRequest(requestId) }
}
