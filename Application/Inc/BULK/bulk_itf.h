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

// The id is the header of every packet on the wire, so append only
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

/* Exported constants --------------------------------------------------------*/



/* Exported macro ------------------------------------------------------------*/

// Bytes of data in every packet after the itf id header
#define BULK_PAYLOAD_SIZE           510

/* Exported functions prototypes ---------------------------------------------*/

/**
 * @brief Publishes data on an OUT itf. Does nothing if the host has not
 * subscribed to it
 *
 * @param id OUT itf to send on
 * @param data Data to send. Copied before returning
 * @param data_len Number of bytes in data
 */
void BulkItf_Send(BulkInterfaceIds_t id, const void* data, uint16_t data_len);

/**
 * @brief Checks whether an interface is subscribed to.
 * 
 * Useful to avoid expensive formatting of data when it is not necessary. Not
 * necessary for uncommon writes or writes without formatting since there is
 * a cheap and early return in the send path
 * 
 * @param id OUT itf to check
 * @return true if subscribed, false otherwise
 */
bool BulkItf_IsSubscribed(BulkInterfaceIds_t id);

/**
 * @brief Looks at the oldest packet received on an IN itf WITHOUT REMOVING IT.
 * Lock-free, so safe on a real-time path
 *
 * @param id IN itf to read
 * @param payload Output: the packet's BULK_PAYLOAD_SIZE byte payload, or NULL
 * if none is queued. Pass NULL to only count packets
 * @return Number of packets queued on the itf, including the one returned
 *
 * @note The payload stays valid until BulkItf_Pop is called for this itf
 */
uint8_t BulkItf_Peek(BulkInterfaceIds_t id, const void** payload);

/**
 * @brief I have read the RX packet entirely and no longer need it.
 * Lock-free, so safe on a real-time path
 *
 * @param id IN itf whose packet was returned by BulkItf_Peek
 */
void BulkItf_Pop(BulkInterfaceIds_t id);

/* Private defines -----------------------------------------------------------*/

#ifdef __cplusplus
}
#endif

#endif // BULK_BULK_ITF
