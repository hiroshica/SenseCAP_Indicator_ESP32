#include "indicator_wbgt_alert.h"
#include "indicator_sensor.h"
#include "indicator_storage.h"
#include "freertos/semphr.h"
#include "esp_timer.h"

#define WBGT_BEEP_CFG_STORAGE   "wbgt-beep"
#define WBGT_CHECK_PERIOD_SEC   (10)
#define WBGT_DATA_TIMEOUT_SEC   (30)  // これより古い測定値は使わない(通常は約3秒おきに届く)
#define WBGT_OUTDOOR_TIMEOUT_SEC (1800) // 屋外の値を最後に取得してから使う時間(通常は10分おきに取得する)
#define WBGT_DATA_FROZEN_SEC    (60)  // 気温も湿度も全く変わらなければ、測定できていないとみなす

struct wbgt_indoor_data
{
    float   temp;
    float   humidity;
    int64_t temp_time;      // 受信した時刻(起動からの秒) 0は未受信
    int64_t humidity_time;
    int64_t change_time;    // どちらかの値が最後に変わった時刻
};

static const char *TAG = "wbgt-alert";

static SemaphoreHandle_t        __g_wbgt_mutex;
static struct wbgt_indoor_data  __g_indoor;
static struct wbgt_beep_state   __g_indoor_beep;
static struct wbgt_result       __g_outdoor;
static int64_t                  __g_outdoor_time;       // 取得した時刻(起動からの秒) 0は未取得
static struct wbgt_beep_state   __g_outdoor_beep;
static bool                     __g_wbgt_beep_enable = true;
static esp_timer_handle_t       __g_wbgt_timer;

// 時刻同期の影響を受けないよう、起動からの経過時間を使う
static int64_t __now_sec_get(void)
{
    return esp_timer_get_time() / 1000000LL + 1;
}

// __g_wbgt_mutexを取得した状態で呼ぶこと
static struct wbgt_result __indoor_result_get(int64_t now)
{
    struct wbgt_result result = { WBGT_LEVEL_UNKNOWN, false, 0 };

    if( __g_indoor.temp_time == 0 || __g_indoor.humidity_time == 0 ) {
        return result;
    }
    if( now - __g_indoor.temp_time > WBGT_DATA_TIMEOUT_SEC ||
        now - __g_indoor.humidity_time > WBGT_DATA_TIMEOUT_SEC ||
        now - __g_indoor.change_time > WBGT_DATA_FROZEN_SEC ) {
        return result;
    }
    if( __g_indoor.humidity <= 0.0f ) {
        return result; // RP2040は一度も測定できていないと0を送る
    }
    return indicator_wbgt_indoor(__g_indoor.temp, __g_indoor.humidity);
}

// __g_wbgt_mutexを取得した状態で呼ぶこと
static struct wbgt_result __outdoor_result_get(int64_t now)
{
    struct wbgt_result result = { WBGT_LEVEL_UNKNOWN, false, 0 };

    if( __g_outdoor_time == 0 || now - __g_outdoor_time > WBGT_OUTDOOR_TIMEOUT_SEC ) {
        return result;
    }
    return __g_outdoor;
}

// 表示に使った室内のWBGTを返す
static struct wbgt_result __wbgt_update(TickType_t post_wait)
{
    static enum wbgt_level last_level = WBGT_LEVEL_UNKNOWN;
    static enum wbgt_level last_out_level = WBGT_LEVEL_UNKNOWN;
    struct view_data_wbgt data = { 0 };
    bool need_beep = false;
    bool level_changed = false;

    xSemaphoreTake(__g_wbgt_mutex, portMAX_DELAY);
    int64_t now = __now_sec_get();
    data.in = __indoor_result_get(now);
    data.out = __outdoor_result_get(now);
    // 同時に上がっても1回だけ鳴らす。状態を更新するため、両方とも必ず呼ぶ
    bool in_beep = indicator_wbgt_beep_check(&__g_indoor_beep, data.in.level, now);
    bool out_beep = indicator_wbgt_beep_check(&__g_outdoor_beep, data.out.level, now);
    need_beep = in_beep || out_beep;
    if( last_level != data.in.level || last_out_level != data.out.level ) {
        last_level = data.in.level;
        last_out_level = data.out.level;
        level_changed = true;
    }
    xSemaphoreGive(__g_wbgt_mutex);

    if( level_changed ) {
        ESP_LOGI(TAG, "indoor level:%d, has_value:%d, value:%d / outdoor level:%d, has_value:%d, value:%d",
                 data.in.level, data.in.has_value, data.in.value,
                 data.out.level, data.out.has_value, data.out.value);
    }
    if( need_beep && __g_wbgt_beep_enable ) {
        indicator_sensor_alert_beep();
    }
    esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_WBGT, &data, sizeof(data), post_wait);
    return data.in;
}

// 測定値が届かなくなったときも表示を更新する
static void __wbgt_timer_callback(void *arg)
{
    __wbgt_update(0); // 送れなくても次の回で送るので待たない
}

// __g_wbgt_mutexを取得した状態で呼ぶこと
static void __indoor_value_set(float *p_value, int64_t *p_time, float value)
{
    int64_t now = __now_sec_get();
    if( *p_time == 0 || *p_value != value ) {
        __g_indoor.change_time = now;
    }
    *p_value = value;
    *p_time = now;
}

void indicator_wbgt_alert_temp_set(float temp)
{
    // 続けて湿度が届くので、そのときに計算する
    xSemaphoreTake(__g_wbgt_mutex, portMAX_DELAY);
    __indoor_value_set(&__g_indoor.temp, &__g_indoor.temp_time, temp);
    xSemaphoreGive(__g_wbgt_mutex);
}

void indicator_wbgt_alert_humidity_set(float humidity)
{
    xSemaphoreTake(__g_wbgt_mutex, portMAX_DELAY);
    __indoor_value_set(&__g_indoor.humidity, &__g_indoor.humidity_time, humidity);
    xSemaphoreGive(__g_wbgt_mutex);
    struct wbgt_result result = __wbgt_update(portMAX_DELAY);

    // 数値がないとき(不明、図の範囲外)は記録しない
    if( result.has_value ) {
        indicator_sensor_wbgt_in_record(result.value);
    }
}

void indicator_wbgt_alert_outdoor_set(struct wbgt_result result)
{
    xSemaphoreTake(__g_wbgt_mutex, portMAX_DELAY);
    __g_outdoor = result;
    __g_outdoor_time = __now_sec_get();
    xSemaphoreGive(__g_wbgt_mutex);
    __wbgt_update(0); // 送れなくてもタイマーで送るので待たない
}

void indicator_wbgt_alert_outdoor_clear(void)
{
    xSemaphoreTake(__g_wbgt_mutex, portMAX_DELAY);
    __g_outdoor_time = 0;
    xSemaphoreGive(__g_wbgt_mutex);
}

struct wbgt_result indicator_wbgt_alert_outdoor_get(void)
{
    xSemaphoreTake(__g_wbgt_mutex, portMAX_DELAY);
    struct wbgt_result result = __outdoor_result_get(__now_sec_get());
    xSemaphoreGive(__g_wbgt_mutex);
    return result;
}

static void __wbgt_beep_cfg_restore(void)
{
    bool enable = true;
    size_t len = sizeof(enable);
    esp_err_t ret = indicator_storage_read(WBGT_BEEP_CFG_STORAGE, (void *)&enable, &len);
    if( ret == ESP_OK && len == sizeof(enable) ) {
        __g_wbgt_beep_enable = enable;
    }
    ESP_LOGI(TAG, "wbgt beep cfg:%d", __g_wbgt_beep_enable);
}

static void __view_event_handler(void* handler_args, esp_event_base_t base, int32_t id, void* event_data)
{
    switch (id)
    {
        case VIEW_EVENT_WBGT_BEEP_CFG_APPLY: {
            bool enable = *(bool *)event_data;
            __g_wbgt_beep_enable = enable;
            if( enable ) {
                indicator_sensor_alert_beep(); // Onにした時に音を確認できるよう試しに鳴らす
            }
            esp_err_t ret = indicator_storage_write(WBGT_BEEP_CFG_STORAGE, (void *)&enable, sizeof(enable));
            ESP_LOGI(TAG, "wbgt beep cfg:%d, save ret:%d", enable, ret);
            break;
        }
        default:
            break;
    }
}

int indicator_wbgt_alert_init(void)
{
    __g_wbgt_mutex = xSemaphoreCreateMutex();

    __wbgt_beep_cfg_restore();
    esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_WBGT_BEEP_CFG, &__g_wbgt_beep_enable, sizeof(__g_wbgt_beep_enable), portMAX_DELAY);

    ESP_ERROR_CHECK(esp_event_handler_instance_register_with(view_event_handle,
                                                            VIEW_EVENT_BASE, VIEW_EVENT_WBGT_BEEP_CFG_APPLY,
                                                            __view_event_handler, NULL, NULL));

    const esp_timer_create_args_t timer_args = {
            .callback = &__wbgt_timer_callback,
            .name = "wbgt check"
    };
    ESP_ERROR_CHECK(esp_timer_create(&timer_args, &__g_wbgt_timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(__g_wbgt_timer, 1000000LL * WBGT_CHECK_PERIOD_SEC));
    return 0;
}
