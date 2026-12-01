#ifndef NEWS_PARSE_H
#define NEWS_PARSE_H

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

// 段落の先頭に付ける種類。付いていない段落は本文
#define NEWS_MARK_HEADING  '\x01'   // 見出し
#define NEWS_MARK_WARNING  '\x02'   // 発表中の警報・注意報
#define NEWS_MARK_NOTE     '\x03'   // 時刻や出典などの補足

#define NEWS_TEXT_SIZE     (16 * 1024)
#define NEWS_FEED_ITEM_MAX (6)
#define NEWS_FEED_BUF_SIZE (8 * 1024)

// 気象庁の地域コード
struct news_area {
    char warning[8];    // 警報・注意報、気象情報
    char forecast[8];   // 天気予報、天気概況
    char center[8];     // 地方
};

// 画面に出す文章。段落を改行で区切る
struct news_text {
    char buf[NEWS_TEXT_SIZE];
    size_t len;
    int height; // 画面に出したときの高さの見積もり(px)
    bool full;  // 長すぎて省略した
};

struct news_feed_item {
    char text[900];
    char time[32];
};

// 新しい順
struct news_feed_list {
    struct news_feed_item items[NEWS_FEED_ITEM_MAX];
    int count;
};

// 防災情報XMLのフィードを、少しずつ受け取りながら読む
struct news_feed {
    const struct news_area *p_area;
    struct news_feed_list local;    // この地域
    struct news_feed_list other;    // ほかの地方と全国
    bool complete;  // 最後まで受け取った
    char buf[NEWS_FEED_BUF_SIZE];
    size_t len;
};

// ip-api.comの応答(JSON)から、気象庁の地域コードを調べる。日本でないときなどはfalse
bool news_area_parse(const char *p_json, struct news_area *p_area);

void news_text_init(struct news_text *p_text);
// markは種類(本文は0)。文中の改行ごとに段落を分ける
void news_text_add(struct news_text *p_text, char mark, const char *p_str);
// 省略の案内、注意、出典を付けて終える
void news_text_finish(struct news_text *p_text);

// 気象庁の応答(JSON)を読んで文章に加える。読めないときは何も加えずにfalse。
// nowは現在時刻。発表から時間がたちすぎた予報は使わない(時計が合っていないときは調べない)
bool news_warning_add(struct news_text *p_text, const char *p_json);
bool news_forecast_add(struct news_text *p_text, const char *p_json, time_t now);
bool news_overview_add(struct news_text *p_text, const char *p_json, time_t now);

void news_feed_init(struct news_feed *p_feed, const struct news_area *p_area);
void news_feed_write(struct news_feed *p_feed, const char *p_data, size_t len);
void news_feed_local_add(struct news_text *p_text, const struct news_feed *p_feed);
void news_feed_other_add(struct news_text *p_text, const struct news_feed *p_feed);

#ifdef __cplusplus
}
#endif

#endif
