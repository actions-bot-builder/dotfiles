#pragma once

#include <QWidget>

/// Shows the two shared value widgets every app draws instead of styling its
/// own: the score pill (the rating chooses the fill and ink) and the meter bar
/// (a bounded quantity with an optional caption).
class RatingsMetersTab : public QWidget {
  Q_OBJECT
public:
  explicit RatingsMetersTab(QWidget *parent = nullptr);

private:
  void setupUi();
};
