#pragma once

#include "../models/track_item.h"
#include <QDialog>
#include <QLineEdit>
#include <QSpinBox>
#include <QStringList>

// Dialog for editing audio tags.

class QLabel;
class QEvent;
class QObject;

namespace CommonUi {
class InlineCompleter;
}

class TagEditorDialog : public QDialog {
  Q_OBJECT

public:
  explicit TagEditorDialog(const TrackItem &item, QWidget *parent = nullptr);
  TagEditorDialog(const TrackItem &item, const QStringList &knownArtists,
                  QWidget *parent = nullptr);
  TrackItem updatedTrackItem() const;

private slots:
  void onSaveClicked();
  void onInferFromPathClicked();

private:
  void setupUi();
  void updateSimilarArtistHint();
  bool eventFilter(QObject *watched, QEvent *event) override;

  TrackItem m_item;
  QStringList m_knownArtists;
  QLineEdit *m_titleEdit = nullptr;
  QLineEdit *m_artistEdit = nullptr;
  CommonUi::InlineCompleter *m_artistCompleter = nullptr;
  QLabel *m_similarArtistHint = nullptr;
  QString m_currentSimilarArtist;
  QLineEdit *m_albumEdit = nullptr;
  QLineEdit *m_genreEdit = nullptr;
  QSpinBox *m_yearSpin = nullptr;
  QSpinBox *m_trackSpin = nullptr;
};
