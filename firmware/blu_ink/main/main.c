/*********************************************************************
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * FileName : main.c
 * Description: blu-ink 入口（复用经典固件的系统初始化流程）
 *
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <stdio.h>
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "sys_init.h"

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

void app_main(void)
{
    film_sys_init();
}
