# The window menu a client-drawn titlebar hands to the compositor.
#
# xdg_toplevel.show_window_menu is one libwayland call, but it needs three
# pieces Qt does not offer together:
#   * the seat and the serial of the press that asked for the menu, from the
#     public QNativeInterface::QWaylandApplication (Qt >= 6.5);
#   * the window's xdg_toplevel role, which Qt exposes only through
#     QNativeInterface::Private::QWaylandWindow::surfaceRole() (Qt >= 6.5, and
#     the pair KDE's KWindowSystem uses for the same request);
#   * the protocol structs themselves.
#
# That private interface is why this file also owns the Qt private-module
# warning switch: using a *Private module ties the build to one exact Qt
# version, which Qt warns about on purpose. The binding is deliberate (there is
# no public way to reach the role), and it is scoped to this function so it
# cannot hide the same warning for any other module. It never reaches the
# installed package either: no public header includes the private header, and
# GuiPrivate is a PRIVATE link dependency.
#
# All of it is optional. Without the pieces, the titlebar's right-click simply
# does nothing and the build carries on.
function(commonqt_find_wayland_window_menu)
    set(QT_NO_PRIVATE_MODULE_WARNING ON)
    find_package(Qt6 QUIET COMPONENTS GuiPrivate)
    if(NOT Qt6GuiPrivate_FOUND)
        return()
    endif()

    find_package(PkgConfig QUIET)
    if(NOT PkgConfig_FOUND)
        return()
    endif()
    pkg_check_modules(WAYLAND_CLIENT QUIET IMPORTED_TARGET wayland-client)
    pkg_get_variable(WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
    find_program(WAYLAND_SCANNER_EXECUTABLE wayland-scanner)
    if(NOT WAYLAND_CLIENT_FOUND OR NOT WAYLAND_SCANNER_EXECUTABLE
       OR NOT EXISTS "${WAYLAND_PROTOCOLS_DIR}/stable/xdg-shell/xdg-shell.xml")
        return()
    endif()

    # Only the client header is generated: the request marshals through
    # wl_proxy, so the protocol's interface tables never get linked in.
    #
    # It is generated while configuring, not while building, because it is an
    # input to every tool that replays compile_commands.json without building
    # the tree first -- clang-tidy in the lint job, clangd in an editor. The
    # protocol XML is the only input, so a configure is all a fresh header
    # needs; the XML is a configure dependency for the same reason.
    set(protocol_dir "${CMAKE_CURRENT_BINARY_DIR}/wayland-protocols")
    set(header "${protocol_dir}/xdg-shell-client-protocol.h")
    file(MAKE_DIRECTORY "${protocol_dir}")
    execute_process(
        COMMAND "${WAYLAND_SCANNER_EXECUTABLE}" client-header
                "${WAYLAND_PROTOCOLS_DIR}/stable/xdg-shell/xdg-shell.xml"
                "${header}"
        RESULT_VARIABLE scanner_result
        ERROR_VARIABLE scanner_error)
    if(NOT scanner_result EQUAL 0)
        message(WARNING "wayland-scanner failed, the titlebar right-click menu stays "
                        "disabled: ${scanner_error}")
        return()
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${WAYLAND_PROTOCOLS_DIR}/stable/xdg-shell/xdg-shell.xml")

    set(COMMONUI_HAVE_WAYLAND_WINDOW_MENU ON PARENT_SCOPE)
    set(COMMONUI_XDG_SHELL_HEADER "${header}" PARENT_SCOPE)
    set(COMMONUI_XDG_SHELL_INCLUDE_DIR "${protocol_dir}" PARENT_SCOPE)
endfunction()
