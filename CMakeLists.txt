# CMakeLists.txt
# Summary: Cross-platform build for embdex with source dependencies.
#
# Author:  KaisarCode
# Website: https://kaisarcode.com
# License: https://www.gnu.org/licenses/lgpl-3.0.html

cmake_minimum_required(VERSION 3.14)
project(embdex C CXX)
set(CMAKE_C_STANDARD 11)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/manifest.json" KC_VERSION_LINE
    REGEX "^[ \t]*\"version\"[ \t]*:")
string(REGEX REPLACE
    ".*\"version\"[ \t]*:[ \t]*\"([^\"]+)\".*" "\\1"
    KC_VERSION "${KC_VERSION_LINE}")
if(NOT KC_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+(-[0-9A-Za-z.-]+)?(\\+[0-9A-Za-z.-]+)?$")
    message(FATAL_ERROR "Invalid semantic version in manifest.json")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/manifest.json")

if(NOT KC_TARGET)
    message(FATAL_ERROR "KC_TARGET is required")
endif()
set(KC_OUTPUT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/bin/${KC_TARGET}")
file(MAKE_DIRECTORY "${KC_OUTPUT_DIR}")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${KC_OUTPUT_DIR}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${KC_OUTPUT_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${KC_OUTPUT_DIR}")

include("${CMAKE_CURRENT_SOURCE_DIR}/.build/dependencies.cmake")
set(KC_DEPENDENCIES "")
foreach(id IN LISTS DEP_IDS)
    string(REGEX REPLACE "^lib" "" dependency "${id}")
    list(APPEND KC_DEPENDENCIES "${dependency}")
endforeach()
set(KC_LIBS)
set(KC_DEP_INCLUDES)
foreach(dependency IN LISTS KC_DEPENDENCIES)
    set(root "${CMAKE_CURRENT_SOURCE_DIR}/${DEP_PATH_lib${dependency}}")
    set(header "${root}/src/lib${dependency}.h")
    set(library "${CMAKE_CURRENT_SOURCE_DIR}/.build/deps/${KC_TARGET}/lib${dependency}.a")
    if(NOT EXISTS "${header}" OR NOT EXISTS "${library}")
        message(FATAL_ERROR "Missing dependency for ${KC_TARGET}: ${dependency}")
    endif()
    list(APPEND KC_DEP_INCLUDES "${root}/src")
    list(APPEND KC_LIBS "${library}")
endforeach()
include_directories(src ${KC_DEP_INCLUDES} lib/parson)
separate_arguments(KC_LINK_FLAGS NATIVE_COMMAND "${KC_SHARED_FLAGS}")
if(WIN32)
    # CMake generates the import library in KC_OUTPUT_DIR.
    set(KC_LINK_FLAGS)
endif()
separate_arguments(KC_SYSTEM_LINKS NATIVE_COMMAND "${KC_SYSTEM_LIBS}")

set(KC_SOURCES src/libembdex.c lib/parson/parson.c)
set_source_files_properties(lib/parson/parson.c PROPERTIES COMPILE_OPTIONS "-w")

add_library(embdex_static STATIC ${KC_SOURCES})
set_target_properties(embdex_static PROPERTIES OUTPUT_NAME "embdex")
target_compile_options(embdex_static PRIVATE -O2 -Wall -Wextra -Werror)
target_compile_definitions(embdex_static PRIVATE "KC_EMBDEX_VERSION=\"${KC_VERSION}\"")

if(EMSCRIPTEN)
    add_executable(embdex_wasm ${KC_SOURCES})
    set_target_properties(embdex_wasm PROPERTIES
        OUTPUT_NAME "libembdex" SUFFIX ".mjs")
    target_compile_options(embdex_wasm PRIVATE -O2 -Wall -Wextra -Werror)
    target_compile_definitions(embdex_wasm PRIVATE "KC_EMBDEX_VERSION=\"${KC_VERSION}\"")
    target_link_options(embdex_wasm PRIVATE ${KC_LINK_FLAGS})
    target_link_libraries(embdex_wasm PRIVATE ${KC_LIBS} ${KC_SYSTEM_LINKS})
    set_target_properties(embdex_wasm PROPERTIES LINKER_LANGUAGE CXX)
elseif(NOT KC_LIBRARY_ONLY)
    add_library(embdex_shared SHARED ${KC_SOURCES})
    set_target_properties(embdex_shared PROPERTIES
        OUTPUT_NAME "embdex" WINDOWS_EXPORT_ALL_SYMBOLS ON)
    target_compile_options(embdex_shared PRIVATE -O2 -Wall -Wextra -Werror)
    target_compile_definitions(embdex_shared PRIVATE "KC_EMBDEX_VERSION=\"${KC_VERSION}\"")
    target_link_options(embdex_shared PRIVATE ${KC_LINK_FLAGS})
    target_link_libraries(embdex_shared PRIVATE ${KC_LIBS} ${KC_SYSTEM_LINKS})
    set_target_properties(embdex_shared PROPERTIES LINKER_LANGUAGE CXX)

    add_executable(embdex_cli src/embdex.c)
    set_target_properties(embdex_cli PROPERTIES OUTPUT_NAME "embdex")
    target_compile_options(embdex_cli PRIVATE -O2 -Wall -Wextra -Werror)
    target_link_libraries(embdex_cli PRIVATE embdex_static ${KC_LIBS} ${KC_SYSTEM_LINKS})
    set_target_properties(embdex_cli PROPERTIES LINKER_LANGUAGE CXX)
endif()
