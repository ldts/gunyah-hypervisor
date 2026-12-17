// © 2021 Qualcomm Innovation Center, Inc. All rights reserved.
//
// SPDX-License-Identifier: BSD-3-Clause

#include <assert.h>
#include <hyptypes.h>

#include <atomic.h>
#include <hyp_aspace.h>
#include <panic.h>
#include <partition.h>
#include <pgtable.h>
#include <platform_prng.h>
#include <qcbor.h>
#include <spinlock.h>

#include "event_handlers.h"

// The Cortex-A78AE has no RNDR; use the SoC TRNG (qcom,trng), which the
// firmware leaves enabled. It stays mapped to the HLOS too, whose qcom-rng
// driver reads it; a read only ever returns a fresh word to one reader.
#define TRNG_STATUS_DATA_AVAIL ((uint32_t)1U << 0)
#define TRNG_POLL_LIMIT	       100000U

static soc_lemans_trng_t *trng;
static spinlock_t	  trng_lock;

void
soc_lemans_trng_init(void)
{
	spinlock_init(&trng_lock);

	virt_range_result_t range = hyp_aspace_allocate(PLATFORM_TRNG_SIZE);
	if (range.e != OK) {
		panic("trng: Address allocation failed.");
	}

	pgtable_hyp_start();

	trng	    = (soc_lemans_trng_t *)range.r.base;
	error_t ret = pgtable_hyp_map(partition_get_private(), (uintptr_t)trng,
				      PLATFORM_TRNG_SIZE, PLATFORM_TRNG_BASE,
				      PGTABLE_HYP_MEMTYPE_NOSPEC_NOCOMBINE,
				      PGTABLE_ACCESS_RW,
				      VMSA_SHAREABILITY_NON_SHAREABLE);
	if (ret != OK) {
		panic("trng: Mapping failed.");
	}

	pgtable_hyp_commit();
}

static error_t
trng_read(uint32_t *data)
{
	error_t ret = ERROR_BUSY;

	for (count_t i = 0U; i < TRNG_POLL_LIMIT; i++) {
		if ((atomic_load_relaxed(&trng->status) &
		     TRNG_STATUS_DATA_AVAIL) != 0U) {
			*data = atomic_load_relaxed(&trng->data_out);
			ret   = OK;
			break;
		}
	}

	return ret;
}

error_t
platform_get_serial(uint32_t data[4])
{
	data[0] = 0U;
	data[1] = 0U;
	data[2] = 0U;
	data[3] = 0U;

	return OK;
}

error_t
platform_get_random32(uint32_t *data)
{
	error_t ret;

	if (trng == NULL) {
		ret = ERROR_BUSY;
		goto out;
	}

	spinlock_acquire(&trng_lock);
	ret = trng_read(data);
	spinlock_release(&trng_lock);
out:
	return ret;
}

error_t
platform_get_entropy(platform_prng_data256_t *data)
{
	error_t ret = OK;

	if (trng == NULL) {
		ret = ERROR_BUSY;
		goto out;
	}

	spinlock_acquire(&trng_lock);
	for (index_t i = 0U; (ret == OK) && (i < 8U); i++) {
		ret = trng_read(&data->word[i]);
	}
	spinlock_release(&trng_lock);
out:
	return ret;
}

error_t
platform_get_rng_uuid(uint32_t data[4])
{
	(void)data;

	return ERROR_UNIMPLEMENTED;
}
