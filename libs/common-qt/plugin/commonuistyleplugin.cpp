#include "commonuistyleplugin.h"

#include <common-qt/proxy_style.h>

namespace CommonUi {

StylePlugin::StylePlugin(QObject *parent) : QStylePlugin(parent) {}

QStyle *StylePlugin::create(const QString &key) {
  if (key.compare(ProxyStyle::styleKey(), Qt::CaseInsensitive) != 0) {
    return nullptr;
  }
  return new ProxyStyle;
}

}
