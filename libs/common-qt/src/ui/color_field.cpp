#include "common-qt/color_field.h"

#include "common-qt/color_swatch_button.h"
#include "common-qt/color_utils.h"
#include "common-qt/small_button.h"

#include <QHBoxLayout>
#include <QLineEdit>

namespace CommonUi {
namespace {

QColor parseColor(const QString &text) {
  if (const auto hex = ColorUtils::parseHexColor(text)) {
    return *hex;
  }
  const QColor named(text.trimmed());
  return named.isValid() ? named : QColor();
}

}
ColorField::ColorField(QWidget *parent) : QWidget(parent) {
  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(6);

  m_edit = new QLineEdit(this);
  m_edit->setObjectName(QStringLiteral("colorFieldEdit"));
  m_edit->setPlaceholderText(tr("Hex colour, e.g. #09F7D0"));

  m_swatch = new ColorSwatchButton(this);
  m_swatch->setObjectName(QStringLiteral("colorFieldSwatch"));
  m_swatch->setFixedSize(26, 26);
  m_swatch->setToolTip(tr("Pick a colour"));

  auto *clear = new SmallButton(tr("Clear"), this);
  clear->setObjectName(QStringLiteral("colorFieldClear"));

  layout->addWidget(m_edit, 1);
  layout->addWidget(m_swatch);
  layout->addWidget(clear);

  connect(m_edit, &QLineEdit::textChanged, this, [this](const QString &text) {
    refreshSwatch();
    if (!m_updating) {
      emit colorChanged(parseColor(text));
    }
  });
  connect(m_swatch, &ColorSwatchButton::colorChanged, this, [this](const QColor &color) {
    m_updating = true;
    m_edit->setText(ColorUtils::toHexString(color));
    m_updating = false;
    emit colorChanged(color);
  });
  connect(clear, &QPushButton::clicked, m_edit, &QLineEdit::clear);
}

QColor ColorField::color() const { return parseColor(m_edit->text()); }

void ColorField::setColor(const QColor &color) {
  setText(color.isValid() ? ColorUtils::toHexString(color) : QString());
}

QString ColorField::text() const { return m_edit->text(); }

void ColorField::setText(const QString &text) {
  m_updating = true;
  m_edit->setText(text);
  m_updating = false;
  refreshSwatch();
}

QString ColorField::placeholderText() const { return m_edit->placeholderText(); }

void ColorField::setPlaceholderText(const QString &text) { m_edit->setPlaceholderText(text); }

QString ColorField::pickerTitle() const { return m_swatch->pickerTitle(); }

void ColorField::setPickerTitle(const QString &title) { m_swatch->setPickerTitle(title); }

void ColorField::setShowsAlpha(bool show) { m_swatch->setShowAlpha(show); }

bool ColorField::showsAlpha() const { return m_swatch->showsAlpha(); }

void ColorField::refreshSwatch() { m_swatch->setColor(parseColor(m_edit->text())); }

}