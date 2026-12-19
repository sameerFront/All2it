cmake_minimum_required(VERSION 3.25)
project(All2it VERSION 0.1.0 LANGUAGES C CXX)
set(A2_VERSION_TEXT "${PROJECT_VERSION}-beta.1")  # what users see; tags are v${A2_VERSION_TEXT}

option(A2_BUILD_UI "Build the Qt desktop application and content subsystem" ON)
option(A2_BUILD_TESTS "Build tests and benchmarks" ON)
option(A2_MSVC_ANALYZE "Run the MSVC static analyzer (/analyze) while compiling" OFF)

if(NOT MSVC)
  message(FATAL_ERROR "All2it is built with MSVC x64.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "/Zi /O2 /Ob2 /DNDEBUG")  # full optimisation, symbols kept in a separate PDB
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

add_library(a2_options INTERFACE)
target_include_directories(a2_options INTERFACE src)
target_compile_definitions(a2_options INTERFACE QT_NO_KEYWORDS UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A00000C A2_VERSION="${A2_VERSION_TEXT}")
target_compile_options(a2_options INTERFACE /W4 /permissive- /utf-8 /Zc:__cplusplus /EHsc /sdl /guard:cf)
target_link_options(a2_options INTERFACE /guard:cf /DYNAMICBASE /NXCOMPAT $<$<CONFIG:RelWithDebInfo>:/OPT:REF /OPT:ICF /INCREMENTAL:NO>)
if(A2_MSVC_ANALYZE)
  target_compile_options(a2_options INTERFACE /analyze /analyze:external- /external:W0 /external:anglebrackets)
endif()

# Engine: no Qt. Usable from the command line and from tests.
add_library(a2_engine STATIC
  src/common/crc32.cpp src/common/log.cpp src/common/thread_pool.cpp src/common/unicode.cpp
  src/core/file_index.cpp src/core/kinds.cpp src/core/query.cpp src/core/regex.cpp src/core/search.cpp src/core/string_search.cpp
  src/storage/index_store.cpp
  src/platform/windows/volumes.cpp src/platform/windows/win_util.cpp
  src/indexing/exclusions.cpp src/indexing/fast_scan.cpp src/indexing/filesystem_scanner.cpp src/indexing/index_coordinator.cpp
  src/indexing/mft_reader.cpp src/indexing/usn_journal.cpp
  src/application/analysis.cpp src/application/search_service.cpp)
target_link_libraries(a2_engine PUBLIC a2_options PRIVATE normaliz bcrypt)

add_executable(All2itHelper WIN32 src/app/helper_main.cpp src/app/helper.manifest)
target_link_libraries(All2itHelper PRIVATE a2_engine)
target_link_options(All2itHelper PRIVATE /MANIFESTUAC:NO)

add_executable(a2cli src/app/cli_main.cpp)
target_link_libraries(a2cli PRIVATE a2_engine)

if(A2_BUILD_UI)
  find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets Pdf ZlibPrivate Test)
  set(CMAKE_AUTOMOC ON)

  # Content index and the host side of the worker: no Qt.
  add_library(a2_content STATIC src/content/content_indexer.cpp src/content/content_store.cpp src/content/worker_process.cpp)
  target_link_libraries(a2_content PUBLIC a2_engine PRIVATE winsqlite3)

  # Parsers of untrusted files. Linked into the sandboxed worker (and tests) only, never into the application.
  add_library(a2_extract STATIC src/content/extractors.cpp src/content/ocr.cpp src/content/zip_reader.cpp)
  target_link_libraries(a2_extract PUBLIC a2_options Qt6::Core Qt6::Gui Qt6::Pdf PRIVATE Qt6::ZlibPrivate windowscodecs windowsapp)
  add_executable(All2itWorker WIN32 src/content/worker_main.cpp)
  target_link_libraries(All2itWorker PRIVATE a2_extract ole32)

  add_library(a2_app STATIC
    src/application/bulk_rename.cpp src/application/export.cpp src/application/file_operations.cpp src/application/settings.cpp
    src/platform/windows/shell.cpp)
  target_link_libraries(a2_app PUBLIC a2_content Qt6::Core Qt6::Gui PRIVATE dwmapi shlwapi comctl32 ole32 shell32 psapi runtimeobject)

  add_library(a2_ui STATIC
    src/ui/app_context.cpp src/ui/bulk_rename_dialog.cpp src/ui/command_palette.cpp src/ui/filter_bar.cpp src/ui/format.cpp src/ui/hotkey.cpp
    src/ui/main_window.cpp src/ui/main_window_commands.cpp src/ui/main_window_files.cpp src/ui/preview_panel.cpp src/ui/quick_window.cpp
    src/ui/results_model.cpp src/ui/results_view.cpp src/ui/search_field.cpp src/ui/settings_dialog.cpp src/ui/sidebar.cpp src/ui/theme.cpp src/ui/tools_window.cpp resources/all2it.qrc)
  set_target_properties(a2_ui PROPERTIES AUTORCC ON)
  target_link_libraries(a2_ui PUBLIC a2_app Qt6::Widgets PRIVATE gdi32)

  configure_file(src/app/version.rc.in "${CMAKE_BINARY_DIR}/version.rc" @ONLY)
  add_executable(All2it WIN32 src/app/app_main.cpp src/app/app.manifest "${CMAKE_BINARY_DIR}/version.rc")
  target_link_options(All2it PRIVATE /MANIFESTUAC:NO)
  target_link_libraries(All2it PRIVATE a2_ui)
  add_dependencies(All2it All2itWorker All2itHelper)

  # Put the Qt runtime beside the programs so they start from the build folder.
  set(A2_QT_BIN "${Qt6_DIR}/../../../bin")
  set(A2_QT_PLUGINS "${Qt6_DIR}/../../../plugins")
  set(A2_D "$<$<CONFIG:Debug>:d>")
  add_custom_target(a2_runtime ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/bin/platforms" "${CMAKE_BINARY_DIR}/bin/styles"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${A2_QT_BIN}/Qt6Core${A2_D}.dll" "${A2_QT_BIN}/Qt6Gui${A2_D}.dll" "${A2_QT_BIN}/Qt6Widgets${A2_D}.dll" "${A2_QT_BIN}/Qt6Pdf${A2_D}.dll"
            "${A2_QT_BIN}/Qt6Network${A2_D}.dll" "${A2_QT_BIN}/Qt6Test${A2_D}.dll" "${CMAKE_BINARY_DIR}/bin"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${A2_QT_PLUGINS}/platforms/qwindows${A2_D}.dll" "${A2_QT_PLUGINS}/platforms/qoffscreen${A2_D}.dll" "${CMAKE_BINARY_DIR}/bin/platforms"
    VERBATIM)
endif()

if(A2_BUILD_TESTS)
  enable_testing()
  set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
  set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
  set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
  if(EXISTS "${CMAKE_SOURCE_DIR}/third_party/googletest/CMakeLists.txt")
    add_subdirectory(third_party/googletest EXCLUDE_FROM_ALL SYSTEM)
  else()
    include(FetchContent)
    FetchContent_Declare(googletest URL https://github.com/google/googletest/releases/download/v1.17.0/googletest-1.17.0.tar.gz
      URL_HASH SHA256=65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c EXCLUDE_FROM_ALL SYSTEM)
    FetchContent_MakeAvailable(googletest)
  endif()
  add_subdirectory(tests)
  add_executable(a2bench benchmarks/bench_main.cpp)
  target_link_libraries(a2bench PRIVATE a2_engine psapi)
endif()

if(A2_BUILD_UI)
  include(packaging/package.cmake)
endif()
