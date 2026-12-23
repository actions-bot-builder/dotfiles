#pragma once

#include <QLineEdit>

namespace CommonUi {

class Debouncer;

class SearchLineEdit : public QLineEdit {
  Q_OBJECT
public:
  explicit SearchLineEdit(QWidget *parent = nullptr);
  explicit SearchLineEdit(const QString &placeholderText,
                          QWidget *parent = nullptr);

signals:
  void cleared();
  void escapePressed();
  void downArrowPressed();
  void upArrowPressed();
  /// Emitted after textChanged settles for the debounce interval.
  void filterQueued();

public:
  /// Arms the single-shot debounce timer (no-op when interval is 0).
  void queueFilter();
  /// Stops pending debounce work; returns true if an update was pending.
  bool flushFilter();
  /// Debounce window for filterQueued; 0 disables (default).
  void setDebounceInterval(int msec);

protected:
  void keyPressEvent(QKeyEvent *event) override;
  bool event(QEvent *event) override;

private:
  Debouncer *m_debounceTimer = nullptr;
  int m_debounceIntervalMsec = 0;
};

}