cmake_minimum_required(VERSION 3.16)

project(ddl2dq
    VERSION 0.1.0
    DESCRIPTION "Data quality checks from DDL and the pipeline graph: batch SQL, dbt, SodaCL, PR checklist"
    HOMEPAGE_URL "https://github.com/Siyavush3/ddl2dq"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(DDL2DQ_BUILD_TESTS "Build the unit tests" ON)
option(DDL2DQ_STATIC_RUNTIME "Link the C/C++ runtime of the command line tool statically" ON)
option(DDL2DQ_BUILD_GUI "Build the desktop app (needs Qt 6, or Qt 5.15, with Widgets)" ON)
option(DDL2DQ_WIN_RESOURCES "Embed icon and version info on Windows" ON)
option(DDL2DQ_DEPLOY_QT "Windows and macOS: copy the Qt libraries into the installed app (windeployqt / macdeployqt)" ON)

if(MSVC)
    if(DDL2DQ_STATIC_RUNTIME)
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
    add_compile_options(/W4 /utf-8 /permissive- /EHsc /Zc:__cplusplus)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# Cores: the dag2drawio analysis (vendored, see third_party/dag2drawio/README.md) and ddl2dq.
# A function, because the Qt app on MSVC needs a second copy built with the DLL runtime.
# ---------------------------------------------------------------------------
function(dq_add_cores suffix)
    add_library(d2d_core${suffix} STATIC
        third_party/dag2drawio/app.cpp
        third_party/dag2drawio/graph.cpp
        third_party/dag2drawio/layout.cpp
        third_party/dag2drawio/python.cpp
        third_party/dag2drawio/render.cpp
        third_party/dag2drawio/sql.cpp
        third_party/dag2drawio/util.cpp)
    target_include_directories(d2d_core${suffix} PUBLIC third_party/dag2drawio)
    target_compile_definitions(d2d_core${suffix} PRIVATE DAG2DRAWIO_VERSION="1.0.0")

    add_library(dq_core${suffix} STATIC
        src/core/app.cpp
        src/core/checks.cpp
        src/core/data.cpp
        src/core/ddl.cpp
        src/core/emit.cpp
        src/core/pipeline.cpp
        src/core/report.cpp
        src/core/rules.cpp
        src/core/sqlcols.cpp)
    # src/core goes first: its app.hpp is ddl2dq's, the dag2drawio one is included by path.
    target_include_directories(dq_core${suffix} BEFORE PUBLIC src/core)
    target_link_libraries(dq_core${suffix} PUBLIC d2d_core${suffix})
    target_compile_definitions(dq_core${suffix} PRIVATE DDL2DQ_VERSION="${PROJECT_VERSION}")
endfunction()
dq_add_cores("")

if(WIN32 AND DDL2DQ_WIN_RESOURCES)
    configure_file(resources/version.h.in ${CMAKE_CURRENT_BINARY_DIR}/generated/version.h @ONLY)
endif()

function(dq_static_runtime target)
    if(DDL2DQ_STATIC_RUNTIME AND NOT MSVC)
        if(MINGW)
            target_link_options(${target} PRIVATE -static)
        elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            target_link_options(${target} PRIVATE -static-libstdc++ -static-libgcc)
        endif()
    endif()
endfunction()

add_executable(ddl2dq src/cli/main.cpp)
target_link_libraries(ddl2dq PRIVATE dq_core)
dq_static_runtime(ddl2dq)
if(WIN32)
    target_link_libraries(ddl2dq PRIVATE shell32)
    if(DDL2DQ_WIN_RESOURCES)
        target_sources(ddl2dq PRIVATE resources/cli.rc)
        target_include_directories(ddl2dq PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated resources)
    endif()
endif()

# ---------------------------------------------------------------------------
# Desktop app (Qt Widgets)
# ---------------------------------------------------------------------------
if(DDL2DQ_BUILD_GUI)
    find_package(QT NAMES Qt6 Qt5 COMPONENTS Widgets QUIET)
    if(QT_VERSION_MAJOR)
        find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets)
        if(QT_VERSION_MAJOR EQUAL 5 AND Qt5Widgets_VERSION VERSION_LESS 5.15)
            message(FATAL_ERROR "The desktop app needs Qt 5.15 or Qt 6 (found ${Qt5Widgets_VERSION})")
        endif()
        message(STATUS "Desktop app: Qt ${QT_VERSION_MAJOR} (${QT_DIR})")
        # Qt 6.8 and older link the AGL framework on macOS, but the macOS 26 SDK
        # no longer has it and the app does not need it: drop it from the link.
        if(APPLE AND TARGET WrapOpenGL::WrapOpenGL)
            get_target_property(DQ_GL_LIBS WrapOpenGL::WrapOpenGL INTERFACE_LINK_LIBRARIES)
            if(DQ_GL_LIBS)
                list(FILTER DQ_GL_LIBS EXCLUDE REGEX "(^|[/ ])AGL(\\.framework)?$")
                set_target_properties(WrapOpenGL::WrapOpenGL PROPERTIES INTERFACE_LINK_LIBRARIES "${DQ_GL_LIBS}")
            endif()
        endif()
    else()
        message(WARNING "Qt Widgets was not found: only the command line tool is built. "
                        "Install Qt 6 (or 5.15) or pass -DDDL2DQ_BUILD_GUI=OFF.")
    endif()
endif()

if(DDL2DQ_BUILD_GUI AND QT_VERSION_MAJOR)
    # Qt is built with the DLL runtime of MSVC, so the app and its copy of the cores use it too.
    if(MSVC AND DDL2DQ_STATIC_RUNTIME)
        dq_add_cores("_gui")
        foreach(t d2d_core_gui dq_core_gui)
            set_property(TARGET ${t} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
        endforeach()
        set(DQ_GUI_CORE dq_core_gui)
    else()
        set(DQ_GUI_CORE dq_core)
    endif()
    add_executable(ddl2dq-gui WIN32 MACOSX_BUNDLE
        src/gui/main.cpp
        src/gui/mainwindow.cpp
        src/gui/highlighter.cpp
        src/gui/theme.cpp
        src/gui/i18n.cpp
        resources/gui.qrc)
    set_target_properties(ddl2dq-gui PROPERTIES
        AUTORCC ON
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL"
        MACOSX_BUNDLE_BUNDLE_NAME "ddl2dq"
        MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.siyavush3.ddl2dq"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
    if(APPLE)
        set_target_properties(ddl2dq-gui PROPERTIES OUTPUT_NAME "ddl2dq")
    endif()
    target_link_libraries(ddl2dq-gui PRIVATE ${DQ_GUI_CORE} Qt::Widgets)
    if(MSVC AND QT_VERSION_MAJOR EQUAL 5)
        # Newer MSVC removed stdext functions that the Qt 5.15 headers use.
        target_compile_options(ddl2dq-gui PRIVATE "/FI${CMAKE_CURRENT_SOURCE_DIR}/src/gui/qt5_msvc_compat.h")
    endif()
    target_include_directories(ddl2dq-gui PRIVATE src/gui)
    if(WIN32 AND DDL2DQ_WIN_RESOURCES)
        target_sources(ddl2dq-gui PRIVATE resources/gui.rc)
        target_include_directories(ddl2dq-gui PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated resources)
    endif()
endif()

# ---------------------------------------------------------------------------
# Install
# ---------------------------------------------------------------------------
if(WIN32)
    set(DQ_DOC_DIR .)
else()
    set(DQ_DOC_DIR share/doc/ddl2dq)
endif()
install(TARGETS ddl2dq RUNTIME DESTINATION bin)
if(TARGET ddl2dq-gui)
    install(TARGETS ddl2dq-gui RUNTIME DESTINATION bin BUNDLE DESTINATION .)
    if(WIN32 AND DDL2DQ_DEPLOY_QT)
        # Copy the Qt libraries and plugins next to the app.
        get_target_property(DQ_QMAKE Qt${QT_VERSION_MAJOR}::qmake IMPORTED_LOCATION)
        get_filename_component(DQ_QT_BIN "${DQ_QMAKE}" DIRECTORY)
        find_program(DQ_WINDEPLOYQT windeployqt HINTS "${DQ_QT_BIN}" NO_DEFAULT_PATH)
        if(DQ_WINDEPLOYQT)
            set(DQ_DEPLOY_ARGS --no-translations --no-system-d3d-compiler --no-opengl-sw --no-network)
            if(QT_VERSION_MAJOR EQUAL 6 AND Qt6_VERSION VERSION_GREATER_EQUAL 6.5)
                list(APPEND DQ_DEPLOY_ARGS --skip-plugin-types generic,networkinformation,tls)
            endif()
            if(MSVC)
                # The Visual C++ runtime is copied by InstallRequiredSystemLibraries below.
                list(APPEND DQ_DEPLOY_ARGS --no-compiler-runtime)
            endif()
            install(CODE "set(DQ_WINDEPLOYQT \"${DQ_WINDEPLOYQT}\")")
            install(CODE "set(DQ_DEPLOY_ARGS \"${DQ_DEPLOY_ARGS}\")")
            install(CODE "set(DQ_APP_NAME \"$<TARGET_FILE_NAME:ddl2dq-gui>\")")
            install(CODE [[
                set(_app "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/${DQ_APP_NAME}")
                message(STATUS "windeployqt: ${_app}")
                execute_process(COMMAND "${DQ_WINDEPLOYQT}" ${DQ_DEPLOY_ARGS} "${_app}"
                                RESULT_VARIABLE _rc OUTPUT_QUIET)
                if(NOT _rc EQUAL 0)
                    message(FATAL_ERROR "windeployqt failed: ${_rc}")
                endif()
            ]])
        else()
            message(WARNING "windeployqt was not found: install will not contain the Qt libraries")
        endif()
        if(MSVC)
            set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION bin)
            set(CMAKE_INSTALL_UCRT_LIBRARIES FALSE)
            include(InstallRequiredSystemLibraries)
        endif()
    endif()
    if(APPLE AND DDL2DQ_DEPLOY_QT)
        get_target_property(DQ_QMAKE Qt${QT_VERSION_MAJOR}::qmake IMPORTED_LOCATION)
        get_filename_component(DQ_QT_BIN "${DQ_QMAKE}" DIRECTORY)
        find_program(DQ_MACDEPLOYQT macdeployqt HINTS "${DQ_QT_BIN}" NO_DEFAULT_PATH)
        if(DQ_MACDEPLOYQT)
            install(CODE "set(DQ_MACDEPLOYQT \"${DQ_MACDEPLOYQT}\")")
            install(CODE [[
                set(_app "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/ddl2dq.app")
                message(STATUS "macdeployqt: ${_app}")
                execute_process(COMMAND "${DQ_MACDEPLOYQT}" "${_app}" RESULT_VARIABLE _rc)
                if(NOT _rc EQUAL 0)
                    message(FATAL_ERROR "macdeployqt failed: ${_rc}")
                endif()
            ]])
        endif()
    endif()
    if(UNIX AND NOT APPLE)
        install(FILES resources/ddl2dq.desktop DESTINATION share/applications)
        install(FILES resources/app.png DESTINATION share/icons/hicolor/256x256/apps RENAME ddl2dq.png)
    endif()
endif()
install(FILES README.md README.ru.md LICENSE CHANGELOG.md DESTINATION ${DQ_DOC_DIR})
install(DIRECTORY examples DESTINATION ${DQ_DOC_DIR})

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(DDL2DQ_BUILD_TESTS)
    enable_testing()
    add_executable(ddl2dq_tests tests/test_main.cpp)
    target_link_libraries(ddl2dq_tests PRIVATE dq_core)
    target_compile_definitions(ddl2dq_tests PRIVATE DDL2DQ_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME unit COMMAND ddl2dq_tests)
    add_test(NAME help COMMAND ddl2dq --help)
    add_test(NAME examples_no_graph
             COMMAND ddl2dq ${CMAKE_CURRENT_SOURCE_DIR}/examples/ddl -o ${CMAKE_CURRENT_BINARY_DIR}/out_no_graph -q)
    add_test(NAME examples_project
             COMMAND ddl2dq ${CMAKE_CURRENT_SOURCE_DIR}/examples/ddl -p ${CMAKE_CURRENT_SOURCE_DIR}/examples/pipelines
                     -r ${CMAKE_CURRENT_SOURCE_DIR}/examples/dq-rules.yml -o ${CMAKE_CURRENT_BINARY_DIR}/out_project -q)
    add_test(NAME examples_graph_json
             COMMAND ddl2dq ${CMAKE_CURRENT_SOURCE_DIR}/examples/ddl -g ${CMAKE_CURRENT_SOURCE_DIR}/examples/graph.json
                     -r ${CMAKE_CURRENT_SOURCE_DIR}/examples/dq-rules.yml -f md -o - --lang ru -q)
    if(TARGET ddl2dq-gui)
        # Runs the app on the examples without showing a window and checks every view.
        add_test(NAME gui_selftest
                 COMMAND ddl2dq-gui --self-test ${CMAKE_CURRENT_BINARY_DIR}/out_gui
                         ${CMAKE_CURRENT_SOURCE_DIR}/examples/ddl
                         --project ${CMAKE_CURRENT_SOURCE_DIR}/examples/pipelines
                         --rules ${CMAKE_CURRENT_SOURCE_DIR}/examples/dq-rules.yml)
        set_tests_properties(gui_selftest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
endif()

# ---------------------------------------------------------------------------
# Packages (cpack): zip / tar.gz / deb
# ---------------------------------------------------------------------------
set(CPACK_PACKAGE_NAME "ddl2dq")
set(CPACK_PACKAGE_VENDOR "ddl2dq contributors")
set(CPACK_PACKAGE_CONTACT "ddl2dq contributors <noreply@github.com>")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${PROJECT_DESCRIPTION}")
set(CPACK_PACKAGE_HOMEPAGE_URL "${PROJECT_HOMEPAGE_URL}")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_STRIP_FILES ON)
set(CPACK_DEBIAN_PACKAGE_SECTION "database")
set(CPACK_DEBIAN_PACKAGE_DESCRIPTION "Data quality checks from DDL and the pipeline graph.
 Reads CREATE TABLE for ClickHouse, PostgreSQL and Greenplum and the graph of
 Airflow DAGs, and writes SQL checks, dbt tests, SodaCL and a pull request
 checklist. Includes a command line tool and a desktop app.")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
if(WIN32)
    set(CPACK_GENERATOR "ZIP")
elseif(APPLE)
    set(CPACK_GENERATOR "TGZ")
else()
    set(CPACK_GENERATOR "TGZ;DEB")
endif()
include(CPack)
