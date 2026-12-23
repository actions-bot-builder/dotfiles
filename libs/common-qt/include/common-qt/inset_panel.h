#pragma once

#include <QFrame>

class QHBoxLayout;

namespace CommonUi {

/// A compact inset surface for related toolbar controls.
///
/// The panel supplies the shared horizontal insets, vertical alignment and
/// spacing used by short groups such as a slider with its label or values
/// separated by a hairline. It shares the dense control height. Add controls
/// through contentLayout(); addDivider() inserts a themed divider at the
/// current position.
class InsetPanel : public QFrame {
  Q_OBJECT
public:
  explicit InsetPanel(QWidget *parent = nullptr);

  QHBoxLayout *contentLayout() const { return m_contentLayout; }
  QFrame *addDivider();

private:
  QHBoxLayout *m_contentLayout = nullptr;
};

} // namespace CommonUi
