#ifndef UI_INTERNAL_H
#define UI_INTERNAL_H

#ifdef __cplusplus
extern "C" {
#endif

#include "board_config.h"
#include "ff.h"
#include "os_tasks.h"
#include "ui_manager.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Private header shared exclusively by Core/Src/ui_*.c submodules.
 * External callers must include Core/Inc/ui_manager.h only.
 */

#define UI_THEME_COUNT      4U
#define UI_SS_TIMEOUT_COUNT 5U

typedef struct {
    const char *name;
    uint32_t    ws_bg;
    uint32_t    bar_bg;
    uint32_t    title_col;
} UI_Theme_t;

/* ---- Core UI state owned by ui_manager.c ---- */
extern const UI_Theme_t   g_ui_themes[UI_THEME_COUNT];
extern const char * const g_ui_ss_labels[UI_SS_TIMEOUT_COUNT];

extern lv_obj_t   *g_ui_workspace;
extern lv_obj_t   *g_ui_screen_title;
extern UI_Screen_t g_ui_current_screen;
extern int8_t      g_ui_pending_screen;
extern uint8_t     g_ui_home_active_col;
extern uint8_t     g_ui_theme_id;
extern uint8_t     g_ui_ss_timeout_idx;
extern UI_Screen_t g_ui_sound_return;

/* Shared sequential FatFs objects (GuiRenderTask only, saves internal SRAM) */
extern FIL     g_ui_fil;
extern FIL     g_ui_fil_dst;
extern FILINFO g_ui_fno;

extern char g_ui_wallpaper_path[STORAGE_MAX_PATH_LEN];

/* ---- Shared Core Helpers (ui_manager.c) ---- */
void UI_ApplyCurrentTheme(void);
void UI_SettingsSaveToEEPROM(void);
bool UI_LoadBmpToBuffer(const char *fatfs_path, uint16_t *dst_fb, int32_t max_w, int32_t max_h,
                        lv_img_dsc_t *out_dsc);
bool UI_LoadBmpFromFlashToBuffer(const char *flash_path, uint16_t *dst_fb, int32_t max_w, int32_t max_h,
                                 lv_img_dsc_t *out_dsc);
bool UI_EndsWithIgnoreCase(const char *str, const char *suffix);
bool UI_SetImageFromSD(lv_obj_t *img_obj, const char *fatfs_path);
bool UI_WallpaperSaveConfig(const char *path);
void UI_RtcGetDateTime(uint8_t *hours, uint8_t *minutes, uint8_t *seconds);
void UI_RtcGetCalendarDate(uint16_t *year, uint8_t *month, uint8_t *day, uint8_t *weekday);
void UI_RtcSetTimeManual(uint8_t hours, uint8_t minutes);
void UI_GlobalKeyEventCb(lv_event_t *e);
void UI_BtnBackHomeCb(lv_event_t *e);
void UI_Ellipsize(char *dst, size_t dst_size, const char *src, uint32_t max_chars);
void UI_ShowAppLoadError(void);
void UI_StyleEditorCursor(lv_obj_t *ta, uint32_t accent_hex);

/* ---- Module: ui_files.c (SD Explorer, Image/Text Viewer, Code Editor) ---- */
void UI_Files_ResetPointers(void);
void UI_Files_BuildScreen(void);
void UI_Files_PopulateFromCache(void);

/* ---- Module: ui_games.c (Games Launcher Grid) ---- */
void UI_Games_ResetPointers(void);
void UI_Games_BuildScreen(void);
void UI_Games_PopulateGrid(void);

/* ---- Module: ui_media.c (Sound Settings, Media Keys, Music, Radio, Visualizer) ---- */
void UI_Media_ResetPointers(void);
void UI_Media_BuildSoundScreen(void);
void UI_Media_BuildMusicScreen(void);
void UI_Media_BuildRadioScreen(void);
void UI_Media_BuildVisualizerScreen(void);
void UI_Media_KeysProcess(void);
void UI_Media_MusicUpdate(void);
void UI_Media_RadioUpdate(void);
void UI_Media_VisualizerUpdate(void);

/* ---- Module: ui_widgets.c (Weather, Calendar, SpeedTest, Timer) ---- */
void        UI_Widgets_ResetPointers(void);
const char *UI_Weather_WmoDescription(uint8_t wmo);
void        UI_Weather_CreateGraphic(lv_obj_t *parent, int16_t x, int16_t y, uint8_t wmo, bool allow_sd_bmp);
void        UI_Widgets_BuildWeatherScreen(void);
void        UI_Widgets_BuildCalendarScreen(void);
void        UI_Widgets_BuildSpeedTestScreen(void);
void        UI_Widgets_BuildTimerScreen(void);
void        UI_Widgets_TimerUpdate(void);
void        UI_Widgets_FormatTimerTile(char *out, size_t out_size);

/* ---- Module: ui_settings.c (Settings, Touch Calibration, Wi-Fi, SysInfo) ---- */
void UI_Settings_ResetPointers(void);
void UI_Settings_OnThemeChanged(void);
void UI_Settings_WifiUpdate(void);
void UI_Settings_BuildSettingsScreen(void);
void UI_Settings_BuildWifiScreen(void);
void UI_Settings_BuildSysInfoScreen(void);

/* ---- Module: ui_office.c (Notes, Todo, Calculator, Pomodoro) ---- */
void UI_Office_ResetPointers(void);
void UI_Office_Update(void);
void UI_Office_BuildNotesScreen(void);
void UI_Office_BuildTodoScreen(void);
void UI_Office_BuildCalcScreen(void);
void UI_Office_BuildPomodoroScreen(void);
void UI_Office_FormatNotesTile(char *out, size_t out_size);
void UI_Office_FormatTodoTile(char *out, size_t out_size);
void UI_Office_FormatPomodoroTile(char *out, size_t out_size);

#ifdef __cplusplus
}
#endif

#endif /* UI_INTERNAL_H */
