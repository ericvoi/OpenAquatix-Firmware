/*
 * bulk_buf.h
 *
 *  Created on: Nov 26, 2026
 *      Author: ericv
 *
 * Copyright (c) 2026 OpenAquatix Contributors
 * SPDX-License-Identifier: MIT
 */

#ifndef BULK_BULK_BUF
#define BULK_BULK_BUF

#ifdef __cplusplus
extern "C" {
#endif

/* Includes ------------------------------------------------------------------*/

#include "bulk_itf.h"
#include <stdint.h>
#include <stdbool.h>

/* Private includes ----------------------------------------------------------*/



/* Exported types ------------------------------------------------------------*/



/* Exported constants --------------------------------------------------------*/



/* Exported macro ------------------------------------------------------------*/



/* Exported functions prototypes ---------------------------------------------*/

void BulkBuf_Init(void);
void* BulkBuf_RequestNewSlot(uint16_t* idx);
void* BulkBuf_RequestSlotTx(uint16_t idx);
bool BulkBuf_FlushSlot(uint16_t idx);
void* BulkBuf_RequestSlotRx(uint16_t idx);
void BulkBuf_ClearRxPkt(uint16_t idx);

/* Private defines -----------------------------------------------------------*/

#ifdef __cplusplus
}
#endif

#endif // BULK_BULK_BUF