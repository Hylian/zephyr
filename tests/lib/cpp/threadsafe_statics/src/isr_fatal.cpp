/*
 * Copyright (c) 2026 Google LLC
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdint.h>

#include <zephyr/irq_offload.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/tc_util.h>

static volatile int expected_isr_panic;

#ifdef CONFIG_TEST_CPP_GUARD_ISR_FINISH_FATAL

#define ISR_TEST_NAME "test_isr_finish_panic"

#if defined(__ARM_EABI__)
typedef int test_cxa_guard_t;
#else
typedef long long test_cxa_guard_t;
#endif

extern "C" {
int __cxa_guard_acquire(test_cxa_guard_t *guard_object);
void __cxa_guard_release(test_cxa_guard_t *guard_object);
}

static test_cxa_guard_t isr_finish_guard;

static void isr_finish_offload(const void *arg)
{
	ARG_UNUSED(arg);

	__cxa_guard_release(&isr_finish_guard);
}

#else

#define ISR_TEST_NAME "test_isr_first_init_panic"

static volatile uint32_t isr_ctor_seed = 0x49535200U;
static volatile uint32_t isr_ctor_calls;

struct IsrInitObj {
	uint32_t value;

	IsrInitObj() : value(0U)
	{
		isr_ctor_calls = isr_ctor_calls + 1U;
		value = isr_ctor_seed + 1U;
	}
};

static uint32_t get_isr_init_val(void)
{
	static IsrInitObj instance;

	return instance.value;
}

static void isr_init_offload(const void *arg)
{
	ARG_UNUSED(arg);

	(void)get_isr_init_val();
}

#endif /* CONFIG_TEST_CPP_GUARD_ISR_FINISH_FATAL */

static FUNC_NORETURN void finish_isr_test(int rv, unsigned int reason)
{
	TC_END(rv, " %s - %s in 0.000 seconds\n", TC_RESULT_TO_STR(rv), ISR_TEST_NAME);
	TC_SUITE_END("cpp_threadsafe_statics", rv);
	TC_END_REPORT(rv);
	k_fatal_halt(reason);
}

extern "C" void k_sys_fatal_error_handler(unsigned int reason, const struct arch_esf *esf)
{
	ARG_UNUSED(esf);

	int rv = TC_PASS;

#ifdef CONFIG_TEST_CPP_GUARD_ISR_FINISH_FATAL
	if ((expected_isr_panic == 0) || (reason != K_ERR_KERNEL_PANIC)) {
		printk("Unexpected fatal error (expected=%d, reason=%u)\n", expected_isr_panic,
		       reason);
		rv = TC_FAIL;
	}
#else
	if ((expected_isr_panic == 0) || (reason != K_ERR_KERNEL_PANIC) || (isr_ctor_calls != 0U)) {
		printk("Unexpected fatal error (expected=%d, reason=%u, ctors=%u)\n",
		       expected_isr_panic, reason, isr_ctor_calls);
		rv = TC_FAIL;
	}
#endif

	finish_isr_test(rv, reason);
}

int main(void)
{
	TC_SUITE_START("cpp_threadsafe_statics");
	printk("START - %s\n", ISR_TEST_NAME);

#ifdef CONFIG_TEST_CPP_GUARD_ISR_FINISH_FATAL
	if (__cxa_guard_acquire(&isr_finish_guard) != 1) {
		printk("Failed to claim guard before ISR release\n");
		finish_isr_test(TC_FAIL, K_ERR_KERNEL_PANIC);
	}

	expected_isr_panic = 1;
	irq_offload(isr_finish_offload, NULL);

	printk("ISR guard release did not panic\n");
#else
	expected_isr_panic = 1;
	irq_offload(isr_init_offload, NULL);

	printk("ISR first-time local static initialization did not panic\n");
#endif

	finish_isr_test(TC_FAIL, K_ERR_KERNEL_PANIC);
}
