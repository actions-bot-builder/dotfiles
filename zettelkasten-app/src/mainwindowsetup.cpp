#include "mainwindow.h"

#include <common-qt/code_text_edit.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>

#include <QTabBar>

void MainWindow::setupUi() {
  setWindowTitle("Zettelkasten");
  resize(1120, 720);

  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(8, 8, 8, 8);
  rootLayout->setSpacing(8);

  m_search = new QLineEdit(this);
  m_search->setObjectName("searchInput");
  m_search->setPlaceholderText("Search notes and tags...");
  rootLayout->addWidget(m_search);

  auto *toolbar = new QHBoxLayout();
  m_tagsOnly = new QCheckBox("Tags only", this);
  m_tagsOnly->setObjectName("tagsOnlyCheckBox");
  toolbar->addWidget(m_tagsOnly);
  toolbar->addStretch(1);

  m_pullButton = new QPushButton("Pull", this);
  m_pullButton->setObjectName("pullButton");
  auto *newButton = new QPushButton("New", this);
  newButton->setObjectName("newButton");
  m_saveButton = new QPushButton("Save", this);
  m_saveButton->setObjectName("saveButton");
  if (m_repositoryPath.isEmpty()) {
    const QString message = "Set ZETTELKASTEN_DIR in CommonUI Apps Installer "
                            "to load and save notes";
    m_pullButton->setEnabled(false);
    m_pullButton->setToolTip(message);
    m_saveButton->setEnabled(false);
    m_saveButton->setToolTip(message);
  }
  toolbar->addWidget(m_pullButton);
  toolbar->addWidget(newButton);
  toolbar->addWidget(m_saveButton);
  rootLayout->addLayout(toolbar);

  auto *splitter = new CommonUi::GripSplitter(Qt::Horizontal, this);
  m_noteList = new QListWidget(this);
  m_noteList->setObjectName("noteList");
  m_noteList->setMinimumWidth(210);
  splitter->addWidget(m_noteList);

  auto *editorPanel = new QWidget(this);
  auto *editorLayout = new QVBoxLayout(editorPanel);
  editorLayout->setContentsMargins(4, 0, 0, 0);
  editorLayout->setSpacing(7);

  m_noteHeading = new QLabel("Select a note", editorPanel);
  m_noteHeading->setObjectName("heading");
  editorLayout->addWidget(m_noteHeading);

  m_editor = new CommonUi::CodeTextEdit(editorPanel);
  m_editor->setObjectName("noteEditor");
  // The code font is the note font: applying it to the widget covers the
  // placeholder, and the document font below covers the text itself.
  CommonUi::applyCodeFont(m_editor);
  m_editor->setPlaceholderText("Write a note in Markdown...");
  m_editor->setLineWrapMode(QPlainTextEdit::WidgetWidth);
  editorLayout->addWidget(m_editor, 1);

  m_tags = new CommonUi::TagChipEditor(editorPanel);
  m_tags->setObjectName("tagsInput");
  m_tags->setAllowCustomTags(true);
  editorLayout->addWidget(m_tags);
  splitter->addWidget(editorPanel);
  splitter->setSizes({310, 810});
  rootLayout->addWidget(splitter, 1);

  m_status = new QLabel(this);
  m_status->setObjectName("status");
  rootLayout->addWidget(m_status);

  connect(m_search, &QLineEdit::textChanged, this, &MainWindow::filterNotes);
  connect(m_tagsOnly, &QCheckBox::toggled, this, &MainWindow::filterNotes);
  connect(
      m_noteList, &QListWidget::currentItemChanged, this,
      [this](QListWidgetItem *, QListWidgetItem *) { selectCurrentNote(); });
  connect(newButton, &QPushButton::clicked, this, &MainWindow::createNote);
  connect(m_pullButton, &QPushButton::clicked, this, &MainWindow::pullNotes);
  connect(m_saveButton, &QPushButton::clicked, this, &MainWindow::saveNote);
  connect(m_editor, &QPlainTextEdit::textChanged, this, [this]() {
    if (!m_loadingNote) {
      captureCurrentNote();
    }
  });
  connect(m_tags, &CommonUi::TagChipEditor::tagsChanged, this, [this]() {
    if (!m_loadingNote) {
      captureCurrentNote();
    }
  });

  auto *shortcuts = new CommonUi::ShortcutMap(this);
  shortcuts->add(QKeySequence("Ctrl+S"), [this]() { saveNote(); }, "Save note");
  shortcuts->add(
      QKeySequence("Ctrl+N"), [this]() { createNote(); }, "New note");
  shortcuts->add(
      QKeySequence("Ctrl+F"),
      [this]() {
        m_search->setFocus();
        m_search->selectAll();
      },
      "Focus search");
  shortcuts->add(QKeySequence("Ctrl+1"), m_tagsOnly, "Tags only");
  shortcuts->add(QKeySequence("Ctrl+Q"), [this]() { close(); }, "Quit");
  shortcuts->add(
      QKeySequence("F1"),
      [this, shortcuts]() {
        shortcuts->showHelpDialog(this, "Zettelkasten Shortcuts");
      },
      "Keyboard shortcuts");

  // Editing in place: a single Escape must not close the editor.
  CommonUi::EscapeHandler::install(this,
                                   {.onSingleEscape =
                                        [this]() {
                                          if (!m_search->text().isEmpty()) {
                                            m_search->clear();
                                            return true;
                                          }
                                          return false;
                                        },
                                    .onDoubleEscape = [this]() { close(); },
                                    .doubleEscapeTimeoutMs = 600});

  auto *searchController =
      new CommonUi::SearchListController(m_search, m_noteList, this);
  connect(searchController, &CommonUi::SearchListController::activated, this,
          [this](const QModelIndex &) {
            m_editor->setFocus();
            m_editor->moveCursor(QTextCursor::End);
          });
  connect(searchController, &CommonUi::SearchListController::searchFocused,
          this,
          [this]() { m_search->setCursorPosition(m_search->text().size()); });
}

QUndoStack *MainWindow::noteHistory() const { return m_noteStack; }
