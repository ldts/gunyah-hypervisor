// Copyright © Qualcomm Technologies, Inc. and/or its subsidiaries.
//
// SPDX-License-Identifier: BSD-3-Clause

#include <hyptypes.h>

#include <psci.h>
#include <qcbor.h>
#include <smccc.h>

#include "event_handlers.h"
#include "psci_smc.h"

void
soc_lemans_handle_power_system_off(void)
{
	uint64_t hyp_args[6] = { 0 };
	uint64_t hyp_ret[4]  = { 0 };

	smccc_function_id_t fn_id = smccc_create_fn_id(
		PSCI_FUNCTION_SYSTEM_OFF, SMCCC_OWNER_ID_STANDARD, false, true);

	smccc_1_1_call(fn_id, &hyp_args, &hyp_ret, NULL, CLIENT_ID_HYP, false);
}

// Only the HLOS resets the system (its vCPUs are critical), and it owns the
// device: pass its SYSTEM_RESET and SYSTEM_RESET2 to the firmware, which
// returns only if it refuses them
bool
soc_lemans_handle_power_system_reset(uint64_t reset_type, uint64_t cookie,
				     error_t *error)
{
	if (reset_type == PSCI_REQUEST_SYSTEM_RESET) {
		*error = psci_smc_system_reset();
	} else {
		bool is_64 = (reset_type & PSCI_REQUEST_SYSTEM_RESET2_64) != 0U;
		uint64_t hyp_args[6] = {
			is_64 ? (reset_type & ~PSCI_REQUEST_SYSTEM_RESET2_64)
			      : (uint32_t)reset_type,
			is_64 ? cookie : (uint32_t)cookie,
		};
		uint64_t hyp_ret[4] = { 0 };

		smccc_function_id_t fn_id = smccc_create_fn_id(
			PSCI_FUNCTION_SYSTEM_RESET2, SMCCC_OWNER_ID_STANDARD,
			is_64, true);
		smccc_1_1_call(fn_id, &hyp_args, &hyp_ret, NULL, CLIENT_ID_HYP,
			       false);
		*error = ((int32_t)hyp_ret[0] == PSCI_RET_INVALID_PARAMETERS)
				 ? ERROR_ARGUMENT_INVALID
				 : ERROR_UNIMPLEMENTED;
	}

	return true;
}
