// Copyright © Qualcomm Technologies, Inc. and/or its subsidiaries.
//
// SPDX-License-Identifier: BSD-3-Clause

#include <hypconstants.h>

#include <asm/asm_defs.inc>

const64 soc_lemans_hyp_arg0

	.section .text.boot
function __entry_el2, section=nosection
	// Enable I-cache
	abs64	x10, 0x30401800
	msr	SCTLR_EL2, x10
	adrl	x1, soc_lemans_hyp_arg0
	str	x0, [x1]

	// Get a 256-bit random seed into x0..x3 from the SoC TRNG (the
	// A78AE has no RNDR). The MMU is off, so these are Device accesses.
	// A word the TRNG does not deliver in time is taken from the counter
	// instead, so that a TRNG left disabled does not hang the boot
	// before the UART is up.
	abs64	x10, PLATFORM_TRNG_BASE
	mov	x12, #8
	mov	x13, xzr
local get_word:
	mov	x14, #0x20000
local poll:
	ldr	w11, [x10, #4]		// STATUS
	tbnz	w11, #0, LOCAL(data)	// DATA_AVAIL
	subs	x14, x14, #1
	b.ne	LOCAL(poll)
	mrs	x11, CNTPCT_EL0
	b	LOCAL(mix)
local data:
	ldr	w11, [x10]		// DATA_OUT
local mix:
	eor	x13, x11, x13, lsl #32
	sub	x12, x12, #1
	tst	x12, #1
	b.ne	LOCAL(get_word)
	// Two words collected in x13; shift them down the seed registers
	mov	x0, x1
	mov	x1, x2
	mov	x2, x3
	mov	x3, x13
	mov	x13, xzr
	cbnz	x12, LOCAL(get_word)

	b	aarch64_init
function_end __entry_el2

function soc_lemans_entry_cold_secondary
	b	aarch64_secondary_init
function_end soc_lemans_entry_cold_secondary

function soc_lemans_entry_warm
	b	aarch64_warm_init
function_end soc_lemans_entry_warm
