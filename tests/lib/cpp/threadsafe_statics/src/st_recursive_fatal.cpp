/*
 * Copyright (c) 2026 Google LLC
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/tc_util.h>

static volatile int expected_st_panic;
static volatile uint32_t st_recursive_entries;

static uint32_t get_st_recursive_val(void);

struct StRecursiveObj {
	uint32_t value;

	StRecursiveObj() : value(0U)
	{
		st_recursive_entries = st_recursive_entries + 1U;
		if (st_recursive_entries < 4U) {
			value = get_st_recursive_val();
		}
	}
};

static uint32_t get_st_recursive_val(void)
{
	static StRecursiveObj instance;

	return instance.value;
}

static FUNC_NORETURN void finish_st_recursive_test(int rv, unsigned int reason)
{
	TC_END(rv, " %s - %s in 0.000 seconds\n", TC_RESULT_TO_STR(rv),
	       "test_st_recursive_init_panic");
	TC_SUITE_END("cpp_threadsafe_statics", rv);
	TC_END_REPORT(rv);
	k_fatal_halt(reason);
}

extern "C" void k_sys_fatal_error_handler(unsigned int reason, const struct arch_esf *esf)
{
	ARG_UNUSED(esf);

	int rv = TC_PASS;

	if ((expected_st_panic == 0) || (reason != K_ERR_KERNEL_PANIC) ||
	    (st_recursive_entries != 1U)) {
		printk("Unexpected fatal error (expected=%d, reason=%u, entries=%u)\n",
		       expected_st_panic, reason, st_recursive_entries);
		rv = TC_FAIL;
	}

	finish_st_recursive_test(rv, reason);
}

int main(void)
{
	TC_SUITE_START("cpp_threadsafe_statics");
	printk("START - test_st_recursive_init_panic\n");

	expected_st_panic = 1;
	(void)get_st_recursive_val();

	printk("Single-threaded recursive local static initialization did not panic\n");
	finish_st_recursive_test(TC_FAIL, K_ERR_KERNEL_PANIC);
}
