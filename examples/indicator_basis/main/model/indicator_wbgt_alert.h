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

#ifdef __cplusplus
}
#endif

#endif
