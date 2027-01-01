#pragma once

#include "soundboard_core.hpp"

#include <QHash>
#include <QMainWindow>
#include <QPointer>
#include <QSet>

#include <functional>

// Midi Soundboard main window and mapping snapshot.

namespace CommonUi {
class SearchBar;
}

class AudioRouter;
class KeyboardMapWidget;
class MidiListener;
class QCheckBox;
class QCloseEvent;
class QComboBox;
class QLabel;
class QMediaPlayer;
class QPushButton;
class QShortcut;
class QTableWidget;
class QTableWidgetItem;
class QUndoStack;
class QVBoxLayout;

struct MappingSnapshot {
    QMap<QString, SoundMapping> mappings;
    QString toggleMidiKey;

    bool operator==(const MappingSnapshot &) const = default;
};

class MainWindow final : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(bool startServices = true,
                        QString configPath = ConfigStore::defaultPath(),
                        QWidget *parent = nullptr,
                        QString geometryPath = GeometryStore::defaultPath());
    ~MainWindow() override;

    void setProfilesForTest(const QMap<QString, Profile> &profiles,
                            const QString &activeProfile);
    void setPendingLearnFileForTest(const QString &path);
    bool ccActiveForTest(const QString &key) const;
    QString activeProfileForTest() const;
    const QMap<QString, SoundMapping> &mappingsForTest() const;
    QString routingDestinationForTest() const;

public slots:
    void onMidiNoteReceived(int channel, int note);
    void onMidiControlReceived(int channel, int control, int value = 0);
    void toggleSingleInstance();
    void toggleDestination();
    void cycleProfile(int direction = 1);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    friend class MappingCommand;

    void setupUi();
    /// setupUi() in the order the window is stacked, so a change to one row of
    /// controls touches one function.
    void setupRoutingBanner(QVBoxLayout *layout, QWidget *central);
    void setupDeviceRow(QVBoxLayout *layout, QWidget *central);
    void setupModeRow(QVBoxLayout *layout, QWidget *central);
    void setupProfileRow(QVBoxLayout *layout, QWidget *central);
    void setupStatusAndKeyboard(QVBoxLayout *layout, QWidget *central);
    void setupMappingTable(QVBoxLayout *layout, QWidget *central);
    void setupBottomRow(QVBoxLayout *layout, QWidget *central);
    void setupStatusBar();
    void setupShortcuts();
    void loadConfig();
    void saveConfig();
    void applyConfig();
    void storeCurrentProfile();
    void loadCurrentProfile();
    void updateProfileCombo();
    void setHoveredTableRow(int row);
    void filterTable();
    void populateTable();
    void updateKeyboardMap();
    void updatePlayingState();
    void refreshMidiPorts();
    void selectBestMidiPort(const QString &preferred = {});
    void startMidiListening();
    void stopServices();
    void onProfileChanged();
    void newProfile();
    void deleteProfile();
    void onDestinationChanged();
    void addMapping();
    void removeMapping(const QString &key);
    void learnExisting(const QString &path);
    void handleMidiAction(const QString &key, int channel, int value, bool control);
    void resetCcState(const QString &key);
    void refreshCcTimer(const QString &key);
    void playOrStop(const QString &path, int volume, const QString &key);
    void playSound(const QString &path, int volume, const QString &key);
    void stopAllPlayers();
    void cleanupPlayer(const QString &key, QMediaPlayer *player);
    void repairAudio();
    void restartAudioServices();
    void setRoutingBanner(const QString &text, const QString &colour);
    void assignComputerKey(const QString &target);
    void setKeyboardBinding(const QString &target, const QString &sequence);
    void updateBindingButtons();
    void updateMidiBindingButtons();
    MappingSnapshot snapshot() const;
    void restoreSnapshot(const MappingSnapshot &state);
    void pushMappingChange(const QString &text, const std::function<void()> &mutation);

    QString configPath_;
    QString geometryPath_;
    AppConfig config_;
    QMap<QString, SoundMapping> mappings_;
    QString toggleMidiKey_;
    QString destinationMidiKey_;
    bool servicesEnabled_ = true;
    bool loading_ = false;
    bool restoringUndo_ = false;
    bool audioReady_ = false;
    bool shuttingDown_ = false;

    QString pendingLearnFile_;
    bool pendingLearnToggle_ = false;
    bool pendingLearnDestination_ = false;
    QString pendingComputerTarget_;
    QHash<QString, bool> ccActive_;
    QHash<QString, QTimer *> ccTimers_;
    qint64 lastEncoderTimeMs_ = 0;

    QHash<QString, QList<QPointer<QMediaPlayer>>> activePlayers_;
    MidiListener *midiListener_ = nullptr;
    AudioRouter *router_ = nullptr;
    QUndoStack *undoStack_ = nullptr;

    QLabel *routingBanner_ = nullptr;
    QLabel *statusLabel_ = nullptr;
    QComboBox *portCombo_ = nullptr;
    QComboBox *destinationCombo_ = nullptr;
    QComboBox *profileCombo_ = nullptr;
    QCheckBox *singleInstanceCheck_ = nullptr;
    QPushButton *singleShortcutButton_ = nullptr;
    QPushButton *destinationShortcutButton_ = nullptr;
    QPushButton *profileShortcutButton_ = nullptr;
    QPushButton *toggleMidiButton_ = nullptr;
    QPushButton *destinationMidiButton_ = nullptr;
    KeyboardMapWidget *keyboardMap_ = nullptr;
    CommonUi::SearchBar *searchBar_ = nullptr;
    QTableWidget *table_ = nullptr;
    QShortcut *singleShortcut_ = nullptr;
    QShortcut *destinationShortcut_ = nullptr;
    QShortcut *profileShortcut_ = nullptr;
};