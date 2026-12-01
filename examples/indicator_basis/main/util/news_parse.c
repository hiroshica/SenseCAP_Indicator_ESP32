#include "news_parse.h"
#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// 画面の1行の文字数と高さ。LVGLの座標の上限(8191px)を超えないように、高さは多めに見積もる
#define LINE_CHARS      (16)
#define LINE_HEIGHT     (34)
#define PARA_GAP        (10)
#define HEIGHT_MAX      (7000)

#define TEXT_RESERVE        (512)           // 最後に付ける案内の分
#define FORECAST_AGE_MAX    (24 * 3600)
#define CLOCK_VALID_TIME    (1700000000)    // これより前なら時計が合っていない

/* ---------------------------------------------------------- */
//  地域
/* ---------------------------------------------------------- */

// 都道府県(JISコード順)が属する地方
static const char *const __g_centers[48] = {
    NULL,
    "010100", "010200", "010200", "010200", "010200", "010200", "010200",           // 北海道、東北
    "010300", "010300", "010300", "010300", "010300", "010300", "010300",           // 関東
    "010500", "010500", "010500", "010500", "010300", "010300",                     // 新潟から長野
    "010400", "010400", "010400", "010400",                                         // 岐阜から三重
    "010600", "010600", "010600", "010600", "010600", "010600",                     // 近畿
    "010700", "010700", "010700", "010700", "010900",                               // 中国(山口は九州北部)
    "010800", "010800", "010800", "010800",                                         // 四国
    "010900", "010900", "010900", "010900", "010900", "011000", "011000", "011100", // 九州、沖縄
};

// 1つの都道府県が複数の地域に分かれているところ。いちばん近い地点の地域を使う
static const struct {
    int pref;
    float lat;
    float lon;
    const char *p_warning;
    const char *p_forecast;
} __g_offices[] = {
    {  1, 45.42f, 141.67f, "011000", "011000" },    // 稚内
    {  1, 43.77f, 142.37f, "012000", "012000" },    // 旭川
    {  1, 43.94f, 141.64f, "012000", "012000" },    // 留萌
    {  1, 44.02f, 144.27f, "013000", "013000" },    // 網走
    {  1, 43.80f, 143.89f, "013000", "013000" },    // 北見
    {  1, 44.36f, 143.36f, "013000", "013000" },    // 紋別
    {  1, 42.92f, 143.20f, "014030", "014100" },    // 帯広
    {  1, 42.98f, 144.38f, "014100", "014100" },    // 釧路
    {  1, 43.33f, 145.58f, "014100", "014100" },    // 根室
    {  1, 42.32f, 140.97f, "015000", "015000" },    // 室蘭
    {  1, 42.63f, 141.60f, "015000", "015000" },    // 苫小牧
    {  1, 42.16f, 142.77f, "015000", "015000" },    // 浦河
    {  1, 43.06f, 141.35f, "016000", "016000" },    // 札幌
    {  1, 43.20f, 141.78f, "016000", "016000" },    // 岩見沢
    {  1, 42.90f, 140.76f, "016000", "016000" },    // 倶知安
    {  1, 41.77f, 140.73f, "017000", "017000" },    // 函館
    {  1, 41.87f, 140.13f, "017000", "017000" },    // 江差
    { 46, 31.56f, 130.56f, "460100", "460100" },    // 鹿児島
    { 46, 30.38f, 130.66f, "460100", "460100" },    // 屋久島
    { 46, 28.38f, 129.50f, "460040", "460100" },    // 奄美
    { 46, 27.40f, 128.65f, "460040", "460100" },    // 沖永良部
    { 47, 26.21f, 127.68f, "471000", "471000" },    // 那覇
    { 47, 26.34f, 126.80f, "471000", "471000" },    // 久米島
    { 47, 25.83f, 131.23f, "472000", "472000" },    // 南大東
    { 47, 24.80f, 125.28f, "473000", "473000" },    // 宮古島
    { 47, 24.34f, 124.16f, "474000", "474000" },    // 石垣島
    { 47, 24.47f, 123.00f, "474000", "474000" },    // 与那国島
};

static const char *__string_get(const cJSON *p_obj, const char *p_name)
{
    const cJSON *p_item = cJSON_GetObjectItem(p_obj, p_name);
    return cJSON_IsString(p_item) ? p_item->valuestring : NULL;
}

bool news_area_parse(const char *p_json, struct news_area *p_area)
{
    bool ok = false;
    cJSON *p_root = cJSON_Parse(p_json);
    const char *p_country = __string_get(p_root, "countryCode");
    const char *p_region = __string_get(p_root, "region");
    const cJSON *p_lat = cJSON_GetObjectItem(p_root, "lat");
    const cJSON *p_lon = cJSON_GetObjectItem(p_root, "lon");

    if( p_country == NULL || strcmp(p_country, "JP") != 0 || p_region == NULL ||
        !cJSON_IsNumber(p_lat) || !cJSON_IsNumber(p_lon) ) {
        goto end;
    }
    int pref = atoi(p_region);
    if( pref < 1 || pref > 47 ) {
        goto end;
    }

    snprintf(p_area->warning, sizeof(p_area->warning), "%02d0000", pref);
    snprintf(p_area->forecast, sizeof(p_area->forecast), "%02d0000", pref);
    snprintf(p_area->center, sizeof(p_area->center), "%s", __g_centers[pref]);

    float best = -1;
    for( size_t i = 0; i < sizeof(__g_offices) / sizeof(__g_offices[0]); i++ ) {
        if( __g_offices[i].pref != pref ) {
            continue;
        }
        // 経度1度は緯度1度より短いので、その分を縮める(日本付近のおおよその値)
        float dy = (float)p_lat->valuedouble - __g_offices[i].lat;
        float dx = ((float)p_lon->valuedouble - __g_offices[i].lon) * 0.8f;
        float dist = dx * dx + dy * dy;
        if( best < 0 || dist < best ) {
            best = dist;
            snprintf(p_area->warning, sizeof(p_area->warning), "%s", __g_offices[i].p_warning);
            snprintf(p_area->forecast, sizeof(p_area->forecast), "%s", __g_offices[i].p_forecast);
        }
    }
    ok = true;

end:
    cJSON_Delete(p_root);
    return ok;
}

/* ---------------------------------------------------------- */
//  文章
/* ---------------------------------------------------------- */

void news_text_init(struct news_text *p_text)
{
    p_text->buf[0] = '\0';
    p_text->len = 0;
    p_text->height = 0;
    p_text->full = false;
}

// 1段落を加える。長すぎるときは加えない。forceは最後の案内用で、残しておいた分を使う
static void __para_add(struct news_text *p_text, char mark, const char *p_str, size_t len, bool force)
{
    while( len > 0 && (unsigned char)p_str[len - 1] <= 0x20 ) {
        len--;
    }
    while( len > 0 && (unsigned char)p_str[0] <= 0x20 ) {
        p_str++;
        len--;
    }
    if( len == 0 ) {
        return;
    }

    int chars = 0;
    for( size_t i = 0; i < len; i++ ) {
        if( ((unsigned char)p_str[i] & 0xC0) != 0x80 ) {
            chars++;
        }
    }
    int height = (chars + LINE_CHARS - 1) / LINE_CHARS * LINE_HEIGHT + PARA_GAP;
    size_t size = sizeof(p_text->buf) - (force ? 0 : TEXT_RESERVE);

    // 種類の印、改行、終端の3バイトも必要
    if( p_text->len + len + 3 > size || (!force && (p_text->full || p_text->height + height > HEIGHT_MAX)) ) {
        p_text->full = true;
        return;
    }

    if( mark ) {
        p_text->buf[p_text->len++] = mark;
    }
    for( size_t i = 0; i < len; i++ ) {
        // 種類の印と間違えないように、制御文字は除く
        if( (unsigned char)p_str[i] >= 0x20 ) {
            p_text->buf[p_text->len++] = p_str[i];
        }
    }
    p_text->buf[p_text->len++] = '\n';
    p_text->buf[p_text->len] = '\0';
    p_text->height += height;
}

static void __text_add(struct news_text *p_text, char mark, const char *p_str, bool force)
{
    while( *p_str ) {
        size_t len = strcspn(p_str, "\n");
        __para_add(p_text, mark, p_str, len, force);
        p_str += len;
        if( *p_str ) {
            p_str++;
        }
    }
}

void news_text_add(struct news_text *p_text, char mark, const char *p_str)
{
    __text_add(p_text, mark, p_str, false);
}

void news_text_finish(struct news_text *p_text)
{
    if( p_text->full ) {
        __text_add(p_text, NEWS_MARK_NOTE, "（長いため、一部を省略しました）", true);
    }
    __text_add(p_text, NEWS_MARK_NOTE,
               "表示が遅れることがあります。避難などの判断には、気象庁や自治体の最新の発表を確認してください。\n"
               "気象庁ホームページ（https://www.jma.go.jp/）の情報を加工して作成", true);
}

/* ---------------------------------------------------------- */
//  時刻
/* ---------------------------------------------------------- */

// 1970-01-01からの日数
static long __days_get(int y, int m, int d)
{
    if( m <= 2 ) {
        y--;
        m += 12;
    }
    return 365L * y + y / 4 - y / 100 + y / 400 + (153 * (m - 3) + 2) / 5 + d - 1 - 719468;
}

// "2026-12-01T05:00:00+09:00"や"2026-11-30T20:00:00Z"を読む
static bool __time_parse(const char *p_str, time_t *p_time)
{
    int y, mon, d, h, min, s;
    int offset = 0;
    if( p_str == NULL || strlen(p_str) < 20 ||
        sscanf(p_str, "%4d-%2d-%2dT%2d:%2d:%2d", &y, &mon, &d, &h, &min, &s) != 6 ||
        y < 1970 || mon < 1 || mon > 12 || d < 1 || d > 31 ) {
        return false;
    }
    if( p_str[19] == '+' ) {
        int offset_h, offset_min;
        if( sscanf(p_str + 20, "%2d:%2d", &offset_h, &offset_min) != 2 ) {
            return false;
        }
        offset = offset_h * 3600 + offset_min * 60;
    } else if( p_str[19] != 'Z' ) {
        return false;
    }
    *p_time = (time_t)__days_get(y, mon, d) * 86400 + h * 3600 + min * 60 + s - offset;
    return true;
}

// 発表時刻を日本時間の文字にする。本体のタイムゾーンの設定には左右されない
static void __time_text(time_t t, char *p_buf, size_t size)
{
    t += 9 * 3600;
    struct tm *p_tm = gmtime(&t);
    snprintf(p_buf, size, "%d日%02d:%02d発表", p_tm->tm_mday, p_tm->tm_hour, p_tm->tm_min);
}

static bool __report_time_get(const cJSON *p_obj, time_t *p_time)
{
    return __time_parse(__string_get(p_obj, "reportDatetime"), p_time);
}

// 配信が止まっても古いファイルが残ることがある
static bool __is_recent(time_t report, time_t now)
{
    return now < CLOCK_VALID_TIME || now - report <= FORECAST_AGE_MAX;
}

/* ---------------------------------------------------------- */
//  警報・注意報
/* ---------------------------------------------------------- */

// 発表中の警報・注意報があるか。-1: 分からない, 0: ない, 1: ある
static int __warning_active(const cJSON *p_report)
{
    static const char *const names[] = { "class10Items", "class20Items" };
    const cJSON *p_warning = cJSON_GetObjectItem(p_report, "warning");
    int active = -1;

    for( int i = 0; i < 2; i++ ) {
        const cJSON *p_item;
        cJSON_ArrayForEach(p_item, cJSON_GetObjectItem(p_warning, names[i])) {
            const cJSON *p_kind;
            cJSON_ArrayForEach(p_kind, cJSON_GetObjectItem(p_item, "kinds")) {
                const char *p_status = __string_get(p_kind, "status");
                if( p_status == NULL ) {
                    continue;
                }
                if( strcmp(p_status, "解除") != 0 && strcmp(p_status, "発表警報・注意報はなし") != 0 ) {
                    return 1;
                }
                active = 0;
            }
        }
    }
    return active;
}

bool news_warning_add(struct news_text *p_text, const char *p_json)
{
    cJSON *p_root = cJSON_Parse(p_json);
    const cJSON *p_report;
    time_t t = 0;
    time_t latest = 0;
    bool active = false;
    char time_buf[32];
    char buf[128];

    // 読めないものが1つでもあれば、「発表なし」と間違えないように全体を失敗にする
    bool ok = cJSON_IsArray(p_root) && cJSON_GetArraySize(p_root) > 0;
    if( ok ) {
        cJSON_ArrayForEach(p_report, p_root) {
            if( !__report_time_get(p_report, &t) || __string_get(p_report, "headlineText") == NULL ||
                __warning_active(p_report) < 0 ) {
                ok = false;
                break;
            }
            if( t > latest ) {
                latest = t;
            }
        }
    }
    if( !ok ) {
        cJSON_Delete(p_root);
        return false;
    }

    news_text_add(p_text, NEWS_MARK_HEADING, "■警報・注意報");
    cJSON_ArrayForEach(p_report, p_root) {
        if( __warning_active(p_report) != 1 ) {
            continue;
        }
        const char *p_headline = __string_get(p_report, "headlineText");
        __report_time_get(p_report, &t);
        __time_text(t, time_buf, sizeof(time_buf));
        news_text_add(p_text, NEWS_MARK_WARNING,
                      p_headline[0] ? p_headline : "警報・注意報が発表されています。");
        news_text_add(p_text, NEWS_MARK_NOTE, time_buf);
        active = true;
    }
    if( !active ) {
        __time_text(latest, time_buf, sizeof(time_buf));
        snprintf(buf, sizeof(buf), "取得した情報には、発表中のものはありません（%s）", time_buf);
        news_text_add(p_text, 0, buf);
    }
    cJSON_Delete(p_root);
    return true;
}

/* ---------------------------------------------------------- */
//  天気予報と天気概況
/* ---------------------------------------------------------- */

bool news_forecast_add(struct news_text *p_text, const char *p_json, time_t now)
{
    bool ok = false;
    char buf[512];
    time_t report = 0;
    cJSON *p_root = cJSON_Parse(p_json);
    const cJSON *p_short = cJSON_GetArrayItem(p_root, 0);
    const cJSON *p_series = cJSON_GetArrayItem(cJSON_GetObjectItem(p_short, "timeSeries"), 0);
    const cJSON *p_times = cJSON_GetObjectItem(p_series, "timeDefines");
    const cJSON *p_areas = cJSON_GetObjectItem(p_series, "areas");
    const cJSON *p_area;

    if( !__report_time_get(p_short, &report) || !__is_recent(report, now) ||
        !cJSON_IsArray(p_times) || !cJSON_IsArray(p_areas) ) {
        goto end;
    }

    cJSON_ArrayForEach(p_area, p_areas) {
        const char *p_name = __string_get(cJSON_GetObjectItem(p_area, "area"), "name");
        const cJSON *p_weathers = cJSON_GetObjectItem(p_area, "weathers");
        if( p_name == NULL || !cJSON_IsArray(p_weathers) ) {
            continue;
        }
        if( !ok ) {
            news_text_add(p_text, NEWS_MARK_HEADING, "■天気予報");
            ok = true;
        }
        snprintf(buf, sizeof(buf), "【%s】", p_name);
        news_text_add(p_text, 0, buf);

        int count = cJSON_GetArraySize(p_weathers);
        for( int i = 0; i < count; i++ ) {
            const cJSON *p_weather = cJSON_GetArrayItem(p_weathers, i);
            const cJSON *p_time = cJSON_GetArrayItem(p_times, i);
            time_t t;
            if( cJSON_IsString(p_weather) && cJSON_IsString(p_time) && __time_parse(p_time->valuestring, &t) ) {
                // 日付は日本時間で書かれている
                snprintf(buf, sizeof(buf), "%d日：%s", atoi(p_time->valuestring + 8), p_weather->valuestring);
                news_text_add(p_text, 0, buf);
            }
        }
    }
    if( ok ) {
        __time_text(report, buf, sizeof(buf));
        news_text_add(p_text, NEWS_MARK_NOTE, buf);
    }

end:
    cJSON_Delete(p_root);
    return ok;
}

bool news_overview_add(struct news_text *p_text, const char *p_json, time_t now)
{
    bool ok = false;
    char buf[128];
    time_t report = 0;
    cJSON *p_root = cJSON_Parse(p_json);
    const char *p_area = __string_get(p_root, "targetArea");
    const char *p_headline = __string_get(p_root, "headlineText");
    const char *p_body = __string_get(p_root, "text");

    if( p_area != NULL && p_body != NULL && p_body[0] &&
        __report_time_get(p_root, &report) && __is_recent(report, now) ) {
        snprintf(buf, sizeof(buf), "■天気概況（%s）", p_area);
        news_text_add(p_text, NEWS_MARK_HEADING, buf);
        if( p_headline != NULL ) {
            news_text_add(p_text, 0, p_headline);
        }
        news_text_add(p_text, 0, p_body);
        __time_text(report, buf, sizeof(buf));
        news_text_add(p_text, NEWS_MARK_NOTE, buf);
        ok = true;
    }
    cJSON_Delete(p_root);
    return ok;
}

/* ---------------------------------------------------------- */
//  気象情報(防災情報XMLのフィード)
/* ---------------------------------------------------------- */

void news_feed_init(struct news_feed *p_feed, const struct news_area *p_area)
{
    p_feed->p_area = p_area;
    p_feed->local.count = 0;
    p_feed->other.count = 0;
    p_feed->complete = false;
    p_feed->len = 0;
    p_feed->buf[0] = '\0';
}

// 最初の<name ...>の中身を取り出し、&amp;などを元の文字に戻す
static bool __xml_get(const char *p_xml, const char *p_name, char *p_out, size_t size)
{
    static const struct {
        const char *p_ref;
        char c;
    } refs[] = {
        { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&apos;", '\'' },
    };
    char tag[16];
    snprintf(tag, sizeof(tag), "<%s", p_name);

    const char *p = strstr(p_xml, tag);
    if( p != NULL ) {
        p = strchr(p, '>');
    }
    const char *p_end = p != NULL ? strchr(p, '<') : NULL;
    if( p_end == NULL ) {
        return false;
    }
    p++;

    size_t len = 0;
    while( p < p_end && len + 1 < size ) {
        char c = *p;
        size_t step = 1;
        for( size_t i = 0; *p == '&' && i < sizeof(refs) / sizeof(refs[0]); i++ ) {
            size_t ref_len = strlen(refs[i].p_ref);
            if( strncmp(p, refs[i].p_ref, ref_len) == 0 ) {
                c = refs[i].c;
                step = ref_len;
                break;
            }
        }
        p_out[len++] = c;
        p += step;
    }
    // 入りきらないときは、文字の途中で切れないようにする
    while( p < p_end && len > 0 && ((unsigned char)*p & 0xC0) == 0x80 ) {
        len--;
        p--;
    }
    p_out[len] = '\0';
    return len > 0;
}

static bool __id_match(const char *p_id, const char *p_code)
{
    char suffix[16];
    size_t len = snprintf(suffix, sizeof(suffix), "_%s.xml", p_code);
    size_t id_len = strlen(p_id);
    return id_len > len && strcmp(p_id + id_len - len, suffix) == 0;
}

static void __feed_entry(struct news_feed *p_feed, const char *p_entry)
{
    char id[160];
    char updated[40];
    time_t t;

    // 警報・注意報(VPWW)は、今の状態を別に取得している
    if( !__xml_get(p_entry, "id", id, sizeof(id)) || strstr(id, "_VPWW") != NULL ) {
        return;
    }

    struct news_feed_list *p_list;
    if( __id_match(id, p_feed->p_area->warning) || __id_match(id, p_feed->p_area->center) ) {
        p_list = &p_feed->local;
    } else if( strstr(id, "_VPCJ") != NULL || strstr(id, "_VPZJ") != NULL ) {
        // 地方気象情報と全般気象情報
        p_list = &p_feed->other;
    } else {
        return;
    }
    if( p_list->count >= NEWS_FEED_ITEM_MAX ) {
        return;
    }
    if( !__xml_get(p_entry, "updated", updated, sizeof(updated)) || !__time_parse(updated, &t) ) {
        return;
    }

    struct news_feed_item *p_item = &p_list->items[p_list->count];
    if( !__xml_get(p_entry, "content", p_item->text, sizeof(p_item->text)) &&
        !__xml_get(p_entry, "title", p_item->text, sizeof(p_item->text)) ) {
        return;
    }
    // 同じ内容が2つの形式で配信される。新しい順に並んでいるので、先のものを残す
    for( int i = 0; i < p_list->count; i++ ) {
        if( strcmp(p_list->items[i].text, p_item->text) == 0 ) {
            return;
        }
    }
    __time_text(t, p_item->time, sizeof(p_item->time));
    p_list->count++;
}

void news_feed_write(struct news_feed *p_feed, const char *p_data, size_t len)
{
    static const char start_tag[] = "<entry>";
    static const char end_tag[] = "</entry>";

    while( len > 0 ) {
        size_t space = sizeof(p_feed->buf) - 1 - p_feed->len;
        size_t n = len < space ? len : space;
        memcpy(p_feed->buf + p_feed->len, p_data, n);
        p_feed->len += n;
        p_feed->buf[p_feed->len] = '\0';
        p_data += n;
        len -= n;

        char *p = p_feed->buf;
        char *p_end;
        while( (p_end = strstr(p, end_tag)) != NULL ) {
            *p_end = '\0';
            const char *p_start = strstr(p, start_tag);
            if( p_start != NULL ) {
                __feed_entry(p_feed, p_start);
            }
            p = p_end + strlen(end_tag);
        }
        if( strstr(p, "</feed>") != NULL ) {
            p_feed->complete = true;
        }

        p_feed->len -= p - p_feed->buf;
        memmove(p_feed->buf, p, p_feed->len + 1);
        if( p_feed->len == sizeof(p_feed->buf) - 1 ) {
            // 1件が長すぎるので捨てる。タグの途中かもしれない分だけ残す
            size_t keep = strlen(end_tag) - 1;
            memmove(p_feed->buf, p_feed->buf + p_feed->len - keep, keep + 1);
            p_feed->len = keep;
        }
    }
}

static void __feed_list_add(struct news_text *p_text, const char *p_heading, const struct news_feed_list *p_list)
{
    news_text_add(p_text, NEWS_MARK_HEADING, p_heading);
    for( int i = 0; i < p_list->count; i++ ) {
        news_text_add(p_text, 0, p_list->items[i].text);
        news_text_add(p_text, NEWS_MARK_NOTE, p_list->items[i].time);
    }
    if( p_list->count == 0 ) {
        news_text_add(p_text, 0, "最近の発表はありません");
    }
}

void news_feed_local_add(struct news_text *p_text, const struct news_feed *p_feed)
{
    __feed_list_add(p_text, "■この地域の気象情報（最近の発表）", &p_feed->local);
}

void news_feed_other_add(struct news_text *p_text, const struct news_feed *p_feed)
{
    __feed_list_add(p_text, "■全国・各地方の気象情報（最近の発表）", &p_feed->other);
}
