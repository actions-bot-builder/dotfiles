#include "common-qt/color_picker.h"

#include "common-qt/color_utils.h"
#include "common-qt/json_store.h"

#include <QColorDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QJsonValue>
#include <QStringLiteral>

#include <functional>

namespace CommonUi::ColorPicker {
namespace {

const QString kCacheApp = QStringLiteral("common-qt");
const QString kCacheFile = QStringLiteral("custom-colors.json");
const QString kColorsKey = QStringLiteral("colors");
Q_LOGGING_CATEGORY(logColorPicker, "commonui.colorpicker")

int colorLimit() { return QColorDialog::customCount(); }

QJsonObject readStore(QString *error = nullptr) {
  if (error) {
    error->clear();
  }
  const QString path = storePath();
  const QFileInfo info(path);
  if (!info.exists() && !info.isSymLink()) {
    return {};
  }

  const QJsonObject root = JsonStore::readObject(path, error);
  if (error && !error->isEmpty()) {
    return {};
  }
  const QJsonValue colors = root.value(kColorsKey);
  if (!colors.isUndefined() && !colors.isArray()) {
    if (error) {
      *error = QStringLiteral("Color history %1 has a non-array colors field").arg(path);
    }
    return {};
  }
  return root;
}

QList<QColor> storedColors(QJsonObject *root = nullptr, bool *success = nullptr) {
  QString error;
  const QJsonObject store = readStore(&error);
  if (success) {
    *success = error.isEmpty();
  }
  if (!error.isEmpty()) {
    qCWarning(logColorPicker).noquote() << error;
    return {};
  }
  if (root) {
    *root = store;
  }

  const QJsonArray array = store.value(kColorsKey).toArray();
  QList<QColor> colors;
  for (const QJsonValue &entry : array) {
    const auto color = ColorUtils::parseHexColor(entry.toString());
    if (color && !colors.contains(*color) && colors.size() < colorLimit()) {
      colors.append(*color);
    }
  }
  return colors;
}

/// Newest first, no duplicates, at most the dialog's slot count.
void pushColor(QList<QColor> &colors, const QColor &color) {
  if (!color.isValid()) {
    return;
  }
  colors.removeAll(color);
  colors.prepend(color);
  while (colors.size() > colorLimit()) {
    colors.removeLast();
  }
}

void appendColor(QList<QColor> &colors, const QColor &color) {
  if (color.isValid() && !colors.contains(color) && colors.size() < colorLimit()) {
    colors.append(color);
  }
}

bool updateStoredColors(const std::function<void(QList<QColor> &)> &mutate) {
  return JsonStore::updateIf(storePath(), [&mutate](QJsonObject &root) {
    const QJsonValue stored = root.value(kColorsKey);
    if (!stored.isUndefined() && !stored.isArray()) {
      return false;
    }

    QList<QColor> colors;
    for (const QJsonValue &entry : stored.toArray()) {
      const auto color = ColorUtils::parseHexColor(entry.toString());
      if (color && !colors.contains(*color) && colors.size() < colorLimit()) {
        colors.append(*color);
      }
    }
    mutate(colors);

    QJsonArray array;
    for (const QColor &color : colors) {
      array.append(ColorUtils::toHexString(color));
    }
    root.insert(kColorsKey, array);
    return true;
  });
}

}
QString storePath() { return JsonStore::cachePath(kCacheApp, kCacheFile); }

QList<QColor> customColors() { return storedColors(); }

void rememberCustomColor(const QColor &color) {
  if (!color.isValid()) {
    return;
  }
  if (!updateStoredColors([&color](QList<QColor> &colors) { pushColor(colors, color); })) {
    qCWarning(logColorPicker) << "Could not save color history:" << storePath();
  }
}

QColor pick(const QColor &initial, QWidget *parent, const Options &options) {
  const QList<QColor> before = storedColors();
  for (int i = 0; i < before.size(); ++i) {
    QColorDialog::setCustomColor(i, before.at(i));
  }

  QColor startingColor = initial.isValid() ? initial : QColor(Qt::white);
  // Alpha is an optional editing control, not a useful default for a newly
  // picked color. Start opaque even when the source carried a nearly
  // transparent alpha (common with clipboard-derived colors).
  startingColor.setAlpha(255);
  QColorDialog dialog(startingColor, parent);
  if (!options.title.isEmpty()) {
    dialog.setWindowTitle(options.title);
  }
  // Keep Qt's own widget dialog so currentColor() is authoritative and the
  // seeded custom colours are the ones displayed.
  dialog.setOption(QColorDialog::DontUseNativeDialog);
  dialog.setOption(QColorDialog::ShowAlphaChannel, options.showAlpha);
  // Configuring the alpha control after construction can reset its value.
  dialog.setCurrentColor(startingColor);

  if (dialog.exec() != QDialog::Accepted) {
    return {};
  }

  const QColor chosen = dialog.currentColor();
  // JsonStore re-reads and merges while holding the cross-process lock, so
  // concurrent history changes made while the dialog was open are retained.
  if (!updateStoredColors([&chosen](QList<QColor> &colors) {
        pushColor(colors, chosen);
        for (int i = 0; i < colorLimit(); ++i) {
          appendColor(colors, QColorDialog::customColor(i));
        }
      })) {
    qCWarning(logColorPicker) << "Could not save color history:" << storePath();
  }
  return chosen;
}

}
