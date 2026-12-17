import QtQml
import Watchers.Native 1.0 as Native

// QML-friendly variant of CommonUi::EntityListModel<T>. It owns map rows and
// exposes their keys as model roles while keeping the generic storage and
// filtering work in the shared native plugin.
Native.NativeEntityListModel { }
