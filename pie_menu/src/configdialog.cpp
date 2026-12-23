#include "configdialog.h"

#include "debuglog.h"

#include <common-qt/ui.h>

#include <common-qt/json_store.h>
#include <common-qt/widgets.h>

#include <QRadioButton>

CommandSyntaxHighlighter::CommandSyntaxHighlighter(QTextDocument *parent)
    : QSyntaxHighlighter(parent) {
    m_validVarFormat.setForeground(CommonUi::themeColor(CommonUi::ColorRole::SuccessText));
    m_validVarFormat.setFontWeight(QFont::Bold);

    m_unknownVarFormat.setForeground(CommonUi::themeColor(CommonUi::ColorRole::ErrorText));
    m_unknownVarFormat.setFontWeight(QFont::Bold);
    m_unknownVarFormat.setUnderlineStyle(QTextCharFormat::SingleUnderline);
    m_unknownVarFormat.setUnderlineColor(CommonUi::themeColor(CommonUi::ColorRole::ErrorText));
}

void CommandSyntaxHighlighter::setKnownVariables(const QSet<QString> &vars) {
    m_knownVars = vars;
    rehighlight();
}

void CommandSyntaxHighlighter::findVariables(const QString &command,
                                            const QSet<QString> &knownVars,
                                            QStringList &validVars,
                                            QStringList &unknownVars) {
    static const QRegularExpression varRegex(
        QStringLiteral(R"(\$\{([a-zA-Z_][a-zA-Z0-9_]*)\}|\$([a-zA-Z_][a-zA-Z0-9_]*))"));

    validVars.clear();
    unknownVars.clear();

    QRegularExpressionMatchIterator it = varRegex.globalMatch(command);
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        const QString varName = match.captured(1).isEmpty() ? match.captured(2) : match.captured(1);
        const bool isKnown = knownVars.contains(varName) || qEnvironmentVariableIsSet(varName.toUtf8().constData());
        if (isKnown) {
            if (!validVars.contains(varName)) {
                validVars.append(varName);
            }
        } else {
            if (!unknownVars.contains(varName)) {
                unknownVars.append(varName);
            }
        }
    }
}

void CommandSyntaxHighlighter::highlightBlock(const QString &text) {
    static const QRegularExpression varRegex(
        QStringLiteral(R"(\$\{([a-zA-Z_][a-zA-Z0-9_]*)\}|\$([a-zA-Z_][a-zA-Z0-9_]*))"));

    QRegularExpressionMatchIterator it = varRegex.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        const QString varName = match.captured(1).isEmpty() ? match.captured(2) : match.captured(1);
        const bool isKnown = m_knownVars.contains(varName) || qEnvironmentVariableIsSet(varName.toUtf8().constData());
        setFormat(match.capturedStart(), match.capturedLength(), isKnown ? m_validVarFormat : m_unknownVarFormat);
    }
}

ConfigDialog::ConfigDialog(QWidget *parent) : QDialog(parent) {
    setWindowTitle(tr("Pie Menu Configuration"));
    resize(860, 620);
    setMinimumSize(720, 500);

    setupUi();

    bool ok = false;
    Config config = Config::loadConfigOpt(&ok);
    loadConfigIntoUi(config);
    qCDebug(lcPieMenu) << "config dialog loaded" << (ok ? "the stored config" : "defaults") << "with"
                       << config.menu.size() << "menu item(s)";
}

void ConfigDialog::setupUi() {
    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(14, 14, 14, 14);
    rootLayout->setSpacing(10);

    m_tabs = new QTabWidget(this);
    rootLayout->addWidget(m_tabs, 1);

    setupMenuTab();
    setupVariablesTab();
    setupJsonPreviewTab();

    connect(m_tabs, &QTabWidget::currentChanged, this, &ConfigDialog::onTabChanged);

    auto *footer = new QHBoxLayout();
    footer->addStretch(1);

    m_cancelBtn = new QPushButton(tr("Cancel"), this);
    connect(m_cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
    footer->addWidget(m_cancelBtn);

    m_saveBtn = new QPushButton(tr("Save Configuration"), this);
    CommonUi::setStyleVariant(m_saveBtn, CommonUi::StyleVariant::Success);
    connect(m_saveBtn, &QPushButton::clicked, this, &ConfigDialog::onSaveClicked);
    footer->addWidget(m_saveBtn);

    rootLayout->addLayout(footer);
}

void ConfigDialog::setupMenuTab() {
    auto *tabWidget = new QWidget(this);
    auto *tabLayout = new QVBoxLayout(tabWidget);
    tabLayout->setContentsMargins(8, 8, 8, 8);
    tabLayout->setSpacing(8);

    auto *splitter = new QSplitter(Qt::Horizontal, tabWidget);
    tabLayout->addWidget(splitter, 1);

    // Left pane: Tree of menu items
    auto *leftPane = new QWidget(splitter);
    auto *leftLayout = new QVBoxLayout(leftPane);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(6);

    auto *treeHeader = new QLabel(tr("Menu Hierarchy"), leftPane);
    CommonUi::setStyleVariant(treeHeader, CommonUi::StyleVariant::Section);
    leftLayout->addWidget(treeHeader);

    m_tree = new QTreeWidget(leftPane);
    m_tree->setHeaderHidden(true);
    m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
    m_tree->setAnimated(true);
    m_tree->setIndentation(18);
    leftLayout->addWidget(m_tree, 1);

    auto *treeBtnLayout = new QHBoxLayout();
    treeBtnLayout->setSpacing(4);

    m_addItemBtn = new QPushButton(tr("+ Action"), leftPane);
    CommonUi::setStyleVariant(m_addItemBtn, CommonUi::StyleVariant::Accent);
    connect(m_addItemBtn, &QPushButton::clicked, this, &ConfigDialog::onAddItemClicked);
    treeBtnLayout->addWidget(m_addItemBtn);

    m_addSubmenuBtn = new QPushButton(tr("+ Submenu"), leftPane);
    CommonUi::setStyleVariant(m_addSubmenuBtn, CommonUi::StyleVariant::Accent);
    connect(m_addSubmenuBtn, &QPushButton::clicked, this, &ConfigDialog::onAddSubmenuClicked);
    treeBtnLayout->addWidget(m_addSubmenuBtn);

    m_deleteItemBtn = new QPushButton(tr("Delete"), leftPane);
    CommonUi::setStyleVariant(m_deleteItemBtn, CommonUi::StyleVariant::Danger);
    connect(m_deleteItemBtn, &QPushButton::clicked, this, &ConfigDialog::onDeleteItemClicked);
    treeBtnLayout->addWidget(m_deleteItemBtn);

    m_moveUpBtn = new QPushButton(QStringLiteral("▲"), leftPane);
    m_moveUpBtn->setFixedWidth(36);
    connect(m_moveUpBtn, &QPushButton::clicked, this, &ConfigDialog::onMoveUpClicked);
    treeBtnLayout->addWidget(m_moveUpBtn);

    m_moveDownBtn = new QPushButton(QStringLiteral("▼"), leftPane);
    m_moveDownBtn->setFixedWidth(36);
    connect(m_moveDownBtn, &QPushButton::clicked, this, &ConfigDialog::onMoveDownClicked);
    treeBtnLayout->addWidget(m_moveDownBtn);

    leftLayout->addLayout(treeBtnLayout);
    splitter->addWidget(leftPane);

    // Right pane: Detail Editor
    auto *rightPane = new QWidget(splitter);
    auto *rightLayout = new QVBoxLayout(rightPane);
    rightLayout->setContentsMargins(6, 0, 0, 0);
    rightLayout->setSpacing(8);

    m_noSelectionLabel = new QLabel(tr("Select an item from the menu tree on the left to edit its properties."), rightPane);
    m_noSelectionLabel->setAlignment(Qt::AlignCenter);
    CommonUi::setStyleVariant(m_noSelectionLabel, CommonUi::StyleVariant::Muted);
    rightLayout->addWidget(m_noSelectionLabel, 1);

    m_detailWidget = new QWidget(rightPane);
    auto *detailLayout = new QVBoxLayout(m_detailWidget);
    detailLayout->setContentsMargins(0, 0, 0, 0);
    detailLayout->setSpacing(8);

    // Item Type
    auto *typeRow = new QHBoxLayout();
    auto *typeLabel = new QLabel(tr("Item Type:"), m_detailWidget);
    CommonUi::setStyleVariant(typeLabel, CommonUi::StyleVariant::Section);
    typeRow->addWidget(typeLabel);

    m_commandRadio = new QRadioButton(tr("Command Action"), m_detailWidget);
    m_submenuRadio = new QRadioButton(tr("Submenu Container"), m_detailWidget);
    m_commandRadio->setChecked(true);
    typeRow->addWidget(m_commandRadio);
    typeRow->addWidget(m_submenuRadio);
    typeRow->addStretch(1);
    detailLayout->addLayout(typeRow);

    connect(m_commandRadio, &QRadioButton::toggled, this, [this](bool checked) {
        if (m_updatingDetail) return;
        if (checked) {
            m_commandGroup->show();
        } else {
            m_commandGroup->hide();
        }
        onDetailFieldChanged();
    });

    // Label
    auto *labelRow = new QHBoxLayout();
    auto *lblHeader = new QLabel(tr("Label:"), m_detailWidget);
    lblHeader->setFixedWidth(60);
    m_labelEdit = new QLineEdit(m_detailWidget);
    m_labelEdit->setPlaceholderText(tr("Menu item display label"));
    connect(m_labelEdit, &QLineEdit::textChanged, this, &ConfigDialog::onDetailFieldChanged);
    labelRow->addWidget(lblHeader);
    labelRow->addWidget(m_labelEdit, 1);
    detailLayout->addLayout(labelRow);

    // Icon
    auto *iconRow = new QHBoxLayout();
    auto *iconHeader = new QLabel(tr("Icon:"), m_detailWidget);
    iconHeader->setFixedWidth(60);
    m_iconEdit = new QLineEdit(m_detailWidget);
    m_iconEdit->setPlaceholderText(tr("e.g. terminal, clipboard, code"));
    connect(m_iconEdit, &QLineEdit::textChanged, this, [this]() {
        updateIconPreview();
        onDetailFieldChanged();
    });

    m_iconPreviewLabel = new QLabel(m_detailWidget);
    m_iconPreviewLabel->setFixedSize(24, 24);
    m_iconPreviewLabel->setAlignment(Qt::AlignCenter);

    m_iconPresetsCombo = new QComboBox(m_detailWidget);
    m_iconPresetsCombo->addItem(tr("Preset icons..."), QString());
    const QStringList presets = {
        QStringLiteral("clipboard"), QStringLiteral("edit-copy"), QStringLiteral("edit-paste"),
        QStringLiteral("terminal"), QStringLiteral("utilities-terminal"), QStringLiteral("folder"),
        QStringLiteral("folder-code"), QStringLiteral("folder-sync"), QStringLiteral("code"),
        QStringLiteral("visual-studio-code"), QStringLiteral("timer"), QStringLiteral("system-search"),
        QStringLiteral("audio-card"), QStringLiteral("audio-headphones"), QStringLiteral("video"),
        QStringLiteral("sleep"), QStringLiteral("system-run"), QStringLiteral("applications-utilities"),
        QStringLiteral("applications-other"), QStringLiteral("bookmarks"), QStringLiteral("color-picker"),
        QStringLiteral("utilities-system-monitor")
    };
    for (const QString &p : presets) {
        m_iconPresetsCombo->addItem(p, p);
    }
    connect(m_iconPresetsCombo, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
        const QString val = m_iconPresetsCombo->itemData(idx).toString();
        if (!val.isEmpty()) {
            m_iconEdit->setText(val);
            m_iconPresetsCombo->setCurrentIndex(0);
        }
    });

    iconRow->addWidget(iconHeader);
    iconRow->addWidget(m_iconEdit, 1);
    iconRow->addWidget(m_iconPreviewLabel);
    iconRow->addWidget(m_iconPresetsCombo);
    detailLayout->addLayout(iconRow);

    // Color
    auto *colorRow = new QHBoxLayout();
    auto *colorHeader = new QLabel(tr("Color:"), m_detailWidget);
    colorHeader->setFixedWidth(60);
    m_colorField = new CommonUi::ColorField(m_detailWidget);
    m_colorField->setPlaceholderText(tr("Hex color e.g. #09F7D0"));
    m_colorField->setPickerTitle(tr("Select Item Color"));
    connect(m_colorField, &CommonUi::ColorField::colorChanged, this,
            &ConfigDialog::onDetailFieldChanged);

    colorRow->addWidget(colorHeader);
    colorRow->addWidget(m_colorField, 1);
    detailLayout->addLayout(colorRow);

    // Command group
    m_commandGroup = new QWidget(m_detailWidget);
    auto *cmdGroupLayout = new QVBoxLayout(m_commandGroup);
    cmdGroupLayout->setContentsMargins(0, 6, 0, 0);
    cmdGroupLayout->setSpacing(4);

    auto *cmdHeaderRow = new QHBoxLayout();
    auto *cmdLabel = new QLabel(tr("Command (variables supported):"), m_commandGroup);
    CommonUi::setStyleVariant(cmdLabel, CommonUi::StyleVariant::Section);
    cmdHeaderRow->addWidget(cmdLabel);
    cmdHeaderRow->addStretch(1);

    m_insertVarBtn = new QPushButton(tr("Insert Variable..."), m_commandGroup);
    connect(m_insertVarBtn, &QPushButton::clicked, this, &ConfigDialog::onInsertVariableClicked);
    cmdHeaderRow->addWidget(m_insertVarBtn);
    cmdGroupLayout->addLayout(cmdHeaderRow);

    m_commandEdit = new QPlainTextEdit(m_commandGroup);
    m_commandEdit->setPlaceholderText(tr("Command to execute when clicked"));
    m_commandEdit->setMinimumHeight(110);
    CommonUi::applyCodeFont(m_commandEdit);
    m_highlighter = new CommandSyntaxHighlighter(m_commandEdit->document());
    connect(m_commandEdit, &QPlainTextEdit::textChanged, this, [this]() {
        updateCommandVariableStatus();
        onDetailFieldChanged();
    });
    cmdGroupLayout->addWidget(m_commandEdit, 1);

    m_varStatusLabel = new QLabel(m_commandGroup);
    m_varStatusLabel->setWordWrap(true);
    m_varStatusLabel->hide();
    cmdGroupLayout->addWidget(m_varStatusLabel);

    m_commandPreviewLabel = new QLabel(m_commandGroup);
    m_commandPreviewLabel->setWordWrap(true);
    m_commandPreviewLabel->setTextInteractionFlags(Qt::TextSelectableByMouse |
                                                   Qt::TextSelectableByKeyboard);
    CommonUi::setStyleVariant(m_commandPreviewLabel, CommonUi::StyleVariant::Panel);
    CommonUi::setTextStyle(m_commandPreviewLabel, CommonUi::TextStyles::Body);
    cmdGroupLayout->addWidget(m_commandPreviewLabel);

    detailLayout->addWidget(m_commandGroup, 1);
    detailLayout->addStretch(1);

    rightLayout->addWidget(m_detailWidget, 1);
    m_detailWidget->hide();

    splitter->addWidget(rightPane);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 3);

    connect(m_tree, &QTreeWidget::currentItemChanged, this, &ConfigDialog::onTreeCurrentItemChanged);

    m_tabs->addTab(tabWidget, tr("Menu Hierarchy"));
}

void ConfigDialog::setupVariablesTab() {
    auto *widget = new QWidget(this);
    auto *layout = new QVBoxLayout(widget);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    auto *hint = new QLabel(tr("Path and custom variables referenced in commands as $VAR or ${VAR}."), widget);
    CommonUi::setStyleVariant(hint, CommonUi::StyleVariant::Hint);
    layout->addWidget(hint);

    m_varsTable = new QTableWidget(widget);
    m_varsTable->setColumnCount(3);
    m_varsTable->setHorizontalHeaderLabels({tr("Variable Name"), tr("Value"), tr("Resolved Preview")});
    m_varsTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_varsTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_varsTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_varsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_varsTable->setSelectionMode(QAbstractItemView::SingleSelection);
    connect(m_varsTable, &QTableWidget::itemChanged, this, &ConfigDialog::onVariablesTableChanged);
    layout->addWidget(m_varsTable, 1);

    auto *btnRow = new QHBoxLayout();
    m_addVarBtn = new QPushButton(tr("+ Add Variable"), widget);
    CommonUi::setStyleVariant(m_addVarBtn, CommonUi::StyleVariant::Accent);
    connect(m_addVarBtn, &QPushButton::clicked, this, &ConfigDialog::onAddVariableClicked);
    btnRow->addWidget(m_addVarBtn);

    m_removeVarBtn = new QPushButton(tr("- Remove Variable"), widget);
    CommonUi::setStyleVariant(m_removeVarBtn, CommonUi::StyleVariant::Danger);
    connect(m_removeVarBtn, &QPushButton::clicked, this, &ConfigDialog::onRemoveVariableClicked);
    btnRow->addWidget(m_removeVarBtn);

    btnRow->addStretch(1);
    layout->addLayout(btnRow);

    m_tabs->addTab(widget, tr("Variables"));
}

void ConfigDialog::setupJsonPreviewTab() {
    auto *widget = new QWidget(this);
    auto *layout = new QVBoxLayout(widget);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    auto *hint = new QLabel(tr("Live JSON serialization preview showing exact quotation and escaping:"), widget);
    CommonUi::setStyleVariant(hint, CommonUi::StyleVariant::Hint);
    layout->addWidget(hint);

    m_jsonView = new QPlainTextEdit(widget);
    m_jsonView->setReadOnly(true);
    CommonUi::applyCodeFont(m_jsonView);
    layout->addWidget(m_jsonView, 1);

    auto *btnRow = new QHBoxLayout();
    btnRow->addStretch(1);
    m_copyJsonBtn = new QPushButton(tr("Copy JSON"), widget);
    connect(m_copyJsonBtn, &QPushButton::clicked, this, [this]() {
        QGuiApplication::clipboard()->setText(m_jsonView->toPlainText());
    });
    btnRow->addWidget(m_copyJsonBtn);
    layout->addLayout(btnRow);

    m_tabs->addTab(widget, tr("Raw JSON"));
}

void ConfigDialog::loadConfigIntoUi(const Config &config) {
    m_updatingVars = true;
    m_varsTable->setRowCount(0);
    m_knownVars.clear();

    for (auto it = config.variables.cbegin(); it != config.variables.cend(); ++it) {
        const int r = m_varsTable->rowCount();
        m_varsTable->insertRow(r);
        auto *kItem = new QTableWidgetItem(it.key());
        auto *vItem = new QTableWidgetItem(it.value());
        auto *pItem = new QTableWidgetItem(Config::expandVars(it.value(), config.variables));
        pItem->setFlags(pItem->flags() & ~Qt::ItemIsEditable);
        pItem->setForeground(CommonUi::themeColor(CommonUi::ColorRole::DimText));
        m_varsTable->setItem(r, 0, kItem);
        m_varsTable->setItem(r, 1, vItem);
        m_varsTable->setItem(r, 2, pItem);
        m_knownVars.insert(it.key());
    }
    m_updatingVars = false;

    m_highlighter->setKnownVariables(m_knownVars);

    {
        const QSignalBlocker blocker(m_tree);
        populateTreeFromMenu(m_tree, config.menu);
    }
    if (m_tree->topLevelItemCount() > 0) {
        m_tree->setCurrentItem(m_tree->topLevelItem(0));
    } else {
        onTreeCurrentItemChanged(nullptr, nullptr);
    }
}

void ConfigDialog::populateTreeFromMenu(QTreeWidget *tree, const QList<MenuItem> &menu) {
    if (!tree) return;
    tree->clear();
    for (const auto &item : menu) {
        populateTreeItem(tree, nullptr, item);
    }
}

void ConfigDialog::populateTreeItem(QTreeWidget *tree, QTreeWidgetItem *parentItem, const MenuItem &item) {
    auto *treeItem = parentItem ? new QTreeWidgetItem(parentItem) : (tree ? new QTreeWidgetItem(tree) : nullptr);
    if (!treeItem) return;

    treeItem->setData(0, RoleLabel, item.label);
    treeItem->setData(0, RoleIcon, item.icon);
    treeItem->setData(0, RoleColor, item.color);
    treeItem->setData(0, RoleCommand, item.command);
    treeItem->setData(0, RoleIsSubmenu, item.submenu.has_value());

    const QString label = item.label.isEmpty() ? tr("(unnamed)") : item.label;
    if (item.submenu.has_value()) {
        treeItem->setText(0, QStringLiteral("📁 %1 ›").arg(label));
        for (const auto &sub : *item.submenu) {
            populateTreeItem(tree, treeItem, sub);
        }
    } else {
        treeItem->setText(0, QStringLiteral("⚙ %1").arg(label));
    }

    if (!item.color.isEmpty()) {
        const QColor c(item.color);
        if (c.isValid()) {
            treeItem->setForeground(0, c);
        }
    }
}

QList<MenuItem> ConfigDialog::extractMenuFromTree(const QTreeWidget *tree) {
    QList<MenuItem> menu;
    if (!tree) return menu;
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        menu.append(extractMenuItem(tree->topLevelItem(i)));
    }
    return menu;
}

MenuItem ConfigDialog::extractMenuItem(const QTreeWidgetItem *treeItem) {
    MenuItem item;
    if (!treeItem) return item;

    item.label = treeItem->data(0, RoleLabel).toString();
    item.icon = treeItem->data(0, RoleIcon).toString();
    item.color = treeItem->data(0, RoleColor).toString();
    const bool isSubmenu = treeItem->data(0, RoleIsSubmenu).toBool();
    if (isSubmenu) {
        QList<MenuItem> subItems;
        for (int i = 0; i < treeItem->childCount(); ++i) {
            subItems.append(extractMenuItem(treeItem->child(i)));
        }
        item.submenu = subItems;
        item.command.clear();
    } else {
        item.submenu.reset();
        item.command = treeItem->data(0, RoleCommand).toString();
    }
    return item;
}

Config ConfigDialog::buildConfigFromUi() const {
    Config cfg;
    for (int r = 0; r < m_varsTable->rowCount(); ++r) {
        const auto *kItem = m_varsTable->item(r, 0);
        const auto *vItem = m_varsTable->item(r, 1);
        if (kItem && vItem) {
            const QString k = kItem->text().trimmed();
            const QString v = vItem->text().trimmed();
            if (!k.isEmpty()) {
                cfg.variables.insert(k, v);
            }
        }
    }
    cfg.menu = extractMenuFromTree(m_tree);
    return cfg;
}

void ConfigDialog::updateTreeItemVisual(QTreeWidgetItem *item) {
    if (!item) return;
    const QString label = item->data(0, RoleLabel).toString();
    const QString color = item->data(0, RoleColor).toString();
    const bool isSubmenu = item->data(0, RoleIsSubmenu).toBool();

    QString display = isSubmenu ? QStringLiteral("📁 %1 ›").arg(label.isEmpty() ? tr("(unnamed)") : label)
                                : QStringLiteral("⚙ %1").arg(label.isEmpty() ? tr("(unnamed)") : label);
    item->setText(0, display);

    if (!color.isEmpty()) {
        const QColor c(color);
        if (c.isValid()) {
            item->setForeground(0, c);
        } else {
            item->setData(0, Qt::ForegroundRole, QVariant());
        }
    } else {
        item->setData(0, Qt::ForegroundRole, QVariant());
    }
}

void ConfigDialog::loadItemToDetail(QTreeWidgetItem *item) {
    if (!item) return;
    m_updatingDetail = true;

    m_labelEdit->setText(item->data(0, RoleLabel).toString());
    m_iconEdit->setText(item->data(0, RoleIcon).toString());
    m_colorField->setText(item->data(0, RoleColor).toString());
    m_commandEdit->setPlainText(item->data(0, RoleCommand).toString());

    const bool isSub = item->data(0, RoleIsSubmenu).toBool();
    if (isSub) {
        m_submenuRadio->setChecked(true);
        m_commandGroup->hide();
    } else {
        m_commandRadio->setChecked(true);
        m_commandGroup->show();
    }

    updateIconPreview();
    updateCommandVariableStatus();

    m_updatingDetail = false;
}

void ConfigDialog::saveDetailToItem(QTreeWidgetItem *item) {
    if (!item) return;
    item->setData(0, RoleLabel, m_labelEdit->text().trimmed());
    item->setData(0, RoleIcon, m_iconEdit->text().trimmed());
    item->setData(0, RoleColor, m_colorField->text().trimmed());
    const bool isSub = m_submenuRadio->isChecked();
    item->setData(0, RoleIsSubmenu, isSub);
    if (isSub) {
        item->setData(0, RoleCommand, QString());
    } else {
        item->setData(0, RoleCommand, m_commandEdit->toPlainText());
    }
}

void ConfigDialog::onTreeCurrentItemChanged(QTreeWidgetItem *current, QTreeWidgetItem *previous) {
    if (previous) {
        saveDetailToItem(previous);
        updateTreeItemVisual(previous);
    }
    if (current) {
        m_noSelectionLabel->hide();
        m_detailWidget->show();
        loadItemToDetail(current);
    } else {
        m_detailWidget->hide();
        m_noSelectionLabel->show();
    }
}

void ConfigDialog::onDetailFieldChanged() {
    if (m_updatingDetail) return;
    QTreeWidgetItem *current = m_tree->currentItem();
    if (!current) return;
    saveDetailToItem(current);
    updateTreeItemVisual(current);
}

void ConfigDialog::onAddItemClicked() {
    QTreeWidgetItem *current = m_tree->currentItem();
    QTreeWidgetItem *parent = (current && current->data(0, RoleIsSubmenu).toBool())
                                  ? current
                                  : (current ? current->parent() : nullptr);

    auto *newItem = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
    newItem->setData(0, RoleLabel, tr("New Action"));
    newItem->setData(0, RoleIcon, QString());
    newItem->setData(0, RoleColor, QString());
    newItem->setData(0, RoleCommand, QStringLiteral("echo 'Hello'"));
    newItem->setData(0, RoleIsSubmenu, false);
    updateTreeItemVisual(newItem);
    if (parent) parent->setExpanded(true);
    m_tree->setCurrentItem(newItem);
}

void ConfigDialog::onAddSubmenuClicked() {
    QTreeWidgetItem *current = m_tree->currentItem();
    QTreeWidgetItem *parent = (current && current->data(0, RoleIsSubmenu).toBool())
                                  ? current
                                  : (current ? current->parent() : nullptr);

    auto *newItem = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
    newItem->setData(0, RoleLabel, tr("New Submenu"));
    newItem->setData(0, RoleIcon, QString());
    newItem->setData(0, RoleColor, QString());
    newItem->setData(0, RoleCommand, QString());
    newItem->setData(0, RoleIsSubmenu, true);
    updateTreeItemVisual(newItem);
    if (parent) parent->setExpanded(true);
    m_tree->setCurrentItem(newItem);
}

void ConfigDialog::onDeleteItemClicked() {
    QTreeWidgetItem *current = m_tree->currentItem();
    if (!current) return;
    m_updatingDetail = true;
    m_tree->setCurrentItem(nullptr);
    delete current;
    m_updatingDetail = false;
    onTreeCurrentItemChanged(m_tree->currentItem(), nullptr);
}

void ConfigDialog::onMoveUpClicked() {
    QTreeWidgetItem *current = m_tree->currentItem();
    if (!current) return;
    QTreeWidgetItem *parent = current->parent();
    const int idx = parent ? parent->indexOfChild(current) : m_tree->indexOfTopLevelItem(current);
    if (idx > 0) {
        if (parent) {
            parent->takeChild(idx);
            parent->insertChild(idx - 1, current);
        } else {
            m_tree->takeTopLevelItem(idx);
            m_tree->insertTopLevelItem(idx - 1, current);
        }
        m_tree->setCurrentItem(current);
    }
}

void ConfigDialog::onMoveDownClicked() {
    QTreeWidgetItem *current = m_tree->currentItem();
    if (!current) return;
    QTreeWidgetItem *parent = current->parent();
    const int count = parent ? parent->childCount() : m_tree->topLevelItemCount();
    const int idx = parent ? parent->indexOfChild(current) : m_tree->indexOfTopLevelItem(current);
    if (idx >= 0 && idx < count - 1) {
        if (parent) {
            parent->takeChild(idx);
            parent->insertChild(idx + 1, current);
        } else {
            m_tree->takeTopLevelItem(idx);
            m_tree->insertTopLevelItem(idx + 1, current);
        }
        m_tree->setCurrentItem(current);
    }
}

void ConfigDialog::onAddVariableClicked() {
    m_updatingVars = true;
    const int r = m_varsTable->rowCount();
    m_varsTable->insertRow(r);
    auto *kItem = new QTableWidgetItem(QStringLiteral("NEW_VAR"));
    auto *vItem = new QTableWidgetItem(QStringLiteral("value"));
    auto *pItem = new QTableWidgetItem(QStringLiteral("value"));
    pItem->setFlags(pItem->flags() & ~Qt::ItemIsEditable);
    pItem->setForeground(CommonUi::themeColor(CommonUi::ColorRole::DimText));
    m_varsTable->setItem(r, 0, kItem);
    m_varsTable->setItem(r, 1, vItem);
    m_varsTable->setItem(r, 2, pItem);
    m_updatingVars = false;
    onVariablesTableChanged();
    m_varsTable->editItem(kItem);
}

void ConfigDialog::onRemoveVariableClicked() {
    const int r = m_varsTable->currentRow();
    if (r >= 0) {
        m_varsTable->removeRow(r);
        onVariablesTableChanged();
    }
}

void ConfigDialog::onVariablesTableChanged() {
    if (m_updatingVars) return;
    m_knownVars.clear();
    const auto currentVars = currentVariablesMap();
    for (auto it = currentVars.cbegin(); it != currentVars.cend(); ++it) {
        m_knownVars.insert(it.key());
    }
    m_highlighter->setKnownVariables(m_knownVars);

    m_updatingVars = true;
    for (int r = 0; r < m_varsTable->rowCount(); ++r) {
        const auto *vItem = m_varsTable->item(r, 1);
        auto *pItem = m_varsTable->item(r, 2);
        if (vItem && pItem) {
            pItem->setText(Config::expandVars(vItem->text(), currentVars));
        }
    }
    m_updatingVars = false;

    updateCommandVariableStatus();
}

void ConfigDialog::onInsertVariableClicked() {
    QMenu menu(this);
    if (m_knownVars.isEmpty()) {
        menu.addAction(tr("No variables defined"))->setEnabled(false);
    } else {
        QStringList sortedVars(m_knownVars.cbegin(), m_knownVars.cend());
        std::sort(sortedVars.begin(), sortedVars.end());
        for (const QString &v : sortedVars) {
            menu.addAction(QStringLiteral("$%1").arg(v), this, [this, v]() {
                m_commandEdit->insertPlainText(QStringLiteral("$%1").arg(v));
            });
        }
    }
    menu.exec(m_insertVarBtn->mapToGlobal(QPoint(0, m_insertVarBtn->height())));
}

void ConfigDialog::updateIconPreview() {
    const QString name = m_iconEdit->text().trimmed();
    if (name.isEmpty()) {
        m_iconPreviewLabel->clear();
        return;
    }
    const QIcon icon = CommonUi::Icons::themeIcon({name});
    if (!icon.isNull()) {
        m_iconPreviewLabel->setPixmap(icon.pixmap(20, 20));
    } else {
        m_iconPreviewLabel->setText(QStringLiteral("•"));
    }
}

QHash<QString, QString> ConfigDialog::currentVariablesMap() const {
    QHash<QString, QString> vars;
    // The command editor is created before the Variables tab, and a textChanged
    // emitted while the tabs are still being built reaches this function.
    if (!m_varsTable) {
        return vars;
    }
    for (int r = 0; r < m_varsTable->rowCount(); ++r) {
        const auto *kItem = m_varsTable->item(r, 0);
        const auto *vItem = m_varsTable->item(r, 1);
        if (kItem && vItem) {
            const QString k = kItem->text().trimmed();
            const QString v = vItem->text().trimmed();
            if (!k.isEmpty()) {
                vars.insert(k, v);
            }
        }
    }
    return vars;
}

void ConfigDialog::updateCommandVariableStatus() {
    const QString cmd = m_commandEdit->toPlainText();
    QStringList validVars, unknownVars;
    CommandSyntaxHighlighter::findVariables(cmd, m_knownVars, validVars, unknownVars);

    if (!unknownVars.isEmpty()) {
        m_varStatusLabel->setText(tr("⚠️ Undefined variable(s): %1 (add in Variables tab)").arg(unknownVars.join(QStringLiteral(", "))));
        CommonUi::setTextStyle(m_varStatusLabel,
                               {CommonUi::ColorRole::ErrorText, CommonUi::FontScale::Xs, true});
        m_varStatusLabel->show();
    } else {
        m_varStatusLabel->clear();
        m_varStatusLabel->hide();
    }

    const QString expanded = Config::expandVars(cmd, currentVariablesMap());
    m_commandPreviewLabel->setText(tr("Expanded preview: %1").arg(expanded));
}

void ConfigDialog::onTabChanged(int index) {
    if (index == 2) { // Raw JSON tab
        if (QTreeWidgetItem *cur = m_tree->currentItem()) {
            saveDetailToItem(cur);
        }
        const Config config = buildConfigFromUi();
        const QJsonObject obj = CommonUi::JsonMapping::toObject(config, Config::jsonFields());
        const QJsonDocument doc(obj);
        m_jsonView->setPlainText(QString::fromUtf8(doc.toJson(QJsonDocument::Indented)));
    }
}

void ConfigDialog::onSaveClicked() {
    if (QTreeWidgetItem *cur = m_tree->currentItem()) {
        saveDetailToItem(cur);
    }

    const Config config = buildConfigFromUi();
    QString error;
    if (!Config::saveConfig(config, &error)) {
        qCDebug(lcPieMenu) << "saving the config failed:" << error;
        CommonUi::showError(this, tr("Save Failed"), error);
        return;
    }
    qCDebug(lcPieMenu) << "saved" << config.menu.size() << "menu item(s)";

    accept();
}
