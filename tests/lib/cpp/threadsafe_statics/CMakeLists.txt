# Copyright (c) 2026 Google LLC
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.28.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(cpp_threadsafe_statics)

if(CONFIG_TEST_CPP_GUARD_ISR_FATAL)
  target_sources(app PRIVATE
    src/isr_fatal.cpp
  )
elseif(CONFIG_TEST_CPP_GUARD_ST_RECURSIVE_FATAL)
  target_sources(app PRIVATE
    src/st_recursive_fatal.cpp
  )
else()
  target_sources(app PRIVATE
    src/main.cpp
  )

  if(CONFIG_USERSPACE)
    # Use a regular CMake static library rather than zephyr_library_named()
    # because calling zephyr_library_named() in application mode triggers a
    # CMake warning (cmake/modules/extensions.cmake).
    add_library(test_user_statics STATIC
      src/user_statics.cpp
    )
    target_link_libraries(test_user_statics PRIVATE zephyr_interface)
    add_dependencies(test_user_statics zephyr_generated_headers)
    target_link_libraries(app PRIVATE test_user_statics)
    set_property(TARGET zephyr_property_target
                 APPEND PROPERTY COMPILE_OPTIONS
                 "-l" $<TARGET_FILE_NAME:test_user_statics> "ztest_mem_partition")
  endif()
endif()
