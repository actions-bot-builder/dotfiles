import QtQuick
import QtTest
import CommonUi
import CommonUi.Helpers 1.0 as Helpers
import Watchers.Native 1.0 as Native

TestCase {
    id: testCase
    name: "NativeInstallSmoke"

    CodeEditor {
        id: editor
        width: 360
        height: 160
        syntaxLanguage: "C++"
        text: "int value = 1;"
    }

    ColorPickerPopup {
        id: colorPicker
    }

    Native.NativePreviewReader {
        id: previewReader
    }

    Native.NativeJsonStore {
        id: jsonStore
    }

    Native.NativeMediaUtilities {
        id: mediaUtilities
    }

    Native.NativeMediaHub {
        id: mediaHub
    }

    Native.NativeMediaPreview {
        id: mediaPreview
        width: 16
        height: 9
        hub: mediaHub
        livePreview: false
    }

    Native.NativeAudioMetadata {
        id: audioMetadata
    }

    Native.NativeVideoFrameExtractor {
        id: videoFrameExtractor
    }

    EntityListModel {
        id: entityModel
        keyRole: "id"
        searchableRoles: ["title"]
        rows: [{ id: "installed", title: "Installed model" }]
    }

    FileTreeModel {
        id: fileTreeModel
        rootPaths: []
        checkable: true
        decorate: function(info) { return ({ kind: info.isDir ? "directory" : "file" }) }
    }

    MprisService {
        id: mprisService
    }

    NetworkImageCache {
        id: imageCache
    }

    TextFileCodec {
        id: textFileCodec
    }

    RecentValues {
        id: recentValues
        storageFilePath: "/tmp/commonui-native-install-smoke-recent-values.json"
        maxEntries: 7
    }

    OpenWithDialog {
        id: openWithDialog
        launchOnSelection: false
        applicationProvider: function(path) { return [] }
    }

    ChromiumBookmarks {
        id: chromiumBookmarks
    }

    GitRepository {
        id: gitRepository
        workingDirectory: "/tmp"
    }

    FileUtilities {
        id: fileUtilities
    }

    RestClient {
        id: restClient
        baseUrl: "http://127.0.0.1:1/api"
    }

    SignalSpy {
        id: trackedWaitSpy
        target: restClient
        signalName: "trackedRequestsWaitFinished"
    }

    function test_installedThemeBridgeLoadsThroughCommonUi() {
        verify(Theme.runtimeColors !== undefined)
        verify(Theme.runtimeMetrics !== undefined)
        verify(typeof Theme.scoreColor === "function")
    }

    function test_installedCommonUiHelpersPluginLoads() {
        compare(Helpers.Utilities.toHexString(Helpers.Utilities.parseHexColor("#123456")),
                "#123456")
        compare(Helpers.Utilities.formatBytes(1024), "1.0 KB")
        compare(Helpers.Utilities.buildAsciiTree([["/tmp/file.txt", false]]),
                "`-- /tmp/file.txt")
        verify(Helpers.Utilities.dayIso("2026-02-30") === "")
    }

    function test_installedHighlighterAndColorHistoryTypesLoad() {
        compare(editor.activeSyntaxLanguage, "C++")
        verify(editor.nativeHighlighter.textDocument !== null)
        editor.nativeHighlighter.searchText = "value"
        compare(editor.nativeHighlighter.searchMatches.length, 1)
        verify(colorPicker.historyStore !== null)
    }

    function test_installedEntityListModelExportsQmlRolesAndMutations() {
        compare(entityModel.count, 1)
        verify(entityModel.appendEntity({ id: "added", title: "Added model row" }))
        compare(entityModel.count, 2)
        compare(entityModel.rowForKey("added").title, "Added model row")
        entityModel.searchText = "installed"
        compare(entityModel.count, 1)
        compare(entityModel.rowAt(0).id, "installed")
    }

    function test_installedFileTreeModelLoadsNativeModelAndCallbacks() {
        verify(typeof fileTreeModel.rebuild === "function")
        verify(typeof fileTreeModel.indexForPath === "function")
        compare(fileTreeModel.checkedPaths.length, 0)
        compare(fileTreeModel.checkable, true)
    }

    function test_installedMprisServiceExportsHostStateAndCommands() {
        verify(typeof mprisService.registerService === "function")
        verify(typeof mprisService.setTrackMetadata === "function")
        compare(mprisService.playbackStatus, "Stopped")
        compare(mprisService.objectPath, "/org/mpris/MediaPlayer2")
    }

    function test_installedNetworkImageCacheLoadsNativeType() {
        verify(typeof imageCache.request === "function")
        verify(typeof imageCache.requestThumbnail === "function")
        compare(imageCache.pendingCount, 0)
        imageCache.cachePathResolver = function(id, isThumbnail) {
            return "/tmp/" + id + (isThumbnail ? "-thumbnail.jpg" : ".jpg")
        }
        verify(typeof imageCache.cachePathResolver === "function")
        imageCache.cachePathResolver = null
    }

    function test_installedTextFileCodecPreservesTextMetadataAndEncoding() {
        verify(textFileCodec.decode("hello\n"))
        compare(textFileCodec.text, "hello\n")
        compare(textFileCodec.encodingName, "UTF-8")
        compare(textFileCodec.endingCount, 1)
        verify(textFileCodec.valid)
    }

    function test_installedRecentValuesAdapterLoads() {
        verify(typeof recentValues.load === "function")
        verify(typeof recentValues.remember === "function")
        verify(typeof recentValues.save === "function")
        compare(recentValues.maxEntries, 7)
        compare(recentValues.values.length, 0)
    }

    function test_installedSettingsExposeUiScaleConfigPath() {
        const path = Native.NativeSettings.uiScaleConfigPath("commonui-install-smoke")
        verify(path.endsWith("/commonui-install-smoke/ui.json"))
    }

    function test_installedJsonStoreAndMediaUtilitiesLoad() {
        verify(jsonStore.configPath("commonui-install-smoke", "settings.json")
               .endsWith("/commonui-install-smoke/settings.json"))
        compare(jsonStore.readObject("/nonexistent/commonui-install-smoke.json"), ({}))
        const parsed = mediaUtilities.parseSeasonEpisode("Series.S02E04.1080p.mkv")
        verify(parsed.isValid)
        compare(parsed.season, 2)
        compare(parsed.episode, 4)
        compare(mediaUtilities.isMediaFile("track.flac"), true)
        compare(mediaUtilities.pendingRequestCount, 0)
        verify(typeof mediaUtilities.probeChaptersAsync === "function")
        verify(typeof mediaUtilities.renderAudioAsync === "function")
        verify(typeof mediaUtilities.cancelRequest === "function")
    }

    function test_installedNativeMediaHubLoads() {
        verify(typeof mediaHub.sendCommand === "function")
        verify(typeof mediaHub.sendCommandWithValue === "function")
        verify(typeof mediaHub.playerAt === "function")
        verify(typeof mediaHub.pauseAll === "function")
        verify(typeof mediaHub.closePlayer === "function")
        verify(typeof mediaHub.focusPlayer === "function")
        verify(mediaHub.count >= 0)
        verify(typeof mediaHub.daemonConnected === "boolean")
        verify(typeof mediaHub.previewImage === "function")
        verify(mediaPreview.hub === mediaHub)
        verify(mediaPreview.livePreview === false)
        verify(mediaPreview.hasImage === false)
        verify(typeof mediaPreview.hasImage === "boolean")
    }

    function test_installedAudioEffectsExposeAsyncRendering() {
        verify(typeof AudioEffects.renderAudioArgs === "function")
        verify(typeof AudioEffects.renderAudioAsync === "function")
        verify(typeof AudioEffects.cancelRender === "function")
        verify(AudioEffects.pendingRenderCount === 0)
    }

    function test_installedAudioMetadataExportsQmlValueShapes() {
        verify(typeof audioMetadata.readFileAsync === "function")
        verify(typeof audioMetadata.thumbnailFromBytes === "function")
        verify(audioMetadata.empty)
        compare(audioMetadata.pendingRequestCount, 0)
        audioMetadata.metadata = ({ properties: { TITLE: "Installed" }, pictures: [],
                                    sourceContainer: "FLAC" })
        compare(audioMetadata.title(), "Installed")
        compare(audioMetadata.sourceContainer, "FLAC")
        verify(!audioMetadata.empty)
    }

    function test_installedImageUtilsBridgeLoads() {
        verify(typeof Native.NativeImageUtils.centerCropSquare === "function")
        verify(typeof Native.NativeImageUtils.fitToSize === "function")
        verify(typeof Native.NativeImageUtils.readScaledToFit === "function")
        verify(typeof Native.NativeImageUtils.drawRoundedImage === "function")
        compare(Native.NativeImageUtils.centerCropSquare("not-an-image", 10).ok, false)
    }

    function test_installedVideoFrameExtractorExposesTheSharedContract() {
        verify(typeof videoFrameExtractor.extractFrame === "function")
        verify(typeof videoFrameExtractor.cancel === "function")
        // No ffmpeg work is started here: the bridge only reports through the signal.
        videoFrameExtractor.cancel()
    }

    function test_installedRepositoryServicesLoad() {
        // A clean CI container may not have a Chromium profile to discover.
        verify(typeof chromiumBookmarks.defaultBookmarksPath === "string")
        verify(typeof chromiumBookmarks.load === "function")
        verify(typeof gitRepository.run === "function")
        verify(typeof gitRepository.runAsync === "function")
        compare(gitRepository.pendingRequests, 0)
    }

    function test_installedFileUtilitiesAndRestClientLoad() {
        const scan = fileUtilities.countTextLines(Qt.resolvedUrl("../README.md").toString())
        verify(scan.ok)
        verify(scan.lineCount > 0)
        const totals = fileUtilities.directoryTotals(Qt.resolvedUrl("..").toString(), 0)
        verify(totals.ok)
        compare(totals.totalBytes, 0)
        compare(fileUtilities.defaultBackupDirectory("commonui-install-smoke")
                    .endsWith("/commonui-install-smoke/backups"), true)

        const lockPath = "/tmp/commonui-native-install-smoke-" + Date.now() + ".lock"
        verify(fileUtilities.acquireLock(lockPath))
        verify(fileUtilities.lockHeld)
        compare(fileUtilities.lockedPath, lockPath)
        fileUtilities.releaseLock()
        verify(!fileUtilities.lockHeld)

        compare(restClient.pendingRequestCount, 0)
        verify(!restClient.hasPendingRequests)
        verify(!restClient.hasTrackedPendingRequests())
        const waitId = restClient.waitForTrackedRequests(100)
        verify(waitId > 0)
        tryCompare(trackedWaitSpy, "count", 1)
        compare(trackedWaitSpy.signalArguments[0][0], waitId)
        verify(trackedWaitSpy.signalArguments[0][1])
    }

    function test_installedTextUtilitiesUseQtSemantics() {
        compare(Native.NativeTextUtils.caseFold("Straße ﬃ"), "straße ﬃ")
        compare(Native.NativeTextUtils.searchTokens("one\uFEFFtwo"), ["one\uFEFFtwo"])
        compare(Native.NativeTextUtils.stripHtml("<p>Caf&eacute;</p>"), "Café")
    }

    function test_installedOpenWithChooserUsesNativeDiscoveryApi() {
        verify(typeof Native.NativeShell.openWithApplications === "function")
        verify(typeof Native.NativeShell.openWithApplication === "function")
        verify(openWithDialog.openForPath("/tmp/commonui-nonexistent-open-with-file"))
        compare(openWithDialog.filePath, "/tmp/commonui-nonexistent-open-with-file")
        compare(openWithDialog.applications.length, 0)
        openWithDialog.reject()
    }

    function test_installedClipboardShellAndPreviewBridgeMethodsLoad() {
        verify(typeof Native.NativeClipboard.copyBytes === "function")
        verify(typeof Native.NativeShell.environmentVariable === "function")
        verify(typeof Native.NativeShell.openUrlInBrowser === "function")
        verify(typeof Native.NativeShell.openWithDialog === "function")

        const sample = previewReader.readTextFile(Qt.resolvedUrl("../README.md").toString(), 128)
        compare(sample.kind, "text")
        verify(sample.text.length > 0)
        verify(!Native.NativeClipboard.copyBytes("smoke", "text/plain;charset=utf-8"))
    }
}
