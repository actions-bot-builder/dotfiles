#pragma once

#include <QString>
#include <QWidget>

class QLineEdit;
class QPushButton;

namespace CommonUi {

/// A path line edit with a Browse... button.
///
/// The dialog is a folder picker by default; give it a name filter (for
/// example `"JSON files (*.json)"`) to pick a file instead. Browse starts in
/// the current text when it names an existing location, otherwise in the
/// fallback directory (home when unset). The text itself is never rewritten,
/// so values like `~/Books` stay readable while consumers expand them on save.
class PathInputRow : public QWidget {
  Q_OBJECT
public:
  explicit PathInputRow(QWidget *parent = nullptr);
  PathInputRow(const QString &browseDialogTitle, QWidget *parent = nullptr);

  QLineEdit *lineEdit() const { return m_edit; }
  QPushButton *browseButton() const { return m_browseButton; }

  /// Trimmed contents.
  QString path() const;
  /// Sets the text without emitting pathChanged().
  void setPath(const QString &path);

  void setPlaceholderText(const QString &text);
  void setBrowseDialogTitle(const QString &title);

  /// Empty (the default) browses for a directory. A non-empty filter switches
  /// the dialog to file mode, e.g. `"JSON files (*.json);;All files (*)"`.
  void setFileFilter(const QString &filter);
  QString fileFilter() const { return m_fileFilter; }

  /// Directory the browse dialog opens in when there is no usable text.
  void setFallbackDirectory(const QString &path);

signals:
  void pathChanged(const QString &path);

private:
  void browse();

  QLineEdit *m_edit = nullptr;
  QPushButton *m_browseButton = nullptr;
  QString m_browseDialogTitle = QStringLiteral("Select Folder");
  QString m_fileFilter;
  QString m_fallbackDirectory;
  bool m_settingPath = false;
};

}