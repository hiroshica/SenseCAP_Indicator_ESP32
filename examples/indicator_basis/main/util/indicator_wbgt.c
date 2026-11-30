#include "indicator_wbgt.h"
#include <math.h>
#include <stdint.h>

#define TEMP_MIN    21
#define TEMP_MAX    40
#define TEMP_NUM    (TEMP_MAX - TEMP_MIN + 1)
#define HUM_MIN     20
#define HUM_STEP    5
#define HUM_NUM     17

// 日本生気象学会「日常生活における熱中症予防指針」Ver.4 室内用のWBGT簡易推定図
// 行: 気温21～40℃(1℃ごと), 列: 相対湿度20～100%(5%ごと)
static const uint8_t wbgt_indoor_table[TEMP_NUM][HUM_NUM] = {
    { 14, 14, 15, 15, 16, 16, 17, 17, 18, 18, 19, 19, 19, 20, 20, 21, 21 }, // 21
    { 15, 15, 16, 16, 17, 17, 18, 18, 19, 19, 20, 20, 20, 21, 21, 22, 22 }, // 22
    { 15, 16, 16, 17, 18, 18, 19, 19, 20, 20, 20, 21, 21, 22, 22, 23, 23 }, // 23
    { 16, 17, 17, 18, 18, 19, 19, 20, 20, 21, 21, 22, 22, 23, 23, 24, 24 }, // 24
    { 17, 17, 18, 19, 19, 20, 20, 21, 21, 22, 22, 23, 23, 24, 24, 25, 25 }, // 25
    { 18, 18, 19, 20, 20, 21, 21, 22, 22, 23, 23, 24, 24, 25, 25, 26, 26 }, // 26
    { 18, 19, 20, 20, 21, 22, 22, 23, 23, 24, 24, 25, 25, 26, 26, 27, 27 }, // 27
    { 19, 20, 21, 21, 22, 22, 23, 24, 24, 25, 25, 26, 26, 27, 27, 28, 28 }, // 28
    { 20, 21, 21, 22, 23, 23, 24, 24, 25, 26, 26, 27, 27, 28, 28, 29, 29 }, // 29
    { 21, 21, 22, 23, 23, 24, 25, 25, 26, 26, 27, 28, 28, 29, 29, 30, 30 }, // 30
    { 21, 22, 23, 24, 24, 25, 26, 26, 27, 27, 28, 29, 29, 30, 30, 31, 31 }, // 31
    { 22, 23, 24, 24, 25, 26, 26, 27, 28, 28, 29, 29, 30, 31, 31, 32, 32 }, // 32
    { 23, 24, 25, 25, 26, 27, 27, 28, 29, 29, 30, 30, 31, 31, 32, 33, 33 }, // 33
    { 24, 25, 25, 26, 27, 28, 28, 29, 30, 30, 31, 31, 32, 32, 33, 34, 34 }, // 34
    { 24, 25, 26, 27, 28, 28, 29, 30, 30, 31, 32, 32, 33, 33, 34, 34, 35 }, // 35
    { 25, 26, 27, 28, 29, 29, 30, 31, 31, 32, 33, 33, 34, 34, 35, 35, 36 }, // 36
    { 26, 27, 28, 29, 29, 30, 31, 32, 32, 33, 34, 34, 35, 35, 36, 36, 37 }, // 37
    { 27, 28, 29, 29, 30, 31, 32, 33, 33, 34, 35, 35, 36, 36, 37, 37, 38 }, // 38
    { 27, 28, 29, 30, 31, 32, 33, 33, 34, 35, 35, 36, 37, 37, 38, 38, 39 }, // 39
    { 28, 29, 30, 31, 32, 33, 34, 34, 35, 36, 36, 37, 38, 38, 39, 39, 40 }, // 40
};

static enum wbgt_level __wbgt_level_get(int value)
{
    if( value >= 31 ) {
        return WBGT_LEVEL_DANGER;
    } else if( value >= 28 ) {
        return WBGT_LEVEL_SEVERE;
    } else if( value >= 25 ) {
        return WBGT_LEVEL_WARNING;
    }
    return WBGT_LEVEL_CAUTION;
}

struct wbgt_result indicator_wbgt_indoor(float temp, float humidity)
{
    struct wbgt_result result = { WBGT_LEVEL_UNKNOWN, false, 0 };

    // AHT20の測定範囲(-40～85℃, 0～100%)を外れた値は使わない。NaNもここで除く
    if( !(temp >= -40.0f && temp <= 85.0f && humidity >= 0.0f && humidity <= 100.0f) ) {
        return result;
    }

    if( temp > TEMP_MAX ) {
        // 図より暑い。数値は分からないので危険として扱う
        result.level = WBGT_LEVEL_DANGER;
        return result;
    }
    if( temp < TEMP_MIN ) {
        // 図より涼しい。21℃・100%でも21なので、25には届かない
        result.level = WBGT_LEVEL_CAUTION;
        return result;
    }

    // 警告が遅れないように、マスの間の値は気温も湿度も高い方のマスを使う。
    // 湿度20%未満は20%のマスを使う(実際より低くはならない)
    int row = (int)ceilf(temp) - TEMP_MIN;
    int col = 0;
    if( humidity > HUM_MIN ) {
        col = (int)ceilf((humidity - HUM_MIN) / HUM_STEP);
    }

    result.value = wbgt_indoor_table[row][col];
    result.has_value = true;
    result.level = __wbgt_level_get(result.value);
    return result;
}

struct wbgt_result indicator_wbgt_outdoor(float temp, float humidity, float solar, float wind)
{
    struct wbgt_result result = { WBGT_LEVEL_UNKNOWN, false, 0 };

    // 範囲外の値は使わない。NaNもここで除く
    if( !(temp >= -60.0f && temp <= 60.0f && humidity >= 0.0f && humidity <= 100.0f &&
          solar >= 0.0f && solar <= 1500.0f && wind >= 0.0f && wind <= 100.0f) ) {
        return result;
    }

    float sr = solar / 1000.0f; // 式ではkW/m2
    float wbgt = 0.735f * temp + 0.0374f * humidity + 0.00292f * temp * humidity
                 + 7.619f * sr - 4.557f * sr * sr - 0.0572f * wind - 4.064f;

    result.value = (int)floorf(wbgt + 0.5f);
    result.has_value = true;
    result.level = __wbgt_level_get(result.value);
    return result;
}

#define BEEP_REARM_SEC  (600)

bool indicator_wbgt_beep_check(struct wbgt_beep_state *p_state, enum wbgt_level level, int64_t now_sec)
{
    if( level == WBGT_LEVEL_UNKNOWN ) {
        p_state->lower_since = 0; // 不明な間は、下がった時間に数えない
        return false;
    }

    int current = (level >= WBGT_LEVEL_SEVERE) ? (int)level : 0;

    if( current > p_state->beeped_level ) {
        p_state->beeped_level = current;
        p_state->lower_since = 0;
        return true;
    }

    if( current == p_state->beeped_level ) {
        p_state->lower_since = 0;
    } else if( p_state->lower_since == 0 ) {
        p_state->lower_since = now_sec;
    } else if( now_sec - p_state->lower_since >= BEEP_REARM_SEC ) {
        p_state->beeped_level = current;
        p_state->lower_since = 0;
    }
    return false;
}
