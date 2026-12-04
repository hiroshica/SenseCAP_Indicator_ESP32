#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "bsp_board.h"
#include "lv_port.h"
#include "esp_event.h"
#include "esp_event_base.h"
#include "esp_heap_caps.h"
#include <stdio.h>
#include "esp_system.h"
#include "esp_timer.h"

#include "indicator_model.h"
#include "indicator_view.h"
//#include "indicator_controller.h"

static const char *TAG = "app_main";

#define VERSION   "v1.0.0"

#define SENSECAP  "\n\
   _____                      _________    ____         \n\
  / ___/___  ____  ________  / ____/   |  / __ \\       \n\
  \\__ \\/ _ \\/ __ \\/ ___/ _ \\/ /   / /| | / /_/ /   \n\
 ___/ /  __/ / / (__  )  __/ /___/ ___ |/ ____/         \n\
/____/\\___/_/ /_/____/\\___/\\____/_/  |_/_/           \n\
--------------------------------------------------------\n\
 Version: %s %s %s\n\
--------------------------------------------------------\n\
"

ESP_EVENT_DEFINE_BASE(VIEW_EVENT_BASE);
esp_event_loop_handle_t view_event_handle;

const char* base_path = "/data";

// 何日も動かしたあとに画面が真っ黒・固まったままになるのを防ぐ見張り。
// 描画タスクが止まったときやメモリーが足りなくなったときは、止まったままにせず再起動する
#define WATCH_PERIOD_MS          (10000)
#define WATCH_LOG_PERIOD_SEC     (600)          // メモリーの状態をログに出す間隔
#define WATCH_START_SEC          (300)          // 起動直後は判定しない(起動のくり返しを防ぐ)
#define WATCH_LVGL_STOP_SEC      (60)           // 描画タスクがこの時間止まったら再起動
#define WATCH_LOW_MEM_SEC        (120)          // メモリー不足がこの時間続いたら再起動
#define WATCH_INTERNAL_FREE_MIN  (12 * 1024)    // 内蔵RAMの空き。WiFiとTLSに必要
#define WATCH_INTERNAL_BLOCK_MIN (4 * 1024)     // 内蔵RAMの一番大きい空き
#define WATCH_PSRAM_FREE_MIN     (256 * 1024)   // PSRAMの空き。ニュースの取得と画面に必要

static const char *__reset_reason_str(esp_reset_reason_t reason)
{
    switch (reason) {
        case ESP_RST_POWERON:   return "power on";
        case ESP_RST_SW:        return "software restart";
        case ESP_RST_PANIC:     return "panic";
        case ESP_RST_INT_WDT:   return "interrupt watchdog";
        case ESP_RST_TASK_WDT:  return "task watchdog";
        case ESP_RST_WDT:       return "other watchdog";
        case ESP_RST_BROWNOUT:  return "brownout";
        default:                return "other";
    }
}

static void __mem_log(void)
{
    ESP_LOGI("MEM", "uptime:%ds, internal free:%d (min:%d, largest:%d), psram free:%d (min:%d, largest:%d)",
             (int)(esp_timer_get_time() / 1000000LL),
             (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (int)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (int)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (int)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (int)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM),
             (int)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}

static void __restart(const char *p_reason)
{
    ESP_LOGE(TAG, "restart: %s", p_reason);
    __mem_log();
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

static void __watch_loop(void)
{
    uint32_t lvgl_cnt = lv_port_loop_cnt_get();
    int lvgl_stop_sec = 0;
    int low_mem_sec = 0;
    int log_sec = 0;

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(WATCH_PERIOD_MS));
        int64_t uptime = esp_timer_get_time() / 1000000LL;

        log_sec += WATCH_PERIOD_MS / 1000;
        if (log_sec >= WATCH_LOG_PERIOD_SEC) {
            log_sec = 0;
            __mem_log();
        }

        // 描画タスク(lvgl_task)が回っているか
        uint32_t cnt = lv_port_loop_cnt_get();
        if (cnt == lvgl_cnt) {
            lvgl_stop_sec += WATCH_PERIOD_MS / 1000;
            ESP_LOGW(TAG, "lvgl task not running for %ds", lvgl_stop_sec);
        } else {
            lvgl_stop_sec = 0;
        }
        lvgl_cnt = cnt;

        // メモリーが足りているか
        size_t internal_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
        size_t internal_block = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
        size_t psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        if (internal_free < WATCH_INTERNAL_FREE_MIN || internal_block < WATCH_INTERNAL_BLOCK_MIN
            || psram_free < WATCH_PSRAM_FREE_MIN) {
            low_mem_sec += WATCH_PERIOD_MS / 1000;
            ESP_LOGW(TAG, "low memory for %ds", low_mem_sec);
            __mem_log();
        } else {
            low_mem_sec = 0;
        }

        if (uptime < WATCH_START_SEC) {
            continue;
        }
        if (lvgl_stop_sec >= WATCH_LVGL_STOP_SEC) {
            __restart("lvgl task stopped");
        }
        if (low_mem_sec >= WATCH_LOW_MEM_SEC) {
            __restart("low memory");
        }
    }
}

void app_main(void)
{
    ESP_LOGI("", SENSECAP, VERSION, __DATE__, __TIME__);
    // 前回止まった理由(panicやwatchdogなら、何かが落ちて再起動している)
    ESP_LOGW(TAG, "reset reason: %s", __reset_reason_str(esp_reset_reason()));

    ESP_ERROR_CHECK(bsp_board_init());
    lv_port_init();

    indicator_storage_init();

    esp_event_loop_args_t view_event_task_args = {
        .queue_size = 10,
        .task_name = "view_event_task",
        .task_priority = uxTaskPriorityGet(NULL),
        .task_stack_size = 10240,
        .task_core_id = tskNO_AFFINITY
    };

    ESP_ERROR_CHECK(esp_event_loop_create(&view_event_task_args, &view_event_handle));


    lv_port_sem_take();
    indicator_view_init();
    lv_port_sem_give();

    indicator_model_init();
    indicator_controller_init();
    //ESP_ERROR_CHECK(example_mount_storage(base_path));

    __mem_log();
    __watch_loop();
}
