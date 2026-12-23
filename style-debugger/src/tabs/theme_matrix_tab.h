#pragma once

#include <QScrollArea>

// Tab rendering the theme colour matrix.

class QLabel;
class QSlider;

namespace CommonUi {
class ScoreBadge;
}

class ThemeMatrixTab : public QScrollArea {
  Q_OBJECT
public:
  explicit ThemeMatrixTab(QWidget *parent = nullptr);

signals:
  void statusMessage(const QString &message, bool isError = false);

private slots:
  void onScoreSliderChanged(int value);
  void updateContrastCalculator();

private:
  void setupUi();

  QSlider *m_scoreSlider = nullptr;
  QLabel *m_scoreValueLabel = nullptr;
  CommonUi::ScoreBadge *m_scoreBadge = nullptr;

  QLabel *m_contrastTextSample = nullptr;
  QLabel *m_contrastRatioLabel = nullptr;
  QLabel *m_contrastWcagAaBadge = nullptr;
  QLabel *m_contrastWcagAaaBadge = nullptr;
  QColor m_contrastBgColor{46, 125, 50};
  QColor m_contrastFgColor{255, 255, 255};
};
