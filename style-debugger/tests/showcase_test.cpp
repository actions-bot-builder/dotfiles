#include "tabs/dialogs_toasts_tab.h"
#include "tabs/views_delegates_tab.h"

#include <common-qt/hover_popover.h>
#include <common-qt/issue_log.h>
#include <common-qt/proxy_style.h>
#include <common-qt/theme.h>

#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QtTest>

#include <algorithm>

class ShowcaseTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void statusComboEditsTheTable();
  void hoverPopoverToggleAndDeactivation();
};

void ShowcaseTest::initTestCase() {
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::installProxyStyle(qApp);
}

void ShowcaseTest::statusComboEditsTheTable() {
  ViewsDelegatesTab tab;
  tab.resize(1300, 640);
  tab.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tab));

  auto *table = tab.findChild<QTableWidget *>();
  QVERIFY(table);
  const auto labels = tab.findChildren<QLabel *>();
  QVERIFY(std::any_of(labels.cbegin(), labels.cend(), [table](const QLabel *label) {
    return label->text() == QStringLiteral("Editable table cells:")
        && label->parentWidget() == table->parentWidget()
        && label->geometry().bottom() < table->geometry().top();
  }));
  const QBrush foreground = table->item(0, 2)->foreground();
  QVERIFY(foreground.style() != Qt::NoBrush);
  QVERIFY(foreground.color().isValid());
  auto *status = qobject_cast<QComboBox *>(table->cellWidget(0, 3));
  QVERIFY(status);
  QVERIFY(status->isVisible());
  QVERIFY(status->height() >= status->minimumSizeHint().height());
  QVERIFY(status->width() >= status->minimumSizeHint().width());
  QCOMPARE(status->currentText(), QStringLiteral("Running"));

  QTest::keyClick(status, Qt::Key_Down);
  QCOMPARE(status->currentText(), QStringLiteral("Ended"));
  QCOMPARE(table->item(0, 3)->text(), status->currentText());
  QCOMPARE(table->item(1, 3)->text(), QStringLiteral("Ended"));
}

void ShowcaseTest::hoverPopoverToggleAndDeactivation() {
  CommonUi::IssueLog issues;
  DialogsToastsTab tab(&issues);
  tab.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tab));
  auto buttons = tab.findChildren<QPushButton *>();
  auto button = std::find_if(buttons.cbegin(), buttons.cend(), [](const QPushButton *candidate) {
    return candidate->text() == QStringLiteral("Hover popover");
  });
  QVERIFY(button != buttons.cend());

  QTest::mouseClick(*button, Qt::LeftButton);
  auto *popover = tab.findChild<CommonUi::HoverPopover *>();
  QVERIFY(popover);
  QVERIFY(popover->isVisible());
  QTest::mouseClick(*button, Qt::LeftButton);
  QVERIFY(!popover->isVisible());

  QTest::mouseClick(*button, Qt::LeftButton);
  QVERIFY(popover->isVisible());
  QEvent deactivate(QEvent::WindowDeactivate);
  QCoreApplication::sendEvent(&tab, &deactivate);
  QVERIFY(!popover->isVisible());
}

QTEST_MAIN(ShowcaseTest)
#include "showcase_test.moc"
