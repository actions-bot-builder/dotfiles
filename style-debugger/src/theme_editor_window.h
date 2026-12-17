#pragma once

#include <common-qt/theme.h>

#include <QColor>
#include <QList>
#include <QPointer>
#include <QString>
#include <QWidget>

class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QUndoStack;
class QVBoxLayout;

namespace CommonUi {
class ColorSwatchButton;
}

/// Edits the shared theme configuration live and saves it after confirming the
/// diff from the on-disk configuration.
class ThemeEditorWindow : public QWidget {
  Q_OBJECT
public:
  explicit ThemeEditorWindow(QWidget *parent = nullptr);
  ~ThemeEditorWindow() override;

  /// Applies `config` to the running application and shows it in the editor.
  /// Public so the window's undo commands can restore a snapshot.
  void applyConfig(const CommonUi::ThemeConfig &config);

  /// The edit history behind Ctrl+Z / Ctrl+Shift+Z. Exposed for tests.
  QUndoStack *undoStack() const { return m_undoStack; }

  /// Shows the save confirmation (the diff against the file on disk) and
  /// writes the file only when it is accepted. Public so tests can drive the
  /// whole flow; the Save button calls it.
  void saveToFile();

signals:
  void statusMessage(const QString &message, bool isError = false);

protected:
  /// Closing the window keeps its state (the main window owns it), but the
  /// event is accepted so it can be reopened from the toolbar.
  void closeEvent(QCloseEvent *event) override;

private:
  struct ColorRow {
    QString token;
    QColor color;
    CommonUi::ColorSwatchButton *swatch = nullptr;
  };

  struct ScoreRow {
    int id = 0;
    double threshold = 0.0;
    QColor color;
    QWidget *widget = nullptr;
    QDoubleSpinBox *thresholdSpin = nullptr;
    CommonUi::ColorSwatchButton *swatch = nullptr;
    QPushButton *removeButton = nullptr;
  };

  void setupUi();
  void refreshRows(const CommonUi::ThemeConfig &config);
  void refreshSwatch(const ColorRow &row);
  void rebuildScoreRows(const QMap<double, QColor> &scoreColors);
  void addScoreRow(double threshold, const QColor &color);
  void addNewScoreRow();
  void removeScoreRow(int id);
  CommonUi::ThemeConfig configFromUi() const;

  /// Live preview: applies the current editor values without touching the UI
  /// controls (they are the source of the values).
  void previewFromUi(const QString &undoText, int mergeKey = -1);

  /// Records an undoable step; the config is already live.
  void pushStep(const CommonUi::ThemeConfig &before, const CommonUi::ThemeConfig &after,
                const QString &text, int mergeKey = -1);

  void reloadFromFile();
  void resetToDefaults();
  void updateDirtyState();

  QList<ColorRow> m_rows;
  QList<ScoreRow> m_scoreRows;
  QVBoxLayout *m_scoreRowsLayout = nullptr;
  int m_nextScoreRowId = 0;
  QSpinBox *m_fontSize = nullptr;
  QSpinBox *m_hintIndent = nullptr;
  QSpinBox *m_cornerRadius = nullptr;
  QSpinBox *m_controlHeight = nullptr;
  QSpinBox *m_tableRowHeight = nullptr;
  QSpinBox *m_codeFontSize = nullptr;
  QLabel *m_dirtyLabel = nullptr;
  QPushButton *m_saveButton = nullptr;
  QUndoStack *m_undoStack = nullptr;

  /// Guards the "apply snapshot -> refresh controls -> valueChanged" cycle.
  bool m_updatingUi = false;
};
