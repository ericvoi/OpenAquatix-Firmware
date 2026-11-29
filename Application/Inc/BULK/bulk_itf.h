/*
 * bulk_itf.h
 *
 *  Created on: Nov 21, 2026
 *      Author: ericv
 *
 * Copyright (c) 2026 OpenAquatix Contributors
 * SPDX-License-Identifier: MIT
 */

#ifndef BULK_BULK_ITF
#define BULK_BULK_ITF

#ifdef __cplusplus
extern "C" {
#endif

/* Includes ------------------------------------------------------------------*/

#include <stdint.h>
#include <stdbool.h>

/* Private includes ----------------------------------------------------------*/



/* Exported types ------------------------------------------------------------*/

typedef enum {
  BULK_ITF_SUB = 0,
  BULK_ITF_HIL_TX,
  BULK_ITF_HIL_RX,
  BULK_ITF_HIL_CTRL_IN,
  BULK_ITF_HIL_CTRL_OUT,
  BULK_ITF_DBG,
  BULK_ITF_PB,
  BULK_ITF_BB,
  NUM_BULK_ITFS
} BulkInterfaceIds_t;

#define BULK_BUF_SIZE_BYTES         (1 << 16) // Must be a power of 2 greater than 512
#define BULK_PKT_SIZE               512
#define BULK_BUF_SIZE_PKTS          (BULK_BUF_SIZE_BYTES / BULK_PKT_SIZE)

typedef uint16_t BulkItfOverhead_t;

/* Exported constants --------------------------------------------------------*/



/* Exported macro ------------------------------------------------------------*/

#define BULK_ITF_BUFFER_MASK      (BULK_BUF_SIZE_PKTS - 1)
#define BULK_ITF_OVERHEAD_SIZE    (sizeof(BulkItfOverhead_t))

/* Exported functions prototypes ---------------------------------------------*/

void BulkItf_Init(void);
void BulkItf_Send(BulkInterfaceIds_t id, uint8_t* data, uint16_t data_len);
bool BulkItf_Peek(BulkInterfaceIds_t id, void** data);
void BulkItf_ClearRxPkt(BulkInterfaceIds_t id);
uint16_t BulkItf_NumRxPkts(BulkInterfaceIds_t id);

/* Private defines -----------------------------------------------------------*/

#ifdef __cplusplus
}
#endif

#endif // BULK_BULK_ITF