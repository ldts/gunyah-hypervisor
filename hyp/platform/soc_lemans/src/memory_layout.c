// © 2024 Qualcomm Innovation Center, Inc. All rights reserved.
//
// SPDX-License-Identifier: BSD-3-Clause

#include <hyptypes.h>

#include <platform_memory_layout.h>
#include <util.h>

// Everything in the 36-bit physical address space that is not EVK DDR (see
// lemans_ddr_banks in boot.c). The holes in the low DDR are firmware
// carve-outs, mapped to the HLOS as Device memory like the rest.
static phys_range_t platform_device_layouts[] = {
	{ 0x000000000U, 0x080000000U }, { 0x0bee00000U, 0x001200000U },
	{ 0x0cfd00000U, 0x000300000U }, { 0x0d1900000U, 0x001c00000U },
	{ 0x400000000U, 0x500000000U }, { 0xc00000000U, 0x100000000U },
	{ 0xf54100000U, 0x0abf00000U },
};

const phys_range_t *
platform_get_device_layouts(count_t *count)
{
	const phys_range_t *layouts;

	layouts = platform_device_layouts;
	*count	= (count_t)util_array_size(platform_device_layouts);

	return layouts;
}
