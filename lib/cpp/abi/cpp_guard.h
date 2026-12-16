/*
 * Copyright (c) 2026 Google LLC
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ZEPHYR_LIB_CPP_ABI_CPP_GUARD_H_
#define ZEPHYR_LIB_CPP_ABI_CPP_GUARD_H_

#include <stdbool.h>

#include <zephyr/toolchain.h>

#ifdef __cplusplus
extern "C" {
#endif

__syscall int z_cpp_guard_acquire(void *guard_object);
__syscall void z_cpp_guard_finish(void *guard_object, bool complete);

#ifdef __cplusplus
}
#endif

#include <zephyr/syscalls/cpp_guard.h>

#endif /* ZEPHYR_LIB_CPP_ABI_CPP_GUARD_H_ */
