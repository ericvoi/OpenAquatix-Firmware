/*
 * hil_main.c
 *
 *  Created on: Apr 2, 2026
 *      Author: ericv
 *
 * Copyright (c) 2026 OpenAquatix Contributors
 * SPDX-License-Identifier: MIT
 */

/* Private includes ----------------------------------------------------------*/

#include "bulk_main.h"
#include "error_manager.h"

/* Private typedef -----------------------------------------------------------*/



/* Private define ------------------------------------------------------------*/

#define FLUSH_INTERVAL_MS             500 // Checks to flush any buffered interfaces every x ms

/* Private macro -------------------------------------------------------------*/



/* Private variables ---------------------------------------------------------*/



/* Private function prototypes -----------------------------------------------*/

static void handleThreadFlags(void);
static void resetTask(void);

/* Exported function definitions ---------------------------------------------*/

void BULK_StartTask(void* argument)
{
  (void) (argument);
  Error_RegisterTask("BULK");
  Error_ParameterRegistrationComplete();

  CFG_WaitLoadComplete();

  resetTask();
  for (;;) {
    handleThreadFlags();
    if (Error_CheckModuleReset() == TASK_RESET) {
      resetTask();
    }
    Error_ResetAbortFlag();
  }
}

/* Private function definitions ----------------------------------------------*/

static void handleThreadFlags(void)
{
  uint32_t flags = osThreadFlagsWait(0xFFFFU, osFlagsWaitAny, FLUSH_INTERVAL_MS);

  if (flags & osFlagsError) {
    REGISTER_ERROR(ERROR_FLAGS_RUNNING);
    return;
  }

  if (flags & BULK_EVT_TX_CPLT) BulkBuf_Flush();

  if (flags & BULK_EVT_RX_CPLT) BulkBuf_ReadPkt();
}

static void resetTask(void)
{

}
