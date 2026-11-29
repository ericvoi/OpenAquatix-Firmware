/*
 * bulk_main.h
 *
 *  Created on: Nov 26, 2026
 *      Author: ericv
 *
 * Copyright (c) 2026 OpenAquatix Contributors
 * SPDX-License-Identifier: MIT
 */

#ifndef BULK_BULK_MAIN_H_
#define BULK_BULK_MAIN_H_

#ifdef __cplusplus
extern "C" {
#endif

/* Includes ------------------------------------------------------------------*/



/* Private includes ----------------------------------------------------------*/



/* Exported types ------------------------------------------------------------*/

typedef enum {
  BULK_EVT_TX_CPLT = 0x1U,
  BULK_EVT_RX_CPLT = 0x2U,
  BULK_EVT_SUB     = 0x4U
} BulkEvents_t;

/* Exported constants --------------------------------------------------------*/



/* Exported macro ------------------------------------------------------------*/



/* Exported functions prototypes ---------------------------------------------*/

/**
 * @brief Bulk interface task that manages the bulk USB interface
 * 
 * @param argument Task argument (unused)
 * 
 * @note This is a long-running FreeRTOS task
 */
void BULK_StartTask(void* argument);

/* Private defines -----------------------------------------------------------*/

#ifdef __cplusplus
}
#endif

#endif /* BULK_BULK_MAIN_H_ */
