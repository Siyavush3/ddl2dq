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
option(DDL2DQ_STATIC_RUNTIME "Link the C/C++ runtime statically" ON)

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
# dag2drawio core (vendored, see third_party/dag2drawio/README.md)
# ---------------------------------------------------------------------------
add_library(d2d_core STATIC
    third_party/dag2drawio/app.cpp
    third_party/dag2drawio/graph.cpp
    third_party/dag2drawio/layout.cpp
    third_party/dag2drawio/python.cpp
    third_party/dag2drawio/render.cpp
    third_party/dag2drawio/sql.cpp
    third_party/dag2drawio/util.cpp)
target_include_directories(d2d_core PUBLIC third_party/dag2drawio)
target_compile_definitions(d2d_core PRIVATE DAG2DRAWIO_VERSION="1.0.0")

# ---------------------------------------------------------------------------
# ddl2dq core
# ---------------------------------------------------------------------------
add_library(dq_core STATIC
    src/core/app.cpp
    src/core/checks.cpp
    src/core/data.cpp
    src/core/ddl.cpp
    src/core/emit.cpp
    src/core/pipeline.cpp
    src/core/rules.cpp)
# src/core goes first: its app.hpp is ddl2dq's, the dag2drawio one is included by path.
target_include_directories(dq_core BEFORE PUBLIC src/core)
target_link_libraries(dq_core PUBLIC d2d_core)
target_compile_definitions(dq_core PRIVATE DDL2DQ_VERSION="${PROJECT_VERSION}")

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
endif()

install(TARGETS ddl2dq RUNTIME DESTINATION bin)
install(FILES LICENSE README.md README.ru.md CHANGELOG.md DESTINATION share/doc/ddl2dq)
install(FILES examples/dq-rules.yml DESTINATION share/doc/ddl2dq/examples)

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
endif()

# ---------------------------------------------------------------------------
# Packages (cpack): zip / tar.gz / deb
# ---------------------------------------------------------------------------
set(CPACK_PACKAGE_NAME "ddl2dq")
set(CPACK_PACKAGE_VENDOR "ddl2dq contributors")
set(CPACK_PACKAGE_CONTACT "https://github.com/Siyavush3/ddl2dq/issues")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${PROJECT_DESCRIPTION}")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
include(CPack)
