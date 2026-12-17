#include "mainwindow.h"
#include <common-qt/ui.h>
#include <dotfiles-qt/update_notice.h>
#include "layoutdef.h"
#include "parser.h"
#include "styles.h"

#include <common-qt/widgets.h>

MainWindow::MainWindow(QString configPath, QWidget *parent)
    : QWidget(parent), m_configPath(std::move(configPath)) {
  loadConfig();
  setupUi();

  if (QScreen *screen = QGuiApplication::screenAt(QCursor::pos())) {
    const QRect available = screen->availableGeometry();
    move(available.center() - rect().center());
  }

  if (m_config.layers.contains("base")) {
    const Layer baseLayer = m_config.layers.value("base");
    if (!baseLayer.keys.isEmpty()) {
      m_inspector->inspectKey(&baseLayer.keys.first(), "base");
    }
  }

  if (!m_loadError.isEmpty()) {
    showStatus(m_loadError);
  }
  DotfilesQt::UpdateNotice::attachTo(this, QStringLiteral("kanata-viewer"));
}

MainWindow::~MainWindow() = default;

bool MainWindow::loadConfig() {
  KanataParser parser(m_configPath);
  KanataConfig parsed = parser.parse();
  const QString error = parser.error();
  if (!error.isEmpty()) {
    // Keep the config already on screen: a failed reload (file deleted,
    // half-written, bad path) must not blank the keyboard or the layers.
    m_loadError = error;
    return false;
  }
  m_config = std::move(parsed);
  m_loadError.clear();
  return true;
}

void MainWindow::showStatus(const QString &message) {
  m_statusBar->showMessage(message);
}

void MainWindow::setupUi() {
  setWindowTitle("Kanata Layout Viewer - Keychron V8 Max (Spanish Layout)");
  resize(1440, 860);

  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(10, 10, 10, 10);
  rootLayout->setSpacing(8);

  // Top Control Bar
  auto *controlBar = new QHBoxLayout();
  controlBar->setSpacing(10);

  auto *layerLabel = new QLabel("Layer:", this);
  CommonUi::setTextStyle(layerLabel,
                         {CommonUi::ColorRole::Accent, CommonUi::FontScale::Base, true});
  controlBar->addWidget(layerLabel);

  m_layerSelector = new QComboBox(this);
  for (auto it = m_config.layers.cbegin(); it != m_config.layers.cend(); ++it) {
    m_layerSelector->addItem(it.key());
  }
  connect(m_layerSelector, &QComboBox::currentTextChanged, this, &MainWindow::onLayerChanged);
  controlBar->addWidget(m_layerSelector);

  controlBar->addSpacing(14);

  auto *searchLabel = new QLabel("Search:", this);
  CommonUi::setTextStyle(searchLabel,
                         {CommonUi::ColorRole::Accent, CommonUi::FontScale::Base, true});
  controlBar->addWidget(searchLabel);

  m_searchBox = new QLineEdit(this);
  m_searchBox->setPlaceholderText("Filter key, action, alias, or comment… (Ctrl+F)");
  connect(m_searchBox, &QLineEdit::textChanged, this, &MainWindow::onSearchChanged);
  controlBar->addWidget(m_searchBox, 1);

  m_reloadBtn = new QPushButton("Reload Config", this);
  m_reloadBtn->setIcon(CommonUi::Icons::refresh());
  connect(m_reloadBtn, &QPushButton::clicked, this, &MainWindow::reloadConfig);
  controlBar->addWidget(m_reloadBtn);

  rootLayout->addLayout(controlBar);

  // Splitter: Keyboard Canvas on Left, Inspector on Right
  auto *splitter = new CommonUi::GripSplitter(Qt::Horizontal, this);

  m_scrollArea = new QScrollArea(this);
  m_scrollArea->setWidgetResizable(true);

  m_keyboardView = new KeyboardViewWidget(&m_config, m_scrollArea);
  connect(m_keyboardView, &KeyboardViewWidget::keyClicked, this, &MainWindow::onKeyClicked);
  connect(m_keyboardView, &KeyboardViewWidget::keyHovered, this, &MainWindow::onKeyHovered);
  m_scrollArea->setWidget(m_keyboardView);
  splitter->addWidget(m_scrollArea);

  m_inspector = new InspectorWidget(this);
  m_inspector->setConfig(&m_config);
  splitter->addWidget(m_inspector);

  splitter->setSizes({1020, 420});
  rootLayout->addWidget(splitter, 1);

  m_statusBar = new QStatusBar(this);
  m_statusBar->setSizeGripEnabled(false);
  if (m_loadError.isEmpty()) {
    showStatus(QStringLiteral("Loaded config: %1").arg(m_configPath));
  }
  rootLayout->addWidget(m_statusBar);

  // Ctrl+C is deliberately left alone: quitting on the copy shortcut was a
  // trap, and the keyboard view has nothing to copy.
  new QShortcut(QKeySequence("Escape"), this, &QApplication::quit);
  new QShortcut(QKeySequence("Ctrl+Q"), this, &QApplication::quit);
  new QShortcut(QKeySequence("Ctrl+F"), this, [this]() {
    m_searchBox->setFocus();
    m_searchBox->selectAll();
  });
}

void MainWindow::activateExisting() {
  show();
  raise();
  activateWindow();
  m_searchBox->setFocus();
  m_searchBox->selectAll();
}

void MainWindow::onLayerChanged(const QString &layerName) {
  if (layerName.isEmpty()) {
    return;
  }
  m_keyboardView->setLayer(layerName);
  m_statusBar->showMessage(QStringLiteral("Active Layer: %1").arg(layerName));
}

void MainWindow::onSearchChanged(const QString &text) {
  m_keyboardView->filterKeys(text);
}

void MainWindow::onKeyClicked(const KeyDefinition &keyDef) {
  const QString currentLayer = m_layerSelector->currentText();
  m_inspector->inspectKey(&keyDef, currentLayer);
}

void MainWindow::onKeyHovered(const KeyDefinition &keyDef) {
  const QString currentLayer = m_layerSelector->currentText();
  const ActionPresentation pres = getActionPresentation(keyDef, currentLayer, &m_config);
  if (pres.isTrans) {
    m_statusBar->showMessage(
        QStringLiteral("[%1] Key: %2 → Transparent").arg(currentLayer, keyDef.srcName.toUpper()));
  } else if (pres.isNoop) {
    m_statusBar->showMessage(
        QStringLiteral("[%1] Key: %2 → Disabled").arg(currentLayer, keyDef.srcName.toUpper()));
  } else if (pres.isPassthrough) {
    m_statusBar->showMessage(QStringLiteral("[%1] Key: %2 (Native keypress)")
                                 .arg(currentLayer, keyDef.srcName.toUpper()));
  } else {
    m_statusBar->showMessage(
        QStringLiteral("[%1] Key: %2 → %3 (%4)")
            .arg(currentLayer, keyDef.srcName.toUpper(), pres.friendlyLabel, keyDef.actionRaw));
  }
}

void MainWindow::reloadConfig() {
  const QString currentLayer = m_layerSelector->currentText();
  if (!loadConfig()) {
    showStatus(QStringLiteral("Reload failed: %1").arg(m_loadError));
    return;
  }
  m_keyboardView->setConfig(&m_config);
  m_inspector->setConfig(&m_config);

  m_layerSelector->blockSignals(true);
  m_layerSelector->clear();
  for (auto it = m_config.layers.cbegin(); it != m_config.layers.cend(); ++it) {
    m_layerSelector->addItem(it.key());
  }
  const int idx = m_layerSelector->findText(currentLayer);
  if (idx >= 0) {
    m_layerSelector->setCurrentIndex(idx);
  }
  m_layerSelector->blockSignals(false);

  const QString targetLayer = m_layerSelector->currentText().isEmpty()
                                  ? QStringLiteral("base")
                                  : m_layerSelector->currentText();
  m_keyboardView->setLayer(targetLayer);
  showStatus(QStringLiteral("Reloaded config: %1 (%2 layers)")
                 .arg(m_configPath)
                 .arg(m_config.layers.size()));
}
