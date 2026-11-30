#ifndef INDICATOR_WBGT_H
#define INDICATOR_WBGT_H

#include <stdbool.h>
#include <stdint.h>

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

// 屋外のWBGTを、環境省も使っている推定式で求める。値は四捨五入する。
// temp: 気温(℃), humidity: 相対湿度(%), solar: 全天日射量(W/m2), wind: 風速(m/s)
struct wbgt_result indicator_wbgt_outdoor(float temp, float humidity, float solar, float wind);

// ビープを鳴らすかどうかの状態。0で初期化して使う
struct wbgt_beep_state {
    int     beeped_level; // 最後に鳴らした区分 (厳重警戒未満は0)
    int64_t lower_since;  // その区分より下がった時刻(秒) 0は下がっていない
};

// 厳重警戒以上の、より高い区分に上がったときにtrueを返す。
// 境目の値で何度も鳴らないように、区分が下がって10分続くまで同じ区分では鳴らさない。
// now_sec: 起動からの経過時間(秒) 1以上
bool indicator_wbgt_beep_check(struct wbgt_beep_state *p_state, enum wbgt_level level, int64_t now_sec);

#ifdef __cplusplus
}
#endif

#endif
