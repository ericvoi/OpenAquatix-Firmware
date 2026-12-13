/*
 * bulk_itf.c
 *
 *  Created on: Nov 26, 2026
 *      Author: ericv
 *
 * Copyright (c) 2026 OpenAquatix Contributors
 * SPDX-License-Identifier: MIT
 */

/* Private includes ----------------------------------------------------------*/

#include "bulk_itf_internal.h"
#include "bulk_buf.h"
#include "bulk_main.h"
#include "hil_main.h"
#include "error_manager.h"
#include "number_utils.h"
#include "cmsis_os.h"
#include "main.h"
#include <string.h>
#include <stdbool.h>

/* Private typedef -----------------------------------------------------------*/

typedef enum {
  BULK_ITF_IN,        // Host to modem, consumed by a task
  BULK_ITF_OUT_BUF,   // Modem to host, packets filled across sends
  BULK_ITF_OUT_NBUF,  // Modem to host, each send starts a new packet
  BULK_ITF_CTRL       // Host to modem, consumed by the bulk layer itself
} BulkItfType_t;

typedef struct BulkItfInfo_s BulkItfInfo_t;

// Runs with itf->mutex held. Builds packets in itf->in_progress_slot and hands
// finished ones to queueTx
typedef void (*BulkPacketHandler_t)(BulkInterfaceIds_t id, BulkItfInfo_t* itf, const void* data, uint16_t data_len);

// One set of descriptors/parameters for all types of interfaces to reduce
// complexity
struct BulkItfInfo_s {
  const BulkItfType_t type;
  // Decides whether a packet should be sent out (does the host care?)
  // Only BULK writes this -> read lock-free by senders
  volatile bool subscribed;
  // SPSC FIFO of slot indices. As large as the pool, so it cannot overflow
  uint8_t fifo_order[BULK_BUF_SIZE_PKTS];
  volatile uint8_t fifo_write; // idx in fifo_order
  volatile uint8_t fifo_read; // idx in fifo_order
  // OUT only since multiple tasks can write to one OUT itf like debug
  osMutexId_t mutex;
  // Function used to add data to packet. See defaultBulkPacketHandler for reference implementation
  const BulkPacketHandler_t addToPacket;
  // Packet being built. Used within a send by OUT_NBUF, across sends by OUT_BUF
  uint16_t bytes_added; // Tracks the number of bytes added to a staged packet. Includes overhead
  uint16_t in_progress_slot; // The slot number that is in progress
  bool partial_pkt; // in_progress_slot holds an unfinished packet
  uint64_t last_modified_timestamp; // Using 64 bit HAL time (1ms)
  const uint16_t flush_interval;
  // For IN interfaces to notify that data has been received
  const osThreadId_t* thread_id;
  const uint32_t thread_flag;
};

_Static_assert(NUM_BULK_ITFS <= 32, "Subscription mask is a uint32_t");
_Static_assert(BULK_BUF_SIZE_PKTS <= (1U << 15), "FIFO counters are uint16_t");

/* Private define ------------------------------------------------------------*/

#define ITF_MUTEX_TIMEOUT                 20 // Relatively small value to catch cases where a task is hogging the CPU such as during decoding

/* Private macro -------------------------------------------------------------*/

#define ITF_COMMON_INIT                   .subscribed = false, \
                                          .fifo_write = 0, \
                                          .fifo_read = 0, \
                                          .mutex = NULL, \
                                          .bytes_added = 0, \
                                          .in_progress_slot = 0, \
                                          .partial_pkt = false, \
                                          .last_modified_timestamp = 0

// Set thread to NULL to not notify any task when data received
#define NEW_IN_ITF(thread, notify_flag)   .type = BULK_ITF_IN, \
                                          ITF_COMMON_INIT, \
                                          .addToPacket = NULL, \
                                          .flush_interval = 0, \
                                          .thread_id = &thread, \
                                          .thread_flag = notify_flag

#define NEW_OUT_BUF_ITF(send_handler, flush_int) .type = BULK_ITF_OUT_BUF, \
                                          ITF_COMMON_INIT, \
                                          .addToPacket = send_handler, \
                                          .flush_interval = flush_int, \
                                          .thread_id = NULL, \
                                          .thread_flag = 0

#define NEW_OUT_NBUF_ITF(send_handler)    .type = BULK_ITF_OUT_NBUF, \
                                          ITF_COMMON_INIT, \
                                          .addToPacket = send_handler, \
                                          .flush_interval = 0, \
                                          .thread_id = NULL, \
                                          .thread_flag = 0

#define NEW_CTRL_ITF()                    .type = BULK_ITF_CTRL, \
                                          ITF_COMMON_INIT, \
                                          .addToPacket = NULL, \
                                          .flush_interval = 0, \
                                          .thread_id = NULL, \
                                          .thread_flag = 0

/* Private function prototypes -----------------------------------------------*/

// Declared ahead of itf_info since the table references them

// Handles both buffered and unbuffered interfaces
static void defaultBulkPacketHandler(BulkInterfaceIds_t id, BulkItfInfo_t* itf, const void* data, uint16_t data_len);
static void hilTxPacketHandler(BulkInterfaceIds_t id, BulkItfInfo_t* itf, const void* data, uint16_t data_len);
static void dbgPacketBuilder(BulkInterfaceIds_t id, BulkItfInfo_t* itf, const void* data, uint16_t data_len);

static inline bool isOutItf(const BulkItfInfo_t* itf);
static bool fifoPush(BulkItfInfo_t* itf, uint8_t slot);
static uint8_t fifoPeek(const BulkItfInfo_t* itf, uint8_t* slot);
static void fifoPop(BulkItfInfo_t* itf);
static void queueTx(BulkItfInfo_t* itf);
static void handleCtrlPkt(BulkInterfaceIds_t id, const uint8_t* payload);
static void setSubscriptions(uint32_t mask);
static void unsubscribe(BulkItfInfo_t* itf);

/* Private variables ---------------------------------------------------------*/

extern osThreadId_t bulk_taskHandle;
extern osThreadId_t hil_taskHandle;

static BulkItfInfo_t itf_info[NUM_BULK_ITFS] = {
  [BULK_ITF_SUB] = {
    NEW_CTRL_ITF()
  },
  [BULK_ITF_HIL_TX] = {
    NEW_OUT_BUF_ITF(hilTxPacketHandler, 5)
  },
  [BULK_ITF_HIL_RX] = {
    NEW_IN_ITF(hil_taskHandle, HIL_EVT_STREAM_RX_RDY)
  },
  [BULK_ITF_HIL_CTRL_IN] = {
    NEW_IN_ITF(hil_taskHandle, HIL_EVT_CONTROL_CMD)
  },
  [BULK_ITF_HIL_CTRL_OUT] = {
    NEW_OUT_NBUF_ITF(defaultBulkPacketHandler)
  },
  [BULK_ITF_DBG] = {
    NEW_OUT_BUF_ITF(dbgPacketBuilder, 200)
  },
  [BULK_ITF_PB] = {
    NEW_OUT_BUF_ITF(defaultBulkPacketHandler, 10)
  },
  [BULK_ITF_BB] = {
    NEW_OUT_BUF_ITF(defaultBulkPacketHandler, 10)
  }
};

static uint8_t rx_slot = 0;
static bool rx_pending = false;           // rx_slot handed out by RxBegin
static BulkItfInfo_t* tx_itf = NULL;      // Itf whose packet TxPeek returned

/* Exported function definitions ---------------------------------------------*/

void BulkItf_Init(void)
{
  BulkBuf_Init();

  for (uint16_t i = 0; i < NUM_BULK_ITFS; i++) {
    BulkItfInfo_t* itf = &itf_info[i];
    itf->subscribed = false;
    itf->fifo_write = 0;
    itf->fifo_read = 0;
    itf->bytes_added = 0;
    itf->partial_pkt = false;
    itf->last_modified_timestamp = 0;
    switch (itf->type) {
      case BULK_ITF_IN:
        if (itf->thread_id != NULL && ! NumberUtils_IsPowerOf2(itf->thread_flag))
          REGISTER_ERROR(ERROR_BULK_ITF_INIT);
        break;
      case BULK_ITF_CTRL:
        break;
      case BULK_ITF_OUT_BUF:
        if (itf->flush_interval == 0)
          REGISTER_ERROR(ERROR_BULK_ITF_INIT);
        // Fall-through
      case BULK_ITF_OUT_NBUF:
        if (itf->addToPacket == NULL)
          REGISTER_ERROR(ERROR_BULK_ITF_INIT);
        if (itf->mutex != NULL)
          REGISTER_ERROR(ERROR_MUTEX_INITIALIZATION);
        itf->mutex = osMutexNew(NULL);
        if (itf->mutex == NULL)
          REGISTER_ERROR(ERROR_MUTEX_INITIALIZATION);
        break;
      default:
        REGISTER_ERROR(ERROR_BULK_ITF_INIT);
    }
  }

  rx_pending = false;
  tx_itf = NULL;
}

void BulkItf_Send(BulkInterfaceIds_t id, const void* data, uint16_t data_len)
{
  if (id >= NUM_BULK_ITFS) {
    REGISTER_ERROR(ERROR_INVALID_BULK_ITF);
    return;
  }
  if (isOutItf(&itf_info[id]) == false) {
    REGISTER_ERROR(ERROR_INVALID_BULK_ITF);
    return;
  }
  BulkItfInfo_t* itf = &itf_info[id];

  // Lock-free early out so publishing on an itf nobody listens to is cheap
  // IsSubscribed exists in case of heavy formatting
  if (itf->subscribed == false)
    return;

  if (osMutexAcquire(itf->mutex, ITF_MUTEX_TIMEOUT) != osOK) {
    REGISTER_ERROR(ERROR_MUTEX_TIMEOUT);
    return;
  }

  // Checked again under the lock since unsubscribe() can clear the flag, but
  // must hold the mutex to do so. Extra, but cheap
  bool sent = itf->subscribed;
  if (sent)
    itf->addToPacket(id, itf, data, data_len);

  osMutexRelease(itf->mutex);

  // Either a packet was queued (BULK sends it) or a partial packet was started
  // (BULK must re-arm its flush timer), so always wake BULK
  if (sent)
    osThreadFlagsSet(bulk_taskHandle, BULK_EVT_TX_PENDING);
}

bool BulkItf_IsSubscribed(BulkInterfaceIds_t id)
{
  if (id >= NUM_BULK_ITFS) {
    REGISTER_ERROR_NON_VOID(ERROR_INVALID_BULK_ITF, false);
    return false;
  }
  if (isOutItf(&itf_info[id]) == false) {
    REGISTER_ERROR_NON_VOID(ERROR_INVALID_BULK_ITF, false);
    return false;
  }
  // No lock necessary since just reading data written by one source and
  // there is no requirement for this to be completely synced with the host
  return itf_info[id].subscribed;
}

uint8_t BulkItf_Peek(BulkInterfaceIds_t id, const void** payload)
{
  // A NULL payload is still a valid option to get the total number of slots
  if (payload != NULL)
    *payload = NULL;
  if (id >= NUM_BULK_ITFS) {
    REGISTER_ERROR_NON_VOID(ERROR_INVALID_BULK_ITF, 0);
    return 0;
  }
  if (itf_info[id].type != BULK_ITF_IN) {
    REGISTER_ERROR_NON_VOID(ERROR_INVALID_BULK_ITF, 0);
    return 0;
  }

  uint8_t slot;
  uint8_t count = fifoPeek(&itf_info[id], &slot);
  if (count != 0 && payload != NULL)
    *payload = (const uint8_t*) BulkBuf_Ptr(slot) + BULK_ITF_OVERHEAD_SIZE;

  return count;
}

void BulkItf_Pop(BulkInterfaceIds_t id)
{
  if (id >= NUM_BULK_ITFS) {
    REGISTER_ERROR(ERROR_INVALID_BULK_ITF);
    return;
  }
  if (itf_info[id].type != BULK_ITF_IN) {
    REGISTER_ERROR(ERROR_INVALID_BULK_ITF);
    return;
  }

  uint8_t slot;
  if (fifoPeek(&itf_info[id], &slot) == 0) {
    REGISTER_ERROR(ERROR_BULK_ITF_GENERAL);
    return; // Nothing to read
  }

  fifoPop(&itf_info[id]);
}

void* BulkItf_RxBegin(void)
{
  // Reuse a buffer that was never committed rather than leak it
  if (rx_pending) {
    REGISTER_ERROR_NON_VOID(ERROR_BULK_RX_UNCOMMITTED, BulkBuf_Ptr(rx_slot));
    return BulkBuf_Ptr(rx_slot);
  }

  void* buf = BulkBuf_Alloc(&rx_slot);
  rx_pending = buf != NULL;
  return buf;
}

void BulkItf_RxCommit(uint32_t len)
{
  if (rx_pending == false)
    return;
  rx_pending = false;

  if (len != BULK_PKT_SIZE) {
    BulkBuf_Free(rx_slot);
    REGISTER_ERROR(ERROR_BULK_USB_FRAMING);
    return;
  }

  const uint8_t* pkt = BulkBuf_Ptr(rx_slot);
  BulkItfOverhead_t id;
  memcpy(&id, pkt, sizeof(id));
  BulkItfInfo_t* itf = (id < NUM_BULK_ITFS) ? &itf_info[id] : NULL;

  // Valid CTRL/subscription packet
  if (itf != NULL && itf->type == BULK_ITF_CTRL) {
    handleCtrlPkt((BulkInterfaceIds_t) id, pkt + BULK_ITF_OVERHEAD_SIZE);
    BulkBuf_Free(rx_slot);
    return;
  }

  // Invalid itf for IN or itf rejects new packet
  // No IN packet can be ignored. TODO: Some IN subscriptions?
  if (itf == NULL || itf->type != BULK_ITF_IN || fifoPush(itf, rx_slot) == false) {
    BulkBuf_Free(rx_slot);
    REGISTER_ERROR(ERROR_BULK_RX_DROPPED);
    return;
  }

  if (itf->thread_id != NULL && *itf->thread_id != NULL)
    osThreadFlagsSet(*itf->thread_id, itf->thread_flag);
}

const void* BulkItf_TxPeek(void)
{
  // Drained in id order. Order is only preserved within an itf
  // This assumes that there is no itf that buffers within the bulk buf, which
  // is assumed since the host has no way of maintaining a buffer amount within
  // the bulk buf. For this to work well, the number of outbulk packets should 
  // go to 0 occasionally.
  for (uint16_t i = 0; i < NUM_BULK_ITFS; i++) {
    BulkItfInfo_t* itf = &itf_info[i];
    uint16_t slot;
    if (isOutItf(itf) && fifoPeek(itf, &slot) != 0) {
      tx_itf = itf;
      return BulkBuf_Ptr(slot);
    }
  }

  tx_itf = NULL;
  return NULL;
}

// TxPeek remembers the last interface sent on, but cannot pop itself as the
// ptr it returns is still valid after the function returns since its contents
// must be copied
void BulkItf_TxPop(void)
{
  if (tx_itf == NULL)
    return;

  fifoPop(tx_itf);
  tx_itf = NULL;
}

uint32_t BulkItf_FlushStale(void)
{
  uint32_t next_ms = osWaitForever;

  for (uint16_t i = 0; i < NUM_BULK_ITFS; i++) {
    BulkItfInfo_t* itf = &itf_info[i];
    if (itf->type != BULK_ITF_OUT_BUF)
      continue;

    // Retry shortly rather than block BULK on a sender holding this itf
    if (osMutexAcquire(itf->mutex, 0) != osOK) {
      next_ms = MIN(next_ms, 1);
      continue;
    }

    if (itf->partial_pkt) {
      uint64_t age = HAL_AbsoluteTimestamp() - itf->last_modified_timestamp;
      if (age < itf->flush_interval) {
        next_ms = MIN(next_ms, (uint32_t) (itf->flush_interval - age));
      }
      else {
        // Packets are always BULK_PKT_SIZE on the wire, so zero the unused tail
        uint8_t* pkt = BulkBuf_Ptr(itf->in_progress_slot);
        memset(&pkt[itf->bytes_added], 0, BULK_PKT_SIZE - itf->bytes_added);
        queueTx(itf);
      }
    }

    osMutexRelease(itf->mutex);
  }

  return next_ms;
}

void BulkItf_Disconnect(void)
{
  for (uint16_t i = 0; i < NUM_BULK_ITFS; i++) {
    if (isOutItf(&itf_info[i]))
      unsubscribe(&itf_info[i]);
  }

  tx_itf = NULL;
  if (rx_pending) {
    rx_pending = false;
    BulkBuf_Free(rx_slot);
  }
}

/* Private function definitions ----------------------------------------------*/

static inline bool isOutItf(const BulkItfInfo_t* itf)
{
  return itf->type == BULK_ITF_OUT_BUF || itf->type == BULK_ITF_OUT_NBUF;
}

// Mutex must be held by caller if applicable (OUT itf)
static bool fifoPush(BulkItfInfo_t* itf, uint8_t slot)
{
  uint8_t wr = itf->fifo_write;
  if ((uint8_t) (wr - itf->fifo_read) >= BULK_BUF_SIZE_PKTS)
    return false;

  itf->fifo_order[wr & BULK_BUF_PKT_MASK] = slot;
  // Packet and FIFO entry must be visible before the new write counter
  __DMB();
  itf->fifo_write = wr + 1;
  return true;
}

// Returns the number of queued packets and the oldest one's slot
static uint8_t fifoPeek(const BulkItfInfo_t* itf, uint8_t* slot)
{
  uint8_t rd = itf->fifo_read;
  uint8_t count = (uint8_t) (itf->fifo_write - rd);
  if (count == 0)
    return 0;

  // Read the entry (and later the packet) only after the counter publishing it
  __DMB();
  *slot = itf->fifo_order[rd & BULK_BUF_PKT_MASK];
  return count;
}

// Frees the oldest packet
static void fifoPop(BulkItfInfo_t* itf)
{
  uint8_t slot;
  if (fifoPeek(itf, &slot) == 0)
    return;

  // BulkBuf_Free's DMB also completes the entry read before the producer can
  // see the FIFO entry as reusable
  BulkBuf_Free(slot);
  itf->fifo_read++;
}

static void queueTx(BulkItfInfo_t* itf)
{
  uint16_t slot = itf->in_progress_slot;
  itf->bytes_added = 0;
  itf->partial_pkt = false;

  // Cannot fail while the FIFO is as large as the pool, but never leak a slot
  if (fifoPush(itf, slot) == false) {
    REGISTER_ERROR(ERROR_BULK_TX_DROPPED);
    BulkBuf_Free(slot);
  }
}

static void handleCtrlPkt(BulkInterfaceIds_t id, const uint8_t* payload)
{
  switch (id) {
    case BULK_ITF_SUB: {
      // Little-endian uint32_t: bit i subscribes OUT itf i
      uint32_t mask;
      memcpy(&mask, payload, sizeof(mask));
      setSubscriptions(mask);
      break;
    }
    default:
      REGISTER_ERROR(ERROR_UNHANDLED_CASE);
      break;
  }
}

// BULK task only
static void setSubscriptions(uint32_t mask)
{
  for (uint16_t i = 0; i < NUM_BULK_ITFS; i++) {
    BulkItfInfo_t* itf = &itf_info[i];
    if (isOutItf(itf) == false)
      continue;

    if ((mask >> i) & 1U)
      itf->subscribed = true;
    else if (itf->subscribed)
      unsubscribe(itf);
  }
}

// Drops everything the itf has buffered so nothing stale reaches the host later
static void unsubscribe(BulkItfInfo_t* itf)
{
  itf->subscribed = false;

  if (osMutexAcquire(itf->mutex, ITF_MUTEX_TIMEOUT) != osOK) {
    REGISTER_ERROR(ERROR_MUTEX_TIMEOUT);
    return;
  }
  if (itf->partial_pkt) {
    itf->partial_pkt = false;
    itf->bytes_added = 0;
    BulkBuf_Free(itf->in_progress_slot);
  }

  uint16_t slot;
  while (fifoPeek(itf, &slot) != 0)
    fifoPop(itf);
  
  osMutexRelease(itf->mutex);
}

static void defaultBulkPacketHandler(BulkInterfaceIds_t id, BulkItfInfo_t* itf, const void* data, uint16_t data_len)
{
  if (itf == NULL || (data == NULL && data_len != 0)) {
    REGISTER_ERROR(ERROR_NULL_PTR);
    return;
  }

  const uint8_t* src = (const uint8_t*) data;

  // Runs at least once so an empty send still starts (or touches) a packet
  do {
    uint8_t* pkt;
    if (itf->partial_pkt) {
      pkt = BulkBuf_Ptr(itf->in_progress_slot);
    }
    else {
      pkt = BulkBuf_Alloc(&itf->in_progress_slot);
      if (pkt == NULL) {
        REGISTER_ERROR(ERROR_BULK_BUF_OVERRUN);
        return;
      }
      BulkItfOverhead_t header = (BulkItfOverhead_t) id;
      memcpy(pkt, &header, sizeof(header));
      itf->bytes_added = BULK_ITF_OVERHEAD_SIZE;
      itf->partial_pkt = true;
    }

    uint16_t bytes_to_write = MIN(BULK_PKT_SIZE - itf->bytes_added, data_len);
    memcpy(&pkt[itf->bytes_added], src, bytes_to_write);
    src += bytes_to_write;
    data_len -= bytes_to_write;
    itf->bytes_added += bytes_to_write;
    itf->last_modified_timestamp = HAL_AbsoluteTimestamp();

    if (itf->bytes_added == BULK_PKT_SIZE || itf->type == BULK_ITF_OUT_NBUF)
      queueTx(itf);
  } while (data_len > 0);
}
