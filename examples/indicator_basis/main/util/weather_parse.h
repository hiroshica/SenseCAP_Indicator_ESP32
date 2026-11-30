#ifndef WEATHER_PARSE_H
#define WEATHER_PARSE_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// 屋外の気象データ
struct weather_data {
    float temp;     // 気温(℃)
    float humidity; // 相対湿度(%)
    float solar;    // 全天日射量(W/m2)
    float wind;     // 風速(m/s)
};

// Open-Meteoの応答(JSON)を読む。4つの値がそろわないときや単位が違うときはfalse
bool weather_parse(const char *p_json, struct weather_data *p_data);

// ip-api.comの応答(JSON)から緯度と経度を読む。正しい値がないときはfalse
bool weather_location_parse(const char *p_json, float *p_lat, float *p_lon);

#ifdef __cplusplus
}
#endif

#endif
