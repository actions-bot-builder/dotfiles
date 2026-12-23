#pragma once

#include <QStylePlugin>

namespace CommonUi {

/// Registers the shared style under its QStyleFactory key, which is what lets
/// `QApplication::setStyle("commonui")` work from PySide6 without linking the
/// C++ library.
class StylePlugin : public QStylePlugin {
  Q_OBJECT
  Q_PLUGIN_METADATA(IID QStyleFactoryInterface_iid FILE "commonuistyle.json")
public:
  explicit StylePlugin(QObject *parent = nullptr);

  QStyle *create(const QString &key) override;
};

}
