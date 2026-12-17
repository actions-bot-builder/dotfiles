#include "theme_editor_window.h"
#include <common-qt/ui.h>


#include <common-qt/widgets.h>
#include <common-qt/window_chrome.h>
#include <QColor>
#include <QDoubleSpinBox>

#include <algorithm>

namespace {

/// One undoable step of the editor. Consecutive changes to the same control
/// within a short window merge, so holding a spin-box arrow is one undo step
/// instead of forty.
class ThemeChangeCommand : public QUndoCommand {
public:
  ThemeChangeCommand(ThemeEditorWindow *window, CommonUi::ThemeConfig before,
                     CommonUi::ThemeConfig after, const QString &text, int mergeKey)
      : QUndoCommand(text), m_window(window), m_before(std::move(before)),
        m_after(std::move(after)), m_mergeKey(mergeKey) {
    m_stamp.start();
  }

  void undo() override {
    if (m_window) {
      m_window->applyConfig(m_before);
    }
  }

  void redo() override {
    // The caller has already applied the after-state when pushing; the first
    // redo() from QUndoStack::push() must not repeat it.
    if (m_firstRedo) {
      m_firstRedo = false;
      return;
    }
    if (m_window) {
      m_window->applyConfig(m_after);
    }
  }

  int id() const override { return 1; }

  bool mergeWith(const QUndoCommand *other) override {
    const auto *next = static_cast<const ThemeChangeCommand *>(other);
    if (!next || m_mergeKey < 0 || next->m_mergeKey != m_mergeKey || m_stamp.elapsed() > 1200) {
      return false;
    }
    m_after = next->m_after;
    m_stamp.restart();
    return true;
  }

private:
  QPointer<ThemeEditorWindow> m_window;
  CommonUi::ThemeConfig m_before;
  CommonUi::ThemeConfig m_after;
  int m_mergeKey;
  QElapsedTimer m_stamp;
  bool m_firstRedo = true;
};

/// A small painted value: the colour itself with readable ink, or the scalar
/// value for a metric setting.
QWidget *valueChip(const QString &text, const QColor &color, QWidget *parent) {
  auto *chip = new QLabel(text, parent);
  chip->setAlignment(Qt::AlignCenter);
  chip->setMinimumWidth(90);
  chip->setContentsMargins(CommonUi::Spacing::Sm, 3, CommonUi::Spacing::Sm, 3);
  CommonUi::setTextStyle(chip, {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Xs, true});
  if (color.isValid()) {
    CommonUi::setInstanceColors(chip, color, CommonUi::themeColor(CommonUi::ColorRole::Border),
                                CommonUi::contrastTextColor(color));
    CommonUi::setInstanceRadius(chip, std::max(0, CommonUi::currentThemeConfig().cornerRadiusPx - 2));
  }
  return chip;
}

/// The confirmation shown by "Save theme": exactly the settings that would
/// change, with their before and after values.
class ThemeDiffDialog : public QDialog {
public:
  ThemeDiffDialog(const QVector<CommonUi::ThemeConfigChange> &changes, QWidget *parent)
      : QDialog(parent) {
    setObjectName(QStringLiteral("themeDiffDialog"));
    setWindowTitle(QStringLiteral("Save theme"));
    resize(620, 560);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(12, 12, 12, 12);
    root->setSpacing(10);

    auto *intro = new QLabel(
        QStringLiteral("These settings differ from %1:").arg(CommonUi::themeConfigPath()), this);
    intro->setWordWrap(true);
    intro->setTextInteractionFlags(Qt::TextSelectableByMouse);
    root->addWidget(intro);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    auto *content = new QWidget(scroll);
    auto *grid = new QGridLayout(content);
    grid->setContentsMargins(2, 2, 2, 2);
    grid->setHorizontalSpacing(10);
    grid->setVerticalSpacing(6);

    auto *headerLabel = new QLabel(QStringLiteral("Setting"), content);
    CommonUi::setStyleVariant(headerLabel, CommonUi::StyleVariant::Section);
    grid->addWidget(headerLabel, 0, 0);
    auto *beforeHeader = new QLabel(QStringLiteral("Before"), content);
    CommonUi::setStyleVariant(beforeHeader, CommonUi::StyleVariant::Section);
    grid->addWidget(beforeHeader, 0, 1);
    auto *afterHeader = new QLabel(QStringLiteral("After"), content);
    CommonUi::setStyleVariant(afterHeader, CommonUi::StyleVariant::Section);
    grid->addWidget(afterHeader, 0, 2);

    int row = 1;
    for (const CommonUi::ThemeConfigChange &change : changes) {
      grid->addWidget(new QLabel(change.label, content), row, 0);
      grid->addWidget(valueChip(change.before, change.beforeColor, content), row, 1);
      grid->addWidget(valueChip(change.after, change.afterColor, content), row, 2);
      ++row;
    }
    grid->setColumnStretch(0, 1);
    scroll->setWidget(content);
    root->addWidget(scroll, 1);

    auto *buttons = new QHBoxLayout();
    buttons->addStretch(1);
    auto *cancelButton = new QPushButton(QStringLiteral("Cancel"), this);
    cancelButton->setObjectName(QStringLiteral("themeDiffCancel"));
    auto *cancel = new QShortcut(QKeySequence::Cancel, this);
    connect(cancel, &QShortcut::activated, this, &QDialog::reject);
    auto *confirmButton = new QPushButton(QStringLiteral("Save theme"), this);
    confirmButton->setObjectName(QStringLiteral("themeDiffConfirm"));
    confirmButton->setDefault(true);
    CommonUi::setStyleVariant(confirmButton, CommonUi::StyleVariant::Success);
    connect(confirmButton, &QPushButton::clicked, this, &QDialog::accept);
    connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
    buttons->addWidget(cancelButton);
    buttons->addWidget(confirmButton);
    root->addLayout(buttons);
  }
};

} // namespace

ThemeEditorWindow::ThemeEditorWindow(QWidget *parent) : QWidget(parent) {
  // A separate top-level window, not a modal dialog: the main window stays
  // focusable and interactive while the theme is edited.
  setWindowFlag(Qt::Window, true);
  CommonUi::enableThemedWindowChrome(this);
  setAttribute(Qt::WA_DeleteOnClose, false);
  setWindowTitle(QStringLiteral("Theme editor"));

  m_undoStack = new QUndoStack(this);
  m_undoStack->setUndoLimit(200);

  setupUi();

  auto *undo = new QShortcut(QKeySequence::Undo, this);
  undo->setContext(Qt::WindowShortcut);
  connect(undo, &QShortcut::activated, this, [this]() {
    if (m_undoStack->canUndo()) {
      m_undoStack->undo();
      emit statusMessage(QStringLiteral("Undo: %1").arg(m_undoStack->redoText()));
    }
  });
  auto *redo = new QShortcut(QKeySequence::Redo, this);
  redo->setContext(Qt::WindowShortcut);
  connect(redo, &QShortcut::activated, this, [this]() {
    if (m_undoStack->canRedo()) {
      m_undoStack->redo();
      emit statusMessage(QStringLiteral("Redo: %1").arg(m_undoStack->undoText()));
    }
  });

  m_updatingUi = true;
  refreshRows(CommonUi::currentThemeConfig());
  m_updatingUi = false;
  updateDirtyState();
}

ThemeEditorWindow::~ThemeEditorWindow() = default;

void ThemeEditorWindow::setupUi() {
  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(12, 12, 12, 12);
  root->setSpacing(10);

  auto *title = new QLabel(QStringLiteral("Common UI theme"), this);
  CommonUi::setStyleVariant(title, CommonUi::StyleVariant::Title);
  root->addWidget(title);

  auto *intro =
      new QLabel(QStringLiteral("Shared by every app: %1\nEvery change is previewed instantly. "
                                "The theme file is only written when you save.")
                     .arg(CommonUi::themeConfigPath()),
                 this);
  CommonUi::setStyleVariant(intro, CommonUi::StyleVariant::Hint);
  intro->setWordWrap(true);
  intro->setTextInteractionFlags(Qt::TextSelectableByMouse);
  root->addWidget(intro);

  m_dirtyLabel = new QLabel(this);
  m_dirtyLabel->setObjectName(QStringLiteral("themeDirtyLabel"));
  root->addWidget(m_dirtyLabel);

  auto *metricsRow = new QHBoxLayout();
  metricsRow->setSpacing(10);

  m_fontSize = new QSpinBox(this);
  m_fontSize->setObjectName(QStringLiteral("themeBaseFont"));
  m_fontSize->setRange(9, 24);
  m_fontSize->setSuffix(QStringLiteral(" px"));
  metricsRow->addWidget(
      new CommonUi::FormField(QStringLiteral("Base font size:"), m_fontSize, this));

  m_hintIndent = new QSpinBox(this);
  m_hintIndent->setObjectName(QStringLiteral("themeHintIndent"));
  m_hintIndent->setRange(0, 40);
  m_hintIndent->setSuffix(QStringLiteral(" px"));
  metricsRow->addWidget(
      new CommonUi::FormField(QStringLiteral("Help text indent:"), m_hintIndent, this));

  m_cornerRadius = new QSpinBox(this);
  m_cornerRadius->setObjectName(QStringLiteral("themeCornerRadius"));
  m_cornerRadius->setRange(0, 24);
  m_cornerRadius->setSuffix(QStringLiteral(" px"));
  m_cornerRadius->setToolTip(
      QStringLiteral("Corner radius shared by inputs, buttons, lists and menus"));
  metricsRow->addWidget(
      new CommonUi::FormField(QStringLiteral("Corner radius:"), m_cornerRadius, this));

  auto *secondMetricsRow = new QHBoxLayout();
  secondMetricsRow->setSpacing(10);

  m_controlHeight = new QSpinBox(this);
  m_controlHeight->setObjectName(QStringLiteral("themeControlHeight"));
  m_controlHeight->setRange(16, 48);
  m_controlHeight->setSuffix(QStringLiteral(" px"));
  m_controlHeight->setToolTip(QStringLiteral("Height of compact controls and SmallButton"));
  secondMetricsRow->addWidget(
      new CommonUi::FormField(QStringLiteral("Control height:"), m_controlHeight, this));

  m_tableRowHeight = new QSpinBox(this);
  m_tableRowHeight->setObjectName(QStringLiteral("themeTableRowHeight"));
  m_tableRowHeight->setRange(0, 64);
  m_tableRowHeight->setSuffix(QStringLiteral(" px"));
  m_tableRowHeight->setSpecialValueText(QStringLiteral("automatic"));
  m_tableRowHeight->setToolTip(
      QStringLiteral("Fixed table row height; automatic follows the font"));
  secondMetricsRow->addWidget(
      new CommonUi::FormField(QStringLiteral("Table row height:"), m_tableRowHeight, this));

  m_codeFontSize = new QSpinBox(this);
  m_codeFontSize->setObjectName(QStringLiteral("themeCodeFontSize"));
  m_codeFontSize->setRange(9, 32);
  m_codeFontSize->setSuffix(QStringLiteral(" px"));
  m_codeFontSize->setToolTip(QStringLiteral("Code font size in editors, diffs and code previews"));
  secondMetricsRow->addWidget(
      new CommonUi::FormField(QStringLiteral("Code font size:"), m_codeFontSize, this));

  root->addLayout(metricsRow);
  root->addLayout(secondMetricsRow);

  auto *scroll = new QScrollArea(this);
  scroll->setWidgetResizable(true);
  auto *scrollContent = new QWidget(scroll);
  auto *scrollLayout = new QVBoxLayout(scrollContent);
  scrollLayout->setContentsMargins(0, 0, 0, 0);
  scrollLayout->setSpacing(12);

  auto *colorsTitle = new QLabel(QStringLiteral("Colours"), scrollContent);
  CommonUi::setStyleVariant(colorsTitle, CommonUi::StyleVariant::Section);
  scrollLayout->addWidget(colorsTitle);

  auto *colorsGroup = new QWidget(scrollContent);
  auto *grid = new QGridLayout(colorsGroup);
  grid->setContentsMargins(0, 0, 0, 0);
  grid->setHorizontalSpacing(10);
  grid->setVerticalSpacing(4);

  const QStringList tokens = CommonUi::themeColorTokenNames();
  for (int i = 0; i < tokens.size(); ++i) {
    const QString token = tokens.at(i);

    auto *label = new QLabel(CommonUi::themeColorTokenLabel(token), colorsGroup);
    grid->addWidget(label, i, 0);

    auto *swatch = new CommonUi::ColorSwatchButton(colorsGroup);
    swatch->setObjectName(QStringLiteral("themeSwatch_%1").arg(token));
    swatch->setMinimumWidth(120);
    swatch->setShowColorText(true);
    swatch->setPickerTitle(
        QStringLiteral("Choose %1").arg(CommonUi::themeColorTokenLabel(token)));
    grid->addWidget(swatch, i, 1);

    connect(swatch, &CommonUi::ColorSwatchButton::colorChanged, this,
            [this, token](const QColor &color) {
              for (ColorRow &row : m_rows) {
                if (row.token == token) {
                  row.color = color;
                  previewFromUi(
                      QStringLiteral("Change %1").arg(CommonUi::themeColorTokenLabel(token)));
                  return;
                }
              }
            });

    m_rows.append(ColorRow{token, QColor(), swatch});
  }
  scrollLayout->addWidget(colorsGroup);

  auto *scoreHeaderRow = new QHBoxLayout();
  scoreHeaderRow->setContentsMargins(0, 0, 0, 0);
  auto *scoreTitle = new QLabel(QStringLiteral("Score colours"), scrollContent);
  CommonUi::setStyleVariant(scoreTitle, CommonUi::StyleVariant::Section);
  scoreHeaderRow->addWidget(scoreTitle);
  scoreHeaderRow->addStretch(1);
  auto *addScoreButton =
      new CommonUi::SmallButton(QStringLiteral("+ Add threshold"), scrollContent);
  addScoreButton->setObjectName(QStringLiteral("themeAddScoreColor"));
  CommonUi::setStyleVariant(addScoreButton, CommonUi::StyleVariant::DashedAdd);
  connect(addScoreButton, &QPushButton::clicked, this, &ThemeEditorWindow::addNewScoreRow);
  scoreHeaderRow->addWidget(addScoreButton);
  scrollLayout->addLayout(scoreHeaderRow);

  auto *scoreContainer = new QWidget(scrollContent);
  m_scoreRowsLayout = new QVBoxLayout(scoreContainer);
  m_scoreRowsLayout->setContentsMargins(0, 0, 0, 0);
  m_scoreRowsLayout->setSpacing(4);
  scrollLayout->addWidget(scoreContainer);
  scrollLayout->addStretch(1);

  scroll->setWidget(scrollContent);
  root->addWidget(scroll, 1);

  auto *buttons = new QHBoxLayout();
  m_saveButton = new QPushButton(QStringLiteral("Save theme…"), this);
  m_saveButton->setObjectName(QStringLiteral("themeSaveButton"));
  CommonUi::setStyleVariant(m_saveButton, CommonUi::StyleVariant::Success);
  auto *reloadButton = new QPushButton(QStringLiteral("Reload from File"), this);
  CommonUi::setStyleVariant(reloadButton, CommonUi::StyleVariant::Muted);
  auto *resetButton = new QPushButton(QStringLiteral("Reset to Defaults"), this);
  CommonUi::setStyleVariant(resetButton, CommonUi::StyleVariant::Danger);
  auto *undoButton = new CommonUi::SmallButton(QStringLiteral("Undo"), this);
  undoButton->setEnabled(false);
  auto *redoButton = new CommonUi::SmallButton(QStringLiteral("Redo"), this);
  redoButton->setEnabled(false);

  buttons->addWidget(m_saveButton);
  buttons->addWidget(reloadButton);
  buttons->addWidget(resetButton);
  buttons->addSpacing(12);
  buttons->addWidget(undoButton);
  buttons->addWidget(redoButton);
  buttons->addStretch(1);
  root->addLayout(buttons);

  connect(m_saveButton, &QPushButton::clicked, this, &ThemeEditorWindow::saveToFile);
  connect(reloadButton, &QPushButton::clicked, this, &ThemeEditorWindow::reloadFromFile);
  connect(resetButton, &QPushButton::clicked, this, &ThemeEditorWindow::resetToDefaults);
  connect(undoButton, &QPushButton::clicked, m_undoStack, &QUndoStack::undo);
  connect(redoButton, &QPushButton::clicked, m_undoStack, &QUndoStack::redo);
  connect(m_undoStack, &QUndoStack::canUndoChanged, undoButton, &QPushButton::setEnabled);
  connect(m_undoStack, &QUndoStack::canRedoChanged, redoButton, &QPushButton::setEnabled);

  // Every edit previews immediately; none of them touch the file.
  connect(m_fontSize, &QSpinBox::valueChanged, this,
          [this](int) { previewFromUi(QStringLiteral("Base font size"), 100); });
  connect(m_hintIndent, &QSpinBox::valueChanged, this,
          [this](int) { previewFromUi(QStringLiteral("Help text indent"), 101); });
  connect(m_cornerRadius, &QSpinBox::valueChanged, this,
          [this](int) { previewFromUi(QStringLiteral("Corner radius"), 102); });
  connect(m_controlHeight, &QSpinBox::valueChanged, this,
          [this](int) { previewFromUi(QStringLiteral("Control height"), 103); });
  connect(m_tableRowHeight, &QSpinBox::valueChanged, this,
          [this](int) { previewFromUi(QStringLiteral("Table row height"), 104); });
  connect(m_codeFontSize, &QSpinBox::valueChanged, this,
          [this](int) { previewFromUi(QStringLiteral("Code font size"), 105); });
}

void ThemeEditorWindow::refreshSwatch(const ColorRow &row) {
  row.swatch->setColor(row.color);
}

void ThemeEditorWindow::rebuildScoreRows(const QMap<double, QColor> &scoreColors) {
  for (const ScoreRow &row : m_scoreRows) {
    if (row.widget) {
      m_scoreRowsLayout->removeWidget(row.widget);
      row.widget->setParent(nullptr);
      row.widget->deleteLater();
    }
  }
  m_scoreRows.clear();
  for (auto it = scoreColors.cbegin(); it != scoreColors.cend(); ++it) {
    addScoreRow(it.key(), it.value());
  }
}

void ThemeEditorWindow::addScoreRow(double threshold, const QColor &color) {
  const int id = m_nextScoreRowId++;
  auto *rowWidget = new QWidget(m_scoreRowsLayout->parentWidget());
  rowWidget->setObjectName(QStringLiteral("themeScoreRow"));
  auto *rowLayout = new QHBoxLayout(rowWidget);
  rowLayout->setContentsMargins(0, 0, 0, 0);
  rowLayout->setSpacing(8);

  auto *prefix = new QLabel(QStringLiteral(">="), rowWidget);
  CommonUi::setTextStyle(prefix, CommonUi::TextStyles::Muted);
  rowLayout->addWidget(prefix);

  auto *thresholdSpin = new QDoubleSpinBox(rowWidget);
  thresholdSpin->setObjectName(QStringLiteral("themeScoreThreshold_%1").arg(id));
  thresholdSpin->setRange(0.01, 100.0);
  thresholdSpin->setDecimals(2);
  thresholdSpin->setSingleStep(0.5);
  thresholdSpin->setMinimumWidth(90);
  thresholdSpin->setValue(threshold);
  rowLayout->addWidget(thresholdSpin);

  auto *swatch = new CommonUi::ColorSwatchButton(rowWidget);
  swatch->setObjectName(QStringLiteral("themeScoreSwatch_%1").arg(id));
  swatch->setMinimumWidth(120);
  swatch->setShowColorText(true);
  swatch->setColor(color);
  swatch->setPickerTitle(
      QStringLiteral("Choose score %1 colour").arg(QString::number(threshold, 'g', 6)));
  rowLayout->addWidget(swatch, 1);

  auto *removeButton = new CommonUi::SmallButton(QStringLiteral("Remove"), rowWidget);
  removeButton->setObjectName(QStringLiteral("themeScoreRemove_%1").arg(id));
  CommonUi::setStyleVariant(removeButton, CommonUi::StyleVariant::Danger);
  rowLayout->addWidget(removeButton);

  m_scoreRowsLayout->addWidget(rowWidget);
  m_scoreRows.append(ScoreRow{id, threshold, color, rowWidget, thresholdSpin, swatch, removeButton});

  connect(thresholdSpin, &QDoubleSpinBox::valueChanged, this, [this, id](double value) {
    for (ScoreRow &row : m_scoreRows) {
      if (row.id == id) {
        row.threshold = value;
        row.swatch->setPickerTitle(
            QStringLiteral("Choose score %1 colour").arg(QString::number(value, 'g', 6)));
        previewFromUi(QStringLiteral("Change score threshold"), 200 + id);
        return;
      }
    }
  });

  connect(swatch, &CommonUi::ColorSwatchButton::colorChanged, this,
          [this, id](const QColor &next) {
            for (ScoreRow &row : m_scoreRows) {
              if (row.id == id) {
                row.color = next;
                previewFromUi(QStringLiteral("Change score %1 colour")
                                  .arg(QString::number(row.threshold, 'g', 6)));
                return;
              }
            }
          });

  connect(removeButton, &QPushButton::clicked, this, [this, id]() { removeScoreRow(id); });
}

void ThemeEditorWindow::addNewScoreRow() {
  QSet<double> used;
  for (const ScoreRow &row : m_scoreRows) {
    used.insert(row.threshold);
  }
  double candidate = 1.0;
  while (used.contains(candidate)) {
    candidate += 0.5;
  }
  addScoreRow(candidate, CommonUi::themeColor(CommonUi::ColorRole::Accent));
  previewFromUi(QStringLiteral("Add score threshold"));
}

void ThemeEditorWindow::removeScoreRow(int id) {
  for (int i = 0; i < m_scoreRows.size(); ++i) {
    if (m_scoreRows.at(i).id == id) {
      ScoreRow row = m_scoreRows.takeAt(i);
      if (row.widget) {
        m_scoreRowsLayout->removeWidget(row.widget);
        row.widget->setParent(nullptr);
        row.widget->deleteLater();
      }
      previewFromUi(QStringLiteral("Remove score threshold"));
      return;
    }
  }
}

void ThemeEditorWindow::previewFromUi(const QString &undoText, int mergeKey) {
  if (m_updatingUi) {
    return;
  }
  const CommonUi::ThemeConfig before = CommonUi::currentThemeConfig();
  const CommonUi::ThemeConfig after = configFromUi();
  if (CommonUi::diffThemeConfigs(before, after).isEmpty()) {
    return;
  }
  CommonUi::applyThemeConfig(after);
  CommonUi::applyTheme(qApp);
  pushStep(before, after, undoText, mergeKey);
  updateDirtyState();
}

void ThemeEditorWindow::pushStep(const CommonUi::ThemeConfig &before,
                                 const CommonUi::ThemeConfig &after, const QString &text,
                                 int mergeKey) {
  m_undoStack->push(new ThemeChangeCommand(this, before, after, text, mergeKey));
}

void ThemeEditorWindow::applyConfig(const CommonUi::ThemeConfig &config) {
  m_updatingUi = true;
  CommonUi::applyThemeConfig(config);
  CommonUi::applyTheme(qApp);
  refreshRows(config);
  m_updatingUi = false;
  updateDirtyState();
}

void ThemeEditorWindow::refreshRows(const CommonUi::ThemeConfig &config) {
  const bool wasUpdating = m_updatingUi;
  m_updatingUi = true;
  m_fontSize->setValue(config.baseFontPx);
  m_hintIndent->setValue(config.hintIndentPx);
  m_cornerRadius->setValue(config.cornerRadiusPx);
  m_controlHeight->setValue(config.controlHeightPx);
  m_tableRowHeight->setValue(config.tableRowHeightPx);
  m_codeFontSize->setValue(config.codeFontPx);

  const CommonUi::ThemeConfig defaults = CommonUi::defaultThemeConfig();
  for (ColorRow &row : m_rows) {
    row.color = config.colors.value(row.token, defaults.colors.value(row.token));
    refreshSwatch(row);
  }
  rebuildScoreRows(config.scoreColors);
  m_updatingUi = wasUpdating;
}

CommonUi::ThemeConfig ThemeEditorWindow::configFromUi() const {
  CommonUi::ThemeConfig config;
  for (const ColorRow &row : m_rows) {
    config.colors.insert(row.token, row.color);
  }
  for (const ScoreRow &row : m_scoreRows) {
    if (row.color.isValid()) {
      config.scoreColors.insert(row.threshold, row.color);
    }
  }
  config.baseFontPx = m_fontSize->value();
  config.hintIndentPx = m_hintIndent->value();
  config.cornerRadiusPx = m_cornerRadius->value();
  config.controlHeightPx = m_controlHeight->value();
  config.tableRowHeightPx = m_tableRowHeight->value();
  config.codeFontPx = m_codeFontSize->value();
  return config;
}

void ThemeEditorWindow::updateDirtyState() {
  const CommonUi::ThemeConfig saved = CommonUi::loadThemeConfig();
  const bool dirty = !CommonUi::diffThemeConfigs(saved, configFromUi()).isEmpty();
  m_dirtyLabel->setText(dirty ? QStringLiteral("Live preview — not saved to disk")
                              : QStringLiteral("Theme file is up to date"));
  CommonUi::setStyleVariant(m_dirtyLabel, dirty ? CommonUi::StyleVariant::Gold : CommonUi::StyleVariant::Hint);

  if (m_saveButton) {
    m_saveButton->setText(dirty ? QStringLiteral("Save theme…") : QStringLiteral("No changes"));
    m_saveButton->setEnabled(dirty);
  }
}

void ThemeEditorWindow::reloadFromFile() {
  const CommonUi::ThemeConfig config = CommonUi::loadThemeConfig();
  m_undoStack->clear();
  applyConfig(config);
  emit statusMessage(QStringLiteral("Theme reloaded from %1").arg(CommonUi::themeConfigPath()));
}

void ThemeEditorWindow::resetToDefaults() {
  const CommonUi::ThemeConfig before = CommonUi::currentThemeConfig();
  const CommonUi::ThemeConfig after = CommonUi::defaultThemeConfig();
  if (CommonUi::diffThemeConfigs(before, after).isEmpty()) {
    return;
  }
  applyConfig(after);
  pushStep(before, after, QStringLiteral("Reset to defaults"));
  emit statusMessage(QStringLiteral("Theme reset to Palette defaults (not saved)"));
}

void ThemeEditorWindow::saveToFile() {
  const CommonUi::ThemeConfig edit = configFromUi();
  const CommonUi::ThemeConfig saved = CommonUi::loadThemeConfig();
  const QVector<CommonUi::ThemeConfigChange> changes = CommonUi::diffThemeConfigs(saved, edit);
  if (changes.isEmpty()) {
    emit statusMessage(QStringLiteral("No changes to save"));
    return;
  }

  ThemeDiffDialog dialog(changes, this);
  if (dialog.exec() != QDialog::Accepted) {
    emit statusMessage(QStringLiteral("Save cancelled; the preview is still live"));
    return;
  }

  if (CommonUi::saveThemeConfig(edit)) {
    m_undoStack->clear();
    updateDirtyState();
    emit statusMessage(QStringLiteral("Saved %1").arg(CommonUi::themeConfigPath()));
  } else {
    emit statusMessage(QStringLiteral("Could not write %1").arg(CommonUi::themeConfigPath()), true);
  }
}

void ThemeEditorWindow::closeEvent(QCloseEvent *event) {
  // The window keeps its live preview and undo history for the next time it is
  // opened; closing only hides it. The main window closes the app, not this.
  event->accept();
}
