/*
 * Copyright (c) 2026 Google LLC
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Thread-safe initialization guards for C++ function-local statics.
 *
 * C++11 requires function-local static variables to initialize once, even when
 * several threads reach the declaration at the same time. The compiler lowers
 * each local static into a double-checked locking sequence around a zeroed
 * guard variable in .bss:
 *
 *   1. Fast path (inline): load the ABI complete flag with acquire ordering.
 *      If set, skip the runtime calls.
 *   2. Slow path: call __cxa_guard_acquire(&guard). If it returns 0, another
 *      thread finished initialization.
 *   3. If __cxa_guard_acquire returned 1, run the user constructor, then call
 *      __cxa_guard_release(&guard) on success or __cxa_guard_abort(&guard) if
 *      an exception unwinds the constructor.
 *
 * Defining all three ABI symbols here serves three purposes:
 * - It preempts single-threaded guard archive members in libsupc++ and
 *   libc++abi so the linker never pulls in non-locking stubs.
 * - It makes function-local statics link under CONFIG_MINIMAL_LIBCPP, which
 *   omits the toolchain C++ library.
 * - On native_sim, the simulator localizes _* symbols in the embedded image.
 *   Zephyr code then blocks on k_condvar (yielding through posix_swap())
 *   instead of stalling a host pthread on a Linux futex inside libstdc++.
 *
 * The top half defines small ABI accessors for the 32-bit ARM C++ ABI and the
 * Itanium C++ ABI (64-bit guard). The bottom half runs one shared state machine
 * backed by a kernel-private k_mutex and k_condvar. Under CONFIG_USERSPACE,
 * the multithreaded slow path crosses into kernel mode through two private
 * syscalls that validate user write access and alignment before locking the
 * mutex, so a faulting user thread can never strand the global lock.
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/__assert.h>
#include <zephyr/sys/barrier.h>
#include <zephyr/sys/util.h>
#include <zephyr/toolchain.h>

#ifdef CONFIG_MULTITHREADING
#include "cpp_guard.h"
#ifdef CONFIG_USERSPACE
#include <zephyr/internal/syscall_handler.h>
#endif
#endif

/*
 * Pair acquire/release accesses with the compiler's lock-free inline guard
 * check so a reader that observes COMPLETE also sees every store made by the
 * user constructor.
 *
 * Gate GCC/Clang atomic builtins on CONFIG_ATOMIC_OPERATIONS_BUILTIN. On
 * CONFIG_ATOMIC_OPERATIONS_C targets (such as ARMv6-M and RV32I;
 * lib/os/atomic_c.c asserts !CONFIG_SMP), Clang lowers
 * __atomic_{load,store}_{1,4} to external libcalls that neither
 * cpp_atomics.c nor the Zephyr link line provides.
 * Those targets, along with non-GNU compilers, ARC MWDT (__CCAC__), and
 * XCC (__XCC__), use a volatile + barrier_dmem_fence_full() fallback.
 * That fallback relies on Zephyr's barrier backend (which degrades to
 * compiler_barrier() if neither CONFIG_BARRIER_OPERATIONS_ARCH nor
 * CONFIG_BARRIER_OPERATIONS_BUILTIN is enabled) and single-copy atomicity
 * of guard_atom_t on SMP targets.
 */
#if defined(CONFIG_ATOMIC_OPERATIONS_BUILTIN) && defined(__GNUC__) && !defined(__CCAC__) &&        \
	!defined(__XCC__)
#define GUARD_USE_ATOMIC_BUILTINS 1
#else
#define GUARD_USE_ATOMIC_BUILTINS 0
#endif

#if defined(__ARM_EABI__)
typedef uint32_t cxa_guard_t;
typedef uint32_t guard_atom_t;
#else
typedef uint64_t cxa_guard_t;
typedef uint8_t guard_atom_t;
#endif

static inline guard_atom_t guard_load_acquire(const guard_atom_t *p)
{
#if GUARD_USE_ATOMIC_BUILTINS
	return __atomic_load_n(p, __ATOMIC_ACQUIRE);
#else
	guard_atom_t val = *(const volatile guard_atom_t *)p;

	barrier_dmem_fence_full();
	return val;
#endif
}

static inline void guard_store_release(guard_atom_t *p, guard_atom_t val)
{
#if GUARD_USE_ATOMIC_BUILTINS
	__atomic_store_n(p, val, __ATOMIC_RELEASE);
#else
	barrier_dmem_fence_full();
	*(volatile guard_atom_t *)p = val;
#endif
}

#if defined(__ARM_EABI__)
/*
 * 32-bit ARM C++ ABI (IHI0041, Section 3.2.3) guard word layout:
 *
 *   31                                     2   1       0
 *  +----------------------------------------+-------+----------+
 *  | owner k_tid_t (when pending, 4B align) | WAIT  | COMPLETE |
 *  +----------------------------------------+-------+----------+
 *
 * The compiler's inline fast path tests bit 0 (COMPLETE) and skips the runtime
 * once set. Because struct k_thread is at least 4-byte aligned, bits [1:0] of
 * every non-NULL k_tid_t are zero. Storing k_tid_t in bits [31:2] gives exact
 * same-thread recursion detection with zero extra RAM.
 *
 * Pre-kernel and CONFIG_MULTITHREADING=n builds cannot call k_current_get(),
 * so they write GUARD_PENDING_NO_TID (BIT(1)) as a non-zero sentinel with bit
 * 0 still clear.
 *
 * Every read and write of *guard_object goes through atomic or volatile
 * helpers below. Lock-free callers on other CPUs read the same 32-bit word
 * concurrently, so plain C loads or stores on bits [31:1] would be a data race.
 */
#define GUARD_COMPLETE_BIT   BIT(0)
#define GUARD_WAITING_BIT    BIT(1)
#define GUARD_OWNER_MASK     (~(GUARD_COMPLETE_BIT | GUARD_WAITING_BIT))
#define GUARD_PENDING_NO_TID GUARD_WAITING_BIT

#ifdef CONFIG_MULTITHREADING
#define GUARD_TRACK_OWNER 1
BUILD_ASSERT(sizeof(k_tid_t) == sizeof(uint32_t), "ARM EABI guard assumes 32-bit k_tid_t");
BUILD_ASSERT(_Alignof(struct k_thread) >= 4U, "ARM EABI guard requires 4-byte aligned k_thread");
#else
#define GUARD_TRACK_OWNER 0
#endif

static inline uint32_t guard_load_relaxed(const cxa_guard_t *g)
{
#if GUARD_USE_ATOMIC_BUILTINS
	return __atomic_load_n(g, __ATOMIC_RELAXED);
#else
	return *(const volatile uint32_t *)g;
#endif
}

static inline void guard_store_relaxed(cxa_guard_t *g, uint32_t val)
{
#if GUARD_USE_ATOMIC_BUILTINS
	__atomic_store_n(g, val, __ATOMIC_RELAXED);
#else
	*(volatile uint32_t *)g = val;
#endif
}

static inline bool guard_is_complete(const cxa_guard_t *g)
{
	return (guard_load_acquire(g) & GUARD_COMPLETE_BIT) != 0U;
}

static inline bool guard_is_pending(const cxa_guard_t *g)
{
	return guard_load_relaxed(g) != 0U;
}

static inline void guard_claim_st(cxa_guard_t *g)
{
	guard_store_relaxed(g, GUARD_PENDING_NO_TID);
}

#ifdef CONFIG_MULTITHREADING
static inline void guard_claim_mt(cxa_guard_t *g, k_tid_t self)
{
	uintptr_t addr = (uintptr_t)self;

	__ASSERT((addr != 0U) && ((addr & ~GUARD_OWNER_MASK) == 0U), "invalid k_tid_t alignment");
	guard_store_relaxed(g, (uint32_t)addr);
}

static inline bool guard_is_owner(const cxa_guard_t *g, k_tid_t self)
{
	return (guard_load_relaxed(g) & GUARD_OWNER_MASK) == (uint32_t)(uintptr_t)self;
}

static inline void guard_mark_waiting(cxa_guard_t *g)
{
	guard_store_relaxed(g, guard_load_relaxed(g) | GUARD_WAITING_BIT);
}
#endif /* CONFIG_MULTITHREADING */

static inline bool guard_finish_store(cxa_guard_t *g, bool complete)
{
	bool had_waiters = (guard_load_relaxed(g) & GUARD_WAITING_BIT) != 0U;

	guard_store_release(g, complete ? GUARD_COMPLETE_BIT : 0U);
	return had_waiters;
}

#else /* Itanium C++ ABI (64-bit guard) */
/*
 * Itanium C++ ABI (Sections 2.8 and 3.3.3) and AArch64 C++ ABI 64-bit guard
 * layout:
 *
 *   byte:   0          1                 2..3     4..7
 *         +----------+-----------------+--------+----------------------------+
 *         | COMPLETE | PENDING | WAIT  | unused | owner k_tid_t (32-bit only)|
 *         +----------+-----------------+--------+----------------------------+
 *
 * The Itanium C++ ABI (Sections 2.8 and 3.3.3) tests the first byte in memory
 * (bytes[0]) on the inline fast path for both little-endian and big-endian
 * targets. The AArch64 C++ ABI (cppabi64, Section 4.2.2) instead tests bit 0 of
 * the 64-bit guard word. On little-endian aarch64, that is bit 0 of bytes[0]. On a
 * big-endian aarch64_be target, a spec-compliant inline test checks bit 0 of
 * bytes[7], misses the fast path, and falls back to the runtime check in
 * __cxa_guard_acquire(). Keeping atomic operations 1 byte wide on bytes[0]
 * prevents 32-bit targets from emitting 64-bit __atomic_*_8 libcalls.
 *
 * Lock-free fast-path readers touch only bytes[0]. All accesses to bytes[1]
 * and bytes[4..7] happen under cxa_guard_mutex (or single-threaded pre-kernel),
 * so plain byte operations on those fields are race-free. Owner reads/writes
 * use memcpy() to avoid strict-aliasing violations on the uint64_t guard.
 *
 * On 64-bit targets, an 8-byte k_tid_t does not fit in the remaining 6 bytes
 * without pointer truncation or extra per-guard storage, so 64-bit targets
 * skip owner tracking.
 */
#define GUARD_COMPLETE     1U
#define GUARD_FLAG_PENDING BIT(0)
#define GUARD_FLAG_WAITING BIT(1)

#if defined(CONFIG_MULTITHREADING) && (UINTPTR_MAX <= UINT32_MAX)
#define GUARD_TRACK_OWNER  1
#define GUARD_OWNER_OFFSET 4U
BUILD_ASSERT(sizeof(k_tid_t) <= 4U, "32-bit Itanium guard assumes k_tid_t fits in 4 bytes");
#else
#define GUARD_TRACK_OWNER 0
#endif

static inline bool guard_is_complete(const cxa_guard_t *g)
{
	return guard_load_acquire((const uint8_t *)g) != 0U;
}

static inline bool guard_is_pending(const cxa_guard_t *g)
{
	return (((const uint8_t *)g)[1] & GUARD_FLAG_PENDING) != 0U;
}

static inline void guard_claim_st(cxa_guard_t *g)
{
	((uint8_t *)g)[1] = GUARD_FLAG_PENDING;
}

#ifdef CONFIG_MULTITHREADING
static inline void guard_claim_mt(cxa_guard_t *g, k_tid_t self)
{
	uint8_t *bytes = (uint8_t *)g;

	bytes[1] = GUARD_FLAG_PENDING;
#if GUARD_TRACK_OWNER
	memcpy(&bytes[GUARD_OWNER_OFFSET], &self, sizeof(self));
#else
	ARG_UNUSED(self);
#endif
}

static inline bool guard_is_owner(const cxa_guard_t *g, k_tid_t self)
{
#if GUARD_TRACK_OWNER
	k_tid_t owner = NULL;

	memcpy(&owner, &((const uint8_t *)g)[GUARD_OWNER_OFFSET], sizeof(owner));
	return owner == self;
#else
	ARG_UNUSED(g);
	ARG_UNUSED(self);
	return false;
#endif
}

static inline void guard_mark_waiting(cxa_guard_t *g)
{
	((uint8_t *)g)[1] |= GUARD_FLAG_WAITING;
}
#endif /* CONFIG_MULTITHREADING */

static inline bool guard_finish_store(cxa_guard_t *g, bool complete)
{
	uint8_t *bytes = (uint8_t *)g;
	bool had_waiters = (bytes[1] & GUARD_FLAG_WAITING) != 0U;

	bytes[1] = 0U;
#if GUARD_TRACK_OWNER
	memset(&bytes[GUARD_OWNER_OFFSET], 0, sizeof(k_tid_t));
#endif
	guard_store_release(&bytes[0], complete ? GUARD_COMPLETE : 0U);
	return had_waiters;
}

#endif /* __ARM_EABI__ */

int __cxa_guard_acquire(cxa_guard_t *guard_object);
void __cxa_guard_release(cxa_guard_t *guard_object);
void __cxa_guard_abort(cxa_guard_t *guard_object);

/*
 * First-time initialization cannot run from an ISR. Under multithreading it
 * would enter k_mutex_lock(K_FOREVER). Without multithreading, an ISR that
 * preempts the main thread mid-constructor would corrupt or double-init the
 * object.
 *
 * Return early on k_is_user_context() first because user threads cannot run
 * in an ISR, and k_is_in_isr() reads supervisor memory on several targets.
 * Call k_panic() unconditionally so the check still holds with CONFIG_ASSERT=n.
 */
static inline void guard_check_not_in_isr(void)
{
	if (k_is_user_context()) {
		return;
	}

	/*
	 * Prevent the compiler from hoisting privileged memory reads inside
	 * k_is_in_isr() above the user-mode branch (see k_is_user_context()).
	 */
	compiler_barrier();

	if (k_is_in_isr()) {
		__ASSERT(false, "function-local static init called from ISR");
		k_panic();
	}
}

/*
 * Same-thread recursive initialization is undefined behavior in C++.
 * User-mode recursion traps with K_ERR_KERNEL_OOPS inside
 * z_vrfy_z_cpp_guard_acquire(); supervisor-mode and single-threaded recursion
 * panic here.
 */
static void cxa_guard_recursive_fatal(void)
{
	__ASSERT(false, "recursive initialization of function-local static");
	k_panic();
}

#ifdef CONFIG_MULTITHREADING
/*
 * Keep both primitives strictly kernel-private. Granting public user access
 * would let a faulting user thread trap while holding cxa_guard_mutex and
 * deadlock every other thread, since k_thread_abort() never releases held
 * mutexes. User threads instead enter z_cpp_guard_acquire() and
 * z_cpp_guard_finish() syscalls, which validate guard_object before locking.
 */
static K_MUTEX_DEFINE(cxa_guard_mutex);
static K_CONDVAR_DEFINE(cxa_guard_cond);

static inline void guard_lock(void)
{
	int ret = k_mutex_lock(&cxa_guard_mutex, K_FOREVER);

	__ASSERT(ret == 0, "cxa_guard_mutex lock failed (%d)", ret);
	ARG_UNUSED(ret);
}

static inline void guard_unlock(void)
{
	int ret = k_mutex_unlock(&cxa_guard_mutex);

	__ASSERT(ret == 0, "cxa_guard_mutex unlock failed (%d)", ret);
	ARG_UNUSED(ret);
}

int z_impl_z_cpp_guard_acquire(void *guard_object)
{
	cxa_guard_t *guard = (cxa_guard_t *)guard_object;
#if GUARD_TRACK_OWNER
	k_tid_t self = k_current_get();
#else
	k_tid_t self = NULL;
#endif

	guard_lock();

	/*
	 * Loop because all local statics share cxa_guard_cond and a wakeup can
	 * come from another guard's broadcast or an aborted initializer.
	 * Re-mark WAITING on every iteration so a wakeup from another guard
	 * cannot drop our waiter flag.
	 */
	for (;;) {
		if (guard_is_complete(guard)) {
			guard_unlock();
			return 0;
		}

		if (!guard_is_pending(guard)) {
			/*
			 * Release cxa_guard_mutex before returning 1 to run
			 * the user constructor. Holding it across the
			 * constructor would deadlock nested A -> B static
			 * init, thread creation, or unrelated locks taken by
			 * the constructor.
			 */
			guard_claim_mt(guard, self);
			guard_unlock();
			return 1;
		}

		if (guard_is_owner(guard, self)) {
			/*
			 * Unlock before reporting recursion so the caller or
			 * syscall verifier can abort or panic without leaving
			 * cxa_guard_mutex permanently locked.
			 */
			guard_unlock();
			return -EDEADLK;
		}

		guard_mark_waiting(guard);
		int ret = k_condvar_wait(&cxa_guard_cond, &cxa_guard_mutex, K_FOREVER);

		__ASSERT(ret == 0, "cxa_guard_cond wait failed (%d)", ret);
		ARG_UNUSED(ret);
	}
}

void z_impl_z_cpp_guard_finish(void *guard_object, bool complete)
{
	cxa_guard_t *guard = (cxa_guard_t *)guard_object;

	/*
	 * Publish COMPLETE (or reset to 0 on abort) while holding
	 * cxa_guard_mutex, then unlock before broadcasting. There is no lost
	 * wakeup: any contender either already set WAITING before
	 * k_condvar_wait() released cxa_guard_mutex, or will acquire
	 * cxa_guard_mutex after our unlock and see the updated state.
	 * Broadcasting after unlock avoids waking waiters onto a lock we still
	 * hold.
	 */
	guard_lock();

	bool had_waiters = guard_finish_store(guard, complete);

	guard_unlock();

	if (had_waiters) {
		int ret = k_condvar_broadcast(&cxa_guard_cond);

		__ASSERT(ret >= 0, "cxa_guard_cond broadcast failed (%d)", ret);
		ARG_UNUSED(ret);
	}
}

#ifdef CONFIG_USERSPACE
static inline int z_vrfy_z_cpp_guard_acquire(void *guard_object)
{
	K_OOPS(K_SYSCALL_MEMORY_WRITE(guard_object, sizeof(cxa_guard_t)));
	K_OOPS(K_SYSCALL_VERIFY_MSG(((uintptr_t)guard_object % _Alignof(cxa_guard_t)) == 0U,
				    "unaligned C++ static guard pointer"));

	int ret = z_impl_z_cpp_guard_acquire(guard_object);

	K_OOPS(K_SYSCALL_VERIFY_MSG(ret >= 0, "recursive initialization of function-local static"));
	return ret;
}
#include <zephyr/syscalls/z_cpp_guard_acquire_mrsh.c>

static inline void z_vrfy_z_cpp_guard_finish(void *guard_object, bool complete)
{
	K_OOPS(K_SYSCALL_MEMORY_WRITE(guard_object, sizeof(cxa_guard_t)));
	K_OOPS(K_SYSCALL_VERIFY_MSG(((uintptr_t)guard_object % _Alignof(cxa_guard_t)) == 0U,
				    "unaligned C++ static guard pointer"));
	z_impl_z_cpp_guard_finish(guard_object, complete);
}
#include <zephyr/syscalls/z_cpp_guard_finish_mrsh.c>
#endif /* CONFIG_USERSPACE */
#endif /* CONFIG_MULTITHREADING */

int __cxa_guard_acquire(cxa_guard_t *guard_object)
{
	/*
	 * Fast-path check before taking cxa_guard_mutex. Also covers compilers
	 * or big-endian targets whose inline test does not match the runtime
	 * completion bit, avoiding lock contention once initialized.
	 */
	if (guard_is_complete(guard_object)) {
		return 0;
	}

	if (!k_is_pre_kernel()) {
		guard_check_not_in_isr();

#ifdef CONFIG_MULTITHREADING
		int ret = z_cpp_guard_acquire(guard_object);

		if (ret < 0) {
			cxa_guard_recursive_fatal();
			return 0;
		}
		return ret;
#endif /* CONFIG_MULTITHREADING */
	}

	/* Single-threaded path: pre-kernel boot or CONFIG_MULTITHREADING=n. */
	if (guard_is_pending(guard_object)) {
		cxa_guard_recursive_fatal();
		return 0;
	}

	guard_claim_st(guard_object);
	return 1;
}

static void guard_finish(cxa_guard_t *guard_object, bool complete)
{
	if (!k_is_pre_kernel()) {
		guard_check_not_in_isr();

#ifdef CONFIG_MULTITHREADING
		z_cpp_guard_finish(guard_object, complete);
		return;
#endif /* CONFIG_MULTITHREADING */
	}

	(void)guard_finish_store(guard_object, complete);
}

void __cxa_guard_release(cxa_guard_t *guard_object)
{
	guard_finish(guard_object, true);
}

void __cxa_guard_abort(cxa_guard_t *guard_object)
{
	guard_finish(guard_object, false);
}
