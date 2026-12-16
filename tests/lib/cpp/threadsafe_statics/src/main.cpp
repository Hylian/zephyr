/*
 * Copyright (c) 2026 Google LLC
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/init.h>
#if defined(CONFIG_IRQ_OFFLOAD)
#include <zephyr/irq_offload.h>
#endif
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/ztest.h>
#include <zephyr/ztest_error_hook.h>

#if defined(CONFIG_USERSPACE)
#include "user_statics.h"
#endif

#if defined(CONFIG_CPP_EXCEPTIONS) && defined(CONFIG_64BIT)
#define WORKER_STACK_SIZE (8192U + CONFIG_TEST_EXTRA_STACK_SIZE)
#elif defined(CONFIG_CPP_EXCEPTIONS)
#define WORKER_STACK_SIZE (4096U + CONFIG_TEST_EXTRA_STACK_SIZE)
#else
#define WORKER_STACK_SIZE (2048U + CONFIG_TEST_EXTRA_STACK_SIZE)
#endif

#if defined(CONFIG_CPP_THREADSAFE_STATICS)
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

static int run_direct_abort_and_retry(test_cxa_guard_t *guard)
{
	if (__cxa_guard_acquire(guard) != 1) {
		return -1;
	}

	__cxa_guard_abort(guard);

	if (__cxa_guard_acquire(guard) != 1) {
		return -2;
	}

	__cxa_guard_release(guard);

	if (__cxa_guard_acquire(guard) != 0) {
		return -3;
	}

	return 0;
}

static test_cxa_guard_t early_abort_retry_guard;
static int early_abort_retry_rc = -99;
static test_cxa_guard_t pre_kernel_abort_retry_guard;
static int pre_kernel_abort_retry_rc = -99;
#endif /* CONFIG_CPP_THREADSAFE_STATICS */

/* --- Pre-kernel initialization (EARLY and PRE_KERNEL_2 paths) --- */

static uint32_t early_ctor_count;
static uint32_t early_first_value;
static uint32_t early_second_value;
static bool early_same_addr;
static bool early_was_pre_kernel;

struct EarlyObj {
	uint32_t value;

	EarlyObj() : value(0U)
	{
		early_ctor_count += 1U;
		value = 0x4541524CU;
	}
};

static const EarlyObj &get_early_obj(void)
{
	static EarlyObj instance;

	return instance;
}

static int early_static_init(void)
{
	early_was_pre_kernel = k_is_pre_kernel();

	const EarlyObj &first = get_early_obj();
	const EarlyObj &second = get_early_obj();

	early_first_value = first.value;
	early_second_value = second.value;
	early_same_addr = (&first == &second);
#if defined(CONFIG_CPP_THREADSAFE_STATICS)
	early_abort_retry_rc = run_direct_abort_and_retry(&early_abort_retry_guard);
#endif

	return 0;
}

SYS_INIT(early_static_init, EARLY, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT);

static uint32_t pre_kernel_ctor_count;
static uint32_t pre_kernel_first_value;
static uint32_t pre_kernel_second_value;
static bool pre_kernel_same_addr;
static bool pre_kernel_was_pre_kernel;

struct PreKernelObj {
	uint32_t value;

	PreKernelObj() : value(0U)
	{
		pre_kernel_ctor_count += 1U;
		value = 0x5052454BU;
	}
};

static const PreKernelObj &get_pre_kernel_obj(void)
{
	static PreKernelObj instance;

	return instance;
}

static int pre_kernel_static_init(void)
{
	pre_kernel_was_pre_kernel = k_is_pre_kernel();

	const PreKernelObj &first = get_pre_kernel_obj();
	const PreKernelObj &second = get_pre_kernel_obj();

	pre_kernel_first_value = first.value;
	pre_kernel_second_value = second.value;
	pre_kernel_same_addr = (&first == &second);
#if defined(CONFIG_CPP_THREADSAFE_STATICS)
	pre_kernel_abort_retry_rc = run_direct_abort_and_retry(&pre_kernel_abort_retry_guard);
#endif

	return 0;
}

SYS_INIT(pre_kernel_static_init, PRE_KERNEL_2, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT);

ZTEST(cpp_threadsafe_statics, test_pre_kernel_init)
{
	zassert_true(early_was_pre_kernel, "EARLY SYS_INIT did not run pre-kernel");
	zassert_equal(early_ctor_count, 1U, "EARLY ctor did not run once");
	zassert_equal(early_first_value, 0x4541524CU, "EARLY first value mismatch");
	zassert_equal(early_second_value, 0x4541524CU, "EARLY second value mismatch");
	zassert_true(early_same_addr, "EARLY static address changed");
#if defined(CONFIG_CPP_THREADSAFE_STATICS)
	zassert_equal(early_abort_retry_rc, 0, "EARLY direct guard abort-and-retry failed");
#endif

	const EarlyObj &post_early = get_early_obj();

	zassert_equal(early_ctor_count, 1U, "EARLY static re-constructed post-kernel");
	zassert_equal(post_early.value, 0x4541524CU, "post-kernel read of EARLY static mismatch");

	zassert_true(pre_kernel_was_pre_kernel, "SYS_INIT did not run pre-kernel");
	zassert_equal(pre_kernel_ctor_count, 1U, "pre-kernel ctor did not run once");
	zassert_equal(pre_kernel_first_value, 0x5052454BU, "pre-kernel first value mismatch");
	zassert_equal(pre_kernel_second_value, 0x5052454BU, "pre-kernel second value mismatch");
	zassert_true(pre_kernel_same_addr, "pre-kernel static address changed");
#if defined(CONFIG_CPP_THREADSAFE_STATICS)
	zassert_equal(pre_kernel_abort_retry_rc, 0,
		      "pre-kernel direct guard abort-and-retry failed");
#endif

	const PreKernelObj &post = get_pre_kernel_obj();

	zassert_equal(pre_kernel_ctor_count, 1U, "pre-kernel static re-constructed post-kernel");
	zassert_equal(post.value, 0x5052454BU, "post-kernel read of pre-kernel static mismatch");
}

/* --- Direct ABI abort-and-retry (covers single-threaded and MT paths) --- */

#if defined(CONFIG_CPP_THREADSAFE_STATICS)
static test_cxa_guard_t direct_abort_retry_guard;

ZTEST(cpp_threadsafe_statics, test_direct_guard_abort_and_retry)
{
	zassert_equal(run_direct_abort_and_retry(&direct_abort_retry_guard), 0,
		      "direct guard abort-and-retry sequence failed");
}
#else
ZTEST(cpp_threadsafe_statics, test_direct_guard_abort_and_retry)
{
	ztest_test_skip();
}
#endif /* CONFIG_CPP_THREADSAFE_STATICS */

/* --- Basic lazy once-only initialization --- */

static uint32_t lazy_ctor_count;
static bool lazy_test_ran;

struct LazyObj {
	uint32_t value;

	LazyObj() : value(0U)
	{
		lazy_ctor_count += 1U;
		value = 0x12345678U;
	}
};

static const LazyObj &get_lazy_obj(void)
{
	static LazyObj instance;

	return instance;
}

ZTEST(cpp_threadsafe_statics, test_lazy_once_only)
{
	if (!lazy_test_ran) {
		zassert_equal(lazy_ctor_count, 0U, "local static constructed before first call");
		lazy_test_ran = true;
	}

	const LazyObj &first = get_lazy_obj();

	zassert_equal(lazy_ctor_count, 1U, "constructor did not run once");
	zassert_equal(first.value, 0x12345678U, "unexpected initialized value");

	const LazyObj &second = get_lazy_obj();

	zassert_equal(lazy_ctor_count, 1U, "constructor ran more than once");
	zassert_equal(&first, &second, "local static address changed");
}

/* --- Nested static A -> static B initialization --- */

static uint32_t nested_a_ctors;
static uint32_t nested_b_ctors;

struct NestedB {
	uint32_t value;

	NestedB() : value(0U)
	{
		nested_b_ctors += 1U;
#ifdef CONFIG_MULTITHREADING
		k_sleep(K_MSEC(10));
#endif
		value = 0x2000U;
	}
};

static const NestedB &get_nested_b(void)
{
	static NestedB instance;

	return instance;
}

struct NestedA {
	uint32_t value;

	NestedA() : value(0U)
	{
		nested_a_ctors += 1U;
		value = get_nested_b().value + 0x42U;
	}
};

static const NestedA &get_nested_a(void)
{
	static NestedA instance;

	return instance;
}

ZTEST(cpp_threadsafe_statics, test_nested_init)
{
	const NestedA &a = get_nested_a();

	zassert_equal(nested_a_ctors, 1U, "outer static ctor count mismatch");
	zassert_equal(nested_b_ctors, 1U, "inner static ctor count mismatch");
	zassert_equal(a.value, 0x2042U, "nested static value mismatch");
}

/* --- ISR read of an already-initialized local static --- */

#if defined(CONFIG_IRQ_OFFLOAD)

static volatile uint32_t isr_read_seed = 0x49535200U;
static uint32_t isr_read_ctor_count;
static bool isr_read_ran_in_isr;
static uint32_t isr_read_value;
static const void *isr_read_ptr;
#if defined(CONFIG_CPP_THREADSAFE_STATICS)
static test_cxa_guard_t isr_completed_guard;
static int isr_completed_acquire_rc = -1;
#endif

struct IsrReadObj {
	uint32_t value;

	IsrReadObj() : value(0U)
	{
		isr_read_ctor_count += 1U;
		value = isr_read_seed + 0x55U;
	}
};

static const IsrReadObj &get_isr_read_obj(void)
{
	static IsrReadObj instance;

	return instance;
}

static void isr_read_offload(const void *arg)
{
	ARG_UNUSED(arg);

	isr_read_ran_in_isr = k_is_in_isr();
	const IsrReadObj &obj = get_isr_read_obj();

	isr_read_value = obj.value;
	isr_read_ptr = &obj;
#if defined(CONFIG_CPP_THREADSAFE_STATICS)
	isr_completed_acquire_rc = __cxa_guard_acquire(&isr_completed_guard);
#endif
}

ZTEST(cpp_threadsafe_statics, test_isr_read_initialized)
{
	const IsrReadObj &obj = get_isr_read_obj();

	zassert_equal(isr_read_ctor_count, 1U, "ISR read test ctor did not run once");
	zassert_equal(obj.value, 0x49535255U, "ISR read test initial value mismatch");

#if defined(CONFIG_CPP_THREADSAFE_STATICS)
	zassert_equal(__cxa_guard_acquire(&isr_completed_guard), 1,
		      "failed to claim guard before ISR fast-path check");
	__cxa_guard_release(&isr_completed_guard);
#endif

	irq_offload(isr_read_offload, NULL);

	zassert_true(isr_read_ran_in_isr, "irq_offload callback did not run in ISR");
	zassert_equal(isr_read_value, 0x49535255U, "ISR read observed wrong value");
	zassert_equal(isr_read_ptr, &obj, "ISR read observed different object address");
	zassert_equal(isr_read_ctor_count, 1U, "ISR read re-constructed local static");
#if defined(CONFIG_CPP_THREADSAFE_STATICS)
	zassert_equal(isr_completed_acquire_rc, 0,
		      "completed guard __cxa_guard_acquire failed in ISR");
#endif
}

#else

ZTEST(cpp_threadsafe_statics, test_isr_read_initialized)
{
	ztest_test_skip();
}

#endif /* CONFIG_IRQ_OFFLOAD */

/* --- Shared worker pool & suite cleanup hook --- */

#if defined(CONFIG_MULTITHREADING) && defined(CONFIG_CPP_THREADSAFE_STATICS)

static K_THREAD_STACK_DEFINE(worker_stack_1, WORKER_STACK_SIZE);
static K_THREAD_STACK_DEFINE(worker_stack_2, WORKER_STACK_SIZE);
static K_THREAD_STACK_DEFINE(worker_stack_3, WORKER_STACK_SIZE);
static struct k_thread worker_thread_1;
static struct k_thread worker_thread_2;
static struct k_thread worker_thread_3;
static k_tid_t active_workers[3];

static void track_worker(size_t slot, k_tid_t tid)
{
	active_workers[slot] = tid;
}

static void join_tracked_worker(size_t slot, const char *msg)
{
	k_tid_t tid = active_workers[slot];

	if (tid != NULL) {
		int ret = k_thread_join(tid, K_SECONDS(5));

		zassert_equal(ret, 0, "%s", msg);
		active_workers[slot] = NULL;
	}
}

static void suite_after(void *fixture)
{
	ARG_UNUSED(fixture);

	for (size_t i = 0U; i < ARRAY_SIZE(active_workers); i++) {
		if (active_workers[i] != NULL) {
			k_thread_abort(active_workers[i]);
			(void)k_thread_join(active_workers[i], K_SECONDS(5));
			active_workers[i] = NULL;
		}
	}
}

/* --- Multi-threaded contention & concurrent nested/independent init --- */

static K_SEM_DEFINE(contend_ctor_entered_t2, 0, 1);
static K_SEM_DEFINE(contend_ctor_entered_t3, 0, 1);
static K_SEM_DEFINE(contend_t1_done, 0, 1);
static K_SEM_DEFINE(contend_t2_done, 0, 1);
static K_SEM_DEFINE(contend_t3_done, 0, 1);
static atomic_t contend_ctor_calls = ATOMIC_INIT(0);

struct ContendedObj {
	uint32_t value;

	ContendedObj() : value(0U)
	{
		atomic_inc(&contend_ctor_calls);
		k_sem_give(&contend_ctor_entered_t2);
		k_sem_give(&contend_ctor_entered_t3);
		k_sleep(K_MSEC(20));
		value = 0x5A5AA5A5U;
	}
};

static const ContendedObj &get_contended_obj(void)
{
	static ContendedObj instance;

	return instance;
}

struct ContendResult {
	uint32_t value;
	const ContendedObj *ptr;
};

static ContendResult contend_res_1;
static ContendResult contend_res_2;
static ContendResult contend_res_3;

static void contend_t1_entry(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	const ContendedObj &obj = get_contended_obj();

	contend_res_1.value = obj.value;
	contend_res_1.ptr = &obj;
	k_sem_give(&contend_t1_done);
}

static void contend_t2_entry(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	(void)k_sem_take(&contend_ctor_entered_t2, K_FOREVER);
	const ContendedObj &obj = get_contended_obj();

	contend_res_2.value = obj.value;
	contend_res_2.ptr = &obj;
	k_sem_give(&contend_t2_done);
}

static void contend_t3_entry(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	(void)k_sem_take(&contend_ctor_entered_t3, K_FOREVER);
	const ContendedObj &obj = get_contended_obj();

	contend_res_3.value = obj.value;
	contend_res_3.ptr = &obj;
	k_sem_give(&contend_t3_done);
}

ZTEST(cpp_threadsafe_statics, test_concurrent_init)
{
	track_worker(0U, k_thread_create(&worker_thread_1, worker_stack_1,
					 K_THREAD_STACK_SIZEOF(worker_stack_1), contend_t1_entry,
					 NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT));
	track_worker(1U, k_thread_create(&worker_thread_2, worker_stack_2,
					 K_THREAD_STACK_SIZEOF(worker_stack_2), contend_t2_entry,
					 NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT));
	track_worker(2U, k_thread_create(&worker_thread_3, worker_stack_3,
					 K_THREAD_STACK_SIZEOF(worker_stack_3), contend_t3_entry,
					 NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT));

	zassert_equal(k_sem_take(&contend_t1_done, K_SECONDS(5)), 0, "t1 timed out");
	zassert_equal(k_sem_take(&contend_t2_done, K_SECONDS(5)), 0, "t2 timed out");
	zassert_equal(k_sem_take(&contend_t3_done, K_SECONDS(5)), 0, "t3 timed out");
	join_tracked_worker(0U, "t1 join failed");
	join_tracked_worker(1U, "t2 join failed");
	join_tracked_worker(2U, "t3 join failed");

	zassert_equal(atomic_get(&contend_ctor_calls), 1,
		      "contended constructor ran more than once");
	zassert_equal(contend_res_1.value, 0x5A5AA5A5U, "t1 observed partial object");
	zassert_equal(contend_res_2.value, 0x5A5AA5A5U, "t2 observed partial object");
	zassert_equal(contend_res_3.value, 0x5A5AA5A5U, "t3 observed partial object");
	zassert_equal(contend_res_1.ptr, contend_res_2.ptr, "t1/t2 pointer mismatch");
	zassert_equal(contend_res_1.ptr, contend_res_3.ptr, "t1/t3 pointer mismatch");
}

static K_SEM_DEFINE(outer_entered_t2, 0, 1);
static K_SEM_DEFINE(outer_entered_t3, 0, 1);
static K_SEM_DEFINE(nested_t1_done, 0, 1);
static K_SEM_DEFINE(nested_t2_done, 0, 1);
static K_SEM_DEFINE(nested_t3_done, 0, 1);
static atomic_t mt_outer_ctors = ATOMIC_INIT(0);
static atomic_t mt_inner_ctors = ATOMIC_INIT(0);
static atomic_t mt_indep_ctors = ATOMIC_INIT(0);

struct MtInner {
	uint32_t value;

	MtInner() : value(0U)
	{
		atomic_inc(&mt_inner_ctors);
		k_sleep(K_MSEC(10));
		value = 0x300U;
	}
};

static const MtInner &get_mt_inner(void)
{
	static MtInner instance;

	return instance;
}

struct MtOuter {
	uint32_t value;

	MtOuter() : value(0U)
	{
		atomic_inc(&mt_outer_ctors);
		k_sem_give(&outer_entered_t2);
		k_sem_give(&outer_entered_t3);
		k_sleep(K_MSEC(10));
		value = get_mt_inner().value + 0x77U;
	}
};

static const MtOuter &get_mt_outer(void)
{
	static MtOuter instance;

	return instance;
}

struct MtIndependent {
	uint32_t value;

	MtIndependent() : value(0U)
	{
		atomic_inc(&mt_indep_ctors);
		value = 0x999U;
	}
};

static const MtIndependent &get_mt_independent(void)
{
	static MtIndependent instance;

	return instance;
}

static uint32_t mt_outer_v1;
static uint32_t mt_outer_v2;
static uint32_t mt_indep_v3;

static void nested_t1_entry(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	mt_outer_v1 = get_mt_outer().value;
	k_sem_give(&nested_t1_done);
}

static void nested_t2_entry(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	(void)k_sem_take(&outer_entered_t2, K_FOREVER);
	mt_outer_v2 = get_mt_outer().value;
	k_sem_give(&nested_t2_done);
}

static void nested_t3_entry(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	(void)k_sem_take(&outer_entered_t3, K_FOREVER);
	mt_indep_v3 = get_mt_independent().value;
	k_sem_give(&nested_t3_done);
}

ZTEST(cpp_threadsafe_statics, test_concurrent_nested_and_independent)
{
	track_worker(0U, k_thread_create(&worker_thread_1, worker_stack_1,
					 K_THREAD_STACK_SIZEOF(worker_stack_1), nested_t1_entry,
					 NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT));
	track_worker(1U, k_thread_create(&worker_thread_2, worker_stack_2,
					 K_THREAD_STACK_SIZEOF(worker_stack_2), nested_t2_entry,
					 NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT));
	track_worker(2U, k_thread_create(&worker_thread_3, worker_stack_3,
					 K_THREAD_STACK_SIZEOF(worker_stack_3), nested_t3_entry,
					 NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT));

	zassert_equal(k_sem_take(&nested_t1_done, K_SECONDS(5)), 0, "t1 timed out");
	zassert_equal(k_sem_take(&nested_t2_done, K_SECONDS(5)), 0, "t2 timed out");
	zassert_equal(k_sem_take(&nested_t3_done, K_SECONDS(5)), 0, "t3 timed out");
	join_tracked_worker(0U, "t1 join failed");
	join_tracked_worker(1U, "t2 join failed");
	join_tracked_worker(2U, "t3 join failed");

	zassert_equal(atomic_get(&mt_outer_ctors), 1, "outer ctor count mismatch");
	zassert_equal(atomic_get(&mt_inner_ctors), 1, "inner ctor count mismatch");
	zassert_equal(atomic_get(&mt_indep_ctors), 1, "independent ctor count mismatch");
	zassert_equal(mt_outer_v1, 0x377U, "t1 outer value mismatch");
	zassert_equal(mt_outer_v2, 0x377U, "t2 outer value mismatch");
	zassert_equal(mt_indep_v3, 0x999U, "t3 independent value mismatch");
}

#else

static void suite_after(void *fixture)
{
	ARG_UNUSED(fixture);
}

ZTEST(cpp_threadsafe_statics, test_concurrent_init)
{
	ztest_test_skip();
}

ZTEST(cpp_threadsafe_statics, test_concurrent_nested_and_independent)
{
	ztest_test_skip();
}

#endif /* CONFIG_MULTITHREADING && CONFIG_CPP_THREADSAFE_STATICS */

/* --- Exception abort and retry (__cxa_guard_abort) --- */

#if defined(CONFIG_CPP_EXCEPTIONS) && !defined(CONFIG_BOARD_M2GL025_MIV)

static uint32_t st_throw_attempts;

struct ThrowOnceObj {
	uint32_t value;

	ThrowOnceObj() : value(0U)
	{
		st_throw_attempts += 1U;
		if (st_throw_attempts == 1U) {
			throw 123;
		}
		value = 777U;
	}
};

static const ThrowOnceObj &get_throw_once(void)
{
	static ThrowOnceObj instance;

	return instance;
}

#if defined(CONFIG_MULTITHREADING) && defined(CONFIG_CPP_THREADSAFE_STATICS)
static K_SEM_DEFINE(throw_ctor_entered_t2, 0, 1);
static K_SEM_DEFINE(throw_ctor_entered_t3, 0, 1);
static K_SEM_DEFINE(throw_t1_done, 0, 1);
static K_SEM_DEFINE(throw_t2_done, 0, 1);
static K_SEM_DEFINE(throw_t3_done, 0, 1);
static atomic_t mt_throw_attempts = ATOMIC_INIT(0);
static int mt_throw_caught;
static uint32_t mt_throw_v2;
static uint32_t mt_throw_v3;

struct MtThrowOnceObj {
	uint32_t value;

	MtThrowOnceObj() : value(0U)
	{
		atomic_val_t attempt = atomic_inc(&mt_throw_attempts) + 1;

		if (attempt == 1) {
			k_sem_give(&throw_ctor_entered_t2);
			k_sem_give(&throw_ctor_entered_t3);
			k_sleep(K_MSEC(20));
			throw 99;
		}
		k_sleep(K_MSEC(10));
		value = 888U;
	}
};

static const MtThrowOnceObj &get_mt_throw_once(void)
{
	static MtThrowOnceObj instance;

	return instance;
}

static void throw_t1_entry(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	try {
		(void)get_mt_throw_once();
	} catch (int err) {
		mt_throw_caught = err;
	}
	k_sem_give(&throw_t1_done);
}

static void throw_t2_entry(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	(void)k_sem_take(&throw_ctor_entered_t2, K_FOREVER);
	mt_throw_v2 = get_mt_throw_once().value;
	k_sem_give(&throw_t2_done);
}

static void throw_t3_entry(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	(void)k_sem_take(&throw_ctor_entered_t3, K_FOREVER);
	mt_throw_v3 = get_mt_throw_once().value;
	k_sem_give(&throw_t3_done);
}
#endif /* CONFIG_MULTITHREADING && CONFIG_CPP_THREADSAFE_STATICS */

ZTEST(cpp_threadsafe_statics, test_exception_abort_and_retry)
{
	int caught = 0;

	try {
		(void)get_throw_once();
	} catch (int err) {
		caught = err;
	}

	zassert_equal(caught, 123, "expected first init to throw 123");
	zassert_equal(st_throw_attempts, 1U, "unexpected first attempt count");

	const ThrowOnceObj &obj = get_throw_once();

	zassert_equal(st_throw_attempts, 2U, "guard was not reset after exception");
	zassert_equal(obj.value, 777U, "retry init produced wrong value");

	const ThrowOnceObj &cached = get_throw_once();

	zassert_equal(st_throw_attempts, 2U, "ctor re-ran after successful retry");
	zassert_equal(&obj, &cached, "cached static address mismatch");

#if defined(CONFIG_MULTITHREADING) && defined(CONFIG_CPP_THREADSAFE_STATICS)
	track_worker(0U, k_thread_create(&worker_thread_1, worker_stack_1,
					 K_THREAD_STACK_SIZEOF(worker_stack_1), throw_t1_entry,
					 NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT));
	track_worker(1U, k_thread_create(&worker_thread_2, worker_stack_2,
					 K_THREAD_STACK_SIZEOF(worker_stack_2), throw_t2_entry,
					 NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT));
	track_worker(2U, k_thread_create(&worker_thread_3, worker_stack_3,
					 K_THREAD_STACK_SIZEOF(worker_stack_3), throw_t3_entry,
					 NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT));

	zassert_equal(k_sem_take(&throw_t1_done, K_SECONDS(5)), 0, "t1 timed out");
	zassert_equal(k_sem_take(&throw_t2_done, K_SECONDS(5)), 0, "t2 timed out");
	zassert_equal(k_sem_take(&throw_t3_done, K_SECONDS(5)), 0, "t3 timed out");
	join_tracked_worker(0U, "t1 join failed");
	join_tracked_worker(1U, "t2 join failed");
	join_tracked_worker(2U, "t3 join failed");

	zassert_equal(mt_throw_caught, 99, "t1 did not catch expected exception");
	zassert_equal(mt_throw_v2, 888U, "t2 did not observe initialized value after abort");
	zassert_equal(mt_throw_v3, 888U, "t3 did not observe initialized value after abort");
	zassert_equal(atomic_get(&mt_throw_attempts), 2,
		      "unexpected multi-threaded throw/retry attempt count");
#endif
}

#else

ZTEST(cpp_threadsafe_statics, test_exception_abort_and_retry)
{
	ztest_test_skip();
}

#endif /* CONFIG_CPP_EXCEPTIONS */

/* --- Shared fatal error hook for negative tests --- */

#if defined(CONFIG_ZTEST_FATAL_HOOK)

static atomic_t fatal_fault_count = ATOMIC_INIT(0);
static atomic_t last_fatal_reason = ATOMIC_INIT(-1);

extern "C" void ztest_post_fatal_error_hook(unsigned int reason, const struct arch_esf *pEsf)
{
	ARG_UNUSED(pEsf);

	atomic_set(&last_fatal_reason, (atomic_val_t)reason);
	atomic_inc(&fatal_fault_count);
}

#endif /* CONFIG_ZTEST_FATAL_HOOK */

/* --- Same-thread recursive initialization fault detection --- */

#if defined(CONFIG_ZTEST_FATAL_HOOK) && defined(CONFIG_MULTITHREADING) &&                          \
	defined(CONFIG_CPP_THREADSAFE_STATICS) &&                                                  \
	(defined(__ARM_EABI__) || (UINTPTR_MAX <= UINT32_MAX))

static K_SEM_DEFINE(recursive_ctor_entered, 0, 1);
static uint32_t post_recursive_ctors;

static uint32_t get_recursive_val(void);

struct RecursiveObj {
	uint32_t value;

	RecursiveObj() : value(0U)
	{
		k_sem_give(&recursive_ctor_entered);
		k_sleep(K_MSEC(10));
		value = get_recursive_val();
	}
};

static uint32_t get_recursive_val(void)
{
	static RecursiveObj instance;

	return instance.value;
}

struct PostRecursiveObj {
	uint32_t value;

	PostRecursiveObj() : value(0U)
	{
		post_recursive_ctors += 1U;
		value = 0x600DU;
	}
};

static uint32_t get_post_recursive_val(void)
{
	static PostRecursiveObj instance;

	return instance.value;
}

static void recursive_worker_entry(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	ztest_set_fault_valid(true);
	(void)get_recursive_val();
	ztest_set_fault_valid(false);
}

static void recursive_waiter_entry(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	(void)k_sem_take(&recursive_ctor_entered, K_FOREVER);
	(void)get_recursive_val();
}

ZTEST(cpp_threadsafe_statics, test_recursive_init_fatal)
{
	atomic_val_t faults_before = atomic_get(&fatal_fault_count);

	track_worker(0U,
		     k_thread_create(&worker_thread_1, worker_stack_1,
				     K_THREAD_STACK_SIZEOF(worker_stack_1), recursive_worker_entry,
				     NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT));
	track_worker(1U,
		     k_thread_create(&worker_thread_2, worker_stack_2,
				     K_THREAD_STACK_SIZEOF(worker_stack_2), recursive_waiter_entry,
				     NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT));

	join_tracked_worker(0U, "recursive worker join failed");

	zassert_equal(atomic_get(&fatal_fault_count), faults_before + 1,
		      "recursive static init did not trigger fatal error");
	zassert_equal(atomic_get(&last_fatal_reason), K_ERR_KERNEL_PANIC,
		      "unexpected fatal reason for recursive static init");
	zassert_equal(get_post_recursive_val(), 0x600DU,
		      "guard mutex remained locked after recursive init fault");
	zassert_equal(post_recursive_ctors, 1U, "post-fault local static ctor did not run once");
}

#else

ZTEST(cpp_threadsafe_statics, test_recursive_init_fatal)
{
	ztest_test_skip();
}

#endif /* CONFIG_ZTEST_FATAL_HOOK && recursive init */

/* --- Userspace (ZTEST_USER and K_USER thread contention) --- */

#if defined(CONFIG_USERSPACE) && defined(CONFIG_MULTITHREADING) &&                                 \
	defined(CONFIG_CPP_THREADSAFE_STATICS)

ZTEST_USER(cpp_threadsafe_statics, test_userspace_lazy_and_nested)
{
	uint32_t lazy_count = 0U;
	uint32_t outer_count = 0U;
	uint32_t inner_count = 0U;

	zassert_true(k_is_user_context(), "expected user mode context");
	zassert_equal(user_static_lazy_get(&lazy_count), 0x13572468U,
		      "user lazy static value mismatch");
	zassert_equal(lazy_count, 1U, "user lazy static ctor count mismatch");
	zassert_equal(user_static_lazy_get(&lazy_count), 0x13572468U,
		      "user lazy static second call mismatch");
	zassert_equal(lazy_count, 1U, "user lazy static re-constructed");

	zassert_equal(user_static_nested_get(&outer_count, &inner_count), 0x123U,
		      "user nested static value mismatch");
	zassert_equal(outer_count, 1U, "user outer ctor count mismatch");
	zassert_equal(inner_count, 1U, "user inner ctor count mismatch");
	zassert_equal(user_static_abort_and_retry_check(), 0,
		      "user guard abort-and-retry sequence failed");
}

static K_SEM_DEFINE(user_ctor_entered, 0, 1);
static K_SEM_DEFINE(user_t1_done, 0, 1);
static K_SEM_DEFINE(user_t2_done, 0, 1);

static ZTEST_BMEM uint32_t user_v1;
static ZTEST_BMEM uint32_t user_v2;
static ZTEST_BMEM const void *user_ptr1;
static ZTEST_BMEM const void *user_ptr2;
static ZTEST_BMEM atomic_val_t user_ctors_1;
static ZTEST_BMEM atomic_val_t user_ctors_2;

static void user_contend_t1(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	user_v1 = user_static_contended_get(&user_ctor_entered, &user_ptr1, &user_ctors_1);
	k_sem_give(&user_t1_done);
}

static void user_contend_t2(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	(void)k_sem_take(&user_ctor_entered, K_FOREVER);
	user_v2 = user_static_contended_get(&user_ctor_entered, &user_ptr2, &user_ctors_2);
	k_sem_give(&user_t2_done);
}

ZTEST(cpp_threadsafe_statics, test_userspace_concurrent)
{
	k_tid_t tid1 = k_thread_create(&worker_thread_1, worker_stack_1,
				       K_THREAD_STACK_SIZEOF(worker_stack_1), user_contend_t1, NULL,
				       NULL, NULL, K_PRIO_PREEMPT(5), K_USER, K_FOREVER);
	k_tid_t tid2 = k_thread_create(&worker_thread_2, worker_stack_2,
				       K_THREAD_STACK_SIZEOF(worker_stack_2), user_contend_t2, NULL,
				       NULL, NULL, K_PRIO_PREEMPT(5), K_USER, K_FOREVER);

	track_worker(0U, tid1);
	track_worker(1U, tid2);
	k_thread_access_grant(tid1, &user_ctor_entered, &user_t1_done);
	k_thread_access_grant(tid2, &user_ctor_entered, &user_t2_done);
	k_thread_start(tid1);
	k_thread_start(tid2);

	zassert_equal(k_sem_take(&user_t1_done, K_SECONDS(5)), 0, "user t1 timed out");
	zassert_equal(k_sem_take(&user_t2_done, K_SECONDS(5)), 0, "user t2 timed out");
	join_tracked_worker(0U, "user t1 join failed");
	join_tracked_worker(1U, "user t2 join failed");

	zassert_equal(user_v1, 0xCAFEBABEU, "user t1 observed partial object");
	zassert_equal(user_v2, 0xCAFEBABEU, "user t2 observed partial object");
	zassert_equal(user_ptr1, user_ptr2, "user t1/t2 pointer mismatch");
	zassert_equal(user_ctors_1, 1, "user ctor ran more than once (t1)");
	zassert_equal(user_ctors_2, 1, "user ctor ran more than once (t2)");
}

#else

ZTEST(cpp_threadsafe_statics, test_userspace_lazy_and_nested)
{
	ztest_test_skip();
}

ZTEST(cpp_threadsafe_statics, test_userspace_concurrent)
{
	ztest_test_skip();
}

#endif /* CONFIG_USERSPACE && CONFIG_MULTITHREADING && CONFIG_CPP_THREADSAFE_STATICS */

/* --- Userspace fault isolation (syscall validation & kernel-private lock) --- */

#if defined(CONFIG_USERSPACE) && defined(CONFIG_MULTITHREADING) &&                                 \
	defined(CONFIG_CPP_THREADSAFE_STATICS) && defined(CONFIG_ZTEST_FATAL_HOOK)

static uint32_t post_user_fault_ctors;

template <uint32_t Tag> struct PostUserFaultObj {
	uint32_t value;

	PostUserFaultObj() : value(0U)
	{
		post_user_fault_ctors += 1U;
		value = Tag;
	}
};

template <uint32_t Tag> static uint32_t get_post_user_fault_val(void)
{
	static PostUserFaultObj<Tag> instance;

	return instance.value;
}

static void user_ro_guard_acquire_worker(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	ztest_set_fault_valid(true);
	user_trigger_ro_guard_acquire();
	ztest_set_fault_valid(false);
}

static void user_ro_guard_release_worker(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	ztest_set_fault_valid(true);
	user_trigger_ro_guard_release();
	ztest_set_fault_valid(false);
}

static void user_ro_guard_abort_worker(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	ztest_set_fault_valid(true);
	user_trigger_ro_guard_abort();
	ztest_set_fault_valid(false);
}

static void user_null_release_worker(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	ztest_set_fault_valid(true);
	user_trigger_null_guard_release();
	ztest_set_fault_valid(false);
}

static void user_unaligned_acquire_worker(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	ztest_set_fault_valid(true);
	user_trigger_unaligned_guard_acquire();
	ztest_set_fault_valid(false);
}

static void user_unaligned_finish_worker(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	ztest_set_fault_valid(true);
	user_trigger_unaligned_guard_finish();
	ztest_set_fault_valid(false);
}

static void user_unaligned2_acquire_worker(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	ztest_set_fault_valid(true);
	user_trigger_unaligned2_guard_acquire();
	ztest_set_fault_valid(false);
}

static void user_unaligned2_finish_worker(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	ztest_set_fault_valid(true);
	user_trigger_unaligned2_guard_finish();
	ztest_set_fault_valid(false);
}

static void user_unaligned4_acquire_worker(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	ztest_set_fault_valid(true);
	user_trigger_unaligned4_guard_acquire();
	ztest_set_fault_valid(false);
}

static void user_unaligned4_finish_worker(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	ztest_set_fault_valid(true);
	user_trigger_unaligned4_guard_finish();
	ztest_set_fault_valid(false);
}

#if defined(__ARM_EABI__) || (UINTPTR_MAX <= UINT32_MAX)
static void user_recursive_worker(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	ztest_set_fault_valid(true);
	(void)user_trigger_recursive_init();
	ztest_set_fault_valid(false);
}

static void user_direct_recursive_syscall_worker(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	ztest_set_fault_valid(true);
	user_trigger_direct_recursive_syscall();
	ztest_set_fault_valid(false);
}
#endif

static void run_user_fault_worker(k_thread_entry_t entry, const char *label)
{
	atomic_val_t faults_before = atomic_get(&fatal_fault_count);
	k_tid_t tid = k_thread_create(&worker_thread_1, worker_stack_1,
				      K_THREAD_STACK_SIZEOF(worker_stack_1), entry, NULL, NULL,
				      NULL, K_PRIO_PREEMPT(5), K_USER, K_FOREVER);

	track_worker(0U, tid);
	k_thread_start(tid);
	join_tracked_worker(0U, label);

	zassert_equal(atomic_get(&fatal_fault_count), faults_before + 1, "%s: expected user fault",
		      label);
	zassert_equal(atomic_get(&last_fatal_reason), K_ERR_KERNEL_OOPS,
		      "%s: expected K_ERR_KERNEL_OOPS", label);
}

template <uint32_t Tag>
static void check_user_fault_isolation(k_thread_entry_t entry, const char *label)
{
	uint32_t ctors_before = post_user_fault_ctors;

	run_user_fault_worker(entry, label);
	zassert_equal(get_post_user_fault_val<Tag>(), Tag,
		      "%s: guard mutex remained locked after fault", label);
	zassert_equal(post_user_fault_ctors, ctors_before + 1U,
		      "%s: post-fault local static ctor did not run", label);
}

/*
 * Read-only zeroed guards are tested through __cxa_guard_{acquire,release,abort}
 * and nullptr through __cxa_guard_release. Unaligned pointers call
 * z_cpp_guard_{acquire,finish} directly (because __cxa_guard_acquire runs the
 * user-mode fast-path load before entering the syscall), while
 * user_direct_recursive_syscall calls z_cpp_guard_acquire directly to isolate
 * the syscall verifier's recursion trap alongside normal user_recursive_init.
 */
ZTEST(cpp_threadsafe_statics, test_userspace_fault_isolation)
{
	check_user_fault_isolation<0x1111U>(user_ro_guard_acquire_worker, "user_ro_guard_acquire");
	check_user_fault_isolation<0x2222U>(user_ro_guard_release_worker, "user_ro_guard_release");
	check_user_fault_isolation<0x3333U>(user_ro_guard_abort_worker, "user_ro_guard_abort");
	check_user_fault_isolation<0x4444U>(user_null_release_worker, "user_null_guard_release");
	check_user_fault_isolation<0x5555U>(user_unaligned_acquire_worker,
					    "user_unaligned_guard_acquire");
	check_user_fault_isolation<0x6666U>(user_unaligned_finish_worker,
					    "user_unaligned_guard_finish");
	check_user_fault_isolation<0x7777U>(user_unaligned2_acquire_worker,
					    "user_unaligned2_guard_acquire");
	check_user_fault_isolation<0x8888U>(user_unaligned2_finish_worker,
					    "user_unaligned2_guard_finish");
	if (user_guard_min_align() > 4U) {
		check_user_fault_isolation<0x9999U>(user_unaligned4_acquire_worker,
						    "user_unaligned4_guard_acquire");
		check_user_fault_isolation<0xAAAAU>(user_unaligned4_finish_worker,
						    "user_unaligned4_guard_finish");
	}
#if defined(__ARM_EABI__) || (UINTPTR_MAX <= UINT32_MAX)
	check_user_fault_isolation<0xBBBBU>(user_recursive_worker, "user_recursive_init");
	check_user_fault_isolation<0xCCCCU>(user_direct_recursive_syscall_worker,
					    "user_direct_recursive_syscall");
#endif
}

#else

ZTEST(cpp_threadsafe_statics, test_userspace_fault_isolation)
{
	ztest_test_skip();
}

#endif /* CONFIG_USERSPACE && CONFIG_ZTEST_FATAL_HOOK */

ZTEST_SUITE(cpp_threadsafe_statics, NULL, NULL, NULL, suite_after, NULL);
