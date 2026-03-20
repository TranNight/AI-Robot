/**
 * @file app_chat_bot.c
 * @brief AI 聊天机器人应用入口
 *
 * 该模块负责 AI 聊天组件的初始化，并在后台定时打印可用内存。
 * 视配置启用时，还会初始化显示、视频、图像和 MCP 相关的模块。
 *
 * @version 0.1
 * @date 2025-03-25
 */

#include "tal_api.h"

#include "netmgr.h"

#include "ai_chat_main.h"
#include "app_chat_bot.h"

#if defined(ENABLE_WIFI) && (ENABLE_WIFI == 1)
#include "tkl_wifi.h"
#endif
/***********************************************************
************************macro define************************
***********************************************************/
// 定时打印可用内存的周期（毫秒）
#define PRINTF_FREE_HEAP_TTIME (10 * 1000)
// 显示网络状态更新周期（毫秒）
#define DISP_NET_STATUS_TIME   (1 * 1000)

/***********************************************************
***********************typedef define***********************
***********************************************************/

/***********************************************************
***********************const declaration********************
***********************************************************/

/***********************************************************
***********************variable define**********************
***********************************************************/
// 定时器：定时打印剩余堆内存信息
static TIMER_ID sg_printf_heap_tm;

#if defined(ENABLE_COMP_AI_DISPLAY) && (ENABLE_COMP_AI_DISPLAY == 1)
// 当前显示模块中的 WiFi 信号状态
static AI_UI_WIFI_STATUS_E sg_wifi_status = AI_UI_WIFI_STATUS_DISCONNECTED;
// 定时器：刷新显示的网络状态
static TIMER_ID            sg_disp_status_tm;
#endif
/***********************************************************
***********************function define**********************
***********************************************************/
/**
 * @brief 定时回调：打印当前可用堆内存（以及 PSRAM 可用内存）
 *
 * 主要用于调试和观察运行时内存使用情况。
 */
static void __printf_free_heap_tm_cb(TIMER_ID timer_id, void *arg)
{
#if defined(ENABLE_EXT_RAM) && (ENABLE_EXT_RAM == 1)
    uint32_t free_heap       = tal_system_get_free_heap_size();
    uint32_t free_psram_heap = tal_psram_get_free_heap_size();
    PR_INFO("Free heap size:%d, Free psram heap size:%d", free_heap, free_psram_heap);
#else
    uint32_t free_heap = tal_system_get_free_heap_size();
    PR_INFO("Free heap size:%d", free_heap);
#endif
}

#if defined(ENABLE_COMP_AI_DISPLAY) && (ENABLE_COMP_AI_DISPLAY == 1)
/**
 * @brief 获取当前网络/WiFi 状态并更新显示
 *
 * 如果当前网络连接断开则显示断开状态；如果连接正常则根据 RSSI 评估信号强度。
 */
static void __display_net_status_update(void)
{
    AI_UI_WIFI_STATUS_E wifi_status = AI_UI_WIFI_STATUS_DISCONNECTED;
    netmgr_status_e     net_status  = NETMGR_LINK_DOWN;

    netmgr_conn_get(NETCONN_AUTO, NETCONN_CMD_STATUS, &net_status);
    if (net_status == NETMGR_LINK_UP) {
#if defined(ENABLE_WIFI) && (ENABLE_WIFI == 1)
        // 获取 RSSI 并根据阈值设置显示状态
        int8_t rssi = 0;
#ifndef PLATFORM_T5
        // BUG: Getting RSSI causes a crash on T5 platform
        tkl_wifi_station_get_conn_ap_rssi(&rssi);
#endif
        if (rssi >= -60) {
            wifi_status = AI_UI_WIFI_STATUS_GOOD;
        } else if (rssi >= -70) {
            wifi_status = AI_UI_WIFI_STATUS_FAIR;
        } else {
            wifi_status = AI_UI_WIFI_STATUS_WEAK;
        }
#else
        // 非 WIFI 平台直接显示连接良好
        wifi_status = AI_UI_WIFI_STATUS_GOOD;
#endif
    } else {
        wifi_status = AI_UI_WIFI_STATUS_DISCONNECTED;
    }

    if (wifi_status != sg_wifi_status) {
        sg_wifi_status = wifi_status;
        ai_ui_disp_msg(AI_UI_DISP_NETWORK, (uint8_t *)&wifi_status, sizeof(AI_UI_WIFI_STATUS_E));
    }
}

/**
 * @brief 定时回调：刷新显示的网络状态
 */
static void __display_status_tm_cb(TIMER_ID timer_id, void *arg)
{
    __display_net_status_update();
}

#endif

#if defined(ENABLE_COMP_AI_VIDEO) && (ENABLE_COMP_AI_VIDEO == 1)
/**
 * @brief 视频帧回调：将摄像头帧发送到显示模块
 */
static void __ai_video_display_flush(TDL_CAMERA_FRAME_T *frame)
{
#if defined(ENABLE_COMP_AI_DISPLAY) && (ENABLE_COMP_AI_DISPLAY == 1)
    ai_ui_camera_flush(frame->data, frame->width, frame->height);
#endif
}
#endif

#if defined(ENABLE_COMP_AI_PICTURE) && (ENABLE_COMP_AI_PICTURE == 1)
/**
 * @brief AI 图片输出通知回调
 *
 * 该回调用于接收图片处理模块的生命周期事件：
 *  - START: 开始接收 JPEG 数据并初始化转换
 *  - SUCCESS: 转换完成并可在显示模块中展示
 *  - FAILED: 结束当前转换流程
 */
static void __ai_picture_output_notify_cb(AI_PICTURE_OUTPUT_NOTIFY_T *info)
{
    OPERATE_RET rt = OPRT_OK;

    if(NULL == info) {
        return;
    }

    if(AI_PICTURE_OUTPUT_START == info->event) {
        AI_PICTURE_CONVERT_CFG_T convert_cfg = {
            .in_fmt = TUYA_FRAME_FMT_JPEG,
            .in_frame_size = info->total_size,
            .out_fmt = TUYA_FRAME_FMT_RGB565,
        };

        TUYA_CALL_ERR_LOG(ai_picture_convert_start(&convert_cfg)); 
    }else if(AI_PICTURE_OUTPUT_SUCCESS == info->event) {
        AI_PICTURE_INFO_T picture_info;

        memset(&picture_info, 0, sizeof(AI_PICTURE_INFO_T));

        TUYA_CALL_ERR_LOG(ai_picture_convert(&picture_info));
        if(rt == OPRT_OK) {
            PR_NOTICE("Picture convert success: fmt=%d, width=%d, height=%d, size=%d",\
                       picture_info.fmt, picture_info.width, picture_info.height, picture_info.frame_size);
        #if defined(ENABLE_COMP_AI_DISPLAY) && (ENABLE_COMP_AI_DISPLAY == 1)
            ai_ui_disp_picture(picture_info.fmt, picture_info.width, picture_info.height,\
                               picture_info.frame, picture_info.frame_size);

        #endif
        }
    
        TUYA_CALL_ERR_LOG(ai_picture_convert_stop());
    }else if(AI_PICTURE_OUTPUT_FAILED == info->event) {
        TUYA_CALL_ERR_LOG(ai_picture_convert_stop());
    }else {
        ;
    }
}

/**
 * @brief AI 图片输出数据回调
 *
 * 将接收到的数据块送入转换器以完成图像解码。
 */
void __ai_picture_output_cb(uint8_t *data, uint32_t len, bool is_eof)
{
    ai_picture_convert_feed(data, len);
}

#endif


/**
 * @brief AI 聊天事件回调
 *
 * 目前该回调仅保留占位，后续可根据需要处理唤醒、输入、输出等事件。
 */
static void __ai_chat_handle_event(AI_NOTIFY_EVENT_T *event)
{
    (void)event;
}

/**
 * @brief AI 聊天机器人应用初始化
 *
 * 根据配置初始化不同的 AI 组件（聊天、视频、图像、MCP）
 * 并启动用于打印内存与显示网络状态的定时器。
 */
OPERATE_RET app_chat_bot_init(void)
{
    OPERATE_RET rt = OPRT_OK;

    AI_CHAT_MODE_CFG_T ai_chat_cfg = {
        .default_mode = AI_CHAT_MODE_WAKEUP,
        .default_vol  = 70,
        .evt_cb       = __ai_chat_handle_event,
    };
    TUYA_CALL_ERR_RETURN(ai_chat_init(&ai_chat_cfg));

#if defined(ENABLE_COMP_AI_VIDEO) && (ENABLE_COMP_AI_VIDEO == 1)
    AI_VIDEO_CFG_T ai_video_cfg = {
        .disp_flush_cb = __ai_video_display_flush,
    };

    TUYA_CALL_ERR_LOG(ai_video_init(&ai_video_cfg));
#endif

#if defined(ENABLE_COMP_AI_MCP) && (ENABLE_COMP_AI_MCP == 1)
    TUYA_CALL_ERR_RETURN(ai_mcp_init());
#endif

#if defined(ENABLE_COMP_AI_PICTURE) && (ENABLE_COMP_AI_PICTURE == 1)
    AI_PICTURE_OUTPUT_CFG_T picture_output_cfg = {
        .notify_cb = __ai_picture_output_notify_cb,
        .output_cb = __ai_picture_output_cb,
    };

    TUYA_CALL_ERR_RETURN(ai_picture_output_init(&picture_output_cfg));
#endif

    // 定时打印可用堆内存
    tal_sw_timer_create(__printf_free_heap_tm_cb, NULL, &sg_printf_heap_tm);
    tal_sw_timer_start(sg_printf_heap_tm, PRINTF_FREE_HEAP_TTIME, TAL_TIMER_CYCLE);

#if defined(ENABLE_COMP_AI_DISPLAY) && (ENABLE_COMP_AI_DISPLAY == 1)
    // 初始化显示内容
    ai_ui_disp_msg(AI_UI_DISP_NETWORK, (uint8_t *)&sg_wifi_status, sizeof(AI_UI_WIFI_STATUS_E));

    ai_ui_disp_msg(AI_UI_DISP_STATUS, (uint8_t *)INITIALIZING, strlen(INITIALIZING));
    ai_ui_disp_msg(AI_UI_DISP_EMOTION, (uint8_t *)EMOJI_NEUTRAL, strlen(EMOJI_NEUTRAL));

    // 启动网络状态轮询定时器
    tal_sw_timer_create(__display_status_tm_cb, NULL, &sg_disp_status_tm);
    tal_sw_timer_start(sg_disp_status_tm, DISP_NET_STATUS_TIME, TAL_TIMER_CYCLE);
#endif

    return OPRT_OK;
}
