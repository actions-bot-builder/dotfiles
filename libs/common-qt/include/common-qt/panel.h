#pragma once

#include <QFrame>

class QVBoxLayout;

namespace CommonUi {

/// A general content panel: the shared dark recessed surface with an inset
/// shadow, wrapping a single-column layout for list panes, editors and other
/// content surfaces. For compact rows of related toolbar controls, use
/// InsetPanel instead.
class Panel : public QFrame {
  Q_OBJECT
public:
  explicit Panel(QWidget *parent = nullptr);

  /// The panel's content layout, with zero outer margins. Callers add their
  /// content widget and choose any internal spacing or padding.
  QVBoxLayout *contentLayout() const { return m_contentLayout; }

private:
  QVBoxLayout *m_contentLayout = nullptr;
};

} // namespace CommonUi
