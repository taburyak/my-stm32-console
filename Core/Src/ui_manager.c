#include "ui_internal.h"
#include "AT24Cxx.h"
#include "XPT2046_touch.h"
#include "app_loader.h"
#include "audio_player.h"
#include "audio_service.h"
#include "beeper.h"
#include "ccmram.h"
#include "esp_companion.h"
#include "fatfs.h"
#include "flash_fs.h"
#include "memory_map.h"
#include "sdcard_fatfs.h"
#include "temp_sensor.h"
#include "usb_host_manager.h"
#include "vs1053.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern RTC_HandleTypeDef hrtc;

/* EEPROM Settings Magic & Address (0x00..0x7F reserved for OS; 0x80..0xFF for SDK apps) */
#define EEPROM_CFG_ADDR     BOARD_EEPROM_OS_CFG_ADDR
#define EEPROM_CFG_MAGIC_V1 0xA5U
#define EEPROM_CFG_MAGIC_V2 0xA6U
#define EEPROM_CFG_MAGIC_V3 0xA7U
#define WALLPAPER_CFG_PATH  BOARD_SD_WALLPAPER_CFG

typedef struct {
    uint8_t  magic;           /* EEPROM_CFG_MAGIC_V3 */
    uint8_t  sound_muted;     /* 0 = sound on, 1 = muted */
    uint8_t  theme_id;        /* 0..3 UI color theme */
    uint8_t  stick_deadzone;  /* Analog stick deadzone (0..48, default 8) */
    uint16_t touch_min_x;     /* XPT2046 raw calibration bounds */
    uint16_t touch_max_x;
    uint16_t touch_min_y;
    uint16_t touch_max_y;
    uint8_t  screensaver_idx; /* 0=Off, 1=1m, 2=3m, 3=5m, 4=10m */
    uint8_t  reserved;
} System_Config_t;

const UI_Theme_t g_ui_themes[UI_THEME_COUNT] = {
    { "Cyber Blue",  0x1B2234U, 0x12161FU, 0x00E5FFU },
    { "Emerald",     0x0E241BU, 0x081510U, 0x00FF66U },
    { "Retro Amber", 0x261B0EU, 0x160F07U, 0xFFAE00U },
    { "Synthwave",   0x231432U, 0x130A1CU, 0xFF40FFU }
};

static const uint32_t     s_ss_timeouts_ms[UI_SS_TIMEOUT_COUNT] = { 0UL, 60000UL, 180000UL, 300000UL, 600000UL };
const char * const        g_ui_ss_labels[UI_SS_TIMEOUT_COUNT]   = { "Off", "1m", "3m", "5m", "10m" };

/* ==========================================================================
 * Shared UI State & Core Widgets
 * ========================================================================== */

UI_Screen_t g_ui_current_screen  = UI_SCREEN_HOME;
int8_t      g_ui_pending_screen  = -1; /* Deferred screen switch to avoid LVGL use-after-free */
uint8_t     g_ui_home_active_col = 0U;
uint8_t     g_ui_theme_id        = 0U;
uint8_t     g_ui_ss_timeout_idx  = 1U; /* Default: 1m */
UI_Screen_t g_ui_sound_return    = UI_SCREEN_SETTINGS;

/* Top Status Bar & Main Workspace Container */
static lv_obj_t *status_bar       = NULL;
lv_obj_t        *g_ui_screen_title = NULL;
static lv_obj_t *lbl_status_icons = NULL;
static lv_obj_t *lbl_clock        = NULL;
lv_obj_t        *g_ui_workspace   = NULL;

/* Home Tileview & Screensaver widgets */
static lv_obj_t *s_home_tv         = NULL;
static lv_obj_t *s_home_tile0      = NULL;
static lv_obj_t *s_home_tile1      = NULL;
static lv_obj_t *s_home_tile2      = NULL;
static lv_obj_t *s_home_tile3      = NULL;
static lv_obj_t *s_home_p0_btns[5] = {NULL};
static lv_obj_t *s_home_p1_btns[6] = {NULL};
static lv_obj_t *s_home_p2_btns[6] = {NULL};
static lv_obj_t *s_home_p3_btns[5] = {NULL};
static uint32_t  s_home_media_seq  = 0U;
static uint32_t  s_last_wth_tick   = 0U;
static uint32_t  s_last_spd_tick   = 0U;
static int8_t    s_last_esp_state  = -2;

static UI_Screen_t s_pre_screensaver_screen = UI_SCREEN_HOME;
static uint32_t    s_ss_entered_tick        = 0U;
static uint32_t    s_ss_last_temp_tick      = 0U;
static lv_obj_t   *s_ss_lbl_clock           = NULL;
static lv_obj_t   *s_ss_lbl_date            = NULL;
static lv_obj_t   *s_ss_lbl_temps           = NULL;
static lv_obj_t   *s_ss_lbl_music           = NULL;

CCMRAM_BUF char g_ui_wallpaper_path[STORAGE_MAX_PATH_LEN];

static const char *Home_PageTitle(uint8_t col);
static void        Build_Home_Screen(void);
static void        Build_Screensaver_Screen(void);
static void        Screensaver_UpdateMusic(void);

void UI_ApplyCurrentTheme(void)
{
    const UI_Theme_t *t = &g_ui_themes[g_ui_theme_id % UI_THEME_COUNT];
    if (status_bar != NULL)
    {
        lv_obj_set_style_bg_color(status_bar, lv_color_hex(t->bar_bg), 0);
    }
    if (g_ui_screen_title != NULL)
    {
        lv_obj_set_style_text_color(g_ui_screen_title, lv_color_hex(t->title_col), 0);
    }
    if (g_ui_workspace != NULL)
    {
        lv_obj_set_style_bg_color(g_ui_workspace, lv_color_hex(t->ws_bg), 0);
    }
}

static void Settings_LoadFromEEPROM(void)
{
    System_Config_t cfg = {0};
    if (AT24Cxx_Read(EEPROM_CFG_ADDR, &cfg, sizeof(cfg)) == HAL_OK)
    {
        if (cfg.magic == EEPROM_CFG_MAGIC_V3 || cfg.magic == EEPROM_CFG_MAGIC_V2)
        {
            Beeper_SetMuted(cfg.sound_muted != 0U);
            g_ui_theme_id = (cfg.theme_id < UI_THEME_COUNT) ? cfg.theme_id : 0U;
            USBHostManager_SetStickDeadzone((cfg.stick_deadzone <= 48U) ? cfg.stick_deadzone : 8U);
            XPT2046_TouchSetCalibration(cfg.touch_min_x, cfg.touch_max_x, cfg.touch_min_y, cfg.touch_max_y);
            if (cfg.magic == EEPROM_CFG_MAGIC_V3 && cfg.screensaver_idx < UI_SS_TIMEOUT_COUNT)
            {
                g_ui_ss_timeout_idx = cfg.screensaver_idx;
            }
            printf("[CFG] Loaded EEPROM v%u: muted=%u theme=%u dz=%u ss=%u touch=[%u..%u, %u..%u]\r\n",
                   (cfg.magic == EEPROM_CFG_MAGIC_V3) ? 3U : 2U,
                   cfg.sound_muted, g_ui_theme_id, cfg.stick_deadzone, g_ui_ss_timeout_idx,
                   cfg.touch_min_x, cfg.touch_max_x, cfg.touch_min_y, cfg.touch_max_y);
        }
        else if (cfg.magic == EEPROM_CFG_MAGIC_V1)
        {
            Beeper_SetMuted(cfg.sound_muted != 0U);
        }
    }
}

void UI_SettingsSaveToEEPROM(void)
{
    uint16_t min_x = 0U, max_x = 0U, min_y = 0U, max_y = 0U;
    XPT2046_TouchGetCalibration(&min_x, &max_x, &min_y, &max_y);

    System_Config_t cfg = {
        .magic           = EEPROM_CFG_MAGIC_V3,
        .sound_muted     = Beeper_IsMuted() ? 1U : 0U,
        .theme_id        = g_ui_theme_id,
        .stick_deadzone  = USBHostManager_GetStickDeadzone(),
        .touch_min_x     = min_x,
        .touch_max_x     = max_x,
        .touch_min_y     = min_y,
        .touch_max_y     = max_y,
        .screensaver_idx = g_ui_ss_timeout_idx,
        .reserved        = 0U
    };
    (void)AT24Cxx_Write(EEPROM_CFG_ADDR, &cfg, sizeof(cfg));
}

uint8_t UIManager_GetThemeId(void)
{
    return g_ui_theme_id;
}

void UIManager_SetHomePage(uint8_t col)
{
    g_ui_home_active_col = (col < 4U) ? col : 0U;
}

void UIManager_SetThemeId(uint8_t id)
{
    if (id < UI_THEME_COUNT && id != g_ui_theme_id)
    {
        g_ui_theme_id = id;
        UI_ApplyCurrentTheme();
        UI_SettingsSaveToEEPROM();
        UI_Settings_OnThemeChanged();
    }
}

/* ==========================================================================
 * Universal 16/24/32-bit BMP Loader into External SRAM (nearest-neighbour downscale)
 * ========================================================================== */

static lv_img_dsc_t s_custom_bmp_dsc;
FIL          g_ui_fil;
FIL          g_ui_fil_dst;
FILINFO      g_ui_fno;
#define s_bmp_line_buf ((uint8_t *)MM_EXT_BMP_LINE_BUF)

/* dst_fb must hold max_w * max_h RGB565 pixels */
bool UI_LoadBmpToBuffer(const char *fatfs_path, uint16_t *dst_fb, int32_t max_w, int32_t max_h,
                               lv_img_dsc_t *out_dsc)
{
    UINT br = 0;
    uint8_t hdr[54];

    if (f_open(&g_ui_fil, fatfs_path, FA_READ) != FR_OK)
    {
        printf("[IMG] Cannot open file: %s\r\n", fatfs_path);
        return false;
    }

    if (f_read(&g_ui_fil, hdr, 54, &br) != FR_OK || br < 54 || hdr[0] != 'B' || hdr[1] != 'M')
    {
        printf("[IMG] Invalid BMP header: %s\r\n", fatfs_path);
        f_close(&g_ui_fil);
        return false;
    }

    uint32_t data_offset = (uint32_t)hdr[10] | ((uint32_t)hdr[11] << 8) | ((uint32_t)hdr[12] << 16) | ((uint32_t)hdr[13] << 24);
    int32_t  src_w       = (int32_t)((uint32_t)hdr[18] | ((uint32_t)hdr[19] << 8) | ((uint32_t)hdr[20] << 16) | ((uint32_t)hdr[21] << 24));
    int32_t  src_h       = (int32_t)((uint32_t)hdr[22] | ((uint32_t)hdr[23] << 8) | ((uint32_t)hdr[24] << 16) | ((uint32_t)hdr[25] << 24));
    uint16_t bpp         = (uint16_t)((uint16_t)hdr[28] | ((uint16_t)hdr[29] << 8));

    bool top_down = false;
    if (src_h < 0)
    {
        src_h    = -src_h;
        top_down = true;
    }

    if (src_w <= 0 || src_w > 1440 || src_h <= 0 || src_h > 1080 || (bpp != 24 && bpp != 16 && bpp != 32))
    {
        f_close(&g_ui_fil);
        return false;
    }

    int32_t dst_w = (src_w > max_w) ? max_w : src_w;
    int32_t dst_h = (src_h > max_h) ? max_h : src_h;

    uint32_t row_bytes = ((uint32_t)src_w * (bpp / 8U) + 3U) & ~3U;

    for (int32_t dy = 0; dy < dst_h; dy++)
    {
        int32_t sy = (dy * src_h) / dst_h;
        int32_t file_row = top_down ? sy : (src_h - 1 - sy);
        uint32_t file_pos = data_offset + (uint32_t)file_row * row_bytes;

        if (f_lseek(&g_ui_fil, file_pos) != FR_OK) break;
        if (f_read(&g_ui_fil, s_bmp_line_buf, row_bytes, &br) != FR_OK) break;

        uint16_t *dst_row = &dst_fb[dy * dst_w];

        if (bpp == 24 || bpp == 32)
        {
            uint8_t step = bpp / 8U;
            for (int32_t dx = 0; dx < dst_w; dx++)
            {
                int32_t sx = (dx * src_w) / dst_w;
                uint8_t b = s_bmp_line_buf[sx * step + 0];
                uint8_t g = s_bmp_line_buf[sx * step + 1];
                uint8_t r = s_bmp_line_buf[sx * step + 2];

                lv_color_t c = lv_color_make(r, g, b);
                dst_row[dx] = c.full;
            }
        }
        else if (bpp == 16)
        {
            uint16_t *src16 = (uint16_t *)s_bmp_line_buf;
            for (int32_t dx = 0; dx < dst_w; dx++)
            {
                int32_t sx = (dx * src_w) / dst_w;
                dst_row[dx] = src16[sx];
            }
        }
    }

    f_close(&g_ui_fil);

    memset(out_dsc, 0, sizeof(lv_img_dsc_t));
    out_dsc->header.always_zero = 0;
    out_dsc->header.w           = (uint32_t)dst_w;
    out_dsc->header.h           = (uint32_t)dst_h;
    out_dsc->header.cf          = LV_IMG_CF_TRUE_COLOR;
    out_dsc->data_size          = (uint32_t)(dst_w * dst_h * 2);
    out_dsc->data               = (const uint8_t *)dst_fb;

    return true;
}

bool UI_LoadBmpFromFlashToBuffer(const char *flash_path, uint16_t *dst_fb, int32_t max_w, int32_t max_h,
                                 lv_img_dsc_t *out_dsc)
{
    if (flash_path == NULL || dst_fb == NULL || out_dsc == NULL ||
        !FlashFS_IsMounted() || AppLoader_IsRunning())
    {
        return false;
    }

    uint32_t fsize  = 0UL;
    bool     is_dir = false;
    if (!FlashFS_Stat(flash_path, &fsize, &is_dir) || is_dir || fsize < 54UL || fsize > 65536UL)
    {
        return false;
    }

    /* Menu-only temporary decode buffer in unused App External SRAM (512 KB, cleared on app launch) */
    uint8_t *bmp = (uint8_t *)MM_EXT_APP_BASE;
    if (FlashFS_ReadFile(flash_path, bmp, fsize) != (int32_t)fsize)
    {
        return false;
    }
    if (bmp[0] != 'B' || bmp[1] != 'M')
    {
        return false;
    }

    uint32_t data_offset = (uint32_t)bmp[10] | ((uint32_t)bmp[11] << 8) |
                           ((uint32_t)bmp[12] << 16) | ((uint32_t)bmp[13] << 24);
    int32_t  src_w       = (int32_t)((uint32_t)bmp[18] | ((uint32_t)bmp[19] << 8) |
                                     ((uint32_t)bmp[20] << 16) | ((uint32_t)bmp[21] << 24));
    int32_t  src_h       = (int32_t)((uint32_t)bmp[22] | ((uint32_t)bmp[23] << 8) |
                                     ((uint32_t)bmp[24] << 16) | ((uint32_t)bmp[25] << 24));
    uint16_t bpp         = (uint16_t)((uint16_t)bmp[28] | ((uint16_t)bmp[29] << 8));

    bool top_down = false;
    if (src_h < 0)
    {
        src_h    = -src_h;
        top_down = true;
    }

    if (src_w <= 0 || src_w > 320 || src_h <= 0 || src_h > 240 || (bpp != 24U && bpp != 16U && bpp != 32U))
    {
        return false;
    }

    uint32_t row_bytes = ((uint32_t)src_w * (bpp / 8U) + 3U) & ~3U;
    if (data_offset + (uint32_t)src_h * row_bytes > fsize)
    {
        return false;
    }

    int32_t dst_w = (src_w > max_w) ? max_w : src_w;
    int32_t dst_h = (src_h > max_h) ? max_h : src_h;

    for (int32_t dy = 0; dy < dst_h; dy++)
    {
        int32_t        sy       = (dy * src_h) / dst_h;
        int32_t        file_row = top_down ? sy : (src_h - 1 - sy);
        const uint8_t *src_row  = &bmp[data_offset + (uint32_t)file_row * row_bytes];
        uint16_t      *dst_row  = &dst_fb[dy * dst_w];

        if (bpp == 24U || bpp == 32U)
        {
            uint8_t step = (uint8_t)(bpp / 8U);
            for (int32_t dx = 0; dx < dst_w; dx++)
            {
                int32_t    sx = (dx * src_w) / dst_w;
                lv_color_t c  = lv_color_make(src_row[sx * step + 2], src_row[sx * step + 1], src_row[sx * step + 0]);
                dst_row[dx]   = c.full;
            }
        }
        else if (bpp == 16U)
        {
            const uint16_t *src16 = (const uint16_t *)src_row;
            for (int32_t dx = 0; dx < dst_w; dx++)
            {
                int32_t sx  = (dx * src_w) / dst_w;
                dst_row[dx] = src16[sx];
            }
        }
    }

    memset(out_dsc, 0, sizeof(lv_img_dsc_t));
    out_dsc->header.always_zero = 0;
    out_dsc->header.w           = (uint32_t)dst_w;
    out_dsc->header.h           = (uint32_t)dst_h;
    out_dsc->header.cf          = LV_IMG_CF_TRUE_COLOR;
    out_dsc->data_size          = (uint32_t)(dst_w * dst_h * 2);
    out_dsc->data               = (const uint8_t *)dst_fb;
    return true;
}

bool UI_EndsWithIgnoreCase(const char *str, const char *suffix)
{
    size_t str_len = strlen(str);
    size_t suf_len = strlen(suffix);
    if (suf_len > str_len) return false;

    const char *p = str + (str_len - suf_len);
    for (size_t i = 0; i < suf_len; i++)
    {
        char c1 = p[i];
        char c2 = suffix[i];
        if (c1 >= 'A' && c1 <= 'Z') c1 += 32;
        if (c2 >= 'A' && c2 <= 'Z') c2 += 32;
        if (c1 != c2) return false;
    }
    return true;
}

bool UI_SetImageFromSD(lv_obj_t *img_obj, const char *fatfs_path)
{
    const char *clean_path = (fatfs_path[0] == '/') ? (fatfs_path + 1) : fatfs_path;

    if (UI_EndsWithIgnoreCase(clean_path, ".bmp"))
    {
        if (UI_LoadBmpToBuffer(clean_path, (uint16_t *)MM_EXT_IMAGE_BUF, 320, 216, &s_custom_bmp_dsc))
        {
            lv_img_set_src(img_obj, &s_custom_bmp_dsc);
            return true;
        }
        return false;
    }

    static char lv_path[STORAGE_MAX_PATH_LEN + 4U];
    snprintf(lv_path, sizeof(lv_path), "S:/%s", clean_path);

    lv_img_header_t header;
    if (lv_img_decoder_get_info(lv_path, &header) != LV_RES_OK)
    {
        return false;
    }

    lv_img_set_src(img_obj, lv_path);
    return true;
}

static void Wallpaper_LoadConfig(void)
{
    UINT br = 0;
    char buf[STORAGE_MAX_PATH_LEN];

    g_ui_wallpaper_path[0] = '\0';
    if (f_open(&g_ui_fil, WALLPAPER_CFG_PATH, FA_READ) != FR_OK)
    {
        return;
    }
    if (f_read(&g_ui_fil, buf, sizeof(buf) - 1U, &br) != FR_OK)
    {
        br = 0;
    }
    f_close(&g_ui_fil);

    buf[br] = '\0';
    while (br > 0U && (buf[br - 1U] == '\r' || buf[br - 1U] == '\n' ||
                       buf[br - 1U] == ' '))
    {
        buf[--br] = '\0';
    }
    memcpy(g_ui_wallpaper_path, buf, br + 1U);
}

bool UI_WallpaperSaveConfig(const char *path)
{
    UINT bw = 0;
    char buf[STORAGE_MAX_PATH_LEN];
    strncpy(buf, path, sizeof(buf) - 1U);
    buf[sizeof(buf) - 1U] = '\0';
    UINT len = (UINT)strlen(buf);

    if (f_open(&g_ui_fil, WALLPAPER_CFG_PATH, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
    {
        return false;
    }
    FRESULT res = f_write(&g_ui_fil, buf, len, &bw);
    f_close(&g_ui_fil);
    return (res == FR_OK && bw == len);
}

/* ==========================================================================
 * Helper: Read & Write Hardware RTC
 * ========================================================================== */

void UI_RtcGetDateTime(uint8_t *hours, uint8_t *minutes, uint8_t *seconds)
{
    RTC_TimeTypeDef sTime = {0};
    RTC_DateTypeDef sDate = {0};

    if (HAL_RTC_GetTime(&hrtc, &sTime, RTC_FORMAT_BIN) == HAL_OK)
    {
        (void)HAL_RTC_GetDate(&hrtc, &sDate, RTC_FORMAT_BIN);
        if (hours)   *hours   = sTime.Hours;
        if (minutes) *minutes = sTime.Minutes;
        if (seconds) *seconds = sTime.Seconds;
    }
}

void UI_RtcGetCalendarDate(uint16_t *year, uint8_t *month, uint8_t *day, uint8_t *weekday)
{
    RTC_TimeTypeDef sTime = {0};
    RTC_DateTypeDef sDate = {0};

    (void)HAL_RTC_GetTime(&hrtc, &sTime, RTC_FORMAT_BIN);
    if (HAL_RTC_GetDate(&hrtc, &sDate, RTC_FORMAT_BIN) == HAL_OK)
    {
        uint16_t y = (uint16_t)(2000U + sDate.Year);
        if (y < 2024U) y = 2026U;
        if (year)    *year    = y;
        if (month)   *month   = (sDate.Month >= 1U && sDate.Month <= 12U) ? sDate.Month : 11U;
        if (day)     *day     = (sDate.Date  >= 1U && sDate.Date  <= 31U) ? sDate.Date  : 1U;
        if (weekday) *weekday = (sDate.WeekDay >= 1U && sDate.WeekDay <= 7U) ? sDate.WeekDay : 1U;
    }
}

void UI_RtcSetTimeManual(uint8_t hours, uint8_t minutes)
{
    RTC_TimeTypeDef sTime = {0};
    sTime.Hours          = hours % 24U;
    sTime.Minutes        = minutes % 60U;
    sTime.Seconds        = 0U;
    sTime.DayLightSaving = RTC_DAYLIGHTSAVING_NONE;
    sTime.StoreOperation = RTC_STOREOPERATION_RESET;

    HAL_PWR_EnableBkUpAccess();
    (void)HAL_RTC_SetTime(&hrtc, &sTime, RTC_FORMAT_BIN);
    HAL_RTCEx_BKUPWrite(&hrtc, RTC_BKP_DR0, 0x32F4U);
}

void UIManager_SetDateTime(uint16_t year, uint8_t month, uint8_t date, uint8_t weekday,
                           uint8_t hours, uint8_t minutes, uint8_t seconds)
{
    RTC_TimeTypeDef sTime = {0};
    sTime.Hours          = hours % 24U;
    sTime.Minutes        = minutes % 60U;
    sTime.Seconds        = seconds % 60U;
    sTime.DayLightSaving = RTC_DAYLIGHTSAVING_NONE;
    sTime.StoreOperation = RTC_STOREOPERATION_RESET;

    RTC_DateTypeDef sDate = {0};
    sDate.Year           = (year >= 2000U) ? (uint8_t)(year - 2000U) : (uint8_t)(year % 100U);
    sDate.Month          = (month >= 1U && month <= 12U) ? month : RTC_MONTH_JANUARY;
    sDate.Date           = (date >= 1U && date <= 31U) ? date : 1U;
    sDate.WeekDay        = (weekday >= 1U && weekday <= 7U) ? weekday : RTC_WEEKDAY_MONDAY;

    HAL_PWR_EnableBkUpAccess();
    (void)HAL_RTC_SetTime(&hrtc, &sTime, RTC_FORMAT_BIN);
    (void)HAL_RTC_SetDate(&hrtc, &sDate, RTC_FORMAT_BIN);
    HAL_RTCEx_BKUPWrite(&hrtc, RTC_BKP_DR0, 0x32F4U);
}

void UIManager_OpenWifiSetup(void)
{
    g_ui_pending_screen = (int8_t)UI_SCREEN_WIFI;
}

bool UIManager_SetWallpaperPath(const char *rel_path)
{
    if (rel_path == NULL || rel_path[0] == '\0')
    {
        return false;
    }
    const char *clean = (rel_path[0] == '/') ? (rel_path + 1) : rel_path;
    if (!UI_WallpaperSaveConfig(clean))
    {
        return false;
    }
    strncpy(g_ui_wallpaper_path, clean, sizeof(g_ui_wallpaper_path) - 1U);
    g_ui_wallpaper_path[sizeof(g_ui_wallpaper_path) - 1U] = '\0';
    if (g_ui_current_screen == UI_SCREEN_HOME)
    {
        g_ui_pending_screen = (int8_t)UI_SCREEN_HOME;
    }
    return true;
}

/* ==========================================================================
 * Global Key Event Handler (ESC / Gamepad B -> Back to Home Screen)
 * ========================================================================== */

void UI_GlobalKeyEventCb(lv_event_t * e)
{
    if (lv_event_get_code(e) == LV_EVENT_KEY)
    {
        uint32_t key = lv_event_get_key(e);
        if (key == LV_KEY_ESC && g_ui_current_screen != UI_SCREEN_HOME)
        {
            Beeper_Click();
            g_ui_pending_screen = (int8_t)UI_SCREEN_HOME;
        }
    }
}

void UI_BtnBackHomeCb(lv_event_t * e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED)
    {
        Beeper_Click();
        UIManager_ShowScreen(UI_SCREEN_HOME);
    }
}


void UI_ShowAppLoadError(void)
{
    lv_obj_t * mbox = lv_msgbox_create(NULL, "Cannot start app", AppLoader_GetLastError(), NULL, false);
    lv_obj_center(mbox);
    /* With a NULL parent LVGL wraps the box in a dimmed modal backdrop: delete the backdrop */
    lv_obj_del_delayed(lv_obj_get_parent(mbox), 3000);
    Beeper_ErrorAlert();
}


void UI_StyleEditorCursor(lv_obj_t *ta, uint32_t accent_hex)
{
    lv_obj_set_style_bg_color(ta, lv_color_hex(accent_hex), LV_PART_CURSOR | LV_STATE_DEFAULT);
    lv_obj_set_style_bg_opa(ta, LV_OPA_70, LV_PART_CURSOR | LV_STATE_DEFAULT);
    lv_obj_set_style_text_color(ta, lv_color_hex(0x000000), LV_PART_CURSOR | LV_STATE_DEFAULT);
    lv_obj_set_style_border_width(ta, 2, LV_PART_CURSOR | LV_STATE_DEFAULT);
    lv_obj_set_style_border_side(ta, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR | LV_STATE_DEFAULT);
    lv_obj_set_style_border_color(ta, lv_color_hex(0xFFFFFF), LV_PART_CURSOR | LV_STATE_DEFAULT);
    lv_obj_set_style_anim_time(ta, 450, LV_PART_CURSOR | LV_STATE_DEFAULT);

    lv_obj_set_style_bg_color(ta, lv_color_hex(accent_hex), LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_bg_opa(ta, LV_OPA_80, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_text_color(ta, lv_color_hex(0x000000), LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(ta, 2, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_side(ta, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_color(ta, lv_color_hex(0xFFFFFF), LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_anim_time(ta, 450, LV_PART_CURSOR | LV_STATE_FOCUSED);
}


void UIManager_Init(void)
{
    /* Load persisted audio/system settings from AT24C02 EEPROM */
    Settings_LoadFromEEPROM();
    Wallpaper_LoadConfig();

    lv_obj_t * scr = lv_scr_act();
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* 1. Create Top Status Bar (320 x 24 px) */
    status_bar = lv_obj_create(scr);
    lv_obj_set_size(status_bar, 320, 24);
    lv_obj_align(status_bar, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_clear_flag(status_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(status_bar, 0, 0);
    lv_obj_set_style_border_width(status_bar, 0, 0);
    lv_obj_set_style_bg_color(status_bar, lv_color_hex(0x12161F), 0);
    lv_obj_set_style_pad_all(status_bar, 2, 0);

    g_ui_screen_title = lv_label_create(status_bar);
    lv_obj_set_style_text_color(g_ui_screen_title, lv_color_hex(0x00E5FF), 0);
    lv_obj_align(g_ui_screen_title, LV_ALIGN_LEFT_MID, 4, 0);
    lv_label_set_text(g_ui_screen_title, "STM32 OS");

    lbl_status_icons = lv_label_create(status_bar);
    lv_label_set_recolor(lbl_status_icons, true);
    lv_obj_align(lbl_status_icons, LV_ALIGN_CENTER, 4, 0);
    lv_label_set_text(lbl_status_icons, "#555555 SD K M G W#");

    lbl_clock = lv_label_create(status_bar);
    lv_obj_set_style_text_color(lbl_clock, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(lbl_clock, LV_ALIGN_RIGHT_MID, -4, 0);
    lv_label_set_text(lbl_clock, "00:00:00");

    /* 2. Create Main Workspace Container (320 x 216 px) */
    g_ui_workspace = lv_obj_create(scr);
    lv_obj_set_size(g_ui_workspace, 320, 216);
    lv_obj_align(g_ui_workspace, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_clear_flag(g_ui_workspace, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(g_ui_workspace, 0, 0);
    lv_obj_set_style_border_width(g_ui_workspace, 0, 0);
    lv_obj_set_style_pad_all(g_ui_workspace, 0, 0);
    UI_ApplyCurrentTheme();

    /* 3. Show Home Screen by default */
    UIManager_ShowScreen(UI_SCREEN_HOME);
}

void UIManager_Update(void)
{
    /* 0. Check for sandbox crashes and show a modal alert */
    AppLoader_FaultInfo_t fault;
    if (AppLoader_TakeFaultInfo(&fault))
    {
        char msg[128];
        snprintf(msg, sizeof(msg),
                 "Application Crashed!\n\n"
                 "PC:  0x%08lX\n"
                 "CFSR: 0x%08lX\n"
                 "Addr: 0x%08lX",
                 (unsigned long)fault.pc,
                 (unsigned long)fault.cfsr,
                 (unsigned long)fault.fault_addr);

        lv_obj_t * mbox = lv_msgbox_create(NULL, "Hardware Fault", msg, NULL, false);
        lv_obj_center(mbox);
        lv_obj_set_style_bg_color(mbox, lv_color_hex(0x400000), 0);
        lv_obj_set_style_text_color(mbox, lv_color_hex(0xFFFFFF), 0);
        /* Delete the modal backdrop after 10 seconds or on screen change */
        lv_obj_del_delayed(lv_obj_get_parent(mbox), 10000);
        Beeper_ErrorAlert();
    }

    /* Process deferred screen transitions safely outside LVGL input callbacks! */

    if (g_ui_pending_screen >= 0)
    {
        UI_Screen_t target = (UI_Screen_t)g_ui_pending_screen;
        g_ui_pending_screen = -1;
        UIManager_ShowScreen(target);
    }

    UI_Media_KeysProcess();
    UI_Media_VisualizerUpdate();

    static uint32_t last_status_tick = 0;

    if ((HAL_GetTick() - last_status_tick) < 250U)
    {
        return;
    }
    last_status_tick = HAL_GetTick();

    uint8_t hrs = 0, mins = 0, secs = 0;
    UI_RtcGetDateTime(&hrs, &mins, &secs);
    lv_label_set_text_fmt(lbl_clock, "%02u:%02u:%02u", hrs, mins, secs);

    const char *c_sd  = SDCard_IsMounted()             ? "#00FF66 SD#" : "#555555 SD#";
    const char *c_kbd = USBHostManager_IsKeyboardReady()? "#00E5FF K#"  : "#555555 K#";
    const char *c_mse = USBHostManager_IsMouseReady()   ? "#00E5FF M#"  : "#555555 M#";
    const char *c_pad = USBHostManager_IsGamepadReady() ? "#FFAE00 G#"  : "#555555 G#";

    const char *c_esp;
    if (!ESPCompanion_IsConnected())
    {
        c_esp = "#555555 W#"; /* Gray: module offline */
    }
    else if (ESPCompanion_IsWifiConnected())
    {
        c_esp = "#00FF66 W#"; /* Bright Green: connected to Wi-Fi AP + IP assigned */
    }
    else if (ESPCompanion_GetWifiStatus() == 2)
    {
        c_esp = "#00E5FF W#"; /* Cyan: connecting in progress */
    }
    else
    {
        c_esp = "#FFAE00 W#"; /* Amber: module online on USART6, but Wi-Fi not connected */
    }

    const char *c_hot = TempSensor_IsOverheated()       ? " #FF2222 HOT!#" : "";
    AudioPlayer_State_t mus_state = AudioPlayer_GetState();
    const char *c_mus = AudioSvc_IsMuted()                 ? "#FF5555 " LV_SYMBOL_MUTE "# "
                      : (mus_state == AUDIO_STATE_PLAYING) ? "#FF40FF " LV_SYMBOL_AUDIO "# "
                      : (mus_state == AUDIO_STATE_PAUSED)  ? "#90A4AE " LV_SYMBOL_PAUSE "# " : "";

    lv_label_set_text_fmt(lbl_status_icons, "%s%s %s %s %s %s%s", c_mus, c_sd, c_kbd, c_mse, c_pad, c_esp, c_hot);

    UI_Settings_WifiUpdate();

    const ESP_WeatherInfo_t   *wth = ESPCompanion_GetWeather();
    const ESP_SpeedTestInfo_t *spd = ESPCompanion_GetSpeedTest();
    int8_t cur_esp_state = !ESPCompanion_IsConnected() ? 0
                         : (ESPCompanion_IsWifiConnected() ? 2 : 1);

    if ((wth->valid && wth->updated_tick != s_last_wth_tick) ||
        (cur_esp_state != s_last_esp_state))
    {
        s_last_wth_tick  = wth->updated_tick;
        s_last_esp_state = cur_esp_state;
        if (g_ui_current_screen == UI_SCREEN_WEATHER)
        {
            g_ui_pending_screen = (int8_t)UI_SCREEN_WEATHER;
        }
        else if (g_ui_current_screen == UI_SCREEN_SPEEDTEST)
        {
            g_ui_pending_screen = (int8_t)UI_SCREEN_SPEEDTEST;
        }
        else if (g_ui_current_screen == UI_SCREEN_SCREENSAVER)
        {
            g_ui_pending_screen = (int8_t)UI_SCREEN_SCREENSAVER;
        }
        else if (g_ui_current_screen == UI_SCREEN_HOME && g_ui_home_active_col == 1U)
        {
            g_ui_pending_screen = (int8_t)UI_SCREEN_HOME;
        }
    }

    if (spd->updated_tick != s_last_spd_tick)
    {
        s_last_spd_tick = spd->updated_tick;
        if (g_ui_current_screen == UI_SCREEN_SPEEDTEST)
        {
            g_ui_pending_screen = (int8_t)UI_SCREEN_SPEEDTEST;
        }
        else if (g_ui_current_screen == UI_SCREEN_HOME && g_ui_home_active_col == 1U)
        {
            g_ui_pending_screen = (int8_t)UI_SCREEN_HOME;
        }
    }

    UI_Widgets_TimerUpdate();
    UI_Media_MusicUpdate();
    UI_Media_RadioUpdate();
    UI_Office_Update();
    if (g_ui_current_screen == UI_SCREEN_HOME && g_ui_home_active_col == 2U && g_ui_pending_screen < 0 &&
        AudioPlayer_GetTrackSeq() != s_home_media_seq)
    {
        g_ui_pending_screen = (int8_t)UI_SCREEN_HOME; /* refresh the Music tile's now-playing text */
    }

    /* Idle Screensaver / Desk Weather Clock state machine */
    uint32_t ss_timeout   = s_ss_timeouts_ms[g_ui_ss_timeout_idx % UI_SS_TIMEOUT_COUNT];
    uint32_t now_tick     = HAL_GetTick();
    uint32_t lv_idle_ms   = lv_disp_get_inactive_time(NULL);
    uint32_t web_act_tick = ESPCompanion_GetLastWebActivityTick();
    bool     web_recent   = (ss_timeout > 0UL) && (web_act_tick != 0U) &&
                            ((now_tick - web_act_tick) < ss_timeout);

    if (g_ui_current_screen == UI_SCREEN_SCREENSAVER)
    {
        bool woke_by_input = ((now_tick - s_ss_entered_tick) >= 400U) &&
                             ((lv_idle_ms < 400U) ||
                              ((web_act_tick != 0U) && ((now_tick - web_act_tick) < 1000U)));
        if (woke_by_input)
        {
            for (lv_indev_t * d = lv_indev_get_next(NULL); d != NULL; d = lv_indev_get_next(d))
            {
                lv_indev_wait_release(d);
            }
            (void)ESPCompanion_SetIdleMode(false);
            g_ui_pending_screen = (int8_t)s_pre_screensaver_screen;
        }
        else
        {
            if (s_ss_lbl_clock != NULL)
            {
                lv_label_set_text_fmt(s_ss_lbl_clock, "%02u:%02u:%02u", hrs, mins, secs);
            }
            Screensaver_UpdateMusic();
            if (s_ss_lbl_date != NULL)
            {
                static const char * const s_wd[8] = { "", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun" };
                static const char * const s_mo[13] = {
                    "", "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
                };
                uint16_t yr = 2026U;
                uint8_t mo = 11U, dy = 14U, wd = 6U;
                UI_RtcGetCalendarDate(&yr, &mo, &dy, &wd);
                lv_label_set_text_fmt(s_ss_lbl_date, "%s, %02u %s %04u",
                                      (wd >= 1U && wd <= 7U) ? s_wd[wd] : "---",
                                      (unsigned int)dy,
                                      (mo >= 1U && mo <= 12U) ? s_mo[mo] : "---",
                                      (unsigned int)yr);
            }
            if (s_ss_lbl_temps != NULL && (now_tick - s_ss_last_temp_tick) >= 2000U)
            {
                s_ss_last_temp_tick = now_tick;
                bool ext_ok = false;
                int32_t ext_dc = TempSensor_GetCachedExtDeciC(&ext_ok);
                int32_t mcu_dc = TempSensor_ReadMcuDeciC();
                if (ext_ok)
                {
                    lv_label_set_text_fmt(s_ss_lbl_temps,
                        "Room: #FFAE00 %s%ld.%ld C#   MCU: #00FF66 %s%ld.%ld C#",
                        (ext_dc < 0) ? "-" : "+", (long)(abs(ext_dc) / 10), (long)(abs(ext_dc) % 10),
                        (mcu_dc < 0) ? "-" : "+", (long)(abs(mcu_dc) / 10), (long)(abs(mcu_dc) % 10));
                }
                else
                {
                    lv_label_set_text_fmt(s_ss_lbl_temps,
                        "Room: #90A4AE N/A#   MCU: #00FF66 %s%ld.%ld C#",
                        (mcu_dc < 0) ? "-" : "+", (long)(abs(mcu_dc) / 10), (long)(abs(mcu_dc) % 10));
                }
            }
        }
    }
    else if (ss_timeout > 0UL && !AppLoader_IsRunning() && g_ui_pending_screen < 0 &&
             lv_idle_ms >= ss_timeout && !web_recent)
    {
        s_pre_screensaver_screen = g_ui_current_screen;
        s_ss_entered_tick        = now_tick;
        g_ui_pending_screen         = (int8_t)UI_SCREEN_SCREENSAVER;
        (void)ESPCompanion_SetIdleMode(true);
    }
}

void UIManager_OnAppExit(void)
{
    lv_disp_trig_activity(NULL);
    if (g_ui_current_screen == UI_SCREEN_FILES)
    {
        /* Keep SD Explorer or Code Editor open exactly where the user launched from */
        lv_obj_invalidate(lv_scr_act());
    }
    else
    {
        UIManager_ShowScreen(UI_SCREEN_GAMES);
        lv_obj_invalidate(lv_scr_act());
    }
}


void UIManager_OnDirReady(void)
{
    if (g_ui_current_screen == UI_SCREEN_FILES)
    {
        UI_Files_PopulateFromCache();
    }
    else if (g_ui_current_screen == UI_SCREEN_GAMES)
    {
        UI_Games_PopulateGrid();
    }
}

void UIManager_ShowScreen(UI_Screen_t screen)
{
    if (g_ui_workspace == NULL) return;

    UI_Screen_t previous_screen = g_ui_current_screen;
    if ((previous_screen == UI_SCREEN_TIMER && screen != UI_SCREEN_TIMER) ||
        (previous_screen == UI_SCREEN_POMODORO && screen != UI_SCREEN_POMODORO))
    {
        (void)ESPCompanion_HudRestore();
    }

    g_ui_current_screen = screen;
    s_home_tv           = NULL;
    s_home_tile0        = NULL;
    s_home_tile1        = NULL;
    s_home_tile2        = NULL;
    s_home_tile3        = NULL;
    memset(s_home_p0_btns, 0, sizeof(s_home_p0_btns));
    memset(s_home_p1_btns, 0, sizeof(s_home_p1_btns));
    memset(s_home_p2_btns, 0, sizeof(s_home_p2_btns));
    memset(s_home_p3_btns, 0, sizeof(s_home_p3_btns));
    s_ss_lbl_clock      = NULL;
    s_ss_lbl_date       = NULL;
    s_ss_lbl_temps      = NULL;
    s_ss_lbl_music      = NULL;

    UI_Files_ResetPointers();
    UI_Games_ResetPointers();
    UI_Media_ResetPointers();
    UI_Widgets_ResetPointers();
    UI_Settings_ResetPointers();
    UI_Office_ResetPointers();

    if (screen == UI_SCREEN_SOUND && previous_screen != UI_SCREEN_SOUND)
    {
        g_ui_sound_return = (previous_screen == UI_SCREEN_HOME) ? UI_SCREEN_HOME : UI_SCREEN_SETTINGS;
    }

    lv_group_t * grp = lv_group_get_default();
    if (grp != NULL)
    {
        lv_group_remove_all_objs(grp);
    }

    lv_obj_clean(g_ui_workspace);

    switch (screen)
    {
        case UI_SCREEN_HOME:
            lv_label_set_text(g_ui_screen_title, Home_PageTitle(g_ui_home_active_col));
            Build_Home_Screen();
            break;

        case UI_SCREEN_FILES:
            lv_label_set_text(g_ui_screen_title, "SD Explorer");
            UI_Files_BuildScreen();
            break;

        case UI_SCREEN_GAMES:
            lv_label_set_text(g_ui_screen_title, "Games");
            UI_Games_BuildScreen();
            break;

        case UI_SCREEN_SETTINGS:
            lv_label_set_text(g_ui_screen_title, "Settings");
            UI_Settings_BuildSettingsScreen();
            break;

        case UI_SCREEN_SYSINFO:
            lv_label_set_text(g_ui_screen_title, "System Info");
            UI_Settings_BuildSysInfoScreen();
            break;

        case UI_SCREEN_WIFI:
            lv_label_set_text(g_ui_screen_title, "Wi-Fi Setup");
            UI_Settings_BuildWifiScreen();
            break;

        case UI_SCREEN_WEATHER:
            lv_label_set_text(g_ui_screen_title, "Weather Station");
            UI_Widgets_BuildWeatherScreen();
            break;

        case UI_SCREEN_CALENDAR:
            lv_label_set_text(g_ui_screen_title, "Calendar");
            UI_Widgets_BuildCalendarScreen();
            break;

        case UI_SCREEN_SPEEDTEST:
            lv_label_set_text(g_ui_screen_title, "SpeedTest");
            UI_Widgets_BuildSpeedTestScreen();
            break;

        case UI_SCREEN_TIMER:
            lv_label_set_text(g_ui_screen_title, "Timer");
            UI_Widgets_BuildTimerScreen();
            break;

        case UI_SCREEN_SCREENSAVER:
            lv_label_set_text(g_ui_screen_title, "Standby");
            Build_Screensaver_Screen();
            break;

        case UI_SCREEN_SOUND:
            lv_label_set_text(g_ui_screen_title, "Sound");
            UI_Media_BuildSoundScreen();
            break;

        case UI_SCREEN_MUSIC:
            lv_label_set_text(g_ui_screen_title, "Music");
            UI_Media_BuildMusicScreen();
            break;

        case UI_SCREEN_RADIO:
            lv_label_set_text(g_ui_screen_title, "Internet Radio");
            UI_Media_BuildRadioScreen();
            break;

        case UI_SCREEN_VISUALIZER:
            lv_label_set_text(g_ui_screen_title, "Visualizer");
            UI_Media_BuildVisualizerScreen();
            break;

        case UI_SCREEN_NOTES:
            lv_label_set_text(g_ui_screen_title, "Notes");
            UI_Office_BuildNotesScreen();
            break;

        case UI_SCREEN_TODO:
            lv_label_set_text(g_ui_screen_title, "Todo List");
            UI_Office_BuildTodoScreen();
            break;

        case UI_SCREEN_CALC:
            lv_label_set_text(g_ui_screen_title, "Calculator");
            UI_Office_BuildCalcScreen();
            break;

        case UI_SCREEN_POMODORO:
            lv_label_set_text(g_ui_screen_title, "Pomodoro");
            UI_Office_BuildPomodoroScreen();
            break;

        default:
            Build_Home_Screen();
            break;
    }
}


static const char *Home_PageTitle(uint8_t col)
{
    static const char *const s_titles[4] = { "STM32 OS", "Widgets", "Media", "Office" };
    return s_titles[(col < 4U) ? col : 0U];
}

static void Sync_Home_Group_To_Active_Page(void)
{
    lv_group_t * grp = lv_group_get_default();
    if (grp == NULL)
    {
        return;
    }

    lv_group_remove_all_objs(grp);

    lv_obj_t **btns = s_home_p0_btns;
    uint32_t   count = sizeof(s_home_p0_btns) / sizeof(s_home_p0_btns[0]);
    if (g_ui_home_active_col == 1U)
    {
        btns  = s_home_p1_btns;
        count = sizeof(s_home_p1_btns) / sizeof(s_home_p1_btns[0]);
    }
    else if (g_ui_home_active_col == 2U)
    {
        btns  = s_home_p2_btns;
        count = sizeof(s_home_p2_btns) / sizeof(s_home_p2_btns[0]);
    }
    else if (g_ui_home_active_col == 3U)
    {
        btns  = s_home_p3_btns;
        count = sizeof(s_home_p3_btns) / sizeof(s_home_p3_btns[0]);
    }
    for (uint32_t i = 0U; i < count; i++)
    {
        if (btns[i] != NULL)
        {
            lv_group_add_obj(grp, btns[i]);
        }
    }
    if (btns[0] != NULL)
    {
        lv_group_focus_obj(btns[0]);
    }
}

static void Home_GoToPage(uint8_t col)
{
    g_ui_home_active_col = col;
    lv_obj_set_tile_id(s_home_tv, col, 0, LV_ANIM_ON);
    lv_label_set_text(g_ui_screen_title, Home_PageTitle(col));
    Sync_Home_Group_To_Active_Page();
}

static void home_tileview_changed_cb(lv_event_t * e)
{
    lv_obj_t * tv = lv_event_get_target(e);
    lv_obj_t * act = lv_tileview_get_tile_act(tv);
    uint8_t new_col = (act == s_home_tile1) ? 1U
                    : ((act == s_home_tile2) ? 2U
                    : ((act == s_home_tile3) ? 3U : 0U));
    if (new_col != g_ui_home_active_col)
    {
        g_ui_home_active_col = new_col;
        lv_label_set_text(g_ui_screen_title, Home_PageTitle(g_ui_home_active_col));
        Sync_Home_Group_To_Active_Page();
    }
}

static void home_page_switch_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC && s_home_tv != NULL && g_ui_home_active_col != 0U)
    {
        Beeper_Click();
        Home_GoToPage(0U);
        return;
    }
    if (code == LV_EVENT_CLICKED && s_home_tv != NULL)
    {
        Beeper_Click();
        Home_GoToPage((uint8_t)(uintptr_t)lv_event_get_user_data(e));
    }
}

static void home_icon_event_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC && s_home_tv != NULL && g_ui_home_active_col != 0U)
    {
        Beeper_Click();
        Home_GoToPage(0U);
        return;
    }
    if (code == LV_EVENT_CLICKED)
    {
        UI_Screen_t target = (UI_Screen_t)(uintptr_t)lv_event_get_user_data(e);
        Beeper_Click();
        UIManager_ShowScreen(target);
    }
}

static lv_obj_t *Create_Desktop_Shortcut(lv_obj_t *parent, int16_t x, int16_t y,
                                         const char *symbol, const char *title,
                                         uint32_t accent_hex, UI_Screen_t target_screen)
{
    lv_obj_t * btn = lv_btn_create(parent);
    lv_obj_set_size(btn, 136, 82);
    lv_obj_set_pos(btn, x, y);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x252F48), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_60, 0);
    lv_obj_set_style_border_width(btn, 2, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(accent_hex), 0);

    lv_obj_set_style_border_color(btn, lv_color_hex(0xFFFFFF), LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(btn, 3, LV_STATE_FOCUSED);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x324164), LV_STATE_FOCUSED);

    lv_obj_t * lbl = lv_label_create(btn);
    lv_label_set_text_fmt(lbl, "%s\n%s", symbol, title);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(lbl);

    lv_obj_add_event_cb(btn, home_icon_event_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)target_screen);
    lv_obj_add_event_cb(btn, home_icon_event_cb, LV_EVENT_KEY, (void *)(uintptr_t)target_screen);

    return btn;
}

static bool Home_TryWallpaper(const char *path)
{
    if (path == NULL || path[0] == '\0' || f_stat(path, &g_ui_fno) != FR_OK)
    {
        return false;
    }

    lv_obj_t * bg_img = lv_img_create(g_ui_workspace);
    if (UI_SetImageFromSD(bg_img, path))
    {
        lv_obj_align(bg_img, LV_ALIGN_CENTER, 0, 0);
        return true;
    }
    lv_obj_del(bg_img);
    return false;
}

static lv_obj_t *Home_CreateNavBtn(lv_obj_t *tile, int16_t x, const char *txt, uint32_t border_hex, uint8_t col)
{
    lv_obj_t * btn = lv_btn_create(tile);
    lv_obj_set_size(btn, 136, 20);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_LEFT, x, -2);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x1B2234), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_80, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(border_hex), 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(0xFFFFFF), LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(btn, 2, LV_STATE_FOCUSED);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x324164), LV_STATE_FOCUSED);
    lv_obj_t * lbl = lv_label_create(btn);
    lv_label_set_text(lbl, txt);
    lv_obj_center(lbl);
    lv_obj_add_event_cb(btn, home_page_switch_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)col);
    lv_obj_add_event_cb(btn, home_page_switch_cb, LV_EVENT_KEY, (void *)(uintptr_t)col);
    return btn;
}

/* Copy at most max_chars UTF-8 characters, adding ".." when the text is cut */
void UI_Ellipsize(char *dst, size_t dst_size, const char *src, uint32_t max_chars)
{
    size_t   n = 0U;
    uint32_t chars = 0U;
    while (src[n] != '\0' && n + 4U < dst_size)
    {
        if (((uint8_t)src[n] & 0xC0U) != 0x80U)
        {
            if (chars == max_chars)
            {
                break;
            }
            chars++;
        }
        dst[n] = src[n];
        n++;
    }
    while (n > 0U && ((uint8_t)src[n] & 0xC0U) == 0x80U)
    {
        n--; /* never stop inside a multi-byte character */
    }
    dst[n] = '\0';
    if (src[n] != '\0')
    {
        strcat(dst, "..");
    }
}

static void Build_Media_Page(lv_obj_t *tile)
{
    CCMRAM_BUF static AudioPlayer_Status_t st;
    AudioPlayer_GetStatus(&st);
    s_home_media_seq = st.track_seq;

    /* Tile [0]: Music player with now-playing summary */
    lv_obj_t * m_btn = Create_Desktop_Shortcut(tile, 16, 10, LV_SYMBOL_AUDIO, "Music", 0xFF40FFU, UI_SCREEN_MUSIC);
    lv_obj_t * m_lbl = lv_obj_get_child(m_btn, 0);
    lv_label_set_recolor(m_lbl, true);
    char title[40];
    if (st.state != AUDIO_STATE_IDLE && !st.is_radio)
    {
        UI_Ellipsize(title, sizeof(title), st.title, 14U);
        lv_label_set_text_fmt(m_lbl, "#FF40FF " LV_SYMBOL_AUDIO " Music#\n#FFFFFF %s#\n#90A4AE %s#", title,
                              (st.state == AUDIO_STATE_PLAYING) ? LV_SYMBOL_PLAY " Playing" : LV_SYMBOL_PAUSE " Paused");
    }
    else
    {
        lv_label_set_text_fmt(m_lbl, "#FF40FF " LV_SYMBOL_AUDIO " Music#\n#FFFFFF SD Player#\n#90A4AE %s#",
                              VS1053_IsPresent() ? "Tap to browse" : "No VS1053");
    }
    s_home_p2_btns[0] = m_btn;

    /* Tile [1]: Internet radio */
    lv_obj_t * r_btn = Create_Desktop_Shortcut(tile, 168, 10, LV_SYMBOL_WIFI, "Radio", 0x00FF66U, UI_SCREEN_RADIO);
    lv_obj_t * r_lbl = lv_obj_get_child(r_btn, 0);
    lv_label_set_recolor(r_lbl, true);
    if (st.is_radio && st.state != AUDIO_STATE_IDLE)
    {
        UI_Ellipsize(title, sizeof(title), st.title, 14U);
        lv_label_set_text_fmt(r_lbl, "#00FF66 " LV_SYMBOL_WIFI " Radio#\n#FFFFFF %s#\n#90A4AE %s#", title,
                              (st.state == AUDIO_STATE_PLAYING) ? LV_SYMBOL_PLAY " Live" : LV_SYMBOL_PAUSE " Paused");
    }
    else
    {
        lv_label_set_text_fmt(r_lbl, "#00FF66 " LV_SYMBOL_WIFI " Radio#\n#FFFFFF Web Streams#\n#90A4AE %s#",
                              ESPCompanion_IsWifiConnected() ? "Tap to listen" : "Wi-Fi Off");
    }
    s_home_p2_btns[1] = r_btn;

    /* Tile [2]: Sound settings */
    lv_obj_t * s_btn = Create_Desktop_Shortcut(tile, 16, 102, LV_SYMBOL_VOLUME_MAX, "Sound", 0x00E5FFU, UI_SCREEN_SOUND);
    lv_obj_t * s_lbl = lv_obj_get_child(s_btn, 0);
    lv_label_set_recolor(s_lbl, true);
    lv_label_set_text_fmt(s_lbl, "#00E5FF " LV_SYMBOL_VOLUME_MAX " Sound#\n#FFFFFF Volume %u%%#\n#90A4AE Sys: %s#",
                          (unsigned int)AudioSvc_GetVolume(), AudioSvc_SysModeName(AudioSvc_GetSysMode()));
    s_home_p2_btns[2] = s_btn;

    /* Tile [3]: Live 16-band Spectrum Visualizer */
    lv_obj_t * v_btn = Create_Desktop_Shortcut(tile, 168, 102, LV_SYMBOL_IMAGE, "Visualizer", 0xFFAE00U, UI_SCREEN_VISUALIZER);
    lv_obj_t * v_lbl = lv_obj_get_child(v_btn, 0);
    lv_label_set_recolor(v_lbl, true);
    lv_label_set_text_fmt(v_lbl, "#FFAE00 " LV_SYMBOL_IMAGE " Visual#\n#FFFFFF 16-Band EQ#\n#90A4AE %s#",
                          (st.state == AUDIO_STATE_PLAYING) ? "Live Signal" : "Spectrum + VU");
    s_home_p2_btns[3] = v_btn;

    s_home_p2_btns[4] = Home_CreateNavBtn(tile, 16,  LV_SYMBOL_LEFT " Widgets", 0x00E5FFU, 1U);
    s_home_p2_btns[5] = Home_CreateNavBtn(tile, 168, ". . o .  Office " LV_SYMBOL_RIGHT, 0xFFD600U, 3U);
}

static void Build_Office_Page(lv_obj_t *tile)
{
    char summary[96];

    /* Tile [0] Top-Left: Notes */
    lv_obj_t *n_btn = Create_Desktop_Shortcut(tile, 16, 10, LV_SYMBOL_EDIT, "Notes", 0x00E5FFU, UI_SCREEN_NOTES);
    lv_obj_t *n_lbl = lv_obj_get_child(n_btn, 0);
    lv_label_set_recolor(n_lbl, true);
    UI_Office_FormatNotesTile(summary, sizeof(summary));
    lv_label_set_text(n_lbl, summary);
    s_home_p3_btns[0] = n_btn;

    /* Tile [1] Top-Right: Todo Checklist */
    lv_obj_t *t_btn = Create_Desktop_Shortcut(tile, 168, 10, LV_SYMBOL_OK, "Todo", 0x00FF66U, UI_SCREEN_TODO);
    lv_obj_t *t_lbl = lv_obj_get_child(t_btn, 0);
    lv_label_set_recolor(t_lbl, true);
    UI_Office_FormatTodoTile(summary, sizeof(summary));
    lv_label_set_text(t_lbl, summary);
    s_home_p3_btns[1] = t_btn;

    /* Tile [2] Bottom-Left: Programmer / Standard Calculator */
    lv_obj_t *c_btn = Create_Desktop_Shortcut(tile, 16, 102, LV_SYMBOL_KEYBOARD, "Calc", 0xFFAE00U, UI_SCREEN_CALC);
    lv_obj_t *c_lbl = lv_obj_get_child(c_btn, 0);
    lv_label_set_recolor(c_lbl, true);
    lv_label_set_text(c_lbl, "#FFAE00 " LV_SYMBOL_KEYBOARD " Calc#\n#FFFFFF DEC / HEX#\n#90A4AE + BIN view#");
    s_home_p3_btns[2] = c_btn;

    /* Tile [3] Bottom-Right: Pomodoro Focus Timer */
    lv_obj_t *p_btn = Create_Desktop_Shortcut(tile, 168, 102, LV_SYMBOL_BELL, "Pomodoro", 0xFF40FFU, UI_SCREEN_POMODORO);
    lv_obj_t *p_lbl = lv_obj_get_child(p_btn, 0);
    lv_label_set_recolor(p_lbl, true);
    UI_Office_FormatPomodoroTile(summary, sizeof(summary));
    lv_label_set_text(p_lbl, summary);
    s_home_p3_btns[3] = p_btn;

    s_home_p3_btns[4] = Home_CreateNavBtn(tile, 92, LV_SYMBOL_LEFT " . . . o  Media", 0xFF40FFU, 2U);
}

static void Build_Home_Screen(void)
{
    static const char * const wall_candidates[] = {
        "assets/wall.bmp",
        "wall.bmp",
        "assets/wall.png",
        "assets/wall.jpg"
    };

    if (SDCard_IsMounted() && !Home_TryWallpaper(g_ui_wallpaper_path))
    {
        for (size_t i = 0; i < sizeof(wall_candidates) / sizeof(wall_candidates[0]); i++)
        {
            if (Home_TryWallpaper(wall_candidates[i]))
            {
                break;
            }
        }
    }

    /* Create horizontal 4-page swipeable Tileview (Launcher / Widgets / Media / Office) */
    s_home_tv = lv_tileview_create(g_ui_workspace);
    lv_obj_set_size(s_home_tv, 320, 216);
    lv_obj_set_pos(s_home_tv, 0, 0);
    lv_obj_set_style_bg_opa(s_home_tv, LV_OPA_TRANSP, 0);
    lv_obj_set_scrollbar_mode(s_home_tv, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(s_home_tv, home_tileview_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);

    s_home_tile0 = lv_tileview_add_tile(s_home_tv, 0, 0, LV_DIR_RIGHT);
    s_home_tile1 = lv_tileview_add_tile(s_home_tv, 1, 0, LV_DIR_LEFT | LV_DIR_RIGHT);
    s_home_tile2 = lv_tileview_add_tile(s_home_tv, 2, 0, LV_DIR_LEFT | LV_DIR_RIGHT);
    s_home_tile3 = lv_tileview_add_tile(s_home_tv, 3, 0, LV_DIR_LEFT);
    lv_obj_set_style_bg_opa(s_home_tile0, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(s_home_tile1, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(s_home_tile2, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(s_home_tile3, LV_OPA_TRANSP, 0);

    /* ---- Page 1 (Tile 0): 4 Main Launcher Shortcuts ---- */
    s_home_p0_btns[0] = Create_Desktop_Shortcut(s_home_tile0, 16,  10, LV_SYMBOL_DIRECTORY, "SD Files",    0x00E5FF, UI_SCREEN_FILES);
    s_home_p0_btns[1] = Create_Desktop_Shortcut(s_home_tile0, 168, 10, LV_SYMBOL_PLAY,      "Games",       0x00FF66, UI_SCREEN_GAMES);
    s_home_p0_btns[2] = Create_Desktop_Shortcut(s_home_tile0, 16,  102, LV_SYMBOL_SETTINGS, "Settings",    0xFFAE00, UI_SCREEN_SETTINGS);
    s_home_p0_btns[3] = Create_Desktop_Shortcut(s_home_tile0, 168, 102, LV_SYMBOL_LIST,     "System Info", 0xB388FF, UI_SCREEN_SYSINFO);
    s_home_p0_btns[4] = Home_CreateNavBtn(s_home_tile0, 92, "Widgets  o . . . " LV_SYMBOL_RIGHT, 0x00E5FFU, 1U);

    /* ---- Page 2 (Tile 1): Standardized 2x2 4-Tile Widgets Grid ---- */
    const ESP_WeatherInfo_t   *wth = ESPCompanion_GetWeather();
    const ESP_SpeedTestInfo_t *spd = ESPCompanion_GetSpeedTest();
    bool esp_online = ESPCompanion_IsConnected();
    bool wifi_ok    = ESPCompanion_IsWifiConnected();
    bool ext_ok     = false;
    int32_t ext_dc  = TempSensor_GetCachedExtDeciC(&ext_ok);

    /* Tile [0] Top-Left (16, 10): Weather Station */
    lv_obj_t * w_btn = Create_Desktop_Shortcut(s_home_tile1, 16, 10, LV_SYMBOL_EYE_OPEN, "Weather",
                                               esp_online ? 0x00E5FFU : 0xFFAE00U, UI_SCREEN_WEATHER);
    lv_obj_t * w_lbl = lv_obj_get_child(w_btn, 0);
    lv_label_set_recolor(w_lbl, true);
    if (esp_online && wth->valid)
    {
        lv_label_set_text_fmt(w_lbl,
            "#00E5FF " LV_SYMBOL_EYE_OPEN " %s#\n#FFD600 %s%d.%d C#\n#FFFFFF %s#",
            wth->city,
            (wth->temp_deci < 0) ? "-" : "+", abs(wth->temp_deci) / 10, abs(wth->temp_deci) % 10,
            UI_Weather_WmoDescription(wth->wmo_code));
    }
    else if (ext_ok)
    {
        lv_label_set_text_fmt(w_lbl,
            "#FFAE00 " LV_SYMBOL_EYE_OPEN " Weather#\n#FFD600 %s%ld.%ld C#\n#90A4AE Room DS18B20#",
            (ext_dc < 0) ? "-" : "+", (long)(abs(ext_dc) / 10), (long)(abs(ext_dc) % 10));
    }
    else
    {
        lv_label_set_text_fmt(w_lbl,
            "#00E5FF " LV_SYMBOL_EYE_OPEN " Weather#\n#FFD600 --.- C#\n#90A4AE %s#",
            esp_online ? (wifi_ok ? "Syncing..." : "Wi-Fi Off") : "Offline");
    }
    s_home_p1_btns[0] = w_btn;

    /* Tile [1] Top-Right (168, 10): Calendar & Date */
    uint16_t yr = 2026U;
    uint8_t  mo = 11U, dy = 11U, wd = 3U;
    UI_RtcGetCalendarDate(&yr, &mo, &dy, &wd);
    static const char * const s_wd_short[8] = {
        "", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"
    };
    static const char * const s_mo_short[13] = {
        "", "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };

    lv_obj_t * c_btn = Create_Desktop_Shortcut(s_home_tile1, 168, 10, LV_SYMBOL_BELL, "Calendar",
                                               0x00FF66U, UI_SCREEN_CALENDAR);
    lv_obj_t * c_lbl = lv_obj_get_child(c_btn, 0);
    lv_label_set_recolor(c_lbl, true);
    lv_label_set_text_fmt(c_lbl,
        "#00FF66 " LV_SYMBOL_BELL " Calendar#\n#FFFFFF %s %02u %s#\n#90A4AE %04u (%s)#",
        s_wd_short[(wd <= 7U) ? wd : 1U],
        (unsigned int)dy, s_mo_short[(mo <= 12U) ? mo : 1U],
        (unsigned int)yr,
        wifi_ok ? "NTP" : "RTC");
    s_home_p1_btns[1] = c_btn;

    /* Tile [2] Bottom-Left (16, 102): SpeedTest */
    lv_obj_t * s_btn = Create_Desktop_Shortcut(s_home_tile1, 16, 102, LV_SYMBOL_CHARGE, "SpeedTest",
                                               0xFFAE00U, UI_SCREEN_SPEEDTEST);
    lv_obj_t * s_lbl = lv_obj_get_child(s_btn, 0);
    lv_label_set_recolor(s_lbl, true);
    if (spd->state == 1U)
    {
        lv_label_set_text(s_lbl, "#FFAE00 " LV_SYMBOL_CHARGE " SpeedTest#\n#00E5FF Running...#\n#90A4AE Measuring#");
    }
    else if (spd->state == 2U)
    {
        lv_label_set_text_fmt(s_lbl,
            "#FFAE00 " LV_SYMBOL_CHARGE " SpeedTest#\n#00FF66 %u.%u Mbps#\n#90A4AE %ums | %uKB/s#",
            (unsigned int)(spd->dl_kbps / 1000U), (unsigned int)((spd->dl_kbps % 1000U) / 100U),
            (unsigned int)spd->ping_ms,
            (unsigned int)(spd->link_kbs_x10 / 10U));
    }
    else
    {
        lv_label_set_text_fmt(s_lbl,
            "#FFAE00 " LV_SYMBOL_CHARGE " SpeedTest#\n#FFFFFF Net & Link#\n#90A4AE %s#",
            esp_online ? "Tap to test" : "ESP32 Offline");
    }
    s_home_p1_btns[2] = s_btn;

    /* Tile [3] Bottom-Right (168, 102): Stopwatch & Countdown Timer */
    lv_obj_t * r_btn = Create_Desktop_Shortcut(s_home_tile1, 168, 102, LV_SYMBOL_PLAY, "Timer",
                                               0xB388FFU, UI_SCREEN_TIMER);
    lv_obj_t * r_lbl = lv_obj_get_child(r_btn, 0);
    lv_label_set_recolor(r_lbl, true);
    {
        char timer_txt[96];
        UI_Widgets_FormatTimerTile(timer_txt, sizeof(timer_txt));
        lv_label_set_text(r_lbl, timer_txt);
    }
    s_home_p1_btns[3] = r_btn;

    /* Page 2 has neighbours on both sides: two half-width nav buttons under the tile columns */
    s_home_p1_btns[4] = Home_CreateNavBtn(s_home_tile1, 16, LV_SYMBOL_LEFT " Launcher", 0x00FF66U, 0U);
    s_home_p1_btns[5] = Home_CreateNavBtn(s_home_tile1, 168, ". o . .  Media " LV_SYMBOL_RIGHT, 0xFF40FFU, 2U);

    Build_Media_Page(s_home_tile2);
    Build_Office_Page(s_home_tile3);

    if (g_ui_home_active_col != 0U)
    {
        lv_obj_set_tile_id(s_home_tv, g_ui_home_active_col, 0, LV_ANIM_OFF);
    }

    Sync_Home_Group_To_Active_Page();
}


/* ==========================================================================
 * 11. Idle Screensaver / Desk Weather & Sensor Clock
 * ========================================================================== */

static void screensaver_wake_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED || code == LV_EVENT_KEY)
    {
        lv_indev_t * act = lv_indev_get_act();
        if (act != NULL)
        {
            lv_indev_wait_release(act);
        }
        Beeper_Click();
        lv_disp_trig_activity(NULL);
        (void)ESPCompanion_SetIdleMode(false);
        g_ui_pending_screen = (int8_t)s_pre_screensaver_screen;
    }
}

static void Screensaver_UpdateMusic(void)
{
    static uint32_t last_tick = 0U;
    if (s_ss_lbl_music == NULL || (HAL_GetTick() - last_tick) < 1000U)
    {
        return;
    }
    last_tick = HAL_GetTick();
    CCMRAM_BUF static AudioPlayer_Status_t st;
    AudioPlayer_GetStatus(&st);
    if (st.state == AUDIO_STATE_IDLE)
    {
        lv_label_set_text(s_ss_lbl_music, "");
        return;
    }
    lv_label_set_text_fmt(s_ss_lbl_music, "%s %s%s%s  %02lu:%02lu",
                          (st.state == AUDIO_STATE_PLAYING) ? LV_SYMBOL_AUDIO : LV_SYMBOL_PAUSE, st.title,
                          (st.artist[0] != '\0') ? " - " : "", st.artist,
                          (unsigned long)(st.decode_sec / 60U), (unsigned long)(st.decode_sec % 60U));
}

static void Build_Screensaver_Screen(void)
{
    bool esp_online = ESPCompanion_IsConnected();
    bool wifi_ok    = esp_online && ESPCompanion_IsWifiConnected();
    const ESP_WeatherInfo_t *wth = ESPCompanion_GetWeather();

    /* Full-workspace clickable container to absorb wake touch/key events */
    lv_obj_t * ovl = lv_obj_create(g_ui_workspace);
    lv_obj_set_size(ovl, 320, 216);
    lv_obj_set_pos(ovl, 0, 0);
    lv_obj_clear_flag(ovl, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(ovl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(ovl, lv_color_hex(0x060A12), 0);
    lv_obj_set_style_border_width(ovl, 0, 0);
    lv_obj_set_style_radius(ovl, 0, 0);
    lv_obj_set_style_pad_all(ovl, 0, 0);
    lv_obj_add_event_cb(ovl, screensaver_wake_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(ovl, screensaver_wake_cb, LV_EVENT_KEY, NULL);

    /* Top bar: Date/Weekday on left, Link/Wi-Fi badge on right */
    static const char * const s_wd[8] = { "", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun" };
    static const char * const s_mo[13] = {
        "", "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    uint16_t yr = 2026U;
    uint8_t  mo = 11U, dy = 14U, wd = 6U;
    uint8_t  hrs = 0U, mins = 0U, secs = 0U;
    UI_RtcGetCalendarDate(&yr, &mo, &dy, &wd);
    UI_RtcGetDateTime(&hrs, &mins, &secs);

    s_ss_lbl_date = lv_label_create(ovl);
    lv_obj_set_style_text_color(s_ss_lbl_date, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_pos(s_ss_lbl_date, 12, 10);
    lv_label_set_text_fmt(s_ss_lbl_date, "%s, %02u %s %04u",
                          (wd >= 1U && wd <= 7U) ? s_wd[wd] : "---",
                          (unsigned int)dy,
                          (mo >= 1U && mo <= 12U) ? s_mo[mo] : "---",
                          (unsigned int)yr);

    lv_obj_t * lbl_net = lv_label_create(ovl);
    lv_label_set_recolor(lbl_net, true);
    lv_obj_set_pos(lbl_net, 180, 10);
    lv_obj_set_width(lbl_net, 128);
    lv_obj_set_style_text_align(lbl_net, LV_TEXT_ALIGN_RIGHT, 0);
    if (wifi_ok)
    {
        lv_label_set_text(lbl_net, "#00FF66 Wi-Fi Online#");
    }
    else if (esp_online)
    {
        lv_label_set_text(lbl_net, "#FFAE00 Offline (No Wi-Fi)#");
    }
    else
    {
        lv_label_set_text(lbl_net, "#90A4AE Standalone#");
    }

    /* Center Hero: Large 28px Digital Clock */
    s_ss_lbl_clock = lv_label_create(ovl);
    lv_obj_set_style_text_font(s_ss_lbl_clock, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_ss_lbl_clock, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_width(s_ss_lbl_clock, 300);
    lv_obj_set_pos(s_ss_lbl_clock, 10, 42);
    lv_obj_set_style_text_align(s_ss_lbl_clock, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text_fmt(s_ss_lbl_clock, "%02u:%02u:%02u", hrs, mins, secs);

    /* Now playing (between the clock and the weather card), filled by Screensaver_UpdateMusic() */
    s_ss_lbl_music = lv_label_create(ovl);
    lv_obj_set_style_text_color(s_ss_lbl_music, lv_color_hex(0xFF40FF), 0);
    lv_obj_set_width(s_ss_lbl_music, 300);
    lv_obj_set_pos(s_ss_lbl_music, 10, 76);
    lv_obj_set_style_text_align(s_ss_lbl_music, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_ss_lbl_music, LV_LABEL_LONG_DOT);
    lv_label_set_text(s_ss_lbl_music, "");
    Screensaver_UpdateMusic();

    /* Bottom Weather & Local Sensor Card */
    lv_obj_t * card = lv_obj_create(ovl);
    lv_obj_set_size(card, 304, 106);
    lv_obj_set_pos(card, 8, 96);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x0E1624), 0);
    lv_obj_set_style_border_color(card, lv_color_hex((esp_online && wth->valid) ? 0x00E5FF : 0x2A3950), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_pad_all(card, 6, 0);

    if (esp_online && wth->valid)
    {
        UI_Weather_CreateGraphic(card, 2, 10, wth->wmo_code, true);

        lv_obj_t * lbl_city = lv_label_create(card);
        lv_obj_set_style_text_color(lbl_city, lv_color_hex(0x00E5FF), 0);
        lv_obj_set_pos(lbl_city, 68, 2);
        lv_obj_set_width(lbl_city, 222);
        lv_label_set_long_mode(lbl_city, LV_LABEL_LONG_DOT);
        lv_label_set_text_fmt(lbl_city, "%s: %s", wth->city, UI_Weather_WmoDescription(wth->wmo_code));

        lv_obj_t * lbl_out = lv_label_create(card);
        lv_label_set_recolor(lbl_out, true);
        lv_obj_set_style_text_color(lbl_out, lv_color_hex(0xE2E8F0), 0);
        lv_obj_set_pos(lbl_out, 68, 24);
        lv_label_set_text_fmt(lbl_out,
            "Out: #FFD600 %s%d.%d C#  (Feels %s%d.%d)",
            (wth->temp_deci < 0) ? "-" : "+", abs(wth->temp_deci) / 10, abs(wth->temp_deci) % 10,
            (wth->feels_deci < 0) ? "-" : "+", abs(wth->feels_deci) / 10, abs(wth->feels_deci) % 10);

        lv_obj_t * lbl_air = lv_label_create(card);
        lv_label_set_recolor(lbl_air, true);
        lv_obj_set_style_text_color(lbl_air, lv_color_hex(0xE2E8F0), 0);
        lv_obj_set_pos(lbl_air, 68, 44);
        lv_label_set_text_fmt(lbl_air,
            "RH: #00E5FF %u%%#   Wind: #00FF66 %u.%u km/h#",
            (unsigned int)wth->humidity,
            (unsigned int)(wth->wind_deci / 10U), (unsigned int)(wth->wind_deci % 10U));
    }
    else
    {
        lv_obj_t * lbl_mode = lv_label_create(card);
        lv_obj_set_style_text_color(lbl_mode, lv_color_hex(0x90A4AE), 0);
        lv_obj_set_width(lbl_mode, 290);
        lv_obj_set_pos(lbl_mode, 0, 12);
        lv_obj_set_style_text_align(lbl_mode, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_text(lbl_mode, esp_online ? "No Internet Weather (Local Sensors)" : "Local Onboard Sensors");
    }

    s_ss_lbl_temps = lv_label_create(card);
    lv_label_set_recolor(s_ss_lbl_temps, true);
    lv_obj_set_style_text_color(s_ss_lbl_temps, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_width(s_ss_lbl_temps, 290);
    lv_obj_set_pos(s_ss_lbl_temps, 0, (esp_online && wth->valid) ? 72 : 46);
    lv_obj_set_style_text_align(s_ss_lbl_temps, LV_TEXT_ALIGN_CENTER, 0);

    bool ext_ok = false;
    int32_t ext_dc = TempSensor_GetCachedExtDeciC(&ext_ok);
    int32_t mcu_dc = TempSensor_ReadMcuDeciC();
    s_ss_last_temp_tick = HAL_GetTick();
    if (ext_ok)
    {
        lv_label_set_text_fmt(s_ss_lbl_temps,
            "Room: #FFAE00 %s%ld.%ld C#   MCU: #00FF66 %s%ld.%ld C#",
            (ext_dc < 0) ? "-" : "+", (long)(abs(ext_dc) / 10), (long)(abs(ext_dc) % 10),
            (mcu_dc < 0) ? "-" : "+", (long)(abs(mcu_dc) / 10), (long)(abs(mcu_dc) % 10));
    }
    else
    {
        lv_label_set_text_fmt(s_ss_lbl_temps,
            "Room: #90A4AE N/A#   MCU: #00FF66 %s%ld.%ld C#",
            (mcu_dc < 0) ? "-" : "+", (long)(abs(mcu_dc) / 10), (long)(abs(mcu_dc) % 10));
    }

    lv_group_t * grp = lv_group_get_default();
    if (grp != NULL)
    {
        lv_group_add_obj(grp, ovl);
        lv_group_focus_obj(ovl);
    }
}
