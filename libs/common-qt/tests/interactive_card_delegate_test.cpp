#include <common-qt/interactive_card_delegate.h>

#include <common-qt/widgets.h>
#include <QSignalSpy>
#include <QtTest>

/// Left half of every row is one action; the right half is plain card area.
class TestCardDelegate : public CommonUi::InteractiveCardDelegate {
public:
  explicit TestCardDelegate(QObject *parent = nullptr)
      : CommonUi::InteractiveCardDelegate(parent) {}

  QVector<CommonUi::CardAction>
  actionAreas(const QStyleOptionViewItem &option,
              const QModelIndex &index) const override {
    if (!index.isValid()) {
      return {};
    }
    CommonUi::CardAction action;
    action.rect = option.rect.adjusted(0, 0, -option.rect.width() / 2, 0);
    action.actionId = 42;
    return {action};
  }

  QSize sizeHint(const QStyleOptionViewItem &,
                 const QModelIndex &) const override {
    return QSize(200, 40);
  }

  void hoveredActionChanged(const QModelIndex &index, int actionId,
                            const QPoint &, QWidget *) override {
    ++hoverChanges;
    lastHoveredIndex = index;
    lastAction = actionId;
  }

  int hoverChanges = 0;
  int lastAction = -1;
  QModelIndex lastHoveredIndex;
};

class InteractiveCardDelegateTest : public QObject {
  Q_OBJECT

private slots:
  void init();
  void cleanup();

  void hoverTracksActionAndClearsOnLeave();
  void clickOnActionEmitsActionClicked();
  void clickOutsideActionFallsThroughToSelection();

private:
  QStandardItemModel *m_model = nullptr;
  QListView *m_view = nullptr;
  TestCardDelegate *m_delegate = nullptr;
};

void InteractiveCardDelegateTest::init() {
  m_model = new QStandardItemModel(this);
  m_model->appendRow(new QStandardItem(QStringLiteral("First")));
  m_model->appendRow(new QStandardItem(QStringLiteral("Second")));

  m_view = new QListView;
  // Views only forward pointer moves when the viewport tracks the mouse.
  m_view->setMouseTracking(true);
  m_view->setModel(m_model);
  m_delegate = new TestCardDelegate(m_view);
  m_view->setItemDelegate(m_delegate);
  m_view->resize(220, 120);
  m_view->show();
  QVERIFY(QTest::qWaitForWindowExposed(m_view));
}

void InteractiveCardDelegateTest::cleanup() {
  delete m_view;
  m_view = nullptr;
  delete m_model;
  m_model = nullptr;
  m_delegate = nullptr;
}

void InteractiveCardDelegateTest::hoverTracksActionAndClearsOnLeave() {
  const QRect rect = m_view->visualRect(m_model->index(0, 0));
  QVERIFY(rect.isValid());

  const auto hoverAt = [this](const QPoint &local) {
    QMouseEvent event(QEvent::MouseMove, QPointF(local),
                      QPointF(m_view->viewport()->mapToGlobal(local)),
                      Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(m_view->viewport(), &event);
    QApplication::processEvents();
  };

  hoverAt(rect.topLeft() +
          QPoint(rect.width() / 4, rect.height() / 2));
  QTRY_COMPARE(m_delegate->hoveredActionId(), 42);
  QCOMPARE(m_delegate->hoveredIndex(), m_model->index(0, 0));
  QCOMPARE(m_delegate->lastAction, 42);
  QVERIFY(m_delegate->hoverChanges >= 1);

  hoverAt(rect.topLeft() +
          QPoint(rect.width() * 3 / 4, rect.height() / 2));
  QTRY_COMPARE(m_delegate->hoveredActionId(), -1);
  QCOMPARE(m_delegate->lastAction, -1);
}

void InteractiveCardDelegateTest::clickOnActionEmitsActionClicked() {
  QSignalSpy clicked(m_delegate, &CommonUi::InteractiveCardDelegate::actionClicked);
  const QRect rect = m_view->visualRect(m_model->index(0, 0));

  QTest::mouseClick(m_view->viewport(), Qt::LeftButton, Qt::NoModifier,
                    rect.topLeft() + QPoint(rect.width() / 4, rect.height() / 2));

  QCOMPARE(clicked.count(), 1);
  const QList<QVariant> arguments = clicked.takeFirst();
  QCOMPARE(arguments.at(0).toModelIndex().row(), 0);
  QCOMPARE(arguments.at(1).toInt(), 42);
}

void InteractiveCardDelegateTest::clickOutsideActionFallsThroughToSelection() {
  QSignalSpy clicked(m_delegate, &CommonUi::InteractiveCardDelegate::actionClicked);
  const QRect rect = m_view->visualRect(m_model->index(0, 0));

  QTest::mouseClick(m_view->viewport(), Qt::LeftButton, Qt::NoModifier,
                    rect.topLeft() + QPoint(rect.width() * 3 / 4, rect.height() / 2));

  QCOMPARE(clicked.count(), 0);
  QCOMPARE(m_view->currentIndex().row(), 0);
}

QTEST_MAIN(InteractiveCardDelegateTest)
#include "interactive_card_delegate_test.moc"
