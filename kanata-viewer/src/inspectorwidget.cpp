#include "inspectorwidget.h"
#include "layoutdef.h"
#include <common-qt/theme.h>
#include <QColor>
#include <QHBoxLayout>

namespace {

QFrame *createInspectorCard(const QColor &fill, const QColor &border) {
  auto *card = new QFrame();
  CommonUi::setStyleVariant(card, CommonUi::StyleVariant::Panel);
  CommonUi::setInstanceColors(card, fill, border);
  return card;
}

QFrame *createInspectorCard() {
  return createInspectorCard(CommonUi::themeColor(CommonUi::ColorRole::Surface),
                             CommonUi::themeColor(CommonUi::ColorRole::Border));
}

} // namespace

InspectorWidget::InspectorWidget(QWidget *parent) : QWidget(parent) {
  initUi();
}

void InspectorWidget::initUi() {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(4, 4, 4, 4);
  layout->setSpacing(6);

  m_scroll = new QScrollArea(this);
  m_scroll->setWidgetResizable(true);
  m_scroll->setFrameShape(QFrame::NoFrame);
  m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  CommonUi::makeFlat(m_scroll);

  m_container = new QWidget();
  CommonUi::makeFlat(m_container);
  m_cardLayout = new QVBoxLayout(m_container);
  m_cardLayout->setContentsMargins(4, 4, 4, 4);
  m_cardLayout->setSpacing(10);

  // 1. Header Card
  m_headerCard = createInspectorCard();
  auto *headerVBox = new QVBoxLayout(m_headerCard);
  headerVBox->setSpacing(4);
  headerVBox->setContentsMargins(12, 10, 12, 10);

  auto *topRow = new QHBoxLayout();
  m_keyTitle = new QLabel("Key Inspector");
  CommonUi::setTextStyle(m_keyTitle,
                         {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Lg, true});
  topRow->addWidget(m_keyTitle);
  topRow->addStretch();

  m_categoryBadge = new QLabel("DEFAULT");
  m_categoryBadge->setAlignment(Qt::AlignCenter);
  CommonUi::setTextStyle(m_categoryBadge, {CommonUi::ColorRole::PrimaryText,
                                           CommonUi::FontScale::Xxs, true});
  CommonUi::setInstanceColors(m_categoryBadge,
                              CommonUi::themeColor(CommonUi::ColorRole::RaisedSurface),
                              CommonUi::themeColor(CommonUi::ColorRole::Border));
  topRow->addWidget(m_categoryBadge);
  headerVBox->addLayout(topRow);

  m_keySub = new QLabel("Select any keycap to view its mapping and behavior.");
  CommonUi::setTextStyle(m_keySub, CommonUi::TextStyles::Caption);
  headerVBox->addWidget(m_keySub);
  m_cardLayout->addWidget(m_headerCard);

  // 2. Action Summary Card
  m_actionCard = createInspectorCard();
  auto *actionVBox = new QVBoxLayout(m_actionCard);
  actionVBox->setSpacing(4);
  actionVBox->setContentsMargins(12, 10, 12, 10);

  auto *actionSecTitle = new QLabel("ACTIVE LAYER ACTION");
  CommonUi::setTextStyle(actionSecTitle, CommonUi::TextStyles::Section);
  actionVBox->addWidget(actionSecTitle);

  m_actionName = new QLabel("—");
  CommonUi::setTextStyle(m_actionName,
                         {CommonUi::ColorRole::SuccessText, CommonUi::FontScale::Md, true});
  m_actionName->setWordWrap(true);
  actionVBox->addWidget(m_actionName);

  m_actionToken = new QLabel("");
  CommonUi::setTextStyle(m_actionToken, CommonUi::TextStyles::Section);
  m_actionToken->setWordWrap(true);
  actionVBox->addWidget(m_actionToken);
  m_cardLayout->addWidget(m_actionCard);

  // 3. Behavior Breakdown Card
  m_breakdownCard = createInspectorCard();
  m_breakdownVBox = new QVBoxLayout(m_breakdownCard);
  m_breakdownVBox->setSpacing(6);
  m_breakdownVBox->setContentsMargins(12, 10, 12, 10);

  auto *breakdownTitle = new QLabel("BEHAVIOR BREAKDOWN");
  CommonUi::setTextStyle(breakdownTitle, CommonUi::TextStyles::Section);
  m_breakdownVBox->addWidget(breakdownTitle);

  m_breakdownText = new QLabel();
  m_breakdownText->setWordWrap(true);
  m_breakdownText->setTextInteractionFlags(Qt::TextSelectableByMouse);
  CommonUi::setTextStyle(m_breakdownText,
                         {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Sm});
  m_breakdownVBox->addWidget(m_breakdownText);
  m_cardLayout->addWidget(m_breakdownCard);

  // 4. Notes Card
  m_notesCard = createInspectorCard(CommonUi::themeColor(CommonUi::ColorRole::RaisedSurface),
                                    CommonUi::themeColor(CommonUi::ColorRole::WarningBorder));
  auto *notesVBox = new QVBoxLayout(m_notesCard);
  notesVBox->setSpacing(4);
  notesVBox->setContentsMargins(12, 10, 12, 10);

  auto *notesTitle = new QLabel("CONFIGURATION NOTES");
  CommonUi::setTextStyle(notesTitle,
                         {CommonUi::ColorRole::WarningText, CommonUi::FontScale::Xs, true});
  notesVBox->addWidget(notesTitle);

  m_notesLabel = new QLabel("");
  CommonUi::setTextStyle(m_notesLabel,
                         {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Sm});
  m_notesLabel->setWordWrap(true);
  m_notesLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  notesVBox->addWidget(m_notesLabel);
  m_cardLayout->addWidget(m_notesCard);

  // 5. Raw Kanata Definition
  m_rawCard = createInspectorCard(CommonUi::themeColor(CommonUi::ColorRole::Surface),
                                  CommonUi::themeColor(CommonUi::ColorRole::BorderSubtle));
  auto *rawVBox = new QVBoxLayout(m_rawCard);
  rawVBox->setSpacing(4);
  rawVBox->setContentsMargins(12, 10, 12, 10);

  auto *rawTitle = new QLabel("RAW KANATA DEFINITION");
  CommonUi::setTextStyle(rawTitle, CommonUi::TextStyles::Section);
  rawVBox->addWidget(rawTitle);

  m_rawText = new QLabel();
  m_rawText->setWordWrap(true);
  m_rawText->setTextInteractionFlags(Qt::TextSelectableByMouse);
  CommonUi::setTextStyle(m_rawText, CommonUi::TextStyles::Mono);
  CommonUi::setInstanceColors(m_rawText,
                              CommonUi::themeColor(CommonUi::ColorRole::PressedSurface),
                              CommonUi::themeColor(CommonUi::ColorRole::BorderSubtle));
  rawVBox->addWidget(m_rawText);
  m_cardLayout->addWidget(m_rawCard);

  m_cardLayout->addStretch();
  m_scroll->setWidget(m_container);
  layout->addWidget(m_scroll);
}

void InspectorWidget::inspectKey(const KeyDefinition *keyDef, const QString &layerName) {
  if (!keyDef) {
    m_keyTitle->setText("Key Inspector");
    m_keySub->setText("No key selected.");
    m_actionName->setText("—");
    m_actionToken->setText("");
    m_breakdownCard->setVisible(false);
    m_notesCard->setVisible(false);
    m_rawText->clear();
    return;
  }

  const ActionPresentation pres = getActionPresentation(*keyDef, layerName, m_config);
  const auto legends = getSpanishLegends(keyDef->srcName);

  // 1. Header Card
  m_keyTitle->setText(QStringLiteral("Key: %1").arg(keyDef->srcName.toUpper()));
  m_categoryBadge->setText(pres.badgeLabel);
  const QColor badgeFill(pres.badgeColor);
  if (badgeFill.isValid()) {
    CommonUi::setInstanceColors(m_categoryBadge, badgeFill, QColor(),
                                CommonUi::contrastTextColor(badgeFill));
  } else {
    CommonUi::setInstanceColors(m_categoryBadge,
                                CommonUi::themeColor(CommonUi::ColorRole::RaisedSurface),
                                CommonUi::themeColor(CommonUi::ColorRole::Border),
                                CommonUi::themeColor(CommonUi::ColorRole::PrimaryText));
  }
  // The badge's fill is data, but its size and weight still come from the theme.
  CommonUi::setTextStyle(m_categoryBadge, {CommonUi::ColorRole::TextOnAccent,
                                           CommonUi::FontScale::Xxs, true});

  QString subDesc = QStringLiteral("Keycap: %1").arg(legends.first);
  if (!legends.second.isEmpty()) {
    subDesc += QStringLiteral(" (%1)").arg(legends.second);
  }
  subDesc += QStringLiteral("  •  Layer: %1").arg(layerName);
  // Key legends (e.g. the Spanish "&  ¬" key) carry a literal ampersand, which
  // a QLabel would otherwise swallow as a mnemonic marker.
  subDesc.replace(QLatin1Char('&'), QLatin1String("&&"));
  m_keySub->setText(subDesc);

  // 2. Action Card
  // Clear an ink left by a previous key before choosing this one's style; an
  // instance ink outranks the role, so a stale one would keep the old colour.
  CommonUi::setInstanceColors(m_actionName, QColor(), QColor(),
                              badgeFill.isValid() ? badgeFill : QColor());
  if (pres.isTrans) {
    m_actionName->setText("Transparent");
    CommonUi::setTextStyle(m_actionName,
                           {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Md, true});
    m_actionToken->setText("Token: _ (Inherits base layer action)");
  } else if (pres.isNoop) {
    m_actionName->setText("Disabled (No-Op)");
    CommonUi::setTextStyle(m_actionName,
                           {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Md, true});
    m_actionToken->setText("Token: XX (Key blocked on this layer)");
  } else if (pres.isPassthrough) {
    m_actionName->setText(QStringLiteral("Standard: %1").arg(keyDef->srcName.toUpper()));
    CommonUi::setTextStyle(m_actionName,
                           {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Md, true});
    m_actionToken->setText(QStringLiteral("Token: %1").arg(keyDef->actionRaw));
  } else {
    m_actionName->setText(pres.friendlyLabel);
    CommonUi::setTextStyle(m_actionName,
                           {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Md, true});
    m_actionToken->setText(QStringLiteral("Token: %1").arg(keyDef->actionRaw));
  }

  // 3. Behavior Breakdown
  if (!pres.breakdownItems.isEmpty()) {
    m_breakdownCard->setVisible(true);
    const QString accent = CommonUi::themeColor(CommonUi::ColorRole::Accent).name();
    const QString body = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText).name();
    QString html;
    for (const auto &item : pres.breakdownItems) {
      html += QStringLiteral("<div style='margin-bottom:%1px'><b style='color:%2;'>%3:</b> "
                             "<span style='color:%4;'>%5</span></div>")
                  .arg(CommonUi::Spacing::Xs)
                  .arg(accent, item.first.toHtmlEscaped(), body, item.second.toHtmlEscaped());
    }
    m_breakdownText->setText(html);
  } else {
    m_breakdownCard->setVisible(false);
  }

  // 4. Notes Card
  if (!pres.notes.isEmpty()) {
    m_notesCard->setVisible(true);
    QStringList bulletNotes;
    for (const QString &n : pres.notes) {
      bulletNotes.append(QStringLiteral("• %1").arg(n));
    }
    m_notesLabel->setText(bulletNotes.join(QStringLiteral("\n\n")));
  } else {
    m_notesCard->setVisible(false);
  }

  // 5. Raw Definition
  m_rawText->setText(pres.rawDefinition);
  m_container->adjustSize();
}
