import QtQml
import Watchers.Native 1.0 as Native

// QML-facing CommonQt::TextFileCodec: preserve encoding and line endings while
// loading and saving edited text through the shared native codec.
Native.NativeTextFileCodec { }
