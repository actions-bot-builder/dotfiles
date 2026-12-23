#pragma once

#include <QMainWindow>
#include <QString>

class QCloseEvent;

namespace CommonUi {
class TabWidget;
}

namespace Prompter {
/// One Prompter window with a separate patch workspace per repository tab.
class PrompterWindow : public QMainWindow {
  Q_OBJECT
public:
  explicit PrompterWindow(const QString &initialDirectory = QString(),
                          QWidget *parent = nullptr);

private:
  void addRepositoryTab(const QString &directory);
  void openRepository();
  void closeTab(int index);
  void persistTabs();

  CommonUi::TabWidget *tabs_ = nullptr;
};
} // namespace Prompter
