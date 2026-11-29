/*
 * bulk_buf.c
 *
 *  Created on: Nov 26, 2026
 *      Author: ericv
 * 
 * Copyright (c) 2026 OpenAquatix Contributors
 * SPDX-License-Identifier: MIT
 */

/* 
 * Buffer that stores packets for staging, tx, or rx. To transmit, a transmitter
 * first requests a staging packet from the bulk buffer and gets a pointer to
 * the start of the packet as well as the packet number. The transmitter then
 * writes to the packet, and, if there is sufficient data in the packet,
 * calls a flush on that packet
 */

/* Private includes ----------------------------------------------------------*/

#include "bulk_itf.h"
#include "error_manager.h"
#include "cmsis_os.h"
#include <string.h>
#include <stdbool.h>

/* Private typedef -----------------------------------------------------------*/

typedef enum __attribute__ ((__packed__)) {
  BUF_SLOT_EMPTY = 0,
  BUF_SLOT_STAGING,
  BUF_SLOT_RX,
  BUF_SLOT_TX
} BufferSlotType_t;

/* Private define ------------------------------------------------------------*/

#define BULK_BUF_MUTEX_TIMEOUT          20

/* Private macro -------------------------------------------------------------*/



/* Private variables ---------------------------------------------------------*/

// Guards states that can be modified by tasks other than BULK
static osMutexId_t bulk_buf_mutex = NULL; 

static uint8_t bulk_buf[BULK_BUF_SIZE_BYTES] = {0}; // The actual buffer for packets
static volatile uint16_t fifo_order[BULK_BUF_SIZE_PKTS] = {0}; // For TX, keeps track of when packets were added
static volatile BufferSlotType_t buf_slots[BULK_BUF_SIZE_PKTS] = {0}; // What occupies each slot
static volatile uint16_t fifo_head = 0;
static volatile uint16_t fifo_len = 0;

/* Private function prototypes -----------------------------------------------*/



/* Exported function definitions ---------------------------------------------*/

void BulkBuf_Init(void)
{
  memset(bulk_buf, 0, sizeof(bulk_buf));
  memset(fifo_order, 0, sizeof(fifo_order));
  for (uint16_t i = 0; i < BULK_BUF_SIZE_PKTS; i++)
    buf_slots[i] = BUF_SLOT_EMPTY;

  fifo_head = 0;
  fifo_len = 0;

  if (bulk_buf_mutex != NULL)
    REGISTER_ERROR(ERROR_MUTEX_INITIALIZATION);

  bulk_buf_mutex = osMutexNew(NULL);
  if (bulk_buf_mutex == NULL)
    REGISTER_ERROR(ERROR_MUTEX_INITIALIZATION);
}

void* BulkBuf_RequestNewSlot(uint16_t* idx)
{
  if (idx == NULL) return NULL;
  if (osMutexAcquire(bulk_buf_mutex, BULK_BUF_MUTEX_TIMEOUT) != osOK) {
    return NULL;
  }
  for (uint16_t i = 0; i < BULK_BUF_SIZE_PKTS; i++) {
    if (buf_slots[i] != BUF_SLOT_EMPTY) continue;
    buf_slots[i] = BUF_SLOT_STAGING;
    osMutexRelease(bulk_buf_mutex);
    *idx = i;
    return &bulk_buf[i * BULK_PKT_SIZE];
  }
  osMutexRelease(bulk_buf_mutex);
  return NULL;
}

void* BulkBuf_RequestSlotTx(uint16_t idx)
{
  if (idx >= BULK_BUF_SIZE_PKTS)
    return NULL;
  if (osMutexAcquire(bulk_buf_mutex, BULK_BUF_MUTEX_TIMEOUT) != osOK) 
    return NULL;
  if (buf_slots[idx] != BUF_SLOT_STAGING) {
    osMutexRelease(bulk_buf_mutex);
    return NULL;
  }

  osMutexRelease(bulk_buf_mutex);
  return &bulk_buf[idx * BULK_PKT_SIZE];
}

bool BulkBuf_FlushSlot(uint16_t idx)
{
  if (idx >= BULK_BUF_SIZE_PKTS)
    return false;
  if (osMutexAcquire(bulk_buf_mutex, BULK_BUF_MUTEX_TIMEOUT) != osOK) 
    return false;
  if (buf_slots[idx] != BUF_SLOT_STAGING) {
    osMutexRelease(bulk_buf_mutex);
    return false;
  }

  buf_slots[idx] = BUF_SLOT_TX;
  uint16_t write_idx = (fifo_head + fifo_len) % BULK_BUF_SIZE_PKTS;
  fifo_order[write_idx] = idx;
  fifo_len++;

  osMutexRelease(bulk_buf_mutex);
  return true;
}

// Lock-free since an RX slot is exclusively owned by its consumer when it is
// marked as BUF_SLOT_RX. No other allocation, task, etc. can touch the data
// inside
void* BulkBuf_RequestSlotRx(uint16_t idx)
{
  if (idx >= BULK_BUF_SIZE_PKTS)
    return NULL;
  if (buf_slots[idx] != BUF_SLOT_RX)
    return NULL;

  return &bulk_buf[idx * BULK_PKT_SIZE];
}

// Lock-free release by the owning consumer. A single byte store is atomic; an
// allocator scanning concurrently sees either RX (skips) or EMPTY (claims a
// slot the consumer is finished with)
void BulkBuf_ClearRxPkt(uint16_t idx)
{
  if (idx >= BULK_BUF_SIZE_PKTS)
    return;
  if (buf_slots[idx] != BUF_SLOT_RX)
    return;

  // Makes every payload access complete before slot reallocation is possible
  __DMB();
  buf_slots[idx] = BUF_SLOT_EMPTY;
}

/* Private function definitions ----------------------------------------------*/
