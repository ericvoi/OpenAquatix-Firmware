/*
 * bulk_itf_internal.h
 *
 *  Created on: Dec 1, 2026
 *      Author: ericv
 *
 * Copyright (c) 2026 OpenAquatix Contributors
 * SPDX-License-Identifier: MIT
 */

#ifndef BULK_INTERNAL_BULK_ITF_INTERNAL_H_
#define BULK_INTERNAL_BULK_ITF_INTERNAL_H_

#ifdef __cplusplus
extern "C" {
#endif

/* Includes ------------------------------------------------------------------*/

#include "bulk_itf.h"
#include <stdint.h>

/* Private includes ----------------------------------------------------------*/



/* Exported types ------------------------------------------------------------*/

// Header of every packet on the sent and received containing the itf num
typedef uint16_t BulkItfOverhead_t;

/* Exported constants --------------------------------------------------------*/



/* Exported macro ------------------------------------------------------------*/

#define BULK_PKT_SIZE               512 // Every HS USB transfer is exactly this
#define BULK_ITF_OVERHEAD_SIZE      (sizeof(BulkItfOverhead_t))

_Static_assert(BULK_PAYLOAD_SIZE + BULK_ITF_OVERHEAD_SIZE == BULK_PKT_SIZE,
               "Payload and header must fill a packet exactly");

/* Exported functions prototypes ---------------------------------------------*/

// Everything below is for the BULK task only and handles reading new packets
// and sending packets.

/**
 * @brief Initializes the packet pool and every itf
 */
void BulkItf_Init(void);

/**
 * @brief Gets a buffer to read the next USB packet into
 *
 * @return BULK_PKT_SIZE byte buffer, or NULL if the packet pool is exhausted
 *
 * @note Must be followed by BulkItf_RxCommit otherwise packet dropped
 */
void* BulkItf_RxBegin(void);

/**
 * @brief Routes the packet read into the BulkItf_RxBegin buffer by its header.
 * Data itfs queue it and notify their task; control itfs (BULK_ITF_SUB) are
 * applied immediately
 *
 * @param len Bytes actually read. Anything other than BULK_PKT_SIZE drops the
 * packet since length cannot be read without knowing the itf
 */
void BulkItf_RxCommit(uint32_t len);

/**
 * @brief Looks at the next packet to send, draining OUT itfs in id order
 *
 * @return BULK_PKT_SIZE byte packet, or NULL if nothing is queued
 */
const void* BulkItf_TxPeek(void);

/**
 * @brief Removes the packet returned by the last BulkItf_TxPeek and returns its
 * memory to the pool
 */
void BulkItf_TxPop(void);

/**
 * @brief Queues any partial packet older than its itf's flush interval,
 * padding the unused tail with zeros
 *
 * @return Milliseconds until the next partial packet becomes stale, or
 * osWaitForever if none are pending
 */
uint32_t BulkItf_FlushStale(void);

/**
 * @brief Unsubscribes every OUT itf and drops all their queued and partial
 * packets. Packets already queued on IN itfs stay with their consumers
 */
void BulkItf_Disconnect(void);

/* Private defines -----------------------------------------------------------*/

#ifdef __cplusplus
}
#endif

#endif // BULK_INTERNAL_BULK_ITF_INTERNAL_H_
