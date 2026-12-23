#pragma once

#include <QScrollArea>

// Tab showcasing standard widget styles.

class StandardWidgetsTab : public QScrollArea {
  Q_OBJECT
public:
  explicit StandardWidgetsTab(QWidget *parent = nullptr);

signals:
  void statusMessage(const QString &message, bool isError = false);

private:
  void setupUi();
};
