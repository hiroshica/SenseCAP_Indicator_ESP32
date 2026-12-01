#ifndef INDICATOR_NEWS_H
#define INDICATOR_NEWS_H

#include "config.h"
#include "news_parse.h"

#ifdef __cplusplus
extern "C" {
#endif

// 気象庁の気象ニュースを取得して、画面に出す文章を作る。終わるまで待つ。
// 戻り値は使い終わったらfreeする。メモリーが足りないときはNULL。
// 一部でも取得できなかったときは、*p_okがfalseになる(文章にもそのことを書く)
char *indicator_news_get(const struct news_area *p_area, bool *p_ok);

#ifdef __cplusplus
}
#endif

#endif
