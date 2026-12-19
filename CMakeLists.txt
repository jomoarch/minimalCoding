cmake_minimum_required(VERSION 3.16)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

project(minimalCoding LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT WIN32)
  message(FATAL_ERROR "This project only supports Windows.")
endif()

option(MINIMALCODING_STATIC_RUNTIME "Link the C/C++ runtime statically" ON)

enable_language(RC)
set(MAIN_ICON_RC ${CMAKE_CURRENT_SOURCE_DIR}/resource/icon/mahjong.rc)
set(EXTRA_ICON_RC ${CMAKE_CURRENT_SOURCE_DIR}/resource/icon/mahjong_inv.rc)

set(CORE_SOURCES
  src/base/text.cpp
  src/base/color.cpp
  src/base/win_error.cpp
  src/base/hash.cpp
  src/base/path.cpp
  src/io/config.cpp
  src/io/source.cpp
  src/io/hotkey.cpp
  src/process/accounting.cpp
  src/process/compiler.cpp
  src/process/runner_single.cpp
  src/monitor/monitor.cpp
  src/app/app.cpp
  src/app/modes.cpp
  src/app/builder.cpp
  src/app/build_cache.cpp
  src/app/prompt.cpp
  src/app/stale_exe.cpp
  src/app/interactive_ui.cpp
  src/app/folder_picker.cpp
  src/app/clipboard.cpp
  src/app/program_hook.cpp
  src/app/pch.cpp
)

add_library(coding_core STATIC ${CORE_SOURCES})

target_include_directories(coding_core PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  ${CMAKE_CURRENT_SOURCE_DIR}/include/third_party
)

target_link_libraries(coding_core PUBLIC bcrypt ole32 uuid shell32)

add_subdirectory(linedit)
target_link_libraries(coding_core PUBLIC linedit_core)

add_library(batch_diff SHARED
  src/batch/diff.cpp
)
target_link_libraries(batch_diff PUBLIC coding_core)
target_compile_definitions(batch_diff PRIVATE BATCH_DIFF_EXPORTS)

add_library(batch_core SHARED
  src/batch/kernel.cpp
)
target_link_libraries(batch_core PUBLIC coding_core batch_diff)
target_compile_definitions(batch_core PRIVATE BATCH_CORE_EXPORTS)

add_library(batch_wa SHARED
  src/batch/wa_view.cpp
)
target_link_libraries(batch_wa PUBLIC coding_core batch_diff)
target_compile_definitions(batch_wa PRIVATE BATCH_WA_EXPORTS)

foreach(lib batch_diff batch_core batch_wa)
  set_target_properties(${lib} PROPERTIES
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/bin
  )
  if(MSVC)
    target_compile_options(${lib} PRIVATE /W4 /permissive-)
  else()
    target_compile_options(${lib} PRIVATE -Wall -Wextra)
  endif()
  if(MINIMALCODING_STATIC_RUNTIME)
    if(MSVC)
      set_property(TARGET ${lib} PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    else()
      target_link_options(${lib} PRIVATE -static)
    endif()
  endif()
endforeach()


add_executable(cg_s src/main/main_single.cpp)
add_executable(cg_i src/main/main_interactive.cpp)

add_executable(cg_t
  src/main/main_daemon.cpp
  src/daemon/daemon.cpp
  src/daemon/daemon_log.cpp
  src/daemon/daemon_status.cpp
  src/daemon/focus_window.cpp
  src/daemon/hotkey_service.cpp
  src/daemon/job_launcher.cpp
  src/daemon/slot_report.cpp
  ${MAIN_ICON_RC}
)

foreach(app cg_s cg_i cg_t)
  target_link_libraries(${app} PRIVATE coding_core)
  set_target_properties(${app} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/bin
  )

  if(MINIMALCODING_STATIC_RUNTIME)
    if(MSVC)
      set_property(TARGET ${app} PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    else()
      target_link_options(${app} PRIVATE -static)
    endif()
  endif()
endforeach()

if(MSVC)
  target_compile_options(coding_core PRIVATE /W4 /permissive-)
  target_compile_options(cg_t PRIVATE /W4 /permissive-)
else()
  target_compile_options(coding_core PRIVATE -Wall -Wextra)
  target_compile_options(cg_t PRIVATE -Wall -Wextra)
  target_link_libraries(cg_t PRIVATE batch_ui)
endif()

option(MINIMALCODING_DATAGEN "Build the data generator (cg_d)" ON)
option(MINIMALCODING_BATCHUI "Build the FTXUI batch page (cg_b)" ON)

if(MINIMALCODING_DATAGEN OR MINIMALCODING_BATCHUI)
  set(FTXUI_BUILD_DOCS OFF CACHE BOOL "" FORCE)
  set(FTXUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(FTXUI_BUILD_MODULES OFF CACHE BOOL "" FORCE)
  set(FTXUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(FTXUI_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
  set(FTXUI_QUIET ON CACHE BOOL "" FORCE)
  add_subdirectory(FTXUI EXCLUDE_FROM_ALL)

  set(_ftxui_merged_sources "")
  foreach(_ftxui_target screen dom component)
    get_target_property(_ftxui_srcs ${_ftxui_target} SOURCES)
    foreach(_src IN LISTS _ftxui_srcs)
      if(IS_ABSOLUTE "${_src}")
        list(APPEND _ftxui_merged_sources "${_src}")
      else()
        list(APPEND _ftxui_merged_sources "${CMAKE_CURRENT_SOURCE_DIR}/FTXUI/${_src}")
      endif()
    endforeach()
  endforeach()
  add_library(ftxui_shared SHARED ${_ftxui_merged_sources})
  target_include_directories(ftxui_shared SYSTEM PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/FTXUI/include)
  target_include_directories(ftxui_shared PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/FTXUI/src
    ${CMAKE_CURRENT_SOURCE_DIR}/FTXUI/include)
  target_compile_definitions(ftxui_shared PUBLIC COMPONENT_BUILD)
  target_compile_definitions(ftxui_shared PRIVATE
    IS_FTXUI_SCREEN_IMPL=1
    IS_FTXUI_DOM_IMPL=1
    IS_FTXUI_COMPONENT_IMPL=1
    UNICODE _UNICODE)
  target_compile_features(ftxui_shared PUBLIC cxx_std_17)
  set_target_properties(ftxui_shared PROPERTIES
    PREFIX ""
    OUTPUT_NAME "ftxui"
    POSITION_INDEPENDENT_CODE ON
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/bin
  )
  if(MINIMALCODING_STATIC_RUNTIME)
    if(MSVC)
      set_property(TARGET ftxui_shared PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    else()
      target_link_options(ftxui_shared PRIVATE -static "-Wl,--exclude-libs,ALL")
    endif()
  endif()
endif()

if(MINIMALCODING_DATAGEN)
  add_executable(cg_d
    src/main/main_datagen.cpp
    src/datagen/data_gen.cpp
    src/datagen/data_gen_build.cpp
    src/datagen/run_to_file.cpp
    src/datagen/screen.cpp
    src/datagen/screen_common.cpp
    src/datagen/screen_views.cpp
    src/datagen/screen_actions.cpp
    src/datagen/screen_selftest.cpp
    ${EXTRA_ICON_RC}
  )
  target_link_libraries(cg_d PRIVATE coding_core ftxui_shared)
  set_target_properties(cg_d PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/bin
  )

  if(MINIMALCODING_STATIC_RUNTIME)
    if(MSVC)
      set_property(TARGET cg_d PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    else()
      target_link_options(cg_d PRIVATE -static)
    endif()
  endif()
endif()


if(MINIMALCODING_BATCHUI)
  add_library(batch_ui STATIC
    src/batch_ui/app.cpp
    src/batch_ui/controller.cpp
    src/batch_ui/views.cpp
    src/batch_ui/wa_render.cpp
    src/batch_ui/theme.cpp
    src/batch_ui/dialogs.cpp
    src/batch_ui/async.cpp
  )
  target_link_libraries(batch_ui PUBLIC coding_core batch_core batch_wa ftxui_shared)
  target_compile_definitions(batch_ui PUBLIC CODING_BATCH_UI)

  add_executable(cg_b
    src/main/main_batch.cpp
    ${EXTRA_ICON_RC}
  )
  target_link_libraries(cg_b PRIVATE batch_ui)
  set_target_properties(cg_b PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/bin
  )

  if(MSVC)
    target_compile_options(cg_b PRIVATE /W4 /permissive-)
  else()
    target_compile_options(cg_b PRIVATE -Wall -Wextra)
  endif()

  if(MINIMALCODING_STATIC_RUNTIME)
    if(MSVC)
      set_property(TARGET cg_b PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    else()
      target_link_options(cg_b PRIVATE -static)
    endif()
  endif()
endif()

option(MINIMALCODING_BATCH_TESTS "Build the batch kernel/WA self tests" ON)
if(MINIMALCODING_BATCH_TESTS)
  add_executable(batch_kernel_test src/batch/kernel_test.cpp)
  target_link_libraries(batch_kernel_test PRIVATE batch_core)
  set_target_properties(batch_kernel_test PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/bin
  )

  add_executable(batch_wa_test src/batch/wa_view_test.cpp)
  target_link_libraries(batch_wa_test PRIVATE batch_wa)
  set_target_properties(batch_wa_test PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/bin
  )
endif()
