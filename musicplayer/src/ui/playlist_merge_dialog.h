#pragma once

#include "../models/playlist_manager.h"
#include <QDialog>
#include <QList>

class QTreeWidget;
class QTreeWidgetItem;

/// Lets the user choose which other device's M3U8 changes are imported into the
/// internal XSPF playlists. Unchecked changes are discarded when "Apply" is
/// pressed; choosing "Keep Local" overwrites the shared copies instead. Closing
/// the dialog is a third answer: it writes nothing and leaves the divergence
/// untouched, so an accidental Escape cannot cost a playlist its tracks.
class PlaylistMergeDialog : public QDialog {
  Q_OBJECT

public:
  enum class Outcome {
    Cancel,    ///< nothing was chosen: leave both sides as they are
    Apply,     ///< import the selected changes, keep local for the rest
    KeepLocal, ///< ignore the device edits and re-export the internal playlists
  };

  explicit PlaylistMergeDialog(const QList<PlaylistSyncChange> &changes, QWidget *parent = nullptr);

  QList<PlaylistSyncChange> selectedChanges() const;
  Outcome outcome() const { return m_outcome; }

private:
  void setAllChecked(bool checked);

  QList<PlaylistSyncChange> m_changes;
  QTreeWidget *m_tree = nullptr;
  Outcome m_outcome = Outcome::Cancel;
};
