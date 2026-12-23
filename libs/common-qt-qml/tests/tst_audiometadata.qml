import QtQuick
import QtTest
import Watchers.Native 1.0 as Native

// The QML-facing shape of the TagLib bridge: property maps in, value maps out,
// base64 artwork, and structured errors from the asynchronous operations.
TestCase {
    id: testCase
    name: "NativeAudioMetadata"

    // 1x1 opaque PNG, so the image helpers have real bytes to decode.
    readonly property string onePixelPng: "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg=="

    Native.NativeAudioMetadata {
        id: metadata
    }

    SignalSpy {
        id: finished
        target: metadata
        signalName: "operationFinished"
    }

    function test_metadataMapRoundTripsThroughQmlValues() {
        // `metadata` is the property; the C++ setter is not separately invokable.
        metadata.metadata = ({
            properties: {
                TITLE: "東京夜景 — Live",
                ARTIST: ["Artist One", "Artist Two"],
                CUSTOM_MOOD: ["Ambient", "Nocturnal"]
            },
            pictures: [{
                dataBase64: onePixelPng,
                mimeType: "image/png",
                description: "Front Sleeve",
                type: 3
            }],
            sourceContainer: "FLAC"
        })

        compare(metadata.title(), "東京夜景 — Live")
        // A QStringList arrives as a sequence, so compare it element by element.
        const artists = metadata.artists()
        compare(artists.length, 2)
        compare(artists[0], "Artist One")
        compare(artists[1], "Artist Two")
        // `artist()` is the display join of every ARTIST value.
        compare(metadata.artist(), "Artist One; Artist Two")
        compare(metadata.value("custom_mood"), "Ambient")
        const moods = metadata.values("custom_mood")
        compare(moods.length, 2)
        compare(moods[0], "Ambient")
        compare(moods[1], "Nocturnal")
        compare(metadata.sourceContainer, "FLAC")
        verify(!metadata.empty)

        const cover = metadata.frontCover()
        verify(cover.found)
        compare(cover.description, "Front Sleeve")
        compare(cover.mimeType, "image/png")
        compare(cover.dataBase64, onePixelPng)
        compare(cover.width, 1)
        compare(cover.height, 1)
    }

    function test_imageHelpersReturnQmlSafeMaps() {
        compare(metadata.detectImageMimeType(onePixelPng), "image/png")
        compare(metadata.detectImageMimeType("bm90IGFuIGltYWdl"), "")

        const thumbnail = metadata.thumbnailFromBytes(onePixelPng, 8)
        verify(thumbnail.ok)
        compare(thumbnail.mimeType, "image/png")
        verify(thumbnail.dataBase64.length > 0)

        const invalid = metadata.thumbnailFromBytes("not-base64", 8)
        verify(!invalid.ok)
        verify(invalid.error.length > 0)
    }

    function test_missingFileReportsAStructuredError() {
        const requestId = metadata.readFileAsync("/nonexistent/commonui-audio-metadata.flac")
        verify(requestId > 0)
        tryCompare(finished, "count", 1)
        const args = finished.signalArguments[0]
        compare(args[0], requestId)
        compare(args[1], "read")
        verify(!args[2].ok)
        verify(args[2].error.length > 0)
        compare(metadata.pendingRequestCount, 0)
    }
}
