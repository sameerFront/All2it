cmake_minimum_required(VERSION 3.25)
project(All2it VERSION 0.1.0 LANGUAGES C CXX)
set(A2_VERSION_TEXT "${PROJECT_VERSION}-beta.3")  # what users see; tags are v${A2_VERSION_TEXT}
# Fourth number of the Windows file version. It has to grow with every release, or an installer may keep the files of the one before.
if(A2_VERSION_TEXT MATCHES "-beta\\.([0-9]+)$")
  set(A2_VERSION_BUILD "${CMAKE_MATCH_1}")
else()
  set(A2_VERSION_BUILD 1000)
endif()

option(A2_BUILD_UI "Build the Qt desktop application and content subsystem" ON)
option(A2_BUILD_TESTS "Build tests and benchmarks" ON)
set(A2_SANITIZE "" CACHE STRING "Sanitizers for GCC and Clang, for example address,undefined or thread")
option(A2_MSVC_ANALYZE "Run the MSVC static analyzer (/analyze) while compiling" OFF)

if(WIN32 AND NOT MSVC)
  message(FATAL_ERROR "On Windows, All2it is built with MSVC.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(MSVC)
  set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "/Zi /O2 /Ob2 /DNDEBUG")  # full optimisation, symbols kept in a separate PDB
endif()
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
if(APPLE)
  set(CMAKE_INSTALL_RPATH "@executable_path/../Frameworks")
elseif(UNIX)
  set(CMAKE_INSTALL_RPATH "$ORIGIN/../lib")
endif()

add_library(a2_options INTERFACE)
target_include_directories(a2_options INTERFACE src)
target_compile_definitions(a2_options INTERFACE QT_NO_KEYWORDS A2_VERSION="${A2_VERSION_TEXT}")
if(MSVC)
  target_compile_definitions(a2_options INTERFACE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A00000C)
  target_compile_options(a2_options INTERFACE /W4 /permissive- /utf-8 /Zc:__cplusplus /EHsc /sdl /guard:cf)
  target_link_options(a2_options INTERFACE /PDBALTPATH:%_PDB% /guard:cf /DYNAMICBASE /NXCOMPAT $<$<CONFIG:RelWithDebInfo>:/OPT:REF /OPT:ICF /INCREMENTAL:NO>)
  if(A2_MSVC_ANALYZE)
    target_compile_options(a2_options INTERFACE /analyze /analyze:external- /external:W0 /external:anglebrackets)
  endif()
else()
  target_compile_options(a2_options INTERFACE -Wall -Wextra -fstack-protector-strong $<$<NOT:$<CONFIG:Debug>>:-O2>)
  if(A2_SANITIZE)
    target_compile_options(a2_options INTERFACE -fsanitize=${A2_SANITIZE} -fno-omit-frame-pointer)
    target_link_options(a2_options INTERFACE -fsanitize=${A2_SANITIZE})
  endif()
endif()

# Engine: no Qt on Windows; on Linux and macOS only Qt Core, for Unicode tables and SHA-256.
add_library(a2_engine STATIC
  src/common/crc32.cpp src/common/log.cpp src/common/thread_pool.cpp src/common/unicode.cpp
  src/core/file_index.cpp src/core/kinds.cpp src/core/query.cpp src/core/regex.cpp src/core/search.cpp src/core/string_search.cpp
  src/storage/index_store.cpp
  src/indexing/exclusions.cpp src/indexing/filesystem_scanner.cpp src/indexing/index_coordinator.cpp
  src/application/analysis.cpp src/application/search_service.cpp)
if(WIN32)
  target_sources(a2_engine PRIVATE
    src/platform/windows/directory_watcher.cpp src/platform/windows/system.cpp src/platform/windows/volumes.cpp src/platform/windows/win_util.cpp
    src/indexing/fast_scan.cpp src/indexing/index_coordinator_ntfs.cpp src/indexing/mft_reader.cpp src/indexing/usn_journal.cpp)
  target_link_libraries(a2_engine PUBLIC a2_options PRIVATE normaliz bcrypt)
  add_executable(All2itHelper WIN32 src/app/helper_main.cpp src/app/helper.manifest)
  target_link_libraries(All2itHelper PRIVATE a2_engine)
  target_link_options(All2itHelper PRIVATE /MANIFESTUAC:NO)
else()
  find_package(Qt6 6.4 REQUIRED COMPONENTS Core)
  find_package(Threads REQUIRED)
  target_sources(a2_engine PRIVATE src/platform/posix/system.cpp src/platform/posix/volumes.cpp)
  target_link_libraries(a2_engine PUBLIC a2_options Threads::Threads Qt6::Core)
  if(APPLE)
    target_sources(a2_engine PRIVATE src/platform/macos/directory_watcher.cpp)
    target_link_libraries(a2_engine PRIVATE "-framework CoreServices")
  else()
    target_sources(a2_engine PRIVATE src/platform/linux/directory_watcher.cpp)
  endif()
endif()

add_executable(a2cli src/app/cli_main.cpp)
target_link_libraries(a2cli PRIVATE a2_engine)

if(A2_BUILD_UI)
  find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets Network Pdf Test)
  set(CMAKE_AUTOMOC ON)

  # Content index and the host side of the worker: no Qt on Windows.
  add_library(a2_content STATIC src/content/content_indexer.cpp src/content/content_store.cpp src/semantic/semantic_index.cpp)
  target_link_libraries(a2_content PUBLIC a2_engine)

  # Parsers of untrusted files. Linked into the sandboxed worker (and tests) only, never into the application.
  add_library(a2_extract STATIC src/content/extractors.cpp src/content/zip_reader.cpp)
  target_link_libraries(a2_extract PUBLIC a2_options Qt6::Core Qt6::Gui Qt6::Pdf)
  add_executable(All2itWorker src/content/worker_main.cpp)
  target_link_libraries(All2itWorker PRIVATE a2_extract)

  add_library(a2_app STATIC
    src/application/bulk_rename.cpp src/application/export.cpp src/application/file_operations.cpp src/application/settings.cpp)
  target_link_libraries(a2_app PUBLIC a2_content Qt6::Core Qt6::Gui Qt6::Widgets)

  add_library(a2_ui STATIC
    src/ui/app_context.cpp src/ui/bulk_rename_dialog.cpp src/ui/command_palette.cpp src/ui/drawn_glyphs.cpp src/ui/filter_bar.cpp src/ui/format.cpp src/ui/hotkey.h
    src/ui/main_window.cpp src/ui/main_window_commands.cpp src/ui/main_window_files.cpp src/ui/model_panel.cpp src/ui/preview_panel.cpp src/ui/quick_window.cpp
    src/ui/results_model.cpp src/ui/results_view.cpp src/ui/search_field.cpp src/ui/settings_dialog.cpp src/ui/sidebar.cpp src/ui/theme.cpp src/ui/tools_window.cpp resources/all2it.qrc)
  set_target_properties(a2_ui PROPERTIES AUTORCC ON)
  target_link_libraries(a2_ui PUBLIC a2_app Qt6::Widgets Qt6::Network)

  add_executable(All2it src/app/app_main.cpp src/app/single_instance.cpp src/app/single_instance.h)
  target_link_libraries(All2it PRIVATE a2_ui Qt6::Network)
  add_dependencies(All2it All2itWorker)

  # Search by meaning needs ONNX Runtime (MIT License) in third_party/onnxruntime; without it the feature is left out.
  find_path(A2_ORT_INCLUDE onnxruntime_cxx_api.h PATHS "${CMAKE_SOURCE_DIR}/third_party/onnxruntime/include" NO_DEFAULT_PATH)
  find_library(A2_ORT_LIB onnxruntime PATHS "${CMAKE_SOURCE_DIR}/third_party/onnxruntime/lib" NO_DEFAULT_PATH)
  if(A2_ORT_INCLUDE AND A2_ORT_LIB)
    add_library(a2_embed STATIC src/semantic/embedder.cpp src/semantic/unigram_tokenizer.cpp)
    target_include_directories(a2_embed SYSTEM PUBLIC "${A2_ORT_INCLUDE}")
    target_link_libraries(a2_embed PUBLIC a2_options Qt6::Core "${A2_ORT_LIB}")
    add_executable(All2itEmbed src/semantic/embed_main.cpp)
    target_link_libraries(All2itEmbed PRIVATE a2_embed)
    if(WIN32)
      set_target_properties(All2itEmbed PROPERTIES WIN32_EXECUTABLE ON)
      add_custom_command(TARGET All2itEmbed POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/third_party/onnxruntime/lib/onnxruntime.dll" "${CMAKE_BINARY_DIR}/bin")
    else()
      target_sources(All2itEmbed PRIVATE src/platform/posix/sandbox.cpp)
    endif()
    add_dependencies(All2it All2itEmbed)
  else()
    message(STATUS "Search by meaning is left out: third_party/onnxruntime is missing")
  endif()

  if(WIN32)
    target_sources(a2_content PRIVATE src/platform/windows/worker_process.cpp)
    target_link_libraries(a2_content PRIVATE winsqlite3)
    target_sources(a2_extract PRIVATE src/platform/windows/decode_picture.cpp src/platform/windows/ocr.cpp)
    find_package(Qt6 6.8 REQUIRED COMPONENTS ZlibPrivate)  # the zlib inside Qt Core
    target_link_libraries(a2_extract PRIVATE Qt6::ZlibPrivate windowscodecs windowsapp)
    target_link_libraries(All2itWorker PRIVATE ole32)
    target_sources(a2_app PRIVATE src/platform/windows/file_operations.cpp src/platform/windows/shell.cpp)
    target_link_libraries(a2_app PRIVATE dwmapi shlwapi comctl32 ole32 shell32 psapi runtimeobject)
    target_sources(a2_ui PRIVATE src/platform/windows/hotkey.cpp)
    target_link_libraries(a2_ui PRIVATE gdi32)
    configure_file(src/app/version.rc.in "${CMAKE_BINARY_DIR}/version.rc" @ONLY)
    target_sources(All2it PRIVATE src/app/app.manifest "${CMAKE_BINARY_DIR}/version.rc")
    foreach(program All2itWorker All2itHelper All2itEmbed a2cli)
      if(TARGET ${program})
        target_sources(${program} PRIVATE "${CMAKE_BINARY_DIR}/version.rc")
      endif()
    endforeach()
    target_link_options(All2it PRIVATE /MANIFESTUAC:NO)
    set_target_properties(All2it All2itWorker PROPERTIES WIN32_EXECUTABLE ON)
    add_dependencies(All2it All2itHelper)

    # Put the Qt runtime beside the programs so they start from the build folder.
    set(A2_QT_BIN "${Qt6_DIR}/../../../bin")
    set(A2_QT_PLUGINS "${Qt6_DIR}/../../../plugins")
    set(A2_D "$<$<CONFIG:Debug>:d>")
    add_custom_target(a2_runtime ALL
      COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/bin/platforms"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${A2_QT_BIN}/Qt6Core${A2_D}.dll" "${A2_QT_BIN}/Qt6Gui${A2_D}.dll" "${A2_QT_BIN}/Qt6Widgets${A2_D}.dll" "${A2_QT_BIN}/Qt6Pdf${A2_D}.dll"
              "${A2_QT_BIN}/Qt6Network${A2_D}.dll" "${A2_QT_BIN}/Qt6Test${A2_D}.dll" "${CMAKE_BINARY_DIR}/bin"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${A2_QT_PLUGINS}/platforms/qwindows${A2_D}.dll" "${A2_QT_PLUGINS}/platforms/qoffscreen${A2_D}.dll" "${CMAKE_BINARY_DIR}/bin/platforms"
      VERBATIM)
  else()
    find_package(SQLite3 REQUIRED)
    find_package(ZLIB REQUIRED)
    target_link_libraries(a2_extract PRIVATE ZLIB::ZLIB)
    target_sources(a2_content PRIVATE src/platform/posix/worker_process.cpp)
    target_link_libraries(a2_content PRIVATE SQLite::SQLite3)
    target_sources(a2_extract PRIVATE src/platform/posix/decode_picture.cpp src/platform/posix/ocr.cpp)
    target_sources(All2itWorker PRIVATE src/platform/posix/sandbox.cpp)
    target_sources(a2_app PRIVATE src/platform/posix/file_operations.cpp src/platform/posix/properties_dialog.cpp)
    if(APPLE)
      enable_language(OBJCXX)
      target_sources(a2_app PRIVATE src/platform/macos/shell.mm)
      target_link_libraries(a2_app PRIVATE "-framework AppKit" "-framework UniformTypeIdentifiers")
      target_sources(a2_ui PRIVATE src/platform/macos/hotkey.cpp)
      target_link_libraries(a2_ui PRIVATE "-framework Carbon")
    else()
      find_package(Qt6 6.8 REQUIRED COMPONENTS DBus)
      find_package(X11 REQUIRED)
      target_sources(a2_app PRIVATE src/platform/linux/shell.cpp)
      target_link_libraries(a2_app PRIVATE Qt6::DBus)
      target_sources(a2_ui PRIVATE src/platform/linux/hotkey.cpp)
      target_link_libraries(a2_ui PRIVATE X11::X11)
    endif()
    add_custom_target(a2_runtime)
  endif()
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
  target_link_libraries(a2bench PRIVATE a2_engine $<$<PLATFORM_ID:Windows>:psapi>)
endif()

if(A2_BUILD_UI)
  include(packaging/package.cmake)
endif()
