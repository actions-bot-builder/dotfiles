#include "main_window.hpp"

#include "audio_router.hpp"
#include "keyboard_widget.hpp"
#include "midi_listener.hpp"
#include "styles.hpp"

#include <common-qt/ui.h>

#include <common-qt/widgets.h>
#include <dotfiles-qt/update_notice.h>
#include <QAudioOutput>
#include <QEnterEvent>
#include <QFileInfo>
#include <QHoverEvent>
#include <QMediaPlayer>


namespace {
QString displayMidiKey(const QString &key) {
  const QStringList parts = key.split(QLatin1Char('_'));
  if (key.startsWith(QStringLiteral("CC_")) && parts.size() == 3)
    return QStringLiteral("Ch %1 | CC %2").arg(parts.at(1).toInt() + 1).arg(parts.at(2));
  if (parts.size() == 2)
    return QStringLiteral("Ch %1 | %2")
        .arg(parts.at(0).toInt() + 1)
        .arg(midiToNoteName(parts.at(1).toInt()));
  return key;
}

QPushButton *smallButton(const QString &text, QWidget *parent) {
  auto *button = new QPushButton(text, parent);
  button->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
  return button;
}
} // namespace

MainWindow::MainWindow(bool startServices, QString configPath, QWidget *parent,
                       QString geometryPath)
    : QMainWindow(parent), configPath_(std::move(configPath)),
      geometryPath_(std::move(geometryPath)), servicesEnabled_(startServices),
      audioReady_(!startServices) {
  setupUi();
  loading_ = true;
  loadConfig();
  applyConfig();
  loading_ = false;
  populateTable();
  DotfilesQt::UpdateNotice::attachTo(this, QStringLiteral("soundboard"));

  if (!servicesEnabled_) {
    routingBanner_->hide();
    return;
  }

  startMidiListening();
  router_ = new AudioRouter(this);
  router_->setDestination(config_.destinationSink);
  connect(router_, &AudioRouter::routingActive, this, [this](bool active) {
    audioReady_ = active;
    if (active) {
      routingBanner_->hide();
      statusLabel_->setText(
          QStringLiteral("Audio routing ready; output-device changes are monitored."));
    } else {
      setRoutingBanner(QStringLiteral("WARNING: Audio routing is unavailable. Playback is paused."),
                       QStringLiteral("@danger"));
    }
  });
  connect(router_, &AudioRouter::routingMessage, this, [this](const QString &message) {
    if (audioReady_)
      statusLabel_->setText(message);
    else
      setRoutingBanner(message, QStringLiteral("@orange"));
  });
  connect(router_, &AudioRouter::errorMessage, this, [this](const QString &message) {
    audioReady_ = false;
    setRoutingBanner(QStringLiteral("ROUTING ERROR: ") + message, QStringLiteral("@danger"));
  });
  router_->start();
}

MainWindow::~MainWindow() {
  shuttingDown_ = true;
  stopServices();
}

void MainWindow::setupUi() {
  setWindowTitle(QStringLiteral("MIDI Soundboard"));
  resize(1120, 860);
  undoStack_ = new QUndoStack(this);

  auto *central = new QWidget(this);
  setCentralWidget(central);
  auto *layout = new QVBoxLayout(central);
  layout->setContentsMargins(12, 12, 12, 10);
  layout->setSpacing(8);

  setupRoutingBanner(layout, central);
  setupDeviceRow(layout, central);
  setupModeRow(layout, central);
  setupProfileRow(layout, central);
  setupStatusAndKeyboard(layout, central);
  setupMappingTable(layout, central);
  setupBottomRow(layout, central);
  setupStatusBar();
  setupShortcuts();

  refreshMidiPorts();
}

/// The line above the controls: routing state, routing errors, and the
/// "starting audio" notice.
void MainWindow::setupRoutingBanner(QVBoxLayout *layout, QWidget *central) {
  routingBanner_ = new QLabel(QStringLiteral("Starting audio routing..."), central);
  routingBanner_->setAlignment(Qt::AlignCenter);
  layout->addWidget(routingBanner_);
  setRoutingBanner(routingBanner_->text(), QStringLiteral("@orange"));
}

/// MIDI input picker and the routing mode picker, wired here because nothing
/// outside this row needs the refresh button.
void MainWindow::setupDeviceRow(QVBoxLayout *layout, QWidget *central) {
  auto *deviceRow = new QHBoxLayout;
  deviceRow->addWidget(new QLabel(QStringLiteral("MIDI Input"), central));
  portCombo_ = new QComboBox(central);
  portCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  deviceRow->addWidget(portCombo_, 1);
  auto *refreshButton = smallButton(QStringLiteral("Refresh"), central);
  refreshButton->setIcon(style()->standardIcon(QStyle::SP_BrowserReload));
  deviceRow->addWidget(refreshButton);
  deviceRow->addSpacing(10);
  deviceRow->addWidget(new QLabel(QStringLiteral("Routing"), central));
  destinationCombo_ = new QComboBox(central);
  const QList<std::tuple<QString, QString, QString>> modes{
      {QStringLiteral("Soundboard Only (No Microphone)"),
       QStringLiteral("GAME_SOUNDBOARD_ONLY"),
       QStringLiteral("Soundboard to game/virtual input only; microphone muted.")},
      {QStringLiteral("Soundboard: Game + Discord | Voice: Discord"),
       QStringLiteral("GAME_SB_VOICE_DISCORD"),
       QStringLiteral("Soundboard to game and Discord; voice to Discord only.")},
      {QStringLiteral("Soundboard: Game | Voice: Discord"),
       QStringLiteral("GAME_SB_ONLY_VOICE_DISCORD"),
       QStringLiteral("Soundboard to the game only; voice to Discord only.")},
      {QStringLiteral("Soundboard + Voice: Discord"), QStringLiteral("DISCORD_ONLY"),
       QStringLiteral("No audio is sent to the in-game microphone.")},
      {QStringLiteral("Soundboard + Voice: Game"), QStringLiteral("GAME_ONLY"),
       QStringLiteral("Use in-game voice chat without Discord.")},
      {QStringLiteral("Soundboard + Voice: Both"), QStringLiteral("BOTH_FULL"),
       QStringLiteral("Soundboard and voice go to Discord and the game.")}};
  for (const auto &[label, value, tooltip] : modes) {
    destinationCombo_->addItem(label, value);
    destinationCombo_->setItemData(destinationCombo_->count() - 1, tooltip, Qt::ToolTipRole);
  }
  deviceRow->addWidget(destinationCombo_, 1);
  layout->addLayout(deviceRow);

  connect(refreshButton, &QPushButton::clicked, this, &MainWindow::refreshMidiPorts);
  connect(portCombo_, &QComboBox::currentIndexChanged, this, [this] {
    if (!loading_) {
      startMidiListening();
      saveConfig();
    }
  });
  connect(destinationCombo_, &QComboBox::currentIndexChanged, this,
          &MainWindow::onDestinationChanged);
}

/// Single-instance playback and the shortcut / MIDI learn buttons for the two
/// toggles.
void MainWindow::setupModeRow(QVBoxLayout *layout, QWidget *central) {
  auto *modeRow = new QHBoxLayout;
  singleInstanceCheck_ = new QCheckBox(QStringLiteral("Single instance playback"), central);
  modeRow->addWidget(singleInstanceCheck_);
  singleShortcutButton_ = smallButton(QStringLiteral("Playback Shortcut"), central);
  toggleMidiButton_ = smallButton(QStringLiteral("Bind MIDI Playback Toggle"), central);
  destinationShortcutButton_ = smallButton(QStringLiteral("Routing Shortcut"), central);
  destinationMidiButton_ = smallButton(QStringLiteral("Bind MIDI Routing Toggle"), central);
  modeRow->addWidget(singleShortcutButton_);
  modeRow->addWidget(toggleMidiButton_);
  modeRow->addWidget(destinationShortcutButton_);
  modeRow->addWidget(destinationMidiButton_);
  modeRow->addStretch();
  layout->addLayout(modeRow);

  connect(singleInstanceCheck_, &QCheckBox::toggled, this, [this] {
    if (!loading_)
      saveConfig();
    updatePlayingState();
  });
  connect(singleShortcutButton_, &QPushButton::clicked, this,
          [this] { assignComputerKey(QStringLiteral("single_instance")); });
  connect(destinationShortcutButton_, &QPushButton::clicked, this,
          [this] { assignComputerKey(QStringLiteral("destination")); });
  connect(toggleMidiButton_, &QPushButton::clicked, this, [this] {
    pendingLearnToggle_ = true;
    pendingLearnDestination_ = false;
    pendingLearnFile_.clear();
    statusLabel_->setText(QStringLiteral("Press a MIDI control for playback mode."));
  });
  connect(destinationMidiButton_, &QPushButton::clicked, this, [this] {
    pendingLearnDestination_ = true;
    pendingLearnToggle_ = false;
    pendingLearnFile_.clear();
    statusLabel_->setText(QStringLiteral("Press a MIDI control for routing mode."));
  });
}

/// The profile picker and the three profile actions.
void MainWindow::setupProfileRow(QVBoxLayout *layout, QWidget *central) {
  auto *profileRow = new QHBoxLayout;
  profileRow->addWidget(new QLabel(QStringLiteral("Profile"), central));
  profileCombo_ = new QComboBox(central);
  profileCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  profileRow->addWidget(profileCombo_, 1);
  profileShortcutButton_ = smallButton(QStringLiteral("Profile Shortcut"), central);
  auto *newProfileButton = smallButton(QStringLiteral("New Profile"), central);
  auto *deleteProfileButton = smallButton(QStringLiteral("Delete Profile"), central);
  deleteProfileButton->setObjectName(QStringLiteral("dangerAction"));
  CommonUi::setStyleVariant(deleteProfileButton, CommonUi::StyleVariant::Error);
  profileRow->addWidget(profileShortcutButton_);
  profileRow->addWidget(newProfileButton);
  profileRow->addWidget(deleteProfileButton);
  layout->addLayout(profileRow);

  connect(profileCombo_, &QComboBox::currentIndexChanged, this, &MainWindow::onProfileChanged);
  connect(newProfileButton, &QPushButton::clicked, this, &MainWindow::newProfile);
  connect(deleteProfileButton, &QPushButton::clicked, this, &MainWindow::deleteProfile);
  connect(profileShortcutButton_, &QPushButton::clicked, this,
          [this] { assignComputerKey(QStringLiteral("profile")); });
}

/// The one-line status message and the clickable keyboard map below it.
void MainWindow::setupStatusAndKeyboard(QVBoxLayout *layout, QWidget *central) {
  statusLabel_ = new QLabel(QStringLiteral("Ready"), central);
  CommonUi::setTextStyle(statusLabel_,
                         {CommonUi::ColorRole::Info, CommonUi::FontScale::Base, true});
  layout->addWidget(statusLabel_);

  keyboardMap_ = new KeyboardMapWidget(central);
  layout->addWidget(keyboardMap_);

  connect(keyboardMap_, &KeyboardMapWidget::keyClicked, this, &MainWindow::onMidiNoteReceived);
  connect(keyboardMap_, &KeyboardMapWidget::controlClicked, this,
          &MainWindow::onMidiControlReceived);
}

/// The mapping table, including the search bar above it and the two edits it
/// allows in place: the alias cell and the row context menu.
void MainWindow::setupMappingTable(QVBoxLayout *layout, QWidget *central) {
  searchBar_ = new CommonUi::SearchBar(central);
  searchBar_->setObjectName(QStringLiteral("mappingSearchBar"));
  searchBar_->setPlaceholderText(QStringLiteral("Search sounds..."));
  layout->addWidget(searchBar_);
  connect(searchBar_, &QLineEdit::textChanged, this, &MainWindow::filterTable);

  table_ = new QTableWidget(0, 4, central);
  table_->setObjectName(QStringLiteral("mappingTable"));
  table_->setHorizontalHeaderLabels({QStringLiteral("Audio File"), QStringLiteral("Volume"),
                                     QStringLiteral("Actions"), QStringLiteral("Alias")});
  table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
  table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
  table_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Interactive);
  table_->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
  table_->verticalHeader()->setMinimumSectionSize(30);
  table_->setWordWrap(false);
  table_->verticalHeader()->hide();
  table_->setAlternatingRowColors(true);
  table_->setContextMenuPolicy(Qt::CustomContextMenu);
  table_->setMouseTracking(true);
  table_->viewport()->setMouseTracking(true);
  table_->installEventFilter(this);
  table_->viewport()->installEventFilter(this);
  layout->addWidget(table_, 1);

  connect(table_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
    if (restoringUndo_ || loading_ || !item || item->column() != 3)
      return;
    const QString key = item->data(Qt::UserRole).toString();
    if (!mappings_.contains(key) || mappings_.value(key).alias == item->text())
      return;
    const QString alias = item->text();
    pushMappingChange(QStringLiteral("Change mapping alias"),
                      [this, key, alias] { mappings_[key].alias = alias; });
  });
  connect(table_, &QTableWidget::customContextMenuRequested, this, [this](const QPoint &position) {
    QTableWidgetItem *item = table_->itemAt(position);
    if (!item)
      return;
    const QString key = table_->item(item->row(), 0)->data(Qt::UserRole).toString();
    if (!mappings_.contains(key))
      return;
    QMenu menu(table_);
    QAction *copy = menu.addAction(QStringLiteral("Copy Full File Path"));
    QAction *remove = menu.addAction(QStringLiteral("Delete"));
    QAction *selected = menu.exec(table_->viewport()->mapToGlobal(position));
    if (selected == copy)
      QApplication::clipboard()->setText(mappings_.value(key).filePath);
    else if (selected == remove)
      removeMapping(key);
  });
}

/// The three row of buttons under the table: add a mapping, repair or restart
/// the audio service.
void MainWindow::setupBottomRow(QVBoxLayout *layout, QWidget *central) {
  auto *bottomRow = new QHBoxLayout;
  auto *addButton = smallButton(QStringLiteral("Add Sound Mapping"), central);
  addButton->setObjectName(QStringLiteral("primaryAction"));
  CommonUi::setStyleVariant(addButton, CommonUi::StyleVariant::Accent);
  addButton->setIcon(style()->standardIcon(QStyle::SP_DialogOpenButton));
  auto *repairButton = smallButton(QStringLiteral("Repair Audio"), central);
  auto *restartButton = smallButton(QStringLiteral("Restart Audio Services"), central);
  bottomRow->addWidget(addButton);
  bottomRow->addStretch();
  bottomRow->addWidget(repairButton);
  bottomRow->addWidget(restartButton);
  layout->addLayout(bottomRow);

  connect(addButton, &QPushButton::clicked, this, &MainWindow::addMapping);
  connect(repairButton, &QPushButton::clicked, this, &MainWindow::repairAudio);
  connect(restartButton, &QPushButton::clicked, this, &MainWindow::restartAudioServices);
}

void MainWindow::setupStatusBar() {
  statusBar()->setSizeGripEnabled(false);
  statusBar()->showMessage(QStringLiteral("Native Qt 6 / ALSA"));
}

/// The bindable playback, routing and profile toggles plus the fixed ones.
void MainWindow::setupShortcuts() {
  singleShortcut_ = new QShortcut(this);
  destinationShortcut_ = new QShortcut(this);
  profileShortcut_ = new QShortcut(this);
  connect(singleShortcut_, &QShortcut::activated, this, &MainWindow::toggleSingleInstance);
  connect(destinationShortcut_, &QShortcut::activated, this, &MainWindow::toggleDestination);
  connect(profileShortcut_, &QShortcut::activated, this, [this] { cycleProfile(); });
  auto *undoShortcut = new QShortcut(QKeySequence::Undo, this);
  auto *redoShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+Z")), this);
  auto *quitShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Q")), this);
  auto *escapeShortcut = new QShortcut(QKeySequence(QStringLiteral("Escape")), this);
  connect(undoShortcut, &QShortcut::activated, undoStack_, &QUndoStack::undo);
  connect(redoShortcut, &QShortcut::activated, undoStack_, &QUndoStack::redo);
  connect(quitShortcut, &QShortcut::activated, qApp, &QApplication::quit);
  connect(escapeShortcut, &QShortcut::activated, qApp, &QApplication::quit);
}

void MainWindow::loadConfig() {
  QString error;
  if (!ConfigStore::load(configPath_, config_, &error)) {
    config_ = AppConfig{};
    config_.lastDirectory = QDir::homePath();
    statusLabel_->setText(QStringLiteral("Could not load config: %1").arg(error));
  } else if (!error.isEmpty()) {
    statusLabel_->setText(QStringLiteral("Config migration was not saved: %1").arg(error));
  }

  const QByteArray legacyGeometry = config_.windowGeometry;
  QByteArray geometry;
  bool storedLocally = false;
  error.clear();
  if (GeometryStore::load(geometryPath_, config_.windowGeometry, geometry,
                          &storedLocally, &error)) {
    if (!geometry.isEmpty())
      config_.windowGeometry = geometry;
    if (!error.isEmpty())
      statusLabel_->setText(error);
    config_.geometryStoredLocally = storedLocally;
    if (storedLocally && !legacyGeometry.isEmpty() &&
        QFileInfo::exists(configPath_)) {
      QString cleanupError;
      if (!ConfigStore::save(configPath_, config_, &cleanupError))
        statusLabel_->setText(
            QStringLiteral("Could not remove migrated geometry from config: %1")
                .arg(cleanupError));
    }
  } else {
    statusLabel_->setText(
        QStringLiteral("Could not load local window geometry: %1").arg(error));
  }
  config_.geometryStoredLocally = storedLocally;
  loadCurrentProfile();
}

void MainWindow::applyConfig() {
  if (!config_.windowGeometry.isEmpty())
    restoreGeometry(config_.windowGeometry);
  singleInstanceCheck_->setChecked(config_.singleInstance);
  const int destinationIndex = destinationCombo_->findData(config_.destinationSink);
  destinationCombo_->setCurrentIndex(destinationIndex >= 0 ? destinationIndex : 0);
  updateProfileCombo();
  selectBestMidiPort(config_.selectedPort);
  updateBindingButtons();
  updateMidiBindingButtons();
}

void MainWindow::storeCurrentProfile() {
  config_.profiles[config_.activeProfile] = {mappings_, toggleMidiKey_, destinationMidiKey_};
}

void MainWindow::loadCurrentProfile() {
  if (!config_.profiles.contains(config_.activeProfile))
    config_.activeProfile = config_.profiles.firstKey();
  const Profile profile = config_.profiles.value(config_.activeProfile);
  mappings_ = profile.mappings;
  toggleMidiKey_ = profile.toggleMidiKey;
  destinationMidiKey_ = profile.destinationMidiKey;
  if (mappings_.contains(toggleMidiKey_))
    mappings_.remove(toggleMidiKey_);
}

void MainWindow::saveConfig() {
  if (loading_)
    return;
  storeCurrentProfile();
  config_.selectedPort = portCombo_->currentData().toString();
  config_.activeProfile =
      profileCombo_->currentText().isEmpty() ? config_.activeProfile : profileCombo_->currentText();
  QStringList errors;
  if (!isFullScreen()) {
    config_.windowGeometry = saveGeometry();
    QString geometryError;
    if (GeometryStore::save(geometryPath_, config_.windowGeometry, &geometryError)) {
      config_.geometryStoredLocally = true;
    } else {
      config_.geometryStoredLocally = false;
      errors.append(QStringLiteral("Could not save local window geometry: %1")
                        .arg(geometryError));
    }
  }
  config_.singleInstance = singleInstanceCheck_->isChecked();
  config_.destinationSink = destinationCombo_->currentData().toString();
  QString error;
  if (!ConfigStore::save(configPath_, config_, &error))
    errors.append(QStringLiteral("Could not save config: %1").arg(error));
  if (!errors.isEmpty())
    statusLabel_->setText(errors.join(QStringLiteral("; ")));
}

void MainWindow::updateProfileCombo() {
  const QSignalBlocker blocker(profileCombo_);
  profileCombo_->clear();
  for (auto it = config_.profiles.cbegin(); it != config_.profiles.cend(); ++it)
    profileCombo_->addItem(it.key());
  profileCombo_->setCurrentText(config_.activeProfile);
}

void MainWindow::onProfileChanged() {
  if (loading_ || profileCombo_->currentText().isEmpty() ||
      profileCombo_->currentText() == config_.activeProfile)
    return;
  stopAllPlayers();
  storeCurrentProfile();
  config_.activeProfile = profileCombo_->currentText();
  loadCurrentProfile();
  undoStack_->clear();
  populateTable();
  updateMidiBindingButtons();
  saveConfig();
  statusLabel_->setText(QStringLiteral("Switched to profile: %1").arg(config_.activeProfile));
}

void MainWindow::newProfile() {
  bool accepted = false;
  const QString name =
      QInputDialog::getText(this, QStringLiteral("New Profile"), QStringLiteral("Profile name:"),
                            QLineEdit::Normal, {}, &accepted)
          .trimmed();
  if (!accepted || name.isEmpty())
    return;
  if (config_.profiles.contains(name)) {
    statusLabel_->setText(QStringLiteral("Profile '%1' already exists.").arg(name));
    return;
  }
  stopAllPlayers();
  storeCurrentProfile();
  config_.profiles.insert(name, Profile{});
  config_.activeProfile = name;
  loadCurrentProfile();
  undoStack_->clear();
  updateProfileCombo();
  populateTable();
  updateMidiBindingButtons();
  saveConfig();
}

void MainWindow::deleteProfile() {
  if (config_.profiles.size() <= 1) {
    statusLabel_->setText(QStringLiteral("Cannot delete the last remaining profile."));
    return;
  }
  if (!CommonUi::askConfirmation(
          this, QStringLiteral("Delete Profile"),
          QStringLiteral("Delete profile '%1'?").arg(config_.activeProfile),
          QStringLiteral("Delete"), /*destructive=*/true))
    return;
  stopAllPlayers();
  config_.profiles.remove(config_.activeProfile);
  config_.activeProfile = config_.profiles.firstKey();
  loadCurrentProfile();
  undoStack_->clear();
  updateProfileCombo();
  populateTable();
  updateMidiBindingButtons();
  saveConfig();
}

void MainWindow::refreshMidiPorts() {
  const QString previous = portCombo_->currentData().toString();
  const QSignalBlocker blocker(portCombo_);
  portCombo_->clear();
  for (const MidiPortInfo &port : MidiListener::availablePorts())
    portCombo_->addItem(port.name, port.name);
  if (portCombo_->count() == 0) {
    portCombo_->addItem(QStringLiteral("No MIDI Devices Found"), QString{});
    statusLabel_->setText(QStringLiteral("Connect a MIDI controller and select Refresh."));
  } else {
    selectBestMidiPort(previous);
  }
}

void MainWindow::selectBestMidiPort(const QString &preferred) {
  if (portCombo_->count() == 0)
    return;
  if (!preferred.isEmpty()) {
    const int exact = portCombo_->findData(preferred);
    if (exact >= 0 && !preferred.contains(QStringLiteral("Midi Through"), Qt::CaseInsensitive)) {
      portCombo_->setCurrentIndex(exact);
      return;
    }
  }
  for (const QString &word :
       {QStringLiteral("Arturia"), QStringLiteral("MiniLab"), QStringLiteral("MIDI")}) {
    for (int index = 0; index < portCombo_->count(); ++index) {
      const QString name = portCombo_->itemText(index);
      if (name.contains(word, Qt::CaseInsensitive) &&
          !name.contains(QStringLiteral("Midi Through"), Qt::CaseInsensitive)) {
        portCombo_->setCurrentIndex(index);
        return;
      }
    }
  }
  for (int index = 0; index < portCombo_->count(); ++index) {
    if (!portCombo_->itemText(index).contains(QStringLiteral("Midi Through"),
                                              Qt::CaseInsensitive)) {
      portCombo_->setCurrentIndex(index);
      return;
    }
  }
}

void MainWindow::startMidiListening() {
  if (!servicesEnabled_)
    return;
  if (midiListener_) {
    midiListener_->stop();
    midiListener_->deleteLater();
    midiListener_ = nullptr;
  }
  const QString port = portCombo_->currentData().toString();
  if (port.isEmpty())
    return;
  midiListener_ = new MidiListener(port, this);
  connect(midiListener_, &MidiListener::noteReceived, this, &MainWindow::onMidiNoteReceived);
  connect(midiListener_, &MidiListener::controlReceived, this, &MainWindow::onMidiControlReceived);
  connect(midiListener_, &MidiListener::listenerError, this,
          [this](const QString &message) { statusLabel_->setText(message); });
  midiListener_->start();
  statusLabel_->setText(QStringLiteral("Listening on %1").arg(port));
}

void MainWindow::onDestinationChanged() {
  if (loading_)
    return;
  config_.destinationSink = destinationCombo_->currentData().toString();
  destinationCombo_->setToolTip(destinationCombo_->currentData(Qt::ToolTipRole).toString());
  if (router_)
    router_->setDestination(config_.destinationSink);
  saveConfig();
}

void MainWindow::toggleDestination() {
  destinationCombo_->setCurrentIndex((destinationCombo_->currentIndex() + 1) %
                                     destinationCombo_->count());
}

void MainWindow::toggleSingleInstance() {
  singleInstanceCheck_->toggle();
  statusLabel_->setText(singleInstanceCheck_->isChecked()
                            ? QStringLiteral("Playback mode: Single Instance")
                            : QStringLiteral("Playback mode: Multi-Overlap"));
}

void MainWindow::cycleProfile(int direction) {
  if (profileCombo_->count() <= 1) {
    statusLabel_->setText(QStringLiteral("Only one profile exists."));
    return;
  }
  const int next =
      (profileCombo_->currentIndex() + direction + profileCombo_->count()) % profileCombo_->count();
  profileCombo_->setCurrentIndex(next);
}

void MainWindow::onMidiControlReceived(int channel, int control, int value) {
  if (control == 28 || control == 114 || control == 118 || control == 115) {
    if (value == 0)
      return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - lastEncoderTimeMs_ < 200)
      return;
    lastEncoderTimeMs_ = now;
    cycleProfile((control == 28 || control == 114) && value < 64 ? -1 : 1);
    return;
  }
  const QString key = QStringLiteral("CC_%1_%2").arg(channel).arg(control);
  if (value == 0) {
    resetCcState(key);
    return;
  }
  if (ccActive_.value(key, false)) {
    refreshCcTimer(key);
    return;
  }
  ccActive_.insert(key, true);
  refreshCcTimer(key);
  handleMidiAction(key, channel, control, true);
}

void MainWindow::onMidiNoteReceived(int channel, int note) {
  handleMidiAction(QStringLiteral("%1_%2").arg(channel).arg(note), channel, note, false);
}

void MainWindow::refreshCcTimer(const QString &key) {
  QTimer *timer = ccTimers_.value(key);
  if (!timer) {
    timer = new QTimer(this);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, this, [this, key] { resetCcState(key); });
    ccTimers_.insert(key, timer);
  }
  timer->start(1000);
}

void MainWindow::resetCcState(const QString &key) {
  ccActive_.insert(key, false);
  if (QTimer *timer = ccTimers_.take(key))
    timer->deleteLater();
}

void MainWindow::handleMidiAction(const QString &key, int channel, int value, bool control) {
  const QString display = control ? QStringLiteral("CC %1").arg(value) : midiToNoteName(value);
  if (pendingLearnDestination_) {
    pendingLearnDestination_ = false;
    destinationMidiKey_ = key;
    updateMidiBindingButtons();
    saveConfig();
    statusLabel_->setText(
        QStringLiteral("Routing toggle assigned to Ch %1 | %2").arg(channel + 1).arg(display));
    return;
  }
  if (key == destinationMidiKey_) {
    toggleDestination();
    return;
  }
  if (pendingLearnToggle_) {
    pendingLearnToggle_ = false;
    const bool removed = mappings_.contains(key);
    pushMappingChange(QStringLiteral("Assign playback mode key"), [this, key] {
      mappings_.remove(key);
      toggleMidiKey_ = key;
    });
    statusLabel_->setText(
        QStringLiteral("Playback toggle assigned to Ch %1 | %2%3")
            .arg(channel + 1)
            .arg(display, removed ? QStringLiteral("; old mapping removed") : QString{}));
    return;
  }
  if (!pendingLearnFile_.isEmpty()) {
    if (key == toggleMidiKey_ || key == destinationMidiKey_) {
      statusLabel_->setText(QStringLiteral("That control is reserved for an action."));
      return;
    }
    const QString path = pendingLearnFile_;
    pushMappingChange(QStringLiteral("Bind sound to MIDI control"), [this, key, path] {
      int volume = 80;
      QString alias;
      for (auto it = mappings_.begin(); it != mappings_.end();) {
        if (it->filePath == path) {
          volume = it->volume;
          alias = it->alias;
          it = mappings_.erase(it);
        } else {
          ++it;
        }
      }
      int maxOrder = 0;
      for (const SoundMapping &mapping : mappings_)
        maxOrder = std::max(maxOrder, mapping.order);
      mappings_.insert(key, {path, volume, alias, maxOrder + 1});
    });
    pendingLearnFile_.clear();
    statusLabel_->setText(QStringLiteral("Mapped %1 to Ch %2 | %3")
                              .arg(QFileInfo(path).fileName())
                              .arg(channel + 1)
                              .arg(display));
    return;
  }
  if (key == toggleMidiKey_) {
    toggleSingleInstance();
    return;
  }
  if (mappings_.contains(key)) {
    const SoundMapping mapping = mappings_.value(key);
    playOrStop(mapping.filePath, mapping.volume, key);
  }
}

void MainWindow::addMapping() {
  const QString path = QFileDialog::getOpenFileName(
      this, QStringLiteral("Select Audio File"), config_.lastDirectory,
      QStringLiteral("Audio Files (*.mp3 *.wav *.ogg *.flac *.m4a *.aac *.opus)"));
  if (path.isEmpty())
    return;
  config_.lastDirectory = QFileInfo(path).absolutePath();
  pendingLearnToggle_ = false;
  pendingLearnDestination_ = false;
  pendingLearnFile_ = path;
  saveConfig();
  statusLabel_->setText(QStringLiteral("Press a MIDI key, pad, knob, or fader to bind %1")
                            .arg(QFileInfo(path).fileName()));
}

void MainWindow::learnExisting(const QString &path) {
  pendingLearnToggle_ = false;
  pendingLearnDestination_ = false;
  pendingLearnFile_ = path;
  statusLabel_->setText(
      QStringLiteral("Press a MIDI control to re-bind %1").arg(QFileInfo(path).fileName()));
}

void MainWindow::removeMapping(const QString &key) {
  if (!mappings_.contains(key))
    return;
  pushMappingChange(QStringLiteral("Delete sound mapping"), [this, key] { mappings_.remove(key); });
}

void MainWindow::setHoveredTableRow(int row) {
  if (!keyboardMap_)
    return;
  if (!table_ || row < 0 || row >= table_->rowCount() || table_->isRowHidden(row)) {
    keyboardMap_->setHoveredKey({});
    return;
  }
  const QTableWidgetItem *item = table_->item(row, 0);
  keyboardMap_->setHoveredKey(item ? item->data(Qt::UserRole).toString() : QString{});
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event) {
  const QEvent::Type type = event->type();
  if (type != QEvent::MouseMove && type != QEvent::HoverMove &&
      type != QEvent::Enter && type != QEvent::Leave &&
      type != QEvent::HoverLeave && type != QEvent::Hide) {
    return QMainWindow::eventFilter(watched, event);
  }
  if (shuttingDown_ || !table_ || !keyboardMap_)
    return QMainWindow::eventFilter(watched, event);
  QWidget *viewport = table_->viewport();
  if (!viewport)
    return QMainWindow::eventFilter(watched, event);

  if (watched == table_) {
    if (type == QEvent::Leave || type == QEvent::HoverLeave || type == QEvent::Hide)
      keyboardMap_->setHoveredKey({});
    return QMainWindow::eventFilter(watched, event);
  }
  if (watched == viewport) {
    if (type == QEvent::Leave || type == QEvent::HoverLeave || type == QEvent::Hide) {
      keyboardMap_->setHoveredKey({});
    } else if (type == QEvent::MouseMove) {
      setHoveredTableRow(
          table_->indexAt(static_cast<QMouseEvent *>(event)->position().toPoint()).row());
    } else if (type == QEvent::HoverMove) {
      setHoveredTableRow(
          table_->indexAt(static_cast<QHoverEvent *>(event)->position().toPoint()).row());
    } else if (type == QEvent::Enter) {
      setHoveredTableRow(
          table_->indexAt(static_cast<QEnterEvent *>(event)->position().toPoint()).row());
    }
    return QMainWindow::eventFilter(watched, event);
  }

  auto *widget = qobject_cast<QWidget *>(watched);
  if (widget && viewport->isAncestorOf(widget)) {
    // Only update on enter/move; leaving a child back to its cell container
    // or sibling is still inside the viewport, and viewport/table Leave clears.
    if (type == QEvent::MouseMove || type == QEvent::HoverMove || type == QEvent::Enter) {
      QPoint pos = widget->rect().center();
      if (type == QEvent::MouseMove)
        pos = static_cast<QMouseEvent *>(event)->position().toPoint();
      else if (type == QEvent::HoverMove)
        pos = static_cast<QHoverEvent *>(event)->position().toPoint();
      else if (type == QEvent::Enter)
        pos = static_cast<QEnterEvent *>(event)->position().toPoint();
      setHoveredTableRow(table_->indexAt(widget->mapTo(viewport, pos)).row());
    }
  }
  return QMainWindow::eventFilter(watched, event);
}

void MainWindow::filterTable() {
  const QString query = searchBar_ ? searchBar_->text() : QString{};
  const QStringList tokens = CommonUi::ModelUtils::searchTokens(query);
  const QString hovered = keyboardMap_ ? keyboardMap_->hoveredKey() : QString{};
  bool hoveredVisible = false;
  for (int row = 0; row < table_->rowCount(); ++row) {
    bool matches = tokens.isEmpty();
    if (!matches) {
      const QTableWidgetItem *fileItem = table_->item(row, 0);
      const QTableWidgetItem *aliasItem = table_->item(row, 3);
      const QString haystack =
          ((fileItem ? fileItem->text() : QString{}) + QLatin1Char(' ') +
           (fileItem ? fileItem->toolTip() : QString{}) + QLatin1Char(' ') +
           (aliasItem ? aliasItem->text() : QString{}))
              .toCaseFolded();
      matches = std::all_of(tokens.cbegin(), tokens.cend(),
                            [&haystack](const QString &token) {
                              return haystack.contains(token);
                            });
    }
    table_->setRowHidden(row, !matches);
    if (matches && !hovered.isEmpty()) {
      const QTableWidgetItem *fileItem = table_->item(row, 0);
      if (fileItem && fileItem->data(Qt::UserRole).toString() == hovered)
        hoveredVisible = true;
    }
  }
  if (keyboardMap_ && !hovered.isEmpty() && !hoveredVisible)
    keyboardMap_->setHoveredKey({});
}

void MainWindow::populateTable() {
  const QSignalBlocker blocker(table_);
  table_->setRowCount(0);
  QVector<QPair<QString, SoundMapping>> entries;
  entries.reserve(mappings_.size());
  for (auto it = mappings_.cbegin(); it != mappings_.cend(); ++it)
    entries.append({it.key(), it.value()});
  std::sort(entries.begin(), entries.end(), mappingLessThan);

  int actionsWidth = 0;
  for (const auto &[key, mapping] : entries) {
    const int row = table_->rowCount();
    table_->insertRow(row);
    auto *fileItem = new QTableWidgetItem(QFileInfo(mapping.filePath).fileName());
    fileItem->setData(Qt::UserRole, key);
    fileItem->setToolTip(mapping.filePath);
    fileItem->setFlags(fileItem->flags() & ~Qt::ItemIsEditable);
    table_->setItem(row, 0, fileItem);

    auto *volumeWidget = new QWidget(table_);
    auto *volumeLayout = new QHBoxLayout(volumeWidget);
    volumeLayout->setContentsMargins(4, 0, 4, 0);
    volumeLayout->setSpacing(4);
    auto *slider = new QSlider(Qt::Horizontal, volumeWidget);
    auto *valueLabel = new QLabel(QStringLiteral("%1%").arg(mapping.volume), volumeWidget);
    valueLabel->setMinimumWidth(38);
    slider->setRange(0, 100);
    slider->setValue(mapping.volume);
    volumeLayout->addWidget(slider);
    volumeLayout->addWidget(valueLabel);
    connect(slider, &QSlider::valueChanged, this, [this, key, valueLabel](int value) {
      valueLabel->setText(QStringLiteral("%1%").arg(value));
      if (mappings_.contains(key) && mappings_[key].volume != value) {
        mappings_[key].volume = value;
        saveConfig();
      }
    });
    for (QWidget *w : {volumeWidget, static_cast<QWidget *>(slider),
                       static_cast<QWidget *>(valueLabel)}) {
      w->setMouseTracking(true);
      w->installEventFilter(this);
    }
    table_->setCellWidget(row, 1, volumeWidget);

    auto *actions = new QWidget(table_);
    auto *actionLayout = new QHBoxLayout(actions);
    actionLayout->setContentsMargins(4, 1, 4, 1);
    actionLayout->setSpacing(4);
    auto *play = smallButton(QStringLiteral("Play"), actions);
    auto *bind = smallButton(QStringLiteral("Bind"), actions);
    actions->ensurePolished();
    play->ensurePolished();
    bind->ensurePolished();
    const int playHintWidth = play->sizeHint().width();
    play->setText(QStringLiteral("Stop"));
    const int stopHintWidth = play->sizeHint().width();
    play->setText(QStringLiteral("Play"));
    play->setMinimumWidth(std::max(playHintWidth, stopHintWidth));
    bind->setMinimumWidth(bind->sizeHint().width());
    play->setProperty("mappingKey", key);
    connect(play, &QPushButton::clicked, this, [this, key] {
      if (mappings_.contains(key)) {
        const auto mapping = mappings_.value(key);
        playOrStop(mapping.filePath, mapping.volume, key);
      }
    });
    connect(bind, &QPushButton::clicked, this, [this, key] {
      if (mappings_.contains(key))
        learnExisting(mappings_.value(key).filePath);
    });
    actionLayout->addWidget(play);
    actionLayout->addWidget(bind);
    for (QWidget *w : {actions, static_cast<QWidget *>(play),
                       static_cast<QWidget *>(bind)}) {
      w->setMouseTracking(true);
      w->installEventFilter(this);
    }
    table_->setCellWidget(row, 2, actions);

    const QMargins margins = actionLayout->contentsMargins();
    const int rowActionsWidth = play->minimumWidth() + bind->minimumWidth() +
                                actionLayout->spacing() + margins.left() + margins.right();
    actionsWidth = std::max(actionsWidth, rowActionsWidth);

    auto *alias = new QTableWidgetItem(mapping.alias);
    alias->setData(Qt::UserRole, key);
    table_->setItem(row, 3, alias);
  }
  if (auto *header = table_->horizontalHeader()) {
    const int headerWidth = header->sectionSizeHint(2);
    header->resizeSection(2, std::max(headerWidth, actionsWidth));
  }
  filterTable();
  updateKeyboardMap();
  updatePlayingState();
}

void MainWindow::updateKeyboardMap() {
  keyboardMap_->setMappings(mappings_, toggleMidiKey_, destinationMidiKey_, config_.activeProfile);
}

void MainWindow::updatePlayingState() {
  QSet<QString> playing;
  for (auto it = activePlayers_.cbegin(); it != activePlayers_.cend(); ++it) {
    if (!it.value().isEmpty())
      playing.insert(it.key());
  }
  keyboardMap_->setPlaying(playing);
  for (int row = 0; row < table_->rowCount(); ++row) {
    const QString key = table_->item(row, 0)->data(Qt::UserRole).toString();
    if (auto *actions = table_->cellWidget(row, 2)) {
      if (auto *button = qobject_cast<QPushButton *>(actions->layout()->itemAt(0)->widget()))
        button->setText(playing.contains(key) && singleInstanceCheck_->isChecked()
                            ? QStringLiteral("Stop")
                            : QStringLiteral("Play"));
    }
  }
}

void MainWindow::playOrStop(const QString &path, int volume, const QString &key) {
  const bool playing = activePlayers_.contains(key) && !activePlayers_.value(key).isEmpty();
  if (singleInstanceCheck_->isChecked()) {
    stopAllPlayers();
    if (!playing)
      playSound(path, volume, key);
  } else if (playing) {
    const auto players = activePlayers_.value(key);
    for (const QPointer<QMediaPlayer> &player : players) {
      if (player)
        player->stop();
    }
  } else {
    playSound(path, volume, key);
  }
}

void MainWindow::playSound(const QString &path, int volume, const QString &key) {
  if (!audioReady_) {
    statusLabel_->setText(QStringLiteral("Audio is still initialising; try again shortly."));
    return;
  }
  if (!QFileInfo::exists(path)) {
    statusLabel_->setText(QStringLiteral("File not found: %1").arg(QFileInfo(path).fileName()));
    return;
  }
  if (singleInstanceCheck_->isChecked())
    stopAllPlayers();

  auto *player = new QMediaPlayer(this);
  auto *output = new QAudioOutput(player);
  player->setAudioOutput(output);
  output->setVolume(std::pow(std::clamp(volume, 0, 100) / 100.0, 2.0));
  player->setSource(QUrl::fromLocalFile(path));
  activePlayers_[key].append(player);
  connect(player, &QMediaPlayer::playbackStateChanged, this,
          [this, key, player](QMediaPlayer::PlaybackState state) {
            if (state == QMediaPlayer::StoppedState)
              cleanupPlayer(key, player);
          });
  connect(player, &QMediaPlayer::mediaStatusChanged, this,
          [this, key, player](QMediaPlayer::MediaStatus status) {
            if (status == QMediaPlayer::EndOfMedia || status == QMediaPlayer::InvalidMedia)
              cleanupPlayer(key, player);
          });
  connect(player, &QMediaPlayer::errorOccurred, this,
          [this, key, player](QMediaPlayer::Error, const QString &error) {
            statusLabel_->setText(QStringLiteral("Playback error: %1").arg(error));
            cleanupPlayer(key, player);
          });
  player->play();
  updatePlayingState();
}

void MainWindow::cleanupPlayer(const QString &key, QMediaPlayer *player) {
  auto found = activePlayers_.find(key);
  if (found == activePlayers_.end())
    return;
  found->removeAll(player);
  if (found->isEmpty())
    activePlayers_.erase(found);
  player->deleteLater();
  updatePlayingState();
}

void MainWindow::stopAllPlayers() {
  const auto players = activePlayers_;
  activePlayers_.clear();
  for (const auto &list : players) {
    for (const QPointer<QMediaPlayer> &player : list) {
      if (player) {
        player->stop();
        player->deleteLater();
      }
    }
  }
  updatePlayingState();
}

void MainWindow::repairAudio() {
  statusLabel_->setText(QStringLiteral("Repairing audio setup..."));
  AudioRouter::ensureAudioEnvironment();
  if (router_) {
    const QString error = router_->ensureAllRoutes();
    statusLabel_->setText(error.isEmpty() ? QStringLiteral("Audio routes repaired.")
                                          : QStringLiteral("Repair warning: %1").arg(error));
  }
}

void MainWindow::restartAudioServices() {
  statusLabel_->setText(QStringLiteral("Restarting audio services..."));
  const int exitCode = QProcess::execute(
      QStringLiteral("systemctl"),
      {QStringLiteral("--user"), QStringLiteral("restart"), QStringLiteral("pipewire.service"),
       QStringLiteral("pipewire-pulse.service"), QStringLiteral("wireplumber.service"),
       QStringLiteral("easyeffects.service")});
  if (exitCode == 0) {
    AudioRouter::ensureAudioEnvironment();
    statusLabel_->setText(QStringLiteral("Audio services restarted."));
  } else {
    statusLabel_->setText(QStringLiteral("Audio service restart failed (%1).").arg(exitCode));
  }
}

void MainWindow::setRoutingBanner(const QString &text, const QString &colour) {
  routingBanner_->setText(text);
  const QColor fill(colour);
  if (fill.isValid()) {
    CommonUi::setInstanceColors(routingBanner_, fill, QColor(),
                                CommonUi::contrastTextColor(fill));
    CommonUi::setInstanceRadius(routingBanner_,
                                CommonUi::currentThemeConfig().cornerRadiusPx);
  }
  routingBanner_->setContentsMargins(9, 9, 9, 9);
  CommonUi::setTextStyle(routingBanner_,
                         {CommonUi::ColorRole::TextOnAccent, CommonUi::FontScale::Base, true});
  routingBanner_->show();
}

void MainWindow::assignComputerKey(const QString &target) {
  pendingComputerTarget_ = target;
  pendingLearnFile_.clear();
  pendingLearnToggle_ = false;
  pendingLearnDestination_ = false;
  statusLabel_->setText(QStringLiteral("Press a keyboard shortcut for %1.").arg(target));
}

void MainWindow::keyPressEvent(QKeyEvent *event) {
  if (pendingComputerTarget_.isEmpty()) {
    QMainWindow::keyPressEvent(event);
    return;
  }
  if (event->key() == Qt::Key_Control || event->key() == Qt::Key_Shift ||
      event->key() == Qt::Key_Alt || event->key() == Qt::Key_Meta)
    return;
  const QString sequence = QKeySequence(event->keyCombination()).toString();
  const QString target = pendingComputerTarget_;
  pendingComputerTarget_.clear();
  setKeyboardBinding(target, sequence);
}

void MainWindow::setKeyboardBinding(const QString &target, const QString &sequence) {
  if (target == QStringLiteral("single_instance"))
    config_.singleInstanceKey = sequence;
  else if (target == QStringLiteral("destination"))
    config_.destinationKey = sequence;
  else if (target == QStringLiteral("profile"))
    config_.profileKey = sequence;
  updateBindingButtons();
  saveConfig();
}

void MainWindow::updateBindingButtons() {
  singleShortcut_->setKey(QKeySequence(config_.singleInstanceKey));
  destinationShortcut_->setKey(QKeySequence(config_.destinationKey));
  profileShortcut_->setKey(QKeySequence(config_.profileKey));
  singleShortcutButton_->setText(
      config_.singleInstanceKey.isEmpty()
          ? QStringLiteral("Playback Shortcut")
          : QStringLiteral("Playback: %1").arg(config_.singleInstanceKey));
  destinationShortcutButton_->setText(
      config_.destinationKey.isEmpty() ? QStringLiteral("Routing Shortcut")
                                       : QStringLiteral("Routing: %1").arg(config_.destinationKey));
  profileShortcutButton_->setText(config_.profileKey.isEmpty()
                                      ? QStringLiteral("Profile Shortcut")
                                      : QStringLiteral("Profile: %1").arg(config_.profileKey));
}

void MainWindow::updateMidiBindingButtons() {
  toggleMidiButton_->setText(
      toggleMidiKey_.isEmpty()
          ? QStringLiteral("Bind MIDI Playback Toggle")
          : QStringLiteral("Playback: %1").arg(displayMidiKey(toggleMidiKey_)));
  destinationMidiButton_->setText(
      destinationMidiKey_.isEmpty()
          ? QStringLiteral("Bind MIDI Routing Toggle")
          : QStringLiteral("Routing: %1").arg(displayMidiKey(destinationMidiKey_)));
  updateKeyboardMap();
}

MappingSnapshot MainWindow::snapshot() const {
  return {mappings_, toggleMidiKey_};
}

void MainWindow::restoreSnapshot(const MappingSnapshot &state) {
  restoringUndo_ = true;
  mappings_ = state.mappings;
  toggleMidiKey_ = state.toggleMidiKey;
  populateTable();
  updateMidiBindingButtons();
  saveConfig();
  restoringUndo_ = false;
}

void MainWindow::pushMappingChange(const QString &text, const std::function<void()> &mutation) {
  if (restoringUndo_) {
    mutation();
    return;
  }
  const MappingSnapshot before = snapshot();
  mutation();
  const MappingSnapshot after = snapshot();
  if (before == after)
    return;
  restoreSnapshot(before);
  undoStack_->push(new CommonUi::SnapshotUndoCommand<MappingSnapshot>(
      before, after, [this](const MappingSnapshot &state) { restoreSnapshot(state); }, text, {}, true));
}

void MainWindow::stopServices() {
  stopAllPlayers();
  if (midiListener_) {
    midiListener_->stop();
    midiListener_ = nullptr;
  }
  if (router_) {
    router_->stop();
    router_ = nullptr;
  }
}

void MainWindow::closeEvent(QCloseEvent *event) {
  saveConfig();
  stopServices();
  event->accept();
}

void MainWindow::setProfilesForTest(const QMap<QString, Profile> &profiles,
                                    const QString &activeProfile) {
  config_.profiles = profiles;
  config_.activeProfile = activeProfile;
  loadCurrentProfile();
  updateProfileCombo();
  populateTable();
}

void MainWindow::setPendingLearnFileForTest(const QString &path) {
  pendingLearnFile_ = path;
}

bool MainWindow::ccActiveForTest(const QString &key) const {
  return ccActive_.value(key, false);
}

QString MainWindow::activeProfileForTest() const {
  return config_.activeProfile;
}

const QMap<QString, SoundMapping> &MainWindow::mappingsForTest() const {
  return mappings_;
}

QString MainWindow::routingDestinationForTest() const {
  return destinationCombo_->currentData().toString();
}
