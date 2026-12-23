#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

#include <functional>
#include <vector>

class QCheckBox;
class QCloseEvent;
class QComboBox;
class QHBoxLayout;
class QIcon;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QVBoxLayout;

namespace CommonUi {

class TabWidget;
class FormField;
class GripSplitter;
class PathInputRow;

/// Shared shell for application settings dialogs.
class SettingsDialogBase : public QDialog {
  Q_OBJECT
public:
  explicit SettingsDialogBase(const QString &title, QWidget *parent = nullptr);

  QVBoxLayout *addTab(const QString &name, const QIcon &icon = QIcon());

  /// Themed labels for a tab; the header is the section variant, the hint the
  /// shared help-text variant. Both are appended to `tab`.
  QLabel *addSectionHeader(QVBoxLayout *tab, const QString &text);
  QLabel *addHintLabel(QVBoxLayout *tab, const QString &text);

  /// Appends a label + optional help line + content as one tightly spaced
  /// field, so a dialog does not have to add three layout items (and three
  /// gaps) per input.
  FormField *addField(QVBoxLayout *tab, const QString &label, QWidget *content,
                      const QString &hint = QString());

  /// Ready-made fields for the controls settings dialogs repeat. Each returns
  /// the control so the caller reads it back on save; only the ownership stays
  /// with this dialog.
  QCheckBox *addCheckBox(QVBoxLayout *tab, const QString &text, bool checked = false,
                         const QString &hint = QString());
  QLineEdit *addLineEdit(QVBoxLayout *tab, const QString &label, const QString &value = QString(),
                         const QString &placeholder = QString(), const QString &hint = QString());
  QComboBox *addComboBox(QVBoxLayout *tab, const QString &label, const QStringList &options,
                         int currentIndex = 0, const QString &hint = QString());
  QPlainTextEdit *addTextEdit(QVBoxLayout *tab, const QString &label,
                              const QString &text = QString(), int minimumHeight = 90,
                              const QString &hint = QString());
  PathInputRow *addPathRow(QVBoxLayout *tab, const QString &label,
                           const QString &browseDialogTitle = QString(),
                           const QString &fileFilter = QString(), const QString &hint = QString());

  /// Appends a vertical splitter for fields whose content benefits from a
  /// user-resizable height (path lists, text editors). Add fields to it as
  /// panes with setStretchFactor()/addWidget(); the shared theme squares the
  /// pane corners that meet a handle.
  GripSplitter *addFieldSplitter(QVBoxLayout *tab, int stretch = 1);

  /// Footer button labels. An empty cancel label hides the cancel button.
  /// Defaults: "Save" / "Cancel".
  void setFooterLabels(const QString &saveLabel, const QString &cancelLabel = QString());

  /// The footer row, for callers that want to put a notice beside the buttons.
  /// Widgets added here land before the stretch.
  void addFooterWidget(QWidget *widget);
  QHBoxLayout *footerLayout() const { return m_footerLayout; }
  QPushButton *saveButton() const { return m_saveButton; }
  QPushButton *cancelButton() const { return m_cancelButton; }

  /// Every handler runs on Save, and on Escape / window close when the
  /// matching auto-save policy is on, in registration order.
  void addSaveHandler(std::function<void()> handler);

  /// A handler that could not commit its value calls this. saveNow() reports
  /// failure, settingsSaved() is not emitted, and the dialog stays open with
  /// its edits so the user can retry. A later saveNow() reruns every handler.
  void markSaveFailed();

  /// Validation hook that runs before the handlers. Returning false aborts the
  /// save: no handler runs, the dialog stays open and the close is ignored.
  /// Use it for input that a handler cannot reject itself (the writer applies
  /// the value only after the guard passes).
  using SaveGuard = std::function<bool()>;
  void setSaveGuard(SaveGuard guard);

  bool saveOnReject() const { return m_saveOnReject; }
  void setSaveOnReject(bool enabled) { m_saveOnReject = enabled; }
  bool saveOnClose() const { return m_saveOnClose; }
  void setSaveOnClose(bool enabled) { m_saveOnClose = enabled; }

  /// Runs the guard and handlers once. Later calls (or a later auto-save) do
  /// nothing unless a handler failed. Returns false when the guard blocked the
  /// save or a handler called markSaveFailed().
  bool saveNow();

public slots:
  void reject() override;

signals:
  void settingsSaved();

protected:
  void closeEvent(QCloseEvent *event) override;

  TabWidget *tabs() const { return m_tabs; }

private:
  void finishAccept();

  TabWidget *m_tabs = nullptr;
  QVBoxLayout *m_rootLayout = nullptr;
  QHBoxLayout *m_footerLayout = nullptr;
  QPushButton *m_cancelButton = nullptr;
  QPushButton *m_saveButton = nullptr;
  std::vector<std::function<void()>> m_saveHandlers;
  SaveGuard m_saveGuard;
  bool m_saved = false;
  bool m_saveFailed = false;
  bool m_saveOnReject = true;
  bool m_saveOnClose = true;
};

}