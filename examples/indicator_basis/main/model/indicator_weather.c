#include "indicator_weather.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"

#define WEATHER_RESPONSE_SIZE   (2048)  // 通常は約600バイト
#define WEATHER_TIMEOUT_MS      (10000)
#define WEATHER_URL             "https://api.open-meteo.com/v1/forecast?latitude=%.1f&longitude=%.1f" \
                                "&current=temperature_2m,relative_humidity_2m,shortwave_radiation,wind_speed_10m" \
                                "&wind_speed_unit=ms"

static const char *TAG = "weather";

static char __g_response[WEATHER_RESPONSE_SIZE];

int indicator_weather_get(float lat, float lon, struct weather_data *p_data)
{
    int ret = -1;
    char url[256];
    snprintf(url, sizeof(url), WEATHER_URL, lat, lon);

    esp_http_client_config_t config = {
        .url = url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = WEATHER_TIMEOUT_MS,
        .disable_auto_redirect = true,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if( client == NULL ) {
        return -1;
    }

    esp_err_t err = esp_http_client_open(client, 0);
    if( err != ESP_OK ) {
        ESP_LOGE(TAG, "open failed: %s", esp_err_to_name(err));
        goto cleanup;
    }

    if( esp_http_client_fetch_headers(client) < 0 ) {
        ESP_LOGE(TAG, "fetch headers failed");
        goto close;
    }
    int status = esp_http_client_get_status_code(client);
    int len = esp_http_client_read_response(client, __g_response, sizeof(__g_response) - 1);
    if( status != 200 || len <= 0 || !esp_http_client_is_complete_data_received(client) ) {
        ESP_LOGE(TAG, "bad response, status:%d, len:%d", status, len);
        goto close;
    }
    __g_response[len] = '\0';

    if( !weather_parse(__g_response, p_data) ) {
        ESP_LOGE(TAG, "parse failed");
        goto close;
    }
    ret = 0;

close:
    esp_http_client_close(client);
cleanup:
    esp_http_client_cleanup(client);
    return ret;
}
