include(CTest)

find_package(Python3 COMPONENTS Interpreter QUIET)
if(BUILD_EXTRAS AND Python3_Interpreter_FOUND AND UNIX)
  add_test(NAME extras_install
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test-extras-install.py
      ${CMAKE_COMMAND} ${CMAKE_SOURCE_DIR})
  set_tests_properties(extras_install PROPERTIES LABELS "integration;packaging")
endif()

include_directories(${CMAKE_SOURCE_DIR}/src)
include_directories(${CMAKE_BINARY_DIR})
include_directories(${conky_includes})

file(GLOB test_srcs test-*.cc)

if(NOT OS_LINUX)
  list(FILTER test_srcs EXCLUDE REGEX ".*linux.*\.cc?")
endif()

if(NOT OS_DARWIN)
  list(FILTER test_srcs EXCLUDE REGEX ".*darwin.*\.cc?")
endif()

add_library(Catch2 STATIC catch2/catch_amalgamated.cpp)

add_executable(test-conky test-common.cc ${test_srcs})
target_include_directories(test-conky PRIVATE
  ${CMAKE_SOURCE_DIR}/src
  ${CMAKE_BINARY_DIR})
target_link_libraries(test-conky
  PRIVATE Catch2
  PUBLIC conky_core
)
if(Python3_Interpreter_FOUND)
  add_dependencies(test-conky conky)
  add_test(NAME config_check
    COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/test-config-check.py
      $<TARGET_FILE:conky>)
  set_tests_properties(config_check PROPERTIES
    TIMEOUT 45 LABELS "integration;cli"
    ENVIRONMENT "CONKY_TEST_GUI=$<BOOL:${BUILD_GUI}>;CONKY_TEST_WINDOW_HINTS=$<OR:$<BOOL:${OWN_WINDOW}>,$<BOOL:${BUILD_WAYLAND}>>")
endif()

if(BUILD_X11 AND BUILD_XFT)
  # The Xft raster test queries the drawable's Render format directly.
  target_link_libraries(test-conky PRIVATE ${X11_Xrender_LIB})
endif()
catch_discover_tests(test-conky)

if(Python3_Interpreter_FOUND)
  add_dependencies(test-conky conky)
  add_test(NAME display_doctor
    COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/test-display-doctor.py $<TARGET_FILE:conky>)
  set_tests_properties(display_doctor PROPERTIES
    TIMEOUT 15 LABELS "integration;display")
  add_test(NAME device_discovery
    COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/test-device-discovery.py $<TARGET_FILE:conky>
      $<BOOL:${OS_LINUX}> $<BOOL:${BUILD_NVIDIA_NVML}>)
  set_tests_properties(device_discovery PROPERTIES TIMEOUT 15 LABELS "integration")
endif()

if(BUILD_X11)
  # Catch2 discovers tests after configuration. Apply the display lock once
  # those tests exist, without serializing the rest of the Catch2 suite.
  file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/x11-test-properties.cmake"
    CONTENT [=[
foreach(x11_case x11_foreground_alpha x11_input_alpha x11_input_alpha_images x11_image_lookup x11_xft_color x11_xft_reload x11_configure_size x11_strut_properties)
  list(FIND test-conky_TESTS ${x11_case} x11_case_index)
  if(NOT x11_case_index EQUAL -1)
    set_tests_properties(${x11_case} PROPERTIES
      TIMEOUT 30 LABELS "integration;x11" RESOURCE_LOCK x11_test_display)
  endif()
endforeach()
]=])
  set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES
    "${CMAKE_CURRENT_BINARY_DIR}/x11-test-properties.cmake")

  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    add_dependencies(test-conky conky)
    add_test(NAME x11_startup_fallback
      COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/test-x11-startup.py $<TARGET_FILE:conky>)
    set_tests_properties(x11_startup_fallback PROPERTIES
      TIMEOUT 45 LABELS "integration;x11")

    if(BUILD_BUILTIN_CONFIG)
      add_test(NAME bundled_output
        COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/test-bundled-output.py
          $<TARGET_FILE:conky> $<BOOL:${BUILD_WAYLAND}>)
      set_tests_properties(bundled_output PROPERTIES TIMEOUT 45 LABELS "integration;cli")
    endif()

    if(OWN_WINDOW)
      add_executable(x11-test-probe x11-test-probe.cc)
      target_link_libraries(x11-test-probe PRIVATE ${X11_LIBRARIES})
      add_dependencies(test-conky x11-test-probe)
      add_test(NAME x11_reload
        COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/test-x11-reload.py
          $<TARGET_FILE:conky> $<TARGET_FILE:x11-test-probe>)
      set_tests_properties(x11_reload PROPERTIES
        TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "integration;x11"
        RESOURCE_LOCK x11_test_display)
      add_test(NAME x11_resize
        COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/test-x11-resize.py
          $<TARGET_FILE:conky> $<TARGET_FILE:x11-test-probe>)
      set_tests_properties(x11_resize PROPERTIES
        TIMEOUT 45 SKIP_RETURN_CODE 77 LABELS "integration;x11"
        RESOURCE_LOCK x11_test_display)
      if(BUILD_LUA_CAIRO_XLIB AND BUILD_XDBE)
        add_dependencies(test-conky conky-cairo)
        set_property(TEST x11_resize APPEND PROPERTY ENVIRONMENT
          "CONKY_TEST_CAIRO_MODULES=$<TARGET_FILE_DIR:conky-cairo>")
      endif()
      if(HAVE_XRANDR)
        find_program(XRANDR xrandr)
        if(XRANDR)
          add_test(NAME x11_topology
            COMMAND ${Python3_EXECUTABLE}
              ${CMAKE_CURRENT_SOURCE_DIR}/test-x11-topology.py
              $<TARGET_FILE:conky> $<TARGET_FILE:x11-test-probe> ${XRANDR})
          set_tests_properties(x11_topology PROPERTIES
            TIMEOUT 25 SKIP_RETURN_CODE 77 LABELS "integration;x11"
            RESOURCE_LOCK x11_test_display)
        endif()
      endif()
      if(BUILD_XFT)
        add_test(NAME x11_reload_xft
          COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/test-x11-reload.py
            $<TARGET_FILE:conky> $<TARGET_FILE:x11-test-probe>)
        set_tests_properties(x11_reload_xft PROPERTIES
          TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "integration;x11"
          RESOURCE_LOCK x11_test_display ENVIRONMENT "CONKY_TEST_X11_XFT=1")
        add_test(NAME x11_resize_xft
          COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/test-x11-resize.py
            $<TARGET_FILE:conky> $<TARGET_FILE:x11-test-probe>)
        set_tests_properties(x11_resize_xft PROPERTIES
          TIMEOUT 45 SKIP_RETURN_CODE 77 LABELS "integration;x11"
          RESOURCE_LOCK x11_test_display ENVIRONMENT "CONKY_TEST_X11_XFT=1")
      endif()
    endif()
  endif()
endif()

if(BUILD_WAYLAND AND Python3_Interpreter_FOUND AND Python3_VERSION VERSION_GREATER_EQUAL "3.10")
  find_program(SWAY sway)
  find_program(SWAYMSG swaymsg)
  if(SWAY AND SWAYMSG)
    add_dependencies(test-conky conky)
    add_test(NAME wayland_topology
      COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/test-wayland-topology.py
        $<TARGET_FILE:conky> ${SWAY} ${SWAYMSG})
    set_tests_properties(wayland_topology PROPERTIES
      TIMEOUT 35 SKIP_RETURN_CODE 77 LABELS "integration;wayland")
  endif()
endif()

if(BUILD_PULSEAUDIO)
  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    add_dependencies(test-conky conky)
    add_test(NAME pulseaudio_source_volume
      COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/test-pulseaudio-source.py $<TARGET_FILE:conky>)
    set_tests_properties(pulseaudio_source_volume PROPERTIES
      TIMEOUT 45 SKIP_RETURN_CODE 77 LABELS "integration;pulseaudio")
  endif()
endif()

if(RUN_TESTS)
  add_custom_command(TARGET test-conky
    POST_BUILD
    COMMAND ctest -C $<CONFIGURATION> --output-on-failure)
endif()

if(CODE_COVERAGE)
  set(COVERAGE_LCOV_EXCLUDES
    "*/include/c++/v1/*"
    "/usr/include/*"
    "/usr/lib/*"
    "/usr/local/Cellar/*"
    "/usr/local/include/*"
    "/usr/local/lib/*"
    "/usr/include/libkern/i386/*"
    "/usr/include/sys/_types/*"
    "/usr/local/opt/gettext/include/*"
    "${CMAKE_CURRENT_SOURCE_DIR}/*"
    "${CMAKE_CURRENT_SOURCE_DIR}/catch2/*"
    "${CMAKE_SOURCE_DIR}/3rdparty/*")

  setup_target_for_coverage_lcov_html(NAME
    test-conky-coverage-html
    EXECUTABLE
    test-conky
    DEPENDENCIES
    test-conky)
  setup_target_for_coverage_lcov_txt(NAME
    test-conky-coverage-txt
    EXECUTABLE
    test-conky
    DEPENDENCIES
    test-conky)
endif()
