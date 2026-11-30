#ifndef INDICATOR_WBGT_ALERT_H
#define INDICATOR_WBGT_ALERT_H

#include "config.h"
#include "view_data.h"

#ifdef __cplusplus
extern "C" {
#endif

// センサー値を受信し始める前に呼ぶこと
int indicator_wbgt_alert_init(void);

// RP2040から届いた室温(℃)と湿度(%)を渡す
void indicator_wbgt_alert_temp_set(float temp);
void indicator_wbgt_alert_humidity_set(float humidity);

// 取得した屋外のWBGTを渡す。しばらく更新されないと不明に戻る
void indicator_wbgt_alert_outdoor_set(struct wbgt_result result);
// 屋外のWBGTを不明にする。画面には次の更新(10秒以内)で反映される。
// スタックの小さいイベントタスクから呼ぶので、ここでは画面を更新しない
void indicator_wbgt_alert_outdoor_clear(void);
// 今使っている屋外のWBGT。古いときは不明を返す
struct wbgt_result indicator_wbgt_alert_outdoor_get(void);

#ifdef __cplusplus
}
#endif

#endif
