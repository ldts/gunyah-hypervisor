// © 2026 Qualcomm Innovation Center, Inc. All rights reserved.
//
// SPDX-License-Identifier: BSD-3-Clause

// Arm DRTM (DEN0113) dynamic launch with Gunyah as the Dynamically Launched
// Measured Environment (DLME).
//
// The dynamic launch measured the DLME image (this hypervisor, the root VM
// and the HLOS boot payload) into PCRs 17 and 18 and gave the DLME TPM
// locality 2. Before any VM runs, Gunyah records the HLOS kernel, initrd and
// command line in PCR 19 at locality 2, exactly like the Xen DLME does for
// dom0, then gives the locality up with DRTM_CLOSE_LOCALITY.
//
// The TPM belongs to the secure world. Its D-RTM endpoint, an OP-TEE FF-A
// logical partition (core/arch/arm/include/tpm2_drtm_lsp.h in OP-TEE), takes
// 32 bytes of event data per FF-A direct request from endpoint 0 and runs
// TPM2_PCR_Event at locality 2 with them: each object is recorded as its
// SHA-256 digest (all zeroes for a missing initrd).
//
// The HLOS boot payload is described by the device tree that the DLME image
// places at HLOS_DT_BASE: the kernel Image is at HLOS_ENTRY_POINT and its
// file size is in /chosen/gunyah,hlos-kernel-size, the initrd is
// /chosen/linux,initrd-{start,end} and the command line /chosen/bootargs.

#include <assert.h>
#include <hyptypes.h>
#include <string.h>

#include <compiler.h>
#include <log.h>
#include <panic.h>
#include <partition.h>
#include <platform_timer.h>
#include <qcbor.h>
#include <smccc.h>
#include <trace.h>
#include <util.h>

#include "event_handlers.h"
#include "sha256.h"

#define DRTM_CLOSE_LOCALITY 0xC4000115U
#define DRTM_NOT_SUPPORTED  (-1)
#define DRTM_ALREADY_CLOSED (-11)
#define DRTM_DLME_LOCALITY  2U

#define FFA_ERROR		    0x84000060U
#define FFA_VERSION		    0x84000063U
#define FFA_VERSION_1_2		    0x10002U
#define FFA_MSG_SEND_DIRECT_REQ_64  0xC400006FU
#define FFA_MSG_SEND_DIRECT_RESP_64 0xC4000070U
#define FFA_RET_DENIED		    (-6)

// From OP-TEE's tpm2_drtm_lsp.h: x3 = command | argument << 8
#define TPM2_DRTM_CMD_DLME_EVENT 7U
#define TPM2_DRTM_RES_OK	 0U
#define TPM2_DRTM_RES_BUSY	 4U
#define TPM2_DRTM_ENDPOINT	 0x8100U

#define DRTM_PCR	 19U
#define DRTM_TPM_RETRIES 100U

#define FDT_MAGIC      0xd00dfeedU
#define FDT_BEGIN_NODE 1U
#define FDT_END_NODE   2U
#define FDT_PROP       3U
#define FDT_NOP	       4U
#define FDT_END	       9U

// The device tree must fit below the kernel
#define DRTM_DT_MAX_SIZE (HLOS_ENTRY_POINT - HLOS_DT_BASE)

typedef enum {
	DRTM_OK,
	DRTM_DENIED,
	DRTM_BUSY,
	DRTM_EIO,
} drtm_ret_t;

static uint32_t
be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint64_t
le64(const uint8_t *p)
{
	uint64_t v = 0U;

	for (index_t i = 0U; i < 8U; i++) {
		v |= (uint64_t)p[i] << (8U * i);
	}

	return v;
}

// Whether the string at s, of at most max bytes with its NUL, is want
static bool
drtm_str_eq(const char *s, size_t max, const char *want)
{
	size_t n = util_strnlen(want, max);

	return (n < max) && (util_strnlen(s, max) == n) &&
	       (util_strncmp(s, want, n) == 0);
}

// A /chosen property; the device tree has been validated by drtm_dt_check()
typedef struct {
	const uint8_t *data;
	size_t	       len;
} drtm_prop_t;

typedef struct {
	const uint8_t *dt;
	size_t	       size;
	uint32_t       off_struct;
	uint32_t       size_struct;
	uint32_t       off_strings;
	uint32_t       size_strings;
} drtm_dt_t;

static bool
drtm_dt_check(drtm_dt_t *dt)
{
	bool ret = false;

	if (be32(dt->dt) != FDT_MAGIC) {
		goto out;
	}
	size_t totalsize = be32(dt->dt + 4U);
	if ((totalsize < 40U) || (totalsize > dt->size)) {
		goto out;
	}
	dt->size	 = totalsize;
	dt->off_struct	 = be32(dt->dt + 8U);
	dt->off_strings	 = be32(dt->dt + 12U);
	dt->size_strings = be32(dt->dt + 32U);
	dt->size_struct	 = be32(dt->dt + 36U);
	if ((dt->off_struct > totalsize) ||
	    (dt->size_struct > (totalsize - dt->off_struct)) ||
	    (dt->off_strings > totalsize) ||
	    (dt->size_strings > (totalsize - dt->off_strings))) {
		goto out;
	}
	ret = true;
out:
	return ret;
}

// Find a property of /chosen; returns false if it is absent
static bool
drtm_dt_chosen_prop(const drtm_dt_t *dt, const char *name, drtm_prop_t *prop)
{
	const uint8_t *s     = dt->dt + dt->off_struct;
	size_t	       off   = 0U;
	count_t	       depth = 0U;
	bool	       in_chosen = false;
	bool	       found	 = false;

	while ((off + 4U) <= dt->size_struct) {
		uint32_t token = be32(s + off);
		off += 4U;

		if (token == FDT_BEGIN_NODE) {
			const char *node = (const char *)(s + off);
			size_t	    max	 = dt->size_struct - off;
			size_t	    len	 = util_strnlen(node, max);
			if (len == max) {
				break;
			}
			depth++;
			in_chosen = (depth == 2U) &&
				    drtm_str_eq(node, max, "chosen");
			off += util_balign_up(len + 1U, 4U);
		} else if (token == FDT_END_NODE) {
			if ((depth == 0U) || in_chosen) {
				break;
			}
			depth--;
		} else if (token == FDT_PROP) {
			if ((off + 8U) > dt->size_struct) {
				break;
			}
			uint32_t len	 = be32(s + off);
			uint32_t nameoff = be32(s + off + 4U);
			off += 8U;
			if ((len > (dt->size_struct - off)) ||
			    (nameoff >= dt->size_strings)) {
				break;
			}
			const char *pname =
				(const char *)(dt->dt + dt->off_strings + nameoff);
			size_t pmax = dt->size_strings - nameoff;
			if (in_chosen && drtm_str_eq(pname, pmax, name)) {
				prop->data = s + off;
				prop->len  = len;
				found	   = true;
				break;
			}
			off += util_balign_up(len, 4U);
		} else if (token == FDT_NOP) {
			// Nothing to do
		} else {
			break;
		}
	}

	return found;
}

// A /chosen cell value, either one or two cells
static bool
drtm_dt_chosen_u64(const drtm_dt_t *dt, const char *name, uint64_t *val)
{
	drtm_prop_t prop;
	bool	    ret = drtm_dt_chosen_prop(dt, name, &prop);

	if (!ret) {
		// Absent
	} else if (prop.len == 4U) {
		*val = be32(prop.data);
	} else if (prop.len == 8U) {
		*val = ((uint64_t)be32(prop.data) << 32) | be32(prop.data + 4U);
	} else {
		panic("DRTM: malformed /chosen property");
	}

	return ret;
}

static void
drtm_delay_ms(void)
{
	ticks_t end = platform_timer_get_current_ticks() +
		      platform_timer_convert_ns_to_ticks(1000000U);

	while (platform_timer_get_current_ticks() < end) {
		// Spin
	}
}

static drtm_ret_t
drtm_tpm_event(const uint8_t digest[SHA256_DIGEST_SIZE])
{
	uint64_t args[SMCCC_1_2_ARGS] = {
		[0] = TPM2_DRTM_ENDPOINT, // x1: sender 0, receiver
		[2] = TPM2_DRTM_CMD_DLME_EVENT | (DRTM_PCR << 8),
		[3] = le64(digest),
		[4] = le64(digest + 8U),
		[5] = le64(digest + 16U),
		[6] = le64(digest + 24U),
	};
	uint64_t   rets[SMCCC_1_2_RETS];
	drtm_ret_t ret;

	smccc_function_id_t fn_id =
		smccc_function_id_cast(FFA_MSG_SEND_DIRECT_REQ_64);

	for (index_t i = 0U; i < DRTM_TPM_RETRIES; i++) {
		smccc_1_2_call(fn_id, &args, &rets, false);
		if ((rets[0] != FFA_MSG_SEND_DIRECT_RESP_64) ||
		    (rets[3] != TPM2_DRTM_RES_BUSY)) {
			break;
		}
		drtm_delay_ms();
	}

	if ((rets[0] == FFA_MSG_SEND_DIRECT_RESP_64) &&
	    (rets[3] == TPM2_DRTM_RES_OK)) {
		ret = DRTM_OK;
	} else if ((rets[0] == FFA_ERROR) &&
		   ((int32_t)rets[2] == FFA_RET_DENIED)) {
		ret = DRTM_DENIED;
	} else {
		LOG(ERROR, WARN, "DRTM: TPM endpoint answered {:#x} {:#x} {:#x}",
		    rets[0], rets[2], rets[3]);
		ret = ((rets[0] == FFA_MSG_SEND_DIRECT_RESP_64) &&
		       (rets[3] == TPM2_DRTM_RES_BUSY))
			      ? DRTM_BUSY
			      : DRTM_EIO;
	}

	return ret;
}

static drtm_ret_t
drtm_record(const char *name, const uint8_t digest[SHA256_DIGEST_SIZE])
{
	drtm_ret_t ret = drtm_tpm_event(digest);

	LOG(ERROR, WARN, "DRTM: PCR 19 {:s}: {:d}", (register_t)name,
	    (register_t)ret);
	LOG(ERROR, WARN, "DRTM:  {:016x}{:016x}{:016x}{:016x}",
	    __builtin_bswap64(le64(digest)),
	    __builtin_bswap64(le64(digest + 8U)),
	    __builtin_bswap64(le64(digest + 16U)),
	    __builtin_bswap64(le64(digest + 24U)));

	return ret;
}

static drtm_ret_t
drtm_measure_range(const char *name, paddr_t base, size_t size)
{
	uint8_t digest[SHA256_DIGEST_SIZE] = { 0 };

	if (size != 0U) {
		if (!partition_phys_valid(base, size)) {
			panic("DRTM: HLOS boot object outside RAM");
		}
		// The caller holds physical access: access_disable() is not
		// nested and would cut off the caller's DT reads
		const uint8_t *va = partition_phys_map(base, size);
		sha256(digest, va, size);
		partition_phys_unmap(va, base, size);
	}

	return drtm_record(name, digest);
}

// The TF-A SPMD fixes the normal world's FF-A version at its first FF-A call
// other than FFA_VERSION, for an SPMC older than v1.3 as OP-TEE is. Negotiate
// v1.2, which the HLOS asks for too, before the first event, as Xen's FF-A
// mediator does, or the SPMD stays at version 0 and passes the HLOS only
// x0-x7 of its v1.2 calls.
static void
drtm_ffa_version(void)
{
	uint64_t args[SMCCC_1_2_ARGS] = { [0] = FFA_VERSION_1_2 };
	uint64_t rets[SMCCC_1_2_RETS];

	smccc_1_2_call(smccc_function_id_cast(FFA_VERSION), &args, &rets,
		       false);
	LOG(ERROR, WARN, "DRTM: FF-A version {:#x}", rets[0] & 0xffffffffU);
}

void
soc_lemans_drtm_measure_hlos(void)
{
	uint8_t	   digest[SHA256_DIGEST_SIZE];
	drtm_ret_t ret;
	drtm_dt_t  dt;
	uint64_t   kernel_size;
	uint64_t   initrd_start = 0U;
	uint64_t   initrd_end	= 0U;

	static_assert(DRTM_DT_MAX_SIZE >= 0x1000U, "no room for the HLOS DT");

	if (!partition_phys_valid(HLOS_DT_BASE, DRTM_DT_MAX_SIZE)) {
		panic("DRTM: HLOS device tree outside RAM");
	}
	dt.dt	= partition_phys_map(HLOS_DT_BASE, DRTM_DT_MAX_SIZE);
	dt.size = DRTM_DT_MAX_SIZE;
	partition_phys_access_enable(dt.dt);

	if (!drtm_dt_check(&dt)) {
		panic("DRTM: no valid HLOS device tree");
	}
	if (!drtm_dt_chosen_u64(&dt, "gunyah,hlos-kernel-size", &kernel_size) ||
	    (kernel_size == 0U)) {
		panic("DRTM: no /chosen/gunyah,hlos-kernel-size");
	}
	bool has_initrd =
		drtm_dt_chosen_u64(&dt, "linux,initrd-start", &initrd_start);
	if (has_initrd &&
	    (!drtm_dt_chosen_u64(&dt, "linux,initrd-end", &initrd_end) ||
	     (initrd_end < initrd_start))) {
		panic("DRTM: bad /chosen/linux,initrd-end");
	}

	drtm_ffa_version();

	// Always three events, so a verifier replays a fixed sequence
	ret = drtm_measure_range("kernel", HLOS_ENTRY_POINT, kernel_size);
	if (ret == DRTM_OK) {
		ret = drtm_measure_range("initrd", initrd_start,
					 initrd_end - initrd_start);
	}
	if (ret == DRTM_OK) {
		drtm_prop_t bootargs = { .data = NULL, .len = 0U };
		size_t	    len	     = 0U;

		if (drtm_dt_chosen_prop(&dt, "bootargs", &bootargs)) {
			len = util_strnlen((const char *)bootargs.data,
					  bootargs.len);
		}
		sha256(digest, bootargs.data, len);
		ret = drtm_record("cmdline", digest);
	}

	partition_phys_access_disable(dt.dt);
	partition_phys_unmap(dt.dt, HLOS_DT_BASE, DRTM_DT_MAX_SIZE);

	// A failed measurement leaves PCR 19 short of the HLOS, which a
	// verifier sees. Locality 2 must close whatever happened, or the HLOS
	// could extend PCR 19 itself.
	if (ret != DRTM_OK) {
		LOG(ERROR, WARN, "DRTM: measuring the HLOS failed: {:d}",
		    (register_t)ret);
	}

	uint64_t args[SMCCC_1_2_ARGS] = { [0] = DRTM_DLME_LOCALITY };
	uint64_t rets[SMCCC_1_2_RETS];
	smccc_1_2_call(smccc_function_id_cast(DRTM_CLOSE_LOCALITY), &args,
		       &rets, false);
	int64_t close = (int64_t)rets[0];
	if (close == DRTM_ALREADY_CLOSED) {
		LOG(ERROR, WARN,
		    "DRTM: TPM locality 2 was not open (no dynamic launch?)");
	} else if (close == DRTM_NOT_SUPPORTED) {
		panic("DRTM: firmware does not implement DRTM_CLOSE_LOCALITY");
	} else if (close != 0) {
		panic("DRTM: closing TPM locality 2 failed");
	} else {
		// Closed
	}

	// With the locality closed the endpoint must refuse a measurement
	(void)memset(digest, 0, sizeof(digest));
	if (drtm_tpm_event(digest) != DRTM_DENIED) {
		panic("DRTM: TPM endpoint did not refuse an event after close");
	}

	LOG(ERROR, WARN, "DRTM: TPM locality 2 closed");
}
