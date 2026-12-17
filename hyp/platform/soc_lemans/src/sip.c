// © 2026 Qualcomm Innovation Center, Inc. All rights reserved.
//
// SPDX-License-Identifier: BSD-3-Clause

#include <assert.h>
#include <hyptypes.h>

#include <compiler.h>
#include <qcbor.h>
#include <smccc.h>
#include <thread.h>
#include <vcpu.h>

#include "event_handlers.h"

#define FFA_FUNCTION_FIRST 0x60U
#define FFA_FUNCTION_LAST  0xffU

// Pass the HLOS's SiP SMCs (owner 2: the Qualcomm SCM interface) and FF-A
// calls (the OP-TEE SPMC, its dTPM and its other partitions) through to the
// firmware unchanged. The HLOS is identity mapped (IPA == PA), so the
// physical addresses in SCM arguments (assign_mem, PAS) and in FF-A RX/TX
// buffer and memory descriptors stay valid; this is what Xen does for dom0
// on this platform.
//
// The HLOS keeps FF-A endpoint ID 0, the ID of a kernel running without a
// hypervisor, which the OP-TEE dTPM mediator accepts. Unlike the Gunyah
// FF-A proxy (platform/ffa) nothing checks that memory the HLOS shares with
// the secure world is its own: the HLOS is trusted not to share hypervisor
// or root VM memory. The DRTM calls (DRTM_CLOSE_LOCALITY and friends) are
// not passed through, so the HLOS cannot reopen a TPM locality.
bool
soc_lemans_handle_vcpu_trap_smc64_passthrough(ESR_EL2_ISS_SMC64_t iss)
{
	bool	  handled = false;
	thread_t *current = thread_get_self();

	if (compiler_unexpected(ESR_EL2_ISS_SMC64_get_imm16(&iss) != 0U)) {
		goto out;
	}

	smccc_function_id_t fn_id =
		smccc_function_id_cast((uint32_t)current->vcpu_regs_gpr.x[0]);

	smccc_owner_id_t owner	  = smccc_function_id_get_owner_id(&fn_id);
	smccc_function_t function = smccc_function_id_get_function(&fn_id);
	bool		 is_ffa	  = (owner == SMCCC_OWNER_ID_STANDARD) &&
			  (function >= FFA_FUNCTION_FIRST) &&
			  (function <= FFA_FUNCTION_LAST);

	if (((owner != SMCCC_OWNER_ID_SIP) && !is_ffa) ||
	    (smccc_function_id_get_res0(&fn_id) != 0U)) {
		goto out;
	}

	if (!vcpu_option_flags_get_hlos_vm(&current->vcpu_options)) {
		current->vcpu_regs_gpr.x[0] =
			(register_t)SMCCC_UNKNOWN_FUNCTION64;
		handled = true;
		goto out;
	}

	uint64_t args[SMCCC_1_2_ARGS] = { 0 };
	uint64_t rets[SMCCC_1_2_RETS] = { 0 };

	static_assert(SMCCC_1_2_ARGS == 17U, "x1..x17");
	static_assert(SMCCC_1_2_RETS == 18U, "x0..x17");
	for (index_t i = 0U; i < SMCCC_1_2_ARGS; i++) {
		args[i] = (uint64_t)current->vcpu_regs_gpr.x[i + 1U];
	}

	smccc_1_2_call(fn_id, &args, &rets, false);

	for (index_t i = 0U; i < SMCCC_1_2_RETS; i++) {
		current->vcpu_regs_gpr.x[i] = (register_t)rets[i];
	}
	handled = true;

out:
	return handled;
}
