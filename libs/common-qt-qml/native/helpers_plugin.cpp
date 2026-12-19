#include "NativeCommonUiHelpers.h"

#include <QQmlExtensionPlugin>
#include <qqml.h>

class CommonUiHelpersPlugin final : public QQmlExtensionPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QQmlExtensionInterface_iid)

public:
    void registerTypes(const char *uri) override {
        qmlRegisterSingletonType<NativeCommonUiHelpers>(
            uri, 1, 0, "Utilities",
            [](QQmlEngine *, QJSEngine *) -> QObject * { return new NativeCommonUiHelpers; });
    }
};

#include "helpers_plugin.moc"
