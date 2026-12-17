cmake_minimum_required(VERSION 3.13)
project(QingMo VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(MSVC)
    add_compile_options(/utf-8)
endif()

option(QINGMO_BUILD_TESTS "Build unit tests" ON)
option(QINGMO_BUILD_BENCH "Build micro benchmark" ON)

# Windows 7 SP1+ 兼容目标：限制 SDK/头文件仅暴露 Windows 7 API（Qt 5.15 官方支持 Win7 SP1+）
if(WIN32)
    add_compile_definitions(_WIN32_WINNT=0x0601 WINVER=0x0601 NTDDI_VERSION=0x06010000)
endif()

find_package(Qt5 5.15 REQUIRED COMPONENTS Core Gui Widgets PrintSupport Concurrent Sql Network)

# ---- md4c（MIT，vendored）----
add_library(md4c STATIC
    third_party/md4c/md4c.c
    third_party/md4c/md4c-html.c
    third_party/md4c/entity.c
)
target_include_directories(md4c PUBLIC third_party/md4c)
set_target_properties(md4c PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(md4c PRIVATE /w)
else()
    target_compile_options(md4c PRIVATE -w)
endif()

# ---- MicroTeX（MIT，vendored；LaTeX 数学公式真排版）----
set(QINGMO_MICROTEX_SOURCES
    third_party/microtex/src/atom/atom_basic.cpp
    third_party/microtex/src/atom/atom_char.cpp
    third_party/microtex/src/atom/atom_impl.cpp
    third_party/microtex/src/atom/atom_matrix.cpp
    third_party/microtex/src/atom/atom_row.cpp
    third_party/microtex/src/atom/atom_space.cpp
    third_party/microtex/src/atom/colors_def.cpp
    third_party/microtex/src/atom/unit_conversion.cpp
    third_party/microtex/src/box/box.cpp
    third_party/microtex/src/box/box_factory.cpp
    third_party/microtex/src/box/box_group.cpp
    third_party/microtex/src/box/box_single.cpp
    third_party/microtex/src/core/core.cpp
    third_party/microtex/src/core/formula.cpp
    third_party/microtex/src/core/formula_def.cpp
    third_party/microtex/src/core/glue.cpp
    third_party/microtex/src/core/localized_num.cpp
    third_party/microtex/src/core/macro.cpp
    third_party/microtex/src/core/macro_def.cpp
    third_party/microtex/src/core/macro_impl.cpp
    third_party/microtex/src/core/parser.cpp
    third_party/microtex/src/fonts/alphabet.cpp
    third_party/microtex/src/fonts/font_basic.cpp
    third_party/microtex/src/fonts/font_info.cpp
    third_party/microtex/src/fonts/fonts.cpp
    third_party/microtex/src/utils/string_utils.cpp
    third_party/microtex/src/utils/utf.cpp
    third_party/microtex/src/utils/utils.cpp
    third_party/microtex/src/res/builtin/formula_mappings.res.cpp
    third_party/microtex/src/res/builtin/symbol_mapping.res.cpp
    third_party/microtex/src/res/builtin/tex_param.res.cpp
    third_party/microtex/src/res/builtin/tex_symbols.res.cpp
    third_party/microtex/src/res/font/bi10.def.cpp
    third_party/microtex/src/res/font/bx10.def.cpp
    third_party/microtex/src/res/font/cmbsy10.def.cpp
    third_party/microtex/src/res/font/cmbx10.def.cpp
    third_party/microtex/src/res/font/cmbxti10.def.cpp
    third_party/microtex/src/res/font/cmex10.def.cpp
    third_party/microtex/src/res/font/cmmi10.def.cpp
    third_party/microtex/src/res/font/cmmi10_unchanged.def.cpp
    third_party/microtex/src/res/font/cmmib10.def.cpp
    third_party/microtex/src/res/font/cmmib10_unchanged.def.cpp
    third_party/microtex/src/res/font/cmr10.def.cpp
    third_party/microtex/src/res/font/cmss10.def.cpp
    third_party/microtex/src/res/font/cmssbx10.def.cpp
    third_party/microtex/src/res/font/cmssi10.def.cpp
    third_party/microtex/src/res/font/cmsy10.def.cpp
    third_party/microtex/src/res/font/cmti10.def.cpp
    third_party/microtex/src/res/font/cmti10_unchanged.def.cpp
    third_party/microtex/src/res/font/cmtt10.def.cpp
    third_party/microtex/src/res/font/dsrom10.def.cpp
    third_party/microtex/src/res/font/eufb10.def.cpp
    third_party/microtex/src/res/font/eufm10.def.cpp
    third_party/microtex/src/res/font/i10.def.cpp
    third_party/microtex/src/res/font/moustache.def.cpp
    third_party/microtex/src/res/font/msam10.def.cpp
    third_party/microtex/src/res/font/msbm10.def.cpp
    third_party/microtex/src/res/font/r10.def.cpp
    third_party/microtex/src/res/font/r10_unchanged.def.cpp
    third_party/microtex/src/res/font/rsfs10.def.cpp
    third_party/microtex/src/res/font/sb10.def.cpp
    third_party/microtex/src/res/font/sbi10.def.cpp
    third_party/microtex/src/res/font/si10.def.cpp
    third_party/microtex/src/res/font/special.def.cpp
    third_party/microtex/src/res/font/ss10.def.cpp
    third_party/microtex/src/res/font/stmary10.def.cpp
    third_party/microtex/src/res/font/tt10.def.cpp
    third_party/microtex/src/res/parser/font_parser.cpp
    third_party/microtex/src/res/parser/formula_parser.cpp
    third_party/microtex/src/res/reg/builtin_font_reg.cpp
    third_party/microtex/src/res/reg/builtin_syms_reg.cpp
    third_party/microtex/src/res/sym/amsfonts.def.cpp
    third_party/microtex/src/res/sym/amssymb.def.cpp
    third_party/microtex/src/res/sym/base.def.cpp
    third_party/microtex/src/res/sym/stmaryrd.def.cpp
    third_party/microtex/src/res/sym/symspecial.def.cpp
    third_party/microtex/src/latex.cpp
    third_party/microtex/src/render.cpp
    third_party/microtex/src/platform/qt/graphic_qt.cpp
    third_party/microtex/third_party/tinyxml2/tinyxml2.cpp
    third_party/microtex/microtex_res.qrc
)
add_library(microtex STATIC ${QINGMO_MICROTEX_SOURCES})
target_compile_definitions(microtex PUBLIC BUILD_QT)
target_include_directories(microtex PUBLIC
    third_party/microtex/src
    third_party/microtex/third_party/tinyxml2
)
target_link_libraries(microtex PUBLIC Qt5::Gui)
set_target_properties(microtex PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(microtex PRIVATE /w)
else()
    target_compile_options(microtex PRIVATE -w)
endif()


# ---- litehtml + gumbo（BSD-3-Clause + Apache-2.0，vendored；高保真 HTML/CSS 排版）----
set(QINGMO_LITEHTML_SOURCES
    third_party/litehtml/src/background.cpp
    third_party/litehtml/src/codepoint.cpp
    third_party/litehtml/src/css_borders.cpp
    third_party/litehtml/src/css_length.cpp
    third_party/litehtml/src/css_parser.cpp
    third_party/litehtml/src/css_properties.cpp
    third_party/litehtml/src/css_selector.cpp
    third_party/litehtml/src/css_tokenizer.cpp
    third_party/litehtml/src/document.cpp
    third_party/litehtml/src/document_container.cpp
    third_party/litehtml/src/el_anchor.cpp
    third_party/litehtml/src/el_base.cpp
    third_party/litehtml/src/el_before_after.cpp
    third_party/litehtml/src/el_body.cpp
    third_party/litehtml/src/el_break.cpp
    third_party/litehtml/src/el_cdata.cpp
    third_party/litehtml/src/el_comment.cpp
    third_party/litehtml/src/el_div.cpp
    third_party/litehtml/src/element.cpp
    third_party/litehtml/src/el_font.cpp
    third_party/litehtml/src/el_image.cpp
    third_party/litehtml/src/el_link.cpp
    third_party/litehtml/src/el_para.cpp
    third_party/litehtml/src/el_script.cpp
    third_party/litehtml/src/el_space.cpp
    third_party/litehtml/src/el_style.cpp
    third_party/litehtml/src/el_table.cpp
    third_party/litehtml/src/el_td.cpp
    third_party/litehtml/src/el_text.cpp
    third_party/litehtml/src/el_title.cpp
    third_party/litehtml/src/el_tr.cpp
    third_party/litehtml/src/encodings.cpp
    third_party/litehtml/src/flex_item.cpp
    third_party/litehtml/src/flex_line.cpp
    third_party/litehtml/src/formatting_context.cpp
    third_party/litehtml/src/gradient.cpp
    third_party/litehtml/src/html.cpp
    third_party/litehtml/src/html_microsyntaxes.cpp
    third_party/litehtml/src/html_tag.cpp
    third_party/litehtml/src/iterators.cpp
    third_party/litehtml/src/line_box.cpp
    third_party/litehtml/src/media_query.cpp
    third_party/litehtml/src/num_cvt.cpp
    third_party/litehtml/src/render_block.cpp
    third_party/litehtml/src/render_block_context.cpp
    third_party/litehtml/src/render_flex.cpp
    third_party/litehtml/src/render_image.cpp
    third_party/litehtml/src/render_inline_context.cpp
    third_party/litehtml/src/render_item.cpp
    third_party/litehtml/src/render_table.cpp
    third_party/litehtml/src/string_id.cpp
    third_party/litehtml/src/strtod.cpp
    third_party/litehtml/src/style.cpp
    third_party/litehtml/src/stylesheet.cpp
    third_party/litehtml/src/table.cpp
    third_party/litehtml/src/url.cpp
    third_party/litehtml/src/url_path.cpp
    third_party/litehtml/src/utf8_strings.cpp
    third_party/litehtml/src/web_color.cpp
    third_party/litehtml/src/gumbo/attribute.c
    third_party/litehtml/src/gumbo/char_ref.c
    third_party/litehtml/src/gumbo/error.c
    third_party/litehtml/src/gumbo/parser.c
    third_party/litehtml/src/gumbo/string_buffer.c
    third_party/litehtml/src/gumbo/string_piece.c
    third_party/litehtml/src/gumbo/tag.c
    third_party/litehtml/src/gumbo/tokenizer.c
    third_party/litehtml/src/gumbo/utf8.c
    third_party/litehtml/src/gumbo/util.c
    third_party/litehtml/src/gumbo/vector.c
)
add_library(litehtml STATIC ${QINGMO_LITEHTML_SOURCES})
target_include_directories(litehtml PUBLIC
    third_party/litehtml/include
    third_party/litehtml/src
    third_party/litehtml/src/gumbo/include
)
target_include_directories(litehtml PRIVATE
    third_party/litehtml/include/litehtml
    third_party/litehtml/src/gumbo/include/gumbo
)
set_target_properties(litehtml PROPERTIES POSITION_INDEPENDENT_CODE ON C_STANDARD 99 CXX_STANDARD 17)
if(MSVC)
    target_compile_options(litehtml PRIVATE /w)
    target_compile_definitions(litehtml PRIVATE _USE_MATH_DEFINES)
else()
    target_compile_options(litehtml PRIVATE -w)
endif()
# Apple Clang arm64 在 -O3 下编译 Gumbo 生成的巨型状态机（char_ref.c）耗时异常（CI 超过 25 分钟），
# arm64 构建时对 litehtml 与高保真渲染层使用 -O1，避免优化器长时间占用；其余平台保持默认 Release 优化。
if(APPLE AND (CMAKE_OSX_ARCHITECTURES MATCHES "arm64" OR CMAKE_SYSTEM_PROCESSOR MATCHES "arm64"))
    target_compile_options(litehtml PRIVATE -O1)
endif()

# ---- 高保真 HTML/CSS 静态渲染层（litehtml + QPainter，纯 QtGui/QtCore）----
add_library(qingmo_highfidelity STATIC
    src/rendering/highfidelityhtmlrenderer.h
    src/rendering/highfidelityhtmlrenderer.cpp
)
target_include_directories(qingmo_highfidelity PUBLIC src)
target_link_libraries(qingmo_highfidelity PUBLIC Qt5::Gui PRIVATE litehtml)
set_target_properties(qingmo_highfidelity PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(APPLE AND (CMAKE_OSX_ARCHITECTURES MATCHES "arm64" OR CMAKE_SYSTEM_PROCESSOR MATCHES "arm64"))
    target_compile_options(qingmo_highfidelity PRIVATE -O1)
endif()

# ---- 核心库（无 GUI，可单测与基准）----
add_library(qingmo_core STATIC
    src/core/textfile.h
    src/core/textfile.cpp
    src/core/markdownrenderer.h
    src/core/markdownrenderer.cpp
    src/core/syntaxhighlight.h
    src/core/syntaxhighlight.cpp
    src/core/htmltomarkdown.h
    src/core/htmltomarkdown.cpp
    src/core/naturalcompare.h
    src/core/naturalcompare.cpp
    src/core/draftstore.h
    src/core/draftstore.cpp
    src/core/sessionstore.h
    src/core/sessionstore.cpp
    src/core/appearancesettings.h
    src/core/appearancesettings.cpp
    src/core/documenttools.h
    src/core/documenttools.cpp
    src/search/foldersearch.h
    src/search/foldersearch.cpp
    src/editor/sourceblockmodel.h
    src/editor/sourceblockmodel.cpp
)
target_include_directories(qingmo_core PUBLIC src)
target_link_libraries(qingmo_core PUBLIC Qt5::Core PRIVATE md4c)

# ---- 图表与公式渲染层（Mermaid / LaTeX -> QImage，纯 QtGui 离线渲染）----
add_library(qingmo_diagram STATIC
    src/diagram/mermaidrenderer.h
    src/diagram/mermaidrenderer.cpp
    src/rendering/mathrenderer.h
    src/rendering/mathrenderer.cpp
)
target_include_directories(qingmo_diagram PUBLIC src)
target_link_libraries(qingmo_diagram PUBLIC Qt5::Gui PRIVATE microtex)

# ---- 知识库层（工作区索引 / 闪卡调度 / 模板片段 / 历史版本 / 数据库视图，无 GUI）----
add_library(qingmo_knowledge STATIC
    src/knowledge/workspaceindex.h
    src/knowledge/workspaceindex.cpp
    src/knowledge/flashcardstore.h
    src/knowledge/flashcardstore.cpp
    src/knowledge/templatestore.h
    src/knowledge/templatestore.cpp
    src/knowledge/historystore.h
    src/knowledge/historystore.cpp
    src/knowledge/databaseviewstore.h
    src/knowledge/databaseviewstore.cpp
    src/knowledge/graphlayout.h
    src/knowledge/graphlayout.cpp
)
target_include_directories(qingmo_knowledge PUBLIC src)
target_link_libraries(qingmo_knowledge PUBLIC qingmo_core Qt5::Sql)

# ---- 服务层（外部文件变更监听、单实例转发等）----
add_library(qingmo_services STATIC
    src/services/filewatchservice.h
    src/services/filewatchservice.cpp
    src/services/singleinstance.h
    src/services/singleinstance.cpp
    src/services/syncservice.h
    src/services/syncservice.cpp
    src/services/syncbackends.h
    src/services/syncbackends.cpp
)
target_include_directories(qingmo_services PUBLIC src)
target_link_libraries(qingmo_services PUBLIC Qt5::Core Qt5::Network)

# ---- 主题层（QtGui：配色主题 + 预览/导出共享的 HTML/文档结构后处理）----
add_library(qingmo_theme STATIC
    src/theme.h
    src/theme.cpp
    src/themehtml.h
    src/themehtml.cpp
)
target_include_directories(qingmo_theme PUBLIC src)
target_link_libraries(qingmo_theme PUBLIC Qt5::Gui)

# ---- 扩展层（声明式插件、插件主题/导出样式与模板集市核心）----
add_library(qingmo_extensions STATIC
    src/extensions/pluginmanifest.h
    src/extensions/pluginmanifest.cpp
    src/extensions/pluginmanager.h
    src/extensions/pluginmanager.cpp
    src/extensions/templatemarket.h
    src/extensions/templatemarket.cpp
)
target_include_directories(qingmo_extensions PUBLIC src)
target_link_libraries(qingmo_extensions PUBLIC qingmo_knowledge qingmo_core qingmo_theme Qt5::Core Qt5::Gui Qt5::Network)

# ---- 导出层（HTML / PDF / Word / EPUB）----
add_library(qingmo_export STATIC
    src/export/exporter.h
    src/export/exporter.cpp
    src/export/officedocument.h
    src/export/officedocument.cpp
    src/export/siteexporter.h
    src/export/siteexporter.cpp
)
target_include_directories(qingmo_export PUBLIC src)
target_link_libraries(qingmo_export PUBLIC qingmo_core qingmo_diagram qingmo_theme qingmo_knowledge Qt5::Gui Qt5::PrintSupport)

# ---- GUI 库（主题 / 编辑器 / 界面，供应用与 GUI 测试共用）----
add_library(qingmo_ui STATIC
    src/editor/codeeditor.h
    src/editor/codeeditor.cpp
    src/editor/tableedit.h
    src/editor/tableedit.cpp
    src/editor/tableactions.h
    src/editor/tableactions.cpp
    src/editor/markdownhighlighter.h
    src/editor/markdownhighlighter.cpp
    src/editor/findreplacebar.h
    src/editor/findreplacebar.cpp
    src/ui/documenttab.h
    src/ui/documenttab.cpp
    src/ui/highfidelitypreviewwidget.h
    src/ui/highfidelitypreviewwidget.cpp
    src/ui/viewmodeswitcher.h
    src/ui/viewmodeswitcher.cpp
    src/ui/loadingoverlay.h
    src/ui/loadingoverlay.cpp
    src/ui/doctoolstyle.h
    src/ui/mergedocumentsdialog.h
    src/ui/mergedocumentsdialog.cpp
    src/ui/splitdocumentdialog.h
    src/ui/splitdocumentdialog.cpp
    src/ui/irblockeditor.h
    src/ui/irblockeditor.cpp
    src/ui/imageviewer.h
    src/ui/imageviewer.cpp
    src/ui/filetreepanel.h
    src/ui/filetreepanel.cpp
    src/ui/commandpalette.h
    src/ui/commandpalette.cpp
    src/ui/appicons.h
    src/ui/appicons.cpp
    src/ui/titlebar.h
    src/ui/titlebar.cpp
    src/ui/searchpanel.h
    src/ui/searchpanel.cpp
    src/ui/templatedialog.h
    src/ui/templatedialog.cpp
    src/ui/historydialog.h
    src/ui/historydialog.cpp
    src/ui/flashcarddialog.h
    src/ui/flashcarddialog.cpp
    src/ui/extensionuistyle.h
    src/ui/extensionuistyle.cpp
    src/ui/pluginmanagerdialog.h
    src/ui/pluginmanagerdialog.cpp
    src/ui/templatemarketdialog.h
    src/ui/templatemarketdialog.cpp
    src/ui/backlinkspanel.h
    src/ui/backlinkspanel.cpp
    src/ui/databaseviewdialog.h
    src/ui/databaseviewdialog.cpp
    src/ui/appearancesettingsdialog.h
    src/ui/appearancesettingsdialog.cpp
    src/ui/knowledgegraphdialog.h
    src/ui/knowledgegraphdialog.cpp
    src/ui/syncmanagerdialog.h
    src/ui/syncmanagerdialog.cpp
    src/ui/tabletoolbar.h
    src/ui/tabletoolbar.cpp
    src/ui/mindmapmodel.h
    src/ui/mindmapmodel.cpp
    src/ui/mindmapview.h
    src/ui/mindmapview.cpp
    src/ui/mainwindow.h
    src/ui/mainwindow.cpp
)
target_include_directories(qingmo_ui PUBLIC src)
target_link_libraries(qingmo_ui PUBLIC qingmo_core qingmo_knowledge qingmo_services qingmo_export qingmo_theme qingmo_extensions qingmo_diagram qingmo_highfidelity Qt5::Widgets Qt5::Concurrent)

# ---- 应用 ----
add_executable(QingMo src/main.cpp)
target_include_directories(QingMo PRIVATE src)
target_link_libraries(QingMo PRIVATE qingmo_ui)

if(WIN32)
    set_target_properties(QingMo PROPERTIES WIN32_EXECUTABLE TRUE)
    # 内嵌应用程序清单（Win7~Win11 supportedOS + Per-Monitor DPI 感知）
    target_sources(QingMo PRIVATE packaging/windows/qingmo.rc)
endif()
if(UNIX AND NOT APPLE)
    # 静态链接 libstdc++/libgcc，避免目标发行版 libstdc++ 版本低于构建机（buster GCC 8.3）
    target_link_options(QingMo PRIVATE -static-libstdc++ -static-libgcc)
endif()
if(APPLE)
    if(NOT CMAKE_OSX_DEPLOYMENT_TARGET)
        set(QINGMO_MACOS_MIN_VERSION "10.15")
    else()
        set(QINGMO_MACOS_MIN_VERSION "${CMAKE_OSX_DEPLOYMENT_TARGET}")
    endif()
    set(QINGMO_BUNDLE_ID "com.qingmo.editor")
    set(QINGMO_VERSION "${PROJECT_VERSION}")
    set(QINGMO_MACOS_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/Info.plist")
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/packaging/Info.plist.in"
                   "${QINGMO_MACOS_INFO_PLIST}" @ONLY)
    set_target_properties(QingMo PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_BUNDLE_NAME "QingMo"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.qingmo.editor"
        MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
        MACOSX_BUNDLE_LONG_VERSION_STRING ${PROJECT_VERSION}
        MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
        MACOSX_BUNDLE_INFO_PLIST "${QINGMO_MACOS_INFO_PLIST}"
    )
    set(CMAKE_INSTALL_RPATH "@executable_path/../Frameworks")
else()
    set(CMAKE_INSTALL_RPATH "$ORIGIN/lib")
    set(CMAKE_INSTALL_RPATH_USE_LINK_PATH FALSE)
endif()

install(TARGETS QingMo
    RUNTIME DESTINATION .
    BUNDLE DESTINATION .
)

# ---- 单元测试 ----
if(QINGMO_BUILD_TESTS)
    enable_testing()
    find_package(Qt5 5.15 REQUIRED COMPONENTS Test)

    add_executable(test_highfidelityrenderer tests/test_highfidelityrenderer.cpp)
    target_include_directories(test_highfidelityrenderer PRIVATE src)
    target_compile_definitions(test_highfidelityrenderer PRIVATE
        QINGMO_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(test_highfidelityrenderer PRIVATE qingmo_highfidelity Qt5::Gui Qt5::Test)
    add_test(NAME highfidelityrenderer COMMAND test_highfidelityrenderer)
    set_tests_properties(highfidelityrenderer PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-highfidelity"
        TIMEOUT 120)

    add_executable(test_core tests/test_core.cpp)
    target_include_directories(test_core PRIVATE src)
    target_link_libraries(test_core PRIVATE qingmo_core Qt5::Test)
    add_test(NAME core COMMAND test_core)

    add_executable(test_stores tests/test_stores.cpp)
    target_include_directories(test_stores PRIVATE src)
    target_link_libraries(test_stores PRIVATE qingmo_core Qt5::Test)
    add_test(NAME stores COMMAND test_stores)

    add_executable(test_filewatch tests/test_filewatch.cpp)
    target_include_directories(test_filewatch PRIVATE src)
    target_link_libraries(test_filewatch PRIVATE qingmo_services Qt5::Test)
    add_test(NAME filewatch COMMAND test_filewatch)

    add_executable(test_export tests/test_export.cpp)
    target_include_directories(test_export PRIVATE src)
    target_link_libraries(test_export PRIVATE qingmo_export Qt5::Widgets Qt5::Test)
    add_test(NAME export COMMAND test_export)
    set_tests_properties(export PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-export"
        TIMEOUT 60)

    add_executable(test_findreplace tests/test_findreplace.cpp)
    target_include_directories(test_findreplace PRIVATE src)
    target_link_libraries(test_findreplace PRIVATE qingmo_ui Qt5::Test)
    add_test(NAME findreplace COMMAND test_findreplace)
    set_tests_properties(findreplace PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-find"
        TIMEOUT 60)

    add_executable(test_ui_widgets tests/test_ui_widgets.cpp)
    target_include_directories(test_ui_widgets PRIVATE src)
    target_link_libraries(test_ui_widgets PRIVATE qingmo_ui Qt5::Test)
    add_test(NAME ui_widgets COMMAND test_ui_widgets)
    set_tests_properties(ui_widgets PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-widgets"
        TIMEOUT 60)

    add_executable(test_search tests/test_search.cpp)
    target_include_directories(test_search PRIVATE src)
    target_link_libraries(test_search PRIVATE qingmo_ui Qt5::Test)
    add_test(NAME search COMMAND test_search)
    set_tests_properties(search PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-search"
        TIMEOUT 60)

    add_executable(test_diagrams tests/test_diagrams.cpp)
    target_include_directories(test_diagrams PRIVATE src)
    target_link_libraries(test_diagrams PRIVATE qingmo_diagram Qt5::Gui Qt5::Test)
    add_test(NAME diagrams COMMAND test_diagrams)
    set_tests_properties(diagrams PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-diagrams"
        TIMEOUT 60)

    add_executable(test_math tests/test_math.cpp)
    target_include_directories(test_math PRIVATE src)
    target_link_libraries(test_math PRIVATE qingmo_diagram Qt5::Gui Qt5::Test)
    add_test(NAME math COMMAND test_math)
    set_tests_properties(math PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-math"
        TIMEOUT 60)

    add_executable(test_workspaceindex tests/test_workspaceindex.cpp)
    target_include_directories(test_workspaceindex PRIVATE src)
    target_link_libraries(test_workspaceindex PRIVATE qingmo_knowledge Qt5::Test)
    add_test(NAME workspaceindex COMMAND test_workspaceindex)

    add_executable(test_knowledgeui tests/test_knowledgeui.cpp)
    target_include_directories(test_knowledgeui PRIVATE src)
    target_link_libraries(test_knowledgeui PRIVATE qingmo_ui Qt5::Test)
    add_test(NAME knowledgeui COMMAND test_knowledgeui)
    set_tests_properties(knowledgeui PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-knowledgeui"
        TIMEOUT 60)

    add_executable(test_dbview tests/test_dbview.cpp)
    target_include_directories(test_dbview PRIVATE src)
    target_link_libraries(test_dbview PRIVATE qingmo_ui Qt5::Test)
    add_test(NAME dbview COMMAND test_dbview)
    set_tests_properties(dbview PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-dbview"
        TIMEOUT 60)

    add_executable(test_flashcards tests/test_flashcards.cpp)
    target_include_directories(test_flashcards PRIVATE src)
    target_link_libraries(test_flashcards PRIVATE qingmo_ui Qt5::Test)
    add_test(NAME flashcards COMMAND test_flashcards)
    set_tests_properties(flashcards PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-flashcards"
        TIMEOUT 60)

    add_executable(test_templates tests/test_templates.cpp)
    target_include_directories(test_templates PRIVATE src)
    target_link_libraries(test_templates PRIVATE qingmo_ui Qt5::Test)
    add_test(NAME templates COMMAND test_templates)
    set_tests_properties(templates PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-templates"
        TIMEOUT 60)

    add_executable(test_appearance tests/test_appearance.cpp)
    target_include_directories(test_appearance PRIVATE src)
    target_link_libraries(test_appearance PRIVATE qingmo_ui Qt5::Test)
    add_test(NAME appearance COMMAND test_appearance)
    set_tests_properties(appearance PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-appearance"
        TIMEOUT 60)

    add_executable(test_extensions tests/test_extensions.cpp)
    target_include_directories(test_extensions PRIVATE src)
    target_compile_definitions(test_extensions PRIVATE
        QINGMO_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(test_extensions PRIVATE qingmo_extensions Qt5::Network Qt5::Test)
    add_test(NAME extensions COMMAND test_extensions)
    set_tests_properties(extensions PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-extensions"
        TIMEOUT 120)

    add_executable(test_extensionui tests/test_extensionui.cpp)
    target_include_directories(test_extensionui PRIVATE src)
    target_compile_definitions(test_extensionui PRIVATE
        QINGMO_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(test_extensionui PRIVATE qingmo_ui Qt5::Network Qt5::Test)
    add_test(NAME extensionui COMMAND test_extensionui)
    set_tests_properties(extensionui PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-extensionui"
        TIMEOUT 120)

    add_executable(test_gui tests/test_gui.cpp)
    target_include_directories(test_gui PRIVATE src)
    target_compile_definitions(test_gui PRIVATE
        QINGMO_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        QINGMO_BINARY_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(test_gui PRIVATE qingmo_ui Qt5::Test)
    add_test(NAME gui COMMAND test_gui)
    set_tests_properties(gui PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config"
        TIMEOUT 180)

    add_executable(test_editor tests/test_editor.cpp)
    target_include_directories(test_editor PRIVATE src)
    target_link_libraries(test_editor PRIVATE qingmo_ui Qt5::Test)
    add_test(NAME editor COMMAND test_editor)
    set_tests_properties(editor PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-editor"
        TIMEOUT 60)

    add_executable(test_documenttab tests/test_documenttab.cpp)
    target_include_directories(test_documenttab PRIVATE src)
    target_compile_definitions(test_documenttab PRIVATE
        QINGMO_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        QINGMO_BINARY_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(test_documenttab PRIVATE qingmo_ui Qt5::Test)
    add_test(NAME documenttab COMMAND test_documenttab)
    set_tests_properties(documenttab PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-documenttab"
        TIMEOUT 120)

    add_executable(test_highfidelitypreview tests/test_highfidelitypreview.cpp)
    target_include_directories(test_highfidelitypreview PRIVATE src)
    target_compile_definitions(test_highfidelitypreview PRIVATE
        QINGMO_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        QINGMO_BINARY_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(test_highfidelitypreview PRIVATE qingmo_ui Qt5::Test)
    add_test(NAME highfidelitypreview COMMAND test_highfidelitypreview)
    set_tests_properties(highfidelitypreview PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-highfidelitypreview"
        TIMEOUT 180)

    add_executable(test_integration tests/test_integration.cpp)
    target_include_directories(test_integration PRIVATE src)
    target_compile_definitions(test_integration PRIVATE
        QINGMO_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        QINGMO_BINARY_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(test_integration PRIVATE qingmo_ui Qt5::Test)
    add_test(NAME integration COMMAND test_integration)
    set_tests_properties(integration PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-integration"
        TIMEOUT 120)

    add_executable(test_system tests/test_system.cpp)
    target_include_directories(test_system PRIVATE src)
    target_compile_definitions(test_system PRIVATE
        QINGMO_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(test_system PRIVATE qingmo_services Qt5::Test)
    add_test(NAME system COMMAND test_system)
    set_tests_properties(system PROPERTIES TIMEOUT 60)

    add_executable(test_ir tests/test_ir.cpp)
    target_include_directories(test_ir PRIVATE src)
    target_link_libraries(test_ir PRIVATE qingmo_core Qt5::Test)
    add_test(NAME ir COMMAND test_ir)
    set_tests_properties(ir PROPERTIES TIMEOUT 60)

    add_executable(test_ir_ui tests/test_ir_ui.cpp)
    target_include_directories(test_ir_ui PRIVATE src)
    target_link_libraries(test_ir_ui PRIVATE qingmo_ui Qt5::Test)
    add_test(NAME ir_ui COMMAND test_ir_ui)
    set_tests_properties(ir_ui PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-irui"
        TIMEOUT 120)

    add_executable(test_doctools tests/test_doctools.cpp)
    target_include_directories(test_doctools PRIVATE src)
    target_compile_definitions(test_doctools PRIVATE
        QINGMO_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(test_doctools PRIVATE qingmo_ui Qt5::Test)
    add_test(NAME doctools COMMAND test_doctools)
    set_tests_properties(doctools PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-doctools"
        TIMEOUT 180)

    add_executable(test_graphsite tests/test_graphsite.cpp)
    target_include_directories(test_graphsite PRIVATE src)
    target_link_libraries(test_graphsite PRIVATE qingmo_ui qingmo_knowledge qingmo_export qingmo_diagram qingmo_theme Qt5::Widgets Qt5::Test)
    add_test(NAME graphsite COMMAND test_graphsite)
    set_tests_properties(graphsite PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-graphsite"
        TIMEOUT 120)

    add_executable(test_sync tests/test_sync.cpp)
    target_include_directories(test_sync PRIVATE src)
    target_link_libraries(test_sync PRIVATE qingmo_ui Qt5::Test)
    add_test(NAME sync COMMAND test_sync)
    set_tests_properties(sync PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-sync"
        TIMEOUT 120)

    add_executable(test_mindmap tests/test_mindmap.cpp)
    target_include_directories(test_mindmap PRIVATE src)
    target_link_libraries(test_mindmap PRIVATE qingmo_ui Qt5::Test)
    add_test(NAME mindmap COMMAND test_mindmap)
    set_tests_properties(mindmap PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-mindmap"
        TIMEOUT 120)

    add_executable(test_final_integration tests/test_final_integration.cpp)
    target_include_directories(test_final_integration PRIVATE src)
    target_compile_definitions(test_final_integration PRIVATE
        QINGMO_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        QINGMO_BINARY_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(test_final_integration PRIVATE qingmo_ui Qt5::Test)
    add_test(NAME final_integration COMMAND test_final_integration)
    set_tests_properties(final_integration PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/.test-config-final-integration"
        TIMEOUT 180)
endif()

# ---- 微基准 ----
if(QINGMO_BUILD_BENCH)
    add_executable(qingmo-bench tests/bench_markdown.cpp)
    target_include_directories(qingmo-bench PRIVATE src)
    target_link_libraries(qingmo-bench PRIVATE qingmo_core Qt5::Core)
endif()
