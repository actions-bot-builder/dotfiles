#include "NativeTheme.h"

#include <QQmlExtensionPlugin>
#include <qqml.h>

class CommonUiThemeBridgePlugin final : public QQmlExtensionPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QQmlExtensionInterface_iid)

public:
    void registerTypes(const char *uri) override {
        qmlRegisterSingletonType<NativeTheme>(uri, 1, 0, "NativeTheme",
            [](QQmlEngine *, QJSEngine *) -> QObject * { return new NativeTheme; });
    }
};

#include "theme_bridge_plugin.moc"
