#ifndef INDICATOR_WEATHER_H
#define INDICATOR_WEATHER_H

#include "config.h"
#include "weather_parse.h"

#ifdef __cplusplus
extern "C" {
#endif

// Open-Meteoから現在の気象データを取得する。終わるまで待つ。
// 緯度と経度は小数第1位に丸めて送る。成功したら0を返す
int indicator_weather_get(float lat, float lon, struct weather_data *p_data);

#ifdef __cplusplus
}
#endif

#endif
