/**
 * @file app_battery.c
 * @brief 电池监控模块
 *
 * 该模块用于读取电池电压并将其转换为电量百分比，同时通过GPIO检测是否处于充电状态。
 * 通过定时器周期性更新电池状态，并提供 API 供其他模块查询当前电量和充电状态。
 *
 * @version 0.1
 * @copyright Copyright (c) 2021-2025 Tuya Inc. All Rights Reserved.
 */
#include "app_battery.h"

#include "tal_api.h"

#include "tkl_adc.h"
#include "tkl_gpio.h"


/***********************************************************
************************macro define************************
***********************************************************/
// 电池状态获取周期（毫秒）
#define GET_BATTERY_TIME_MS          (5 * 60 * 1000) // 5 minutes
// 充电状态检测周期（毫秒）
#define BATTERY_CHARGE_CHECK_TIME_MS (1500)          // 1.5 seconds

// 电池电压采样 ADC 引脚
#define ADC_BATTERY_ADC_PIN TUYA_GPIO_NUM_13
// ADC channel number (see tkl_adc.c for mapping)
#define ADC_BATTERY_ADC_CHANNEL 15

// 充电状态检测 GPIO 引脚：低电平表示正在充电
#define ADC_BATTERY_CHARGE_PIN TUYA_GPIO_NUM_30

/***********************************************************
***********************typedef define***********************
***********************************************************/

/***********************************************************
********************function declaration********************
***********************************************************/

/***********************************************************
***********************variable define**********************
***********************************************************/
static TUYA_ADC_BASE_CFG_T sg_adc_cfg = {
    .ch_list.data = 1 << ADC_BATTERY_ADC_CHANNEL,
    .ch_nums      = 1, // adc Number of channel lists
    .width        = 12,
    .mode         = TUYA_ADC_CONTINUOUS,
    .type         = TUYA_ADC_INNER_SAMPLE_VOL,
    .conv_cnt     = 1,
};

// 定时器句柄：定期更新电池状态
static TIMER_ID sg_battery_timer_id      = NULL;
// 定时器句柄：周期性检测充电状态
static TIMER_ID sg_charge_check_timer_id = NULL;

// 当前是否正在充电（true=充电中）
volatile static bool sg_is_charging = false;

// 当前电池电量百分比（0~100）
static uint8_t sg_battery_percentage = 50;

// 电压->电量映射表点数量
#define BVC_MAP_CNT 11
// 电池电压（mV）与电量估算的映射表
// 这里的电压值是根据实际电池特性和电压分压计算得到的
static const int32_t bvc_map[] = {
    2800, 3100, 3280, 3440, 3570, 3680, 3780, 3880, 3980, 4090, 4200,
};

/***********************************************************
***********************function define**********************
***********************************************************/

/**
 * @brief 初始化充电检测引脚
 *
 * 该引脚用于判断是否接入充电器。
 * 充电时引脚为低电平。
 */
void __battery_charge_pin_init(void)
{
    OPERATE_RET       rt         = OPRT_OK;
    TUYA_GPIO_LEVEL_E read_level = 0;

    TUYA_GPIO_BASE_CFG_T in_pin_cfg = {
        .mode   = TUYA_GPIO_PULLUP,
        .direct = TUYA_GPIO_INPUT,
    };
    rt = tkl_gpio_init(ADC_BATTERY_CHARGE_PIN, &in_pin_cfg);
    if (OPRT_OK != rt) {
        return;
    }

    tkl_gpio_read(ADC_BATTERY_CHARGE_PIN, &read_level);
    PR_DEBUG("battery charge pin level: %d", read_level);

    // charge pin is low when charging
    sg_is_charging = (read_level == TUYA_GPIO_LEVEL_LOW) ? true : false;
    PR_DEBUG("battery is %s", sg_is_charging ? "charging" : "not charging");

    return;
}

/**
 * @brief 反初始化充电检测引脚
 */
void __battery_charge_pin_deinit(void)
{
    tkl_gpio_deinit(ADC_BATTERY_CHARGE_PIN);
    return;
}

/**
 * @brief 读取电池电压并更新电量与状态
 *
 * 如果检测到正在充电，则仅更新充电状态并跳过电压采样。
 */
static void __battery_status_process(void)
{
    OPERATE_RET rt            = OPRT_OK;
    int32_t     battery_value = 0;

    if (sg_is_charging) {
        PR_INFO("battery is charging");
        // TODO: Update DP

        // Update UI
        return;
    }

    TUYA_CALL_ERR_LOG(tkl_adc_read_voltage(TUYA_ADC_NUM_0, &battery_value, 1));
    if (OPRT_OK != rt) {
        PR_ERR("read battery adc failed");
        return;
    }

    // ADC 返回单位为 uV（微伏），此处转换为 mV（毫伏）
    battery_value = battery_value / 1000; // convert to mV

    PR_INFO("battery voltage: %d mV", battery_value);

    // 采样电路使用分压器（2M/510K），因此需要还原真实电池电压
    battery_value = battery_value * 4; // voltage divider ratio

    // 简单映射电压到电量百分比（每个映射点间隔 10%）
    sg_battery_percentage = 100;
    for (uint8_t i = 0; i < BVC_MAP_CNT - 1; i++) {
        if (battery_value >= bvc_map[i]) {
            sg_battery_percentage = i * 10;
        }
    }

    // TODO: update dp

    // Update UI

    return;
}

/**
 * @brief 定时调用，更新电池电压/电量信息
 */
static void __battery_timer_cb(TIMER_ID timer_id, void *arg)
{
    __battery_status_process();
    return;
}

/**
 * @brief 定时检查充电状态变化
 *
 * 读取充电检测引脚状态，若与上一次不同则触发一次状态更新。
 */
static void __charge_check_timer_cb(TIMER_ID timer_id, void *arg)
{
    TUYA_GPIO_LEVEL_E read_level          = 0;
    bool              prev_charging_state = sg_is_charging;

    tkl_gpio_read(ADC_BATTERY_CHARGE_PIN, &read_level);

    // charge pin is low when charging
    sg_is_charging = (read_level == TUYA_GPIO_LEVEL_LOW) ? true : false;

    // If charging state changed, trigger battery status update
    if (prev_charging_state != sg_is_charging) {
        PR_INFO("charging state changed: %s -> %s", prev_charging_state ? "charging" : "not charging",
                sg_is_charging ? "charging" : "not charging");
        __battery_status_process();
    }
}

/**
 * @brief 初始化电池监控模块
 *
 * - 初始化充电检测 GPIO（用于判断是否连接充电器）
 * - 初始化 ADC 采样
 * - 创建定时器触发周期性状态更新
 */
OPERATE_RET app_battery_init(void)
{
    OPERATE_RET rt = OPRT_OK;

    PR_DEBUG("battery init");
    __battery_charge_pin_init();

    TUYA_CALL_ERR_RETURN(tkl_adc_init(TUYA_ADC_NUM_0, &sg_adc_cfg));

    // Create battery status timer
    TUYA_CALL_ERR_RETURN(tal_sw_timer_create(__battery_timer_cb, NULL, &sg_battery_timer_id));
    TUYA_CALL_ERR_RETURN(tal_sw_timer_start(sg_battery_timer_id, GET_BATTERY_TIME_MS, TAL_TIMER_CYCLE));
    TUYA_CALL_ERR_RETURN(tal_sw_timer_trigger(sg_battery_timer_id));

    // Create charge check timer
    TUYA_CALL_ERR_RETURN(tal_sw_timer_create(__charge_check_timer_cb, NULL, &sg_charge_check_timer_id));
    TUYA_CALL_ERR_RETURN(tal_sw_timer_start(sg_charge_check_timer_id, BATTERY_CHARGE_CHECK_TIME_MS, TAL_TIMER_CYCLE));

    return rt;
}

/**
 * @brief 获取当前电池状态
 *
 * @param percentage 输出：电池电量百分比（0-100）
 * @param is_charging 输出：是否正在充电
 */
void app_battery_get_status(uint8_t *percentage, bool *is_charging)
{
    if (NULL == percentage || NULL == is_charging) {
        return;
    }

    *percentage  = sg_battery_percentage;
    *is_charging = sg_is_charging;

    return;
}