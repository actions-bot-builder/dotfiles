#pragma once

#include <QColor>
#include <QPushButton>

namespace CommonUi {

/// A button that shows a colour and opens the shared picker when clicked.
/// Invalid colours use the theme's empty "dashed" look.
class ColorSwatchButton : public QPushButton {
  Q_OBJECT
public:
  explicit ColorSwatchButton(QWidget *parent = nullptr);
  explicit ColorSwatchButton(const QString &text, QWidget *parent = nullptr);

  QColor color() const { return m_color; }
  /// Programmatic update; does not emit colorChanged().
  void setColor(const QColor &color);

  /// Show the hex value as the button text instead of the constructor label.
  bool showsColorText() const { return m_showColorText; }
  void setShowColorText(bool show);

  bool showsAlpha() const { return m_showAlpha; }
  void setShowAlpha(bool show) { m_showAlpha = show; }

  QString pickerTitle() const { return m_pickerTitle; }
  void setPickerTitle(const QString &title) { m_pickerTitle = title; }

public slots:
  void pickColor();

signals:
  void colorChanged(const QColor &color);

private:
  void refresh();

  QColor m_color;
  QString m_label;
  QString m_pickerTitle;
  bool m_showColorText = false;
  bool m_showAlpha = false;
};

}