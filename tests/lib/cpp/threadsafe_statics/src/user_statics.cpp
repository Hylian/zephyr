/*
 * Copyright (c) 2026 Google LLC
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stddef.h>
#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>

#if defined(CONFIG_MULTITHREADING) && defined(CONFIG_CPP_THREADSAFE_STATICS)
#include <zephyr/syscalls/cpp_guard.h>
#endif

#include "user_statics.h"

/*
 * Compiled into a library placed in ztest_mem_partition so user-mode threads
 * have write access to both the function-local statics and their compiler-
 * generated C++ ABI guard variables.
 */

struct UserLazyObj {
	uint32_t value;

	explicit UserLazyObj(uint32_t *ctor_count) : value(0U)
	{
		*ctor_count += 1U;
		value = 0x13572468U;
	}
};

struct UserInnerObj {
	uint32_t value;

	explicit UserInnerObj(uint32_t *ctor_count) : value(0U)
	{
		*ctor_count += 1U;
		value = 0x100U;
	}
};

struct UserOuterObj {
	uint32_t value;

	UserOuterObj(uint32_t *outer_count, uint32_t *inner_count) : value(0U)
	{
		*outer_count += 1U;
		static UserInnerObj inner(inner_count);

		value = inner.value + 0x23U;
	}
};

static uint32_t user_lazy_ctors;
static uint32_t user_outer_ctors;
static uint32_t user_inner_ctors;

uint32_t user_static_lazy_get(uint32_t *ctor_count_out)
{
	static UserLazyObj obj(&user_lazy_ctors);

	*ctor_count_out = user_lazy_ctors;
	return obj.value;
}

uint32_t user_static_nested_get(uint32_t *outer_count_out, uint32_t *inner_count_out)
{
	static UserOuterObj obj(&user_outer_ctors, &user_inner_ctors);

	*outer_count_out = user_outer_ctors;
	*inner_count_out = user_inner_ctors;
	return obj.value;
}

#if defined(CONFIG_MULTITHREADING) && defined(CONFIG_CPP_THREADSAFE_STATICS)
#if defined(__ARM_EABI__)
typedef int test_cxa_guard_t;
#else
typedef long long test_cxa_guard_t;
#endif

extern "C" {
int __cxa_guard_acquire(test_cxa_guard_t *guard_object);
void __cxa_guard_release(test_cxa_guard_t *guard_object);
void __cxa_guard_abort(test_cxa_guard_t *guard_object);
}

struct UserContendedObj {
	uint32_t value;

	UserContendedObj(struct k_sem *ctor_entered, atomic_t *ctor_count) : value(0U)
	{
		atomic_inc(ctor_count);
		k_sem_give(ctor_entered);
		k_sleep(K_MSEC(20));
		value = 0xCAFEBABEU;
	}
};

static atomic_t user_contended_ctors = ATOMIC_INIT(0);

uint32_t user_static_contended_get(struct k_sem *ctor_entered, const void **addr_out,
				   atomic_val_t *ctor_count_out)
{
	static UserContendedObj obj(ctor_entered, &user_contended_ctors);

	*addr_out = &obj;
	*ctor_count_out = atomic_get(&user_contended_ctors);
	return obj.value;
}

static test_cxa_guard_t user_abort_retry_guard;

struct alignas(16) MinAlignedUserGuard {
	uint32_t pad;
	test_cxa_guard_t guard;
};

static MinAlignedUserGuard user_min_aligned_guard;

int user_static_abort_and_retry_check(void)
{
	if (__cxa_guard_acquire(&user_abort_retry_guard) != 1) {
		return -1;
	}

	__cxa_guard_abort(&user_abort_retry_guard);

	if (__cxa_guard_acquire(&user_abort_retry_guard) != 1) {
		return -2;
	}

	__cxa_guard_release(&user_abort_retry_guard);

	if (__cxa_guard_acquire(&user_abort_retry_guard) != 0) {
		return -3;
	}

	if (__cxa_guard_acquire(&user_min_aligned_guard.guard) != 1) {
		return -4;
	}

	__cxa_guard_release(&user_min_aligned_guard.guard);

	if (__cxa_guard_acquire(&user_min_aligned_guard.guard) != 0) {
		return -5;
	}

	return 0;
}

/* Kept const so the linker places it in .rodata outside writable partitions. */
static const test_cxa_guard_t user_ro_guard = 0;

void user_trigger_ro_guard_acquire(void)
{
	uintptr_t ro_addr = (uintptr_t)&user_ro_guard;

	(void)__cxa_guard_acquire((test_cxa_guard_t *)ro_addr);
}

void user_trigger_ro_guard_release(void)
{
	uintptr_t ro_addr = (uintptr_t)&user_ro_guard;

	__cxa_guard_release((test_cxa_guard_t *)ro_addr);
}

void user_trigger_ro_guard_abort(void)
{
	uintptr_t ro_addr = (uintptr_t)&user_ro_guard;

	__cxa_guard_abort((test_cxa_guard_t *)ro_addr);
}

void user_trigger_null_guard_release(void)
{
	__cxa_guard_release(nullptr);
}

/*
 * Writable buffer in ztest_mem_partition; offsets 1, 2, and (when alignof > 4)
 * 4 fail alignment only.
 */
alignas(test_cxa_guard_t) static uint8_t user_unaligned_buf[sizeof(test_cxa_guard_t) * 2U];

size_t user_guard_min_align(void)
{
	return alignof(test_cxa_guard_t);
}

void user_trigger_unaligned_guard_acquire(void)
{
	(void)z_cpp_guard_acquire(&user_unaligned_buf[1]);
}

void user_trigger_unaligned_guard_finish(void)
{
	z_cpp_guard_finish(&user_unaligned_buf[1], true);
}

void user_trigger_unaligned2_guard_acquire(void)
{
	(void)z_cpp_guard_acquire(&user_unaligned_buf[2]);
}

void user_trigger_unaligned2_guard_finish(void)
{
	z_cpp_guard_finish(&user_unaligned_buf[2], true);
}

void user_trigger_unaligned4_guard_acquire(void)
{
	(void)z_cpp_guard_acquire(&user_unaligned_buf[4]);
}

void user_trigger_unaligned4_guard_finish(void)
{
	z_cpp_guard_finish(&user_unaligned_buf[4], true);
}

#if defined(__ARM_EABI__) || (UINTPTR_MAX <= UINT32_MAX)
static uint32_t user_recursive_entries;

struct UserRecursiveObj {
	uint32_t value;

	UserRecursiveObj() : value(0U)
	{
		user_recursive_entries += 1U;
		if (user_recursive_entries < 4U) {
			value = user_trigger_recursive_init();
		}
	}
};

uint32_t user_trigger_recursive_init(void)
{
	static UserRecursiveObj instance;

	return instance.value;
}

static test_cxa_guard_t user_direct_recursive_guard;

void user_trigger_direct_recursive_syscall(void)
{
	if (z_cpp_guard_acquire(&user_direct_recursive_guard) == 1) {
		(void)z_cpp_guard_acquire(&user_direct_recursive_guard);
	}
}
#endif
#endif
