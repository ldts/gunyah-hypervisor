// © 2021 Qualcomm Innovation Center, Inc. All rights reserved.
//
// SPDX-License-Identifier: BSD-3-Clause

#include <assert.h>
#include <hyptypes.h>
#include <string.h>

#include <atomic.h>
#include <hyp_aspace.h>
#include <panic.h>
#include <partition.h>
#include <pgtable.h>
#include <preempt.h>
#include <qcbor.h>
#include <spinlock.h>

#include "event_handlers.h"
#include "uart.h"

static soc_lemans_uart_t *uart;
static spinlock_t	  uart_lock;

#define GENI_M_CMD_DONE	   ((uint32_t)1U << 0)
#define GENI_M_CMD_ABORT   ((uint32_t)1U << 5)
#define GENI_M_CMD_ACTIVE  ((uint32_t)1U << 0)
#define GENI_M_ABORT_REQ   ((uint32_t)1U << 1)
#define GENI_TX_FIFO_WM	   ((uint32_t)1U << 30)
#define GENI_UART_START_TX ((uint32_t)1U << 27)
#define GENI_POLL_LIMIT	   100000U

// Wait for an M_IRQ_STATUS bit, bounded so that a UART reprogrammed by the
// HLOS can never hang the hypervisor
static bool
uart_wait(uint32_t bits)
{
	count_t i;

	for (i = 0U; i < GENI_POLL_LIMIT; i++) {
		if ((atomic_load_relaxed(&uart->m_irq_status) & bits) != 0U) {
			break;
		}
	}

	return i < GENI_POLL_LIMIT;
}

static void
uart_abort_tx(void)
{
	atomic_store_relaxed(&uart->m_cmd_ctrl, GENI_M_ABORT_REQ);
	(void)uart_wait(GENI_M_CMD_ABORT);
	atomic_store_relaxed(&uart->m_irq_clear,
			     GENI_M_CMD_ABORT | GENI_M_CMD_DONE);
}

// One byte per GENI UART TX command, polled (as Xen's geni-uart driver)
static void
uart_putc(const char c)
{
	atomic_store_relaxed(&uart->tx_trans_len, 1U);
	atomic_store_relaxed(&uart->m_cmd0, GENI_UART_START_TX);

	if (uart_wait(GENI_TX_FIFO_WM)) {
		atomic_store_relaxed(&uart->tx_fifo, (uint32_t)(uint8_t)c);
		atomic_store_relaxed(&uart->m_irq_clear, GENI_TX_FIFO_WM);
		if (!uart_wait(GENI_M_CMD_DONE)) {
			uart_abort_tx();
		}
	}

	atomic_store_relaxed(&uart->m_irq_clear,
			     GENI_M_CMD_DONE | GENI_TX_FIFO_WM);
}

static char *banner = "[HYP] ";

static void
uart_write(const char *out, size_t size)
{
	size_t	       remain = size;
	static rsize_t blen   = (rsize_t)-1U;
	const char    *pos    = out;

	if (blen == (rsize_t)-1U) {
		blen = util_strnlen(banner, 16U);
	}
	for (size_t i = 0; i < blen; i++) {
		uart_putc(banner[i]);
	}

	while (remain > 0) {
		char c;

		if (*pos == '\n') {
			c = '\r';
			uart_putc(c);
		}

		c = *pos;
		uart_putc(c);
		pos++;
		remain--;
	}

	uart_putc('\n');
}

void
soc_lemans_console_puts(const char *msg)
{
	spinlock_acquire(&uart_lock);
	if (uart != NULL) {
		uart_write(msg, util_strnlen(msg, 79U));
	}
	spinlock_release(&uart_lock);
}

void
soc_lemans_handle_log_message(trace_id_t id, const char *str)
{
#if defined(VERBOSE) && VERBOSE
	(void)id;

	soc_lemans_console_puts(str);
#else
	if ((id == TRACE_ID_WARN) || (id == TRACE_ID_PANIC) ||
	    (id == TRACE_ID_ASSERT_FAILED) ||
#if defined(INTERFACE_TESTS)
	    (id == TRACE_ID_TEST) ||
#endif
	    (id == TRACE_ID_DEBUG)) {
		soc_lemans_console_puts(str);
	}
#endif
}

void
soc_lemans_uart_init(void)
{
	spinlock_init(&uart_lock);

	virt_range_result_t range = hyp_aspace_allocate(PLATFORM_UART_SIZE);
	if (range.e != OK) {
		panic("uart: Address allocation failed.");
	}

	pgtable_hyp_start();

	// Map UART
	uart	    = (soc_lemans_uart_t *)range.r.base;
	error_t ret = pgtable_hyp_map(partition_get_private(), (uintptr_t)uart,
				      PLATFORM_UART_SIZE, PLATFORM_UART_BASE,
				      PGTABLE_HYP_MEMTYPE_NOSPEC_NOCOMBINE,
				      PGTABLE_ACCESS_RW,
				      VMSA_SHAREABILITY_NON_SHAREABLE);
	if (ret != OK) {
		panic("uart: Mapping failed.");
	}

	pgtable_hyp_commit();

	// The firmware leaves the SE in UART mode at 115200; stop a transfer
	// it left running, set up the TX packing (one byte per FIFO word) and
	// the TX watermark.
	if ((atomic_load_relaxed(&uart->status) & GENI_M_CMD_ACTIVE) != 0U) {
		uart_abort_tx();
	}
	atomic_store_relaxed(&uart->m_irq_clear, GENI_M_CMD_DONE |
							 GENI_M_CMD_ABORT |
							 GENI_TX_FIFO_WM);
	atomic_store_relaxed(&uart->tx_packing_cfg0, 0xfU);
	atomic_store_relaxed(&uart->tx_packing_cfg1, 0U);
	atomic_store_relaxed(&uart->tx_watermark, 2U);
}
