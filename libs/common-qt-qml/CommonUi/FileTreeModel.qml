import QtQml
import Watchers.Native 1.0 as Native

// QML-callable form of CommonUi::FileTreeModel with JS traversal and
// decoration callbacks. The underlying model builds a complete multi-root
// tree; use FileTree for lazy directory expansion in large trees.
Native.NativeFileTreeModel { }
