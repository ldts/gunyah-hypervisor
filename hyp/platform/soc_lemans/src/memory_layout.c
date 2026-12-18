// © 2024 Qualcomm Innovation Center, Inc. All rights reserved.
//
// SPDX-License-Identifier: BSD-3-Clause

#include <hyptypes.h>

#include <platform_memory_layout.h>
#include <util.h>

// The SoC's MMIO, all of it below 4 GiB (the PCIe windows included), and the
// holes in the low DDR, which are firmware carve-outs (see lemans_ddr_banks
// in boot.c); they are mapped to the HLOS as Device memory. Above 4 GiB there
// is only DDR: the resource manager places the HLOS's virtual devices (the
// PV time info area) in the free IPA space there, which must not be mapped
// to the HLOS as devices.
static phys_range_t platform_device_layouts[] = {
	{ 0x000000000U, 0x080000000U },
	{ 0x0bee00000U, 0x001200000U },
	{ 0x0cfd00000U, 0x000300000U },
	{ 0x0d1900000U, 0x001c00000U },
};

const phys_range_t *
platform_get_device_layouts(count_t *count)
{
	const phys_range_t *layouts;

	layouts = platform_device_layouts;
	*count	= (count_t)util_array_size(platform_device_layouts);

	return layouts;
}
