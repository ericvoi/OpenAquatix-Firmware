/*
 * bulk_main.c
 *
 *  Created on: Nov 26, 2026
 *      Author: ericv
 *
 * Copyright (c) 2026 OpenAquatix Contributors
 * SPDX-License-Identifier: MIT
 */

/*
 * The BULK task manages a multiplexed bidirectional USB bulk vendor interface.
 * Every packet is a known size, and starts with a header (BulkItfOverhead_t)
 * that describes which specific interface the packet is for.
 *
 * On RX, IN packets are routed into the BULK buffer and a task is optionally
 * notified.
 *
 * Any task can write data on an OUT interface (multiple tasks can share 1 OUT)
 * and the data is sent to the host if the host is subscribed
 */

/* Private includes ----------------------------------------------------------*/

#include "bulk_main.h"
#include "bulk_itf_internal.h"
#include "usb_main.h"
#include "cfg_main.h"
#include "error_manager.h"
#include "number_utils.h"
#include "cmsis_os.h"
#include "tusb.h"
#include <stdbool.h>

/* Private typedef -----------------------------------------------------------*/



/* Private define ------------------------------------------------------------*/

// Poll period while RX is stalled on an exhausted packet pool
#define RX_STALL_RETRY_MS             5

/* Private macro -------------------------------------------------------------*/



/* Private variables ---------------------------------------------------------*/

static bool rx_stalled = false;
static uint32_t next_wait_ms = osWaitForever;

/* Private function prototypes -----------------------------------------------*/

static void handleThreadFlags(void);
static void readRxPackets(void);
static void sendTxPackets(void);
static void handleUnmount(void);
static void resetTask(void);

/* Exported function definitions ---------------------------------------------*/

void BULK_StartTask(void* argument)
{
  (void) (argument);
  Error_RegisterTask("BULK");

  BulkItf_Init();

  Error_ParameterRegistrationComplete();

  CFG_WaitLoadComplete();

  resetTask();
  for (;;) {
    handleThreadFlags();
    if (Error_CheckModuleReset() == TASK_RESET) {
      resetTask();
    }
    Error_ResetAbortFlag();
  }
}

/* Private function definitions ----------------------------------------------*/

static void handleThreadFlags(void)
{
  uint32_t flags = osThreadFlagsWait(BULK_EVT_ALL, osFlagsWaitAny, next_wait_ms);

  if (flags == (uint32_t) osFlagsErrorTimeout || flags == (uint32_t) osFlagsErrorResource) {
    flags = 0; // Woken by the flush timer or RX stall retry, not an event
  }
  else if (flags & osFlagsError) {
    REGISTER_ERROR(ERROR_FLAGS_RUNNING);
    return;
  }

  if (flags & BULK_EVT_UNMOUNT) handleUnmount();

  // Every wake can make TX progress (packet sent, packet queued, partial gone
  // stale), and sending first frees slots for RX. As such, BULK_EVT_TX_CPLT is
  // basically calling the logic below (as does every other time this task is 
  // woken)
  next_wait_ms = BulkItf_FlushStale();
  sendTxPackets();

  if ((flags & BULK_EVT_RX_CPLT) || rx_stalled) readRxPackets();

  if (rx_stalled) next_wait_ms = MIN(next_wait_ms, RX_STALL_RETRY_MS);
}

static void readRxPackets(void)
{
  rx_stalled = false;

  while (tud_vendor_n_available(VENDOR_ITF_BULK) >= BULK_PKT_SIZE) {
    void* buf = BulkItf_RxBegin();
    if (buf == NULL) {
      rx_stalled = true;
      return;
    }
    BulkItf_RxCommit(tud_vendor_n_read(VENDOR_ITF_BULK, buf, BULK_PKT_SIZE));
  }
}

static void sendTxPackets(void)
{
  if (tud_vendor_n_mounted(VENDOR_ITF_BULK) == false) return;

  bool wrote = false;
  bool short_write = false;
  while (tud_vendor_n_write_available(VENDOR_ITF_BULK) >= BULK_PKT_SIZE) {
    const void* pkt = BulkItf_TxPeek();
    if (pkt == NULL) break;

    // Only BULK writes to this itf, so the space checked above cannot shrink
    uint32_t n = tud_vendor_n_write(VENDOR_ITF_BULK, pkt, BULK_PKT_SIZE);
    BulkItf_TxPop();
    wrote = true;

    if (n != BULK_PKT_SIZE) {
      short_write = true;
      break;
    }
  }

  if (wrote) tud_vendor_n_write_flush(VENDOR_ITF_BULK);
  if (short_write) REGISTER_ERROR(ERROR_BULK_USB_FRAMING);
}

static void handleUnmount(void)
{
  BulkItf_Disconnect();
  rx_stalled = false;
}

static void resetTask(void)
{
  rx_stalled = false;
  next_wait_ms = osWaitForever;
}
