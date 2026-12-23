#pragma once

#include "audio_effects.h"
#include "equalizer_presets.h"

#include <QFrame>
#include <QList>

class QComboBox;
class QHBoxLayout;
class QLabel;
class QPushButton;
class QSlider;

namespace CommonUi {

class BadgeButton;
class EqualizerCurveWidget;

/// Shared 10-band equalizer deck: preset menu, preamp slider, interactive
/// frequency curve graph, optional live tempo/pitch popovers and download
/// action, plus support for extra header widgets on the right. Owns no
/// persisted state; callers keep AudioEffects so closing/destroying the deck
/// preserves settings.
class EqualizerPanel : public QFrame {
  Q_OBJECT

public:
  struct Options {
    bool showTempo = true;
    bool showPitch = true;
    bool showDownload = true;
    /// Config scope for the user's presets. Empty means the running
    /// application's name (EqualizerPresets::defaultAppId()).
    QString presetScope;
  };

  explicit EqualizerPanel(const AudioEffects &initial, QWidget *parent = nullptr);
  EqualizerPanel(const AudioEffects &initial, const Options &options,
                 QWidget *parent = nullptr);

  AudioEffects effects() const { return m_effects; }
  void setEffects(const AudioEffects &effects);
  const Options &options() const { return m_options; }

  /// Appends an extra button or widget to the right side of the header row.
  void addHeaderWidget(QWidget *widget);
  QHBoxLayout *headerLayout() const { return m_headerLayout; }

signals:
  void effectsChanged(const AudioEffects &effects);
  void downloadRequested();

private:
  void buildUi();
  void reloadPresets(const QString &selectName = QString());
  void applyPreset(int index);
  void reset();
  void saveAs();
  void showTempoPopover();
  void showPitchPopover();
  void syncSliders();
  void updateGainLabels();
  void updateSaveState();
  void updateLiveButtons();
  int matchingPresetIndex() const;
  EqualizerPreset presetFromControls() const;

  AudioEffects m_effects;
  Options m_options;
  QList<EqualizerPreset> m_presets;

  QHBoxLayout *m_headerLayout = nullptr;
  QComboBox *m_presetCombo = nullptr;
  QPushButton *m_saveAsBtn = nullptr;
  BadgeButton *m_tempoBtn = nullptr;
  BadgeButton *m_pitchBtn = nullptr;
  QPushButton *m_downloadBtn = nullptr;
  QSlider *m_preampSlider = nullptr;
  EqualizerCurveWidget *m_curveGraph = nullptr;
  QList<QLabel *> m_gainLabels;
};

} // namespace CommonUi
