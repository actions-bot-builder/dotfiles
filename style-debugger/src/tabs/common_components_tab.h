#pragma once

#include <QWidget>

// Tab showcasing common shared UI components.

namespace CommonUi {
template <typename T> class AutoSaveBuffer;
class MasterDetailView;
class PathCompleter;
class ResizableTextEdit;
class TagChipEditor;
} // namespace CommonUi

class QLabel;
class QLineEdit;

class CommonComponentsTab : public QWidget {
  Q_OBJECT
public:
  explicit CommonComponentsTab(QWidget *parent = nullptr);

signals:
  void statusMessage(const QString &message, bool isError = false);

private:
  void setupUi();

  CommonUi::MasterDetailView *m_masterDetailView = nullptr;
  CommonUi::TagChipEditor *m_suggestionTagEditor = nullptr;
  CommonUi::TagChipEditor *m_customTagEditor = nullptr;
  CommonUi::TagChipEditor *m_readOnlyTagEditor = nullptr;
  CommonUi::ResizableTextEdit *m_resizableTextEdit = nullptr;
  QLineEdit *m_pathInput = nullptr;
  CommonUi::PathCompleter *m_pathCompleter = nullptr;
  CommonUi::AutoSaveBuffer<QString> *m_autoSaveBuffer = nullptr;
  QLabel *m_autoSaveStatusLabel = nullptr;
};
