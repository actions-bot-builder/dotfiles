# QtWayland keeps the xdg_toplevel tiled-edge flags on its platform window.
# This is a private Qt API, so tile-aware chrome is available only when the
# matching Qt Wayland private development module is installed.
function(commonqt_find_wayland_window_tiling)
    if(Qt6_VERSION VERSION_LESS 6.7.0)
        return()
    endif()

    set(QT_NO_PRIVATE_MODULE_WARNING ON)
    find_package(Qt6 QUIET COMPONENTS WaylandClientPrivate)
    if(Qt6WaylandClientPrivate_FOUND)
        set(COMMONUI_HAVE_WAYLAND_WINDOW_TILING ON PARENT_SCOPE)
    endif()
endfunction()
