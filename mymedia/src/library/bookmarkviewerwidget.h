#pragma once

#include "core/config.h"
#include <common-qt/chromium_bookmarks.h>
#include <common-qt/search_filter_header.h>
#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTimer>
#include <QWidget>

// Widget displaying and editing document bookmarks.

using BookmarkEntry = CommonUi::BookmarkItem;

class BookmarkService;
class BookmarkModel;

class BookmarkViewerWidget : public QWidget {
  Q_OBJECT
public:
  explicit BookmarkViewerWidget(const Config &config, BookmarkService *service,
                                QWidget *parent = nullptr);
  ~BookmarkViewerWidget() override;

  void initialize();
  void focusSearch();
  void reload();

protected:
  bool eventFilter(QObject *obj, QEvent *event) override;

private slots:
  void onServiceStateChanged();
  void addBookmark();
  void deleteSelected();
  void reviewOperations();
  void applyFilter();
  void onSelectionChanged();
  void openSelected();
  void selectAllFiltered();
  void showContextMenu(const QPoint &pos);

private:
  void setupUi();
  void startLoad();
  void rebuildEntries();
  void selectFirst();
  void copySelected(bool copyTitle);
  void updateDetails();
  void updateCountLabel();

  Config m_config;
  BookmarkService *m_service = nullptr;
  BookmarkModel *m_model = nullptr;
  bool m_initialized = false;

  CommonUi::SearchFilterHeader *m_header = nullptr;
  QCheckBox *m_searchTitleCheck = nullptr;
  QCheckBox *m_searchUrlCheck = nullptr;
  QCheckBox *m_searchPathCheck = nullptr;
  QListView *m_listView = nullptr;

  QPlainTextEdit *m_detailTitle = nullptr;
  QPlainTextEdit *m_detailUrl = nullptr;
  QLineEdit *m_detailFolder = nullptr;
  QLineEdit *m_detailDateAdded = nullptr;
  QPushButton *m_openBtn = nullptr;
  QPushButton *m_addBtn = nullptr;
  QPushButton *m_deleteBtn = nullptr;
  QPushButton *m_operationsBtn = nullptr;

  int m_anchorRow = 0;
};
