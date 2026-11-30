#include "weather_parse.h"
#include "cJSON.h"
#include <string.h>

static bool __number_get(const cJSON *p_obj, const char *p_name, double min, double max, float *p_value)
{
    const cJSON *p_item = cJSON_GetObjectItem(p_obj, p_name);
    if( !cJSON_IsNumber(p_item) || !(p_item->valuedouble >= min && p_item->valuedouble <= max) ) {
        return false;
    }
    *p_value = (float)p_item->valuedouble;
    return true;
}

static bool __string_equal(const cJSON *p_obj, const char *p_name, const char *p_value)
{
    const cJSON *p_item = cJSON_GetObjectItem(p_obj, p_name);
    return cJSON_IsString(p_item) && strcmp(p_item->valuestring, p_value) == 0;
}

bool weather_parse(const char *p_json, struct weather_data *p_data)
{
    struct weather_data data = { 0 };
    cJSON *p_root = cJSON_Parse(p_json);
    if( p_root == NULL ) {
        return false;
    }

    const cJSON *p_units = cJSON_GetObjectItem(p_root, "current_units");
    const cJSON *p_current = cJSON_GetObjectItem(p_root, "current");

    bool ok = __string_equal(p_units, "temperature_2m", "\xC2\xB0""C") &&       // ℃
              __string_equal(p_units, "relative_humidity_2m", "%") &&
              __string_equal(p_units, "shortwave_radiation", "W/m\xC2\xB2") &&  // W/m2
              __string_equal(p_units, "wind_speed_10m", "m/s") &&
              __number_get(p_current, "temperature_2m", -60, 60, &data.temp) &&
              __number_get(p_current, "relative_humidity_2m", 0, 100, &data.humidity) &&
              __number_get(p_current, "shortwave_radiation", 0, 1500, &data.solar) &&
              __number_get(p_current, "wind_speed_10m", 0, 100, &data.wind);

    cJSON_Delete(p_root);
    if( ok ) {
        *p_data = data;
    }
    return ok;
}

bool weather_location_parse(const char *p_json, float *p_lat, float *p_lon)
{
    float lat = 0;
    float lon = 0;
    cJSON *p_root = cJSON_Parse(p_json);
    if( p_root == NULL ) {
        return false;
    }

    bool ok = __string_equal(p_root, "status", "success") &&
              __number_get(p_root, "lat", -90, 90, &lat) &&
              __number_get(p_root, "lon", -180, 180, &lon) &&
              !(lat == 0 && lon == 0);

    cJSON_Delete(p_root);
    if( ok ) {
        *p_lat = lat;
        *p_lon = lon;
    }
    return ok;
}
