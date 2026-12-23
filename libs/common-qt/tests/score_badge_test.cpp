#include <common-qt/score_badge.h>

#include <common-qt/proxy_style.h>
#include <common-qt/style_contract.h>
#include <common-qt/theme.h>

#include <QHash>
#include <QImage>
#include <QScopeGuard>
#include <QStyleFactory>
#include <QTemporaryDir>
#include <QtTest>

namespace {

QColor dominantColor(const QImage &image) {
  QHash<QRgb, int> counts;
  for (int y = 0; y < image.height(); ++y) {
    for (int x = 0; x < image.width(); ++x) {
      ++counts[image.pixel(x, y)];
    }
  }
  QRgb dominant = 0;
  int dominantCount = 0;
  for (auto it = counts.cbegin(); it != counts.cend(); ++it) {
    if (it.value() > dominantCount) {
      dominant = it.key();
      dominantCount = it.value();
    }
  }
  return QColor::fromRgb(dominant);
}

} // namespace

class ScoreBadgeTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void cleanupTestCase();
  void setScoreShowsTextAndPalette();
  void changingScoreRepaintsThePalette();
  void themeChangeRepaintsTheVisibleBadge();

private:
  QTemporaryDir m_configHome;
  QByteArray m_previousConfigHome;
  bool m_hadConfigHome = false;
};

void ScoreBadgeTest::initTestCase() {
  QVERIFY(m_configHome.isValid());
  m_hadConfigHome = qEnvironmentVariableIsSet("XDG_CONFIG_HOME");
  m_previousConfigHome = qgetenv("XDG_CONFIG_HOME");
  qputenv("XDG_CONFIG_HOME", m_configHome.path().toUtf8());
  QVERIFY(CommonUi::saveThemeConfig(CommonUi::defaultThemeConfig()));
  CommonUi::applyTheme(qApp);
}

void ScoreBadgeTest::cleanupTestCase() {
  CommonUi::themeWatcher().stop();
  if (m_hadConfigHome) {
    qputenv("XDG_CONFIG_HOME", m_previousConfigHome);
  } else {
    qunsetenv("XDG_CONFIG_HOME");
  }
}

void ScoreBadgeTest::setScoreShowsTextAndPalette() {
  CommonUi::ScoreBadge badge;
  badge.setScore(8.7, QStringLiteral("8.7 / 10"));

  QCOMPARE(badge.text(), QStringLiteral("8.7 / 10"));
  QCOMPARE(badge.score(), 8.7);
  QCOMPARE(badge.property(CommonUi::StyleProperties::Fill).value<QColor>(),
           CommonUi::scoreColor(8.7));
  QCOMPARE(badge.property(CommonUi::StyleProperties::Ink).value<QColor>(),
           CommonUi::scoreInkColor(8.7));
}

void ScoreBadgeTest::changingScoreRepaintsThePalette() {
  CommonUi::ScoreBadge badge;
  badge.setScore(2.0, QStringLiteral("2.0"));
  const QColor low = badge.property(CommonUi::StyleProperties::Fill).value<QColor>();

  badge.setScore(9.6, QStringLiteral("9.6"));
  const QColor high = badge.property(CommonUi::StyleProperties::Fill).value<QColor>();

  // The default palette separates a poor score from an excellent one; if the
  // badge kept the first fill, both reads would return the same colour.
  QVERIFY2(low != high, "score badge did not repaint for the new rating");
  QCOMPARE(high, CommonUi::scoreColor(9.6));
}

void ScoreBadgeTest::themeChangeRepaintsTheVisibleBadge() {
#ifdef COMMONUI_TEST_STYLE_PLUGIN
  QStyle *pluginStyle = QStyleFactory::create(CommonUi::ProxyStyle::styleKey());
  QVERIFY(pluginStyle);
  qApp->setStyle(pluginStyle);
  const auto refreshTheme = []() {
    return QMetaObject::invokeMethod(qApp->style(), "refreshTheme");
  };
#else
  auto *style = CommonUi::proxyStyle(qApp);
  QVERIFY(style);
  const auto refreshTheme = [style]() {
    style->refreshTheme();
    return true;
  };
#endif

  const QColor initialColor(QStringLiteral("#3274a1"));
  const QColor changedColor(QStringLiteral("#e738d8"));
  CommonUi::ThemeConfig config = CommonUi::defaultThemeConfig();
  config.scoreColors = {{8.0, initialColor}};
  QVERIFY(CommonUi::saveThemeConfig(config));

  const auto restoreTheme = qScopeGuard([&]() {
    CommonUi::saveThemeConfig(CommonUi::defaultThemeConfig());
    refreshTheme();
  });
  QVERIFY(refreshTheme());

  CommonUi::ScoreBadge badge;
  badge.setScore(8.7, QStringLiteral("8.7 / 10"));
  badge.resize(badge.sizeHint());
  badge.show();
  QApplication::processEvents();
  const QImage initialImage = badge.grab().toImage();
  QVERIFY(!initialImage.isNull());
  QCOMPARE(badge.property(CommonUi::StyleProperties::Fill).value<QColor>(), initialColor);

  config.scoreColors[8.0] = changedColor;
  QVERIFY(CommonUi::saveThemeConfig(config));
  QVERIFY(refreshTheme());
  QApplication::processEvents();

  const QImage changedImage = badge.grab().toImage();
  QVERIFY(!changedImage.isNull());
  QCOMPARE(badge.property(CommonUi::StyleProperties::Fill).value<QColor>(), changedColor);
  QVERIFY(dominantColor(initialImage) != dominantColor(changedImage));
  QCOMPARE(badge.text(), QStringLiteral("8.7 / 10"));
  QCOMPARE(badge.score(), 8.7);
}

QTEST_MAIN(ScoreBadgeTest)
#include "score_badge_test.moc"
