#include "ui_internal.h"
#include "XPT2046_touch.h"
#include "app_loader.h"
#include "audio_service.h"
#include "beeper.h"
#include "board_caps.h"
#include "esp_companion.h"
#include "flash_fs.h"
#include "ili9341_simple.h"
#include "lv_port_console.h"
#include "sdcard_fatfs.h"
#include "system_post.h"
#include "temp_sensor.h"
#include "usb_host_manager.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern IWDG_HandleTypeDef hiwdg;
extern DMA_HandleTypeDef  hdma_memtomem_dma2_stream0;

/* Settings Screen RTC adjustment & calibration state */
static uint8_t   edit_hours      = 12;
static uint8_t   edit_minutes    = 0;
static lv_obj_t *lbl_time_set    = NULL;
static lv_obj_t *lbl_dz_val      = NULL;
static lv_obj_t *lbl_thm_val     = NULL;
static lv_obj_t *s_lbl_idle_val  = NULL;
static lv_obj_t *s_wifi_ssid_ta  = NULL;
static lv_obj_t *s_wifi_pass_ta  = NULL;
static lv_obj_t *s_wifi_stat_lbl = NULL;
static lv_obj_t *s_wifi_kb       = NULL;

void UI_Settings_ResetPointers(void)
{
    lbl_time_set    = NULL;
    lbl_dz_val      = NULL;
    lbl_thm_val     = NULL;
    s_lbl_idle_val  = NULL;
    s_wifi_ssid_ta  = NULL;
    s_wifi_pass_ta  = NULL;
    s_wifi_stat_lbl = NULL;
    s_wifi_kb       = NULL;
}

void UI_Settings_OnThemeChanged(void)
{
    if (lbl_thm_val != NULL)
    {
        lv_label_set_text_fmt(lbl_thm_val, "Theme: %s", g_ui_themes[g_ui_theme_id % UI_THEME_COUNT].name);
    }
}

void UI_Settings_WifiUpdate(void)
{
    if (g_ui_current_screen == UI_SCREEN_WIFI && s_wifi_stat_lbl != NULL)
    {
        if (ESPCompanion_IsWifiConnected())
        {
            lv_label_set_text_fmt(s_wifi_stat_lbl, "#00FF66 Connected:# %s (%s, %ddBm)",
                                  ESPCompanion_GetWifiSsid(), ESPCompanion_GetWifiIp(),
                                  (int)ESPCompanion_GetWifiRssi());
        }
        else if (ESPCompanion_GetWifiStatus() == 2)
        {
            lv_label_set_text_fmt(s_wifi_stat_lbl, "#00E5FF Connecting to %s...#", ESPCompanion_GetWifiSsid());
        }
        else if (ESPCompanion_GetWifiStatus() == -1)
        {
            lv_label_set_text_fmt(s_wifi_stat_lbl, "#FF5555 Connection failed:# %s", ESPCompanion_GetWifiSsid());
        }
    }
}

/* ==========================================================================
 * 5. Settings Screen (RTC, Audio, Theme, Stick Deadzone & 4-Point Touch Calibration)
 * ========================================================================== */

static void draw_calib_crosshair(uint16_t cx, uint16_t cy, uint16_t color)
{
    lcdSetWindow((uint16_t)(cx - 10U), cy, (uint16_t)(cx + 10U), cy);
    for (uint8_t i = 0U; i < 21U; i++) LCD_DataWrite(color);

    lcdSetWindow(cx, (uint16_t)(cy - 10U), cx, (uint16_t)(cy + 10U));
    for (uint8_t i = 0U; i < 21U; i++) LCD_DataWrite(color);

    lcdSetWindow((uint16_t)(cx - 2U), (uint16_t)(cy - 2U), (uint16_t)(cx + 2U), (uint16_t)(cy + 2U));
    for (uint8_t i = 0U; i < 25U; i++) LCD_DataWrite(color);
}

static bool Run_Touch_Calibration_Wizard(void)
{
    static const uint16_t pts[4][2] = {
        { 20U,  20U  }, /* 0: Top-Left     */
        { 300U, 20U  }, /* 1: Top-Right    */
        { 300U, 220U }, /* 2: Bottom-Right */
        { 20U,  220U }  /* 3: Bottom-Left  */
    };
    static const char * const pt_names[4] = {
        "STEP 1/4: TOUCH TOP-LEFT",
        "STEP 2/4: TOUCH TOP-RIGHT",
        "STEP 3/4: TOUCH BOTTOM-RIGHT",
        "STEP 4/4: TOUCH BOTTOM-LEFT"
    };

    LVGL_Port_WaitFlushIdle();
    lcdSetWindow(0U, 0U, 319U, 239U);
    lcdFillConstantDMA(&hdma_memtomem_dma2_stream0, 0x0862U, 320UL * 240UL);

    App_DrawTextParams_t txt = {
        .x = 34U, .y = 92U, .str = "XPT2046 TOUCH CALIBRATION",
        .fg_color = 0x07FFU, .bg_color = 0x0862U, .scale = 1U
    };
    AppLoader_DrawText_Privileged(&txt);

    txt.x = 46U; txt.y = 132U; txt.str = "ESC / GAMEPAD B: CANCEL";
    txt.fg_color = 0xFD20U;
    AppLoader_DrawText_Privileged(&txt);

    uint16_t rx[4] = {0};
    uint16_t ry[4] = {0};

    /* Wait until touch & exit keys are released before starting */
    while (XPT2046_TouchPressed() || (AppLoader_ReadInputMask_Privileged() & APP_KEY_EXIT) != 0U)
    {
        (void)HAL_IWDG_Refresh(&hiwdg);
        osDelay(15U);
    }

    for (uint8_t step = 0U; step < 4U; step++)
    {
        txt.x = 34U; txt.y = 112U; txt.str = "                            ";
        AppLoader_DrawText_Privileged(&txt);
        txt.str = pt_names[step];
        txt.fg_color = 0x07E0U;
        AppLoader_DrawText_Privileged(&txt);

        draw_calib_crosshair(pts[step][0], pts[step][1], 0xFFFFU);

        /* Wait for stable touch sample or cancel */
        for (;;)
        {
            (void)HAL_IWDG_Refresh(&hiwdg);
            if ((AppLoader_ReadInputMask_Privileged() & APP_KEY_EXIT) != 0U)
            {
                return false;
            }
            if (XPT2046_TouchPressed())
            {
                osDelay(35U);
                if (XPT2046_TouchGetRawCoordinates(&rx[step], &ry[step]))
                {
                    Beeper_Click();
                    break;
                }
            }
            osDelay(15U);
        }

        draw_calib_crosshair(pts[step][0], pts[step][1], 0x0862U);

        /* Wait for finger release before next corner */
        while (XPT2046_TouchPressed())
        {
            (void)HAL_IWDG_Refresh(&hiwdg);
            osDelay(15U);
        }
        osDelay(120U);
    }

    /* Compute extrapolated full-screen [0..320, 0..240] raw bounds from the 20 px inset targets */
    int32_t raw_left   = ((int32_t)rx[0] + (int32_t)rx[3]) / 2;
    int32_t raw_right  = ((int32_t)rx[1] + (int32_t)rx[2]) / 2;
    int32_t raw_top    = ((int32_t)ry[0] + (int32_t)ry[1]) / 2;
    int32_t raw_bottom = ((int32_t)ry[2] + (int32_t)ry[3]) / 2;

    if (raw_left > raw_right)
    {
        int32_t t = raw_left; raw_left = raw_right; raw_right = t;
    }
    if (raw_bottom > raw_top)
    {
        int32_t t = raw_bottom; raw_bottom = raw_top; raw_top = t;
    }

    int32_t span_x = raw_right - raw_left;   /* across 280 px */
    int32_t span_y = raw_top   - raw_bottom; /* across 200 px (Y is inverted in Landscape) */

    if (span_x < 4000 || span_y < 4000)
    {
        Beeper_ErrorAlert();
        return false;
    }

    int32_t min_x = raw_left   - (span_x * 20) / 280;
    int32_t max_x = raw_right  + (span_x * 20) / 280;
    int32_t min_y = raw_bottom - (span_y * 20) / 200;
    int32_t max_y = raw_top    + (span_y * 20) / 200;

    if (min_x < 200)   min_x = 200;
    if (max_x > 32500) max_x = 32500;
    if (min_y < 200)   min_y = 200;
    if (max_y > 32500) max_y = 32500;

    XPT2046_TouchSetCalibration((uint16_t)min_x, (uint16_t)max_x, (uint16_t)min_y, (uint16_t)max_y);
    UI_SettingsSaveToEEPROM();
    Beeper_BootMelody();
    return true;
}

static void settings_action_btn_cb(lv_event_t * e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED)
    {
        return;
    }

    intptr_t action = (intptr_t)lv_event_get_user_data(e);
    Beeper_Click();

    if (action == 1)      edit_hours = (edit_hours + 1U) % 24U;
    else if (action == 2) edit_hours = (edit_hours == 0U) ? 23U : (edit_hours - 1U);
    else if (action == 3) edit_minutes = (edit_minutes + 1U) % 60U;
    else if (action == 4) edit_minutes = (edit_minutes == 0U) ? 59U : (edit_minutes - 1U);
    else if (action == 5)
    {
        UI_RtcSetTimeManual(edit_hours, edit_minutes);
        Beeper_BootMelody();
    }
    else if (action == 6) /* Cycle Deadzone: 4 -> 8 -> 12 -> 16 -> 24 -> 32 */
    {
        static const uint8_t dz_steps[] = { 4U, 8U, 12U, 16U, 24U, 32U };
        uint8_t cur = USBHostManager_GetStickDeadzone();
        uint8_t next = dz_steps[0];
        for (size_t i = 0; i < sizeof(dz_steps); i++)
        {
            if (dz_steps[i] > cur)
            {
                next = dz_steps[i];
                break;
            }
        }
        USBHostManager_SetStickDeadzone(next);
        UI_SettingsSaveToEEPROM();
        if (lbl_dz_val != NULL)
        {
            lv_label_set_text_fmt(lbl_dz_val, "DZ: %u", (unsigned int)next);
        }
    }
    else if (action == 7) /* Cycle UI Theme */
    {
        g_ui_theme_id = (uint8_t)((g_ui_theme_id + 1U) % UI_THEME_COUNT);
        UI_ApplyCurrentTheme();
        UI_SettingsSaveToEEPROM();
        if (lbl_thm_val != NULL)
        {
            lv_label_set_text_fmt(lbl_thm_val, "Theme: %s", g_ui_themes[g_ui_theme_id].name);
        }
    }
    else if (action == 8) /* 4-Point Touch Calibration Wizard */
    {
        (void)Run_Touch_Calibration_Wizard();
        g_ui_pending_screen = (int8_t)UI_SCREEN_SETTINGS;
        return;
    }
    else if (action == 9) /* Wi-Fi Setup Wizard */
    {
        UIManager_OpenWifiSetup();
        return;
    }
    else if (action == 10) /* Cycle Screensaver Idle Timeout */
    {
        g_ui_ss_timeout_idx = (uint8_t)((g_ui_ss_timeout_idx + 1U) % UI_SS_TIMEOUT_COUNT);
        UI_SettingsSaveToEEPROM();
        if (s_lbl_idle_val != NULL)
        {
            lv_label_set_text_fmt(s_lbl_idle_val, "Idle: %s", g_ui_ss_labels[g_ui_ss_timeout_idx]);
        }
    }
    else if (action == 11) /* Sound settings screen */
    {
        g_ui_pending_screen = (int8_t)UI_SCREEN_SOUND;
        return;
    }

    if (lbl_time_set != NULL)
    {
        lv_label_set_text_fmt(lbl_time_set, "RTC: %02u:%02u", edit_hours, edit_minutes);
    }
}


static lv_obj_t* Create_Setting_Btn(lv_obj_t *parent, int16_t x, int16_t y, int16_t w, int16_t h,
                                    const char *txt, intptr_t action)
{
    lv_obj_t * btn = lv_btn_create(parent);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_pos(btn, x, y);
    lv_obj_t * lbl = lv_label_create(btn);
    lv_label_set_text(lbl, txt);
    lv_obj_center(lbl);

    lv_obj_add_event_cb(btn, settings_action_btn_cb, LV_EVENT_CLICKED, (void *)action);
    lv_obj_add_event_cb(btn, UI_GlobalKeyEventCb, LV_EVENT_KEY, NULL);

    lv_group_t * grp = lv_group_get_default();
    if (grp != NULL) lv_group_add_obj(grp, btn);
    return btn;
}

/* ==========================================================================
 * Wi-Fi Setup Dialog (Interactive SSID/Pass Entry + SD:/system/wifi.cfg)
 * ========================================================================== */

static void wifi_ta_focus_cb(lv_event_t * e)
{
    lv_obj_t * ta = lv_event_get_target(e);
    if (s_wifi_kb != NULL && ta != NULL)
    {
        lv_keyboard_set_textarea(s_wifi_kb, ta);
    }
}

static void wifi_connect_btn_cb(lv_event_t * e)
{
    if (lv_event_get_code(e) == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        g_ui_pending_screen = (int8_t)UI_SCREEN_SETTINGS;
        return;
    }
    if (lv_event_get_code(e) != LV_EVENT_CLICKED && lv_event_get_code(e) != LV_EVENT_READY)
    {
        return;
    }
    if (s_wifi_ssid_ta == NULL || s_wifi_pass_ta == NULL)
    {
        return;
    }

    const char *ssid = lv_textarea_get_text(s_wifi_ssid_ta);
    while (ssid != NULL && *ssid == ' ') ssid++;
    const char *pass = lv_textarea_get_text(s_wifi_pass_ta);

    if (ssid != NULL && ssid[0] != '\0')
    {
        (void)ESPCompanion_SaveWifiToSD(ssid, pass);
        if (ESPCompanion_SendWifiCredentials(ssid, pass))
        {
            if (s_wifi_stat_lbl != NULL)
            {
                lv_label_set_text_fmt(s_wifi_stat_lbl, "#00E5FF Connecting to %s...#", ssid);
            }
            Beeper_BootMelody();
        }
        else
        {
            if (s_wifi_stat_lbl != NULL)
            {
                lv_label_set_text(s_wifi_stat_lbl, "#FF5555 Error: ESP32 module is offline!#");
            }
            Beeper_ErrorAlert();
        }
    }
    else
    {
        if (s_wifi_stat_lbl != NULL)
        {
            lv_label_set_text(s_wifi_stat_lbl, "#FF5555 Error: SSID cannot be empty!#");
        }
        Beeper_ErrorAlert();
    }
}

static void wifi_load_sd_btn_cb(lv_event_t * e)
{
    if (lv_event_get_code(e) == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        g_ui_pending_screen = (int8_t)UI_SCREEN_SETTINGS;
        return;
    }
    if (lv_event_get_code(e) != LV_EVENT_CLICKED)
    {
        return;
    }

    char ssid[34] = {0};
    char pass[64] = {0};
    if (ESPCompanion_ReadWifiFromSD(ssid, sizeof(ssid), pass, sizeof(pass)))
    {
        if (s_wifi_ssid_ta != NULL) lv_textarea_set_text(s_wifi_ssid_ta, ssid);
        if (s_wifi_pass_ta != NULL) lv_textarea_set_text(s_wifi_pass_ta, pass);
        if (s_wifi_stat_lbl != NULL)
        {
            lv_label_set_text_fmt(s_wifi_stat_lbl, "#90A4AE Loaded from SD: %s#", ssid);
        }
        Beeper_Beep(15);
    }
    else
    {
        if (s_wifi_stat_lbl != NULL)
        {
            lv_label_set_text(s_wifi_stat_lbl, "#FF5555 SD:/system/wifi.cfg not found!#");
        }
        Beeper_ErrorAlert();
    }
}

static void wifi_back_btn_cb(lv_event_t * e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED ||
        (lv_event_get_code(e) == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC))
    {
        Beeper_Click();
        g_ui_pending_screen = (int8_t)UI_SCREEN_SETTINGS;
    }
}

void UI_Settings_BuildWifiScreen(void)
{
    uint32_t accent_hex = g_ui_themes[g_ui_theme_id % UI_THEME_COUNT].title_col;

    lv_group_t * grp = lv_group_get_default();
    if (grp != NULL) lv_group_remove_all_objs(grp);

    /* Row 0: Top Bar with Back, Title, Load SD, and Connect */
    lv_obj_t * btn_back = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_back, 54, 24);
    lv_obj_set_pos(btn_back, 6, 4);
    lv_obj_t * lbl_b = lv_label_create(btn_back);
    lv_label_set_text(lbl_b, LV_SYMBOL_LEFT " Back");
    lv_obj_center(lbl_b);
    lv_obj_add_event_cb(btn_back, wifi_back_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_back, wifi_back_btn_cb, LV_EVENT_KEY, NULL);

    lv_obj_t * title_lbl = lv_label_create(g_ui_workspace);
    lv_obj_set_style_text_color(title_lbl, lv_color_hex(accent_hex), 0);
    lv_obj_set_pos(title_lbl, 66, 8);
    lv_label_set_text(title_lbl, "Wi-Fi Setup");

    lv_obj_t * btn_sd = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_sd, 74, 24);
    lv_obj_set_pos(btn_sd, 146, 4);
    lv_obj_set_style_bg_color(btn_sd, lv_color_hex(0x37474F), 0);
    lv_obj_t * lbl_sd = lv_label_create(btn_sd);
    lv_label_set_text(lbl_sd, LV_SYMBOL_SD_CARD " Load");
    lv_obj_center(lbl_sd);
    lv_obj_add_event_cb(btn_sd, wifi_load_sd_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_sd, wifi_load_sd_btn_cb, LV_EVENT_KEY, NULL);

    lv_obj_t * btn_conn = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_conn, 88, 24);
    lv_obj_set_pos(btn_conn, 226, 4);
    lv_obj_set_style_bg_color(btn_conn, lv_color_hex(0x00A859), 0);
    lv_obj_t * lbl_c = lv_label_create(btn_conn);
    lv_label_set_text(lbl_c, LV_SYMBOL_OK " Connect");
    lv_obj_center(lbl_c);
    lv_obj_add_event_cb(btn_conn, wifi_connect_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_conn, wifi_connect_btn_cb, LV_EVENT_KEY, NULL);

    /* Status Banner */
    s_wifi_stat_lbl = lv_label_create(g_ui_workspace);
    lv_label_set_recolor(s_wifi_stat_lbl, true);
    lv_obj_set_pos(s_wifi_stat_lbl, 8, 30);
    lv_obj_set_width(s_wifi_stat_lbl, 304);
    lv_label_set_long_mode(s_wifi_stat_lbl, LV_LABEL_LONG_DOT);

    if (ESPCompanion_IsWifiConnected())
    {
        lv_label_set_text_fmt(s_wifi_stat_lbl, "#00FF66 Connected:# %s (%s, %ddBm)",
                              ESPCompanion_GetWifiSsid(), ESPCompanion_GetWifiIp(), (int)ESPCompanion_GetWifiRssi());
    }
    else if (ESPCompanion_GetWifiStatus() == 2)
    {
        lv_label_set_text_fmt(s_wifi_stat_lbl, "#00E5FF Connecting to %s...#", ESPCompanion_GetWifiSsid());
    }
    else if (ESPCompanion_GetWifiStatus() == -1)
    {
        lv_label_set_text_fmt(s_wifi_stat_lbl, "#FF5555 Connection failed:# %s", ESPCompanion_GetWifiSsid());
    }
    else
    {
        lv_label_set_text(s_wifi_stat_lbl, "#90A4AE Enter credentials or load from SD card:#");
    }

    /* Input: SSID */
    lv_obj_t * lbl_s = lv_label_create(g_ui_workspace);
    lv_obj_set_style_text_color(lbl_s, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_pos(lbl_s, 8, 50);
    lv_label_set_text(lbl_s, "SSID:");

    s_wifi_ssid_ta = lv_textarea_create(g_ui_workspace);
    lv_obj_set_size(s_wifi_ssid_ta, 240, 26);
    lv_obj_set_pos(s_wifi_ssid_ta, 70, 46);
    lv_textarea_set_one_line(s_wifi_ssid_ta, true);
    lv_textarea_set_max_length(s_wifi_ssid_ta, 32U);
    lv_obj_set_style_pad_all(s_wifi_ssid_ta, 4, 0);
    lv_obj_set_style_bg_color(s_wifi_ssid_ta, lv_color_hex(0x0E131D), 0);
    lv_obj_set_style_text_color(s_wifi_ssid_ta, lv_color_hex(0xE8F0FE), 0);
    UI_StyleEditorCursor(s_wifi_ssid_ta, accent_hex);

    /* Input: Password */
    lv_obj_t * lbl_p = lv_label_create(g_ui_workspace);
    lv_obj_set_style_text_color(lbl_p, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_pos(lbl_p, 8, 78);
    lv_label_set_text(lbl_p, "Pass:");

    s_wifi_pass_ta = lv_textarea_create(g_ui_workspace);
    lv_obj_set_size(s_wifi_pass_ta, 240, 26);
    lv_obj_set_pos(s_wifi_pass_ta, 70, 74);
    lv_textarea_set_one_line(s_wifi_pass_ta, true);
    lv_textarea_set_max_length(s_wifi_pass_ta, 63U);
    lv_obj_set_style_pad_all(s_wifi_pass_ta, 4, 0);
    lv_obj_set_style_bg_color(s_wifi_pass_ta, lv_color_hex(0x0E131D), 0);
    lv_obj_set_style_text_color(s_wifi_pass_ta, lv_color_hex(0xE8F0FE), 0);
    UI_StyleEditorCursor(s_wifi_pass_ta, accent_hex);

    /* Prepopulate from SD card or current connected SSID */
    char init_ssid[34] = {0};
    char init_pass[64] = {0};
    if (ESPCompanion_ReadWifiFromSD(init_ssid, sizeof(init_ssid), init_pass, sizeof(init_pass)))
    {
        lv_textarea_set_text(s_wifi_ssid_ta, init_ssid);
        lv_textarea_set_text(s_wifi_pass_ta, init_pass);
    }
    else if (ESPCompanion_GetWifiSsid()[0] != '\0' && strcmp(ESPCompanion_GetWifiSsid(), "none") != 0)
    {
        lv_textarea_set_text(s_wifi_ssid_ta, ESPCompanion_GetWifiSsid());
    }

    lv_obj_add_event_cb(s_wifi_ssid_ta, wifi_ta_focus_cb, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(s_wifi_ssid_ta, wifi_connect_btn_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(s_wifi_pass_ta, wifi_ta_focus_cb, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(s_wifi_pass_ta, wifi_connect_btn_cb, LV_EVENT_READY, NULL);

    /* Touch Keyboard (bottom) */
    s_wifi_kb = lv_keyboard_create(g_ui_workspace);
    lv_obj_set_size(s_wifi_kb, 312, 104);
    lv_obj_align(s_wifi_kb, LV_ALIGN_BOTTOM_MID, 0, -2);
    lv_keyboard_set_textarea(s_wifi_kb, s_wifi_ssid_ta);

    if (grp != NULL)
    {
        lv_group_add_obj(grp, s_wifi_ssid_ta);
        lv_group_add_obj(grp, s_wifi_pass_ta);
        lv_group_add_obj(grp, btn_back);
        lv_group_add_obj(grp, btn_sd);
        lv_group_add_obj(grp, btn_conn);
        lv_group_focus_obj(s_wifi_ssid_ta);
    }
}

void UI_Settings_BuildSettingsScreen(void)
{
    uint8_t sec_dummy = 0;
    UI_RtcGetDateTime(&edit_hours, &edit_minutes, &sec_dummy);

    /* Row 1: RTC Clock adjustment */
    lbl_time_set = lv_label_create(g_ui_workspace);
    lv_obj_set_style_text_color(lbl_time_set, lv_color_hex(0x00FF66), 0);
    lv_obj_set_pos(lbl_time_set, 12, 10);
    lv_label_set_text_fmt(lbl_time_set, "RTC: %02u:%02u", edit_hours, edit_minutes);

    Create_Setting_Btn(g_ui_workspace, 98,  6, 44, 26, "H+", 1);
    Create_Setting_Btn(g_ui_workspace, 146, 6, 44, 26, "H-", 2);
    Create_Setting_Btn(g_ui_workspace, 194, 6, 44, 26, "M+", 3);
    Create_Setting_Btn(g_ui_workspace, 242, 6, 66, 26, LV_SYMBOL_OK " Set", 5);

    /* Row 2: Sound settings + Stick Deadzone */
    lv_group_t * grp = lv_group_get_default();
    lv_obj_t * btn_snd = Create_Setting_Btn(g_ui_workspace, 12, 36, 128, 28, "", 11);
    lv_label_set_text_fmt(lv_obj_get_child(btn_snd, 0), LV_SYMBOL_AUDIO " Sound %u%%",
                          (unsigned int)AudioSvc_GetVolume());

    lv_obj_t * btn_dz = Create_Setting_Btn(g_ui_workspace, 146, 36, 162, 28, "", 6);
    lbl_dz_val = lv_obj_get_child(btn_dz, 0);
    lv_label_set_text_fmt(lbl_dz_val, "Stick DZ: %u", (unsigned int)USBHostManager_GetStickDeadzone());

    /* Row 3: Theme selector + Idle Screensaver timeout */
    lv_obj_t * btn_thm = Create_Setting_Btn(g_ui_workspace, 12, 68, 145, 28, "", 7);
    lbl_thm_val = lv_obj_get_child(btn_thm, 0);
    lv_label_set_text_fmt(lbl_thm_val, "Theme: %s", g_ui_themes[g_ui_theme_id % UI_THEME_COUNT].name);

    lv_obj_t * btn_idle = Create_Setting_Btn(g_ui_workspace, 163, 68, 145, 28, "", 10);
    s_lbl_idle_val = lv_obj_get_child(btn_idle, 0);
    lv_label_set_text_fmt(s_lbl_idle_val, "Idle: %s", g_ui_ss_labels[g_ui_ss_timeout_idx % UI_SS_TIMEOUT_COUNT]);

    /* Row 4: Wi-Fi Setup / Network Connection */
    lv_obj_t * btn_wifi = Create_Setting_Btn(g_ui_workspace, 12, 100, 296, 28, "", 9);
    lv_obj_t * lbl_wf = lv_obj_get_child(btn_wifi, 0);
    if (ESPCompanion_IsWifiConnected())
    {
        lv_obj_set_style_bg_color(btn_wifi, lv_color_hex(0x004D40), 0);
        lv_label_set_text_fmt(lbl_wf, LV_SYMBOL_WIFI " Wi-Fi: %s (%s)",
                              ESPCompanion_GetWifiSsid(), ESPCompanion_GetWifiIp());
    }
    else if (ESPCompanion_IsConnected())
    {
        lv_obj_set_style_bg_color(btn_wifi, lv_color_hex(0x37474F), 0);
        lv_label_set_text(lbl_wf, LV_SYMBOL_WIFI " Wi-Fi: Setup / Connect...");
    }
    else
    {
        lv_obj_set_style_bg_color(btn_wifi, lv_color_hex(0x263238), 0);
        lv_label_set_text(lbl_wf, LV_SYMBOL_WIFI " Wi-Fi: Module Offline (Setup)");
    }

    /* Row 5: 4-Point XPT2046 Touchscreen Calibration */
    uint16_t min_x = 0U, max_x = 0U, min_y = 0U, max_y = 0U;
    XPT2046_TouchGetCalibration(&min_x, &max_x, &min_y, &max_y);
    lv_obj_t * btn_cal = Create_Setting_Btn(g_ui_workspace, 12, 132, 296, 28, "", 8);
    lv_obj_set_style_bg_color(btn_cal, lv_color_hex(0x00695C), 0);
    lv_label_set_text_fmt(lv_obj_get_child(btn_cal, 0),
                          LV_SYMBOL_PLUS " Calibrate Touch [%u..%u]",
                          (unsigned int)min_x, (unsigned int)max_x);

    /* Row 6: Back to Home button */
    lv_obj_t * btn_back = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_back, 136, 28);
    lv_obj_align(btn_back, LV_ALIGN_BOTTOM_MID, 0, -4);
    lv_obj_t * lbl_b = lv_label_create(btn_back);
    lv_label_set_text(lbl_b, LV_SYMBOL_HOME " Home");
    lv_obj_center(lbl_b);
    lv_obj_add_event_cb(btn_back, UI_BtnBackHomeCb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_back, UI_GlobalKeyEventCb, LV_EVENT_KEY, NULL);

    if (grp != NULL) lv_group_add_obj(grp, btn_back);
}

/* ==========================================================================
 * 6. System Info Screen (Hardware & Memory Status)
 * ========================================================================== */

static void btn_sram_test_cb(lv_event_t * e)
{
    (void)e;
    bool ok = POST_RunSRAMFullTest(HAL_GetTick() ^ 0xA55AA55AU);
    const POST_Report_t *rep = POST_GetReport();
    printf("[DIAG] SRAM Full Test #%lu: %s (Data:%s Addr:%s PRBS:%s, %lu ms, errs=%lu)\r\n",
           (unsigned long)rep->sram_stress_runs,
           ok ? "PASS" : "FAIL",
           rep->sram_data_bus_ok ? "OK" : "ERR",
           rep->sram_addr_bus_ok ? "OK" : "ERR",
           rep->sram_prbs_ok     ? "OK" : "ERR",
           (unsigned long)rep->sram_test_ms,
           (unsigned long)rep->sram_stress_errs);
    if (ok)
    {
        Beeper_Beep(15);
    }
    else
    {
        Beeper_ErrorAlert();
    }
    g_ui_pending_screen = (int8_t)UI_SCREEN_SYSINFO;
}

static void btn_temp_read_cb(lv_event_t * e)
{
    (void)e;
    (void)TempSensor_ReadMcuDeciC();
    int32_t ext_dc = 0;
    if (TempSensor_ReadExtDeciC(&ext_dc))
    {
        Beeper_Beep(15);
    }
    else
    {
        Beeper_Click();
    }
    g_ui_pending_screen = (int8_t)UI_SCREEN_SYSINFO;
}

void UI_Settings_BuildSysInfoScreen(void)
{
    const POST_Report_t *rep = POST_GetReport();
    uint32_t total_mb = 0, free_mb = 0;
    (void)SDCard_GetFreeSpace(&total_mb, &free_mb);

    /* Get CPU Load and Heap status */
    uint32_t free_heap = xPortGetFreeHeapSize();
    uint32_t cpu_load = 0;

#if (configGENERATE_RUN_TIME_STATS == 1)
    static TaskStatus_t *pxTaskStatusArray = NULL;
    static uint32_t ulLastTotalRunTime = 0;
    static uint32_t ulLastIdleRunTime = 0;

    UBaseType_t uxArraySize = uxTaskGetNumberOfTasks();
    pxTaskStatusArray = pvPortMalloc(uxArraySize * sizeof(TaskStatus_t));

    if (pxTaskStatusArray != NULL)
    {
        uint32_t ulTotalRunTime;
        uxArraySize = uxTaskGetSystemState(pxTaskStatusArray, uxArraySize, &ulTotalRunTime);

        if (ulTotalRunTime > 0)
        {
            uint32_t ulIdleRunTime = 0;
            for (UBaseType_t x = 0; x < uxArraySize; x++)
            {
                if (strcmp(pxTaskStatusArray[x].pcTaskName, "IDLE") == 0)
                {
                    ulIdleRunTime = pxTaskStatusArray[x].ulRunTimeCounter;
                    break;
                }
            }

            /* Calculate delta-based (instant) CPU load */
            if (ulTotalRunTime != ulLastTotalRunTime)
            {
                uint32_t deltaTotal = ulTotalRunTime - ulLastTotalRunTime;
                uint32_t deltaIdle = ulIdleRunTime - ulLastIdleRunTime;
                cpu_load = 100 - (deltaIdle * 100 / deltaTotal);
            }

            ulLastTotalRunTime = ulTotalRunTime;
            ulLastIdleRunTime = ulIdleRunTime;
        }
        vPortFree(pxTaskStatusArray);
    }
#endif

    lv_obj_t * panel = lv_obj_create(g_ui_workspace);

    lv_obj_set_size(panel, 296, 158);
    lv_obj_align(panel, LV_ALIGN_TOP_MID, 0, 4);
    lv_obj_set_style_bg_color(panel, lv_color_hex(0x101520), 0);
    lv_obj_set_style_pad_all(panel, 8, 0);

    lv_obj_t * info_lbl = lv_label_create(panel);
    lv_obj_set_style_text_color(info_lbl, lv_color_hex(0xE0E0E0), 0);

    int32_t mcu_dc   = TempSensor_ReadMcuDeciC();
    bool    ext_ok   = false;
    int32_t ext_dc   = TempSensor_GetCachedExtDeciC(&ext_ok);
    char    ext_str[24];
    if (ext_ok)
    {
        int32_t mag = (ext_dc >= 0) ? ext_dc : -ext_dc;
        snprintf(ext_str, sizeof(ext_str), "%s%ld.%ld C",
                 (ext_dc < 0) ? "-" : "", (long)(mag / 10), (long)(mag % 10));
    }
    else
    {
        snprintf(ext_str, sizeof(ext_str), "N/A");
    }

    char esp_status[40];
    if (!ESPCompanion_IsConnected())
    {
        snprintf(esp_status, sizeof(esp_status), "OFFLINE");
    }
    else if (ESPCompanion_IsWifiConnected())
    {
        snprintf(esp_status, sizeof(esp_status), "WiFi: %s (%s)", ESPCompanion_GetWifiSsid(), ESPCompanion_GetWifiIp());
    }
    else if (ESPCompanion_GetWifiStatus() == 2)
    {
        snprintf(esp_status, sizeof(esp_status), "Connecting: %s", ESPCompanion_GetWifiSsid());
    }
    else
    {
        snprintf(esp_status, sizeof(esp_status), "ONLINE (No Wi-Fi)");
    }

    FlashFS_Stats_t fls;
    char lfs_str[32];
    if (FlashFS_GetStats(&fls))
    {
        snprintf(lfs_str, sizeof(lfs_str), "%lu/%lu KB free",
                 (unsigned long)fls.free_kb, (unsigned long)fls.total_kb);
    }
    else
    {
        snprintf(lfs_str, sizeof(lfs_str), "N/A");
    }

    if (rep->sram_ok)
    {
        lv_label_set_text_fmt(info_lbl,
            "OS FW v%s | SDK API v%u (168 MHz)\n"
            "CPU: %lu%% | Heap: %lu KB | CCM: %s\n"
            "Temp MCU: %ld.%ld C | DS18B20: %s\n"
            "SRAM: %lu KB | SD: %lu/%lu MB\n"
            "ESP32-C6: %s\n"
            "W25Q: 0x%06X | Stress: %lu/%lu\n"
            "FlashFS (15 MB): %s",
            CONSOLE_FW_VERSION_STR, (unsigned int)SDK_API_VERSION,
            (unsigned long)cpu_load, (unsigned long)(free_heap / 1024),
            rep->ccmram_ok ? "OK" : "ERR",
            (long)(mcu_dc / 10), (long)((mcu_dc >= 0 ? mcu_dc : -mcu_dc) % 10), ext_str,
            (unsigned long)rep->sram_size_kb, (unsigned long)free_mb, (unsigned long)total_mb,
            esp_status,
            (unsigned int)rep->flash_id, (unsigned long)rep->sram_stress_runs, (unsigned long)rep->sram_stress_errs,
            lfs_str);
    }
    else
    {
        lv_label_set_text_fmt(info_lbl,
            "OS FW v%s | SDK API v%u (168 MHz)\n"
            "CPU: %lu%% | Heap: %lu KB | MCU: %ld.%ld C\n"
            "SRAM ERR @0x%08lX [D:%s A:%s P:%s]\n"
            "Exp: 0x%08lX Got: 0x%08lX (%lu errs)\n"
            "SPI Flash W25Q: ID 0x%06X\n"
            "SD Card: %lu MB Free / %lu MB",
            CONSOLE_FW_VERSION_STR, (unsigned int)SDK_API_VERSION,
            (unsigned long)cpu_load, (unsigned long)(free_heap / 1024),
            (long)(mcu_dc / 10), (long)((mcu_dc >= 0 ? mcu_dc : -mcu_dc) % 10),
            (unsigned long)rep->sram_fail_addr,
            rep->sram_data_bus_ok ? "OK" : "ER",
            rep->sram_addr_bus_ok ? "OK" : "ER",
            rep->sram_prbs_ok     ? "OK" : "ER",
            (unsigned long)rep->sram_fail_exp, (unsigned long)rep->sram_fail_got,
            (unsigned long)rep->sram_stress_errs,
            (unsigned int)rep->flash_id,
            (unsigned long)free_mb, (unsigned long)total_mb);
    }

    lv_obj_t * btn_test = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_test, 94, 34);
    lv_obj_align(btn_test, LV_ALIGN_BOTTOM_LEFT, 12, -8);
    lv_obj_set_style_bg_color(btn_test, lv_color_hex(0x00695C), 0);
    lv_obj_t * lbl_t = lv_label_create(btn_test);
    lv_label_set_text(lbl_t, LV_SYMBOL_REFRESH " SRAM");
    lv_obj_center(lbl_t);
    lv_obj_add_event_cb(btn_test, btn_sram_test_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_test, UI_GlobalKeyEventCb, LV_EVENT_KEY, NULL);

    lv_obj_t * btn_temp = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_temp, 94, 34);
    lv_obj_align(btn_temp, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_obj_set_style_bg_color(btn_temp, lv_color_hex(0x0277BD), 0);
    lv_obj_t * lbl_tp = lv_label_create(btn_temp);
    lv_label_set_text(lbl_tp, LV_SYMBOL_REFRESH " Temp");
    lv_obj_center(lbl_tp);
    lv_obj_add_event_cb(btn_temp, btn_temp_read_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_temp, UI_GlobalKeyEventCb, LV_EVENT_KEY, NULL);

    lv_obj_t * btn_back = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_back, 94, 34);
    lv_obj_align(btn_back, LV_ALIGN_BOTTOM_RIGHT, -12, -8);
    lv_obj_t * lbl_b = lv_label_create(btn_back);
    lv_label_set_text(lbl_b, LV_SYMBOL_HOME " Home");
    lv_obj_center(lbl_b);
    lv_obj_add_event_cb(btn_back, UI_BtnBackHomeCb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_back, UI_GlobalKeyEventCb, LV_EVENT_KEY, NULL);

    lv_group_t * grp = lv_group_get_default();
    if (grp != NULL)
    {
        lv_group_add_obj(grp, btn_test);
        lv_group_add_obj(grp, btn_temp);
        lv_group_add_obj(grp, btn_back);
    }
}
