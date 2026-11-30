#ifndef INDICATOR_SENSOR_H
#define INDICATOR_SENSOR_H

#include "config.h"
#include "view_data.h"
#include "driver/uart.h"


#ifdef __cplusplus
extern "C" {
#endif

int indicator_sensor_init(void);

// 警告用の短いビープを鳴らすよう、RP2040に送る
void indicator_sensor_alert_beep(void);

// 室内のWBGTをグラフ用に記録する
void indicator_sensor_wbgt_in_record(int value);

#ifdef __cplusplus
}
#endif

#endif
