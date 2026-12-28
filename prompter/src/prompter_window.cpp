// Prompter's repository tabs and their persisted open order.
#include "prompter_window.h"

#include "main_window.h"

#include <common-qt/json_store.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>

#include "main_window_internal.h"

#include <QApplication>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QProcess>
#include <QStandardPaths>
#include <QTabBar>
#include <QTemporaryDir>
#include <QTimer>

namespace Prompter {
namespace {
constexpr qint64 kMaxClipboardJsonBytes = 2 * 1024 * 1024;

QStringList storedRepositories() {
  QStringList paths;
  for (const QJsonValue &value : CommonUi::JsonStore::readArray(
           CommonUi::JsonStore::cachePath(QStringLiteral("prompter"),
                                          QStringLiteral("open_repositories.json")))) {
    if (value.isString() && QFileInfo(value.toString()).isDir() &&
        !paths.contains(value.toString())) {
      paths.append(value.toString());
    }
  }
  return paths;
}
} // namespace

PrompterWindow::PrompterWindow(const QString &initialDirectory, QWidget *parent)
    : QMainWindow(parent) {
  setWindowTitle(QStringLiteral("LLM Patch Prompter"));
  resize(1280, 900);
  auto *central = new QWidget(this);
  auto *layout = new QVBoxLayout(central);
  layout->setContentsMargins(6, 6, 6, 6);
  layout->setSpacing(0);

  tabs_ = new CommonUi::TabWidget(central);
  tabs_->setObjectName(QStringLiteral("repositoryTabs"));
  tabs_->tabBar()->setObjectName(QStringLiteral("repositoryTabBar"));
  tabs_->setMovable(true);
  tabs_->setCloseButtonsVisible(true);
  tabs_->setAddTabButtonVisible(true);
  layout->addWidget(tabs_);
  setCentralWidget(central);
  connect(tabs_, &CommonUi::TabWidget::addTabRequested, this, &PrompterWindow::openRepository);
  connect(tabs_, &QTabWidget::tabCloseRequested, this, &PrompterWindow::closeTab);
  connect(tabs_->tabBar(), &QTabBar::tabMoved, this, &PrompterWindow::persistTabs);
  connect(tabs_, &QTabWidget::currentChanged, this, &PrompterWindow::persistTabs);

  for (const QString &directory : storedRepositories()) {
    addRepositoryTab(directory);
  }
  if (!initialDirectory.trimmed().isEmpty()) {
    addRepositoryTab(initialDirectory);
  } else if (tabs_->count() == 0) {
    addRepositoryTab(QDir::currentPath());
  }
  persistTabs();
  startClipboardListener();
}

PrompterWindow::~PrompterWindow() {
  closing_ = true;
  if (clipboardRestartTimer_) {
    clipboardRestartTimer_->stop();
  }
  if (clipboardWatcher_) {
    clipboardWatcher_->disconnect(this);
    if (clipboardWatcher_->state() != QProcess::NotRunning) {
      clipboardWatcher_->terminate();
      if (!clipboardWatcher_->waitForFinished(500)) {
        clipboardWatcher_->kill();
        clipboardWatcher_->waitForFinished(500);
      }
    }
  }
}

void PrompterWindow::startClipboardListener() {
  if (qEnvironmentVariableIsSet("PROMPTER_DISABLE_AUTO_CLIPBOARD")) {
    return;
  }
  if (const QClipboard *clipboard = QApplication::clipboard()) {
    connect(clipboard, &QClipboard::dataChanged, this,
            &PrompterWindow::onClipboardDataChanged);
  }
  if (QGuiApplication::platformName() != QStringLiteral("offscreen")) {
    startWaylandClipboardWatcher();
  }
}

void PrompterWindow::startWaylandClipboardWatcher() {
  if (closing_) {
    return;
  }
  const QString wlPaste = QStandardPaths::findExecutable(QStringLiteral("wl-paste"));
  if (wlPaste.isEmpty()) {
    return;
  }
  if (!clipboardTempDir_) {
    clipboardTempDir_ = std::make_unique<QTemporaryDir>();
  }
  if (!clipboardTempDir_->isValid()) {
    return;
  }
  if (!clipboardRestartTimer_) {
    clipboardRestartTimer_ = new QTimer(this);
    clipboardRestartTimer_->setSingleShot(true);
    clipboardRestartTimer_->setInterval(5000);
    connect(clipboardRestartTimer_, &QTimer::timeout, this,
            &PrompterWindow::startWaylandClipboardWatcher);
  }
  if (!clipboardWatcher_) {
    clipboardWatcher_ = new QProcess(this);
    clipboardWatcher_->setProcessChannelMode(QProcess::SeparateChannels);
    connect(clipboardWatcher_, &QProcess::readyReadStandardOutput, this,
            &PrompterWindow::readClipboardWatcherOutput);
    connect(clipboardWatcher_, &QProcess::finished, this,
            [this](int, QProcess::ExitStatus) {
              if (!closing_ && clipboardRestartTimer_) {
                clipboardRestartTimer_->start();
              }
            });
  }
  if (clipboardWatcher_->state() != QProcess::NotRunning) {
    return;
  }
  clipboardWatchBuffer_.clear();
  // Use wl-paste --watch (same Wayland data-control mechanism as cliphist.service)
  // so clipboard updates are observed even while Prompter is unfocused.
  clipboardWatcher_->start(
      wlPaste,
      {QStringLiteral("--type"), QStringLiteral("text"),
       QStringLiteral("--watch"), QStringLiteral("sh"), QStringLiteral("-c"),
       QStringLiteral("f=$(mktemp \"$1/clip.XXXXXX\") || exit 0; "
                      "head -c 2097153 >\"$f\" || { rm -f \"$f\"; exit 0; }; "
                      "printf '%s\\n' \"$f\""),
       QStringLiteral("prompter-clip-watch"), clipboardTempDir_->path()});
}

void PrompterWindow::readClipboardWatcherOutput() {
  if (!clipboardWatcher_ || !clipboardTempDir_ || !clipboardTempDir_->isValid()) {
    return;
  }
  clipboardWatchBuffer_ += clipboardWatcher_->readAllStandardOutput();
  const QString root = QDir::cleanPath(clipboardTempDir_->path());
  while (true) {
    const qsizetype newline = clipboardWatchBuffer_.indexOf('\n');
    if (newline < 0) {
      break;
    }
    const QByteArray line = clipboardWatchBuffer_.left(newline).trimmed();
    clipboardWatchBuffer_.remove(0, newline + 1);
    if (line.isEmpty()) {
      continue;
    }
    const QString cleaned = QDir::cleanPath(QString::fromLocal8Bit(line));
    if (!cleaned.startsWith(root + QLatin1Char('/'))) {
      continue;
    }
    QFile file(cleaned);
    QByteArray payload;
    bool withinLimit = false;
    if (file.open(QIODevice::ReadOnly)) {
      withinLimit = file.size() <= kMaxClipboardJsonBytes;
      if (withinLimit) {
        payload = file.readAll();
      }
      file.close();
    }
    QFile::remove(cleaned);
    if (withinLimit && !payload.isEmpty()) {
      processClipboardText(QString::fromUtf8(payload));
    }
  }
}

void PrompterWindow::onClipboardDataChanged() {
  if (const QClipboard *clipboard = QApplication::clipboard()) {
    processClipboardText(clipboard->text(QClipboard::Clipboard));
  }
}

void PrompterWindow::ignoreClipboardHash(const QByteArray &sha256) {
  lastSelfCopiedHash_ = sha256;
}

void PrompterWindow::processClipboardText(const QString &text) {
  if (text.isEmpty() || text.toUtf8().size() > kMaxClipboardJsonBytes) {
    return;
  }
  const QByteArray hash =
      QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256);
  if (!lastSelfCopiedHash_.isEmpty() && hash == lastSelfCopiedHash_) {
    return;
  }
  if (hash == lastClipboardHash_ && clipboardDedupClock_.isValid() &&
      clipboardDedupClock_.elapsed() < 1000) {
    return;
  }
  lastClipboardHash_ = hash;
  clipboardDedupClock_.restart();

  QJsonObject plan;
  if (!isValidContextRequestPayload(text, &plan)) {
    return;
  }
  auto *view = qobject_cast<MainWindow *>(tabs_->currentWidget());
  if (!view) {
    return;
  }
  view->runAutoContextRequest(plan, view->repositoryPath());
}

void PrompterWindow::addRepositoryTab(const QString &directory) {
  const QFileInfo info(directory);
  if (!info.isDir()) {
    return;
  }
  const QString path = info.canonicalFilePath().isEmpty() ? info.absoluteFilePath()
                                                         : info.canonicalFilePath();
  for (int index = 0; index < tabs_->count(); ++index) {
    auto *view = qobject_cast<MainWindow *>(tabs_->widget(index));
    if (view && QFileInfo(view->repositoryPath()).canonicalFilePath() == path) {
      tabs_->setCurrentIndex(index);
      return;
    }
  }
  auto *view = new MainWindow(path, tabs_);
  view->setProperty("repositoryPath", path);
  connect(view, &MainWindow::clipboardPayloadWritten, this,
          &PrompterWindow::ignoreClipboardHash);
  const int index = tabs_->addTab(view, info.fileName().isEmpty() ? path : info.fileName());
  tabs_->setTabToolTip(index, QDir::toNativeSeparators(path));
  connect(view, &MainWindow::repositoryPathChanged, this, [this, view](const QString &updated) {
    const QFileInfo updatedInfo(updated);
    if (!updatedInfo.isDir()) {
      return;
    }
    const QString canonical = updatedInfo.canonicalFilePath().isEmpty()
                                  ? updatedInfo.absoluteFilePath()
                                  : updatedInfo.canonicalFilePath();
    const int tabIndex = tabs_->indexOf(view);
    if (tabIndex < 0) {
      return;
    }
    view->setProperty("repositoryPath", canonical);
    const QString label = updatedInfo.fileName().isEmpty() ? canonical : updatedInfo.fileName();
    tabs_->setTabText(tabIndex, label);
    tabs_->setTabToolTip(tabIndex, QDir::toNativeSeparators(canonical));
    persistTabs();
  });
  tabs_->setCurrentIndex(index);
  persistTabs();
}

void PrompterWindow::openRepository() {
  const QString selected = QFileDialog::getExistingDirectory(
      this, QStringLiteral("Open repository"), QDir::currentPath());
  if (!selected.isEmpty()) {
    addRepositoryTab(selected);
  }
}

void PrompterWindow::closeTab(int index) {
  if (index < 0 || index >= tabs_->count()) {
    return;
  }
  QWidget *tab = tabs_->widget(index);
  tabs_->removeTab(index);
  tab->deleteLater();
  if (tabs_->count() == 0) {
    close();
  }
  persistTabs();
}

void PrompterWindow::persistTabs() {
  QStringList paths;
  for (int index = 0; index < tabs_->count(); ++index) {
    if (QWidget *tab = tabs_->widget(index)) {
      const QString path = tab->property("repositoryPath").toString();
      if (!path.isEmpty() && !paths.contains(path)) {
        paths.append(path);
      }
    }
  }
  CommonUi::JsonStore::writeArray(
      CommonUi::JsonStore::cachePath(QStringLiteral("prompter"),
                                     QStringLiteral("open_repositories.json")),
      QJsonArray::fromStringList(paths));
}
} // namespace Prompter
