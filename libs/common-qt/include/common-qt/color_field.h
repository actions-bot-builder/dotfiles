#pragma once

#include <QColor>
#include <QWidget>

class QLineEdit;

namespace CommonUi {

class ColorSwatchButton;

/// Hex entry plus the shared swatch button and a Clear action. The swatch opens
/// the picker and writes the chosen colour back into the field.
class ColorField : public QWidget {
  Q_OBJECT
public:
  explicit ColorField(QWidget *parent = nullptr);

  QColor color() const;
  void setColor(const QColor &color);

  QString text() const;
  void setText(const QString &text);

  QString placeholderText() const;
  void setPlaceholderText(const QString &text);

  QString pickerTitle() const;
  void setPickerTitle(const QString &title);

  /// Show the alpha channel in the picker (transparency is kept in the field).
  void setShowsAlpha(bool show);
  bool showsAlpha() const;

  QLineEdit *lineEdit() const { return m_edit; }
  ColorSwatchButton *swatchButton() const { return m_swatch; }

signals:
  /// Invalid when the field is cleared or holds no valid colour.
  void colorChanged(const QColor &color);

private:
  void applyText(const QString &text);
  void refreshSwatch();

  QLineEdit *m_edit = nullptr;
  ColorSwatchButton *m_swatch = nullptr;
  bool m_updating = false;
};

}