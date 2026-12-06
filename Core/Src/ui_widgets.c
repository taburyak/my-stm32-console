#include "ui_internal.h"
#include "beeper.h"
#include "esp_companion.h"
#include "fatfs.h"
#include "sdcard_fatfs.h"
#include "temp_sensor.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    TIMER_MODE_STOPWATCH = 0,
    TIMER_MODE_COUNTDOWN
} Timer_Mode_t;

static Timer_Mode_t s_timer_mode         = TIMER_MODE_STOPWATCH;
static bool         s_sw_running         = false;
static bool         s_cd_running         = false;
static uint32_t     s_sw_started_tick    = 0U;
static uint32_t     s_sw_elapsed_ms      = 0U;
static uint32_t     s_cd_started_tick    = 0U;
static uint32_t     s_cd_remaining_ms    = 0U;
static uint32_t     s_cd_duration_ms     = 5U * 60UL * 1000UL;
static uint32_t     s_lap_times_ms[4]    = {0};
static uint8_t      s_lap_count          = 0U;
static uint32_t     s_timer_last_hud_sec = 0xFFFFFFFFUL;
static lv_obj_t    *s_timer_lbl_time     = NULL;
static lv_obj_t    *s_timer_lbl_primary  = NULL;
static lv_obj_t    *s_timer_lbl_laps     = NULL;

void UI_Widgets_ResetPointers(void)
{
    s_timer_lbl_time    = NULL;
    s_timer_lbl_primary = NULL;
    s_timer_lbl_laps    = NULL;
}

void UI_Widgets_FormatTimerTile(char *out, size_t out_size)
{
    if (s_timer_mode == TIMER_MODE_COUNTDOWN)
    {
        uint32_t cd_ms = s_cd_running ? s_cd_remaining_ms : s_cd_duration_ms;
        snprintf(out, out_size,
                 "#B388FF " LV_SYMBOL_PLAY " Timer#\n#FFFFFF %02lu:%02lu#\n#90A4AE %s#",
                 (unsigned long)((cd_ms / 60000UL) % 100UL),
                 (unsigned long)((cd_ms / 1000UL) % 60UL),
                 s_cd_running ? "Running" : "Countdown");
    }
    else
    {
        uint32_t sw_ms = s_sw_elapsed_ms;
        if (s_sw_running)
        {
            sw_ms += (HAL_GetTick() - s_sw_started_tick);
        }
        snprintf(out, out_size,
                 "#B388FF " LV_SYMBOL_PLAY " Timer#\n#FFFFFF %02lu:%02lu.%02lu#\n#90A4AE %s#",
                 (unsigned long)((sw_ms / 60000UL) % 100UL),
                 (unsigned long)((sw_ms / 1000UL) % 60UL),
                 (unsigned long)((sw_ms / 10UL) % 100UL),
                 s_sw_running ? "Running" : "Stopwatch");
    }
}

const char *UI_Weather_WmoDescription(uint8_t wmo)
{
    if (wmo == 0U) return "Clear Sky";
    if (wmo == 1U) return "Mainly Clear";
    if (wmo == 2U) return "Partly Cloudy";
    if (wmo == 3U) return "Overcast";
    if (wmo == 45U || wmo == 48U) return "Foggy";
    if (wmo >= 51U && wmo <= 57U) return "Drizzle";
    if (wmo >= 61U && wmo <= 67U) return "Rain";
    if (wmo >= 71U && wmo <= 77U) return "Snow";
    if (wmo >= 80U && wmo <= 82U) return "Rain Showers";
    if (wmo >= 85U && wmo <= 86U) return "Snow Showers";
    if (wmo >= 95U) return "Thunderstorm";
    return "Cloudy";
}

static const char *Weather_WmoIconFile(uint8_t wmo)
{
    if (wmo == 0U || wmo == 1U) return "assets/weather/sun.bmp";
    if (wmo == 2U || wmo == 3U) return "assets/weather/cloud.bmp";
    if (wmo == 45U || wmo == 48U) return "assets/weather/fog.bmp";
    if (wmo >= 51U && wmo <= 67U) return "assets/weather/rain.bmp";
    if (wmo >= 71U && wmo <= 86U) return "assets/weather/snow.bmp";
    if (wmo >= 95U) return "assets/weather/storm.bmp";
    return "assets/weather/cloud.bmp";
}

void UI_Weather_CreateGraphic(lv_obj_t *parent, int16_t x, int16_t y, uint8_t wmo, bool allow_sd_bmp)
{
    if (allow_sd_bmp && SDCard_IsMounted())
    {
        const char *bmp_path = Weather_WmoIconFile(wmo);
        if (f_stat(bmp_path, &g_ui_fno) == FR_OK)
        {
            lv_obj_t *img = lv_img_create(parent);
            if (UI_SetImageFromSD(img, bmp_path))
            {
                lv_obj_set_pos(img, x, y);
                return;
            }
            lv_obj_del(img);
        }
    }

    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_set_size(box, 64, 56);
    lv_obj_set_pos(box, x, y);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(box, 0, 0);
    lv_obj_set_style_pad_all(box, 0, 0);

    /* Sun disc for clear / partly cloudy */
    if (wmo <= 2U)
    {
        lv_obj_t *sun = lv_obj_create(box);
        int16_t sz = (wmo <= 1U) ? 38 : 28;
        lv_obj_set_size(sun, sz, sz);
        lv_obj_set_pos(sun, (wmo <= 1U) ? 13 : 6, (wmo <= 1U) ? 9 : 4);
        lv_obj_clear_flag(sun, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_radius(sun, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(sun, lv_color_hex(0xFFD600), 0);
        lv_obj_set_style_border_width(sun, 3, 0);
        lv_obj_set_style_border_color(sun, lv_color_hex(0xFF9100), 0);
    }

    /* Cloud body for cloudy / fog / rain / snow / storm */
    if (wmo >= 2U)
    {
        uint32_t c_hex = (wmo >= 95U) ? 0x546E7AU : ((wmo >= 51U) ? 0x90A4AEU : 0xECEFF1U);

        lv_obj_t *c1 = lv_obj_create(box);
        lv_obj_set_size(c1, 24, 24);
        lv_obj_set_pos(c1, 12, 14);
        lv_obj_clear_flag(c1, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_radius(c1, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(c1, lv_color_hex(c_hex), 0);
        lv_obj_set_style_border_width(c1, 0, 0);

        lv_obj_t *c2 = lv_obj_create(box);
        lv_obj_set_size(c2, 20, 20);
        lv_obj_set_pos(c2, 28, 17);
        lv_obj_clear_flag(c2, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_radius(c2, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(c2, lv_color_hex(c_hex), 0);
        lv_obj_set_style_border_width(c2, 0, 0);

        lv_obj_t *base = lv_obj_create(box);
        lv_obj_set_size(base, 44, 16);
        lv_obj_set_pos(base, 10, 24);
        lv_obj_clear_flag(base, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_radius(base, 8, 0);
        lv_obj_set_style_bg_color(base, lv_color_hex(c_hex), 0);
        lv_obj_set_style_border_width(base, 0, 0);
    }

    /* Raindrops / Snowflakes / Fog bars / Lightning */
    if ((wmo >= 51U && wmo <= 67U) || (wmo >= 80U && wmo <= 82U))
    {
        for (int i = 0; i < 3; i++)
        {
            lv_obj_t *drop = lv_obj_create(box);
            lv_obj_set_size(drop, 4, 10);
            lv_obj_set_pos(drop, (int16_t)(16 + i * 13), 43);
            lv_obj_clear_flag(drop, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_radius(drop, 2, 0);
            lv_obj_set_style_bg_color(drop, lv_color_hex(0x00E5FF), 0);
            lv_obj_set_style_border_width(drop, 0, 0);
        }
    }
    else if ((wmo >= 71U && wmo <= 77U) || (wmo >= 85U && wmo <= 86U))
    {
        for (int i = 0; i < 3; i++)
        {
            lv_obj_t *flk = lv_obj_create(box);
            lv_obj_set_size(flk, 6, 6);
            lv_obj_set_pos(flk, (int16_t)(15 + i * 13), 44);
            lv_obj_clear_flag(flk, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_radius(flk, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(flk, lv_color_hex(0xFFFFFF), 0);
            lv_obj_set_style_border_width(flk, 0, 0);
        }
    }
    else if (wmo >= 95U)
    {
        lv_obj_t *bolt = lv_label_create(box);
        lv_obj_set_style_text_color(bolt, lv_color_hex(0xFFD600), 0);
        lv_obj_set_pos(bolt, 24, 38);
        lv_label_set_text(bolt, LV_SYMBOL_CHARGE);
    }
    else if (wmo == 45U || wmo == 48U)
    {
        for (int i = 0; i < 2; i++)
        {
            lv_obj_t *fog = lv_obj_create(box);
            lv_obj_set_size(fog, 38, 3);
            lv_obj_set_pos(fog, 13, (int16_t)(43 + i * 6));
            lv_obj_clear_flag(fog, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_bg_color(fog, lv_color_hex(0xB0BEC5), 0);
            lv_obj_set_style_border_width(fog, 0, 0);
        }
    }
}

/* ==========================================================================
 * 7. Full-Screen Weather Station & 3-Day Forecast
 * ========================================================================== */

static void btn_weather_refresh_cb(lv_event_t * e)
{
    if (lv_event_get_code(e) == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        g_ui_home_active_col = 1U;
        g_ui_pending_screen = (int8_t)UI_SCREEN_HOME;
        return;
    }
    if (lv_event_get_code(e) != LV_EVENT_CLICKED)
    {
        return;
    }

    Beeper_Click();
    int32_t ext_dc = 0;
    (void)TempSensor_ReadExtDeciC(&ext_dc);
    (void)ESPCompanion_RequestWeatherUpdate();
    g_ui_pending_screen = (int8_t)UI_SCREEN_WEATHER;
}

static void btn_widget_back_cb(lv_event_t * e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED ||
        (lv_event_get_code(e) == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC))
    {
        Beeper_Click();
        g_ui_home_active_col = 1U;
        g_ui_pending_screen = (int8_t)UI_SCREEN_HOME;
    }
}

void UI_Widgets_BuildWeatherScreen(void)
{
    uint32_t accent_hex = g_ui_themes[g_ui_theme_id % UI_THEME_COUNT].title_col;
    const ESP_WeatherInfo_t *wth = ESPCompanion_GetWeather();
    bool esp_online = ESPCompanion_IsConnected();
    bool wifi_ok    = ESPCompanion_IsWifiConnected();

    /* Top Row: [< Back] [City & Condition] [Refresh] */
    lv_obj_t * btn_back = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_back, 60, 24);
    lv_obj_set_pos(btn_back, 6, 4);
    lv_obj_t * lbl_b = lv_label_create(btn_back);
    lv_label_set_text(lbl_b, LV_SYMBOL_LEFT " Back");
    lv_obj_center(lbl_b);
    lv_obj_add_event_cb(btn_back, btn_widget_back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_back, btn_widget_back_cb, LV_EVENT_KEY, NULL);

    lv_obj_t * lbl_city = lv_label_create(g_ui_workspace);
    lv_obj_set_style_text_color(lbl_city, lv_color_hex(accent_hex), 0);
    lv_obj_set_pos(lbl_city, 72, 8);
    lv_obj_set_size(lbl_city, 168, 18);
    lv_label_set_long_mode(lbl_city, LV_LABEL_LONG_DOT);
    if (esp_online && wth->valid)
    {
        lv_label_set_text_fmt(lbl_city, "%s: %s", wth->city, UI_Weather_WmoDescription(wth->wmo_code));
    }
    else if (!esp_online)
    {
        lv_label_set_text(lbl_city, "Local Sensor (No ESP32)");
    }
    else
    {
        lv_label_set_text(lbl_city, wifi_ok ? "Syncing Open-Meteo..." : "ESP32 Wi-Fi Offline");
    }

    lv_obj_t * btn_sync = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_sync, 68, 24);
    lv_obj_set_pos(btn_sync, 246, 4);
    lv_obj_set_style_bg_color(btn_sync, lv_color_hex(esp_online ? 0x0277BD : 0x37474F), 0);
    lv_obj_t * lbl_s = lv_label_create(btn_sync);
    lv_label_set_text(lbl_s, esp_online ? (LV_SYMBOL_REFRESH " Sync") : (LV_SYMBOL_REFRESH " Sens"));
    lv_obj_center(lbl_s);
    lv_obj_add_event_cb(btn_sync, btn_weather_refresh_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_sync, btn_weather_refresh_cb, LV_EVENT_KEY, NULL);

    /* Main Current Weather Panel */
    lv_obj_t * main_card = lv_obj_create(g_ui_workspace);
    lv_obj_set_size(main_card, 308, 94);
    lv_obj_set_pos(main_card, 6, 32);
    lv_obj_clear_flag(main_card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(main_card, lv_color_hex(0x101826), 0);
    lv_obj_set_style_border_color(main_card, lv_color_hex(accent_hex), 0);
    lv_obj_set_style_border_width(main_card, 1, 0);
    lv_obj_set_style_pad_all(main_card, 6, 0);

    UI_Weather_CreateGraphic(main_card, 2, 14, (esp_online && wth->valid) ? wth->wmo_code : 2U, true);

    bool    ext_ok = false;
    int32_t ext_dc = TempSensor_GetCachedExtDeciC(&ext_ok);
    char    room_str[24];
    if (ext_ok)
    {
        snprintf(room_str, sizeof(room_str), "%s%ld.%ld C",
                 (ext_dc < 0) ? "-" : "+", (long)(abs(ext_dc) / 10), (long)(abs(ext_dc) % 10));
    }
    else
    {
        snprintf(room_str, sizeof(room_str), "N/A");
    }

    /* Aligned Left Column (Captions) */
    lv_obj_t * lbl_k1 = lv_label_create(main_card);
    lv_obj_set_style_text_color(lbl_k1, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_pos(lbl_k1, 68, 4);
    lv_label_set_text(lbl_k1, "Outdoor:");

    lv_obj_t * lbl_k2 = lv_label_create(main_card);
    lv_obj_set_style_text_color(lbl_k2, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_pos(lbl_k2, 68, 26);
    lv_label_set_text(lbl_k2, "Air/Wind:");

    /* Horizontal divider separating Internet weather from Local onboard sensor */
    lv_obj_t * sep = lv_obj_create(main_card);
    lv_obj_set_size(sep, 224, 1);
    lv_obj_set_pos(sep, 68, 49);
    lv_obj_set_style_bg_color(sep, lv_color_hex(0x2A3950), 0);
    lv_obj_set_style_border_width(sep, 0, 0);

    lv_obj_t * lbl_k3 = lv_label_create(main_card);
    lv_obj_set_style_text_color(lbl_k3, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_pos(lbl_k3, 68, 57);
    lv_label_set_text(lbl_k3, "In-Room:");

    /* Aligned Right Column (Values) */
    lv_obj_t * lbl_v1 = lv_label_create(main_card);
    lv_label_set_recolor(lbl_v1, true);
    lv_obj_set_style_text_color(lbl_v1, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_pos(lbl_v1, 134, 4);

    lv_obj_t * lbl_v2 = lv_label_create(main_card);
    lv_label_set_recolor(lbl_v2, true);
    lv_obj_set_style_text_color(lbl_v2, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_pos(lbl_v2, 134, 26);

    lv_obj_t * lbl_v3 = lv_label_create(main_card);
    lv_label_set_recolor(lbl_v3, true);
    lv_obj_set_style_text_color(lbl_v3, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_pos(lbl_v3, 134, 57);
    lv_label_set_text_fmt(lbl_v3, "#FFAE00 %s#", room_str);

    if (esp_online && wth->valid)
    {
        lv_label_set_text_fmt(lbl_v1,
            "#FFD600 %s%d.%d C# #FFFFFF (Feels %s%d.%d)#",
            (wth->temp_deci < 0) ? "-" : "+", abs(wth->temp_deci) / 10, abs(wth->temp_deci) % 10,
            (wth->feels_deci < 0) ? "-" : "+", abs(wth->feels_deci) / 10, abs(wth->feels_deci) % 10);

        lv_label_set_text_fmt(lbl_v2,
            "#00E5FF %u%%#  |  #00FF66 %u.%u km/h#",
            (unsigned int)wth->humidity,
            (unsigned int)(wth->wind_deci / 10U), (unsigned int)(wth->wind_deci % 10U));
    }
    else if (!esp_online)
    {
        lv_label_set_text(lbl_v1, "#90A4AE Companion Offline#");
        lv_label_set_text(lbl_v2, "#90A4AE Local DS18B20 Only#");
    }
    else
    {
        lv_label_set_text(lbl_v1, wifi_ok ? "#00E5FF Fetching Meteo...#" : "#90A4AE Waiting Wi-Fi...#");
        lv_label_set_text(lbl_v2, "#90A4AE Press [Sync]#");
    }

    /* 3-Day Forecast Cards (Bottom Row) */
    static const char * const s_day_titles[3] = { "Today", "Tomorrow", "Day +2" };
    for (int i = 0; i < 3; i++)
    {
        lv_obj_t * dcard = lv_obj_create(g_ui_workspace);
        lv_obj_set_size(dcard, 98, 80);
        lv_obj_set_pos(dcard, (int16_t)(6 + i * 105), 130);
        lv_obj_clear_flag(dcard, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_bg_color(dcard, lv_color_hex(0x162032), 0);
        lv_obj_set_style_border_color(dcard, lv_color_hex(0x2A3950), 0);
        lv_obj_set_style_border_width(dcard, 1, 0);
        lv_obj_set_style_pad_all(dcard, 4, 0);

        lv_obj_t * lbl_day = lv_label_create(dcard);
        lv_obj_set_style_text_color(lbl_day, lv_color_hex(0x00E5FF), 0);
        lv_obj_set_width(lbl_day, 88);
        lv_obj_set_pos(lbl_day, 0, 2);
        lv_obj_set_style_text_align(lbl_day, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_text(lbl_day, s_day_titles[i]);

        lv_obj_t * lbl_desc = lv_label_create(dcard);
        lv_obj_set_width(lbl_desc, 88);
        lv_obj_set_pos(lbl_desc, 0, 24);
        lv_obj_set_style_text_align(lbl_desc, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(lbl_desc, LV_LABEL_LONG_SCROLL_CIRCULAR);

        lv_obj_t * lbl_temp = lv_label_create(dcard);
        lv_label_set_recolor(lbl_temp, true);
        lv_obj_set_style_text_color(lbl_temp, lv_color_hex(0xE2E8F0), 0);
        lv_obj_set_width(lbl_temp, 90);
        lv_obj_set_pos(lbl_temp, -1, 48);
        lv_obj_set_style_text_align(lbl_temp, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(lbl_temp, LV_LABEL_LONG_CLIP);

        if (esp_online && wth->valid)
        {
            lv_obj_set_style_text_color(lbl_desc, lv_color_hex(0xFFFFFF), 0);
            lv_label_set_text(lbl_desc, UI_Weather_WmoDescription(wth->day_wmo[i]));
            lv_label_set_text_fmt(lbl_temp,
                "#FF8A80 %s%d.%d# / #80D8FF %s%d.%d#",
                (wth->day_hi_deci[i] < 0) ? "-" : "+", abs(wth->day_hi_deci[i]) / 10, abs(wth->day_hi_deci[i]) % 10,
                (wth->day_lo_deci[i] < 0) ? "-" : "+", abs(wth->day_lo_deci[i]) / 10, abs(wth->day_lo_deci[i]) % 10);
        }
        else
        {
            lv_obj_set_style_text_color(lbl_desc, lv_color_hex(0x90A4AE), 0);
            lv_label_set_text(lbl_desc, esp_online ? "--" : "Offline");
            lv_label_set_text(lbl_temp, "#90A4AE -- / --#");
        }
    }

    lv_group_t * grp = lv_group_get_default();
    if (grp != NULL)
    {
        lv_group_add_obj(grp, btn_back);
        lv_group_add_obj(grp, btn_sync);
        lv_group_focus_obj(btn_sync);
    }
}

/* ==========================================================================
 * 8. Interactive Monthly Calendar Screen
 * ========================================================================== */

void UI_Widgets_BuildCalendarScreen(void)
{
    uint16_t yr = 2026U;
    uint8_t  mo = 11U, dy = 11U, wd = 3U;
    UI_RtcGetCalendarDate(&yr, &mo, &dy, &wd);

    lv_obj_t * btn_back = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_back, 60, 24);
    lv_obj_set_pos(btn_back, 6, 4);
    lv_obj_t * lbl_b = lv_label_create(btn_back);
    lv_label_set_text(lbl_b, LV_SYMBOL_LEFT " Back");
    lv_obj_center(lbl_b);
    lv_obj_add_event_cb(btn_back, btn_widget_back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_back, btn_widget_back_cb, LV_EVENT_KEY, NULL);

    lv_obj_t * cal = lv_calendar_create(g_ui_workspace);
    lv_obj_set_size(cal, 242, 206);
    lv_obj_set_pos(cal, 72, 4);
    lv_calendar_set_today_date(cal, yr, mo, dy);
    lv_calendar_set_showed_date(cal, yr, mo);
    lv_obj_t * hdr = lv_calendar_header_arrow_create(cal);
    lv_obj_add_event_cb(cal, btn_widget_back_cb, LV_EVENT_KEY, NULL);

    lv_obj_t * side_lbl = lv_label_create(g_ui_workspace);
    lv_label_set_recolor(side_lbl, true);
    lv_obj_set_style_text_color(side_lbl, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_pos(side_lbl, 6, 38);
    lv_obj_set_width(side_lbl, 62);
    lv_label_set_text_fmt(side_lbl,
        "#00FF66 Today:#\n"
        "#FFFFFF %02u.%02u#\n"
        "#00E5FF %04u#\n\n"
        "#90A4AE Source:#\n"
        "%s",
        (unsigned int)dy, (unsigned int)mo, (unsigned int)yr,
        ESPCompanion_IsWifiConnected() ? "#00E5FF Wi-Fi\nNTP#" : "#FFD600 Int.\nRTC#");

    lv_group_t * grp = lv_group_get_default();
    if (grp != NULL)
    {
        /* Keep only [< Back] and header [<] [>] month buttons in group (remove 42-cell date matrix) */
        lv_obj_t * btnm = lv_calendar_get_btnmatrix(cal);
        if (btnm != NULL)
        {
            lv_group_remove_obj(btnm);
        }
        lv_group_remove_all_objs(grp);
        lv_group_add_obj(grp, btn_back);
        if (hdr != NULL)
        {
            lv_obj_t * btn_prev = lv_obj_get_child(hdr, 0);
            lv_obj_t * btn_next = lv_obj_get_child(hdr, 2);
            if (btn_prev != NULL)
            {
                lv_obj_set_style_border_color(btn_prev, lv_color_hex(0xFFFFFF), LV_STATE_FOCUSED);
                lv_obj_set_style_border_width(btn_prev, 2, LV_STATE_FOCUSED);
                lv_obj_add_event_cb(btn_prev, btn_widget_back_cb, LV_EVENT_KEY, NULL);
                lv_group_add_obj(grp, btn_prev);
            }
            if (btn_next != NULL)
            {
                lv_obj_set_style_border_color(btn_next, lv_color_hex(0xFFFFFF), LV_STATE_FOCUSED);
                lv_obj_set_style_border_width(btn_next, 2, LV_STATE_FOCUSED);
                lv_obj_add_event_cb(btn_next, btn_widget_back_cb, LV_EVENT_KEY, NULL);
                lv_group_add_obj(grp, btn_next);
            }
        }
        lv_group_focus_obj(btn_back);
    }
}

/* ==========================================================================
 * 9. Network & Companion Link SpeedTest Screen
 * ========================================================================== */

static void btn_speedtest_run_cb(lv_event_t * e)
{
    if (lv_event_get_code(e) == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        g_ui_home_active_col = 1U;
        g_ui_pending_screen = (int8_t)UI_SCREEN_HOME;
        return;
    }
    if (lv_event_get_code(e) != LV_EVENT_CLICKED)
    {
        return;
    }

    if (!ESPCompanion_IsConnected())
    {
        Beeper_ErrorAlert();
        return;
    }

    Beeper_Beep(25);
    (void)ESPCompanion_StartSpeedTest();
    g_ui_pending_screen = (int8_t)UI_SCREEN_SPEEDTEST;
}

void UI_Widgets_BuildSpeedTestScreen(void)
{
    uint32_t accent_hex = g_ui_themes[g_ui_theme_id % UI_THEME_COUNT].title_col;
    const ESP_SpeedTestInfo_t *spd = ESPCompanion_GetSpeedTest();
    bool esp_online = ESPCompanion_IsConnected();
    bool wifi_ok    = ESPCompanion_IsWifiConnected();

    lv_obj_t * btn_back = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_back, 60, 24);
    lv_obj_set_pos(btn_back, 6, 4);
    lv_obj_t * lbl_b = lv_label_create(btn_back);
    lv_label_set_text(lbl_b, LV_SYMBOL_LEFT " Back");
    lv_obj_center(lbl_b);
    lv_obj_add_event_cb(btn_back, btn_widget_back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_back, btn_widget_back_cb, LV_EVENT_KEY, NULL);

    lv_obj_t * lbl_hdr = lv_label_create(g_ui_workspace);
    lv_obj_set_style_text_color(lbl_hdr, lv_color_hex(accent_hex), 0);
    lv_obj_set_pos(lbl_hdr, 72, 8);
    lv_obj_set_width(lbl_hdr, 162);
    lv_label_set_long_mode(lbl_hdr, LV_LABEL_LONG_DOT);
    if (!esp_online)
    {
        lv_label_set_text(lbl_hdr, "ESP32-C6 Offline");
    }
    else if (spd->state == 1U)
    {
        lv_label_set_text(lbl_hdr, "Benchmarking...");
    }
    else if (wifi_ok)
    {
        lv_label_set_text_fmt(lbl_hdr, "%s (%ddBm)", ESPCompanion_GetWifiSsid(), (int)ESPCompanion_GetWifiRssi());
    }
    else
    {
        lv_label_set_text(lbl_hdr, "UART6 Link Only (No Wi-Fi)");
    }

    lv_obj_t * btn_run = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_run, 76, 24);
    lv_obj_set_pos(btn_run, 238, 4);
    lv_obj_set_style_bg_color(btn_run, lv_color_hex((esp_online && spd->state != 1U) ? 0x00A859 : 0x37474F), 0);
    lv_obj_t * lbl_r = lv_label_create(btn_run);
    lv_label_set_text(lbl_r, (spd->state == 1U) ? "Busy..." : (LV_SYMBOL_PLAY " Start"));
    lv_obj_center(lbl_r);
    lv_obj_add_event_cb(btn_run, btn_speedtest_run_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_run, btn_speedtest_run_cb, LV_EVENT_KEY, NULL);

    /* Metric Cards: 1) Ping Latency, 2) Wi-Fi Download, 3) USART6 Bus Speed */
    static const char * const s_titles[3] = { "Ping", "Wi-Fi DL", "UART6 Bus" };
    static const char * const s_subs[3]   = { "HTTP RTT", "HTTP Stream", "921.6k 8N1" };
    uint32_t borders[3] = { 0x00E5FFU, 0x00FF66U, 0xFFAE00U };

    for (int i = 0; i < 3; i++)
    {
        lv_obj_t * card = lv_obj_create(g_ui_workspace);
        lv_obj_set_size(card, 98, 92);
        lv_obj_set_pos(card, (int16_t)(6 + i * 105), 34);
        lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_bg_color(card, lv_color_hex(0x121A2B), 0);
        lv_obj_set_style_border_color(card, lv_color_hex(borders[i]), 0);
        lv_obj_set_style_border_width(card, 2, 0);
        lv_obj_set_style_pad_all(card, 4, 0);

        /* 1. Card Title (top) */
        lv_obj_t * lbl_t = lv_label_create(card);
        lv_obj_set_style_text_color(lbl_t, lv_color_hex(borders[i]), 0);
        lv_label_set_text(lbl_t, s_titles[i]);
        lv_obj_align(lbl_t, LV_ALIGN_TOP_MID, 0, 2);

        /* 2. Measured Value (center, bright high-contrast) */
        lv_obj_t * lbl_v = lv_label_create(card);
        lv_obj_set_style_text_align(lbl_v, LV_TEXT_ALIGN_CENTER, 0);

        if (i == 0)
        {
            if (spd->ping_ms > 0U)
            {
                lv_obj_set_style_text_color(lbl_v, lv_color_hex(0xFFD600), 0);
                lv_label_set_text_fmt(lbl_v, "%u ms", (unsigned int)spd->ping_ms);
            }
            else
            {
                lv_obj_set_style_text_color(lbl_v, lv_color_hex(0x90A4AE), 0);
                lv_label_set_text(lbl_v, (spd->state == 1U) ? "..." : "-- ms");
            }
        }
        else if (i == 1)
        {
            if (spd->dl_kbps > 0U)
            {
                lv_obj_set_style_text_color(lbl_v, lv_color_hex(0xFFFFFF), 0);
                lv_label_set_text_fmt(lbl_v, "%u.%u\nMbps",
                                      (unsigned int)(spd->dl_kbps / 1000U),
                                      (unsigned int)((spd->dl_kbps % 1000U) / 100U));
            }
            else
            {
                lv_obj_set_style_text_color(lbl_v, lv_color_hex(0x90A4AE), 0);
                lv_label_set_text(lbl_v, (spd->state == 1U) ? "..." : "-- Mbps");
            }
        }
        else
        {
            if (spd->link_kbs_x10 > 0U)
            {
                lv_obj_set_style_text_color(lbl_v, lv_color_hex(0xFFFFFF), 0);
                lv_label_set_text_fmt(lbl_v, "%u.%u\nKB/s",
                                      (unsigned int)(spd->link_kbs_x10 / 10U),
                                      (unsigned int)(spd->link_kbs_x10 % 10U));
            }
            else
            {
                lv_obj_set_style_text_color(lbl_v, lv_color_hex(0x90A4AE), 0);
                lv_label_set_text(lbl_v, (spd->state == 1U) ? "..." : "-- KB/s");
            }
        }
        lv_obj_align(lbl_v, LV_ALIGN_CENTER, 0, 2);

        /* 3. Card Subtitle (bottom) */
        lv_obj_t * lbl_sub = lv_label_create(card);
        lv_obj_set_style_text_color(lbl_sub, lv_color_hex(0x90A4AE), 0);
        lv_label_set_text(lbl_sub, s_subs[i]);
        lv_obj_align(lbl_sub, LV_ALIGN_BOTTOM_MID, 0, -1);
    }

    /* Bottom Summary / Progress Bar Panel */
    lv_obj_t * sum = lv_obj_create(g_ui_workspace);
    lv_obj_set_size(sum, 308, 82);
    lv_obj_set_pos(sum, 6, 132);
    lv_obj_clear_flag(sum, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(sum, lv_color_hex(0x101624), 0);
    lv_obj_set_style_border_color(sum, lv_color_hex(0x2A3950), 0);
    lv_obj_set_style_border_width(sum, 1, 0);
    lv_obj_set_style_pad_all(sum, 6, 0);

    lv_obj_t * bar = lv_bar_create(sum);
    lv_obj_set_size(bar, 292, 10);
    lv_obj_set_pos(bar, 0, 0);
    lv_bar_set_range(bar, 0, 100);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x1E293B), LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x00FF66), LV_PART_INDICATOR);

    int32_t pct = 0;
    if (spd->state == 1U)
    {
        pct = (spd->dl_kbps > 0U) ? 75 : ((spd->ping_ms > 0U) ? 35 : 15);
    }
    else if (spd->state == 2U)
    {
        pct = (int32_t)(spd->dl_kbps / 400U); /* 40 Mbps = 100% scale on 2.4 GHz ESP32-C6 */
        if (pct < 12 && spd->link_kbs_x10 > 0U) pct = 25;
        if (pct > 100) pct = 100;
    }
    lv_bar_set_value(bar, pct, LV_ANIM_OFF);

    /* Plain single-color labels: LVGL 8 recolor tags break when a colored span wraps to a new line */
    lv_obj_t * lbl_state = lv_label_create(sum);
    lv_obj_set_width(lbl_state, 292);
    lv_obj_set_pos(lbl_state, 0, 14);

    lv_obj_t * lbl_detail = lv_label_create(sum);
    lv_obj_set_width(lbl_detail, 292);
    lv_obj_set_style_text_color(lbl_detail, lv_color_hex(0x90A4AE), 0);

    if (!esp_online)
    {
        lv_obj_set_style_text_color(lbl_state, lv_color_hex(0xFF5555), 0);
        lv_label_set_text(lbl_state, "Companion link inactive.");
        lv_label_set_text(lbl_detail, "Connect ESP32-C6 to P13 (PC6/PC7 @ 921600).");
    }
    else if (spd->state == 1U)
    {
        lv_obj_set_style_text_color(lbl_state, lv_color_hex(0x00E5FF), 0);
        lv_label_set_text(lbl_state, "Running 3-stage benchmark...");
        lv_label_set_text(lbl_detail, "1) HTTP ping  2) 512 KB Wi-Fi DL  3) 32 KB UART6");
    }
    else if (spd->state == 2U)
    {
        lv_obj_set_style_text_color(lbl_state, lv_color_hex(0x00FF66), 0);
        lv_label_set_text(lbl_state, "Benchmark complete!");
        lv_label_set_text_fmt(lbl_detail, "IP: %s  |  UART6 max 90.0 KB/s (8N1)", ESPCompanion_GetWifiIp());
    }
    else
    {
        lv_obj_set_style_text_color(lbl_state, lv_color_hex(0xFFFFFF), 0);
        lv_label_set_text(lbl_state, "Press [Start] to test Wi-Fi & UART6.");
        lv_label_set_text_fmt(lbl_detail, "Host: stm32-console.local (%s)", ESPCompanion_GetWifiIp());
    }
    lv_obj_align_to(lbl_detail, lbl_state, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 1);

    lv_group_t * grp = lv_group_get_default();
    if (grp != NULL)
    {
        lv_group_add_obj(grp, btn_run);
        lv_group_add_obj(grp, btn_back);
        lv_group_focus_obj(btn_run);
    }
}

/* ==========================================================================
 * 10. Stopwatch & Countdown Timer
 * ========================================================================== */

static uint32_t Timer_StopwatchElapsed(void)
{
    uint32_t elapsed = s_sw_elapsed_ms;
    if (s_sw_running) elapsed += (HAL_GetTick() - s_sw_started_tick);
    return elapsed;
}

static uint32_t Timer_CountdownRemaining(void)
{
    if (!s_cd_running) return s_cd_remaining_ms;
    uint32_t passed = HAL_GetTick() - s_cd_started_tick;
    return (passed >= s_cd_duration_ms) ? 0U : (s_cd_duration_ms - passed);
}

static void Timer_FormatMs(uint32_t ms, char *out, size_t out_size, bool centiseconds)
{
    uint32_t total_sec = ms / 1000UL;
    if (centiseconds)
    {
        snprintf(out, out_size, "%02lu:%02lu.%02lu",
                 (unsigned long)((total_sec / 60UL) % 100UL),
                 (unsigned long)(total_sec % 60UL),
                 (unsigned long)((ms / 10UL) % 100UL));
    }
    else
    {
        total_sec += (ms % 1000UL) != 0U ? 1U : 0U;
        snprintf(out, out_size, "%02lu:%02lu",
                 (unsigned long)((total_sec / 60UL) % 100UL),
                 (unsigned long)(total_sec % 60UL));
    }
}

static void Timer_UpdateHud(uint32_t ms)
{
    if (g_ui_current_screen != UI_SCREEN_TIMER || !ESPCompanion_IsConnected()) return;
    uint32_t sec = ms / 1000UL;
    if (sec == s_timer_last_hud_sec) return;
    s_timer_last_hud_sec = sec;

    char value[16];
    char line[52];
    Timer_FormatMs(ms, value, sizeof(value), s_timer_mode == TIMER_MODE_STOPWATCH);
    snprintf(line, sizeof(line), "%s %s",
             (s_timer_mode == TIMER_MODE_STOPWATCH) ? "STOPWATCH" : "COUNTDOWN", value);
    (void)ESPCompanion_HudSetLine(1, line);
    if (s_timer_mode == TIMER_MODE_STOPWATCH)
    {
        snprintf(line, sizeof(line), "LAPS: %u   %s", (unsigned int)s_lap_count,
                 s_sw_running ? "RUNNING" : "PAUSED");
    }
    else
    {
        snprintf(line, sizeof(line), "STATUS: %s", s_cd_running ? "RUNNING" : ((ms == 0U) ? "DONE" : "PAUSED"));
    }
    (void)ESPCompanion_HudSetLine(2, line);
}

void UI_Widgets_TimerUpdate(void)
{
    if (s_cd_running)
    {
        s_cd_remaining_ms = Timer_CountdownRemaining();
        if (s_cd_remaining_ms == 0U)
        {
            static const Beeper_Note_t alarm[] = {
                {1U, 180U}, {0U, 80U}, {1U, 180U}, {0U, 80U}, {1U, 450U}
            };
            s_cd_running = false;
            Beeper_PlaySequence(alarm, sizeof(alarm) / sizeof(alarm[0]), false);
            (void)ESPCompanion_SetLedRgb(64U, 0U, 0U);
            (void)ESPCompanion_HudSetLine(2, "STATUS: TIMER FINISHED");
        }
    }

    uint32_t now_ms = (s_timer_mode == TIMER_MODE_STOPWATCH) ? Timer_StopwatchElapsed() :
                      Timer_CountdownRemaining();
    Timer_UpdateHud(now_ms);
    if (g_ui_current_screen != UI_SCREEN_TIMER || s_timer_lbl_time == NULL) return;

    char value[16];
    Timer_FormatMs(now_ms, value, sizeof(value), s_timer_mode == TIMER_MODE_STOPWATCH);
    lv_label_set_text(s_timer_lbl_time, value);

    if (s_timer_mode == TIMER_MODE_STOPWATCH)
    {
        lv_label_set_text(s_timer_lbl_primary, s_sw_running ? LV_SYMBOL_PAUSE " Pause" : LV_SYMBOL_PLAY " Start");
        char laps[96];
        if (s_lap_count == 0U)
        {
            snprintf(laps, sizeof(laps), "Laps: press [Lap] while running");
        }
        else
        {
            int pos = 0;
            for (uint8_t i = 0U; i < s_lap_count && i < 4U; i++)
            {
                char lap[12];
                Timer_FormatMs(s_lap_times_ms[i], lap, sizeof(lap), true);
                pos += snprintf(laps + pos, sizeof(laps) - (size_t)pos, "%sL%u %s",
                                (i == 0U) ? "" : "   ", (unsigned int)(i + 1U), lap);
                if (pos >= (int)sizeof(laps) - 1) break;
            }
        }
        lv_label_set_text(s_timer_lbl_laps, laps);
    }
    else
    {
        lv_label_set_text(s_timer_lbl_primary, s_cd_running ? LV_SYMBOL_PAUSE " Pause" : LV_SYMBOL_PLAY " Start");
        lv_label_set_text(s_timer_lbl_laps, s_cd_running ? "Counting down..." :
                          ((now_ms == 0U) ? "Time is up" : "Adjust with -/+ buttons"));
    }
}

typedef enum {
    TIMER_CMD_MODE_SW = 1,
    TIMER_CMD_MODE_CD,
    TIMER_CMD_PRIMARY,
    TIMER_CMD_RESET,
    TIMER_CMD_LAP,
    TIMER_CMD_SUB_10,
    TIMER_CMD_ADD_10,
    TIMER_CMD_SUB_60,
    TIMER_CMD_ADD_60
} Timer_Command_t;

static void timer_control_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        g_ui_home_active_col = 1U;
        g_ui_pending_screen = (int8_t)UI_SCREEN_HOME;
        return;
    }
    if (code != LV_EVENT_CLICKED) return;

    Timer_Command_t cmd = (Timer_Command_t)(uintptr_t)lv_event_get_user_data(e);
    uint32_t now = HAL_GetTick();
    Beeper_Click();

    switch (cmd)
    {
        case TIMER_CMD_MODE_SW:
            s_timer_mode = TIMER_MODE_STOPWATCH;
            g_ui_pending_screen = (int8_t)UI_SCREEN_TIMER;
            break;
        case TIMER_CMD_MODE_CD:
            s_timer_mode = TIMER_MODE_COUNTDOWN;
            if (!s_cd_running && s_cd_remaining_ms == 0U) s_cd_remaining_ms = s_cd_duration_ms;
            g_ui_pending_screen = (int8_t)UI_SCREEN_TIMER;
            break;
        case TIMER_CMD_PRIMARY:
            if (s_timer_mode == TIMER_MODE_STOPWATCH)
            {
                if (s_sw_running)
                {
                    s_sw_elapsed_ms += (now - s_sw_started_tick);
                    s_sw_running = false;
                }
                else
                {
                    s_sw_started_tick = now;
                    s_sw_running = true;
                }
            }
            else if (s_cd_running)
            {
                s_cd_remaining_ms = Timer_CountdownRemaining();
                s_cd_duration_ms = s_cd_remaining_ms;
                s_cd_running = false;
            }
            else
            {
                if (s_cd_remaining_ms == 0U) s_cd_remaining_ms = s_cd_duration_ms;
                if (s_cd_remaining_ms > 0U)
                {
                    s_cd_duration_ms = s_cd_remaining_ms;
                    s_cd_started_tick = now;
                    s_cd_running = true;
                }
            }
            break;
        case TIMER_CMD_RESET:
            if (s_timer_mode == TIMER_MODE_STOPWATCH)
            {
                s_sw_running = false;
                s_sw_elapsed_ms = 0U;
                s_lap_count = 0U;
                memset(s_lap_times_ms, 0, sizeof(s_lap_times_ms));
            }
            else
            {
                s_cd_running = false;
                s_cd_remaining_ms = s_cd_duration_ms = 5U * 60UL * 1000UL;
                (void)ESPCompanion_SetLedRgb(0U, 0U, 0U);
            }
            break;
        case TIMER_CMD_LAP:
            if (s_timer_mode == TIMER_MODE_STOPWATCH && s_sw_running)
            {
                if (s_lap_count < 4U)
                {
                    s_lap_times_ms[s_lap_count++] = Timer_StopwatchElapsed();
                }
                else
                {
                    for (uint8_t i = 1U; i < 4U; i++) s_lap_times_ms[i - 1U] = s_lap_times_ms[i];
                    s_lap_times_ms[3] = Timer_StopwatchElapsed();
                }
            }
            break;
        case TIMER_CMD_SUB_10:
        case TIMER_CMD_ADD_10:
        case TIMER_CMD_SUB_60:
        case TIMER_CMD_ADD_60:
            if (s_timer_mode == TIMER_MODE_COUNTDOWN && !s_cd_running)
            {
                int32_t delta = (cmd == TIMER_CMD_SUB_10) ? -10 : ((cmd == TIMER_CMD_ADD_10) ? 10 :
                                ((cmd == TIMER_CMD_SUB_60) ? -60 : 60));
                int32_t next = (int32_t)(s_cd_duration_ms / 1000UL) + delta;
                if (next < 1) next = 1;
                if (next > 5999) next = 5999;
                s_cd_remaining_ms = s_cd_duration_ms = (uint32_t)next * 1000UL;
            }
            break;
    }
    s_timer_last_hud_sec = 0xFFFFFFFFUL;
    UI_Widgets_TimerUpdate();
}

static lv_obj_t *Timer_CreateButton(lv_obj_t *parent, int16_t x, int16_t y, int16_t w,
                                    const char *text, Timer_Command_t cmd, uint32_t color)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_size(btn, w, 30);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_style_bg_color(btn, lv_color_hex(color), 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(0xFFFFFF), LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(btn, 2, LV_STATE_FOCUSED);
    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_center(lbl);
    lv_obj_add_event_cb(btn, timer_control_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)cmd);
    lv_obj_add_event_cb(btn, timer_control_cb, LV_EVENT_KEY, (void *)(uintptr_t)cmd);
    return btn;
}

void UI_Widgets_BuildTimerScreen(void)
{
    uint32_t accent = g_ui_themes[g_ui_theme_id % UI_THEME_COUNT].title_col;
    if (s_cd_remaining_ms == 0U) s_cd_remaining_ms = s_cd_duration_ms;

    lv_obj_t *back = Timer_CreateButton(g_ui_workspace, 6, 4, 60, LV_SYMBOL_LEFT " Back",
                                        TIMER_CMD_MODE_SW, 0x37474F);
    lv_obj_remove_event_cb(back, timer_control_cb);
    lv_obj_add_event_cb(back, btn_widget_back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(back, btn_widget_back_cb, LV_EVENT_KEY, NULL);

    lv_obj_t *tab_sw = Timer_CreateButton(g_ui_workspace, 74, 4, 118, "Stopwatch",
                                          TIMER_CMD_MODE_SW,
                                          (s_timer_mode == TIMER_MODE_STOPWATCH) ? accent : 0x37474F);
    lv_obj_t *tab_cd = Timer_CreateButton(g_ui_workspace, 196, 4, 118, "Countdown",
                                          TIMER_CMD_MODE_CD,
                                          (s_timer_mode == TIMER_MODE_COUNTDOWN) ? accent : 0x37474F);

    lv_obj_t *card = lv_obj_create(g_ui_workspace);
    lv_obj_set_size(card, 308, 70);
    lv_obj_set_pos(card, 6, 40);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x101826), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(accent), 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_radius(card, 8, 0);

    s_timer_lbl_time = lv_label_create(card);
    lv_obj_set_style_text_font(s_timer_lbl_time, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_timer_lbl_time, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(s_timer_lbl_time);

    s_timer_lbl_laps = lv_label_create(g_ui_workspace);
    lv_obj_set_style_text_color(s_timer_lbl_laps, lv_color_hex(0x90A4AE), 0);
    lv_obj_set_pos(s_timer_lbl_laps, 10, 114);
    lv_obj_set_width(s_timer_lbl_laps, 300);
    lv_label_set_long_mode(s_timer_lbl_laps, LV_LABEL_LONG_DOT);

    lv_obj_t *primary;
    lv_obj_t *secondary = NULL;
    lv_obj_t *reset;
    lv_obj_t *adj[4] = {NULL};
    if (s_timer_mode == TIMER_MODE_STOPWATCH)
    {
        primary = Timer_CreateButton(g_ui_workspace, 6, 142, 98, LV_SYMBOL_PLAY " Start",
                                     TIMER_CMD_PRIMARY, 0x008C5A);
        secondary = Timer_CreateButton(g_ui_workspace, 111, 142, 98, "Lap",
                                       TIMER_CMD_LAP, 0x0277BD);
        reset = Timer_CreateButton(g_ui_workspace, 216, 142, 98, LV_SYMBOL_REFRESH " Reset",
                                   TIMER_CMD_RESET, 0x8E2424);
    }
    else
    {
        adj[0] = Timer_CreateButton(g_ui_workspace, 6, 116, 70, "-1m", TIMER_CMD_SUB_60, 0x455A64);
        adj[1] = Timer_CreateButton(g_ui_workspace, 82, 116, 70, "-10s", TIMER_CMD_SUB_10, 0x455A64);
        adj[2] = Timer_CreateButton(g_ui_workspace, 168, 116, 70, "+10s", TIMER_CMD_ADD_10, 0x00695C);
        adj[3] = Timer_CreateButton(g_ui_workspace, 244, 116, 70, "+1m", TIMER_CMD_ADD_60, 0x00695C);
        primary = Timer_CreateButton(g_ui_workspace, 6, 162, 148, LV_SYMBOL_PLAY " Start",
                                     TIMER_CMD_PRIMARY, 0x008C5A);
        reset = Timer_CreateButton(g_ui_workspace, 166, 162, 148, LV_SYMBOL_REFRESH " Reset",
                                   TIMER_CMD_RESET, 0x8E2424);
        lv_obj_set_pos(s_timer_lbl_laps, 10, 148);
    }
    s_timer_lbl_primary = lv_obj_get_child(primary, 0);

    (void)ESPCompanion_HudClear();
    (void)ESPCompanion_HudSetPersistent(true);
    (void)ESPCompanion_HudSetLine(0, "=== TIMER / STOPWATCH ===");
    s_timer_last_hud_sec = 0xFFFFFFFFUL;
    UI_Widgets_TimerUpdate();

    lv_group_t *grp = lv_group_get_default();
    if (grp != NULL)
    {
        lv_group_add_obj(grp, tab_sw);
        lv_group_add_obj(grp, tab_cd);
        for (uint8_t i = 0U; i < 4U; i++)
        {
            if (adj[i] != NULL) lv_group_add_obj(grp, adj[i]);
        }
        lv_group_add_obj(grp, primary);
        if (secondary != NULL) lv_group_add_obj(grp, secondary);
        lv_group_add_obj(grp, reset);
        lv_group_add_obj(grp, back);
        lv_group_focus_obj(primary);
    }
}
