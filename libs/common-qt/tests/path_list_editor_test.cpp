#include <common-qt/panel.h>
#include <common-qt/path_list_editor.h>
#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QAction>
#include <QScopeGuard>
#include <QStyle>
#include <QtTest>

#include <algorithm>

#include <cmath>

namespace {

QLineEdit *rowEditFor(const CommonUi::PathListEditor &editor, const QString &text) {
  for (auto *edit : editor.findChildren<QLineEdit *>()) {
    if (edit->text() == text) {
      return edit;
    }
  }
  return nullptr;
}

/// The delete affordance lives inside the row's editor as a trailing action, so
/// the trash icon sits in the field instead of in a button beside it.
QAction *removeActionFor(const CommonUi::PathListEditor &editor, const QString &text) {
  QLineEdit *edit = rowEditFor(editor, text);
  if (!edit) {
    return nullptr;
  }
  for (QAction *action : edit->actions()) {
    if (action->objectName() == QStringLiteral("pathListRemoveAction")) {
      return action;
    }
  }
  return nullptr;
}

} // namespace

class PathListEditorTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void roundTripsPathsAndTrimsEntries();
  void addPathSkipsEmptyAndDuplicates();
  void rowEditEmitsPathsChanged();
  void deleteButtonRemovesRow();
  void removeActionSitsInsideTheRowEditor();
  void removeActionTurnsThePointerIntoAHand();
  void editorsAndTheirIconsAreDense();
  void addRowButtonsTrackScaledControlHeight();
  void listModeRemoveDeletesSelection();
  void undoRedoRestoresAddedRows();
  void undoRedoRestoresRemovedRows();
  void undoRedoRestoresEditedText();
  void latestQueuedUndoRestoreWins();
  void editCancelsPendingUndoRestore();
  void ctrlZOnRowEditRevertsText();
  void installsUndoShortcuts();
  void modeSwitchKeepsPaths();
  void flagsMissingDirectories();
  void addInputCompletesPaths();
  void splitterResizeAdjustsContainingWindow();
  void splitterResizeGrowsADialogWithSiblingEditors();
  void listReservesTwoRowsWhateverItHolds();
  void rowsAndListSitInsidePanel();
};

void PathListEditorTest::initTestCase() {
  // The editor's own heights come from the shared style, so the test runs with
  // it installed at the default scale.
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::setUiScaleFactor(1.0);
  CommonUi::applyTheme(qApp);
}

void PathListEditorTest::roundTripsPathsAndTrimsEntries() {
  CommonUi::PathListEditor editor;
  QSignalSpy changed(&editor, &CommonUi::PathListEditor::pathsChanged);

  editor.setPaths({QStringLiteral(" /a "), QStringLiteral(""), QStringLiteral("/b")});
  QCOMPARE(editor.paths(), QStringList({QStringLiteral("/a"), QStringLiteral("/b")}));
  QCOMPARE(changed.count(), 0);
}

void PathListEditorTest::addPathSkipsEmptyAndDuplicates() {
  CommonUi::PathListEditor editor;
  QSignalSpy changed(&editor, &CommonUi::PathListEditor::pathsChanged);

  editor.addPath(QStringLiteral("/a"));
  editor.addPath(QStringLiteral(" /a "));
  editor.addPath(QStringLiteral("  "));
  editor.addPath(QStringLiteral("/b"));

  QCOMPARE(editor.paths(), QStringList({QStringLiteral("/a"), QStringLiteral("/b")}));
  QCOMPARE(changed.count(), 2);
  QCOMPARE(changed.last().first().toStringList(),
           QStringList({QStringLiteral("/a"), QStringLiteral("/b")}));
}

void PathListEditorTest::rowEditEmitsPathsChanged() {
  CommonUi::PathListEditor editor;
  editor.setPaths({QStringLiteral("/a")});
  QSignalSpy changed(&editor, &CommonUi::PathListEditor::pathsChanged);

  QLineEdit *rowEdit = nullptr;
  for (auto *edit : editor.findChildren<QLineEdit *>()) {
    if (edit->text() == QStringLiteral("/a")) {
      rowEdit = edit;
      break;
    }
  }
  QVERIFY(rowEdit);
  rowEdit->setText(QStringLiteral("/changed"));

  QCOMPARE(editor.paths(), QStringList({QStringLiteral("/changed")}));
  QCOMPARE(changed.count(), 1);
}

void PathListEditorTest::deleteButtonRemovesRow() {
  CommonUi::PathListEditor editor;
  editor.setPaths({QStringLiteral("/a"), QStringLiteral("/b")});
  QSignalSpy changed(&editor, &CommonUi::PathListEditor::pathsChanged);

  QAction *remove = removeActionFor(editor, QStringLiteral("/a"));
  QVERIFY(remove);
  QVERIFY(!remove->icon().isNull());
  // A bare bin glyph in the danger colour, not a filled chip and not the
  // theme's grey symbolic icon.
  const QImage chip = remove->icon().pixmap(QSize(CommonUi::smallControlHeight(),
                                                 CommonUi::smallControlHeight()), 1.0).toImage();
  const QColor red = CommonUi::themeColor(CommonUi::ColorRole::Error);
  int redPixels = 0;
  int transparentOnCentreRow = 0;
  for (int y = 0; y < chip.height(); ++y) {
    for (int x = 0; x < chip.width(); ++x) {
      const QColor pixel = chip.pixelColor(x, y);
      if (pixel.alpha() < 128) {
        if (y == chip.height() / 2) {
          ++transparentOnCentreRow;
        }
        continue;
      }
      if (std::abs(pixel.red() - red.red()) < 40 && std::abs(pixel.green() - red.green()) < 40
          && std::abs(pixel.blue() - red.blue()) < 40) {
        ++redPixels;
      }
    }
  }
  QVERIFY2(redPixels > 20, "the remove affordance is not inked in the danger colour");
  // A disc would be solid across its middle; the glyph leaves the field's
  // background showing through the can.
  QVERIFY2(transparentOnCentreRow > 3, "the affordance is still a filled chip");
  // Nothing sits beside the field any more: the affordance is inside it.
  for (auto *button : editor.findChildren<QPushButton *>()) {
    QVERIFY(button->toolTip() != QStringLiteral("Remove this folder"));
  }
  remove->trigger();

  QCOMPARE(editor.paths(), QStringList({QStringLiteral("/b")}));
  QCOMPARE(changed.count(), 1);
}

void PathListEditorTest::removeActionSitsInsideTheRowEditor() {
  CommonUi::PathListEditor editor;
  editor.setPaths({QStringLiteral("/tmp")});
  editor.resize(420, 240);
  editor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&editor));
  QApplication::processEvents();

  QLineEdit *edit = rowEditFor(editor, QStringLiteral("/tmp"));
  QVERIFY(edit);
  // No button beside the field: the affordance is the field's trailing action.
  QCOMPARE(edit->parentWidget()->findChildren<QPushButton *>().size(), 0);

  const QImage shot = edit->grab().toImage();
  const QColor red = CommonUi::themeColor(CommonUi::ColorRole::Error);
  int redPixels = 0;
  int rightmost = -1;
  for (int y = 0; y < shot.height(); ++y) {
    for (int x = 0; x < shot.width(); ++x) {
      const QColor pixel = shot.pixelColor(x, y);
      if (std::abs(pixel.red() - red.red()) < 40 && std::abs(pixel.green() - red.green()) < 40
          && std::abs(pixel.blue() - red.blue()) < 40) {
        ++redPixels;
        rightmost = std::max(rightmost, x);
      }
    }
  }
  QVERIFY2(redPixels > 20, "the row's remove chip is not painted inside the field");
  // Inside the field, at its trailing end (the editor's own padding follows).
  QVERIFY(rightmost > shot.width() - 40);
  QVERIFY(rightmost < shot.width() - 2);
}

void PathListEditorTest::undoRedoRestoresAddedRows() {
  CommonUi::PathListEditor editor;
  editor.setPaths({QStringLiteral("/a")});
  editor.addPath(QStringLiteral("/b"));
  QCOMPARE(editor.paths(), QStringList({QStringLiteral("/a"), QStringLiteral("/b")}));
  QVERIFY(editor.canUndo());

  editor.undo();
  QTRY_COMPARE(editor.paths(), QStringList({QStringLiteral("/a")}));
  QVERIFY(editor.canRedo());

  editor.redo();
  QTRY_COMPARE(editor.paths(), QStringList({QStringLiteral("/a"), QStringLiteral("/b")}));
}

void PathListEditorTest::undoRedoRestoresRemovedRows() {
  CommonUi::PathListEditor editor;
  editor.setPaths({QStringLiteral("/a"), QStringLiteral("/b")});

  QAction *remove = removeActionFor(editor, QStringLiteral("/a"));
  QVERIFY(remove);
  remove->trigger();
  QCOMPARE(editor.paths(), QStringList({QStringLiteral("/b")}));

  editor.undo();
  QTRY_COMPARE(editor.paths(), QStringList({QStringLiteral("/a"), QStringLiteral("/b")}));
  editor.redo();
  QTRY_COMPARE(editor.paths(), QStringList({QStringLiteral("/b")}));
}

void PathListEditorTest::undoRedoRestoresEditedText() {
  CommonUi::PathListEditor editor;
  editor.setPaths({QStringLiteral("/a")});

  QLineEdit *rowEdit = nullptr;
  for (auto *edit : editor.findChildren<QLineEdit *>()) {
    if (edit->text() == QStringLiteral("/a")) {
      rowEdit = edit;
      break;
    }
  }
  QVERIFY(rowEdit);
  rowEdit->setText(QStringLiteral("/changed"));
  QVERIFY(editor.canUndo());

  editor.undo();
  QCOMPARE(editor.paths(), QStringList({QStringLiteral("/a")}));
  editor.redo();
  QCOMPARE(editor.paths(), QStringList({QStringLiteral("/changed")}));
}

void PathListEditorTest::latestQueuedUndoRestoreWins() {
  CommonUi::PathListEditor editor;
  editor.setPaths({QStringLiteral("/a")});
  editor.addPath(QStringLiteral("/b"));
  editor.addPath(QStringLiteral("/c"));

  editor.undo();
  editor.undo();
  QTRY_COMPARE(editor.paths(), QStringList({QStringLiteral("/a")}));
  QVERIFY(editor.canRedo());
}

void PathListEditorTest::editCancelsPendingUndoRestore() {
  CommonUi::PathListEditor editor;
  editor.setPaths({QStringLiteral("/a")});
  editor.addPath(QStringLiteral("/b"));
  editor.undo();
  editor.setPaths({QStringLiteral("/edited")});

  QCoreApplication::processEvents();
  QCOMPARE(editor.paths(), QStringList({QStringLiteral("/edited")}));
}

void PathListEditorTest::ctrlZOnRowEditRevertsText() {
  CommonUi::PathListEditor editor;
  editor.setPaths({QStringLiteral("/a")});
  editor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&editor));

  QLineEdit *rowEdit = nullptr;
  for (auto *edit : editor.findChildren<QLineEdit *>()) {
    if (edit->text() == QStringLiteral("/a")) {
      rowEdit = edit;
      break;
    }
  }
  QVERIFY(rowEdit);
  rowEdit->setFocus();
  rowEdit->setText(QStringLiteral("/typed"));

  QTest::keyClick(rowEdit, Qt::Key_Z, Qt::ControlModifier);
  QCOMPARE(editor.paths(), QStringList({QStringLiteral("/a")}));
}

void PathListEditorTest::installsUndoShortcuts() {
  CommonUi::PathListEditor editor;
  bool hasUndo = false;
  bool hasRedo = false;
  for (const QShortcut *shortcut : editor.findChildren<QShortcut *>()) {
    hasUndo |= shortcut->key() == QKeySequence(QKeySequence::Undo);
    hasRedo |= shortcut->key() == QKeySequence(QStringLiteral("Ctrl+Shift+Z"));
  }
  QVERIFY(hasUndo);
  QVERIFY(hasRedo);
}

void PathListEditorTest::removeActionTurnsThePointerIntoAHand() {
  CommonUi::PathListEditor editor;
  editor.setPaths({QStringLiteral("/a")});
  editor.resize(420, 220);
  editor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&editor));
  QApplication::processEvents();

  QLineEdit *rowEdit = rowEditFor(editor, QStringLiteral("/a"));
  QVERIFY(rowEdit);
  QVERIFY2(rowEdit->hasMouseTracking(), "the row editor cannot see a hovering pointer");

  // The action's strip: one icon slot inset at the trailing edge.
  const QStyle *style = rowEdit->style();
  const int slot = style->pixelMetric(QStyle::PM_LineEditIconSize, nullptr, rowEdit)
      + 2 * style->pixelMetric(QStyle::PM_LineEditIconMargin, nullptr, rowEdit);
  const QPoint overBin(rowEdit->width() - slot / 2, rowEdit->height() / 2);
  QMouseEvent move(QEvent::MouseMove, QPointF(overBin), QPointF(overBin), Qt::NoButton,
                   Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(rowEdit, &move);
  QCOMPARE(rowEdit->cursor().shape(), Qt::PointingHandCursor);

  // Off the action the field is an editor again.
  QMouseEvent moveAway(QEvent::MouseMove, QPointF(20, 12), QPointF(20, 12), Qt::NoButton,
                       Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(rowEdit, &moveAway);
  QCOMPARE(rowEdit->cursor().shape(), Qt::IBeamCursor);
}

void PathListEditorTest::editorsAndTheirIconsAreDense() {
  // Every field in the editor is the compressed variant, so the row, the add
  // row and the buttons beside them all share the dense height, and the bin
  // action fills its slot instead of sitting small inside it.
  CommonUi::PathListEditor editor;
  editor.setPaths({QStringLiteral("/a")});
  QLineEdit *rowEdit = rowEditFor(editor, QStringLiteral("/a"));
  QVERIFY(rowEdit);
  QCOMPARE(rowEdit->sizeHint().height(), CommonUi::smallControlHeight());
  QCOMPARE(rowEdit->style()->pixelMetric(QStyle::PM_LineEditIconSize, nullptr, rowEdit),
           CommonUi::smallControlHeight());

  for (auto *button : editor.findChildren<QPushButton *>()) {
    if (button->toolTip() == QStringLiteral("Browse filesystem for folder…")
        || button->toolTip() == QStringLiteral("Add folder to the list")) {
      QCOMPARE(button->size(), QSize(CommonUi::smallControlHeight(), CommonUi::smallControlHeight()));
    }
  }
}

void PathListEditorTest::addRowButtonsTrackScaledControlHeight() {
  const qreal previousScale = CommonUi::uiScaleFactor();
  const auto restoreScale = qScopeGuard([previousScale]() {
    CommonUi::setUiScaleFactor(previousScale);
    CommonUi::applyTheme(qApp);
  });
  Q_UNUSED(restoreScale);
  CommonUi::setUiScaleFactor(1.25);
  CommonUi::applyTheme(qApp);

  CommonUi::PathListEditor editor;
  editor.setPaths({QStringLiteral("/tmp")});
  editor.resize(480, 320);
  editor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&editor));
  QApplication::processEvents();

  const int expectedHeight = CommonUi::smallControlHeight();
  QVERIFY2(expectedHeight > 24, "the test needs a scale that changes the dense height");
  QLineEdit *input = editor.input();
  QVERIFY(input);
  QCOMPARE(input->height(), expectedHeight);

  int iconButtons = 0;
  for (auto *button : editor.findChildren<QPushButton *>()) {
    if (button->toolTip() == QStringLiteral("Browse filesystem for folder…")
        || button->toolTip() == QStringLiteral("Add folder to the list")) {
      QCOMPARE(button->height(), input->height());
      QCOMPARE(button->width(), button->height());
      ++iconButtons;
    }
  }
  QCOMPARE(iconButtons, 2);

  editor.setDisplayMode(CommonUi::PathListEditor::DisplayMode::List);
  QPushButton *removeBtn = nullptr;
  for (auto *button : editor.findChildren<QPushButton *>()) {
    if (button->text() == QStringLiteral("- Remove")) {
      removeBtn = button;
      break;
    }
  }
  QVERIFY(removeBtn);
  QTRY_COMPARE(removeBtn->height(), input->height());
}

void PathListEditorTest::listModeRemoveDeletesSelection() {
  CommonUi::PathListEditor editor;
  editor.setDisplayMode(CommonUi::PathListEditor::DisplayMode::List);
  editor.setPaths({QStringLiteral("/a"), QStringLiteral("/b")});
  QSignalSpy changed(&editor, &CommonUi::PathListEditor::pathsChanged);

  auto *list = editor.findChild<QListWidget *>();
  QVERIFY(list);
  list->setCurrentRow(0);

  QPushButton *removeBtn = nullptr;
  for (auto *button : editor.findChildren<QPushButton *>()) {
    if (button->text() == QStringLiteral("- Remove")) {
      removeBtn = button;
      break;
    }
  }
  QVERIFY(removeBtn);
  removeBtn->click();

  QCOMPARE(editor.paths(), QStringList({QStringLiteral("/b")}));
  QCOMPARE(changed.count(), 1);
}

void PathListEditorTest::modeSwitchKeepsPaths() {
  CommonUi::PathListEditor editor;
  editor.setPaths({QStringLiteral("/a"), QStringLiteral("/b")});
  editor.setDisplayMode(CommonUi::PathListEditor::DisplayMode::List);
  QCOMPARE(editor.paths(), QStringList({QStringLiteral("/a"), QStringLiteral("/b")}));
  editor.setDisplayMode(CommonUi::PathListEditor::DisplayMode::Rows);
  QCOMPARE(editor.paths(), QStringList({QStringLiteral("/a"), QStringLiteral("/b")}));
}

void PathListEditorTest::flagsMissingDirectories() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString missing = temp.filePath(QStringLiteral("nope"));

  CommonUi::PathListEditor editor;
  editor.setPaths({temp.path(), missing});

  const auto edits = editor.findChildren<QLineEdit *>();
  QVERIFY(edits.size() >= 2);
  bool sawValid = false;
  bool sawMissing = false;
  for (auto *edit : edits) {
    sawValid |= edit->toolTip().startsWith(QStringLiteral("Valid directory:"));
    sawMissing |= edit->toolTip().startsWith(QStringLiteral("Path does not exist"));
  }
  QVERIFY(sawValid);
  QVERIFY(sawMissing);
}

void PathListEditorTest::addInputCompletesPaths() {
  CommonUi::PathListEditor editor;
  QVERIFY(editor.input());
  QVERIFY(editor.input()->completer());
}

void PathListEditorTest::splitterResizeAdjustsContainingWindow() {
  CommonUi::PathListEditor editor;
  editor.setResizeWindowWithView(true);
  editor.resize(480, 360);
  editor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&editor));

  auto *splitter = editor.findChild<QSplitter *>();
  QVERIFY(splitter);
  QVERIFY(splitter->count() >= 2);
  QWidget *handle = splitter->handle(1);
  QVERIFY(handle);

  const int initialWindowHeight = editor.height();
  const QPoint start = handle->rect().center();
  const QPoint startGlobal = handle->mapToGlobal(start);
  QMouseEvent press(QEvent::MouseButtonPress, QPointF(start), QPointF(startGlobal), Qt::LeftButton,
                    Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(handle, &press);
  const QPoint growGlobal = startGlobal + QPoint(0, 36);
  QMouseEvent grow(QEvent::MouseMove, QPointF(handle->mapFromGlobal(growGlobal)),
                   QPointF(growGlobal), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(handle, &grow);
  QApplication::processEvents();
  QCOMPARE(editor.height(), initialWindowHeight + 36);

  const QPoint shrinkGlobal = startGlobal;
  QMouseEvent shrink(QEvent::MouseMove, QPointF(handle->mapFromGlobal(shrinkGlobal)),
                     QPointF(shrinkGlobal), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(handle, &shrink);
  QApplication::processEvents();
  QCOMPARE(editor.height(), initialWindowHeight);
  QMouseEvent release(QEvent::MouseButtonRelease, QPointF(handle->mapFromGlobal(shrinkGlobal)),
                      QPointF(shrinkGlobal), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(handle, &release);
}

// A list of one row must not reserve a tall pane, and a long list must not make
// the field taller than the floor: settings tabs pair these fields with text
// editors, so the height beyond two rows belongs to the splitter above the add
// row. Every pane then starts at a comparable size and is resized on its own.
void PathListEditorTest::listReservesTwoRowsWhateverItHolds() {
  CommonUi::PathListEditor editor;
  editor.setPaths({QStringLiteral("/a")});
  editor.resize(480, 320);
  editor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&editor));

  auto *scroll = editor.findChild<QScrollArea *>();
  QVERIFY(scroll);
  const int floorHeight = scroll->minimumHeight();
  const int rowHeight = CommonUi::smallControlHeight();
  QVERIFY2(floorHeight >= 2 * rowHeight, "the field has to show two rows without dragging");
  QVERIFY2(floorHeight < 3 * rowHeight, "a taller list is the splitter's job, not the floor");

  editor.setPaths({QStringLiteral("/a"), QStringLiteral("/b"), QStringLiteral("/c"),
                   QStringLiteral("/d"), QStringLiteral("/e")});
  QApplication::processEvents();
  QCOMPARE(scroll->minimumHeight(), floorHeight);
}

// Settings dialogs stack several editors in one tab. Growing the top editor's
// list has to grow the dialog, otherwise the pane's minimum height fights the
// layout and the handle stops moving.
void PathListEditorTest::splitterResizeGrowsADialogWithSiblingEditors() {
  QDialog dialog;
  auto *layout = new QVBoxLayout(&dialog);
  auto *first = new CommonUi::PathListEditor(QStringLiteral("First"), QString(), &dialog);
  auto *second = new CommonUi::PathListEditor(QStringLiteral("Second"), QString(), &dialog);
  first->setResizeWindowWithView(true);
  second->setResizeWindowWithView(true);
  layout->addWidget(first, 1);
  layout->addWidget(second, 1);

  dialog.resize(700, 700);
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));
  QApplication::processEvents();

  auto *splitter = first->findChild<QSplitter *>();
  QVERIFY(splitter);
  QWidget *handle = splitter->handle(1);
  QVERIFY(handle);

  const int initialDialogHeight = dialog.height();
  const int initialListHeight = splitter->sizes().value(0);
  const QPoint startGlobal = handle->mapToGlobal(handle->rect().center());
  QMouseEvent press(QEvent::MouseButtonPress, handle->rect().center().toPointF(),
                    startGlobal.toPointF(), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(handle, &press);

  const QPoint growGlobal = startGlobal + QPoint(0, 36);
  QMouseEvent grow(QEvent::MouseMove, handle->mapFromGlobal(growGlobal).toPointF(),
                   growGlobal.toPointF(), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(handle, &grow);
  QApplication::processEvents();
  QCOMPARE(dialog.height(), initialDialogHeight + 36);
  QCOMPARE(splitter->sizes().value(0), initialListHeight + 36);

  QMouseEvent release(QEvent::MouseButtonRelease, handle->mapFromGlobal(growGlobal).toPointF(),
                      growGlobal.toPointF(), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(handle, &release);
}

void PathListEditorTest::rowsAndListSitInsidePanel() {
  CommonUi::PathListEditor editor;
  editor.setPaths({QStringLiteral("/a")});
  editor.resize(480, 320);
  editor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&editor));
  QApplication::processEvents();

  const auto panels = editor.findChildren<CommonUi::Panel *>();
  QCOMPARE(panels.size(), 2);
  auto *rowsPanel = qobject_cast<CommonUi::Panel *>(
      editor.findChild<QWidget *>(QStringLiteral("pathListRowsPanel")));
  auto *listPanel = qobject_cast<CommonUi::Panel *>(
      editor.findChild<QWidget *>(QStringLiteral("pathListItemsPanel")));
  QVERIFY(rowsPanel);
  QVERIFY(listPanel);
  QCOMPARE(CommonUi::styleVariant(rowsPanel), CommonUi::StyleVariant::Panel);
  QCOMPARE(CommonUi::styleVariant(listPanel), CommonUi::StyleVariant::Panel);
  QVERIFY(rowsPanel->isVisible());
  QVERIFY(!listPanel->isVisible());

  auto *scroll = rowsPanel->findChild<QScrollArea *>();
  QVERIFY(scroll);
  auto *rows = rowsPanel->findChild<QWidget *>(QStringLiteral("pathListRows"));
  QVERIFY(rows);
  QVERIFY(!rows->autoFillBackground());
  QCOMPARE(rowsPanel->contentLayout()->count(), 1);
  QCOMPARE(rowsPanel->contentLayout()->itemAt(0)->widget(), scroll);

  editor.setDisplayMode(CommonUi::PathListEditor::DisplayMode::List);
  QApplication::processEvents();
  QVERIFY(!rowsPanel->isVisible());
  QVERIFY(listPanel->isVisible());
  QVERIFY(listPanel->findChild<QListWidget *>());
}

QTEST_MAIN(PathListEditorTest)
#include "path_list_editor_test.moc"
