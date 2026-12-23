#pragma once

#include "config.h"

#include <QDialog>
#include <QHash>
#include <QSet>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>

// Pie menu configuration dialog with command highlighting.

namespace CommonUi {
class ColorField;
}

class QTreeWidget;
class QTreeWidgetItem;
class QTableWidget;
class QLineEdit;
class QPlainTextEdit;
class QLabel;
class QRadioButton;
class QPushButton;
class QComboBox;
class QTabWidget;
class QWidget;

class CommandSyntaxHighlighter : public QSyntaxHighlighter {
    Q_OBJECT
public:
    explicit CommandSyntaxHighlighter(QTextDocument *parent = nullptr);

    void setKnownVariables(const QSet<QString> &vars);
    const QSet<QString> &knownVariables() const { return m_knownVars; }

    static void findVariables(const QString &command,
                              const QSet<QString> &knownVars,
                              QStringList &validVars,
                              QStringList &unknownVars);

protected:
    void highlightBlock(const QString &text) override;

private:
    QSet<QString> m_knownVars;
    QTextCharFormat m_validVarFormat;
    QTextCharFormat m_unknownVarFormat;
};

class ConfigDialog : public QDialog {
    Q_OBJECT
public:
    explicit ConfigDialog(QWidget *parent = nullptr);
    ~ConfigDialog() override = default;

    Config buildConfigFromUi() const;
    void loadConfigIntoUi(const Config &config);

    static void populateTreeFromMenu(QTreeWidget *tree, const QList<MenuItem> &menu);
    static QList<MenuItem> extractMenuFromTree(const QTreeWidget *tree);

private slots:
    void onTreeCurrentItemChanged(QTreeWidgetItem *current, QTreeWidgetItem *previous);
    void onDetailFieldChanged();
    void onAddItemClicked();
    void onAddSubmenuClicked();
    void onDeleteItemClicked();
    void onMoveUpClicked();
    void onMoveDownClicked();

    void onAddVariableClicked();
    void onRemoveVariableClicked();
    void onVariablesTableChanged();

    void onInsertVariableClicked();
    void onTabChanged(int index);

    void onSaveClicked();

private:
    enum ItemRoles {
        RoleLabel = Qt::UserRole + 1,
        RoleIcon = Qt::UserRole + 2,
        RoleColor = Qt::UserRole + 3,
        RoleCommand = Qt::UserRole + 4,
        RoleIsSubmenu = Qt::UserRole + 5
    };

    void setupUi();
    void setupMenuTab();
    void setupVariablesTab();
    void setupJsonPreviewTab();

    static void populateTreeItem(QTreeWidget *tree, QTreeWidgetItem *parentItem, const MenuItem &item);
    static MenuItem extractMenuItem(const QTreeWidgetItem *treeItem);
    void updateTreeItemVisual(QTreeWidgetItem *item);
    void loadItemToDetail(QTreeWidgetItem *item);
    void saveDetailToItem(QTreeWidgetItem *item);
    void updateIconPreview();
    void updateCommandVariableStatus();
    QHash<QString, QString> currentVariablesMap() const;

    QTabWidget *m_tabs = nullptr;

    // Menu Tab
    QTreeWidget *m_tree = nullptr;
    QPushButton *m_addItemBtn = nullptr;
    QPushButton *m_addSubmenuBtn = nullptr;
    QPushButton *m_deleteItemBtn = nullptr;
    QPushButton *m_moveUpBtn = nullptr;
    QPushButton *m_moveDownBtn = nullptr;

    QWidget *m_detailWidget = nullptr;
    QLabel *m_noSelectionLabel = nullptr;
    QRadioButton *m_commandRadio = nullptr;
    QRadioButton *m_submenuRadio = nullptr;
    QLineEdit *m_labelEdit = nullptr;
    QLineEdit *m_iconEdit = nullptr;
    QLabel *m_iconPreviewLabel = nullptr;
    QComboBox *m_iconPresetsCombo = nullptr;
    CommonUi::ColorField *m_colorField = nullptr;

    QWidget *m_commandGroup = nullptr;
    QPlainTextEdit *m_commandEdit = nullptr;
    CommandSyntaxHighlighter *m_highlighter = nullptr;
    QLabel *m_varStatusLabel = nullptr;
    QLabel *m_commandPreviewLabel = nullptr;
    QPushButton *m_insertVarBtn = nullptr;

    // Variables Tab
    QTableWidget *m_varsTable = nullptr;
    QPushButton *m_addVarBtn = nullptr;
    QPushButton *m_removeVarBtn = nullptr;

    // JSON Tab
    QPlainTextEdit *m_jsonView = nullptr;
    QPushButton *m_copyJsonBtn = nullptr;

    // Footer
    QPushButton *m_saveBtn = nullptr;
    QPushButton *m_cancelBtn = nullptr;

    QSet<QString> m_knownVars;
    bool m_updatingDetail = false;
    bool m_updatingVars = false;
};
