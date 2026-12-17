import QtQml
import Watchers.Native 1.0 as Native

// Git calls are available synchronously for worker threads and asynchronously
// for UI callers so a fetch, hook or large repository cannot freeze the view.
Native.NativeGitRepository { }
