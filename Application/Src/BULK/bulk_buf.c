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
 * "Dumb" buffer with fixed size packets to allocate. Only tracks whether a
 * slot is occupied, not what it is occupied by or for. 
 */

/* Private includes ----------------------------------------------------------*/

#include "bulk_buf.h"
#include "error_manager.h"
#include "cmsis_os.h"
#include <string.h>
#include <stdbool.h>

/* Private typedef -----------------------------------------------------------*/



/* Private define ------------------------------------------------------------*/

#define BULK_BUF_MUTEX_TIMEOUT          20

/* Private macro -------------------------------------------------------------*/



/* Private variables ---------------------------------------------------------*/

// Only on allocation since freeing is just a byte store and freeing is done by
// one task
static osMutexId_t bulk_buf_mutex = NULL;

// Cache-line aligned so every slot is, and so headers are naturally aligned
static uint8_t bulk_buf[BULK_BUF_SIZE_BYTES] __attribute__((aligned(32))) = {0};
static volatile bool slot_used[BULK_BUF_SIZE_PKTS] = {0};

/* Private function prototypes -----------------------------------------------*/



/* Exported function definitions ---------------------------------------------*/

void BulkBuf_Init(void)
{
  memset(bulk_buf, 0, sizeof(bulk_buf));
  for (uint16_t i = 0; i < BULK_BUF_SIZE_PKTS; i++)
    slot_used[i] = false;

  if (bulk_buf_mutex != NULL)
    REGISTER_ERROR(ERROR_MUTEX_INITIALIZATION);

  bulk_buf_mutex = osMutexNew(NULL);
  if (bulk_buf_mutex == NULL)
    REGISTER_ERROR(ERROR_MUTEX_INITIALIZATION);
}

void* BulkBuf_Alloc(uint8_t* idx)
{
  if (idx == NULL)
    return NULL;
  if (osMutexAcquire(bulk_buf_mutex, BULK_BUF_MUTEX_TIMEOUT) != osOK)
    return NULL;

  for (uint16_t i = 0; i < BULK_BUF_SIZE_PKTS; i++) {
    if (slot_used[i]) continue;
    slot_used[i] = true;
    osMutexRelease(bulk_buf_mutex);
    *idx = i;
    return &bulk_buf[i * BULK_PKT_SIZE];
  }

  osMutexRelease(bulk_buf_mutex);
  return NULL;
}

void* BulkBuf_Ptr(uint8_t idx)
{
  if (idx >= BULK_BUF_SIZE_PKTS)
    return NULL;
  return &bulk_buf[idx * BULK_PKT_SIZE];
}

// Lock-free since a store is atomic
void BulkBuf_Free(uint8_t idx)
{
  if (idx >= BULK_BUF_SIZE_PKTS) {
    REGISTER_ERROR(ERROR_BULK_ITF_GENERAL);
    return;
  }

  if (slot_used[idx] == false) {
    REGISTER_ERROR(ERROR_BULK_ITF_GENERAL);
    return;
  }

  // Every access to the slot's memory must complete before it can be reused. Bit extra
  __DMB();
  slot_used[idx] = false;
}

/* Private function definitions ----------------------------------------------*/
