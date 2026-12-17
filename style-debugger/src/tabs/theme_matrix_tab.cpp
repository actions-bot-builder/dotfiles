#include "tabs/theme_matrix_tab.h"
#include <common-qt/proxy_style.h>
#include <common-qt/score_badge.h>
#include <common-qt/ui.h>


#include <common-qt/widgets.h>

namespace {

double linearChannel(double srgb) {
  return srgb <= 0.03928 ? srgb / 12.92 : std::pow((srgb + 0.055) / 1.055, 2.4);
}

double relativeLuminance(const QColor &color) {
  return 0.2126 * linearChannel(color.redF()) + 0.7152 * linearChannel(color.greenF()) +
         0.0722 * linearChannel(color.blueF());
}

double calculateContrastRatio(const QColor &c1, const QColor &c2) {
  const double l1 = relativeLuminance(c1);
  const double l2 = relativeLuminance(c2);
  const double lighter = std::max(l1, l2);
  const double darker = std::min(l1, l2);
  return (lighter + 0.05) / (darker + 0.05);
}

} // namespace

ThemeMatrixTab::ThemeMatrixTab(QWidget *parent) : QScrollArea(parent) {
  setWidgetResizable(true);
  setupUi();
}

void ThemeMatrixTab::setupUi() {
  auto *container = new QWidget(this);
  auto *layout = new QVBoxLayout(container);
  layout->setContentsMargins(14, 14, 14, 14);
  layout->setSpacing(14);

  auto *scoreGroup = new QGroupBox(
      QStringLiteral("Score Color Ramp && Contrast Interpolation (0.0 – 10.0)"), container);
  auto *scoreLayout = new QVBoxLayout(scoreGroup);

  auto *sliderRow = new QHBoxLayout();
  sliderRow->addWidget(new QLabel(QStringLiteral("Adjust Rating:"), scoreGroup));
  m_scoreSlider = new QSlider(Qt::Horizontal, scoreGroup);
  m_scoreSlider->setRange(0, 100);
  m_scoreSlider->setValue(75);
  sliderRow->addWidget(m_scoreSlider, 1);

  m_scoreValueLabel = new QLabel(QStringLiteral("7.5 / 10.0"), scoreGroup);
  CommonUi::setThemedStyleSheet(m_scoreValueLabel,
      QStringLiteral("font-weight: bold; font-size: @font-base; min-width: 80px;"));
  sliderRow->addWidget(m_scoreValueLabel);

  m_scoreBadge = new CommonUi::ScoreBadge(scoreGroup);
  m_scoreBadge->setFixedSize(64, 28);
  m_scoreBadge->setScore(7.5, QStringLiteral(" ★ 7.5 "));
  sliderRow->addWidget(m_scoreBadge);
  scoreLayout->addLayout(sliderRow);

  connect(m_scoreSlider, &QSlider::valueChanged, this, &ThemeMatrixTab::onScoreSliderChanged);
  if (CommonUi::ProxyStyle *style = CommonUi::proxyStyle(qApp)) {
    connect(style, &CommonUi::ProxyStyle::themeChanged, this,
            [this]() { onScoreSliderChanged(m_scoreSlider->value()); });
  }
  onScoreSliderChanged(m_scoreSlider->value());
  layout->addWidget(scoreGroup);

  auto *tagsGroup =
      new QGroupBox(QStringLiteral("Tag Style Semantic Hashing && Dynamic Preview"), container);
  auto *tagsLayout = new QVBoxLayout(tagsGroup);

  auto *tagInputRow = new QHBoxLayout();
  tagInputRow->addWidget(new QLabel(QStringLiteral("Type Any Tag:"), tagsGroup));
  auto *customTagInput = new QLineEdit(tagsGroup);
  customTagInput->setPlaceholderText(
      QStringLiteral("Type any tag to view its deterministic palette…"));
  auto *dynamicTagChip = new QLabel(QStringLiteral(" PREVIEW "), tagsGroup);
  tagInputRow->addWidget(customTagInput, 1);
  tagInputRow->addWidget(dynamicTagChip);
  tagsLayout->addLayout(tagInputRow);

  const auto updateDynamicTag = [dynamicTagChip](const QString &text) {
    const QString tag = text.trimmed().isEmpty() ? QStringLiteral("SAMPLE") : text.trimmed();
    const CommonUi::TagStyle st = CommonUi::getTagStyle(tag);
    dynamicTagChip->setText(QStringLiteral(" %1 ").arg(tag.toUpper()));
    dynamicTagChip->setStyleSheet(CommonUi::themedQss(
        QStringLiteral("background-color: %1; border: 1px solid %2; color: %3; border-radius: "
                       "@radius-sm; padding: @space-4 @space-8; font-weight: bold; font-size: @font-xs;")
            .arg(st.bg.name(), st.border.name(), st.text.name())));
  };
  connect(customTagInput, &QLineEdit::textChanged, this, updateDynamicTag);
  updateDynamicTag(QStringLiteral("SAMPLE"));

  auto *sampleRow = new QHBoxLayout();
  const QStringList sampleTags = {QStringLiteral("ANIME"),  QStringLiteral("MOVIE"),
                                  QStringLiteral("COMEDY"), QStringLiteral("THRILLER"),
                                  QStringLiteral("DRAMA"),  QStringLiteral("SCI-FI"),
                                  QStringLiteral("URGENT"), QStringLiteral("CUSTOM")};

  for (const QString &tag : sampleTags) {
    const CommonUi::TagStyle style = CommonUi::getTagStyle(tag);
    auto *chip = new QLabel(tag, tagsGroup);
    CommonUi::setThemedStyleSheet(chip,
        QStringLiteral("background-color: %1; border: 1px solid %2; color: %3; border-radius: @radius-sm; "
                       "padding: @space-4 @space-8; font-weight: bold; font-size: @font-xs;")
            .arg(style.bg.name(), style.border.name(), style.text.name()));
    sampleRow->addWidget(chip);
  }
  sampleRow->addStretch(1);
  tagsLayout->addLayout(sampleRow);
  layout->addWidget(tagsGroup);

  auto *contrastGroup =
      new QGroupBox(QStringLiteral("WCAG 2.1 Contrast Ratio Calculator"), container);
  auto *contrastLayout = new QVBoxLayout(contrastGroup);

  auto *cRow = new QHBoxLayout();
  auto *pickBgBtn = new CommonUi::SmallButton(QStringLiteral("Pick Background"), contrastGroup);
  auto *pickFgBtn = new CommonUi::SmallButton(QStringLiteral("Pick Foreground"), contrastGroup);

  m_contrastTextSample = new QLabel(QStringLiteral("WCAG Contrast Text"), contrastGroup);
  m_contrastTextSample->setAlignment(Qt::AlignCenter);
  m_contrastTextSample->setMargin(12);
  m_contrastTextSample->setMinimumHeight(56);
  CommonUi::setTextStyle(m_contrastTextSample, CommonUi::TextStyles::Title);

  m_contrastRatioLabel = new QLabel(contrastGroup);
  CommonUi::setThemedStyleSheet(m_contrastRatioLabel, QStringLiteral("font-weight: bold; font-size: @font-base;"));

  m_contrastWcagAaBadge = new QLabel(contrastGroup);
  m_contrastWcagAaaBadge = new QLabel(contrastGroup);

  connect(pickBgBtn, &QPushButton::clicked, this, [this]() {
    const QColor chosen = CommonUi::ColorPicker::pick(
        m_contrastBgColor, this, {.title = QStringLiteral("Pick Background")});
    if (chosen.isValid()) {
      m_contrastBgColor = chosen;
      updateContrastCalculator();
    }
  });

  connect(pickFgBtn, &QPushButton::clicked, this, [this]() {
    const QColor chosen = CommonUi::ColorPicker::pick(
        m_contrastFgColor, this, {.title = QStringLiteral("Pick Foreground")});
    if (chosen.isValid()) {
      m_contrastFgColor = chosen;
      updateContrastCalculator();
    }
  });

  cRow->addWidget(pickBgBtn);
  cRow->addWidget(pickFgBtn);
  cRow->addWidget(m_contrastTextSample, 1);
  cRow->addWidget(m_contrastRatioLabel);
  cRow->addWidget(m_contrastWcagAaBadge);
  cRow->addWidget(m_contrastWcagAaaBadge);
  cRow->addStretch(1);
  contrastLayout->addLayout(cRow);
  updateContrastCalculator();

  layout->addWidget(contrastGroup);
  layout->addStretch(1);

  setWidget(container);
}

void ThemeMatrixTab::onScoreSliderChanged(int value) {
  const double score = value / 10.0;
  if (m_scoreValueLabel) {
    m_scoreValueLabel->setText(QStringLiteral("%1 / 10.0").arg(QString::number(score, 'f', 1)));
  }
  if (m_scoreBadge) {
    m_scoreBadge->setScore(score, QStringLiteral(" ★ %1 ").arg(QString::number(score, 'f', 1)));
  }
}

void ThemeMatrixTab::updateContrastCalculator() {
  const double ratio = calculateContrastRatio(m_contrastBgColor, m_contrastFgColor);
  CommonUi::setInstanceColors(m_contrastTextSample, m_contrastBgColor,
                              Qt::transparent, m_contrastFgColor);

  m_contrastRatioLabel->setText(QStringLiteral("Ratio: %1:1").arg(QString::number(ratio, 'f', 2)));

  const bool passAa = ratio >= 4.5;
  const bool passAaa = ratio >= 7.0;

  m_contrastWcagAaBadge->setText(passAa ? QStringLiteral(" AA PASS ")
                                        : QStringLiteral(" AA FAIL "));
  m_contrastWcagAaBadge->setStyleSheet(CommonUi::themedQss(
      (passAa ? QStringLiteral("background: @success; color: @on-accent; font-weight: bold; "
                               "border-radius: @radius-xs; padding: @space-2 @space-4; font-size: 10px;")
              : QStringLiteral("background: @danger; color: @on-accent; font-weight: bold; "
                               "border-radius: @radius-xs; padding: @space-2 @space-4; font-size: 10px;"))));

  m_contrastWcagAaaBadge->setText(passAaa ? QStringLiteral(" AAA PASS ")
                                          : QStringLiteral(" AAA FAIL "));
  m_contrastWcagAaaBadge->setStyleSheet(CommonUi::themedQss(
      (passAaa ? QStringLiteral("background: @success; color: @on-accent; font-weight: bold; "
                                "border-radius: @radius-xs; padding: @space-2 @space-4; font-size: 10px;")
               : QStringLiteral("background: @danger; color: @on-accent; font-weight: bold; "
                                "border-radius: @radius-xs; padding: @space-2 @space-4; font-size: 10px;"))));
}
