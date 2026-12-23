#include "generated_theme_bridge_registration.h"

#include <QQmlExtensionPlugin>

class CommonUiThemeBridgePlugin final : public QQmlExtensionPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QQmlExtensionInterface_iid)

public:
    void registerTypes(const char *uri) override { registerCommonUiTypes(uri); }
};

#include "theme_bridge_plugin.moc"
