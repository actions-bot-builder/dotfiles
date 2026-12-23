#pragma once

#include "inspectorwidget.h"
#include "keyboardview.h"
#include "models.h"
#include <QComboBox>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QStatusBar>
#include <QWidget>

// Kanata Viewer main window.

class MainWindow : public QWidget {
    Q_OBJECT
public:
    explicit MainWindow(QString configPath, QWidget *parent = nullptr);
    ~MainWindow() override;

public slots:
    void activateExisting();

private slots:
    void onLayerChanged(const QString &layerName);
    void onSearchChanged(const QString &text);
    void onKeyClicked(const KeyDefinition &keyDef);
    void onKeyHovered(const KeyDefinition &keyDef);
    void reloadConfig();

private:
    /// Parses `m_configPath` into `m_config`. On failure the current config is
    /// left untouched and `m_loadError` explains why.
    bool loadConfig();
    void setupUi();
    void showStatus(const QString &message);

    QString m_configPath;
    KanataConfig m_config;
    QString m_loadError;

    QComboBox *m_layerSelector = nullptr;
    QLineEdit *m_searchBox = nullptr;
    QPushButton *m_reloadBtn = nullptr;
    QScrollArea *m_scrollArea = nullptr;
    KeyboardViewWidget *m_keyboardView = nullptr;
    InspectorWidget *m_inspector = nullptr;
    QStatusBar *m_statusBar = nullptr;
};
