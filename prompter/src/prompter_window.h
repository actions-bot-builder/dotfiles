#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QMainWindow>
#include <QString>
#include <memory>

class QCloseEvent;
class QProcess;
class QTemporaryDir;
class QTimer;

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
  ~PrompterWindow() override;

  void processClipboardText(const QString &text);

private:
  void addRepositoryTab(const QString &directory);
  void openRepository();
  void closeTab(int index);
  void persistTabs();
  void startClipboardListener();
  void startWaylandClipboardWatcher();
  void readClipboardWatcherOutput();
  void onClipboardDataChanged();
  void ignoreClipboardHash(const QByteArray &sha256);

  CommonUi::TabWidget *tabs_ = nullptr;
  QProcess *clipboardWatcher_ = nullptr;
  QTimer *clipboardRestartTimer_ = nullptr;
  std::unique_ptr<QTemporaryDir> clipboardTempDir_;
  QByteArray clipboardWatchBuffer_;
  QByteArray lastClipboardHash_;
  QByteArray lastSelfCopiedHash_;
  QElapsedTimer clipboardDedupClock_;
  bool closing_ = false;
};
} // namespace Prompter
