// Registers the compiled service and model backends consumed by CommonUi QML.
#include "WatcherData.h"
#include "NativeClipboard.h"
#include "NativeSettings.h"
#include "NativeShell.h"
#include "NativeWaveform.h"
#include "NativePreviewReader.h"
#include "NativeHighlighter.h"
#include "NativeColorHistory.h"
#include "NativeEntityListModel.h"
#include "NativeFileTreeModel.h"
#include "NativeMprisService.h"
#include "NativeAssetCache.h"
#include "NativeTextFileCodec.h"
#include "NativeRecentValues.h"
#include "NativeChromiumBookmarks.h"
#include "NativeGitRepository.h"
#include "NativeTextUtils.h"
#include "NativeKeySequence.h"
#include "NativeFileUtilities.h"
#include "NativeRestClient.h"
#include "NativeJsonStore.h"
#include "NativeMediaUtilities.h"
#include "NativeAudioMetadata.h"
#include "NativeVideoFrameExtractor.h"
#include "NativeImageUtils.h"

#include <QQmlExtensionPlugin>
#include <qqml.h>

class WatchersNativePlugin final : public QQmlExtensionPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QQmlExtensionInterface_iid)

public:
    void registerTypes(const char *uri) override {
        qmlRegisterType<WatcherData>(uri, 1, 0, "WatcherData");
        qmlRegisterSingletonType<NativeClipboard>(uri, 1, 0, "NativeClipboard",
            [](QQmlEngine *, QJSEngine *) -> QObject * { return new NativeClipboard; });
        qmlRegisterSingletonType<NativeShell>(uri, 1, 0, "NativeShell",
            [](QQmlEngine *, QJSEngine *) -> QObject * { return new NativeShell; });
        qmlRegisterSingletonType<NativeSettings>(uri, 1, 0, "NativeSettings",
            [](QQmlEngine *, QJSEngine *) -> QObject * { return new NativeSettings; });
        qmlRegisterSingletonType<NativeWaveform>(uri, 1, 0, "NativeWaveform",
            [](QQmlEngine *, QJSEngine *) -> QObject * { return new NativeWaveform; });
        qmlRegisterType<NativePreviewReader>(uri, 1, 0, "NativePreviewReader");
        qmlRegisterType<NativeHighlighter>(uri, 1, 0, "NativeHighlighter");
        qmlRegisterType<NativeEntityListModel>(uri, 1, 0, "NativeEntityListModel");
        qmlRegisterType<NativeFileTreeModel>(uri, 1, 0, "NativeFileTreeModel");
        qmlRegisterType<NativeMprisService>(uri, 1, 0, "NativeMprisService");
        qmlRegisterType<NativeAssetCache>(uri, 1, 0, "NativeAssetCache");
        qmlRegisterType<NativeTextFileCodec>(uri, 1, 0, "NativeTextFileCodec");
        qmlRegisterType<NativeRecentValues>(uri, 1, 0, "NativeRecentValues");
        qmlRegisterType<NativeChromiumBookmarks>(uri, 1, 0, "NativeChromiumBookmarks");
        qmlRegisterType<NativeGitRepository>(uri, 1, 0, "NativeGitRepository");
        qmlRegisterType<NativeFileUtilities>(uri, 1, 0, "NativeFileUtilities");
        qmlRegisterType<NativeRestClient>(uri, 1, 0, "NativeRestClient");
        qmlRegisterType<NativeJsonStore>(uri, 1, 0, "NativeJsonStore");
        qmlRegisterType<NativeMediaUtilities>(uri, 1, 0, "NativeMediaUtilities");
        qmlRegisterType<NativeAudioMetadata>(uri, 1, 0, "NativeAudioMetadata");
        qmlRegisterType<NativeVideoFrameExtractor>(uri, 1, 0, "NativeVideoFrameExtractor");
        qmlRegisterSingletonType<NativeTextUtils>(uri, 1, 0, "NativeTextUtils",
            [](QQmlEngine *, QJSEngine *) -> QObject * { return new NativeTextUtils; });
        qmlRegisterSingletonType<NativeImageUtils>(uri, 1, 0, "NativeImageUtils",
            [](QQmlEngine *, QJSEngine *) -> QObject * { return new NativeImageUtils; });
        qmlRegisterSingletonType<NativeKeySequence>(uri, 1, 0, "NativeKeySequence",
            [](QQmlEngine *, QJSEngine *) -> QObject * { return new NativeKeySequence; });
        qmlRegisterSingletonType<NativeColorHistory>(uri, 1, 0, "NativeColorHistory",
            [](QQmlEngine *, QJSEngine *) -> QObject * { return new NativeColorHistory; });
    }
};

#include "plugin.moc"
