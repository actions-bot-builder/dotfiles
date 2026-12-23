#pragma once

#include <QLabel>

namespace CommonUi {

/// A rounded pill painted with the theme's score palette: the rating chooses
/// the fill and ink, the text is caller-owned (for example, "8.7 / 10").
///
/// The colours are data, so they reach the style through setInstanceColors();
/// the radius, padding and type step stay the shared ones, which means a theme
/// change recolours every badge without the app reparsing anything.
class ScoreBadge : public QLabel {
  Q_OBJECT
public:
  explicit ScoreBadge(QWidget *parent = nullptr);

  /// Paints the pill for `scoreOutOfTen` (0–10) and shows `text`. An empty
  /// text leaves an empty pill; call hide() to remove it from the layout.
  void setScore(double scoreOutOfTen, const QString &text);

  double score() const { return m_score; }

private slots:
  void applyPalette();

private:
  double m_score = 0.0;
};

} // namespace CommonUi
