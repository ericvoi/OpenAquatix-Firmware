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

#include "bulk_itf.h"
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
  BULK_ITF_IN,
  BULK_ITF_OUT_BUF,
  BULK_ITF_OUT_NBUF
} BulkItfType_t;

// Inefficient and clumsy to have one info struct contain all information for
// all itf types, but the additional memory requirement is small compared to
// the main buffer size and 
typedef struct {
  BulkItfType_t type;
  bool subscribed;
  uint16_t fifo_order[BULK_BUF_SIZE_PKTS];
  volatile uint16_t fifo_write;
  volatile uint16_t fifo_read;
  // Function used to add data to packet
  void (*addToPacket)(BulkInterfaceIds_t, BulkItfInfo_t*, void*, uint16_t); // id, itf, data, data_len
  // Only used for buffered interfaces
  uint16_t bytes_added; // Tracks the number of bytes added to a staged packet
  uint16_t in_progress_slot; // The slot number that is in progress
  bool partial_pkt;
  uint64_t last_modified_timestamp;
  uint16_t flush_interval;
  // For IN interfaces to notify that data has been received
  osThreadId_t* thread_id;
  uint32_t thread_flag;
} BulkItfInfo_t;

/* Private define ------------------------------------------------------------*/

#define ITF_MUTEX_TIMEOUT                 20 // Relatively small value to catch cases where a task is hogging the CPU such as during decoding

/* Private macro -------------------------------------------------------------*/

// Set thread to NULL to not notify any task when data received
#define NEW_IN_ITF(thread, notify_flag)   .type = BULK_ITF_IN, \
                                          .subscribed = false, \
                                          .fifo_write = 0, \
                                          .fifo_read = 0, \
                                          .addToPacket = NULL, \
                                          .bytes_added = 0, \
                                          .in_progress_slot = 0, \
                                          .partial_pkt = false, \
                                          .last_modified_timestamp = 0, \
                                          .flush_interval = 0, \
                                          .thread_id = &thread, \
                                          .thread_flag = notify_flag

#define NEW_OUT_BUF_ITF(send_handler, flush_int) .type = BULK_ITF_OUT_BUF, \
                                          .subscribed = false, \
                                          .fifo_write = 0, \
                                          .fifo_read = 0, \
                                          .addToPacket = send_handler, \
                                          .bytes_added = 0, \
                                          .in_progress_slot = 0, \
                                          .partial_pkt = false, \
                                          .last_modified_timestamp = 0, \
                                          .flush_interval = flush_int, \
                                          .thread_id = NULL, \
                                          .thread_flag = 0

#define NEW_OUT_NBUF_ITF(send_handler)    .type = BULK_ITF_OUT_NBUF, \
                                          .subscribed = false, \
                                          .fifo_write = 0, \
                                          .fifo_read = 0, \
                                          .addToPacket = send_handler, \
                                          .bytes_added = 0, \
                                          .in_progress_slot = 0, \
                                          .partial_pkt = false, \
                                          .last_modified_timestamp = 0, \
                                          .flush_interval = 0, \
                                          .thread_id = NULL, \
                                          .thread_flag = 0


/* Private variables ---------------------------------------------------------*/

// Only guards for out interfaces since in interfaces must be readable by an interrupt
static osMutexId_t itf_mutex = NULL;

extern osThreadId_t bulk_taskHandle;
extern osThreadId_t hil_taskHandle;

static BulkItfInfo_t itf_info[NUM_BULK_ITFS] = {
  [BULK_ITF_SUB] = {
    NEW_IN_ITF(bulk_taskHandle, BULK_EVT_SUB)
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

/* Private function prototypes -----------------------------------------------*/

// Handles both buffered and not unbuffered interfaces
static void defaultBulkPacketHandler(BulkInterfaceIds_t id, BulkItfInfo_t* itf, void* data, uint16_t data_len);

/* Exported function definitions ---------------------------------------------*/

void BulkItf_Init(void)
{
  for (uint16_t i = 0; i < NUM_BULK_ITFS; i++) {
    BulkItfInfo_t* itf = &itf_info[i];
    itf->subscribed = false;
    itf->fifo_write = 0;
    itf->fifo_read = 0;
    itf->bytes_added = 0;
    itf->last_modified_timestamp = 0;
    for (uint16_t j = 0; j < BULK_BUF_SIZE_PKTS; j++)
      itf->fifo_order[j] = 0;
    switch (itf->type) {
      case BULK_ITF_IN:
        if (itf->thread_id != NULL && ! NumberUtils_IsPowerOf2(itf->thread_flag))
          REGISTER_ERROR(ERROR_BULK_ITF_INIT);
        break;
      case BULK_ITF_OUT_BUF:
        if (itf->flush_interval == 0)
          REGISTER_ERROR(ERROR_BULK_ITF_INIT);
        // Fall-through
      case BULK_ITF_OUT_NBUF:
        if (itf->addToPacket == NULL)
          REGISTER_ERROR(ERROR_BULK_ITF_INIT);
        break;
      default:
        REGISTER_ERROR(ERROR_BULK_ITF_INIT);
    }
  }

  if (itf_mutex != NULL)
    REGISTER_ERROR(ERROR_MUTEX_INITIALIZATION);

  itf_mutex = osMutexNew(NULL);
  if (itf_mutex == NULL)
    REGISTER_ERROR(ERROR_MUTEX_INITIALIZATION);
}

void BulkItf_Send(BulkInterfaceIds_t id, uint8_t* data, uint16_t data_len)
{
  if (id >= NUM_BULK_ITFS)
    REGISTER_ERROR(ERROR_INVALID_BULK_ITF);

  if (osMutexAcquire(itf_mutex, ITF_MUTEX_TIMEOUT) != osOK) {
    REGISTER_ERROR(ERROR_MUTEX_TIMEOUT);
    return;
  } 

  BulkItfInfo_t* itf = &itf_info[id];
  if (itf->subscribed == false) {
    osMutexRelease(itf_mutex);
    return;
  }
  if (itf->type != BULK_ITF_OUT_BUF && itf->type != BULK_ITF_OUT_NBUF)
    REGISTER_ERROR(ERROR_INVALID_BULK_ITF);

  if (itf->addToPacket == NULL)
    REGISTER_ERROR(ERROR_INVALID_BULK_ITF);

  itf->addToPacket(id, itf, data, data_len);

  osMutexRelease(itf_mutex);
}

bool BulkItf_Peek(BulkInterfaceIds_t id, void** data)
{
  if (id >= NUM_BULK_ITFS) {
    REGISTER_ERROR_NON_VOID(ERROR_INVALID_BULK_ITF, false);
    return false;
  }
  if (data == NULL)  {
    REGISTER_ERROR_NON_VOID(ERROR_INVALID_BULK_ITF, false);
    return false;
  }

  // No locks on IN
  BulkItfInfo_t* itf = &itf_info[id];
  if (itf->type != BULK_ITF_IN) {
    REGISTER_ERROR_NON_VOID(ERROR_INVALID_BULK_ITF, false);
    return false;
  }

  if (itf->fifo_read == itf->fifo_write) return false;

  uint16_t rd = itf->fifo_read & BULK_ITF_BUFFER_MASK;
  __DMB();
  *data = BulkBuf_RequestSlotRx(itf->fifo_order[rd]);

  return *data != NULL;
}

void BulkItf_ClearRxPkt(BulkInterfaceIds_t id)
{
  if (id >= NUM_BULK_ITFS) {
    REGISTER_ERROR(ERROR_INVALID_BULK_ITF);
    return;
  }

  BulkItfInfo_t* itf = &itf_info[id];
  if (itf->type != BULK_ITF_IN) {
    REGISTER_ERROR(ERROR_INVALID_BULK_ITF);
    return;
  }
  if (itf->fifo_read == itf->fifo_write) {
    REGISTER_ERROR(ERROR_BULK_ITF_GENERAL);
    return; // Nothing to read
  }
  uint16_t rd = itf->fifo_read & BULK_ITF_BUFFER_MASK;
  BulkBuf_ClearRxPkt(itf->fifo_order[rd]);
  itf->fifo_read++;
}

uint16_t BulkItf_NumRxPkts(BulkInterfaceIds_t id)
{
  if (id >= NUM_BULK_ITFS) {
    REGISTER_ERROR_NON_VOID(ERROR_INVALID_BULK_ITF, 0);
    return 0;
  }
  BulkItfInfo_t* itf = &itf_info[id];
  if (itf->type != BULK_ITF_IN) {
    REGISTER_ERROR_NON_VOID(ERROR_INVALID_BULK_ITF, 0);
    return 0;
  }

  return itf->fifo_write - itf->fifo_read;
}

/* Private function definitions ----------------------------------------------*/

static void defaultBulkPacketHandler(BulkInterfaceIds_t id, BulkItfInfo_t* itf, void* data, uint16_t data_len)
{
  if (itf == NULL || data == NULL)
    REGISTER_ERROR(ERROR_NULL_PTR);

  void* write_ptr = NULL;
  uint16_t slot;
  // Buffered interface so check if there is an existing partial packet
  if (itf->type == BULK_ITF_OUT_BUF) {
    if (itf->partial_pkt == true) {
      write_ptr = BulkBuf_RequestSlotTx(itf->in_progress_slot);
      slot = itf->in_progress_slot;
      if (write_ptr == NULL) {
        REGISTER_ERROR(ERROR_INVALID_BULK_ITF);
        return;
      }
    }
  }
  if (write_ptr == NULL) {
    write_ptr = BulkBuf_RequestNewSlot(&slot);
    if (write_ptr == NULL) {
      REGISTER_ERROR(ERROR_BULK_BUF_OVERRUN);
      return;
    }
    *((uint16_t*) write_ptr) = (uint16_t) id;
    itf->bytes_added = 2;
  }
  // Write to the first packet required
  uint16_t data_used = 0;
  uint16_t bytes_to_write = MIN(BULK_PKT_SIZE - itf->bytes_added, data_len);
  memcpy(&write_ptr[itf->bytes_added], data, bytes_to_write);
  data_used += bytes_to_write;
  itf->bytes_added += bytes_to_write;
  data_len -= bytes_to_write;
  itf->last_modified_timestamp = HAL_AbsoluteTimestamp();
  if (itf->bytes_added == BULK_PKT_SIZE || itf->type == BULK_ITF_OUT_NBUF) {
    if (BulkBuf_FlushSlot(slot) == false) {
      REGISTER_ERROR(ERROR_INVALID_BULK_ITF);
      return;
    }
    itf->bytes_added = 0;
    itf->partial_pkt = false;
  }

  // Create any additional packets required to send the data

  // Fragile to use data_len since multiple variables track the progress of packets.
  while (data_len > 0) {
    write_ptr = BulkBuf_RequestNewSlot(&slot);
    if (write_ptr == NULL) {
      REGISTER_ERROR(ERROR_BULK_BUF_OVERRUN);
      return;
    }
    *((uint16_t*) write_ptr) = (uint16_t) id;
    itf->bytes_added = 2;
    uint16_t bytes_to_write = MIN(BULK_PKT_SIZE - itf->bytes_added, data_len);
    memcpy(&write_ptr[itf->bytes_added], ((uint8_t*) data) + data_used, bytes_to_write);
    data_used += bytes_to_write;
    itf->bytes_added += bytes_to_write;
    data_len -= bytes_to_write;
    itf->last_modified_timestamp = HAL_AbsoluteTimestamp();
    if (itf->bytes_added == BULK_PKT_SIZE || itf->type == BULK_ITF_OUT_NBUF) {
      if (BulkBuf_FlushSlot(slot) == false) {
        REGISTER_ERROR(ERROR_INVALID_BULK_ITF);
        return;
      }
      itf->bytes_added = 0;
      itf->partial_pkt = false;
    }
  }

  // Remember a partially filled packet so the next send (or the flush timer)
  // continues it instead of allocating a fresh slot
  if (itf->bytes_added != 0) {
    itf->in_progress_slot = slot;
    itf->partial_pkt = true;
  }
}
