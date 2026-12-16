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

#include "pinctrl.h"
#include "i2c.h"
#include "osal_debug.h"
#include "ssd1306_fonts.h"
#include "ssd1306.h"
#include "soc_osal.h"
#include "aht20.h"
#include "app_init.h"
#include "aht20_test.h"
/* 按键控灯：GPIO13 USER 键 + GPIO05 SK6812，沿用官方 tricolored 原版时序 */
#include "gpio.h"
#include "hal_gpio.h"
#include "tcxo.h"
#include "common_def.h"
#include <stdint.h>

#define CONFIG_I2C_SCL_MASTER_PIN 15
#define CONFIG_I2C_SDA_MASTER_PIN 16
#define CONFIG_I2C_MASTER_PIN_MODE 2
#define I2C_MASTER_ADDR 0x0
#define I2C_SLAVE1_ADDR 0x38
#define I2C_SET_BANDRATE 400000
#define I2C_TASK_STACK_SIZE 0x1000
#define I2C_TASK_PRIO 17

const unsigned char HEAD_SIZE[] = {64, 64};
static char g_templine[32] = {0};
static char g_humiline[32] = {0};

/* 湿度强制红灯：传感器读数存全局，供按键灯逻辑读取（只在跨越阈值瞬间发灯） */
#define ALARM_HUMI_TH 65.0f
static float g_humi_value = 0;

void app_i2c_init_pin(void)
{
    uapi_pin_set_mode(CONFIG_I2C_SCL_MASTER_PIN, CONFIG_I2C_MASTER_PIN_MODE);
    uapi_pin_set_mode(CONFIG_I2C_SDA_MASTER_PIN, CONFIG_I2C_MASTER_PIN_MODE);
}

/**
 * 汉字字模在线： https://www.23bei.com/tool-223.html
 * 数据排列：从左到右从上到下
 * 取模方式：横向8位左高位
 * 字体总类：[HZK1616宋体]
 **/
void temp_hum_chinese(void)
{
    const uint32_t w = 16;
    /* -- ID:0,字符:"温",ASCII编码:CEC2,对应字:宽x高=16x16,画布:宽W=16 高H=16,共32字节 */
    /* -- ID:0,字符:"度",ASCII编码:B6C8,对应字:宽x高=16x16,画布:宽W=16 高H=16,共32字节 */
    /* -- ID:0,字符:"湿",ASCII编码:CEC2,对应字:宽x高=16x16,画布:宽W=16 高H=16,共32字节 */
    /* -- ID:0,字符:"度",ASCII编码:B6C8,对应字:宽x高=16x16,画布:宽W=16 高H=16,共32字节 */
    uint8_t fonts[][32] = {
        {
            0x00, 0x08, 0x43, 0xFC, 0x32, 0x08, 0x12, 0x08, 0x83, 0xF8, 0x62, 0x08, 0x22, 0x08, 0x0B, 0xF8,
            0x10, 0x00, 0x27, 0xFC, 0xE4, 0xA4, 0x24, 0xA4, 0x24, 0xA4, 0x24, 0xA4, 0x2F, 0xFE, 0x20, 0x00
        },
        {
            0x01, 0x00, 0x00, 0x84, 0x3F, 0xFE, 0x22, 0x20, 0x22, 0x28, 0x3F, 0xFC, 0x22, 0x20, 0x23, 0xE0,
            0x20, 0x00, 0x2F, 0xF0, 0x22, 0x20, 0x21, 0x40, 0x20, 0x80, 0x43, 0x60, 0x8C, 0x1E, 0x30, 0x04
        }
    };
    uint8_t fonts2[][32] = {
        {
            0x00, 0x08, 0x47, 0xFC, 0x34, 0x08, 0x14, 0x08, 0x87, 0xF8, 0x64, 0x08, 0x24, 0x08, 0x0F, 0xF8,
            0x11, 0x20, 0x21, 0x20, 0xE9, 0x24, 0x25, 0x28, 0x23, 0x30, 0x21, 0x24, 0x3F, 0xFE, 0x20, 0x00
        },
        {
            0x01, 0x00, 0x00, 0x84, 0x3F, 0xFE, 0x22, 0x20, 0x22, 0x28, 0x3F, 0xFC, 0x22, 0x20, 0x23, 0xE0,
            0x20, 0x00, 0x2F, 0xF0, 0x22, 0x20, 0x21, 0x40, 0x20, 0x80, 0x43, 0x60, 0x8C, 0x1E, 0x30, 0x04
        }
    };
    for (size_t i = 0; i < sizeof(fonts) / sizeof(fonts[0]); i++) {
        ssd1306_draw_region(i * w, 3, w, fonts[i], sizeof(fonts[0])); // x轴坐标i*w，y轴坐标3，宽度为16
    }
    for (size_t j = 0; j < sizeof(fonts2) / sizeof(fonts2[0]); j++) {
        ssd1306_draw_region(j * w, 35, w, fonts2[j], sizeof(fonts2[0])); // x轴坐标i*w，y轴坐标35，宽度为16
    }
}

void aht20_init(void)
{
    uint32_t baudrate = I2C_SET_BANDRATE;
    uint32_t hscode = I2C_MASTER_ADDR;
    app_i2c_init_pin();
    errcode_t ret = uapi_i2c_master_init(1, baudrate, hscode);
    if (ret != 0) {
        printf("i2c init failed, ret = %0x\r\n", ret);
    }
    ssd1306_init();
    ssd1306_fill(BLACK);
    ssd1306_set_cursor(0, 0);
    while (aht20_calibrate() != 0) {
        printf("AHT20 sensor init failed!\r\n");
        osal_mdelay(100); // 100ms在判断设备是否复位成功
    }
}

void aht20_test_task(environment_msg *msg)
{
    temp_hum_chinese();
    errcode_t retval = aht20_start_measure();
    retval = aht20_get_measure_result(&msg->temperature, &msg->humidity);
    if (retval != 0) {
        printf("get humidity data failed!\r\n");
    }
    g_humi_value = msg->humidity; /* 供 key_led_poll 判断湿度>65 强制红 */
    ssd1306_set_cursor(32, 8); /* x坐标为32，y轴坐标为8 */
    int ret = sprintf(g_templine, ": %.2f", msg->temperature);
    if (ret < 0) {
        printf("temp failed\r\n");
    }
    ssd1306_draw_string(g_templine, g_font_7x10, WHITE);
    ret = sprintf(g_humiline, ": %.2f", msg->humidity);
    if (ret < 0) {
        printf("humi failed\r\n");
    }
    ssd1306_set_cursor(32, 40); /* x坐标为32，y轴坐标为40 */
    ssd1306_draw_string(g_humiline, g_font_7x10, WHITE);
    ssd1306_update_screen();
}

/* ============================================================
 * 按键控灯：核心板 GPIO13 USER 键 + GPIO05 SK6812
 *   - 按一下变绿，再按一下变红（初始红）
 *   - 沿用官方 tricolored 例程原版 GRB 24 位时序，参数不要改
 *   - 并入环境任务，不新建第 3 个任务（32KB 堆只够 2 个任务）
 * ============================================================ */
#define BSP_LED_0           5
#define BSP_LED_MODE        4
#define USER_KEY_PIN        13

/* uapi_tcxo_delay_count 未在 tcxo.h 公开，需手动声明。
 * 注意：SDK 真实定义参数类型是 uint64_t（见 src/drivers/drivers/driver/tcxo/tcxo.c）。
 * 之前照抄 tricolored 例程用 uint16_t 声明，在纯灯 demo 里侥幸能跑；但在本工程里
 * WiFi/MQTT 大量使用 64 位运算，调用时高 32 位寄存器 r1 残留随机值，
 * delay_count 按 uint64 读会把延时放大到天文数字 → while 死循环 → 一按键就卡死。
 * 必须按真实签名 uint64_t 声明，避免高 32 位未初始化。 */
extern errcode_t uapi_tcxo_delay_count(uint64_t ticks_delay);

static void one_num(void)
{
    uapi_reg_setbit(0x44028030, 5);
    uapi_tcxo_delay_count(8);
    uapi_reg_setbit(0x44028034, 5);
    uapi_tcxo_delay_us(2);
}

static void zero_num(void)
{
    uint32_t preg = 0;
    preg = preg;
    uapi_reg_setbit(0x44028030, 5);
    for (int i = 0; i < 7; i++) {
        uapi_reg_read32(0x44028030, preg);
    }
    uapi_reg_setbit(0x44028034, 5);
    uapi_tcxo_delay_us(2);
}

/* SK6812 为 GRB 顺序 */
static void led_send_red(void)   /* G0   R255 B0   */
{
    for (int i = 0; i < 8; i++) { zero_num(); }
    for (int i = 0; i < 8; i++) { one_num(); }
    for (int i = 0; i < 8; i++) { zero_num(); }
    uapi_tcxo_delay_us(1000);
}

static void led_send_green(void) /* G255 R0   B0   */
{
    for (int i = 0; i < 8; i++) { one_num(); }
    for (int i = 0; i < 8; i++) { zero_num(); }
    for (int i = 0; i < 8; i++) { zero_num(); }
    uapi_tcxo_delay_us(1000);
}

static uint8_t g_led_green = 0;   /* 按键选色：0=红(初始) 1=绿 */
static uint8_t s_last_key = 1;    /* 1=松开（内部上拉） */
static uint8_t s_led_inited = 0;  /* 初始红灯只发一次 */
static uint8_t s_last_sent = 0xFF; /* 上一次实际发给灯的颜色，避免重复发同一颜色 */

void key_led_init(void)
{
    /* 灯 GPIO05 */
    uapi_pin_set_mode(BSP_LED_0, BSP_LED_MODE);
    uapi_gpio_set_dir(BSP_LED_0, GPIO_DIRECTION_OUTPUT);
    uapi_reg_setbit(0x44028034, 5); /* 先拉低 */
    uapi_tcxo_delay_us(100);
    /* 按键 GPIO13 */
    uapi_pin_set_mode(USER_KEY_PIN, HAL_PIO_FUNC_GPIO);
    gpio_select_core(USER_KEY_PIN, CORES_APPS_CORE);
    uapi_gpio_set_dir(USER_KEY_PIN, GPIO_DIRECTION_INPUT);
}

/* 环境任务每 20ms 调一次。
 * 规则：湿度>65% 强制红（按键切不动）；湿度<=65% 恢复按键选的红/绿。
 * 只在"目标颜色"相对上次变化时才发一次灯——事件触发，绝不周期重发：
 * 周期重发会长时间占总线，上云后和 WiFi 抢资源把环境任务饿死（屏幕停、按键失效）。 */
void key_led_poll(void)
{
    uint8_t key = uapi_gpio_get_val(USER_KEY_PIN); /* 0=按下 1=松开 */
    uint8_t alarm = (g_humi_value > ALARM_HUMI_TH) ? 1 : 0;
    uint8_t want_red;

    /* 上电后发一次初始红灯（只发一次） */
    if (!s_led_inited) {
        s_led_inited = 1;
    }

    /* 松开->按下瞬间翻转按键选色，按住不连切；告警时不改实际灯色 */
    if ((key == 0) && (s_last_key == 1)) {
        g_led_green = !g_led_green;
        printf("[key] pressed, LED -> %s\r\n", g_led_green ? "GREEN" : "RED");
    }
    s_last_key = key;

    /* 告警强制红优先，否则用按键选色 */
    want_red = alarm ? 1 : (g_led_green ? 0 : 1);

    /* 只在目标颜色变化时发灯：按键切换 / 湿度跨越65阈值 各触发一次 */
    if (want_red != s_last_sent) {
        s_last_sent = want_red;
        if (want_red) {
            led_send_red();
        } else {
            led_send_green();
        }
        printf("[led] color = %s%s\r\n", want_red ? "RED" : "GREEN",
               alarm ? " (humidity>65 forced)" : "");
    }
}