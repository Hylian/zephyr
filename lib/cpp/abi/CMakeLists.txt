# SPDX-License-Identifier: Apache-2.0

zephyr_sources_ifdef(CONFIG_STATIC_INIT_GNU
  cpp_dtors.c
)
zephyr_sources_ifdef(CONFIG_ATOMIC_OPERATIONS_C
  cpp_atomics.c
)
zephyr_sources_ifdef(CONFIG_CPP_THREADSAFE_STATICS
  cpp_guard.c
)
if(CONFIG_CPP_THREADSAFE_STATICS AND CONFIG_MULTITHREADING)
  zephyr_syscall_header(cpp_guard.h)
endif()
