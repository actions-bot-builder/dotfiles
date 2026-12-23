#include "generated_helpers_registration.h"

#include <QQmlExtensionPlugin>

class CommonUiHelpersPlugin final : public QQmlExtensionPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QQmlExtensionInterface_iid)

public:
    void registerTypes(const char *uri) override { registerCommonUiTypes(uri); }
};

#include "helpers_plugin.moc"
