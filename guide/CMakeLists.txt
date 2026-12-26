# This file is part of the LibreStudio project.
#
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at http://mozilla.org/MPL/2.0/.

librestudio_find_package(NAME ZLIB)
librestudio_pkgconfig(MODULES md4c)

librestudio_add_sdi_target(guide_sdi
    SDI        "${CMAKE_SOURCE_DIR}/guide/sdi/guideslots.sdi"
    EXPORTS    "${CMAKE_SOURCE_DIR}/guide/sdi/guide.sdi"
    OUTPUT_DIR "${CMAKE_BINARY_DIR}/SdiTarget/guide/sdi"
    INCLUDES   "${CMAKE_SOURCE_DIR}/guide/inc" "${CMAKE_SOURCE_DIR}/svx/sdi" "${CMAKE_SOURCE_DIR}/sfx2/sdi")

add_library(guidecontent STATIC
    "${CMAKE_SOURCE_DIR}/guide/source/guidecontent.cxx")
set_target_properties(guidecontent PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(guidecontent PUBLIC
    "${CMAKE_SOURCE_DIR}/guide/source"
    "${CMAKE_SOURCE_DIR}/guide/inc"
    "${guideapi_normal_HEADERS_INCLUDE_DIR}"
    "${udkapi_normal_HEADERS_INCLUDE_DIR}"
    "${offapi_normal_HEADERS_INCLUDE_DIR}")
add_dependencies(guidecontent udkapi_normal_headers offapi_normal_headers
    guideapi_normal_headers)
target_link_libraries(guidecontent PUBLIC ${LIBRESTUDIO_MD4C_TARGET} ICU::uc)

add_library(guideservices SHARED
    "${CMAKE_SOURCE_DIR}/guide/source/guideservices_project.cxx"
    "${CMAKE_SOURCE_DIR}/guide/source/guideservices_export.cxx"
    "${CMAKE_SOURCE_DIR}/guide/source/guideservices_import.cxx"
    "${CMAKE_SOURCE_DIR}/guide/source/guideservices_template.cxx"
    "${CMAKE_SOURCE_DIR}/guide/source/guideservices_registry.cxx"
    "${CMAKE_SOURCE_DIR}/guide/source/guideservices_lohelp.cxx"
    "${CMAKE_SOURCE_DIR}/guide/source/guideproject.cxx"
    "${CMAKE_SOURCE_DIR}/guide/source/guideexport.cxx"
    "${CMAKE_SOURCE_DIR}/guide/source/guidetemplate.cxx"
    "${CMAKE_SOURCE_DIR}/guide/source/guideimport.cxx"
    "${CMAKE_SOURCE_DIR}/guide/source/guidezip.cxx")
target_include_directories(guideservices PRIVATE
    "${CMAKE_SOURCE_DIR}/guide/source"
    "${CMAKE_SOURCE_DIR}/guide/inc"
    "${udkapi_normal_HEADERS_INCLUDE_DIR}"
    "${offapi_normal_HEADERS_INCLUDE_DIR}"
    "${guideapi_normal_HEADERS_INCLUDE_DIR}")
add_dependencies(guideservices udkapi_normal_headers offapi_normal_headers
    guideapi_normal_headers guidecontent)
target_include_directories(guideservices PRIVATE "${LIBXML2_INCLUDE_DIRS}")
target_link_libraries(guideservices PRIVATE guidecontent comphelper cppu cppuhelper
    sal utl ${LIBRESTUDIO_ZLIB_TARGET} LibXml2::LibXml2 ICU::uc ICU::i18n)
librestudio_add_component(guideservices
    COMPONENT "${CMAKE_SOURCE_DIR}/guide/util/guideservices.component"
    LIBRARY   guideservices
    LAYER     OOO)
librestudio_set_library_output_name(guideservices guideservices OOO)
install(TARGETS guideservices LIBRARY DESTINATION program)

add_executable(guide
    "${CMAKE_SOURCE_DIR}/guide/source/guideapp.cxx"
    "${CMAKE_SOURCE_DIR}/guide/source/guidedocshell.cxx"
    "${CMAKE_SOURCE_DIR}/guide/source/guideviewshell.cxx"
    "${CMAKE_SOURCE_DIR}/guide/source/guidepanel.cxx"
    "${CMAKE_SOURCE_DIR}/guide/source/guideeditor.cxx"
    "${CMAKE_SOURCE_DIR}/guide/source/guidedialogs.cxx"
    "${CMAKE_SOURCE_DIR}/guide/source/guidefields.cxx"
    "${CMAKE_SOURCE_DIR}/guide/source/guidemarkdown.cxx"
    "${CMAKE_SOURCE_DIR}/guide/source/guidesidebar.cxx")

target_compile_definitions(guide PRIVATE VCL_INTERNALS)

target_include_directories(guide PRIVATE
    "${CMAKE_SOURCE_DIR}/guide/source"
    "${CMAKE_SOURCE_DIR}/guide/inc"
    "${CMAKE_SOURCE_DIR}/guide/sdi"
    "${guide_sdi_INCLUDE_DIR}"
    "${OFFICECFG_INCLUDE_DIR}"
    "${udkapi_normal_HEADERS_INCLUDE_DIR}"
    "${offapi_normal_HEADERS_INCLUDE_DIR}"
    "${guideapi_normal_HEADERS_INCLUDE_DIR}")

add_dependencies(guide guide_sdi udkapi_normal_headers offapi_normal_headers
    guideapi_normal_headers gcc3_uno
    officecfg_registry officecfg_headers
    program_services_rdb program_types_rdb program_offapi_rdb program_oovbaapi_rdb
    program_codeapi_rdb program_guideapi_rdb guideservices
    uui filterconfig i18nsearch vcl_uiconfig package2 cui postprocess_images)

if (ENABLE_GTK3)
    add_dependencies(guide vclplug_gtk3)
endif()
if (ENABLE_QT6)
    add_dependencies(guide vclplug_qt6)
endif()
if (ENABLE_WIN)
    add_dependencies(guide vclplug_win)
endif()

target_link_libraries(guide PRIVATE Boost::boost ICU::uc ICU::i18n
    guidecontent
    codeedit
    editeng svx svxcore
    comphelper cppu cppuhelper sal sfx fwk svl svt tk tl ucbhelper utl vcl vclmain)

librestudio_generate_unorc("${LIBRESTUDIO_PROGRAM_DIR}/guiderc")

install(TARGETS guide RUNTIME DESTINATION program)

set(GUIDE_UICONFIG_MENUBAR_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/guide/menubar/menubar.xml")
set(GUIDE_UICONFIG_TOOLBAR_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/guide/toolbar/standardbar.xml")
set(GUIDE_UICONFIG_STATUSBAR_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/guide/statusbar/statusbar.xml")
set(GUIDE_UI_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/guide/ui/guidepanel.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/guide/ui/characterdialog.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/guide/ui/paragraphdialog.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/guide/ui/finddialog.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/guide/ui/linkdialog.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/guide/ui/imagedialog.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/guide/ui/snippetdialog.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/guide/ui/anchordialog.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/guide/ui/guidetopicspanel.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/guide/ui/topicpropertiesdialog.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/guide/ui/projectsettingsdialog.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/guide/ui/quickopendialog.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/guide/ui/exportdialog.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/guide/ui/topictemplatedialog.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/guide/ui/importdialog.ui"
    "${CMAKE_CURRENT_SOURCE_DIR}/uiconfig/guide/ui/menus.ui")

install(FILES ${GUIDE_UICONFIG_MENUBAR_FILES} DESTINATION share/config/soffice.cfg/modules/Guide/menubar)
install(FILES ${GUIDE_UICONFIG_TOOLBAR_FILES} DESTINATION share/config/soffice.cfg/modules/Guide/toolbar)
install(FILES ${GUIDE_UICONFIG_STATUSBAR_FILES} DESTINATION share/config/soffice.cfg/modules/Guide/statusbar)
install(FILES ${GUIDE_UI_FILES} DESTINATION share/config/soffice.cfg/guide/ui)

set(_guide_uiconfig_outputs "")
foreach (_guide_pair
        "GUIDE_UICONFIG_MENUBAR_FILES:modules/Guide/menubar"
        "GUIDE_UICONFIG_TOOLBAR_FILES:modules/Guide/toolbar"
        "GUIDE_UICONFIG_STATUSBAR_FILES:modules/Guide/statusbar"
        "GUIDE_UI_FILES:guide/ui")
    string(REPLACE ":" ";" _guide_pair "${_guide_pair}")
    list(GET _guide_pair 0 _guide_var)
    list(GET _guide_pair 1 _guide_dir)
    foreach (_guide_src IN LISTS ${_guide_var})
        get_filename_component(_guide_name "${_guide_src}" NAME)
        set(_guide_dest
            "${LIBRESTUDIO_SHARE_DIR}/config/soffice.cfg/${_guide_dir}/${_guide_name}")
        add_custom_command(
            OUTPUT "${_guide_dest}"
            COMMAND ${CMAKE_COMMAND} -E make_directory
                    "${LIBRESTUDIO_SHARE_DIR}/config/soffice.cfg/${_guide_dir}"
            COMMAND ${CMAKE_COMMAND} -E copy "${_guide_src}" "${_guide_dest}"
            DEPENDS "${_guide_src}"
            COMMENT "Copying ${_guide_name} into build-tree soffice.cfg/${_guide_dir}"
            VERBATIM)
        list(APPEND _guide_uiconfig_outputs "${_guide_dest}")
    endforeach ()
endforeach ()

add_custom_target(guide_uiconfig ALL DEPENDS ${_guide_uiconfig_outputs})
add_dependencies(guide guide_uiconfig)
