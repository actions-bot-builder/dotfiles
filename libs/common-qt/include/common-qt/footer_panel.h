#pragma once

#include <QFrame>

class QHBoxLayout;

namespace CommonUi {

/// App-level footer for controls and status. Place it outside tabs with zero
/// host margins; it hides without visible controls. Set radius 0 for flush use.
///
/// Place it beside the app's main content, below any TabWidget. For an
/// edge-to-edge footer, call setInstanceRadius(footer, 0) so the window frame
/// clips the panel to the bottom corners.
///
/// The panel keeps the groups at opposite ends with flexible space between
/// them. Add controls to leftLayout() or rightLayout(); the divider helpers
/// add a themed rule to the corresponding group. The panel hides itself when
/// both groups have no visible widgets and reappears when controls are shown.
class FooterPanel : public QFrame {
  Q_OBJECT
public:
  explicit FooterPanel(QWidget *parent = nullptr);

  QHBoxLayout *leftLayout() const { return m_leftLayout; }
  QHBoxLayout *rightLayout() const { return m_rightLayout; }
  QFrame *addLeftDivider();
  QFrame *addRightDivider();

private:
  QFrame *addDivider(QHBoxLayout *layout);

  QHBoxLayout *m_leftLayout = nullptr;
  QHBoxLayout *m_rightLayout = nullptr;
};

} // namespace CommonUi
