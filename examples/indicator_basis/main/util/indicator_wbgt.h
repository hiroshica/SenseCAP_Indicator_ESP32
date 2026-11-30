#ifndef INDICATOR_WBGT_H
#define INDICATOR_WBGT_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// 暑さ指数(WBGT)の区分
enum wbgt_level {
    WBGT_LEVEL_UNKNOWN = 0, // 測定値が無効。「安全」として扱わないこと
    WBGT_LEVEL_CAUTION,     // 注意     25未満
    WBGT_LEVEL_WARNING,     // 警戒     25以上28未満
    WBGT_LEVEL_SEVERE,      // 厳重警戒 28以上31未満
    WBGT_LEVEL_DANGER,      // 危険     31以上
};

struct wbgt_result {
    enum wbgt_level level;
    bool has_value; // false: 図の範囲外で数値を出せない(levelだけ使う)
    int  value;     // has_valueがtrueのときだけ有効
};

// 日射のない室内のWBGTを推定する。屋外、日なた、熱源の近くでは使えない。
// temp: 気温(℃), humidity: 相対湿度(%)
struct wbgt_result indicator_wbgt_indoor(float temp, float humidity);

#ifdef __cplusplus
}
#endif

#endif
