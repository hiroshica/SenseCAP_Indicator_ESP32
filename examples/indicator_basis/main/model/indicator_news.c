#include "indicator_news.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include <time.h>

#define NEWS_TIMEOUT_MS     (10000)
#define NEWS_CHUNK_SIZE     (2048)
#define NEWS_JSON_MAX       (512 * 1024)        // 通常は数KBから50KB
#define NEWS_FEED_MAX       (4 * 1024 * 1024)   // 通常は約250KB

#define NEWS_WARNING_URL    "https://www.jma.go.jp/bosai/warning/data/r8/%s.json"
#define NEWS_FORECAST_URL   "https://www.jma.go.jp/bosai/forecast/data/forecast/%s.json"
#define NEWS_OVERVIEW_URL   "https://www.jma.go.jp/bosai/forecast/data/overview_forecast/%s.json"
#define NEWS_FEED_URL       "https://www.data.jma.go.jp/developer/xml/feed/extra.xml"

static const char *TAG = "news";

struct news_buffer {
    char *p_buf;
    size_t len;
    size_t size;
};

// 受け取ったデータを渡す関数。falseを返すと取得をやめる
typedef bool (*news_write_cb_t)(void *p_ctx, const char *p_data, size_t len);

static bool __buffer_write(void *p_ctx, const char *p_data, size_t len)
{
    struct news_buffer *p_buffer = (struct news_buffer *)p_ctx;
    if( p_buffer->len + len + 1 > p_buffer->size ) {
        size_t size = p_buffer->size * 2 + len + 1;
        char *p_new = heap_caps_realloc(p_buffer->p_buf, size, MALLOC_CAP_SPIRAM);
        if( p_new == NULL ) {
            return false;
        }
        p_buffer->p_buf = p_new;
        p_buffer->size = size;
    }
    memcpy(p_buffer->p_buf + p_buffer->len, p_data, len);
    p_buffer->len += len;
    p_buffer->p_buf[p_buffer->len] = '\0';
    return true;
}

static bool __feed_write(void *p_ctx, const char *p_data, size_t len)
{
    news_feed_write((struct news_feed *)p_ctx, p_data, len);
    return true;
}

static bool __http_get(const char *p_url, news_write_cb_t write_cb, void *p_ctx, size_t max_len)
{
    bool ok = false;
    size_t total = 0;
    esp_http_client_config_t config = {
        .url = p_url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = NEWS_TIMEOUT_MS,
        .disable_auto_redirect = true,
    };
    char *p_chunk = heap_caps_malloc(NEWS_CHUNK_SIZE, MALLOC_CAP_SPIRAM);
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if( p_chunk == NULL || client == NULL ) {
        ESP_LOGE(TAG, "no memory");
        goto cleanup;
    }

    esp_err_t err = esp_http_client_open(client, 0);
    if( err != ESP_OK ) {
        ESP_LOGE(TAG, "open failed: %s, %s", esp_err_to_name(err), p_url);
        goto cleanup;
    }
    if( esp_http_client_fetch_headers(client) < 0 || esp_http_client_get_status_code(client) != 200 ) {
        ESP_LOGE(TAG, "bad response, status:%d, %s", esp_http_client_get_status_code(client), p_url);
        goto close;
    }

    while( 1 ) {
        int len = esp_http_client_read(client, p_chunk, NEWS_CHUNK_SIZE);
        if( len == 0 ) {
            ok = esp_http_client_is_complete_data_received(client);
        }
        if( len <= 0 || total + len > max_len || !write_cb(p_ctx, p_chunk, len) ) {
            break;
        }
        total += len;
    }
    ESP_LOGI(TAG, "%s, len:%d, %s", ok ? "received" : "receive failed", (int)total, p_url);

close:
    esp_http_client_close(client);
cleanup:
    if( client != NULL ) {
        esp_http_client_cleanup(client);
    }
    free(p_chunk);
    return ok;
}

// JSONを取得する。戻り値は使い終わったらfreeする。失敗したらNULL
static char *__json_get(const char *p_format, const char *p_code)
{
    char url[128];
    struct news_buffer buffer = { 0 };
    snprintf(url, sizeof(url), p_format, p_code);
    if( !__http_get(url, __buffer_write, &buffer, NEWS_JSON_MAX) ) {
        free(buffer.p_buf);
        return NULL;
    }
    return buffer.p_buf;
}

static void __failed_add(struct news_text *p_text, const char *p_heading, bool *p_ok)
{
    ESP_LOGE(TAG, "failed: %s", p_heading);
    news_text_add(p_text, NEWS_MARK_HEADING, p_heading);
    news_text_add(p_text, 0, "取得できませんでした");
    *p_ok = false;
}

char *indicator_news_get(const struct news_area *p_area, bool *p_ok)
{
    char *p_json;
    char *p_result = NULL;
    time_t now = time(NULL);
    struct news_text *p_text = heap_caps_malloc(sizeof(struct news_text), MALLOC_CAP_SPIRAM);
    struct news_feed *p_feed = heap_caps_malloc(sizeof(struct news_feed), MALLOC_CAP_SPIRAM);

    *p_ok = true;
    if( p_text == NULL || p_feed == NULL ) {
        ESP_LOGE(TAG, "no memory");
        *p_ok = false;
        goto end;
    }
    news_text_init(p_text);

    p_json = __json_get(NEWS_WARNING_URL, p_area->warning);
    if( p_json == NULL || !news_warning_add(p_text, p_json) ) {
        __failed_add(p_text, "■警報・注意報", p_ok);
    }
    free(p_json);

    news_feed_init(p_feed, p_area);
    bool feed_ok = __http_get(NEWS_FEED_URL, __feed_write, p_feed, NEWS_FEED_MAX) && p_feed->complete;
    if( feed_ok ) {
        news_feed_local_add(p_text, p_feed);
    } else {
        __failed_add(p_text, "■気象情報", p_ok);
    }

    p_json = __json_get(NEWS_FORECAST_URL, p_area->forecast);
    if( p_json == NULL || !news_forecast_add(p_text, p_json, now) ) {
        __failed_add(p_text, "■天気予報", p_ok);
    }
    free(p_json);

    p_json = __json_get(NEWS_OVERVIEW_URL, p_area->forecast);
    if( p_json == NULL || !news_overview_add(p_text, p_json, now) ) {
        __failed_add(p_text, "■天気概況", p_ok);
    }
    free(p_json);

    if( feed_ok ) {
        news_feed_other_add(p_text, p_feed);
    }

    news_text_finish(p_text);
    ESP_LOGI(TAG, "text len:%d, height:%d, full:%d, free psram:%d, free internal:%d",
             (int)p_text->len, p_text->height, p_text->full,
             (int)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    p_result = heap_caps_malloc(p_text->len + 1, MALLOC_CAP_SPIRAM);
    if( p_result != NULL ) {
        memcpy(p_result, p_text->buf, p_text->len + 1);
    } else {
        *p_ok = false;
    }

end:
    free(p_text);
    free(p_feed);
    return p_result;
}
