import QtQml
import Watchers.Native 1.0 as Native

// QML-owned playback state and request signals with the native MPRIS2 D-Bus
// transport. Hosts connect the request signals to their playback engine.
Native.NativeMprisService { }
