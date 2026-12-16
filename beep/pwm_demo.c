/*
 * Copyright (c) HiSilicon (Shanghai) Technologies Co., Ltd. 2023-2023. All rights reserved.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include <string.h>
#include "pinctrl.h"
#include "pwm.h"
#include "tcxo.h"
#include "soc_osal.h"
#include "app_init.h"

#define PWM_CHANNEL 1
#define PWM_GROUP_ID 1
#define CONFIG_PWM_PIN 9
#define CONFIG_PWM_PIN_MODE 1

/* 原占空比：低 20000 tick + 高 10000 tick，约 1kHz，蜂鸣器响。
 * 静音配置：总周期保持 30000 tick，但高电平改为 0 -> 输出恒定低电平。
 * 注意：V151 的 uapi_pwm_stop_group() 只关分组使能，引脚会停在当前电平；
 * 如果直接 stop，停在高电平时有源蜂鸣器会一直响，所以 OFF 必须先清零占空比。 */
static pwm_config_t g_pwm_on_cfg = {20000, 10000, 0, 1, true};
static pwm_config_t g_pwm_off_cfg = {30000, 0, 0, 1, true};

void pwm_init(void)
{
    uapi_pin_set_mode(CONFIG_PWM_PIN, CONFIG_PWM_PIN_MODE);
    uapi_pwm_init();
    uapi_pwm_open(PWM_CHANNEL, &g_pwm_on_cfg);
    uapi_tcxo_delay_ms(1000); // 等待1000ms初始化完成
    uint8_t channel_id = PWM_CHANNEL;
    uapi_pwm_set_group(PWM_GROUP_ID, &channel_id, 1);
}

void pwm_task(char *beep_status)
{
    errcode_t ret;

    if (beep_status == NULL) {
        printf("pwm_task: NULL status, ignore\r\n");
        return;
    }
    if (strcmp(beep_status, "ON") == 0) {
        /* 恢复占空比再启动，保证上次 OFF 留下的静音配置被覆盖。 */
        ret = uapi_pwm_update_cfg(PWM_CHANNEL, &g_pwm_on_cfg);
        if (ret != ERRCODE_SUCC) {
            printf("pwm ON update failed, ret=0x%x\r\n", ret);
        }
        ret = uapi_pwm_start_group(PWM_GROUP_ID);
        printf("pwm_task: ON applied, start ret=0x%x\r\n", ret);
    } else if (strcmp(beep_status, "OFF") == 0) {
        /* 先把高电平时间清零，让引脚稳定输出低电平，再关闭分组。 */
        ret = uapi_pwm_update_cfg(PWM_CHANNEL, &g_pwm_off_cfg);
        if (ret != ERRCODE_SUCC) {
            printf("pwm OFF update failed, ret=0x%x\r\n", ret);
        }
        ret = uapi_pwm_start_group(PWM_GROUP_ID);
        osal_msleep(2); /* 让低电平锁存一下再停 */
        ret = uapi_pwm_stop_group(PWM_GROUP_ID);
        printf("pwm_task: OFF applied, stop ret=0x%x\r\n", ret);
    }
}
