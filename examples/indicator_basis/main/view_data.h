#ifndef VIEW_DATA_H
#define VIEW_DATA_H

#include "config.h"
#include "history.h"
#include "indicator_wbgt.h"

#ifdef __cplusplus
extern "C" {
#endif

enum start_screen{
    SCREEN_SENSECAP_LOG, //todo
    SCREEN_WIFI_CONFIG,
};


#define WIFI_SCAN_LIST_SIZE  15

struct view_ip4_addr {
    uint32_t addr;  /*!< IPv4 address */
};
typedef struct view_ip4_addr view_ip4_addr_t;

struct view_data_wifi_st
{
    bool   is_connected;
    bool   is_connecting;
    bool   is_network;  //is connect network
    char   ssid[32];
    int8_t rssi;
    view_ip4_addr_t ipaddr;
};


struct view_data_wifi_config
{
    char    ssid[32];
    uint8_t password[64];
    bool    have_password;
};

struct view_data_wifi_item
{
    char   ssid[32];
    bool   auth_mode;
    int8_t rssi;
};

struct view_data_wifi_list
{
    bool  is_connect;
    struct view_data_wifi_item  connect;
    uint16_t cnt;
    struct view_data_wifi_item aps[WIFI_SCAN_LIST_SIZE];
};

struct view_data_wifi_connet_ret_msg 
{
    uint8_t ret; //0:successfull , 1: failure
    char    msg[64];
};

struct view_data_display
{
    int   brightness; //0~100
    bool  sleep_mode_en;       //Turn Off Screen
    int   sleep_mode_time_min;  
};

struct view_data_time_cfg
{
    bool    time_format_24;

    bool    auto_update; //time auto update
    time_t  time;       // use when auto_update is true
    bool    set_time; 

    bool    auto_update_zone;  // use when  auto_update  is true
    int8_t  zone;       // use when auto_update_zone is true
    
    bool    daylight;   // use when auto_update is true  
}__attribute__((packed));

struct sensor_data_average
{
    float   data;  //Average over the past hour
    time_t  timestamp;
    bool    valid;
};

struct sensor_data_minmax
{
    float   max;
    float   min;
    time_t  timestamp;
    bool    valid;
};

enum sensor_data_type{
    SENSOR_DATA_CO2,
    SENSOR_DATA_TVOC,
    SENSOR_DATA_TEMP,
    SENSOR_DATA_HUMIDITY,
    SENSOR_DATA_PA,
    SENSOR_DATA_WBGT_IN,    // グラフだけで使う
    SENSOR_DATA_WBGT_OUT,   // グラフだけで使う
};

struct view_data_sensor_data
{
    enum sensor_data_type sensor_type;
    float  vaule;
};

struct view_data_sensor_history_data
{
    enum sensor_data_type sensor_type;
    struct sensor_data_average data_day[DAY_MAX];
    struct sensor_data_minmax data_week[7];
    uint8_t resolution;
    
    float day_min;
    float day_max;
    
    float week_min;
    float week_max;
};

struct atmosphere_record
{
    bool  atmosphere_over10;
    float old_atmosphere;
    float now_atmosphere;
    float elaped_atmosphere;
    float now_temp;
    float now_hum;
};

// IPアドレスの下に表示する気圧
struct view_data_atmosphere_info
{
    bool  alert;    // true: 10分間に10hPa以上変動した
    float value;    // hPa  alert時は現在値、通常時は最後に記録した値
};

// 暑さ指数(WBGT)
struct view_data_wbgt
{
    struct wbgt_result in;  // 室内
    struct wbgt_result out; // 屋外
};


// 気象ニュース
struct view_data_news
{
    char   *p_text; // news_parse.hの形式の文章。受け取った画面側がfreeする
    time_t  time;   // 取得した時刻。0なら表示しない
};

enum {
    VIEW_EVENT_SCREEN_START = 0,  // uint8_t, enum start_screen, which screen when start

    VIEW_EVENT_TIME,  //  bool time_format_24
    
    VIEW_EVENT_WIFI_ST,   //view_data_wifi_st_t
    VIEW_EVENT_CITY,      // char city[32], max display 24 char

    VIEW_EVENT_SENSOR_DATA, // struct view_data_sensor_data

    //VIEW_EVENT_SENSOR_TEMP,  
    //VIEW_EVENT_SENSOR_HUMIDITY,
    //VIEW_EVENT_SENSOR_TVOC,
    //VIEW_EVENT_SENSOR_CO2,
    //VIEW_EVENT_SENSOR_PA,

    VIEW_EVENT_SENSOR_TEMP_HISTORY,
    VIEW_EVENT_SENSOR_HUMIDITY_HISTORY,
    VIEW_EVENT_SENSOR_TVOC_HISTORY,
    VIEW_EVENT_SENSOR_CO2_HISTORY,
    VIEW_EVENT_SENSOR_PA_HISTORY,

    VIEW_EVENT_SENSOR_DATA_HISTORY, //struct view_data_sensor_history_data


    VIEW_EVENT_WIFI_LIST,       //view_data_wifi_list_t
    VIEW_EVENT_WIFI_LIST_REQ,   // NULL
    VIEW_EVENT_WIFI_CONNECT,    // struct view_data_wifi_config

    VIEW_EVENT_WIFI_CONNECT_RET,   // struct view_data_wifi_connet_ret_msg


    VIEW_EVENT_WIFI_CFG_DELETE,


    VIEW_EVENT_TIME_CFG_UPDATE,  //  struct view_data_time_cfg
    VIEW_EVENT_TIME_CFG_APPLY,   //  struct view_data_time_cfg

    VIEW_EVENT_DISPLAY_CFG,         // struct view_data_display
    VIEW_EVENT_BRIGHTNESS_UPDATE,   // uint8_t brightness
    VIEW_EVENT_DISPLAY_CFG_APPLY,   // struct view_data_display. will save


    VIEW_EVENT_SHUTDOWN,      //NULL
    VIEW_EVENT_FACTORY_RESET, //NULL
    VIEW_EVENT_SCREEN_CTRL,   // bool  0:disable , 1:enable

    VIEW_EVENT_WBGT_ATOMOS,
    VIEW_EVENT_ATMOSPHERE_INFO, // struct view_data_atmosphere_info
    VIEW_EVENT_BEEP_CFG,        // bool  true: 鳴らす (保存値を画面に反映)
    VIEW_EVENT_BEEP_CFG_APPLY,  // bool  true: 鳴らす (画面での変更を保存)

    VIEW_EVENT_WBGT,                // struct view_data_wbgt
    VIEW_EVENT_WBGT_BEEP_CFG,       // bool  true: 鳴らす (保存値を画面に反映)
    VIEW_EVENT_WBGT_BEEP_CFG_APPLY, // bool  true: 鳴らす (画面での変更を保存)
    VIEW_EVENT_SENSOR_WBGT_HISTORY, // bool  true: 屋外, false: 室内

    VIEW_EVENT_NEWS,                // struct view_data_news

    VIEW_EVENT_ALL,
};



#ifdef __cplusplus
}
#endif

#endif
