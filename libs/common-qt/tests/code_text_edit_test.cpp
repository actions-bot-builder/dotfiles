#include <common-qt/code_text_edit.h>
#include <common-qt/find_bar.h>

#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetricsF>
#include <QImage>
#include <QtTest>

class CodeTextEditTest : public QObject {
  Q_OBJECT

private slots:
  void ctrlFOpensItsOwnFindBar();
  void findBarOwnsCtrlFAndEscapeWhileFocused();
  void windowShortcutKeepsCtrlFOutsideTheEditor();
  void ctrlCCopiesSelectedTextOverridingWindowShortcut();
  void usesTheSharedCodeFont();
  void tabsAreThreeSpacesWide();
  void whitespaceMarkersCanBeEnabledAndDisabled();
};

namespace {

/// A window with the editor plus one plain field, and a window-scoped Ctrl+F
/// shortcut that counts how often it wins the key.
struct Host {
  QWidget window;
  CommonUi::CodeTextEdit *editor = nullptr;
  QLineEdit *outside = nullptr;
  int windowFindCount = 0;
};

void build(Host &host) {
  auto *layout = new QVBoxLayout(&host.window);
  host.editor = new CommonUi::CodeTextEdit(&host.window);
  host.editor->setPlainText(QStringLiteral("alpha\nbeta\nBETA\n"));
  host.outside = new QLineEdit(&host.window);
  layout->addWidget(host.editor, 1);
  layout->addWidget(host.outside);

  auto *shortcut = new QShortcut(QKeySequence::Find, &host.window);
  shortcut->setContext(Qt::WindowShortcut);
  QObject::connect(shortcut, &QShortcut::activated, &host.window,
                   [&host]() { ++host.windowFindCount; });

  host.window.resize(480, 360);
  host.window.show();
}

} // namespace

void CodeTextEditTest::ctrlFOpensItsOwnFindBar() {
  Host host;
  build(host);
  QVERIFY(QTest::qWaitForWindowExposed(&host.window));

  host.editor->setFocus();
  QApplication::processEvents();
  QTRY_VERIFY(host.editor->hasFocus());

  QTest::keyClick(host.editor, Qt::Key_F, Qt::ControlModifier);
  QApplication::processEvents();

  CommonUi::FindBar *bar = host.editor->findChild<CommonUi::FindBar *>();
  QVERIFY(bar);
  QVERIFY(bar->isVisible());
  QCOMPARE(bar->target(), static_cast<QPlainTextEdit *>(host.editor));
  QCOMPARE(host.windowFindCount, 0);

  // The search is case-insensitive and starts at the caret.
  auto *edit = bar->findChild<QLineEdit *>(QStringLiteral("findEdit"));
  QVERIFY(edit);
  edit->setText(QStringLiteral("beta"));
  QTRY_COMPARE_WITH_TIMEOUT(bar->matchCount(), 2, 2000);
  QCOMPARE(host.editor->textCursor().selectedText(), QStringLiteral("beta"));
}

void CodeTextEditTest::findBarOwnsCtrlFAndEscapeWhileFocused() {
  Host host;
  build(host);
  QVERIFY(QTest::qWaitForWindowExposed(&host.window));

  host.editor->showFindBar();
  auto *bar = host.editor->findChild<CommonUi::FindBar *>();
  QVERIFY(bar);
  auto *edit = bar->findChild<QLineEdit *>(QStringLiteral("findEdit"));
  QVERIFY(edit);
  QTRY_VERIFY(edit->hasFocus());

  // Ctrl+F in the popup keeps the keyboard there instead of opening the
  // window's own search.
  edit->setText(QStringLiteral("alpha"));
  QTest::keyClick(edit, Qt::Key_F, Qt::ControlModifier);
  QApplication::processEvents();
  QCOMPARE(host.windowFindCount, 0);
  QVERIFY(edit->hasFocus());

  // Escape closes the popup, not the window.
  QTest::keyClick(edit, Qt::Key_Escape);
  QApplication::processEvents();
  QVERIFY(!bar->isVisible());
  QVERIFY(host.editor->hasFocus());
  QVERIFY(host.window.isVisible());
}

void CodeTextEditTest::windowShortcutKeepsCtrlFOutsideTheEditor() {
  Host host;
  build(host);
  QVERIFY(QTest::qWaitForWindowExposed(&host.window));

  host.outside->setFocus();
  QApplication::processEvents();
  QTRY_VERIFY(host.outside->hasFocus());

  QTest::keyClick(host.outside, Qt::Key_F, Qt::ControlModifier);
  QApplication::processEvents();
  QCOMPARE(host.windowFindCount, 1);

  CommonUi::FindBar *bar = host.editor->findChild<CommonUi::FindBar *>();
  QVERIFY(!bar || !bar->isVisible());
}

void CodeTextEditTest::ctrlCCopiesSelectedTextOverridingWindowShortcut() {
  Host host;
  build(host);
  host.editor->setReadOnly(true);
  QVERIFY(QTest::qWaitForWindowExposed(&host.window));

  int windowCopyCount = 0;
  auto *shortcut = new QShortcut(QKeySequence::Copy, &host.window);
  shortcut->setContext(Qt::WindowShortcut);
  QObject::connect(shortcut, &QShortcut::activated, &host.window,
                   [&windowCopyCount]() { ++windowCopyCount; });

  host.editor->setFocus();
  QApplication::processEvents();
  QTRY_VERIFY(host.editor->hasFocus());

  // Without selection, the window shortcut triggers.
  QApplication::clipboard()->clear();
  QTest::keyClick(host.editor, Qt::Key_C, Qt::ControlModifier);
  QApplication::processEvents();
  QCOMPARE(windowCopyCount, 1);
  QVERIFY(QApplication::clipboard()->text().isEmpty());

  QTextCursor cursor = host.editor->textCursor();
  cursor.setPosition(0);
  cursor.setPosition(5, QTextCursor::KeepAnchor);
  host.editor->setTextCursor(cursor);
  QCOMPARE(host.editor->textCursor().selectedText(), QStringLiteral("alpha"));

  QTest::keyClick(host.editor, Qt::Key_C, Qt::ControlModifier);
  QApplication::processEvents();
  QCOMPARE(windowCopyCount, 1);
  QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("alpha"));
}

void CodeTextEditTest::usesTheSharedCodeFont() {
  // The editor owns the code face: a caller that never styled it still gets
  // the shared monospace, and a view stylesheet cannot fall back to whatever
  // fontconfig calls "monospace".
  CommonUi::CodeTextEdit editor;
  editor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&editor));

  const QFontInfo resolved(editor.font());
  const QFont fallbackFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
  const QString fallback = QFontInfo(fallbackFont).family();
  const QString family = resolved.family();
  QVERIFY2(family == CommonUi::codeFontFamily() || family == fallback, qPrintable(family));
  const QFontMetricsF metrics(editor.font());
  QVERIFY(qAbs(metrics.horizontalAdvance(QStringLiteral("iiii")) -
               metrics.horizontalAdvance(QStringLiteral("WWWW"))) < 0.01);
  QCOMPARE(QFontInfo(editor.document()->defaultFont()).family(), family);
}

void CodeTextEditTest::tabsAreThreeSpacesWide() {
  CommonUi::CodeTextEdit editor;
  editor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&editor));

  const QFontMetricsF metrics(editor.font());
  const qreal expected = metrics.horizontalAdvance(QLatin1Char(' ')) * 3.0;
  QVERIFY2(qAbs(editor.tabStopDistance() - expected) < 0.01,
           qPrintable(QStringLiteral("tab stop %1, expected %2")
                          .arg(editor.tabStopDistance())
                          .arg(expected)));
}

void CodeTextEditTest::whitespaceMarkersCanBeEnabledAndDisabled() {
  CommonUi::CodeTextEdit editor;
  editor.setLineNumbersVisible(false);
  editor.setFocusPolicy(Qt::NoFocus);
  editor.setPlainText(QStringLiteral("one two"));
  editor.resize(480, 120);
  editor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&editor));
  QVERIFY(!editor.whitespaceVisible());

  const auto changedPixels = [](const QImage &left, const QImage &right) {
    if (left.size() != right.size()) {
      return -1;
    }
    int changed = 0;
    for (int y = 0; y < left.height(); ++y) {
      for (int x = 0; x < left.width(); ++x) {
        changed += left.pixel(x, y) != right.pixel(x, y);
      }
    }
    return changed;
  };

  const QImage spacesHidden = editor.viewport()->grab().toImage();
  editor.setWhitespaceVisible(true);
  QVERIFY(editor.whitespaceVisible());
  QTRY_VERIFY_WITH_TIMEOUT(
      changedPixels(spacesHidden, editor.viewport()->grab().toImage()) > 0, 1000);
  QCOMPARE(editor.toPlainText(), QStringLiteral("one two"));

  editor.setWhitespaceVisible(false);
  QTRY_COMPARE_WITH_TIMEOUT(editor.viewport()->grab().toImage(), spacesHidden, 1000);
  editor.setPlainText(QStringLiteral("one\ttwo"));
  const QImage tabsHidden = editor.viewport()->grab().toImage();
  editor.setWhitespaceVisible(true);
  QTRY_VERIFY_WITH_TIMEOUT(changedPixels(tabsHidden, editor.viewport()->grab().toImage()) > 0,
                           1000);
  QCOMPARE(editor.toPlainText(), QStringLiteral("one\ttwo"));
}

QTEST_MAIN(CodeTextEditTest)
#include "code_text_edit_test.moc"
