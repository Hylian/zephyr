/*
 * Copyright (c) 2026 Google LLC
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef TESTS_LIB_CPP_THREADSAFE_STATICS_USER_STATICS_H_
#define TESTS_LIB_CPP_THREADSAFE_STATICS_USER_STATICS_H_

#include <stddef.h>
#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>

uint32_t user_static_lazy_get(uint32_t *ctor_count_out);
uint32_t user_static_nested_get(uint32_t *outer_count_out, uint32_t *inner_count_out);

#if defined(CONFIG_MULTITHREADING) && defined(CONFIG_CPP_THREADSAFE_STATICS)
uint32_t user_static_contended_get(struct k_sem *ctor_entered, const void **addr_out,
				   atomic_val_t *ctor_count_out);
int user_static_abort_and_retry_check(void);
void user_trigger_ro_guard_acquire(void);
void user_trigger_ro_guard_release(void);
void user_trigger_ro_guard_abort(void);
void user_trigger_null_guard_release(void);
size_t user_guard_min_align(void);
void user_trigger_unaligned_guard_acquire(void);
void user_trigger_unaligned_guard_finish(void);
void user_trigger_unaligned2_guard_acquire(void);
void user_trigger_unaligned2_guard_finish(void);
void user_trigger_unaligned4_guard_acquire(void);
void user_trigger_unaligned4_guard_finish(void);
#if defined(__ARM_EABI__) || (UINTPTR_MAX <= UINT32_MAX)
uint32_t user_trigger_recursive_init(void);
void user_trigger_direct_recursive_syscall(void);
#endif
#endif

#endif /* TESTS_LIB_CPP_THREADSAFE_STATICS_USER_STATICS_H_ */
