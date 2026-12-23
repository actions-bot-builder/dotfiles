import QtQuick
import QtTest
import CommonUi

// The C++ AudioEffects contract: bands, defaults, predicates, scale
// conversions, and the exact mpv/FFmpeg filter strings.
TestCase {
    id: testCase
    name: "AudioEffects"

    SignalSpy {
        id: renderSpy
        target: AudioEffects
        signalName: "renderFinished"
    }

    function test_bandsMatchTheCppEqualizer() {
        compare(AudioEffects.bands.length, 10)
        compare(AudioEffects.frequencies().join(","),
                "60,170,310,600,1000,3000,6000,12000,14000,16000")
        compare(AudioEffects.labels().join(","), "60,170,310,600,1k,3k,6k,12k,14k,16k")
    }

    function test_flatIsTheDefaultEffectSet() {
        const flat = AudioEffects.flat()
        compare(flat.gains.length, 10)
        compare(flat.gains.join(","), "0,0,0,0,0,0,0,0,0,0")
        compare(flat.preampDb, 0)
        compare(flat.tempoPercent, 100)
        compare(flat.pitchPercent, 0)

        verify(AudioEffects.equalizerIsFlat(flat))
        verify(!AudioEffects.hasPitchOrTempo(flat))
        verify(AudioEffects.isDefault(flat))
        compare(AudioEffects.pitchScale(flat), 1.0)
        compare(AudioEffects.tempoScale(flat), 1.0)
    }

    function test_predicatesUseTheSilentGainThreshold() {
        // 0.009 dB is silence, 0.01 dB is not.
        verify(AudioEffects.equalizerIsFlat({ gains: [0.009, 0, 0, 0, 0, 0, 0, 0, 0, 0] }))
        verify(!AudioEffects.equalizerIsFlat({ gains: [0.01, 0, 0, 0, 0, 0, 0, 0, 0, 0] }))
        // The C++ predicate checks every supplied gain, even though its filter
        // builder only emits filters for the ten declared bands.
        const extraGain = { gains: [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1] }
        verify(!AudioEffects.equalizerIsFlat(extraGain))
        compare(AudioEffects.mpvAudioFilter(extraGain), "")
        verify(!AudioEffects.equalizerIsFlat({ preampDb: -0.01 }))
        verify(AudioEffects.isDefault({ tempoPercent: 100, pitchPercent: 0 }))
        verify(!AudioEffects.isDefault({ tempoPercent: 101 }))
        verify(!AudioEffects.isDefault({ pitchPercent: 1 }))
        verify(AudioEffects.hasPitchOrTempo({ tempoPercent: 90 }))
        verify(AudioEffects.hasPitchOrTempo({ pitchPercent: -12 }))
    }

    function test_scaleConversionsArePercentages() {
        compare(AudioEffects.pitchScale({ pitchPercent: 12 }), 1.12)
        compare(AudioEffects.pitchScale({ pitchPercent: -50 }), 0.5)
        compare(AudioEffects.tempoScale({ tempoPercent: 50 }), 0.5)
        compare(AudioEffects.tempoScale({ tempoPercent: 125 }), 1.25)
    }

    function test_mpvFilterMatchesTheCppChain() {
        compare(AudioEffects.mpvAudioFilter(AudioEffects.flat()), "")

        compare(AudioEffects.mpvAudioFilter({ preampDb: -4.1 }),
                "lavfi=[volume=-4.1dB]")
        compare(AudioEffects.mpvAudioFilter({ gains: [6, 0, 0, 0, 0, 0, 0, 0, 0, 0] }),
                "lavfi=[equalizer=frequency=60:width_type=o:width=1:gain=6.0]")
        compare(AudioEffects.mpvAudioFilter({ pitchPercent: 12 }),
                "rubberband=pitch-scale=1.120")
        compare(AudioEffects.mpvAudioFilter({ pitchPercent: 12 }, true),
                "rubberband=pitch-scale=1.120:engine=faster")

        // The equalizer chain comes first, then the pitch filter.
        compare(AudioEffects.mpvAudioFilter({
                    preampDb: -4.1,
                    gains: [6, 0, 0, 0, 0, 0, 0, 0, 0, 0],
                    pitchPercent: 12
                }),
                "lavfi=[volume=-4.1dB,equalizer=frequency=60:width_type=o:width=1:gain=6.0],"
                + "rubberband=pitch-scale=1.120")
    }

    function test_renderFilterMatchesTheCppGraph() {
        compare(AudioEffects.renderAudioFilter(AudioEffects.flat()), "[0:a]anull[aout]")
        compare(AudioEffects.renderAudioFilter({ tempoPercent: 110, pitchPercent: 5 }),
                "[0:a]rubberband=tempo=1.100:pitch=1.050:pitchq=quality:"
                + "formant=preserved:smoothing=on[aout]")

        // Rubberband first, then the equalizer filters.
        compare(AudioEffects.renderAudioFilter({
                    preampDb: 2,
                    gains: [0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
                    tempoPercent: 100,
                    pitchPercent: 0
                }),
                "[0:a]volume=2.0dB[aout]")
    }

    function test_renderArgsCarryTheCodecTail() {
        const args = AudioEffects.renderAudioArgs(AudioEffects.flat(), "in.flac", "out.flac",
                                                  ["-c:a", "flac"])
        compare(args.join("|"),
                "-y|-i|in.flac|-filter_complex|[0:a]anull[aout]|-map|[aout]|-map|0:v?|"
                + "-c:v|copy|-map_metadata|0|-c:a|flac|out.flac")

        const noTail = AudioEffects.renderAudioArgs(AudioEffects.flat(), "in.flac", "out.flac")
        compare(noTail[noTail.length - 1], "out.flac")
        compare(noTail.length, 14)
    }

    function test_renderAudioAsyncReportsValidationFailure() {
        renderSpy.clear()
        const requestId = AudioEffects.renderAudioAsync(AudioEffects.flat(), "", "")
        verify(requestId > 0)
        compare(AudioEffects.pendingRenderCount, 1)
        tryCompare(renderSpy, "count", 1)
        const completion = renderSpy.signalArguments[0]
        compare(completion[0], requestId)
        compare(completion[1], false)
        verify(completion[2].length > 0)
        compare(completion[3], false)
        compare(AudioEffects.pendingRenderCount, 0)
    }
}
