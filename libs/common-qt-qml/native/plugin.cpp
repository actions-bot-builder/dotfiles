// Registers the compiled service and model backends consumed by CommonUi QML.
#include "generated_watchers_registration.h"

#include <QQmlExtensionPlugin>

class WatchersNativePlugin final : public QQmlExtensionPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QQmlExtensionInterface_iid)

public:
    void registerTypes(const char *uri) override { registerCommonUiTypes(uri); }
};

#include "plugin.moc"
