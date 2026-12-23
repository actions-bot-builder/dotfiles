#pragma once

#include <QString>
#include <QWidget>

class QLabel;
class QVBoxLayout;

namespace CommonUi {

/// Labelled field with an optional hint and a content widget, using shared
/// section and hint styles.
class FormField : public QWidget {
  Q_OBJECT
public:
  explicit FormField(QWidget *parent = nullptr);
  FormField(const QString &label, QWidget *content, QWidget *parent = nullptr);

  /// The label is hidden while the text is empty.
  void setLabelText(const QString &text);
  QString labelText() const;

  /// The help line is hidden while the text is empty.
  void setHintText(const QString &text);
  QString hintText() const;

  /// Moves `content` into the field. The field takes ownership.
  void setContent(QWidget *content);
  QWidget *content() const { return m_content; }

  QLabel *label() const { return m_label; }
  QLabel *hint() const { return m_hint; }

  /// The field's own vertical layout; only exposed for exceptional callers
  /// that must attach a widget next to the content (a small extra row).
  QVBoxLayout *fieldLayout() const { return m_layout; }

private:
  void initUi();

  QVBoxLayout *m_layout = nullptr;
  QLabel *m_label = nullptr;
  QLabel *m_hint = nullptr;
  QWidget *m_content = nullptr;
};

}
