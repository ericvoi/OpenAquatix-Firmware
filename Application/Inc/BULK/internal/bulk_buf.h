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

#include "bulk_itf_internal.h"
#include <stdint.h>

/* Private includes ----------------------------------------------------------*/



/* Exported types ------------------------------------------------------------*/



/* Exported constants --------------------------------------------------------*/



/* Exported macro ------------------------------------------------------------*/

#define BULK_BUF_SIZE_BYTES         (1 << 16) // Must be a power of 2 greater than BULK_PKT_SIZE
#define BULK_BUF_SIZE_PKTS          (BULK_BUF_SIZE_BYTES / BULK_PKT_SIZE)
#define BULK_BUF_PKT_MASK           (BULK_BUF_SIZE_PKTS - 1)

/* Exported functions prototypes ---------------------------------------------*/

/**
 * @brief Empties the pool. Must run before any other BulkBuf call
 */
void BulkBuf_Init(void);

/**
 * @brief Claims a free slot
 *
 * @param idx index of the claimed slot. Modified
 * @return Pointer to the BULK_PKT_SIZE byte slot, or NULL if the pool is empty
 */
void* BulkBuf_Alloc(uint8_t* idx);

/**
 * @brief Gets the pointer to a slot the caller holds
 *
 * @param idx Slot index
 * @return Pointer to the slot, or NULL if idx is out of range
 * 
 * @note The caller must track whether it owns this slot
 */
void* BulkBuf_Ptr(uint8_t idx);

/**
 * @brief Returns a slot to the pool. Lock-free
 *
 * @param idx Slot index. The caller must not touch the slot afterwards
 */
void BulkBuf_Free(uint8_t idx);

/* Private defines -----------------------------------------------------------*/

#ifdef __cplusplus
}
#endif

#endif // BULK_BULK_BUF
