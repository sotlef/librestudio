# This file is part of the LibreStudio project.
#
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at http://mozilla.org/MPL/2.0/.

# "Scribe" -- a text editor with tabs and a session that never asks about
# unsaved files, built on the editor and the com.sun.star.code.* services of
# "Code" (code/) but with its own shell, commands and window.
#
# The shape is code/CMakeLists.txt's, and so is the reason for it: a real
# sfx2/framework app (SfxObjectShell/SfxViewShell pair, declarative
# menubar/toolbar/statusbar from uiconfig XML, dispatched through a real
# SfxDispatcher via a compiled .sdi slot table) whose model is built by hand and
# handed to the office's FrameLoader -- basctl's SID_BASICIDE_APPEAR pattern --
# so it stays a plain add_executable() with no .component file of its own.
#
# What it does not repeat is the rest of an IDE: no start window, no projects,
# no sidebar, no Output dock, no workbench front-end.  What it adds is
# source/session.cxx, which keeps a snapshot of every tab behind the user's back
# and puts the whole session back on the next start.

librestudio_add_sdi_target(scribe_sdi
    SDI        "${CMAKE_SOURCE_DIR}/scribe/sdi/scribeslots.sdi"
    EXPORTS    "${CMAKE_SOURCE_DIR}/scribe/sdi/scribe.sdi"
    OUTPUT_DIR "${CMAKE_BINARY_DIR}/SdiTarget/scribe/sdi"
    INCLUDES   "${CMAKE_SOURCE_DIR}/scribe/inc" "${CMAKE_SOURCE_DIR}/svx/sdi" "${CMAKE_SOURCE_DIR}/sfx2/sdi")

add_executable(scribe
    "${CMAKE_SOURCE_DIR}/scribe/source/scribeapp.cxx"
    "${CMAKE_SOURCE_DIR}/scribe/source/scribedocshell.cxx"
    "${CMAKE_SOURCE_DIR}/scribe/source/scribeviewshell.cxx"
    "${CMAKE_SOURCE_DIR}/scribe/source/editpanel.cxx"
    # Run: the command the user types runs through codeservices::RunProcess on a
    # thread of its own (source/runmanager.cxx) and its printing goes to the dock
    # below.  Both lean on codecommon, which is already linked.
    "${CMAKE_SOURCE_DIR}/scribe/source/runmanager.cxx"
    "${CMAKE_SOURCE_DIR}/scribe/source/runoutputwindow.cxx"
    # Macros: the recording of commands and the macros saved under a name
    # (source/macromanager.cxx), and the two dialogs that name one and choose one
    # (source/macrodialogs.cxx).  Nothing here needs the office's scripting stack --
    # a macro is the list of commands, replayed through the frame's dispatcher.
    "${CMAKE_SOURCE_DIR}/scribe/source/macromanager.cxx"
    "${CMAKE_SOURCE_DIR}/scribe/source/macrodialogs.cxx"
    # Window > Windows...: every open tab listed, to show, write or close.  It works
    # on the panel's tabs, which are pages of this executable rather than the back
    # end's, so it lives here rather than beside the menu that opens it (unlike the
    # menu itself, which only asks the panel through scribecore).
    "${CMAKE_SOURCE_DIR}/scribe/source/windowsdialog.cxx"
    # Edit > Find... / Replace...: the dialog of the search in the tab that is
    # showing, its options and histories kept in the editor's settings file.
    "${CMAKE_SOURCE_DIR}/scribe/source/finddialog.cxx"
    # Options...: the dialog of code/source, compiled here as well as into "code"
    # because both applications open their own tree of pages through it; and
    # Scribe's pages, which are what that tree holds here (tabs and indentation,
    # the font and the caret, what an unsaved tab looks like).
    "${CMAKE_SOURCE_DIR}/code/source/optionsdialog.cxx"
    "${CMAKE_SOURCE_DIR}/scribe/source/optionspages.cxx"
    "${CMAKE_SOURCE_DIR}/scribe/source/session.cxx")

target_compile_definitions(scribe PRIVATE VCL_INTERNALS)

target_include_directories(scribe PRIVATE
    "${CMAKE_SOURCE_DIR}/scribe/source"
    "${CMAKE_SOURCE_DIR}/scribe/inc"
    "${CMAKE_SOURCE_DIR}/scribe/sdi"
    "${scribe_sdi_INCLUDE_DIR}"
    "${OFFICECFG_INCLUDE_DIR}"
    "${udkapi_normal_HEADERS_INCLUDE_DIR}"
    "${offapi_normal_HEADERS_INCLUDE_DIR}"
    "${codeapi_normal_HEADERS_INCLUDE_DIR}")

add_dependencies(scribe scribe_sdi udkapi_normal_headers offapi_normal_headers
    codeapi_normal_headers gcc3_uno officecfg_registry officecfg_headers
    program_services_rdb program_types_rdb program_offapi_rdb program_oovbaapi_rdb
    program_codeapi_rdb
    # The back end, which is not linked but is what the window talks to: the
    # document manager the tabs show documents of, and the semantic-token
    # controller the highlighting goes through.  Both are dlopen()ed UNO
    # components (code/CMakeLists.txt's codeservices), discovered through
    # services.rdb exactly as "code" discovers them.
    codeservices
    # The editor's Go To Line dialog is code/ui/gotolinedialog.ui, which
    # code::CodeEditView loads by that name -- so Scribe needs Code's .ui files
    # in the build tree too, not only its own.
    code_uiconfig
    # Runtime-only pieces the bootstrap and the ordinary widgets need without
    # ever being linked; see the long comment on "code"'s own
    # add_dependencies() for what each one was found to break.
    uui filterconfig i18nsearch vcl_uiconfig package2 cui)

if (ENABLE_GTK3)
    add_dependencies(scribe vclplug_gtk3)
endif()
if (ENABLE_QT6)
    add_dependencies(scribe vclplug_qt6)
endif()
if (ENABLE_WIN)
    add_dependencies(scribe vclplug_win)
endif()

# codeedit: the editor widget, the settings it reads and the thread bridge it
# listens through (code/CMakeLists.txt explains why those three are a library).
# No svx/svxcore here: none of Scribe's dialogs come from cui or svx.
#
# codecommon for the encoding table (the Run command runs through its process
# helper and the encoding chooser lists from the same table a document is read
# with); scribecore for what the executable and scribeui below both need.
target_link_libraries(scribe PRIVATE Boost::boost ICU::uc ICU::i18n
    codeedit scribecore codecommon
    basegfx comphelper cppu cppuhelper sal sfx fwk svl svt tk tl ucbhelper utl vcl
    vclmain)

# --- scribecore ------------------------------------------------------------
#
# The language table and the tab that is showing: the first is read by the
# highlighting provider inside this executable and by the Syntax sub-menu inside
# scribeui, the second is written by the shell and read by that menu.  A library
# of their own because a shared library cannot link an executable's objects.
# The store that the session, the launch history and Recent Files are kept in
# lives here too: the recent list is written by the shell (in the executable)
# and read and cleared by the Recent Files menu (in scribeui), and a file shared
# between two images is exactly what this library exists for.
#
# SHARED, and that is the point rather than a detail: two images linked against
# one static library hold one copy of the table and one copy of the state *each*.
# For the read-only table that is only wasteful; for the tab that is showing it is
# broken -- the shell wrote the executable's copy while the menu read scribeui's,
# which measured as an Encoding menu with every item greyed and none marked.  One
# image, one copy, one answer.
add_library(scribecore SHARED
    "${CMAKE_CURRENT_SOURCE_DIR}/source/languages.cxx"
    "${CMAKE_CURRENT_SOURCE_DIR}/source/appstate.cxx"
    "${CMAKE_CURRENT_SOURCE_DIR}/source/store.cxx")
# The generated headers are PUBLIC like codecommon's: languages.hxx names a
# com.sun.star.code type, and scribeui below reads that header rather than a copy
# of it -- which is the whole point of the two sharing one table.
target_include_directories(scribecore PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/source"
    "${udkapi_normal_HEADERS_INCLUDE_DIR}"
    "${offapi_normal_HEADERS_INCLUDE_DIR}"
    "${codeapi_normal_HEADERS_INCLUDE_DIR}")
add_dependencies(scribecore udkapi_normal_headers offapi_normal_headers codeapi_normal_headers)
# codecommon for the encoding table store.cxx reads and writes files through;
# Boost::boost for the JSON of the session, launch history and recent list.
target_link_libraries(scribecore PUBLIC comphelper cppu cppuhelper sal codecommon Boost::boost)

# Not a component -- nothing here is instantiated by name -- but it has to be in
# the program directory all the same, because both the executable and scribeui
# carry a DT_NEEDED entry for it.
librestudio_set_library_output_name(scribecore scribecore OOO)
install(TARGETS scribecore LIBRARY DESTINATION program)

# --- scribeui --------------------------------------------------------------
#
# The two sub-menus whose items are a table: a popup-menu controller is made by
# the framework by name through the service manager, so it has to be a component
# in a library the registry names -- it cannot live in the executable.  Named in
# scribe/util/scribeui.component and bound to its command in officecfg's
# UI/Controller.xcu; codesidebar is the same arrangement for "Code"'s two.
add_library(scribeui SHARED
    "${CMAKE_CURRENT_SOURCE_DIR}/source/menuctrollers.cxx"
    # Window: the open tabs.  A controller for the same reason the two above are:
    # the rows are one per tab, and the StateMethod of a slot cannot say which of
    # them is the one on.
    "${CMAKE_CURRENT_SOURCE_DIR}/source/windowmenucontroller.cxx"
    # Recent Files: the files opened last, kept in store.cxx (scribecore) and
    # asked of it each time the menu opens.
    "${CMAKE_CURRENT_SOURCE_DIR}/source/recentfilesmenucontroller.cxx")
target_include_directories(scribeui PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/source"
    "${udkapi_normal_HEADERS_INCLUDE_DIR}"
    "${offapi_normal_HEADERS_INCLUDE_DIR}"
    "${codeapi_normal_HEADERS_INCLUDE_DIR}")
add_dependencies(scribeui udkapi_normal_headers offapi_normal_headers codeapi_normal_headers)
target_link_libraries(scribeui PRIVATE scribecore codecommon
    comphelper cppu cppuhelper sal svt tk tl vcl)

librestudio_add_component(scribeui
    COMPONENT "${CMAKE_CURRENT_SOURCE_DIR}/util/scribeui.component"
    LIBRARY   scribeui
    LAYER     OOO)

librestudio_set_library_output_name(scribeui scribeui OOO)

install(TARGETS scribeui LIBRARY DESTINATION program)

# Runtime-only, like the services: the window asks for these two by name through
# the registry, so building Scribe has to build and register them.
add_dependencies(scribe scribeui)

# Same reason every vcl workbench program gets one: UNO and the config manager
# read their bootstrap from "<program name>rc".
librestudio_generate_unorc("${LIBRESTUDIO_PROGRAM_DIR}/scriberc")

install(TARGETS scribe RUNTIME DESTINATION program)

# --- UIConfig_scribe -----------------------------------------------------
#
# Installed where PresetHandler looks for a module's own strips: the directory
# is officecfg's ooSetupFactoryShortName for com.sun.star.scribe.TextDocument,
# "Scribe" (officecfg/registry/data/org/openoffice/Setup.xcu).
set(SCRIBE_UICONFIG_MENUBAR_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/scribe/menubar/menubar.xml")
set(SCRIBE_UICONFIG_TOOLBAR_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/scribe/toolbar/standardbar.xml")
set(SCRIBE_UICONFIG_STATUSBAR_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/scribe/statusbar/statusbar.xml")
set(SCRIBE_UICONFIG_POPUPMENU_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/scribe/popupmenu/notebookbar.xml")
set(SCRIBE_UI_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/scribe/ui/editormdi.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/scribe/ui/editordocumentcontent.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/scribe/ui/encodingdialog.ui"
    # Run > Run..., and the content of the Output pane the printing goes to (loaded by
    # the docking window's own constructor, the way starmath's command window loads
    # modules/smath/ui/editwindow.ui).
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/scribe/ui/rundialog.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/scribe/ui/runoutput.ui"
    # Macros > Save Recording (the name a recording is kept under) and Macros >
    # Manage Macros (the saved ones, to run or remove).
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/scribe/ui/macrosavedialog.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/scribe/ui/macromanagedialog.ui"
    # Window > Windows...: the table of every open tab.
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/scribe/ui/windowsdialog.ui"
    # Edit > Find... / Replace...: the dialog and the page loaded into each of
    # its two tabs.
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/scribe/ui/finddialog.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/scribe/ui/findpage.ui"
    # The pages of the Options dialog.  The dialog itself is
    # code/uiconfig/code/ui/optionsdialog.ui, which code_uiconfig (a dependency of
    # this target) already puts in the build tree for the same reason the editor's
    # Go To Line dialog is there.
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/scribe/ui/optionspage_editorgeneral.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/scribe/ui/optionspage_appearance.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/scribe/ui/optionspage_tabs.ui")

# notebookbar.ui goes somewhere the other weld .ui files of this module do not:
# the office builds the tabbed interface itself and asks for the file as
# "modules/Scribe/ui/" + the mode's CommandArg (scribe/source/scribeviewshell.cxx
# hands StateMethod that prefix, and framework/source/accelerators/presethandler.cxx
# turns "modules/<short name>/<kind>" into the path below).
set(SCRIBE_NOTEBOOKBAR_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/scribe/ui/notebookbar.ui")

install(FILES ${SCRIBE_NOTEBOOKBAR_FILES}
    DESTINATION share/config/soffice.cfg/modules/Scribe/ui)

install(FILES ${SCRIBE_UICONFIG_MENUBAR_FILES}
    DESTINATION share/config/soffice.cfg/modules/Scribe/menubar)
install(FILES ${SCRIBE_UICONFIG_TOOLBAR_FILES}
    DESTINATION share/config/soffice.cfg/modules/Scribe/toolbar)
install(FILES ${SCRIBE_UICONFIG_STATUSBAR_FILES}
    DESTINATION share/config/soffice.cfg/modules/Scribe/statusbar)
# What the ribbon's button at the end of the tab row shows -- the office asks for
# it by the resource name "popupmenu/notebookbar", so it goes beside the other
# strips of the module (see the file's own comment).
install(FILES ${SCRIBE_UICONFIG_POPUPMENU_FILES}
    DESTINATION share/config/soffice.cfg/modules/Scribe/popupmenu)
install(FILES ${SCRIBE_UI_FILES} DESTINATION share/config/soffice.cfg/scribe/ui)

# The same files copied into the build tree, which is what a run from
# build/instdir reads -- the arrangement code/CMakeLists.txt sets up for "code".
set(_scribe_uiconfig_outputs "")
foreach (_scribe_pair
        "SCRIBE_UICONFIG_MENUBAR_FILES:modules/Scribe/menubar"
        "SCRIBE_UICONFIG_TOOLBAR_FILES:modules/Scribe/toolbar"
        "SCRIBE_UICONFIG_STATUSBAR_FILES:modules/Scribe/statusbar"
        "SCRIBE_UICONFIG_POPUPMENU_FILES:modules/Scribe/popupmenu"
        "SCRIBE_NOTEBOOKBAR_FILES:modules/Scribe/ui"
        "SCRIBE_UI_FILES:scribe/ui")
    string(REPLACE ":" ";" _scribe_pair "${_scribe_pair}")
    list(GET _scribe_pair 0 _scribe_var)
    list(GET _scribe_pair 1 _scribe_dir)
    foreach (_scribe_src IN LISTS ${_scribe_var})
        get_filename_component(_scribe_name "${_scribe_src}" NAME)
        set(_scribe_dest
            "${LIBRESTUDIO_SHARE_DIR}/config/soffice.cfg/${_scribe_dir}/${_scribe_name}")
        add_custom_command(
            OUTPUT "${_scribe_dest}"
            COMMAND ${CMAKE_COMMAND} -E make_directory
                    "${LIBRESTUDIO_SHARE_DIR}/config/soffice.cfg/${_scribe_dir}"
            COMMAND ${CMAKE_COMMAND} -E copy "${_scribe_src}" "${_scribe_dest}"
            DEPENDS "${_scribe_src}"
            COMMENT "Copying ${_scribe_name} into build-tree soffice.cfg/${_scribe_dir}"
            VERBATIM)
        list(APPEND _scribe_uiconfig_outputs "${_scribe_dest}")
    endforeach ()
endforeach ()

add_custom_target(scribe_uiconfig ALL DEPENDS ${_scribe_uiconfig_outputs})

# Building the executable is not enough to run it: its menus, toolbars, status
# bar and .ui files have to be in the build tree's share/config too.
add_dependencies(scribe scribe_uiconfig)

if (LIBRESTUDIO_ENABLE_SCRIBE_APPIMAGE)
    if (LIBRESTUDIO_APPMAGETOOL)
        set(_scribe_appimagetool "${LIBRESTUDIO_APPMAGETOOL}")
    elseif (DEFINED ENV{APPMAGETOOL} AND NOT "$ENV{APPMAGETOOL}" STREQUAL "")
        set(_scribe_appimagetool "$ENV{APPMAGETOOL}")
    else ()
        find_program(_scribe_appimagetool_found NAMES appimagetool appimagetool.AppImage)
        set(_scribe_appimagetool "${_scribe_appimagetool_found}")
    endif ()
    if (NOT _scribe_appimagetool OR NOT EXISTS "${_scribe_appimagetool}")
        message(FATAL_ERROR
            "LIBRESTUDIO_ENABLE_SCRIBE_APPIMAGE needs appimagetool: set "
            "LIBRESTUDIO_APPMAGETOOL to its path, set the APPMAGETOOL environment "
            "variable, or put appimagetool in PATH")
    endif ()

    set(_scribe_appimage_deps)
    foreach (_scribe_appimage_target IN ITEMS
            scribe scribeui codeservices configmgr desktopbe1 docmodel fsstorage gcc3_uno
            i18npool lng localedata_en localedata_euro package2 stocservices ucb1 ucpfile1
            uui avmedia chart2api dbtools editeng svxcore svx unoxml xo xstor fps_office
            vclplug_gtk3 filterconfig i18nsearch vcl_uiconfig code_uiconfig scribe_uiconfig
            postprocess_images officecfg_registry
            program_services_rdb program_types_rdb program_offapi_rdb program_oovbaapi_rdb
            program_codeapi_rdb)
        if (TARGET ${_scribe_appimage_target})
            list(APPEND _scribe_appimage_deps ${_scribe_appimage_target})
        endif ()
    endforeach ()

    add_custom_target(scribe_appimage ALL
        COMMAND ${CMAKE_COMMAND} -E env
                "APPMAGETOOL=${_scribe_appimagetool}"
                "BUILD_DIR=${CMAKE_BINARY_DIR}"
                "OUT_DIR=${CMAKE_BINARY_DIR}/scribe-appimage"
                bash "${CMAKE_CURRENT_SOURCE_DIR}/appimage/build-appimage.sh"
        DEPENDS ${_scribe_appimage_deps}
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        COMMENT "Building Scribe AppImage"
        VERBATIM)
endif ()
