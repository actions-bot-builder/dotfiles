#pragma once

#include "library/kindlelibrary.h"

#include <QDialog>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

class QLabel;
class QLineEdit;
class QListWidget;
class QPoint;
class QPushButton;

/// Lists the books on the Kindle, with the reading progress KOReader keeps for
/// them, and imports the checked ones into the watchlist as book items.
/// Nothing is copied off the device: the import records the catalogue entry and
/// the reading position. A device that cannot be reached (unplugged, asleep, or
/// its SSH server stopped) is reported in the dialog with a Retry button, so the
/// user can plug it back in and try again without reopening the dialog.
class KindleImportDialog : public QDialog {
  Q_OBJECT
public:
  /// `ignoredIds` are the imports this host will never offer again; `setIgnored`
  /// records a new decision on the daemon.
  KindleImportDialog(const KindleLibrary::Connection &connection, KindleLibrary *library,
                     const QSet<QString> &existingIds, const QSet<QString> &ignoredIds,
                     std::function<void(const QString &id, bool ignored)> setIgnored,
                     QWidget *parent = nullptr);

  int bookCount() const { return m_books.size(); }
  int selectedCount() const;
  bool isLoading() const { return m_loading; }

  bool isBookIgnored(const QString &id) const;
  void setBookIgnored(const QString &id, bool ignored);
  int ignoredCount() const;

signals:
  void importRequested(const KindleBook &book);

private:
  void setupUi(const KindleLibrary::Connection &connection);
  void startFetch();
  void populateList();
  void showBookMenu(const QPoint &position);
  void refreshSelectionState();
  void reportError(const QString &message);
  void importSelected();

  KindleLibrary::Connection m_connection;
  KindleLibrary *m_library;
  QSet<QString> m_existingIds;
  QSet<QString> m_ignoredIds;
  std::function<void(const QString &id, bool ignored)> m_setIgnored;
  /// Book ids the user left checked, so filtering or ignoring one row does not
  /// reset the rest of the selection.
  QSet<QString> m_checkedIds;
  bool m_selectionReady = false;
  bool m_populating = false;
  QList<KindleBook> m_books;
  /// The device summary, before refreshSelectionState() appends the ignore hint.
  QString m_summary;
  bool m_loading = false;

  QLabel *m_statusLabel = nullptr;
  QLineEdit *m_filterEdit = nullptr;
  QListWidget *m_list = nullptr;
  QPushButton *m_retryButton = nullptr;
  QPushButton *m_selectAllButton = nullptr;
  QPushButton *m_selectNoneButton = nullptr;
  QPushButton *m_importButton = nullptr;
};
