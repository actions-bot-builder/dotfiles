#include <common-qt/git_repository.h>
#include <common-qt/json_store.h>
#include <common-qt/lru_cache.h>
#include <common-qt/state_history.h>
#include <common-qt/tag_chip_editor.h>
#include <common-qt/tag_popup.h>
#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QLineEdit>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalSpy>
#include <QToolButton>
#include <QtTest>

#include <cmath>
#include <utility>

class FoundationTest : public QObject {
  Q_OBJECT

private slots:
  void stateHistoryPushesAndUndoes();
  void stateHistoryRedoRestoresLiveValue();
  void stateHistoryPushIfChangedIgnoresDuplicates();
  void stateHistoryDropsOldestAtLimit();
  void stateHistoryClear();

  void lruCacheEvictsLeastRecentlyUsed();
  void lruCacheGetRefreshesRecency();
  void lruCachePeekReturnsOwnedValueWithoutRefreshingRecency();
  void lruCacheCopyAndMoveKeepRecencyIndexesValid();
  void lruCachePinnedKeysSurviveEviction();
  void lruCacheRemoveIfAndCapacityZero();

  void tagChipEditorAddsAndRemoves();
  void tagChipRemoveButtonPaintsCloseIcon();
  void tagChipEditorInlineInputAddsCustomTags();
  void tagChipEditorSetTagsDoesNotEmit();
  void tagChipEditorWrapsPastMaxRowWidth();
  void tagChipEditorChipHeightMatchesAddButton();
  void tagChipEditorAddButtonFillsTheChipRow();
  void tagChipEditorUndoesAndRedoesEdits();
  void tagChipEditorUndoShortcutsWorkInsideTheComponent();
  void tagChipEditorInlineInputKeepsTextUndoForTyping();
  void tagChipEditorInlineInputMatchesChipHeight();
  void tagChipAddButtonPaintsItsLabel();
  void tagPopupAllOptionIsOptIn();
  void tagPopupUsesWhitespaceSeparatorsAndAFlatList();
  void tagPopupLaysOutItsSearchField();
  void selectionPopupFitsShortListWithoutScrolling();
  void selectionPopupCapsLongListsAndScrolls();

  void jsonStoreRoundTripsArrays();
  void tagChipPaintsTheTagsOwnTint();
};

void FoundationTest::stateHistoryPushesAndUndoes() {
  CommonUi::StateHistory<QStringList> history;

  history.push({QStringLiteral("a")});
  history.push({QStringLiteral("b")});
  QVERIFY(history.canUndo());
  QVERIFY(!history.canRedo());
  QCOMPARE(history.undoCount(), 2);

  QStringList current{QStringLiteral("c")};
  current = history.undo(current);
  QCOMPARE(current, QStringList({QStringLiteral("b")}));
  QVERIFY(history.canRedo());
  QCOMPARE(history.redoCount(), 1);
}

void FoundationTest::stateHistoryRedoRestoresLiveValue() {
  CommonUi::StateHistory<QStringList> history;
  history.push({QStringLiteral("one")});

  QStringList current{QStringLiteral("two")};
  current = history.undo(current);
  QCOMPARE(current, QStringList({QStringLiteral("one")}));

  current = history.redo(current);
  QCOMPARE(current, QStringList({QStringLiteral("two")}));
  QVERIFY(history.canUndo());
  QVERIFY(!history.canRedo());

  history.clear();
  const QStringList untouched{QStringLiteral("keep")};
  QCOMPARE(history.undo(untouched), untouched);
  QCOMPARE(history.redo(untouched), untouched);
}

void FoundationTest::stateHistoryPushIfChangedIgnoresDuplicates() {
  CommonUi::StateHistory<int> history;
  history.push(1);
  history.pushIfChanged(1);
  history.pushIfChanged(2);
  history.pushIfChanged(2);
  QCOMPARE(history.undoCount(), 2);
}

void FoundationTest::stateHistoryDropsOldestAtLimit() {
  CommonUi::StateHistory<int> history(2);
  history.push(1);
  history.push(2);
  history.push(3);
  QCOMPARE(history.undoCount(), 2);

  int current = 4;
  current = history.undo(current);
  QCOMPARE(current, 3);
  current = history.undo(current);
  QCOMPARE(current, 2);
  QVERIFY(!history.canUndo());
}

void FoundationTest::stateHistoryClear() {
  CommonUi::StateHistory<int> history;
  history.push(1);
  const int current = history.undo(2);
  QCOMPARE(current, 1);
  history.clear();
  QVERIFY(!history.canUndo());
  QVERIFY(!history.canRedo());
}

void FoundationTest::lruCacheEvictsLeastRecentlyUsed() {
  CommonUi::LruCache<QString, int> cache(2);
  cache.insert(QStringLiteral("a"), 1);
  cache.insert(QStringLiteral("b"), 2);
  cache.insert(QStringLiteral("c"), 3);

  QVERIFY(!cache.contains(QStringLiteral("a")));
  QVERIFY(cache.contains(QStringLiteral("b")));
  QVERIFY(cache.contains(QStringLiteral("c")));
  QCOMPARE(cache.size(), 2);
  QCOMPARE(*cache.get(QStringLiteral("b")), 2);
}

void FoundationTest::lruCacheGetRefreshesRecency() {
  CommonUi::LruCache<QString, int> cache(2);
  cache.insert(QStringLiteral("a"), 1);
  cache.insert(QStringLiteral("b"), 2);

  QVERIFY(cache.get(QStringLiteral("a")).has_value());
  cache.insert(QStringLiteral("c"), 3);

  QVERIFY(cache.contains(QStringLiteral("a")));
  QVERIFY(!cache.contains(QStringLiteral("b")));
  QCOMPARE(cache.keysByRecency(),
           QList<QString>({QStringLiteral("a"), QStringLiteral("c")}));
}

void FoundationTest::lruCachePeekReturnsOwnedValueWithoutRefreshingRecency() {
  CommonUi::LruCache<QString, int> cache(2);
  cache.insert(QStringLiteral("a"), 1);
  cache.insert(QStringLiteral("b"), 2);

  const auto value = cache.peek(QStringLiteral("a"));
  QVERIFY(value.has_value());
  QCOMPARE(*value, 1);
  QVERIFY(!cache.peek(QStringLiteral("missing")).has_value());

  cache.insert(QStringLiteral("c"), 3);
  QVERIFY(!cache.contains(QStringLiteral("a")));
  QVERIFY(cache.contains(QStringLiteral("b")));
  QCOMPARE(*value, 1);
}

void FoundationTest::lruCacheCopyAndMoveKeepRecencyIndexesValid() {
  CommonUi::LruCache<QString, int> original(3);
  original.setSizeFunction([](const QString &, int value) { return value; });
  original.setByteBudget(10);
  original.insert(QStringLiteral("a"), 1);
  original.insert(QStringLiteral("b"), 2);
  original.insert(QStringLiteral("c"), 3);
  original.setPinnedKeys({QStringLiteral("c")});
  QVERIFY(original.get(QStringLiteral("a")).has_value());

  CommonUi::LruCache<QString, int> copied(original);
  QVERIFY(copied.get(QStringLiteral("b")).has_value());
  QCOMPARE(copied.keysByRecency(),
           QList<QString>({QStringLiteral("c"), QStringLiteral("a"), QStringLiteral("b")}));
  QCOMPARE(original.keysByRecency(),
           QList<QString>({QStringLiteral("b"), QStringLiteral("c"), QStringLiteral("a")}));
  copied.insert(QStringLiteral("d"), 4);
  QVERIFY(copied.contains(QStringLiteral("c")));
  QVERIFY(!copied.contains(QStringLiteral("a")));
  QCOMPARE(original.keysByRecency(),
           QList<QString>({QStringLiteral("b"), QStringLiteral("c"), QStringLiteral("a")}));
  QCOMPARE(copied.bytesUsed(), qint64(9));

  CommonUi::LruCache<QString, int> assigned(1);
  assigned = original;
  QVERIFY(assigned.get(QStringLiteral("c")).has_value());
  QCOMPARE(assigned.keysByRecency(),
           QList<QString>({QStringLiteral("b"), QStringLiteral("a"), QStringLiteral("c")}));
  QCOMPARE(original.keysByRecency(),
           QList<QString>({QStringLiteral("b"), QStringLiteral("c"), QStringLiteral("a")}));

  CommonUi::LruCache<QString, int> moveConstructed(std::move(assigned));
  QVERIFY(moveConstructed.get(QStringLiteral("a")).has_value());
  QCOMPARE(moveConstructed.keysByRecency(),
           QList<QString>({QStringLiteral("b"), QStringLiteral("c"), QStringLiteral("a")}));

  CommonUi::LruCache<QString, int> moveAssigned(1);
  moveAssigned.insert(QStringLiteral("old"), 9);
  moveAssigned = std::move(moveConstructed);
  QVERIFY(moveAssigned.get(QStringLiteral("b")).has_value());
  QCOMPARE(moveAssigned.keysByRecency(),
           QList<QString>({QStringLiteral("c"), QStringLiteral("a"), QStringLiteral("b")}));
}

void FoundationTest::lruCachePinnedKeysSurviveEviction() {
  CommonUi::LruCache<QString, int> cache(2);
  cache.insert(QStringLiteral("visible-left"), 1);
  cache.insert(QStringLiteral("older-row"), 2);
  cache.setPinnedKeys({QStringLiteral("visible-left")});

  cache.insert(QStringLiteral("new-row"), 3);

  QVERIFY(cache.contains(QStringLiteral("visible-left")));
  QVERIFY(!cache.contains(QStringLiteral("older-row")));
  QVERIFY(cache.contains(QStringLiteral("new-row")));
  QCOMPARE(cache.size(), 2);

  CommonUi::LruCache<QString, int> byteBounded(10);
  byteBounded.setSizeFunction([](const QString &, int) { return 1; });
  byteBounded.setByteBudget(1);
  byteBounded.setPinnedKeys(
      {QStringLiteral("visible-left"), QStringLiteral("new-row")});
  byteBounded.insert(QStringLiteral("visible-left"), 1);
  byteBounded.insert(QStringLiteral("new-row"), 2);

  // Both visible entries are pinned, so the cache may exceed the budget rather
  // than blank a painted card.
  QVERIFY(byteBounded.bytesUsed() > byteBounded.byteBudget());
  QVERIFY(byteBounded.contains(QStringLiteral("visible-left")));
  QVERIFY(byteBounded.contains(QStringLiteral("new-row")));

  // Dropping one pin lets the next eviction pass shrink back to the budget.
  byteBounded.setPinnedKeys({QStringLiteral("visible-left")});
  QVERIFY(byteBounded.contains(QStringLiteral("visible-left")));
  QVERIFY(!byteBounded.contains(QStringLiteral("new-row")));
  QVERIFY(byteBounded.bytesUsed() <= byteBounded.byteBudget());
}

void FoundationTest::lruCacheRemoveIfAndCapacityZero() {
  CommonUi::LruCache<QString, int> cache(10);
  cache.insert(QStringLiteral("a"), 1);
  cache.insert(QStringLiteral("b"), 2);
  cache.insert(QStringLiteral("c"), 3);

  cache.removeIf([](const QString &key) { return key != QStringLiteral("b"); });
  QCOMPARE(cache.size(), 1);
  QVERIFY(cache.contains(QStringLiteral("b")));

  cache.remove(QStringLiteral("b"));
  QVERIFY(cache.isEmpty());

  CommonUi::LruCache<QString, int> disabled(0);
  disabled.insert(QStringLiteral("a"), 1);
  QVERIFY(disabled.isEmpty());
}

void FoundationTest::tagChipEditorAddsAndRemoves() {
  CommonUi::TagChipEditor editor;
  QSignalSpy changed(&editor, &CommonUi::TagChipEditor::tagsChanged);

  editor.setTags({QStringLiteral("ANIME"), QStringLiteral(" movie ")});
  QCOMPARE(editor.tags(),
           QStringList({QStringLiteral("ANIME"), QStringLiteral("movie")}));

  QVERIFY(!editor.addTag(QStringLiteral("anime"))); // case-insensitive dupe
  QVERIFY(editor.addTag(QStringLiteral("#COMEDY")));
  QCOMPARE(changed.count(), 1);
  QCOMPARE(editor.tags().last(), QStringLiteral("COMEDY"));

  QVERIFY(editor.removeTag(QStringLiteral("comedy")));
  QCOMPARE(changed.count(), 2);
  QVERIFY(!editor.removeTag(QStringLiteral("missing")));

  int visibleChips = 0;
  for (QFrame *chip : editor.findChildren<QFrame *>(QStringLiteral("tagChip"))) {
    if (!chip->isHidden()) {
      ++visibleChips;
    }
  }
  QCOMPARE(visibleChips, 2);
}

void FoundationTest::tagChipRemoveButtonPaintsCloseIcon() {
  CommonUi::TagChipEditor editor;
  editor.setTags({QStringLiteral("ANIME")});
  editor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&editor));
  QCoreApplication::processEvents();

  auto *removeButton = editor.findChild<QToolButton *>(QStringLiteral("tagChipRemove"));
  QVERIFY(removeButton);
  QVERIFY(!removeButton->icon().isNull());

  const QImage shot = removeButton->grab().toImage();
  const QColor background = shot.pixelColor(0, 0);
  int glyphPixels = 0;
  for (int y = 0; y < shot.height(); ++y) {
    for (int x = 0; x < shot.width(); ++x) {
      if (shot.pixelColor(x, y) != background) {
        ++glyphPixels;
      }
    }
  }
  QVERIFY2(glyphPixels > 4, "the tag remove close icon did not render");
}

void FoundationTest::tagChipEditorInlineInputAddsCustomTags() {
  CommonUi::TagChipEditor editor;
  editor.setAllowCustomTags(true);
  editor.setSuggestions({});
  QSignalSpy changed(&editor, &CommonUi::TagChipEditor::tagsChanged);

  auto *input =
      editor.findChild<QLineEdit *>(QStringLiteral("tagChipInlineInput"));
  QVERIFY(input);

  QTest::keyClicks(input, QStringLiteral("alpha"));
  QTest::keyClick(input, Qt::Key_Return);
  QCOMPARE(editor.tags(), QStringList({QStringLiteral("alpha")}));

  QTest::keyClicks(input, QStringLiteral("beta,gamma"));
  QTest::keyClick(input, Qt::Key_Return);
  QCOMPARE(editor.tags(), QStringList({QStringLiteral("alpha"),
                                       QStringLiteral("beta"),
                                       QStringLiteral("gamma")}));
  QVERIFY(input->text().isEmpty());
  QCOMPARE(changed.count(), 3);
}

void FoundationTest::tagChipEditorSetTagsDoesNotEmit() {
  CommonUi::TagChipEditor editor;
  QSignalSpy changed(&editor, &CommonUi::TagChipEditor::tagsChanged);
  editor.setTags({QStringLiteral("one")});
  QCOMPARE(changed.count(), 0);
  editor.setTags({QStringLiteral("one")});
  QCOMPARE(editor.tags(), QStringList({QStringLiteral("one")}));
}

void FoundationTest::tagChipEditorWrapsPastMaxRowWidth() {
  CommonUi::TagChipEditor editor;
  editor.setMaxRowWidth(120);
  editor.setTags({QStringLiteral("alpha"), QStringLiteral("beta"),
                  QStringLiteral("gamma"), QStringLiteral("delta")});
  QVERIFY(editor.sizeHint().width() <= editor.maxRowWidth());
  editor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&editor));

  QSet<int> rows;
  for (QFrame *chip :
       editor.findChildren<QFrame *>(QStringLiteral("tagChip"))) {
    if (!chip->isHidden()) {
      rows.insert(chip->y());
    }
  }
  QVERIFY(rows.size() > 1);
}

void FoundationTest::tagChipEditorChipHeightMatchesAddButton() {
  CommonUi::TagChipEditor editor;
  editor.setSuggestions({QStringLiteral("ANIME")});
  editor.setTags({QStringLiteral("ANIME"), QStringLiteral("MOVIE")});
  editor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&editor));
  QCoreApplication::processEvents();

  auto *addButton = editor.findChild<QPushButton *>(QStringLiteral("tagChipAdd"));
  QVERIFY(addButton);
  QVERIFY(!addButton->isHidden());
  QVERIFY(addButton->height() > 0);

  // The "+ Tag" button sits in the chips row, so every chip has to be the
  // same box height or the row reads as ragged.
  int visibleChips = 0;
  for (QFrame *chip : editor.findChildren<QFrame *>(QStringLiteral("tagChip"))) {
    if (chip->isHidden()) {
      continue;
    }
    ++visibleChips;
    QCOMPARE(chip->height(), addButton->height());
  }
  QCOMPARE(visibleChips, 2);
}

void FoundationTest::tagChipAddButtonPaintsItsLabel() {
  CommonUi::TagChipEditor editor;
  editor.setSuggestions({QStringLiteral("ANIME")});
  editor.setTags({QStringLiteral("ANIME")});
  editor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&editor));
  QCoreApplication::processEvents();

  auto *addButton = editor.findChild<QPushButton *>(QStringLiteral("tagChipAdd"));
  QVERIFY(addButton);
  QCOMPARE(addButton->text(), QStringLiteral("+ Tag"));

  const QImage shot = addButton->grab().toImage();
  // The dashed-add variant inks its label with the accent text colour.
  const QColor ink = CommonUi::themeColor(CommonUi::ColorRole::AccentText);
  int painted = 0;
  for (int y = 0; y < shot.height(); ++y) {
    for (int x = 0; x < shot.width(); ++x) {
      const QColor pixel = shot.pixelColor(x, y);
      if (std::abs(pixel.red() - ink.red()) < 60 && std::abs(pixel.green() - ink.green()) < 60
          && std::abs(pixel.blue() - ink.blue()) < 60) {
        ++painted;
      }
    }
  }
  QVERIFY2(painted > 25, "the + Tag button painted no label");
}

void FoundationTest::tagPopupUsesWhitespaceSeparatorsAndAFlatList() {
  CommonUi::TagPopupBox popup({QStringLiteral("ANIME"), QStringLiteral("DRAMA")},
                              {QStringLiteral("ANIME")}, nullptr, /*singleSelection=*/false,
                              QStringLiteral("Filter tags"), /*sentinelItemCount=*/1);
  popup.show();
  QVERIFY(QTest::qWaitForWindowExposed(&popup));
  QCoreApplication::processEvents();

  // The popup owns its rounded surface and its separators are whitespace, so
  // the list inside it stays flat and has no second frame.
  auto *scroll = popup.findChild<QScrollArea *>();
  QVERIFY(scroll);
  QCOMPARE(scroll->frameShape(), QFrame::NoFrame);
  QVERIFY(!scroll->viewport()->autoFillBackground());

  const auto dividers = popup.findChildren<QWidget *>(QStringLiteral("popupDivider"));
  QVERIFY(!dividers.isEmpty());
  for (QWidget *divider : dividers) {
    QCOMPARE(divider->height(), 1);
    QVERIFY2(!qobject_cast<QFrame *>(divider), "a divider must not draw its own frame");
  }
}

void FoundationTest::tagPopupAllOptionIsOptIn() {
  CommonUi::TagChipEditor editor;
  editor.setSuggestions({QStringLiteral("ANIME")});
  editor.show();
  auto *addButton = editor.findChild<QPushButton *>(QStringLiteral("tagChipAdd"));
  QVERIFY(addButton);
  QTest::mouseClick(addButton, Qt::LeftButton);

  auto *picker = editor.findChild<CommonUi::TagPopupBox *>();
  QVERIFY(picker);
  QVERIFY(!picker->findChild<QPushButton *>(QStringLiteral("allTagsOption")));

  CommonUi::TagPopupBox filter({QStringLiteral("ANIME")}, {}, nullptr, false,
                               QStringLiteral("Filter by Tag"), 0,
                               /*showAllOption=*/true);
  QVERIFY(filter.findChild<QPushButton *>(QStringLiteral("allTagsOption")));
}

void FoundationTest::tagPopupLaysOutItsSearchField() {
  CommonUi::TagPopupBox popup({QStringLiteral("ANIME"), QStringLiteral("DRAMA")}, {}, nullptr,
                              /*singleSelection=*/false, QStringLiteral("Filter tags"),
                              /*sentinelItemCount=*/1);
  popup.show();
  QVERIFY(QTest::qWaitForWindowExposed(&popup));
  QCoreApplication::processEvents();

  auto *search = popup.findChild<QLineEdit *>(QStringLiteral("tagPopupSearch"));
  QVERIFY(search);
  auto *scroll = popup.findChild<QScrollArea *>();
  QVERIFY(scroll);

  // The field was created but never added to the layout, so it floated over the
  // first entry at its own geometry instead of spanning the popup and sitting
  // above the list with the popup's padding around it.
  const QRect searchInPopup(search->mapTo(&popup, QPoint(0, 0)), search->size());
  const QRect scrollInPopup(scroll->mapTo(&popup, QPoint(0, 0)), scroll->size());
  QVERIFY2(searchInPopup.y() < scrollInPopup.y(), "the search field is not above the list");
  QVERIFY2(!searchInPopup.intersects(scrollInPopup), "the search field overlaps the list");
  QVERIFY2(search->width() >= popup.width() - 2 * CommonUi::scalePx(8) - 2,
           "the search field does not span the popup");
  QVERIFY2(search->mapTo(&popup, QPoint(0, 0)).x() >= CommonUi::scalePx(8),
           "the search field touches the popup border");
  QVERIFY2(scroll->mapTo(&popup, QPoint(0, 0)).y() - (search->mapTo(&popup, QPoint(0, 0)).y()
                                                         + search->height())
               >= CommonUi::scalePx(4),
           "no vertical gap between the filter field and the list");
}

void FoundationTest::selectionPopupFitsShortListWithoutScrolling() {
  CommonUi::SelectionPopupBox popup({QStringLiteral("My Playlist")}, {}, nullptr, false,
                                    QStringLiteral("Filter by Playlist"),
                                    QStringLiteral("Filter playlists..."),
                                    /*showClearOption=*/true,
                                    QStringLiteral("All Playlists"));
  popup.show();
  QVERIFY(QTest::qWaitForWindowExposed(&popup));
  QCoreApplication::processEvents();

  auto *scroll = popup.findChild<QScrollArea *>();
  auto *playlist = popup.findChild<QPushButton *>(QStringLiteral("My Playlist"));
  QVERIFY(scroll);
  QVERIFY(playlist);
  QCOMPARE(scroll->verticalScrollBar()->maximum(), 0);
  QVERIFY(scroll->widget());
  QVERIFY2(scroll->viewport()->height() >=
               scroll->widget()->sizeHint().height() + CommonUi::scalePx(12),
           "the popup leaves too little room below its short option list");

  const QRect playlistRect(playlist->mapTo(scroll->viewport(), QPoint(0, 0)), playlist->size());
  QVERIFY2(scroll->viewport()->rect().contains(playlistRect),
           "the only playlist option is clipped by the scroll area");
}

void FoundationTest::selectionPopupCapsLongListsAndScrolls() {
  QStringList playlists;
  for (int i = 1; i <= 20; ++i) {
    playlists.append(QStringLiteral("Playlist %1").arg(i));
  }

  CommonUi::SelectionPopupBox popup(playlists, {}, nullptr, false,
                                    QStringLiteral("Filter by Playlist"),
                                    QStringLiteral("Filter playlists..."),
                                    /*showClearOption=*/true,
                                    QStringLiteral("All Playlists"));
  popup.show();
  QVERIFY(QTest::qWaitForWindowExposed(&popup));
  QCoreApplication::processEvents();

  auto *scroll = popup.findChild<QScrollArea *>();
  QVERIFY(scroll);
  QCOMPARE(popup.height(), 320);
  QVERIFY(scroll->verticalScrollBar()->maximum() > 0);
}

void FoundationTest::tagChipEditorAddButtonFillsTheChipRow() {
  CommonUi::TagChipEditor editor;
  editor.setSuggestions({QStringLiteral("ANIME")});
  editor.setTags({QStringLiteral("ANIME")});
  editor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&editor));
  QCoreApplication::processEvents();

  auto *addButton = editor.findChild<QPushButton *>(QStringLiteral("tagChipAdd"));
  QVERIFY(addButton);
  QVERIFY(!addButton->isHidden());

  // The widget keeps the chip row's height; what used to be smaller was the
  // drawn box. Rendering the button alone makes its border's extent measurable.
  QImage canvas(addButton->size(), QImage::Format_ARGB32_Premultiplied);
  canvas.fill(Qt::transparent);
  addButton->render(&canvas);
  int top = canvas.height();
  int bottom = -1;
  for (int y = 0; y < canvas.height(); ++y) {
    for (int x = 0; x < canvas.width(); ++x) {
      if (qAlpha(canvas.pixel(x, y)) > 0) {
        top = qMin(top, y);
        bottom = qMax(bottom, y);
        break;
      }
    }
  }
  QCOMPARE(top, 0);
  QCOMPARE(bottom, canvas.height() - 1);
}

void FoundationTest::tagChipEditorUndoesAndRedoesEdits() {
  CommonUi::TagChipEditor editor;
  editor.setSuggestions({QStringLiteral("ANIME")});
  editor.setTags({QStringLiteral("ANIME")});
  QSignalSpy changed(&editor, &CommonUi::TagChipEditor::tagsChanged);

  QVERIFY(editor.addTag(QStringLiteral("MOVIE")));
  QVERIFY(editor.canUndo());
  editor.undo();
  QCOMPARE(editor.tags(), QStringList({QStringLiteral("ANIME")}));
  QVERIFY(editor.canRedo());
  editor.redo();
  QCOMPARE(editor.tags(), QStringList({QStringLiteral("ANIME"), QStringLiteral("MOVIE")}));

  // A removal is one more edit on top; undo brings the removed tag back.
  QVERIFY(editor.removeTag(QStringLiteral("ANIME")));
  QCOMPARE(editor.tags(), QStringList({QStringLiteral("MOVIE")}));
  editor.undo();
  QCOMPARE(editor.tags(), QStringList({QStringLiteral("ANIME"), QStringLiteral("MOVIE")}));
  QCOMPARE(changed.count(), 5);

  // The editor no longer owns the tags once they are set from outside.
  editor.setTags({QStringLiteral("OTHER")});
  QVERIFY(!editor.canUndo());
  QVERIFY(!editor.canRedo());
}

void FoundationTest::tagChipEditorUndoShortcutsWorkInsideTheComponent() {
  CommonUi::TagChipEditor editor;
  editor.setSuggestions({QStringLiteral("ANIME")});
  editor.setTags({QStringLiteral("ANIME")});
  editor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&editor));
  QCoreApplication::processEvents();

  auto *addButton = editor.findChild<QPushButton *>(QStringLiteral("tagChipAdd"));
  QVERIFY(addButton);
  addButton->setFocus();
  QVERIFY(editor.addTag(QStringLiteral("MOVIE")));

  QTest::keyClick(&editor, Qt::Key_Z, Qt::ControlModifier);
  QCOMPARE(editor.tags(), QStringList({QStringLiteral("ANIME")}));
  QTest::keyClick(&editor, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
  QCOMPARE(editor.tags(), QStringList({QStringLiteral("ANIME"), QStringLiteral("MOVIE")}));
}

void FoundationTest::tagChipEditorInlineInputKeepsTextUndoForTyping() {
  CommonUi::TagChipEditor editor;
  editor.setAllowCustomTags(true);
  editor.setSuggestions({QStringLiteral("ANIME")});
  editor.setTags({QStringLiteral("ANIME")});
  editor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&editor));
  QCoreApplication::processEvents();

  auto *input = editor.findChild<QLineEdit *>(QStringLiteral("tagChipInlineInput"));
  QVERIFY(input);
  QVERIFY(input->isVisible());
  input->setFocus();

  // Half-typed text is still the line edit's to undo; the tag history must not
  // eat the shortcut while there is typing to revert.
  QTest::keyClicks(input, QStringLiteral("MOVA"));
  QCOMPARE(input->text(), QStringLiteral("MOVA"));
  QTest::keyClick(input, Qt::Key_Z, Qt::ControlModifier);
  QVERIFY(input->text() != QStringLiteral("MOVA"));
  QCOMPARE(editor.tags(), QStringList({QStringLiteral("ANIME")}));

  // Once the typed tag is committed the input is empty, so the same shortcut
  // now reverts the add.
  input->clear();
  QTest::keyClicks(input, QStringLiteral("MOVIE"));
  QTest::keyClick(input, Qt::Key_Return);
  QCOMPARE(editor.tags(), QStringList({QStringLiteral("ANIME"), QStringLiteral("MOVIE")}));
  QTest::keyClick(input, Qt::Key_Z, Qt::ControlModifier);
  QCOMPARE(editor.tags(), QStringList({QStringLiteral("ANIME")}));
  QTest::keyClick(input, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
  QCOMPARE(editor.tags(), QStringList({QStringLiteral("ANIME"), QStringLiteral("MOVIE")}));
}

void FoundationTest::tagChipEditorInlineInputMatchesChipHeight() {
  CommonUi::TagChipEditor editor;
  editor.setAllowCustomTags(true);
  editor.setTags({QStringLiteral("ANIME")});
  editor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&editor));
  QCoreApplication::processEvents();

  auto *input =
      editor.findChild<QLineEdit *>(QStringLiteral("tagChipInlineInput"));
  QVERIFY(input);
  QVERIFY(!input->isHidden());
  QVERIFY(input->height() > 0);

  // The inline input shares the chips row, so it must match the pill height
  // rather than render as a taller default QLineEdit.
  int visibleChips = 0;
  for (QFrame *chip : editor.findChildren<QFrame *>(QStringLiteral("tagChip"))) {
    if (chip->isHidden()) {
      continue;
    }
    ++visibleChips;
    QCOMPARE(input->height(), chip->height());
  }
  QCOMPARE(visibleChips, 1);
}

void FoundationTest::jsonStoreRoundTripsArrays() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("nested/list.json"));

  QVERIFY(CommonUi::JsonStore::writeArray(
      path, QJsonArray({QStringLiteral("/a"), QStringLiteral("/b")})));
  QCOMPARE(CommonUi::JsonStore::readArray(path).size(), 2);

  QVERIFY(CommonUi::JsonStore::updateArray(path, [](QJsonArray &array) {
    array.append(QStringLiteral("/c"));
  }));
  const QJsonArray stored = CommonUi::JsonStore::readArray(path);
  QCOMPARE(stored.size(), 3);
  QCOMPARE(stored.last().toString(), QStringLiteral("/c"));

  // An object file is not an array.
  QVERIFY(CommonUi::JsonStore::write(path, QJsonObject({{"a", 1}})));
  QVERIFY(CommonUi::JsonStore::readArray(path).isEmpty());
}

void FoundationTest::tagChipPaintsTheTagsOwnTint() {
  // A tag's palette is data, so the chip asks for it as instance colours. This
  // is the case that fails if the chip falls back to an unpainted QFrame: the
  // shared style has to be the painter for the tint to exist at all, so it goes
  // on here, after the suites that do not need it.
  CommonUi::applyTheme(qApp);

  CommonUi::TagChipEditor editor;
  editor.setEditable(false);
  editor.setTags({QStringLiteral("ANIME")});
  editor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&editor));
  QCoreApplication::processEvents();

  auto *chip = editor.findChild<QFrame *>(QStringLiteral("tagChip"));
  QVERIFY(chip);
  const CommonUi::TagStyle style = CommonUi::getTagStyle(QStringLiteral("ANIME"));
  const QImage shot = chip->grab().toImage();
  const int middle = shot.height() / 2;
  // The chip fill remains the tag's own tint, with a soft inset shade at its
  // edge instead of the tag palette's border colour.
  const QColor innerFill = shot.pixelColor(3, middle);
  QVERIFY(qAbs(innerFill.red() - style.bg.red()) <= 10);
  QVERIFY(qAbs(innerFill.green() - style.bg.green()) <= 10);
  QVERIFY(qAbs(innerFill.blue() - style.bg.blue()) <= 10);
  QVERIFY(shot.pixelColor(0, middle) != style.border);

  // The label is inked in the tag's own text colour, not the theme's body ink.
  auto *label = chip->findChild<QLabel *>();
  QVERIFY(label);
  QCOMPARE(label->palette().color(QPalette::WindowText).rgb(), style.text.rgb());

  // The badge is the same chip as a label: a QLabel reaches the style's frame
  // element too, so it fills and inks itself the same way.
  std::unique_ptr<QLabel> badge(CommonUi::createTagBadge(QStringLiteral("ANIME")));
  QVERIFY(badge);
  badge->show();
  QVERIFY(QTest::qWaitForWindowExposed(badge.get()));
  QCoreApplication::processEvents();
  const QImage badgeShot = badge->grab().toImage();
  const QColor badgeFill = badgeShot.pixelColor(3, badgeShot.height() / 2);
  QVERIFY(qAbs(badgeFill.red() - style.bg.red()) <= 10);
  QVERIFY(qAbs(badgeFill.green() - style.bg.green()) <= 10);
  QVERIFY(qAbs(badgeFill.blue() - style.bg.blue()) <= 10);
  QCOMPARE(badge->palette().color(QPalette::WindowText).rgb(), style.text.rgb());
}

QTEST_MAIN(FoundationTest)
#include "foundation_test.moc"
