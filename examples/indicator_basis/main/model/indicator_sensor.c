#include "indicator_sensor.h"
#include "indicator_wbgt_alert.h"
#include <math.h>
#include "esp_heap_caps.h"
#include "driver/uart.h"
#include "cobs.h"
#include "esp_timer.h"
#include "nvs.h"
#include<stdlib.h>
#include "time.h"
#include "history.h"
#include "ESP32_RP2040_Comm.h"

#define SENSOR_HISTORY_DATA_DEBUG  0

uint8_t erc_buf[BUF_SIZE];   //recv 
uint8_t erc_data[BUF_SIZE];  //decode

struct sensor_present_data
{
    float latest_value;
    float average;
    float sum;
    int per_hour_cnt;
    //time_t hour_timestamp;

    float  day_min;
    float  day_max;
    //time_t day_timestamp;
    int    per_day_cnt;
};
struct sensor_history_data
{
    struct sensor_data_average data_day[DAY_MAX];
    struct sensor_data_minmax data_week[WEEK_MAX];
};

struct indicator_sensor_present_data
{
    struct sensor_present_data temp;
    struct sensor_present_data humidity;
    struct sensor_present_data co2;
    struct sensor_present_data tvoc;
    struct sensor_present_data pa;
};


struct indicator_sensor_history_data
{
    struct sensor_history_data temp;
    struct sensor_history_data humidity;
    struct sensor_history_data co2;
    struct sensor_history_data tvoc;
    struct sensor_history_data pa;
};

struct updata_queue_msg
{
    uint8_t flag; //1  day data, 2 week data
    time_t  time;
};

#define SENSOR_HISTORY_DATA_STORAGE  "sensor-data"

static const char *TAG = "sensor-model";

static SemaphoreHandle_t       __g_data_mutex;

static int __cmd_send(uint8_t cmd, void *p_data, uint8_t len);

static struct indicator_sensor_history_data  __g_sensor_history_data;
static struct indicator_sensor_present_data  __g_sensor_present_data;

// WBGTの履歴。NVSの容量が足りないので保存せず、PSRAMにだけ置く
struct wbgt_history
{
    struct sensor_history_data in;
    struct sensor_history_data out;
};

static struct wbgt_history         *__gp_wbgt_history;
static struct sensor_present_data  __g_wbgt_in_present;
static struct sensor_present_data  __g_wbgt_out_present;

static void __sensor_present_data_update(struct sensor_present_data *p_data, float vaule);

static esp_timer_handle_t   sensor_history_data_timer_handle;

static QueueHandle_t updata_queue_handle = NULL;

// 気圧の急変チェック用。10秒ごとの最小/最大を直近10分間分だけ保持する
#define PA_WINDOW_BUCKET_SEC  (10)
#define PA_WINDOW_BUCKET_CNT  (600 / PA_WINDOW_BUCKET_SEC)
#define PA_ALERT_DIFF         (10.0f)   // hPa
#define PA_VALID_MIN          (300.0f)  // DPS310の測定範囲(hPa)
#define PA_VALID_MAX          (1200.0f)

#define BEEP_CFG_STORAGE      "beep"
#define PA_ALERT_BEEP_MS      (200)

struct pa_window_bucket
{
    int64_t id;     // 起動からの時間/PA_WINDOW_BUCKET_SEC + 1 (0は未使用)
    float   min;
    float   max;
};

static struct pa_window_bucket  __g_pa_window[PA_WINDOW_BUCKET_CNT];
static bool   __g_beep_enable = true;       // 気圧のビープ音を鳴らすか (Setting画面で変更)
static float  __g_pa_now = 0.0f;            // 最新の有効な測定値
static float  __g_pa_last_record = 0.0f;    // 最後に履歴へ記録した値 (0は未記録)

static void __sensor_history_data_get( struct sensor_history_data  *p_history, struct view_data_sensor_history_data *p_data)
{
    xSemaphoreTake(__g_data_mutex, portMAX_DELAY);
    
    struct sensor_data_average *p_data_day = &p_history->data_day[0];
    struct sensor_data_minmax  *p_data_week = &p_history->data_week[0];

    memcpy(p_data->data_day, (uint8_t *)p_data_day, sizeof( struct sensor_data_average) * DAY_MAX);
    memcpy(p_data->data_week, (uint8_t *)p_data_week, sizeof( struct sensor_data_minmax) * 7);
    

    //calculate max and min 
    float min=10000;
    float max=-10000;

    for(int i =0; i < DAY_MAX; i++ ) {
        struct sensor_data_average *p_item = p_data_day + i;
        if( p_item->valid ) {
            if( min > p_item->data ){
                min = p_item->data;
            }
            if( max < p_item->data ){
                max = p_item->data;
            }
        }   
    }
    // 記録が1つもないとき
    if ( max < min) {
        max=4;
        min=0;
    }

    p_data->day_max = max;
    p_data->day_min = min;

    min=10000;
    max=-10000;

    for(int i =0; i < 7; i++ ) {
        struct sensor_data_minmax *p_item = p_data_week + i;
        if( p_item->valid ) {
            if( min > p_item->min ){
                min = p_item->min;
            }
            if( max < p_item->max ){
                max = p_item->max;
            }
        }
    }

    if ( max < min) {
        max=4;
        min=0;
    }

    p_data->week_max = max;
    p_data->week_min = min;

    xSemaphoreGive(__g_data_mutex);
}

static void __sensor_history_data_save(void)
{
    xSemaphoreTake(__g_data_mutex, portMAX_DELAY);
    esp_err_t ret = 0;
    ret = indicator_storage_write(SENSOR_HISTORY_DATA_STORAGE, (void *)&__g_sensor_history_data, sizeof(struct indicator_sensor_history_data));
    xSemaphoreGive(__g_data_mutex);

    if( ret != ESP_OK ) {
        ESP_LOGI(TAG, "sensor history data save err:%d", ret);
    } else {
        ESP_LOGI(TAG, "sensor history data save successful");
    }   
}

static void __sensor_history_data_day_check(struct sensor_data_average p_data_day[], const char *p_sensor_name, time_t now)
{
    //check history data day
    int history_hour =0;
    int cur_hour = 0;

    history_hour =p_data_day[DAY_MAX-1].timestamp/SECOND_ADJUST;
    cur_hour = now/SECOND_ADJUST;

    for( int i =0;  i < DAY_MAX; i++) {
        if( p_data_day[i].valid) {
            ESP_LOGI(TAG, "%s index:%d, data:%.0f, time:%d", p_sensor_name, i, p_data_day[i].data, p_data_day[i].timestamp);
        }
    }

    if( history_hour  >  cur_hour) {
        ESP_LOGI(TAG, "%s History day data pull ahead, clear data", p_sensor_name);
        memset(p_data_day, 0, sizeof(struct sensor_data_average)*DAY_MAX);
        return;
    }

    for(int i =0; i < DAY_MAX-1; i++ ) {
       int hour1 =p_data_day[i].timestamp/SECOND_ADJUST;
       int hour2 =p_data_day[i+1].timestamp/SECOND_ADJUST;
       if( (hour2-hour1) != 1) {
            ESP_LOGI(TAG, "%s History day data error, clear data", p_sensor_name);
            memset(p_data_day, 0, sizeof(struct sensor_data_average)*DAY_MAX);
            return;
       }
    }

    if( history_hour == cur_hour) {
        ESP_LOGI(TAG, "%s History day data valid", p_sensor_name);
        return;
    }

    if( history_hour < ( cur_hour -(DAY_MAX-1)) ) {
        ESP_LOGI(TAG, "%s History day data expired, clear data!", p_sensor_name);
        memset(p_data_day, 0, sizeof(struct sensor_data_average)*DAY_MAX);
    } else {

        int overlap_cnt = history_hour - ( cur_hour -(DAY_MAX-1))+1;

        ESP_LOGI(TAG, "%s History day data  %d overlap !", p_sensor_name, overlap_cnt);

        for(int i =0; i < DAY_MAX; i++ ) {
            if( i < overlap_cnt) {
                p_data_day[i].data = p_data_day[DAY_MAX-overlap_cnt+i].data;
                p_data_day[i].valid = p_data_day[DAY_MAX-overlap_cnt+i].valid;
                p_data_day[i].timestamp = p_data_day[DAY_MAX-overlap_cnt+i].timestamp;
            } else {
                p_data_day[i].data = 0;
                p_data_day[i].valid = false;
                p_data_day[i].timestamp = now - ((DAY_MAX-1) -i) * SECOND_ADJUST;;
            }
        }
    }
}
static void __sensor_history_data_week_check(struct sensor_data_minmax p_data_week[], const char *p_sensor_name, time_t now)
{
    //check history data week
    int history_day =0;
    int cur_day = 0;

    history_day =p_data_week[6].timestamp/ (SECOND_ADJUST * DAY_MAX);
    cur_day = now/ (SECOND_ADJUST * DAY_MAX);

    for( int i =0;  i < 7; i++) {
        if( p_data_week[i].valid) {
            ESP_LOGI(TAG, "%s, index:%d, min:%.0f, max:%.0f, time:%d", p_sensor_name, i, p_data_week[i].min, p_data_week[i].max , p_data_week[i].timestamp);
        }
    }

    if( history_day  >  cur_day){
        ESP_LOGI(TAG, "%s History week data pull ahead, clear data", p_sensor_name);
        memset(p_data_week, 0, sizeof(struct sensor_data_minmax)*7);
        return;
    }


    for(int i =0; i < 6; i++ ) {
       int  day1 =p_data_week[i].timestamp/ (SECOND_ADJUST * DAY_MAX);
       int  day2 =p_data_week[i+1].timestamp/ (SECOND_ADJUST * DAY_MAX);
       if( (day2-day1) != 1) {
            ESP_LOGI(TAG, "%s History week data error, clear data", p_sensor_name);
            memset(p_data_week, 0, sizeof(struct sensor_data_minmax)*7);
            return;
       }
    }

    if( history_day  == cur_day){
        ESP_LOGI(TAG, "%s History week data valid", p_sensor_name);
        return;
    }

    if( history_day < ( cur_day -6) ) {
        ESP_LOGI(TAG, "%s History week data expired, clear data!", p_sensor_name);
        memset(p_data_week, 0, sizeof(struct sensor_data_minmax)*7);

    } else {

        int overlap_cnt = history_day - ( cur_day -6)+1;

        ESP_LOGI(TAG, "%s History week data , %d overlap!", p_sensor_name, overlap_cnt);

        for(int i =0; i < 7; i++ ) {
            if( i < overlap_cnt) {
                p_data_week[i].max = p_data_week[7-overlap_cnt+i].max;
                p_data_week[i].min = p_data_week[7-overlap_cnt+i].min;
                p_data_week[i].timestamp = p_data_week[7-overlap_cnt+i].timestamp;
                p_data_week[i].valid = p_data_week[7-overlap_cnt+i].valid;
            } else {

                p_data_week[i].max = 0;
                p_data_week[i].min = 0;
                p_data_week[i].timestamp = now - (6 -i) * (SECOND_ADJUST * DAY_MAX);
                p_data_week[i].valid = false;
            }
        }
    }
}
static void __sensor_history_data_day_insert(struct sensor_data_average p_data_day[],  struct sensor_present_data  *p_cur,  time_t now)
{
    int history_hour =0;
    int cur_hour = 0;
    struct tm timeinfo;

    localtime_r( &now, &timeinfo);
    //cur_hour = timeinfo.tm_hour;
    cur_hour = (((timeinfo.tm_hour * 60) + timeinfo.tm_min) * 60) / SECOND_ADJUST;
    
    if(p_data_day[DAY_MAX-1].valid){
        localtime_r( &(p_data_day[DAY_MAX-1].timestamp), &timeinfo);
        //history_hour = timeinfo.tm_hour;
        history_hour = (((timeinfo.tm_hour * 60) + timeinfo.tm_min) * 60) / SECOND_ADJUST;
    }

    if( cur_hour == history_hour) {
        return;
    }

    for( int i =0;  i < DAY_MAX-1; i++) {
        p_data_day[i].data = p_data_day[i+1].data;
        p_data_day[i].valid = p_data_day[i+1].valid;
        p_data_day[i].timestamp = p_data_day[i+1].timestamp;
        
        if( !p_data_day[i].valid) {
            p_data_day[i].timestamp = now - (DAY_MAX-1 -i) * SECOND_ADJUST;
        }
    }
    if( p_cur->per_hour_cnt >=1) {
        p_data_day[DAY_MAX-1].valid = true;
        p_data_day[DAY_MAX-1].data = p_cur->average;

        //clear present data 
        p_cur->per_hour_cnt = 0;
        p_cur->sum = 0.0;

    }  else {
        p_data_day[DAY_MAX-1].valid = false;
    }
    p_data_day[DAY_MAX-1].timestamp = now;

#if SENSOR_HISTORY_DATA_DEBUG
    for( int i =0;  i < DAY_MAX; i++) {
        if( p_data_day[i].valid) {
            ESP_LOGI(TAG, "index:%d, data:%.0f, time:%d", i, p_data_day[i].data, p_data_day[i].timestamp);
        }
    }
#endif

}
static void __sensor_history_data_week_insert(struct sensor_data_minmax p_data_week[],  struct sensor_present_data  *p_cur, time_t now)
{
    int history_mday =0;
    int cur_mday = 0;
    struct tm timeinfo;

    localtime_r( &now, &timeinfo);
    cur_mday = timeinfo.tm_mday;
    
    localtime_r( &(p_data_week[6].timestamp), &timeinfo);
    history_mday= timeinfo.tm_mday;

    if( history_mday ==  cur_mday) {
        return;
    }

    for( int i =0;  i < 6; i++) {
        p_data_week[i].max = p_data_week[i+1].max;
        p_data_week[i].min = p_data_week[i+1].min;
        p_data_week[i].timestamp = p_data_week[i+1].timestamp;
        p_data_week[i].valid = p_data_week[i+1].valid;

        if( !p_data_week[i].valid) {
            p_data_week[i].timestamp = now - (6 -i) * (SECOND_ADJUST * DAY_MAX);
        }
    }
    if( p_cur->per_day_cnt >=1) {
        p_data_week[6].valid = true;
        p_data_week[6].max = p_cur->day_max;
        p_data_week[6].min = p_cur->day_min;

        //clear present data
        p_cur->day_max = 0.0;
        p_cur->day_min = 0.0;
        p_cur->per_day_cnt = 0;
    }  else {
        p_data_week[6].valid = false;
    }
    p_data_week[6].timestamp = now;

#if SENSOR_HISTORY_DATA_DEBUG
    for( int i =0;  i < 7; i++) {
        if( p_data_week[i].valid) {
            ESP_LOGI(TAG, "index:%d, min:%.0f, max:%.0f, time:%d", i, p_data_week[i].min, p_data_week[i].max , p_data_week[i].timestamp);
        }
    }
#endif
}
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
static void __sensor_history_data_day_check_pa(struct sensor_data_average p_data_day[], const char *p_sensor_name, time_t now)
{
    //check history data day
    int history_hour =0;
    int cur_hour = 0;

    history_hour =p_data_day[DAY_MAX-1].timestamp/SECOND_ADJUST;
    cur_hour = now/SECOND_ADJUST;

    //ESP_LOGI(TAG, "================ now Time [%02d:%02d] ========", history_hour, cur_hour);


    for( int i =0;  i < DAY_MAX; i++) {
        if( p_data_day[i].valid) {
            ESP_LOGI(TAG, "%s index:%d, data:%.0f, time:%d", p_sensor_name, i, p_data_day[i].data, p_data_day[i].timestamp);
        }
    }

    if( history_hour  >  cur_hour) {
        ESP_LOGI(TAG, "%s History day data pull ahead, clear data", p_sensor_name);
        memset(p_data_day, 0, sizeof(struct sensor_data_average)*DAY_MAX);
        return;
    }

    for(int i =0; i < DAY_MAX-1; i++ ) {
       int hour1 =p_data_day[i].timestamp/SECOND_ADJUST;
       int hour2 =p_data_day[i+1].timestamp/SECOND_ADJUST;
       if( (hour2-hour1) != 1) {
            ESP_LOGI(TAG, "%s History day data error, clear data", p_sensor_name);
            memset(p_data_day, 0, sizeof(struct sensor_data_average)*DAY_MAX);
            return;
       }
    }

    if( history_hour == cur_hour) {
        ESP_LOGI(TAG, "%s History day data valid", p_sensor_name);
        return;
    }

    if( history_hour < ( cur_hour -(DAY_MAX-1)) ) {
        ESP_LOGI(TAG, "%s History day data expired, clear data!", p_sensor_name);
        memset(p_data_day, 0, sizeof(struct sensor_data_average)*DAY_MAX);
    } else {

        int overlap_cnt = history_hour - ( cur_hour -(DAY_MAX-1))+1;

        ESP_LOGI(TAG, "%s History day data  %d overlap !", p_sensor_name, overlap_cnt);

        for(int i =0; i < DAY_MAX; i++ ) {
            if( i < overlap_cnt) {
                p_data_day[i].data = p_data_day[DAY_MAX-overlap_cnt+i].data;
                p_data_day[i].valid = p_data_day[DAY_MAX-overlap_cnt+i].valid;
                p_data_day[i].timestamp = p_data_day[DAY_MAX-overlap_cnt+i].timestamp;
            } else {
                p_data_day[i].data = 0;
                p_data_day[i].valid = false;
                p_data_day[i].timestamp = now - ((DAY_MAX-1) -i) * SECOND_ADJUST;;
            }
        }
    }
}
static void __sensor_history_data_week_check_pa(struct sensor_data_minmax p_data_week[], const char *p_sensor_name, time_t now)
{
    //check history data week
    int history_day =0;
    int cur_day = 0;

    history_day =p_data_week[6].timestamp/ (SECOND_ADJUST * DAY_MAX);
    cur_day = now/ (SECOND_ADJUST * DAY_MAX);

    for( int i =0;  i < 7; i++) {
        if( p_data_week[i].valid) {
            ESP_LOGI(TAG, "%s, index:%d, min:%.0f, max:%.0f, time:%d", p_sensor_name, i, p_data_week[i].min, p_data_week[i].max , p_data_week[i].timestamp);
        }
    }

    if( history_day  >  cur_day){
        ESP_LOGI(TAG, "%s History week data pull ahead, clear data", p_sensor_name);
        memset(p_data_week, 0, sizeof(struct sensor_data_minmax)*7);
        return;
    }


    for(int i =0; i < 6; i++ ) {
       int  day1 =p_data_week[i].timestamp/ (SECOND_ADJUST * DAY_MAX);
       int  day2 =p_data_week[i+1].timestamp/ (SECOND_ADJUST * DAY_MAX);
       if( (day2-day1) != 1) {
            ESP_LOGI(TAG, "%s History week data error, clear data", p_sensor_name);
            memset(p_data_week, 0, sizeof(struct sensor_data_minmax)*7);
            return;
       }
    }

    if( history_day  == cur_day){
        ESP_LOGI(TAG, "%s History week data valid", p_sensor_name);
        return;
    }

    if( history_day < ( cur_day -6) ) {
        ESP_LOGI(TAG, "%s History week data expired, clear data!", p_sensor_name);
        memset(p_data_week, 0, sizeof(struct sensor_data_minmax)*7);

    } else {

        int overlap_cnt = history_day - ( cur_day -6)+1;

        ESP_LOGI(TAG, "%s History week data , %d overlap!", p_sensor_name, overlap_cnt);

        for(int i =0; i < 7; i++ ) {
            if( i < overlap_cnt) {
                p_data_week[i].max = p_data_week[7-overlap_cnt+i].max;
                p_data_week[i].min = p_data_week[7-overlap_cnt+i].min;
                p_data_week[i].timestamp = p_data_week[7-overlap_cnt+i].timestamp;
                p_data_week[i].valid = p_data_week[7-overlap_cnt+i].valid;
            } else {

                p_data_week[i].max = 0;
                p_data_week[i].min = 0;
                p_data_week[i].timestamp = now - (6 -i) * (SECOND_ADJUST * DAY_MAX);
                p_data_week[i].valid = false;
            }
        }
    }
}
static void __sensor_history_data_day_insert_pa(struct sensor_data_average p_data_day[],  struct sensor_present_data  *p_cur,  time_t now)
{
    int history_hour =0;
    int cur_hour = 0;
    struct tm timeinfo;

    localtime_r( &now, &timeinfo);
    //cur_hour = timeinfo.tm_hour;
    cur_hour = (((timeinfo.tm_hour * 60) + timeinfo.tm_min) * 60) / SECOND_ADJUST;
    
    if(p_data_day[DAY_MAX-1].valid){
        localtime_r( &(p_data_day[DAY_MAX-1].timestamp), &timeinfo);
        //history_hour = timeinfo.tm_hour;
        history_hour = (((timeinfo.tm_hour * 60) + timeinfo.tm_min) * 60) / SECOND_ADJUST;
    }


    ESP_LOGI(TAG, "================ insert PA:[h:%d::c:%d] [%02d:%02d] ================" , history_hour,cur_hour, timeinfo.tm_hour, timeinfo.tm_min);

    if( cur_hour == history_hour) {
        return;
    }

    for( int i =0;  i < DAY_MAX-1; i++) {
        p_data_day[i].data = p_data_day[i+1].data;
        p_data_day[i].valid = p_data_day[i+1].valid;
        p_data_day[i].timestamp = p_data_day[i+1].timestamp;
        
        if( !p_data_day[i].valid) {
            p_data_day[i].timestamp = now - (((DAY_MAX-1) - i) * SECOND_ADJUST);
        }
    }
    if( p_cur->per_hour_cnt >=1) {
        p_data_day[DAY_MAX-1].valid = true;
        p_data_day[DAY_MAX-1].data = p_cur->average;
        // 測定失敗時の値(898989)が平均に混ざった記録は表示に使わない
        if( p_cur->average >= PA_VALID_MIN && p_cur->average <= PA_VALID_MAX ) {
            __g_pa_last_record = p_cur->average;
        }

        //clear present data 
        p_cur->per_hour_cnt = 0;
        p_cur->sum = 0.0;

    }  else {
        p_data_day[DAY_MAX-1].valid = false;
    }
    p_data_day[DAY_MAX-1].timestamp = now;

#if SENSOR_HISTORY_DATA_DEBUG
    for( int i =0;  i < DAY_MAX; i++) {
        if( p_data_day[i].valid) {
            ESP_LOGI(TAG, "index:%d, data:%.0f, time:%d", i, p_data_day[i].data, p_data_day[i].timestamp);
        }
    }
#endif

}
static void __sensor_history_data_week_insert_pa(struct sensor_data_minmax p_data_week[],  struct sensor_present_data  *p_cur, time_t now)
{
    int history_mday =0;
    int cur_mday = 0;
    struct tm timeinfo;

    localtime_r( &now, &timeinfo);
    cur_mday = timeinfo.tm_mday;
    
    localtime_r( &(p_data_week[6].timestamp), &timeinfo);
    history_mday= timeinfo.tm_mday;

    if( history_mday ==  cur_mday) {
        return;
    }

    for( int i =0;  i < 6; i++) {
        p_data_week[i].max = p_data_week[i+1].max;
        p_data_week[i].min = p_data_week[i+1].min;
        p_data_week[i].timestamp = p_data_week[i+1].timestamp;
        p_data_week[i].valid = p_data_week[i+1].valid;

        if( !p_data_week[i].valid) {
            p_data_week[i].timestamp = now - (6 -i) * (SECOND_ADJUST * DAY_MAX);
        }
    }
    if( p_cur->per_day_cnt >=1) {
        p_data_week[6].valid = true;
        p_data_week[6].max = p_cur->day_max;
        p_data_week[6].min = p_cur->day_min;

        //clear present data
        p_cur->day_max = 0.0;
        p_cur->day_min = 0.0;
        p_cur->per_day_cnt = 0;
    }  else {
        p_data_week[6].valid = false;
    }
    p_data_week[6].timestamp = now;

#if SENSOR_HISTORY_DATA_DEBUG
    for( int i =0;  i < 7; i++) {
        if( p_data_week[i].valid) {
            ESP_LOGI(TAG, "index:%d, min:%.0f, max:%.0f, time:%d", i, p_data_week[i].min, p_data_week[i].max , p_data_week[i].timestamp);
        }
    }
#endif
}
/////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////


static void __sensor_history_data_check(time_t now)
{
    static bool  check_flag = false;
    if(check_flag) {
        return;
    }
    check_flag =  true;

    xSemaphoreTake(__g_data_mutex, portMAX_DELAY);
    __sensor_history_data_day_check(__g_sensor_history_data.temp.data_day,   "Temp", now - SECOND_ADJUST);
    __sensor_history_data_week_check(__g_sensor_history_data.temp.data_week, "Temp",  now - SECOND_ADJUST * DAY_MAX);

    __sensor_history_data_day_check(__g_sensor_history_data.humidity.data_day,   "Humidity", now - SECOND_ADJUST);
    __sensor_history_data_week_check(__g_sensor_history_data.humidity.data_week, "Humidity",  now - SECOND_ADJUST * DAY_MAX);

    __sensor_history_data_day_check(__g_sensor_history_data.co2.data_day,   "CO2", now - SECOND_ADJUST);
    __sensor_history_data_week_check(__g_sensor_history_data.co2.data_week, "CO2",  now - SECOND_ADJUST * DAY_MAX);


    __sensor_history_data_day_check(__g_sensor_history_data.tvoc.data_day,   "TVOC", now - SECOND_ADJUST);
    __sensor_history_data_week_check(__g_sensor_history_data.tvoc.data_week, "TVOC",  now - SECOND_ADJUST * DAY_MAX);

    __sensor_history_data_day_check_pa(__g_sensor_history_data.pa.data_day,   "Atmosphere", now - SECOND_ADJUST);
    __sensor_history_data_week_check_pa(__g_sensor_history_data.pa.data_week, "Atmosphere",  now - SECOND_ADJUST * DAY_MAX);

    xSemaphoreGive(__g_data_mutex);
}

// 長さ(ms)を付けて送る。RP2040側が長さの指定に対応している必要がある
void indicator_sensor_alert_beep(void)
{
    uint32_t beep_ms = PA_ALERT_BEEP_MS;
    __cmd_send(PKT_TYPE_CMD_BEEP_ON, &beep_ms, sizeof(beep_ms));
}

// 時刻同期の影響を受けないよう、起動からの経過時間を使う
static int64_t __pa_window_id_get(void)
{
    return esp_timer_get_time() / (1000000LL * PA_WINDOW_BUCKET_SEC) + 1;
}

// __g_data_mutexを取得した状態で呼ぶこと
static void __pa_window_add(float value)
{
    if( !(value >= PA_VALID_MIN && value <= PA_VALID_MAX) ) {
        return; // 異常値で誤って赤表示にしない
    }

    int64_t id = __pa_window_id_get();
    struct pa_window_bucket *p_bucket = &__g_pa_window[id % PA_WINDOW_BUCKET_CNT];

    if( p_bucket->id != id ) {
        p_bucket->id = id;
        p_bucket->min = value;
        p_bucket->max = value;
    } else {
        if( p_bucket->min > value ) {
            p_bucket->min = value;
        }
        if( p_bucket->max < value ) {
            p_bucket->max = value;
        }
    }
    __g_pa_now = value;
}

// 直近10分間の値と現在値を比べ、画面上部の気圧表示を更新する
static void __atmosphere_info_update(void)
{
    static bool last_alert = false;
    struct view_data_atmosphere_info info = { 0 };
    bool alert_changed = false;

    xSemaphoreTake(__g_data_mutex, portMAX_DELAY);
    int64_t id = __pa_window_id_get();
    float now_value = __g_pa_now;

    for( int i = 0; i < PA_WINDOW_BUCKET_CNT; i++ ) {
        struct pa_window_bucket *p_bucket = &__g_pa_window[i];
        if( p_bucket->id == 0 || (id - p_bucket->id) >= PA_WINDOW_BUCKET_CNT ) {
            continue;
        }
        if( (now_value - p_bucket->min) >= PA_ALERT_DIFF || (p_bucket->max - now_value) >= PA_ALERT_DIFF ) {
            info.alert = true;
            break;
        }
    }

    // 起動直後でまだ記録がない間は現在値を表示する
    info.value = (info.alert || __g_pa_last_record == 0.0f) ? now_value : __g_pa_last_record;

    if( last_alert != info.alert ) {
        last_alert = info.alert;
        alert_changed = true;
    }
    xSemaphoreGive(__g_data_mutex);

    if( info.value == 0.0f ) {
        return; // まだ一度も測定していない
    }
    if( alert_changed ) {
        ESP_LOGI(TAG, "atmosphere alert:%d, value:%.1f", info.alert, info.value);
        // 赤表示に変わった時に1回だけ鳴らす
        if( info.alert && __g_beep_enable ) {
            indicator_sensor_alert_beep();
        }
    }
    esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_ATMOSPHERE_INFO, &info, sizeof(info), portMAX_DELAY);
}

static void __check_atmosphere(int prev_mday)
{
    xSemaphoreTake(__g_data_mutex, portMAX_DELAY);

    struct sensor_data_minmax *p_data_week = __g_sensor_history_data.pa.data_week;
    struct atmosphere_record atmosphere_record_data;
    atmosphere_record_data.atmosphere_over10 = false;
    atmosphere_record_data.old_atmosphere = -1;
    atmosphere_record_data.now_atmosphere = -1;
    atmosphere_record_data.elaped_atmosphere = -1;
    atmosphere_record_data.now_temp = -1;
    atmosphere_record_data.now_hum = -1;
    struct tm timeinfo = { 0 };

    ESP_LOGI(TAG, "================ Histroy index[%d] ================", prev_mday);
    float old_atmosphere = __g_sensor_present_data.pa.day_min;
    float now_atmosphere = __g_sensor_present_data.pa.latest_value;

    for( int iI =0;  iI < WEEK_MAX; iI++){
        if(p_data_week[iI].valid){
            localtime_r( &(p_data_week[iI].timestamp), &timeinfo);
            if(timeinfo.tm_mday == prev_mday){
                ESP_LOGI(TAG, "================ Histroy prev mday get [%d:%d] ================", iI,prev_mday);
                old_atmosphere = p_data_week[iI].min;
            }
            else{
                ESP_LOGI(TAG, "================ Histroy no hit mday get [%d:%d != %d] ================", iI,timeinfo.tm_mday,prev_mday);
            }
        }
        else{
                ESP_LOGI(TAG, "================ Histroy no active mday data [%d] ================", iI);
        }
    }
    atmosphere_record_data.old_atmosphere = old_atmosphere;
    atmosphere_record_data.now_atmosphere = now_atmosphere;
    atmosphere_record_data.now_temp = __g_sensor_present_data.temp.average;
    atmosphere_record_data.now_hum = __g_sensor_present_data.humidity.average;

    {
        int elaped = abs((int)(old_atmosphere - now_atmosphere));
        atmosphere_record_data.elaped_atmosphere = (float)elaped;
        if(elaped >= 10 && elaped  < 1000){
            atmosphere_record_data.atmosphere_over10 = true;
            ESP_LOGI(TAG, "================ Histroy [%4d][%d:%d][ true] ================", elaped,(int)old_atmosphere,(int)now_atmosphere);
            if( __g_beep_enable ) {
                __cmd_send(PKT_TYPE_CMD_BEEP_ON, NULL, 0);
            }
        }
        else{
            ESP_LOGI(TAG, "================ Histroy [%4d][%d:%d][false] ================", elaped,(int)old_atmosphere,(int)now_atmosphere);
        }
    }
    xSemaphoreGive(__g_data_mutex);

    esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_WBGT_ATOMOS, &atmosphere_record_data, sizeof(struct atmosphere_record), portMAX_DELAY);
}
#if 0
    else{
        for( int iI =0;  iI < DAY_MAX; iI++)
        {
            if(p_data_day[iI].valid){
                localtime_r( &p_data_day[iI].timestamp, &timeinfo);
                int calc_hour = (((timeinfo.tm_hour * 60) + timeinfo.tm_min) * 60) / SECOND_ADJUST;
                ESP_LOGI(TAG, "================ Histroy dump[%3d][%d:%4d] ================", iI, calc_hour, (int)p_data_day[iI].data);
            }
            else{
                ESP_LOGI(TAG, "================ Histroy dump[%3d] not data ================", iI);
            }
        }
    }
#endif

void indicator_sensor_wbgt_in_record(int value)
{
    __sensor_present_data_update(&__g_wbgt_in_present, (float)value);
}

static void __sensor_history_data_day_update(time_t now)
{
    // 屋外の値は10分おきにしか変わらないので、記録するときの値を使う
    struct wbgt_result out = indicator_wbgt_alert_outdoor_get();
    if( out.has_value ) {
        __sensor_present_data_update(&__g_wbgt_out_present, (float)out.value);
    }

    xSemaphoreTake(__g_data_mutex, portMAX_DELAY);
    
    __sensor_history_data_day_insert( __g_sensor_history_data.temp.data_day, &__g_sensor_present_data.temp, now);

    __sensor_history_data_day_insert( __g_sensor_history_data.humidity.data_day, &__g_sensor_present_data.humidity, now);

    __sensor_history_data_day_insert( __g_sensor_history_data.co2.data_day, &__g_sensor_present_data.co2, now);

    __sensor_history_data_day_insert( __g_sensor_history_data.tvoc.data_day, &__g_sensor_present_data.tvoc, now);

    __sensor_history_data_day_insert_pa( __g_sensor_history_data.pa.data_day, &__g_sensor_present_data.pa, now);

    __sensor_history_data_day_insert( __gp_wbgt_history->in.data_day, &__g_wbgt_in_present, now);
    __sensor_history_data_day_insert( __gp_wbgt_history->out.data_day, &__g_wbgt_out_present, now);

    xSemaphoreGive(__g_data_mutex);
    __sensor_history_data_save();
}

static void __sensor_history_data_week_update(time_t now)
{
    xSemaphoreTake(__g_data_mutex, portMAX_DELAY);

    __sensor_history_data_week_insert(__g_sensor_history_data.temp.data_week, &__g_sensor_present_data.temp, now);

    __sensor_history_data_week_insert(__g_sensor_history_data.humidity.data_week, &__g_sensor_present_data.humidity, now);

    __sensor_history_data_week_insert(__g_sensor_history_data.co2.data_week, &__g_sensor_present_data.co2, now);
    
    __sensor_history_data_week_insert(__g_sensor_history_data.tvoc.data_week, &__g_sensor_present_data.tvoc, now);

    __sensor_history_data_week_insert_pa(__g_sensor_history_data.pa.data_week, &__g_sensor_present_data.pa, now);

    __sensor_history_data_week_insert(__gp_wbgt_history->in.data_week, &__g_wbgt_in_present, now);
    __sensor_history_data_week_insert(__gp_wbgt_history->out.data_week, &__g_wbgt_out_present, now);

    xSemaphoreGive(__g_data_mutex);
    __sensor_history_data_save();

}

static int dummy_loop = 2;      // 時間取得が割るまでのダミーループ
static void __sensor_history_data_update_callback(void* arg)
{
    static int last_hour = DAY_MAX+1;
    static int last_day  = 32;
    static time_t  last_timestamp1 = 0;
    static time_t  last_timestamp2 = 0;
    time_t now = 0;

    now = time(NULL);

    //  todo test
    // static int time_cnt = 1;
    // now += time_cnt * 3600;
    // time_cnt++;

    struct tm timeinfo = { 0 };
    localtime_r( &now, &timeinfo);

    char strftime_buf[64];
    strftime(strftime_buf, sizeof(strftime_buf), "%c", &timeinfo);

    //int cur_hour = timeinfo.tm_hour;
    int cur_hour = (((timeinfo.tm_hour * 60) + timeinfo.tm_min) * 60) / SECOND_ADJUST;
    int cur_day  = timeinfo.tm_mday;

    ESP_LOGI(TAG, "__sensor_history_data_update_callback: %s [%d:%d] [%d:%d:%d] [%02d:%02d]", strftime_buf, cur_hour, last_hour,timeinfo.tm_mday,timeinfo.tm_wday,timeinfo.tm_yday, timeinfo.tm_hour,timeinfo.tm_min);

    //if greater than 2020 year mean time is right 
    if( timeinfo.tm_year  < 120) { 
        ESP_LOGI(TAG, "The time is not right!!!");
        return;
    }

    __sensor_history_data_check( now);

    if(dummy_loop != 0){
        dummy_loop--;
        return;
    }

    // Hour change and the duration is greater than 1 hour (to prevent hour change during time zone synchronization) 
    // 小时变化并且 时长大于1h （防止在时区同步时, 小时变化的情况）
    // SECOND_ADJUST分単位でupdateする
    if( cur_hour != last_hour  &&  ((now - last_timestamp1) > SECOND_ADJUST) ) {

        last_hour = cur_hour;
        
        if( last_timestamp1 == 0) {
            last_timestamp1 = ((now - SECOND_ADJUST)/SECOND_ADJUST) * SECOND_ADJUST;
        }
        ESP_LOGI(TAG, "__sensor_history_data_update_callback: day update [lasttimestamp1:%d] ", last_timestamp1);
       
        struct updata_queue_msg msg = {
            .flag = 1,
            .time = last_timestamp1,
        };

        xQueueSendFromISR(updata_queue_handle, &msg, NULL);
        //__sensor_history_data_day_update(last_timestamp1);

        last_timestamp1 = ((now)/SECOND_ADJUST) * SECOND_ADJUST; // Sample at the hour        
    }

    // week update check
    if( cur_day != last_day  &&  ((now - last_timestamp2) > (SECOND_ADJUST*DAY_MAX))) {
        last_day = cur_day;
        ESP_LOGI(TAG, "__sensor_history_data_update_callback: week update [lasttimestamp2:%d] ", last_timestamp2);

        if( last_timestamp2 == 0) {
            last_timestamp2 = ((now - SECOND_ADJUST * DAY_MAX) / (SECOND_ADJUST * DAY_MAX)) * (SECOND_ADJUST * DAY_MAX);
        }

        struct updata_queue_msg msg = {
            .flag = 2,
            .time = last_timestamp2,
        };

        xQueueSendFromISR(updata_queue_handle, &msg, NULL);

        //__sensor_history_data_week_update(last_timestamp2);
        
        last_timestamp2 = ((now) / (SECOND_ADJUST * DAY_MAX)) * (SECOND_ADJUST * DAY_MAX); //Sample at the day
    }
}

static __sensor_history_data_update_init(void)
{
    const esp_timer_create_args_t timer_args = {
            .callback = &__sensor_history_data_update_callback,
            /* argument specified here will be passed to timer callback function */
            .arg = (void*) sensor_history_data_timer_handle,
            .name = "sensor data update"
    };
    ESP_ERROR_CHECK( esp_timer_create(&timer_args, &sensor_history_data_timer_handle));
    ESP_ERROR_CHECK(esp_timer_start_periodic(sensor_history_data_timer_handle, 1000000 * 10)); //10s

}

static void sensor_history_data_updata_task(void *arg)
{
    struct updata_queue_msg msg = {};
    while(1) {
        if(xQueueReceive(updata_queue_handle, &msg, portMAX_DELAY)) {
            int check_atomosf = 0;
            if( msg.flag == 1) {
                ESP_LOGI(TAG, "update day history data");
                __sensor_history_data_day_update(msg.time);
                check_atomosf++;
            } else if( msg.flag == 2) {
                ESP_LOGI(TAG, "update week history data");
                __sensor_history_data_week_update(msg.time);
                //check_atomosf++;
            }
            if(check_atomosf != 0){
                time_t pnow = msg.time - (60*60*24); // minus 1day
                struct tm timeinfo = { 0 };
                localtime_r( &pnow, &timeinfo);
                int prev_mday = timeinfo.tm_mday;

                __check_atmosphere(prev_mday);
                __atmosphere_info_update();
            }
        }

    }
}

static void __sensor_history_data_restore(void)
{
    esp_err_t ret = 0;

    size_t len = sizeof(__g_sensor_history_data);
    
    ret = indicator_storage_read(SENSOR_HISTORY_DATA_STORAGE, (void *)&__g_sensor_history_data, &len);
    if( ret == ESP_OK  && len== (sizeof(__g_sensor_history_data)) ) {
        ESP_LOGI(TAG, "sensor history data read successful");
    } else {
        // err or not find
        if( ret == ESP_ERR_NVS_NOT_FOUND) {
            ESP_LOGI(TAG, "sensor history data not find");
        } else {
            ESP_LOGI(TAG, "sensor history data read err:%d", ret);
        }
        memset(&__g_sensor_history_data, 0 ,sizeof(__g_sensor_history_data));
    }
}

// data record
static void __sensor_present_data_update(struct sensor_present_data *p_data, float vaule)
{
    xSemaphoreTake(__g_data_mutex, portMAX_DELAY);
    p_data->per_hour_cnt++;
    p_data->sum += vaule;
    p_data->average = p_data->sum / p_data->per_hour_cnt;
    p_data->latest_value = vaule;


    p_data->per_day_cnt++;
    if( p_data->per_day_cnt != 1) {
        if( p_data->day_min > vaule) {
            p_data->day_min = vaule;
        }
        if( p_data->day_max < vaule) {
            p_data->day_max = vaule;
        }
    } else {
        p_data->day_min = vaule;
        p_data->day_max = vaule;
    }
    xSemaphoreGive(__g_data_mutex);
}
// data record
static void __sensor_present_data_update_pa(struct sensor_present_data *p_data, float vaule)
{
    xSemaphoreTake(__g_data_mutex, portMAX_DELAY);
    p_data->per_hour_cnt++;
    p_data->sum += vaule;
    p_data->average = p_data->sum / p_data->per_hour_cnt;
    p_data->latest_value = vaule;


    p_data->per_day_cnt++;
    if( p_data->per_day_cnt != 1) {
        if( p_data->day_min > vaule) {
            p_data->day_min = vaule;
        }
        if( p_data->day_max < vaule) {
            p_data->day_max = vaule;
        }
    } else {
        p_data->day_min = vaule;
        p_data->day_max = vaule;
    }
    __pa_window_add(vaule);
    //ESP_LOGI(TAG, "================ update PA:%d(min:%d max:%d) ================" ,p_data->per_day_cnt, (int)p_data->day_min, (int)p_data->day_max);

    xSemaphoreGive(__g_data_mutex);
}

static int __data_parse_handle(uint8_t *p_data, ssize_t len)
{
    uint8_t pkt_type = p_data[0];
    switch ( pkt_type)
    {
        case PKT_TYPE_SENSOR_SCD41_CO2: {
            struct view_data_sensor_data data;
            if( len < (sizeof(data.vaule) +1)) {
                break;
            }
    
            data.sensor_type = SENSOR_DATA_CO2;
            memcpy(&data.vaule, &p_data[1], sizeof(data.vaule));
            __sensor_present_data_update(&__g_sensor_present_data.co2, data.vaule);

            esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_DATA, \
                           &data, sizeof(struct view_data_sensor_data ), portMAX_DELAY);
            break; 
        } 
        
        case PKT_TYPE_SENSOR_SHT41_TEMP: {
            struct view_data_sensor_data data;
            if( len < (sizeof(data.vaule) +1)) {
                break;
            }
    
            data.sensor_type = SENSOR_DATA_TEMP;
            memcpy(&data.vaule, &p_data[1], sizeof(data.vaule));
            // 測定失敗(NaN)は履歴にもWBGTにも使わない。続けばWBGTは不明になる
            if( !isnan(data.vaule) ) {
                __sensor_present_data_update(&__g_sensor_present_data.temp, data.vaule);
                indicator_wbgt_alert_temp_set(data.vaule);
            }

            esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_DATA, \
                           &data, sizeof(struct view_data_sensor_data ), portMAX_DELAY);
            break;
        } 

        case PKT_TYPE_SENSOR_SHT41_HUMIDITY: {
            struct view_data_sensor_data data;
            if( len < (sizeof(data.vaule) +1)) {
                break;
            }
        
            data.sensor_type = SENSOR_DATA_HUMIDITY;
            memcpy(&data.vaule, &p_data[1], sizeof(data.vaule));
            // 測定失敗(NaN)は履歴にもWBGTにも使わない。続けばWBGTは不明になる
            if( !isnan(data.vaule) ) {
                __sensor_present_data_update(&__g_sensor_present_data.humidity, data.vaule);
                indicator_wbgt_alert_humidity_set(data.vaule);
            }

            esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_DATA, \
                           &data, sizeof(struct view_data_sensor_data ), portMAX_DELAY);
            break;
        } 

        case PKT_TYPE_SENSOR_TVOC_INDEX: {
            struct view_data_sensor_data data;
            if( len < (sizeof(data.vaule) +1)) {
                break;
            }
    
            data.sensor_type = SENSOR_DATA_TVOC;
            memcpy(&data.vaule, &p_data[1], sizeof(data.vaule));
            __sensor_present_data_update(&__g_sensor_present_data.tvoc, data.vaule);

            esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_DATA, \
                           &data, sizeof(struct view_data_sensor_data ), portMAX_DELAY);
            break; 
        } 
        case PKT_TYPE_SENSOR_DPS310_PA: {
            struct view_data_sensor_data data;
            if( len < (sizeof(data.vaule) +1)) {
                break;
            }
    
            data.sensor_type = SENSOR_DATA_PA;
            memcpy(&data.vaule, &p_data[1], sizeof(data.vaule));
            __sensor_present_data_update_pa(&__g_sensor_present_data.pa, data.vaule);

            esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_DATA, \
                           &data, sizeof(struct view_data_sensor_data ), portMAX_DELAY);
            __atmosphere_info_update();
            break; 
        } 

        default:
            break;
    }

}

static int __cmd_send(uint8_t cmd, void *p_data, uint8_t len)
{
    uint8_t buf[32] = {0};
    uint8_t data[32] = {0};

    if( len > 31) {
        return -1;
    }
    
    uint8_t index =1;

    data[0] = cmd;

    if( len > 0 && p_data != NULL) {
        memcpy(&data[1], p_data, len);
        index += len;
    }
    cobs_encode_result ret = cobs_encode(buf, sizeof(buf),  data, index);
#if 1//SENSOR_COMM_DEBUG
    ESP_LOGI(TAG, "encode status:%d, len:%d",  ret.status,  ret.out_len);
    for(int i=0; i < ret.out_len; i++ ) {
        printf( "0x%x ", buf[i] );
    }
    printf("\r\n");
#endif

    if( ret.status == COBS_ENCODE_OK ) {
        return uart_write_bytes(ESP32_COMM_PORT_NUM,  buf, ret.out_len+1);
    }
    return -1;
}

static void esp32_rp2040_comm_task(void *arg)
{
    uart_config_t uart_config = {
        .baud_rate = ESP32_COMM_BAUD_RATE,
        .data_bits = UART_DATA_8_BITS,
        .parity    = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    int intr_alloc_flags = 0;

    ESP_ERROR_CHECK(uart_driver_install(ESP32_COMM_PORT_NUM, BUF_SIZE * 2, 0, 0, NULL, intr_alloc_flags));
    ESP_ERROR_CHECK(uart_param_config(ESP32_COMM_PORT_NUM, &uart_config));
    ESP_ERROR_CHECK(uart_set_pin(ESP32_COMM_PORT_NUM, ESP32_RP2040_TXD, ESP32_RP2040_RXD, ESP32_RP2040_RTS, ESP32_RP2040_CTS));

    __cmd_send(PKT_TYPE_CMD_POWER_ON, NULL, 0);
    cobs_decode_result ret;
    
    while (1) {
        int len = uart_read_bytes(ESP32_COMM_PORT_NUM, erc_buf, (BUF_SIZE - 1), 1 / portTICK_PERIOD_MS);
#if SENSOR_COMM_DEBUG
        ESP_LOGI(TAG, "len:%d",  len);
#endif 
        int index  = 0;
        uint8_t *p_buf_start =  erc_buf;
        uint8_t *p_buf_end = erc_buf;
        if( len > 0 ) {

#if SENSOR_COMM_DEBUG
            printf("recv:  ");
            for(int i=0; i < len; i++ ) {
                printf( "0x%x ", erc_buf[i] );
            }
            printf("\r\n");
#endif 
            while ( p_buf_start < (erc_buf + len)) {
                uint8_t *p_buf_end = p_buf_start;
                while( p_buf_end < (erc_buf + len) ) {
                    if( *p_buf_end == 0x00) {
                        break;
                    }
                    p_buf_end++;
                }
                // decode buf 
                memset(erc_data, 0, sizeof(erc_data));
                ret = cobs_decode(erc_data, sizeof(erc_data),  p_buf_start, p_buf_end - p_buf_start);

#if SENSOR_COMM_DEBUG
                ESP_LOGI(TAG, "decode status:%d, len:%d, type:0x%x  ",  ret.status,  ret.out_len, erc_data[0]);
                printf("decode: ");
                for(int i=0; i < ret.out_len; i++ ) {
                    printf( "0x%x ", erc_data[i] );
                }
                printf("\r\n");
#endif 
                if( ret.out_len > 1  &&  ret.status == COBS_DECODE_OK ) { //todo  ret.status
                    __data_parse_handle((uint8_t *)erc_data, ret.out_len);
                }

                p_buf_start = p_buf_end + 1; // next message
            }
        }
    }
}

static void __beep_cfg_restore(void)
{
    bool enable = true;
    size_t len = sizeof(enable);
    esp_err_t ret = indicator_storage_read(BEEP_CFG_STORAGE, (void *)&enable, &len);
    if( ret == ESP_OK && len == sizeof(enable) ) {
        __g_beep_enable = enable;
    }
    ESP_LOGI(TAG, "beep cfg:%d", __g_beep_enable);
}

static void __beep_cfg_apply(bool enable)
{
    __g_beep_enable = enable;
    if( enable ) {
        indicator_sensor_alert_beep(); // Onにした時に音を確認できるよう試しに鳴らす
    }
    esp_err_t ret = indicator_storage_write(BEEP_CFG_STORAGE, (void *)&enable, sizeof(enable));
    ESP_LOGI(TAG, "beep cfg:%d, save ret:%d", enable, ret);
}

static void __sensor_shutdown(void)
{
    int ret = 0;
    ret = __cmd_send(PKT_TYPE_CMD_SHUTDOWN, NULL, 0);
    if( ret <= 0) {
        ESP_LOGI(TAG, "sensor shutdown fail!. %d", ret);
    }
}

static void __view_event_handler(void* handler_args, esp_event_base_t base, int32_t id, void* event_data)
{
    int i;
    switch (id)
    {
        case VIEW_EVENT_SENSOR_TEMP_HISTORY: {
            ESP_LOGI(TAG, "event: VIEW_EVENT_SENSOR_TEMP_HISTORY");
            struct view_data_sensor_history_data data;
            __sensor_history_data_get( &__g_sensor_history_data.temp,  &data);
            data.sensor_type = SENSOR_DATA_TEMP;
            data.resolution  = 1;
            esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_DATA_HISTORY, &data, sizeof(struct view_data_sensor_history_data ), portMAX_DELAY);
            break;
        }

        case VIEW_EVENT_SENSOR_HUMIDITY_HISTORY: {
            ESP_LOGI(TAG, "event: VIEW_EVENT_SENSOR_HUMIDITY_HISTORY");
            struct view_data_sensor_history_data data;
            __sensor_history_data_get( &__g_sensor_history_data.humidity,  &data);
            data.sensor_type = SENSOR_DATA_HUMIDITY;
            data.resolution  = 0;
            esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_DATA_HISTORY, &data, sizeof(struct view_data_sensor_history_data ), portMAX_DELAY);
            break;
        }
        case VIEW_EVENT_SENSOR_CO2_HISTORY: {
            ESP_LOGI(TAG, "event: VIEW_EVENT_SENSOR_CO2_HISTORY");
            struct view_data_sensor_history_data data;
            __sensor_history_data_get( &__g_sensor_history_data.co2,  &data);
            data.sensor_type = SENSOR_DATA_CO2;
            data.resolution  = 0;
            esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_DATA_HISTORY, &data, sizeof(struct view_data_sensor_history_data ), portMAX_DELAY);
            break;
        }
        case VIEW_EVENT_SENSOR_TVOC_HISTORY: {
            ESP_LOGI(TAG, "event: VIEW_EVENT_SENSOR_TVOC_HISTORY");
            struct view_data_sensor_history_data data;
            __sensor_history_data_get( &__g_sensor_history_data.tvoc,  &data);
            data.sensor_type = SENSOR_DATA_TVOC;
            data.resolution  = 0;
            esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_DATA_HISTORY, &data, sizeof(struct view_data_sensor_history_data ), portMAX_DELAY);
            break;
        }
        case VIEW_EVENT_SENSOR_PA_HISTORY: {
            ESP_LOGI(TAG, "event: VIEW_EVENT_SENSOR_PA_HISTORY");
            struct view_data_sensor_history_data data;
            __sensor_history_data_get( &__g_sensor_history_data.pa,  &data);
            data.sensor_type = SENSOR_DATA_PA;
            data.resolution  = 0;
            esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_DATA_HISTORY, &data, sizeof(struct view_data_sensor_history_data ), portMAX_DELAY);
            break;
        }

        case VIEW_EVENT_SENSOR_WBGT_HISTORY: {
            bool is_out = *(bool *)event_data;
            ESP_LOGI(TAG, "event: VIEW_EVENT_SENSOR_WBGT_HISTORY out:%d", is_out);
            struct view_data_sensor_history_data data;
            __sensor_history_data_get( is_out ? &__gp_wbgt_history->out : &__gp_wbgt_history->in,  &data);
            data.sensor_type = is_out ? SENSOR_DATA_WBGT_OUT : SENSOR_DATA_WBGT_IN;
            data.resolution  = 1;
            esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_DATA_HISTORY, &data, sizeof(struct view_data_sensor_history_data ), portMAX_DELAY);
            break;
        }

        case VIEW_EVENT_SHUTDOWN: {
            ESP_LOGI(TAG, "event: VIEW_EVENT_SHUTDOWN");
            __sensor_shutdown();
            break;
        }
        case VIEW_EVENT_BEEP_CFG_APPLY: {
            __beep_cfg_apply(*(bool *)event_data);
            break;
        }
//debug ui 
#if 0
        case VIEW_EVENT_SENSOR_TEMP_HISTORY: {
            ESP_LOGI(TAG, "event: VIEW_EVENT_SENSOR_TEMP_HISTORY");
            struct view_data_sensor_history_data data;
            data.sensor_type = SENSOR_DATA_TEMP;
            data.resolution = 1;

            //test
            float min=100;
            float max=0;
            
            time_t now = 0;
            time(&now);
            time_t time1 = (time_t)(now / 3600) * 3600;
            time_t time2 = (time_t)(now / 3600 / 24) * 3600 * 24;
            
            for(i = 0; i < 24; i++) { 
                data.data_day[i].data = (float)lv_rand(10, 40);
                data.data_day[i].timestamp = time1 + i *3600;
                data.data_day[i].valid = true;

                if( min > data.data_day[i].data) {
                    min = data.data_day[i].data;
                }
                if( max < data.data_day[i].data) {
                    max = data.data_day[i].data;
                }
            }
            data.day_max = max;
            data.day_min = min;

            min=100;
            max=0;

            for(i = 0; i < 7; i++) { 
                data.data_week[i].min = (float)lv_rand(10, 20);
                data.data_week[i].max = (float)lv_rand(20, 40);
                data.data_week[i].timestamp =  time2 + i * 3600 * 24;;
                data.data_week[i].valid = true;
                
                if( min > data.data_week[i].min) {
                    min = data.data_week[i].min;
                }
                if( max < data.data_week[i].max) {
                    max = data.data_week[i].max;
                }
            }
            data.week_max = max;
            data.week_min = min;

            esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_DATA_HISTORY, &data, sizeof(struct view_data_sensor_history_data ), portMAX_DELAY);
            break;
        }
        case VIEW_EVENT_SENSOR_HUMIDITY_HISTORY: {
            ESP_LOGI(TAG, "event: VIEW_EVENT_SENSOR_HUMIDITY_HISTORY");
            struct view_data_sensor_history_data data;
            data.sensor_type = SENSOR_DATA_HUMIDITY;
            data.resolution = 0;

            //test
            float min=100;
            float max=0;

            time_t now = 0;
            time(&now);
            time_t time1 = (time_t)(now / 3600) * 3600;
            time_t time2 = (time_t)(now / 3600 / 24) * 3600 * 24;
            
            for(i = 0; i < 24; i++) { 
                data.data_day[i].data = (float)lv_rand(30, 50);
                data.data_day[i].timestamp = time1 + i *3600;
                data.data_day[i].valid = true;
                if( min > data.data_day[i].data) {
                    min = data.data_day[i].data;
                }
                if( max < data.data_day[i].data) {
                    max = data.data_day[i].data;
                }
            }
            data.day_max = max;
            data.day_min = min;

            min=100;
            max=0;
            for(i = 0; i < 7; i++) { 
                data.data_week[i].max = (float)lv_rand(40, 50);
                data.data_week[i].min = (float)lv_rand(30, 40);
                data.data_week[i].timestamp =  time2 + i * 3600 * 24;;
                data.data_week[i].valid = true;
                if( min > data.data_week[i].min) {
                    min = data.data_week[i].min;
                }
                if( max < data.data_week[i].max) {
                    max = data.data_week[i].max;
                }
            }
            data.week_max = max;
            data.week_min = min;
            esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_DATA_HISTORY, &data, sizeof(struct view_data_sensor_history_data ), portMAX_DELAY);
            break;
        }
        case VIEW_EVENT_SENSOR_TVOC_HISTORY: {
            ESP_LOGI(TAG, "event: VIEW_EVENT_SENSOR_TVOC_HISTORY");
            struct view_data_sensor_history_data data;
            data.sensor_type = SENSOR_DATA_TVOC;
            data.resolution = 0;

            //test
            float min=120;
            float max=0;

            time_t now = 0;
            time(&now);
            time_t time1 = (time_t)(now / 3600) * 3600;
            time_t time2 = (time_t)(now / 3600 / 24) * 3600 * 24;
            
            for(i = 0; i < 24; i++) { 
                data.data_day[i].data = (float)lv_rand(100, 120);
                data.data_day[i].timestamp = time1 + i *3600;
                data.data_day[i].valid = true;
                if( min > data.data_day[i].data) {
                    min = data.data_day[i].data;
                }
                if( max < data.data_day[i].data) {
                    max = data.data_day[i].data;
                }
            }
            data.day_max = max;
            data.day_min = min;

            min=120;
            max=0;
            for(i = 0; i < 7; i++) { 
                data.data_week[i].max = (float)lv_rand(100, 120);
                data.data_week[i].min = (float)lv_rand(0, 100);
                data.data_week[i].timestamp =  time2 + i * 3600 * 24;;
                data.data_week[i].valid = true;
                if( min > data.data_week[i].min) {
                    min = data.data_week[i].min;
                }
                if( max < data.data_week[i].max) {
                    max = data.data_week[i].max;
                }
            }
            data.week_max = max;
            data.week_min = min;
            esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_DATA_HISTORY, &data, sizeof(struct view_data_sensor_history_data ), portMAX_DELAY);
            break;
        }
        case VIEW_EVENT_SENSOR_CO2_HISTORY: {
            ESP_LOGI(TAG, "event: VIEW_EVENT_SENSOR_CO2_HISTORY");
            struct view_data_sensor_history_data data;
            data.sensor_type = SENSOR_DATA_CO2;
            data.resolution = 0;

            //test
            float min=700;
            float max=0;

            time_t now = 0;
            time(&now);
            time_t time1 = (time_t)(now / 3600) * 3600;
            time_t time2 = (time_t)(now / 3600 / 24) * 3600 * 24;
            
            for(i = 0; i < 24; i++) { 
                data.data_day[i].data = (float)lv_rand(500, 600);
                data.data_day[i].timestamp = time1 + i *3600;
                data.data_day[i].valid = true;
                if( min > data.data_day[i].data) {
                    min = data.data_day[i].data;
                }
                if( max < data.data_day[i].data) {
                    max = data.data_day[i].data;
                }
            }
            data.day_max = max;
            data.day_min = min;

            min=700;
            max=0;
            for(i = 0; i < 7; i++) { 
                data.data_week[i].min = (float)lv_rand(500, 600);
                data.data_week[i].max = (float)lv_rand(600, 700);
                data.data_week[i].timestamp =  time2 + i * 3600 * 24;;
                data.data_week[i].valid = true;
                if( min > data.data_week[i].min) {
                    min = data.data_week[i].min;
                }
                if( max < data.data_week[i].max) {
                    max = data.data_week[i].max;
                }
            }
            data.week_max = max;
            data.week_min = min;
            esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_DATA_HISTORY, &data, sizeof(struct view_data_sensor_history_data ), portMAX_DELAY);
            break;
        }
#endif

    default:
        break;
    }
}

int indicator_sensor_init(void)
{
    __g_data_mutex  =  xSemaphoreCreateMutex();

    updata_queue_handle = xQueueCreate(5*2, sizeof( struct updata_queue_msg));

    __gp_wbgt_history = heap_caps_calloc(1, sizeof(struct wbgt_history), MALLOC_CAP_SPIRAM);
    ESP_ERROR_CHECK(__gp_wbgt_history != NULL ? ESP_OK : ESP_ERR_NO_MEM);

    __sensor_history_data_restore();
    __beep_cfg_restore();
    esp_event_post_to(view_event_handle, VIEW_EVENT_BASE, VIEW_EVENT_BEEP_CFG, &__g_beep_enable, sizeof(__g_beep_enable), portMAX_DELAY);

    __sensor_history_data_update_init();
    indicator_wbgt_alert_init();

    xTaskCreate(esp32_rp2040_comm_task, "esp32_rp2040_comm_task", ESP32_RP2040_COMM_TASK_STACK_SIZE, NULL, 2, NULL);

    xTaskCreate(sensor_history_data_updata_task, "sensor_history_data_updata_task", 1024*4, NULL, 6, NULL);

    ESP_ERROR_CHECK(esp_event_handler_instance_register_with(view_event_handle, 
                                                            VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_TEMP_HISTORY, 
                                                            __view_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register_with(view_event_handle, 
                                                            VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_HUMIDITY_HISTORY, 
                                                            __view_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register_with(view_event_handle, 
                                                            VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_TVOC_HISTORY, 
                                                            __view_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register_with(view_event_handle, 
                                                            VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_CO2_HISTORY, 
                                                            __view_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register_with(view_event_handle, 
                                                            VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_PA_HISTORY, 
                                                            __view_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register_with(view_event_handle, 
                                                            VIEW_EVENT_BASE, VIEW_EVENT_SHUTDOWN, 
                                                            __view_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register_with(view_event_handle, 
                                                            VIEW_EVENT_BASE, VIEW_EVENT_BEEP_CFG_APPLY, 
                                                            __view_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register_with(view_event_handle, 
                                                            VIEW_EVENT_BASE, VIEW_EVENT_SENSOR_WBGT_HISTORY, 
                                                            __view_event_handler, NULL, NULL));
}

