#include "ui_internal.h"
#include "app_loader.h"
#include "audio_player.h"
#include "beeper.h"
#include "ccmram.h"
#include "fatfs.h"
#include "memory_map.h"
#include "sdcard_fatfs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern IWDG_HandleTypeDef hiwdg;

#define EXT_TEXT_PREVIEW_BUF  ((char *)MM_EXT_TEXT_PREVIEW)
#define EXT_TEXT_PREVIEW_SIZE MM_EXT_TEXT_PREVIEW_SIZE

/* File Explorer widgets & static buffers (zero stack usage) */
static lv_obj_t *file_list_obj      = NULL;
static lv_obj_t *s_editor_ta        = NULL;
static lv_obj_t *s_editor_kb        = NULL;
static lv_obj_t *s_editor_save_lbl  = NULL;
static lv_obj_t *s_fname_status_lbl = NULL;
static lv_obj_t *s_ext_btns[6]      = {NULL};

CCMRAM_BUF static char s_editor_path[STORAGE_MAX_PATH_LEN];
static bool            s_editor_dirty = false;
CCMRAM_BUF static char s_action_file_path[STORAGE_MAX_PATH_LEN];
CCMRAM_BUF static char s_action_file_name[STORAGE_MAX_NAME_LEN];
CCMRAM_BUF static char s_clip_path[STORAGE_MAX_PATH_LEN];
CCMRAM_BUF static char s_clip_name[STORAGE_MAX_NAME_LEN];
static bool            s_clip_is_cut      = false;
static uint8_t         s_fname_mode       = 0U;
static uint8_t         s_selected_ext_idx = 0U;
static char            s_orig_rename_ext[12];
CCMRAM_BUF static char s_clicked_item[STORAGE_MAX_NAME_LEN];
CCMRAM_BUF static char s_next_path[STORAGE_MAX_PATH_LEN];
CCMRAM_BUF static char s_title_buf[STORAGE_MAX_PATH_LEN + 16U];
CCMRAM_BUF static char s_preview_path[STORAGE_MAX_PATH_LEN];

void UI_Files_ResetPointers(void)
{
    file_list_obj      = NULL;
    s_editor_ta        = NULL;
    s_editor_kb        = NULL;
    s_editor_save_lbl  = NULL;
    s_fname_status_lbl = NULL;
    memset(s_ext_btns, 0, sizeof(s_ext_btns));
}

/* ==========================================================================
 * 3. File Explorer Screen (+ BMP Image Viewer & TXT Text Viewer!)
 * ========================================================================== */

static void close_preview_cb(lv_event_t * e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED ||
        (lv_event_get_code(e) == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC))
    {
        Beeper_Click();
        g_ui_pending_screen = (int8_t)UI_SCREEN_FILES;
    }
}

static void set_wallpaper_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        g_ui_pending_screen = (int8_t)UI_SCREEN_FILES;
        return;
    }
    if (code != LV_EVENT_CLICKED)
    {
        return;
    }

    lv_obj_t * lbl = lv_obj_get_child(lv_event_get_target(e), 0);
    if (UI_WallpaperSaveConfig(s_preview_path))
    {
        strncpy(g_ui_wallpaper_path, s_preview_path, sizeof(g_ui_wallpaper_path) - 1U);
        g_ui_wallpaper_path[sizeof(g_ui_wallpaper_path) - 1U] = '\0';
        Beeper_Click();
        if (lbl != NULL) lv_label_set_text(lbl, LV_SYMBOL_OK " Wallpaper");
    }
    else
    {
        Beeper_ErrorAlert();
        if (lbl != NULL) lv_label_set_text(lbl, LV_SYMBOL_WARNING " Failed");
    }
}

static void Open_Image_Preview(const char *fatfs_path)
{
    lv_group_t * grp = lv_group_get_default();
    if (grp != NULL) lv_group_remove_all_objs(grp);

    file_list_obj = NULL;
    lv_obj_clean(g_ui_workspace);

    bool decoded = false;
    lv_obj_t * img = lv_img_create(g_ui_workspace);
    if (UI_SetImageFromSD(img, fatfs_path))
    {
        lv_obj_center(img);
        decoded = true;
    }
    else
    {
        lv_obj_del(img);
        lv_obj_t * err_lbl = lv_label_create(g_ui_workspace);
        lv_obj_set_style_text_color(err_lbl, lv_color_hex(0xFF5555), 0);
        lv_obj_set_style_text_align(err_lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_text_fmt(err_lbl, "Cannot decode image:\n%s", fatfs_path);
        lv_obj_center(err_lbl);
    }

    lv_obj_t * btn_close = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_close, 70, 26);
    lv_obj_align(btn_close, LV_ALIGN_TOP_LEFT, 6, 6);
    lv_obj_t * lbl = lv_label_create(btn_close);
    lv_label_set_text(lbl, LV_SYMBOL_LEFT " Back");
    lv_obj_center(lbl);

    lv_obj_add_event_cb(btn_close, close_preview_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_close, close_preview_cb, LV_EVENT_KEY, NULL);
    if (grp != NULL) lv_group_add_obj(grp, btn_close);

    /* BMP is the only format the home screen can decode at 320x216 */
    if (decoded && UI_EndsWithIgnoreCase(fatfs_path, ".bmp"))
    {
        strncpy(s_preview_path, (fatfs_path[0] == '/') ? (fatfs_path + 1) : fatfs_path, sizeof(s_preview_path) - 1U);
        s_preview_path[sizeof(s_preview_path) - 1U] = '\0';

        lv_obj_t * btn_wall = lv_btn_create(g_ui_workspace);
        lv_obj_set_size(btn_wall, 110, 26);
        lv_obj_align(btn_wall, LV_ALIGN_TOP_RIGHT, -6, 6);
        lv_obj_t * lbl_wall = lv_label_create(btn_wall);
        lv_label_set_text(lbl_wall, LV_SYMBOL_IMAGE " Set Wall");
        lv_obj_center(lbl_wall);

        lv_obj_add_event_cb(btn_wall, set_wallpaper_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_add_event_cb(btn_wall, set_wallpaper_cb, LV_EVENT_KEY, NULL);
        if (grp != NULL) lv_group_add_obj(grp, btn_wall);
    }
}

static void Editor_SetKeyboardVisible(bool visible)
{
    if (s_editor_ta == NULL || s_editor_kb == NULL)
    {
        return;
    }

    if (visible)
    {
        lv_obj_clear_flag(s_editor_kb, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_size(s_editor_ta, 308, 76);
    }
    else
    {
        lv_obj_add_flag(s_editor_kb, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_size(s_editor_ta, 308, 178);
    }

    /* Keep focus on textarea so cursor stays active when using on-screen keyboard */
    lv_group_t * grp = lv_group_get_default();
    if (grp != NULL)
    {
        lv_group_focus_obj(s_editor_ta);
    }
    lv_obj_add_state(s_editor_ta, LV_STATE_FOCUSED);
}

static bool Editor_SaveCurrentFile(void)
{
    if (s_editor_ta == NULL || s_editor_path[0] == '\0')
    {
        return false;
    }

    const char *txt = lv_textarea_get_text(s_editor_ta);
    if (txt == NULL)
    {
        return false;
    }

    UINT bw = 0;
    UINT len = (UINT)strlen(txt);

    if (f_open(&g_ui_fil, s_editor_path, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
    {
        Beeper_ErrorAlert();
        if (s_editor_save_lbl != NULL)
        {
            lv_label_set_text(s_editor_save_lbl, LV_SYMBOL_WARNING " Err");
        }
        return false;
    }

    FRESULT res = f_write(&g_ui_fil, txt, len, &bw);
    (void)f_close(&g_ui_fil);

    if (res != FR_OK || bw != len)
    {
        Beeper_ErrorAlert();
        if (s_editor_save_lbl != NULL)
        {
            lv_label_set_text(s_editor_save_lbl, LV_SYMBOL_WARNING " Err");
        }
        return false;
    }

    s_editor_dirty = false;
    if (s_editor_save_lbl != NULL)
    {
        lv_label_set_text(s_editor_save_lbl, LV_SYMBOL_OK " OK");
    }
    return true;
}

static void editor_ta_event_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t * ta = lv_event_get_target(e);

    if (code == LV_EVENT_SCROLL_BEGIN)
    {
        /* Disable scroll animation on the textarea so cursor movement never causes vertical bounce */
        lv_anim_t * a = (lv_anim_t *)lv_event_get_param(e);
        if (a != NULL)
        {
            a->time        = 0;
            a->start_value = a->end_value;
        }
    }
    else if (code == LV_EVENT_INSERT)
    {
        const char *ins = (const char *)lv_event_get_param(e);
        if (ins != NULL && ((uint8_t)ins[0] == LV_KEY_ESC))
        {
            lv_textarea_set_insert_replace(ta, "");
        }
    }
    else if (code == LV_EVENT_VALUE_CHANGED)
    {
        if (!s_editor_dirty)
        {
            s_editor_dirty = true;
            if (s_editor_save_lbl != NULL)
            {
                lv_label_set_text(s_editor_save_lbl, LV_SYMBOL_SAVE " Save");
            }
        }
    }
    else if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        if (s_editor_kb != NULL && !lv_obj_has_flag(s_editor_kb, LV_OBJ_FLAG_HIDDEN))
        {
            Editor_SetKeyboardVisible(false);
        }
        else
        {
            g_ui_pending_screen = (int8_t)UI_SCREEN_FILES;
        }
    }
}

static void editor_kb_event_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL)
    {
        Beeper_Click();
        Editor_SetKeyboardVisible(false);
    }
}

static void editor_toggle_kbd_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        g_ui_pending_screen = (int8_t)UI_SCREEN_FILES;
        return;
    }
    if (code != LV_EVENT_CLICKED || s_editor_kb == NULL)
    {
        return;
    }

    Beeper_Click();
    bool currently_hidden = lv_obj_has_flag(s_editor_kb, LV_OBJ_FLAG_HIDDEN);
    Editor_SetKeyboardVisible(currently_hidden);
}

static void editor_save_btn_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        g_ui_pending_screen = (int8_t)UI_SCREEN_FILES;
        return;
    }
    if (code != LV_EVENT_CLICKED)
    {
        return;
    }

    if (Editor_SaveCurrentFile())
    {
        Beeper_Beep(15);
    }
}

static void editor_run_btn_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        g_ui_pending_screen = (int8_t)UI_SCREEN_FILES;
        return;
    }
    if (code != LV_EVENT_CLICKED)
    {
        return;
    }

    Beeper_Click();
    if (s_editor_dirty)
    {
        (void)Editor_SaveCurrentFile();
    }

    if (!AppLoader_LoadAndRunScript(s_editor_path))
    {
        UI_ShowAppLoadError();
    }
}

static void Open_Text_Preview(const char *fatfs_path)
{
    UINT br = 0;
    const char *clean_path = (fatfs_path[0] == '/') ? (fatfs_path + 1) : fatfs_path;

    strncpy(s_editor_path, clean_path, sizeof(s_editor_path) - 1U);
    s_editor_path[sizeof(s_editor_path) - 1U] = '\0';
    s_editor_dirty = false;

    memset(EXT_TEXT_PREVIEW_BUF, 0, EXT_TEXT_PREVIEW_SIZE);
    if (f_open(&g_ui_fil, clean_path, FA_READ) == FR_OK)
    {
        (void)f_read(&g_ui_fil, EXT_TEXT_PREVIEW_BUF, EXT_TEXT_PREVIEW_SIZE - 1U, &br);
        f_close(&g_ui_fil);
        /* Normalize CRLF -> LF in-place so LVGL does not draw box glyphs for '\r' */
        uint32_t w = 0U;
        for (uint32_t r = 0U; r < br; r++)
        {
            if (EXT_TEXT_PREVIEW_BUF[r] != '\r')
            {
                EXT_TEXT_PREVIEW_BUF[w++] = EXT_TEXT_PREVIEW_BUF[r];
            }
        }
        EXT_TEXT_PREVIEW_BUF[w] = '\0';
    }
    else
    {
        snprintf(EXT_TEXT_PREVIEW_BUF, EXT_TEXT_PREVIEW_SIZE, "// Cannot open %s\n", clean_path);
    }

    bool is_c_script = UI_EndsWithIgnoreCase(clean_path, ".c");

    lv_group_t * grp = lv_group_get_default();
    if (grp != NULL) lv_group_remove_all_objs(grp);

    file_list_obj     = NULL;
    s_editor_ta       = NULL;
    s_editor_kb       = NULL;
    s_editor_save_lbl = NULL;
    lv_obj_clean(g_ui_workspace);

    /* Top toolbar: [< Back] [Filename] [Kbd] [Save] [Run (for .c)] */
    lv_obj_t * btn_close = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_close, 54, 24);
    lv_obj_set_pos(btn_close, 6, 4);
    lv_obj_t * lbl = lv_label_create(btn_close);
    lv_label_set_text(lbl, LV_SYMBOL_LEFT " Back");
    lv_obj_center(lbl);

    const char *short_name = strrchr(clean_path, '/');
    short_name = (short_name != NULL) ? (short_name + 1) : clean_path;

    lv_obj_t * title_lbl = lv_label_create(g_ui_workspace);
    lv_obj_set_style_text_color(title_lbl, lv_color_hex(g_ui_themes[g_ui_theme_id % UI_THEME_COUNT].title_col), 0);
    lv_obj_set_pos(title_lbl, 64, 8);
    lv_obj_set_width(title_lbl, is_c_script ? 92 : 144);
    lv_label_set_long_mode(title_lbl, LV_LABEL_LONG_DOT);
    lv_label_set_text(title_lbl, short_name);

    int16_t kbd_x  = is_c_script ? 158 : 210;
    int16_t save_x = is_c_script ? 204 : 256;

    lv_obj_t * btn_kbd = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_kbd, 42, 24);
    lv_obj_set_pos(btn_kbd, kbd_x, 4);
    lv_obj_set_style_bg_color(btn_kbd, lv_color_hex(0x37474F), 0);
    lv_obj_t * lbl_kbd = lv_label_create(btn_kbd);
    lv_label_set_text(lbl_kbd, LV_SYMBOL_KEYBOARD);
    lv_obj_center(lbl_kbd);
    lv_obj_add_event_cb(btn_kbd, editor_toggle_kbd_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_kbd, editor_toggle_kbd_cb, LV_EVENT_KEY, NULL);

    lv_obj_t * btn_save = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_save, 58, 24);
    lv_obj_set_pos(btn_save, save_x, 4);
    lv_obj_set_style_bg_color(btn_save, lv_color_hex(0x0277BD), 0);
    s_editor_save_lbl = lv_label_create(btn_save);
    lv_label_set_text(s_editor_save_lbl, LV_SYMBOL_SAVE " Save");
    lv_obj_center(s_editor_save_lbl);
    lv_obj_add_event_cb(btn_save, editor_save_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_save, editor_save_btn_cb, LV_EVENT_KEY, NULL);

    lv_obj_t * btn_run = NULL;
    if (is_c_script)
    {
        btn_run = lv_btn_create(g_ui_workspace);
        lv_obj_set_size(btn_run, 48, 24);
        lv_obj_set_pos(btn_run, 266, 4);
        lv_obj_set_style_bg_color(btn_run, lv_color_hex(0x00A859), 0);
        lv_obj_t * lbl_run = lv_label_create(btn_run);
        lv_label_set_text(lbl_run, LV_SYMBOL_PLAY " Run");
        lv_obj_center(lbl_run);
        lv_obj_add_event_cb(btn_run, editor_run_btn_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_add_event_cb(btn_run, editor_run_btn_cb, LV_EVENT_KEY, NULL);
    }

    /* Multi-line Editable Textarea */
    uint32_t accent_hex = g_ui_themes[g_ui_theme_id % UI_THEME_COUNT].title_col;
    s_editor_ta = lv_textarea_create(g_ui_workspace);
    lv_obj_set_size(s_editor_ta, 308, 178);
    lv_obj_set_pos(s_editor_ta, 6, 32);
    lv_textarea_set_one_line(s_editor_ta, false);
    lv_obj_set_scroll_dir(s_editor_ta, LV_DIR_VER);
    lv_obj_set_style_bg_color(s_editor_ta, lv_color_hex(0x0E131D), 0);
    lv_obj_set_style_text_color(s_editor_ta, lv_color_hex(0xE8F0FE), 0);
    lv_obj_set_style_border_color(s_editor_ta, lv_color_hex(0x2A3950), 0);
    lv_obj_set_style_border_color(s_editor_ta, lv_color_hex(accent_hex), LV_STATE_FOCUSED);
    lv_obj_set_style_pad_all(s_editor_ta, 6, 0);

    /* High-visibility block cursor (visible regardless of focus state) */
    lv_obj_set_style_bg_color(s_editor_ta, lv_color_hex(accent_hex), LV_PART_CURSOR | LV_STATE_DEFAULT);
    lv_obj_set_style_bg_opa(s_editor_ta, LV_OPA_70, LV_PART_CURSOR | LV_STATE_DEFAULT);
    lv_obj_set_style_text_color(s_editor_ta, lv_color_hex(0x000000), LV_PART_CURSOR | LV_STATE_DEFAULT);
    lv_obj_set_style_border_width(s_editor_ta, 2, LV_PART_CURSOR | LV_STATE_DEFAULT);
    lv_obj_set_style_border_side(s_editor_ta, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR | LV_STATE_DEFAULT);
    lv_obj_set_style_border_color(s_editor_ta, lv_color_hex(0xFFFFFF), LV_PART_CURSOR | LV_STATE_DEFAULT);
    lv_obj_set_style_anim_time(s_editor_ta, 450, LV_PART_CURSOR | LV_STATE_DEFAULT);

    lv_obj_set_style_bg_color(s_editor_ta, lv_color_hex(accent_hex), LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_bg_opa(s_editor_ta, LV_OPA_80, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_text_color(s_editor_ta, lv_color_hex(0x000000), LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(s_editor_ta, 2, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_side(s_editor_ta, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_color(s_editor_ta, lv_color_hex(0xFFFFFF), LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_anim_time(s_editor_ta, 450, LV_PART_CURSOR | LV_STATE_FOCUSED);

    /* Load text at once BEFORE setting max_length (otherwise LVGL inserts char-by-char and scrolls to bottom!) */
    lv_textarea_set_text(s_editor_ta, EXT_TEXT_PREVIEW_BUF);
    lv_textarea_set_max_length(s_editor_ta, EXT_TEXT_PREVIEW_SIZE - 1U);
    lv_textarea_set_cursor_pos(s_editor_ta, 0);
    lv_obj_scroll_to(s_editor_ta, 0, 0, LV_ANIM_OFF);
    lv_textarea_set_cursor_click_pos(s_editor_ta, true);
    lv_obj_add_event_cb(s_editor_ta, editor_ta_event_cb, LV_EVENT_ALL, NULL);

    /* On-Screen Touch Keyboard (hidden by default; toggled via [Kbd] button) */
    s_editor_kb = lv_keyboard_create(g_ui_workspace);
    lv_obj_set_size(s_editor_kb, 312, 102);
    lv_obj_align(s_editor_kb, LV_ALIGN_BOTTOM_MID, 0, -2);
    lv_keyboard_set_textarea(s_editor_kb, s_editor_ta);
    lv_obj_add_flag(s_editor_kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_editor_kb, editor_kb_event_cb, LV_EVENT_ALL, NULL);

    lv_obj_add_event_cb(btn_close, close_preview_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_close, close_preview_cb, LV_EVENT_KEY, NULL);

    if (grp != NULL)
    {
        lv_group_add_obj(grp, s_editor_ta);
        lv_group_add_obj(grp, btn_close);
        lv_group_add_obj(grp, btn_kbd);
        lv_group_add_obj(grp, btn_save);
        if (btn_run != NULL) lv_group_add_obj(grp, btn_run);
        lv_group_focus_obj(s_editor_ta);
    }
}

#define SUPPORTED_CREATE_EXT_COUNT 6U
static const char * const s_create_exts[SUPPORTED_CREATE_EXT_COUNT] = {
    ".c", ".txt", ".h", ".md", ".ini", ".cfg"
};

static const char * const s_supported_exts[] = {
    ".c", ".txt", ".h", ".md", ".ini", ".cfg", ".log",
    ".bin", ".bmp", ".png", ".jpg", ".sjpg"
};

typedef enum {
    FNAME_MODE_NEW_FILE = 0,
    FNAME_MODE_RENAME_FILE,
    FNAME_MODE_NEW_DIR,
    FNAME_MODE_RENAME_DIR
} Fname_DialogMode_t;

static void Open_File_Action_Menu(const char *rel_path, const char *item_name);
static void Open_File_Name_Dialog(Fname_DialogMode_t mode);
static void Open_Delete_Confirm_Dialog(void);

static bool Is_Supported_File_Ext(const char *filename)
{
    for (size_t i = 0U; i < sizeof(s_supported_exts) / sizeof(s_supported_exts[0]); i++)
    {
        if (UI_EndsWithIgnoreCase(filename, s_supported_exts[i]))
        {
            return true;
        }
    }
    return false;
}

static const char *Get_Current_Rel_Dir(void)
{
    if (g_dir_cache.path[0] == '\0' ||
        (g_dir_cache.path[0] == '/' && g_dir_cache.path[1] == '\0'))
    {
        return "";
    }
    return (g_dir_cache.path[0] == '/') ? (g_dir_cache.path + 1) : g_dir_cache.path;
}

static void Update_Ext_Buttons_Style(void)
{
    uint32_t accent_hex = g_ui_themes[g_ui_theme_id % UI_THEME_COUNT].title_col;
    for (uint8_t i = 0U; i < SUPPORTED_CREATE_EXT_COUNT; i++)
    {
        if (s_ext_btns[i] == NULL) continue;
        bool sel = (i == s_selected_ext_idx);
        lv_obj_set_style_bg_color(s_ext_btns[i], lv_color_hex(sel ? accent_hex : 0x252F48U), 0);
        lv_obj_t *lbl = lv_obj_get_child(s_ext_btns[i], 0);
        if (lbl != NULL)
        {
            lv_obj_set_style_text_color(lbl, lv_color_hex(sel ? 0x000000U : 0xE0E0E0U), 0);
        }
    }
}

static void fname_ext_btn_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        g_ui_pending_screen = (int8_t)UI_SCREEN_FILES;
        return;
    }
    if (code != LV_EVENT_CLICKED)
    {
        return;
    }

    uint8_t idx = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx < SUPPORTED_CREATE_EXT_COUNT)
    {
        Beeper_Click();
        s_selected_ext_idx = idx;
        Update_Ext_Buttons_Style();
        if (s_fname_status_lbl != NULL)
        {
            lv_obj_set_style_text_color(s_fname_status_lbl, lv_color_hex(0x90A4AE), 0);
            lv_label_set_text_fmt(s_fname_status_lbl, "Selected extension: %s", s_create_exts[idx]);
        }
    }
}

static void fname_toggle_kbd_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        g_ui_pending_screen = (int8_t)UI_SCREEN_FILES;
        return;
    }
    if (code != LV_EVENT_CLICKED || s_editor_kb == NULL || s_editor_ta == NULL)
    {
        return;
    }

    Beeper_Click();
    if (lv_obj_has_flag(s_editor_kb, LV_OBJ_FLAG_HIDDEN))
    {
        lv_obj_clear_flag(s_editor_kb, LV_OBJ_FLAG_HIDDEN);
    }
    else
    {
        lv_obj_add_flag(s_editor_kb, LV_OBJ_FLAG_HIDDEN);
    }
    lv_group_t *grp = lv_group_get_default();
    if (grp != NULL) lv_group_focus_obj(s_editor_ta);
    lv_obj_add_state(s_editor_ta, LV_STATE_FOCUSED);
}

static void fname_confirm_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        g_ui_pending_screen = (int8_t)UI_SCREEN_FILES;
        return;
    }
    if (code != LV_EVENT_CLICKED && code != LV_EVENT_READY)
    {
        return;
    }
    if (s_editor_ta == NULL)
    {
        return;
    }

    const char *raw = lv_textarea_get_text(s_editor_ta);
    while (raw != NULL && *raw == ' ') raw++;

    if (raw == NULL || raw[0] == '\0' || strcmp(raw, ".") == 0 || strcmp(raw, "..") == 0)
    {
        Beeper_ErrorAlert();
        if (s_fname_status_lbl != NULL)
        {
            lv_obj_set_style_text_color(s_fname_status_lbl, lv_color_hex(0xFF5555), 0);
            lv_label_set_text(s_fname_status_lbl, "Error: Enter a valid name!");
        }
        return;
    }

    /* Reject forbidden FAT characters */
    for (const char *p = raw; *p != '\0'; p++)
    {
        char ch = *p;
        if (ch == '/' || ch == '\\' || ch == ':' || ch == '*' ||
            ch == '?' || ch == '"'  || ch == '<' || ch == '>' || ch == '|')
        {
            Beeper_ErrorAlert();
            if (s_fname_status_lbl != NULL)
            {
                lv_obj_set_style_text_color(s_fname_status_lbl, lv_color_hex(0xFF5555), 0);
                lv_label_set_text(s_fname_status_lbl, "Invalid char in name!");
            }
            return;
        }
    }

    const char *dir = Get_Current_Rel_Dir();

    /* Directory Creation or Directory Rename */
    if (s_fname_mode == (uint8_t)FNAME_MODE_NEW_DIR ||
        s_fname_mode == (uint8_t)FNAME_MODE_RENAME_DIR)
    {
        char folder_name[STORAGE_MAX_NAME_LEN];
        snprintf(folder_name, sizeof(folder_name), "%.48s", raw);

        if (s_fname_mode == (uint8_t)FNAME_MODE_NEW_DIR)
        {
            if (dir[0] == '\0')
            {
                snprintf(s_next_path, sizeof(s_next_path), "%s", folder_name);
            }
            else
            {
                snprintf(s_next_path, sizeof(s_next_path), "%.60s/%.48s", dir, folder_name);
            }

            if (f_stat(s_next_path, &g_ui_fno) == FR_OK)
            {
                Beeper_ErrorAlert();
                if (s_fname_status_lbl != NULL)
                {
                    lv_obj_set_style_text_color(s_fname_status_lbl, lv_color_hex(0xFF5555), 0);
                    lv_label_set_text(s_fname_status_lbl, "Folder already exists!");
                }
                return;
            }

            if (f_mkdir(s_next_path) != FR_OK)
            {
                Beeper_ErrorAlert();
                if (s_fname_status_lbl != NULL)
                {
                    lv_obj_set_style_text_color(s_fname_status_lbl, lv_color_hex(0xFF5555), 0);
                    lv_label_set_text(s_fname_status_lbl, "SD mkdir failed!");
                }
                return;
            }

            Beeper_Beep(15);
            g_ui_pending_screen = (int8_t)UI_SCREEN_FILES;
            return;
        }
        else
        {
            /* Rename current folder (dir is e.g. "games/sub" or "sub") */
            char parent_rel[STORAGE_MAX_PATH_LEN];
            strncpy(parent_rel, dir, sizeof(parent_rel) - 1U);
            parent_rel[sizeof(parent_rel) - 1U] = '\0';
            char *slash = strrchr(parent_rel, '/');
            if (slash != NULL)
            {
                *slash = '\0';
                snprintf(s_next_path, sizeof(s_next_path), "%.60s/%.48s", parent_rel, folder_name);
            }
            else
            {
                snprintf(s_next_path, sizeof(s_next_path), "%s", folder_name);
            }

            if (strcmp(dir, s_next_path) == 0)
            {
                Beeper_Click();
                g_ui_pending_screen = (int8_t)UI_SCREEN_FILES;
                return;
            }
            if (f_stat(s_next_path, &g_ui_fno) == FR_OK)
            {
                Beeper_ErrorAlert();
                if (s_fname_status_lbl != NULL)
                {
                    lv_obj_set_style_text_color(s_fname_status_lbl, lv_color_hex(0xFF5555), 0);
                    lv_label_set_text(s_fname_status_lbl, "Folder already exists!");
                }
                return;
            }
            if (f_rename(dir, s_next_path) != FR_OK)
            {
                Beeper_ErrorAlert();
                if (s_fname_status_lbl != NULL)
                {
                    lv_obj_set_style_text_color(s_fname_status_lbl, lv_color_hex(0xFF5555), 0);
                    lv_label_set_text(s_fname_status_lbl, "SD Rename failed!");
                }
                return;
            }

            snprintf(g_dir_cache.path, sizeof(g_dir_cache.path), "/%.120s", s_next_path);
            Beeper_Beep(15);
            g_ui_pending_screen = (int8_t)UI_SCREEN_FILES;
            return;
        }
    }

    char final_name[STORAGE_MAX_NAME_LEN];
    const char *dot = strrchr(raw, '.');
    if (dot != NULL && dot != raw && dot[1] != '\0')
    {
        /* User explicitly typed an extension: verify it is supported */
        if (!Is_Supported_File_Ext(raw))
        {
            Beeper_ErrorAlert();
            if (s_fname_status_lbl != NULL)
            {
                lv_obj_set_style_text_color(s_fname_status_lbl, lv_color_hex(0xFF5555), 0);
                lv_label_set_text(s_fname_status_lbl, "Unsupported ext! Use .c .txt .h .md .ini .cfg");
            }
            return;
        }
        snprintf(final_name, sizeof(final_name), "%.60s", raw);
    }
    else
    {
        /* Append selected extension (or original binary/image extension when renaming) */
        const char *ext = (s_selected_ext_idx < SUPPORTED_CREATE_EXT_COUNT)
                          ? s_create_exts[s_selected_ext_idx]
                          : ((s_orig_rename_ext[0] != '\0') ? s_orig_rename_ext : ".c");
        size_t stem_len = (dot == raw) ? 0U : ((dot != NULL) ? (size_t)(dot - raw) : strlen(raw));
        if (stem_len == 0U || stem_len > 48U) stem_len = (stem_len == 0U) ? 1U : 48U;
        snprintf(final_name, sizeof(final_name), "%.*s%s", (int)stem_len, raw, ext);
    }

    if (dir[0] == '\0')
    {
        snprintf(s_next_path, sizeof(s_next_path), "%s", final_name);
    }
    else
    {
        snprintf(s_next_path, sizeof(s_next_path), "%.60s/%.50s", dir, final_name);
    }

    if (s_fname_mode == (uint8_t)FNAME_MODE_RENAME_FILE)
    {
        if (strcmp(s_action_file_path, s_next_path) == 0)
        {
            Beeper_Click();
            g_ui_pending_screen = (int8_t)UI_SCREEN_FILES;
            return;
        }
        if (f_stat(s_next_path, &g_ui_fno) == FR_OK)
        {
            Beeper_ErrorAlert();
            if (s_fname_status_lbl != NULL)
            {
                lv_obj_set_style_text_color(s_fname_status_lbl, lv_color_hex(0xFF5555), 0);
                lv_label_set_text(s_fname_status_lbl, "File already exists!");
            }
            return;
        }
        if (f_rename(s_action_file_path, s_next_path) != FR_OK)
        {
            Beeper_ErrorAlert();
            if (s_fname_status_lbl != NULL)
            {
                lv_obj_set_style_text_color(s_fname_status_lbl, lv_color_hex(0xFF5555), 0);
                lv_label_set_text(s_fname_status_lbl, "SD Rename failed!");
            }
            return;
        }
        if (strcmp(s_clip_path, s_action_file_path) == 0)
        {
            strncpy(s_clip_path, s_next_path, sizeof(s_clip_path) - 1U);
            strncpy(s_clip_name, final_name, sizeof(s_clip_name) - 1U);
        }
        Beeper_Beep(15);
        g_ui_pending_screen = (int8_t)UI_SCREEN_FILES;
        return;
    }

    /* Create New File */
    if (f_stat(s_next_path, &g_ui_fno) == FR_OK)
    {
        Beeper_ErrorAlert();
        if (s_fname_status_lbl != NULL)
        {
            lv_obj_set_style_text_color(s_fname_status_lbl, lv_color_hex(0xFF5555), 0);
            lv_label_set_text(s_fname_status_lbl, "File already exists!");
        }
        return;
    }

    static const char s_starter_c[] =
        "// C-Script Template\n"
        "void main() {\n"
        "    int x = 150, y = 110;\n"
        "    while (1) {\n"
        "        int k = input_poll();\n"
        "        if (input_pressed(KEY_EXIT)) break;\n"
        "        if (k & KEY_LEFT)  x -= 3;\n"
        "        if (k & KEY_RIGHT) x += 3;\n"
        "        if (k & KEY_UP)    y -= 3;\n"
        "        if (k & KEY_DOWN)  y += 3;\n"
        "        clear_screen(COLOR_DARK_BG);\n"
        "        draw_text(8, 8, \"C-SCRIPT EDITOR\", COLOR_CYAN, COLOR_DARK_BG, 1);\n"
        "        fill_rect(x, y, 20, 20, COLOR_NEON_GREEN);\n"
        "        sleep_ms(16);\n"
        "    }\n"
        "}\n";

    static const char s_starter_h[] =
        "#ifndef USER_HEADER_H\n"
        "#define USER_HEADER_H\n\n"
        "// Constants & declarations\n\n"
        "#endif\n";

    UINT bw = 0;
    if (f_open(&g_ui_fil, s_next_path, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
    {
        Beeper_ErrorAlert();
        if (s_fname_status_lbl != NULL)
        {
            lv_obj_set_style_text_color(s_fname_status_lbl, lv_color_hex(0xFF5555), 0);
            lv_label_set_text(s_fname_status_lbl, "SD Write failed!");
        }
        return;
    }

    if (UI_EndsWithIgnoreCase(final_name, ".c"))
    {
        (void)f_write(&g_ui_fil, s_starter_c, (UINT)(sizeof(s_starter_c) - 1U), &bw);
    }
    else if (UI_EndsWithIgnoreCase(final_name, ".h"))
    {
        (void)f_write(&g_ui_fil, s_starter_h, (UINT)(sizeof(s_starter_h) - 1U), &bw);
    }
    (void)f_close(&g_ui_fil);

    Beeper_Beep(15);
    Open_Text_Preview(s_next_path);
}

static void Open_File_Name_Dialog(Fname_DialogMode_t mode)
{
    s_fname_mode = (uint8_t)mode;
    s_orig_rename_ext[0] = '\0';
    bool is_dir_mode = (mode == FNAME_MODE_NEW_DIR || mode == FNAME_MODE_RENAME_DIR);
    bool is_rename   = (mode == FNAME_MODE_RENAME_FILE || mode == FNAME_MODE_RENAME_DIR);

    char default_stem[STORAGE_MAX_NAME_LEN];
    const char *dir = Get_Current_Rel_Dir();

    if (mode == FNAME_MODE_RENAME_FILE)
    {
        strncpy(default_stem, s_action_file_name, sizeof(default_stem) - 1U);
        default_stem[sizeof(default_stem) - 1U] = '\0';
        char *dot = strrchr(default_stem, '.');
        s_selected_ext_idx = SUPPORTED_CREATE_EXT_COUNT; /* Custom/original ext unless matched */
        if (dot != NULL && dot != default_stem)
        {
            strncpy(s_orig_rename_ext, dot, sizeof(s_orig_rename_ext) - 1U);
            s_orig_rename_ext[sizeof(s_orig_rename_ext) - 1U] = '\0';
            for (uint8_t i = 0U; i < SUPPORTED_CREATE_EXT_COUNT; i++)
            {
                if (UI_EndsWithIgnoreCase(default_stem, s_create_exts[i]))
                {
                    s_selected_ext_idx = i;
                    break;
                }
            }
            *dot = '\0';
        }
        else
        {
            s_selected_ext_idx = 0U;
        }
    }
    else if (mode == FNAME_MODE_RENAME_DIR)
    {
        const char *leaf = strrchr(dir, '/');
        leaf = (leaf != NULL) ? (leaf + 1) : dir;
        strncpy(default_stem, leaf, sizeof(default_stem) - 1U);
        default_stem[sizeof(default_stem) - 1U] = '\0';
        s_selected_ext_idx = 0U;
    }
    else if (mode == FNAME_MODE_NEW_DIR)
    {
        s_selected_ext_idx = 0U;
        for (uint32_t n = 1U; n <= 99U; n++)
        {
            snprintf(default_stem, sizeof(default_stem), "folder_%lu", (unsigned long)n);
            if (dir[0] == '\0')
            {
                snprintf(s_next_path, sizeof(s_next_path), "%s", default_stem);
            }
            else
            {
                snprintf(s_next_path, sizeof(s_next_path), "%.60s/%s", dir, default_stem);
            }
            if (f_stat(s_next_path, &g_ui_fno) != FR_OK)
            {
                break;
            }
        }
    }
    else
    {
        s_selected_ext_idx = 0U; /* .c by default */
        for (uint32_t n = 1U; n <= 99U; n++)
        {
            snprintf(default_stem, sizeof(default_stem), "script_%lu", (unsigned long)n);
            if (dir[0] == '\0')
            {
                snprintf(s_next_path, sizeof(s_next_path), "%s.c", default_stem);
            }
            else
            {
                snprintf(s_next_path, sizeof(s_next_path), "%.60s/%s.c", dir, default_stem);
            }
            if (f_stat(s_next_path, &g_ui_fno) != FR_OK)
            {
                break;
            }
        }
    }

    lv_group_t *grp = lv_group_get_default();
    if (grp != NULL) lv_group_remove_all_objs(grp);

    file_list_obj      = NULL;
    s_editor_ta        = NULL;
    s_editor_kb        = NULL;
    s_editor_save_lbl  = NULL;
    s_fname_status_lbl = NULL;
    memset(s_ext_btns, 0, sizeof(s_ext_btns));
    lv_obj_clean(g_ui_workspace);

    uint32_t accent_hex = g_ui_themes[g_ui_theme_id % UI_THEME_COUNT].title_col;

    /* Top bar: [< Back] [Title] [Kbd] [Create / Rename] */
    lv_obj_t *btn_back = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_back, 58, 24);
    lv_obj_set_pos(btn_back, 6, 4);
    lv_obj_t *lbl_b = lv_label_create(btn_back);
    lv_label_set_text(lbl_b, LV_SYMBOL_LEFT " Back");
    lv_obj_center(lbl_b);
    lv_obj_add_event_cb(btn_back, close_preview_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_back, close_preview_cb, LV_EVENT_KEY, NULL);

    const char *dlg_title = "Create New File";
    if (mode == FNAME_MODE_RENAME_FILE)     dlg_title = "Rename File";
    else if (mode == FNAME_MODE_NEW_DIR)    dlg_title = "New Folder";
    else if (mode == FNAME_MODE_RENAME_DIR) dlg_title = "Rename Folder";

    lv_obj_t *title_lbl = lv_label_create(g_ui_workspace);
    lv_obj_set_style_text_color(title_lbl, lv_color_hex(accent_hex), 0);
    lv_obj_set_pos(title_lbl, 70, 8);
    lv_label_set_text(title_lbl, dlg_title);

    lv_obj_t *btn_kbd = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_kbd, 42, 24);
    lv_obj_set_pos(btn_kbd, 198, 4);
    lv_obj_set_style_bg_color(btn_kbd, lv_color_hex(0x37474F), 0);
    lv_obj_t *lbl_kbd = lv_label_create(btn_kbd);
    lv_label_set_text(lbl_kbd, LV_SYMBOL_KEYBOARD);
    lv_obj_center(lbl_kbd);
    lv_obj_add_event_cb(btn_kbd, fname_toggle_kbd_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_kbd, fname_toggle_kbd_cb, LV_EVENT_KEY, NULL);

    lv_obj_t *btn_ok = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_ok, 70, 24);
    lv_obj_set_pos(btn_ok, 244, 4);
    lv_obj_set_style_bg_color(btn_ok, lv_color_hex(0x00A859), 0);
    lv_obj_t *lbl_ok = lv_label_create(btn_ok);
    lv_label_set_text(lbl_ok, is_rename ? (LV_SYMBOL_OK " Save") : (LV_SYMBOL_OK " Create"));
    lv_obj_center(lbl_ok);
    lv_obj_add_event_cb(btn_ok, fname_confirm_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_ok, fname_confirm_cb, LV_EVENT_KEY, NULL);

    /* One-line Filename Input */
    s_editor_ta = lv_textarea_create(g_ui_workspace);
    lv_obj_set_size(s_editor_ta, 308, 34);
    lv_obj_set_pos(s_editor_ta, 6, 32);
    lv_textarea_set_one_line(s_editor_ta, true);
    lv_obj_set_style_bg_color(s_editor_ta, lv_color_hex(0x0E131D), 0);
    lv_obj_set_style_text_color(s_editor_ta, lv_color_hex(0xE8F0FE), 0);
    lv_obj_set_style_border_color(s_editor_ta, lv_color_hex(0x2A3950), 0);
    lv_obj_set_style_border_color(s_editor_ta, lv_color_hex(accent_hex), LV_STATE_FOCUSED);
    UI_StyleEditorCursor(s_editor_ta, accent_hex);
    lv_textarea_set_text(s_editor_ta, default_stem);
    lv_textarea_set_max_length(s_editor_ta, 48U);
    lv_textarea_set_cursor_pos(s_editor_ta, LV_TEXTAREA_CURSOR_LAST);
    lv_obj_add_event_cb(s_editor_ta, editor_ta_event_cb, LV_EVENT_ALL, NULL);
    lv_obj_add_event_cb(s_editor_ta, fname_confirm_cb, LV_EVENT_READY, NULL);

    if (!is_dir_mode)
    {
        /* Supported Extension Selector Buttons (.c .txt .h .md .ini .cfg) */
        for (uint8_t i = 0U; i < SUPPORTED_CREATE_EXT_COUNT; i++)
        {
            lv_obj_t *ebtn = lv_btn_create(g_ui_workspace);
            lv_obj_set_size(ebtn, 48, 22);
            lv_obj_set_pos(ebtn, (int16_t)(6 + i * 51), 70);
            lv_obj_t *elbl = lv_label_create(ebtn);
            lv_label_set_text(elbl, s_create_exts[i]);
            lv_obj_center(elbl);
            lv_obj_add_event_cb(ebtn, fname_ext_btn_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
            lv_obj_add_event_cb(ebtn, fname_ext_btn_cb, LV_EVENT_KEY, NULL);
            s_ext_btns[i] = ebtn;
        }
        Update_Ext_Buttons_Style();
    }

    s_fname_status_lbl = lv_label_create(g_ui_workspace);
    lv_obj_set_style_text_color(s_fname_status_lbl, lv_color_hex(0x90A4AE), 0);
    lv_obj_set_pos(s_fname_status_lbl, 8, is_dir_mode ? 76 : 95);
    if (is_dir_mode)
    {
        lv_label_set_text_fmt(s_fname_status_lbl, "Parent folder: %s", g_dir_cache.path);
    }
    else if (s_selected_ext_idx < SUPPORTED_CREATE_EXT_COUNT)
    {
        lv_label_set_text_fmt(s_fname_status_lbl, "Selected extension: %s", s_create_exts[s_selected_ext_idx]);
    }
    else
    {
        lv_label_set_text_fmt(s_fname_status_lbl, "Keep ext %s (or pick above)", s_orig_rename_ext);
    }

    /* On-screen keyboard (visible by default for quick touch naming; hides on OK/ESC) */
    s_editor_kb = lv_keyboard_create(g_ui_workspace);
    lv_obj_set_size(s_editor_kb, 312, 98);
    lv_obj_align(s_editor_kb, LV_ALIGN_BOTTOM_MID, 0, -2);
    lv_keyboard_set_textarea(s_editor_kb, s_editor_ta);
    lv_obj_add_event_cb(s_editor_kb, editor_kb_event_cb, LV_EVENT_ALL, NULL);

    if (grp != NULL)
    {
        /* Focus order left-to-right, top-to-bottom */
        lv_group_add_obj(grp, s_editor_ta);
        if (!is_dir_mode)
        {
            for (uint8_t i = 0U; i < SUPPORTED_CREATE_EXT_COUNT; i++)
            {
                lv_group_add_obj(grp, s_ext_btns[i]);
            }
        }
        lv_group_add_obj(grp, btn_back);
        lv_group_add_obj(grp, btn_kbd);
        lv_group_add_obj(grp, btn_ok);
        lv_group_focus_obj(s_editor_ta);
    }
}

static bool Copy_File_On_SD(const char *src_path, const char *dst_path)
{
    UINT br = 0U;
    UINT bw = 0U;

    if (f_open(&g_ui_fil, src_path, FA_READ) != FR_OK)
    {
        return false;
    }
    if (f_open(&g_ui_fil_dst, dst_path, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
    {
        (void)f_close(&g_ui_fil);
        return false;
    }

    bool ok = true;
    for (;;)
    {
        HAL_IWDG_Refresh(&hiwdg);
        if (f_read(&g_ui_fil, EXT_TEXT_PREVIEW_BUF, EXT_TEXT_PREVIEW_SIZE, &br) != FR_OK)
        {
            ok = false;
            break;
        }
        if (br == 0U)
        {
            break;
        }
        if (f_write(&g_ui_fil_dst, EXT_TEXT_PREVIEW_BUF, br, &bw) != FR_OK || bw != br)
        {
            ok = false;
            break;
        }
    }

    (void)f_close(&g_ui_fil_dst);
    (void)f_close(&g_ui_fil);
    return ok;
}

static void Paste_Clipboard_In_Current_Dir(void)
{
    if (s_clip_path[0] == '\0' || s_clip_name[0] == '\0')
    {
        return;
    }

    const char *dir = Get_Current_Rel_Dir();
    if (dir[0] == '\0')
    {
        snprintf(s_next_path, sizeof(s_next_path), "%s", s_clip_name);
    }
    else
    {
        snprintf(s_next_path, sizeof(s_next_path), "%.60s/%.50s", dir, s_clip_name);
    }

    if (s_clip_is_cut)
    {
        /* Move file */
        if (strcmp(s_clip_path, s_next_path) != 0)
        {
            if (f_stat(s_next_path, &g_ui_fno) == FR_OK)
            {
                (void)f_unlink(s_next_path);
            }
            if (f_rename(s_clip_path, s_next_path) != FR_OK)
            {
                Beeper_ErrorAlert();
                return;
            }
        }
        s_clip_path[0] = '\0';
        s_clip_name[0] = '\0';
        s_clip_is_cut  = false;
        Beeper_Beep(15);
        OSTasks_RequestDirList(g_dir_cache.path[0] != '\0' ? g_dir_cache.path : "/");
    }
    else
    {
        /* Copy file (if pasting in the same folder where src == dst, generate copy_<name>) */
        if (strcmp(s_clip_path, s_next_path) == 0)
        {
            for (uint32_t n = 1U; n <= 99U; n++)
            {
                if (dir[0] == '\0')
                {
                    snprintf(s_next_path, sizeof(s_next_path), "copy%lu_%.45s", (unsigned long)n, s_clip_name);
                }
                else
                {
                    snprintf(s_next_path, sizeof(s_next_path), "%.55s/copy%lu_%.45s", dir, (unsigned long)n, s_clip_name);
                }
                if (f_stat(s_next_path, &g_ui_fno) != FR_OK)
                {
                    break;
                }
            }
        }

        if (Copy_File_On_SD(s_clip_path, s_next_path))
        {
            Beeper_Beep(15);
            OSTasks_RequestDirList(g_dir_cache.path[0] != '\0' ? g_dir_cache.path : "/");
        }
        else
        {
            Beeper_ErrorAlert();
        }
    }
}

static void delete_confirm_btn_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        Open_File_Action_Menu(s_action_file_path, s_action_file_name);
        return;
    }
    if (code != LV_EVENT_CLICKED)
    {
        return;
    }

    uint32_t confirm = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (confirm == 1U)
    {
        if (f_unlink(s_action_file_path) == FR_OK)
        {
            if (strcmp(s_clip_path, s_action_file_path) == 0)
            {
                s_clip_path[0] = '\0';
                s_clip_name[0] = '\0';
            }
            Beeper_Beep(15);
        }
        else
        {
            Beeper_ErrorAlert();
        }
        g_ui_pending_screen = (int8_t)UI_SCREEN_FILES;
    }
    else
    {
        Beeper_Click();
        Open_File_Action_Menu(s_action_file_path, s_action_file_name);
    }
}

static void Open_Delete_Confirm_Dialog(void)
{
    lv_group_t *grp = lv_group_get_default();
    if (grp != NULL) lv_group_remove_all_objs(grp);

    file_list_obj = NULL;
    lv_obj_clean(g_ui_workspace);

    lv_obj_t *panel = lv_obj_create(g_ui_workspace);
    lv_obj_set_size(panel, 296, 168);
    lv_obj_align(panel, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(panel, lv_color_hex(0x1A1016), 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(0xFF4444), 0);
    lv_obj_set_style_border_width(panel, 2, 0);

    lv_obj_t *lbl = lv_label_create(panel);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(lbl, 268);
    lv_label_set_text_fmt(lbl, LV_SYMBOL_WARNING " Delete file permanently?\n\n%s", s_action_file_name);
    lv_obj_align(lbl, LV_ALIGN_TOP_MID, 0, 12);

    lv_obj_t *btn_cancel = lv_btn_create(panel);
    lv_obj_set_size(btn_cancel, 120, 36);
    lv_obj_align(btn_cancel, LV_ALIGN_BOTTOM_LEFT, 8, -8);
    lv_obj_set_style_bg_color(btn_cancel, lv_color_hex(0x37474F), 0);
    lv_obj_t *lbl_c = lv_label_create(btn_cancel);
    lv_label_set_text(lbl_c, LV_SYMBOL_CLOSE " Cancel");
    lv_obj_center(lbl_c);
    lv_obj_add_event_cb(btn_cancel, delete_confirm_btn_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)0U);
    lv_obj_add_event_cb(btn_cancel, delete_confirm_btn_cb, LV_EVENT_KEY, NULL);

    lv_obj_t *btn_del = lv_btn_create(panel);
    lv_obj_set_size(btn_del, 120, 36);
    lv_obj_align(btn_del, LV_ALIGN_BOTTOM_RIGHT, -8, -8);
    lv_obj_set_style_bg_color(btn_del, lv_color_hex(0xC62828), 0);
    lv_obj_t *lbl_d = lv_label_create(btn_del);
    lv_label_set_text(lbl_d, LV_SYMBOL_TRASH " Delete");
    lv_obj_center(lbl_d);
    lv_obj_add_event_cb(btn_del, delete_confirm_btn_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)1U);
    lv_obj_add_event_cb(btn_del, delete_confirm_btn_cb, LV_EVENT_KEY, NULL);

    if (grp != NULL)
    {
        lv_group_add_obj(grp, btn_cancel);
        lv_group_add_obj(grp, btn_del);
        lv_group_focus_obj(btn_cancel);
    }
}

typedef enum {
    FILE_ACT_OPEN = 1,
    FILE_ACT_RUN_SCRIPT,
    FILE_ACT_RENAME,
    FILE_ACT_COPY,
    FILE_ACT_MOVE,
    FILE_ACT_DELETE,
    FILE_ACT_AUDIO_PLAY,
    FILE_ACT_AUDIO_PAUSE,
    FILE_ACT_AUDIO_STOP
} File_Action_t;

static void file_action_btn_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        g_ui_pending_screen = (int8_t)UI_SCREEN_FILES;
        return;
    }
    if (code != LV_EVENT_CLICKED)
    {
        return;
    }

    File_Action_t act = (File_Action_t)(uintptr_t)lv_event_get_user_data(e);
    Beeper_Click();

    switch (act)
    {
        case FILE_ACT_RUN_SCRIPT:
            if (!AppLoader_LoadAndRunScript(s_action_file_path))
            {
                UI_ShowAppLoadError();
            }
            break;

        case FILE_ACT_OPEN:
            if (UI_EndsWithIgnoreCase(s_action_file_name, ".bmp") ||
                UI_EndsWithIgnoreCase(s_action_file_name, ".png") ||
                UI_EndsWithIgnoreCase(s_action_file_name, ".jpg") ||
                UI_EndsWithIgnoreCase(s_action_file_name, ".sjpg"))
            {
                Open_Image_Preview(s_action_file_path);
            }
            else if (UI_EndsWithIgnoreCase(s_action_file_name, ".bin"))
            {
                if (!AppLoader_LoadAndRun(s_action_file_path))
                {
                    UI_ShowAppLoadError();
                }
            }
            else
            {
                Open_Text_Preview(s_action_file_path);
            }
            break;

        case FILE_ACT_RENAME:
            Open_File_Name_Dialog(FNAME_MODE_RENAME_FILE);
            break;

        case FILE_ACT_COPY:
            strncpy(s_clip_path, s_action_file_path, sizeof(s_clip_path) - 1U);
            s_clip_path[sizeof(s_clip_path) - 1U] = '\0';
            strncpy(s_clip_name, s_action_file_name, sizeof(s_clip_name) - 1U);
            s_clip_name[sizeof(s_clip_name) - 1U] = '\0';
            s_clip_is_cut = false;
            g_ui_pending_screen = (int8_t)UI_SCREEN_FILES;
            break;

        case FILE_ACT_MOVE:
            strncpy(s_clip_path, s_action_file_path, sizeof(s_clip_path) - 1U);
            s_clip_path[sizeof(s_clip_path) - 1U] = '\0';
            strncpy(s_clip_name, s_action_file_name, sizeof(s_clip_name) - 1U);
            s_clip_name[sizeof(s_clip_name) - 1U] = '\0';
            s_clip_is_cut = true;
            g_ui_pending_screen = (int8_t)UI_SCREEN_FILES;
            break;

        case FILE_ACT_DELETE:
            Open_Delete_Confirm_Dialog();
            break;

        case FILE_ACT_AUDIO_PLAY:
            if (!AudioPlayer_Play(s_action_file_path))
            {
                Beeper_ErrorAlert();
            }
            break;

        case FILE_ACT_AUDIO_PAUSE:
            AudioPlayer_TogglePause();
            break;

        case FILE_ACT_AUDIO_STOP:
            AudioPlayer_Stop();
            break;

        default:
            break;
    }
}

static lv_obj_t *Create_Action_Btn(lv_obj_t *parent, int16_t x, int16_t y, int16_t w, int16_t h,
                                   const char *text, uint32_t bg_hex, File_Action_t act)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg_hex), 0);
    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_center(lbl);
    lv_obj_add_event_cb(btn, file_action_btn_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)act);
    lv_obj_add_event_cb(btn, file_action_btn_cb, LV_EVENT_KEY, NULL);
    return btn;
}

static void Open_File_Action_Menu(const char *rel_path, const char *item_name)
{
    strncpy(s_action_file_path, rel_path, sizeof(s_action_file_path) - 1U);
    s_action_file_path[sizeof(s_action_file_path) - 1U] = '\0';
    strncpy(s_action_file_name, item_name, sizeof(s_action_file_name) - 1U);
    s_action_file_name[sizeof(s_action_file_name) - 1U] = '\0';

    uint32_t fsize = 0U;
    if (f_stat(s_action_file_path, &g_ui_fno) == FR_OK)
    {
        fsize = (uint32_t)g_ui_fno.fsize;
    }

    lv_group_t *grp = lv_group_get_default();
    if (grp != NULL) lv_group_remove_all_objs(grp);

    file_list_obj = NULL;
    lv_obj_clean(g_ui_workspace);

    /* Top bar: [< Back] + File Name & Size */
    lv_obj_t *btn_back = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn_back, 64, 26);
    lv_obj_set_pos(btn_back, 8, 6);
    lv_obj_t *lbl_b = lv_label_create(btn_back);
    lv_label_set_text(lbl_b, LV_SYMBOL_LEFT " Back");
    lv_obj_center(lbl_b);
    lv_obj_add_event_cb(btn_back, close_preview_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn_back, close_preview_cb, LV_EVENT_KEY, NULL);

    lv_obj_t *info_lbl = lv_label_create(g_ui_workspace);
    lv_obj_set_style_text_color(info_lbl, lv_color_hex(g_ui_themes[g_ui_theme_id % UI_THEME_COUNT].title_col), 0);
    lv_obj_set_pos(info_lbl, 80, 4);
    lv_obj_set_width(info_lbl, 232);
    lv_label_set_long_mode(info_lbl, LV_LABEL_LONG_DOT);
    lv_label_set_text_fmt(info_lbl, "%s (%lu B)\n/%s", item_name, (unsigned long)fsize, s_action_file_path);

    bool is_c   = UI_EndsWithIgnoreCase(item_name, ".c");
    bool is_bin = UI_EndsWithIgnoreCase(item_name, ".bin");
    bool is_img = UI_EndsWithIgnoreCase(item_name, ".bmp") ||
                  UI_EndsWithIgnoreCase(item_name, ".png") ||
                  UI_EndsWithIgnoreCase(item_name, ".jpg") ||
                  UI_EndsWithIgnoreCase(item_name, ".sjpg");

    lv_obj_t *btn_primary1 = NULL;
    lv_obj_t *btn_primary2 = NULL;
    lv_obj_t *btn_primary3 = NULL;

    if (AudioPlayer_IsAudioFile(item_name))
    {
        btn_primary1 = Create_Action_Btn(g_ui_workspace, 8,   44, 96, 38, LV_SYMBOL_PLAY " Play",   0x00A859, FILE_ACT_AUDIO_PLAY);
        btn_primary2 = Create_Action_Btn(g_ui_workspace, 112, 44, 96, 38, LV_SYMBOL_PAUSE " Pause", 0x0277BD, FILE_ACT_AUDIO_PAUSE);
        btn_primary3 = Create_Action_Btn(g_ui_workspace, 216, 44, 96, 38, LV_SYMBOL_STOP " Stop",   0x455A64, FILE_ACT_AUDIO_STOP);
    }
    else if (is_c)
    {
        btn_primary1 = Create_Action_Btn(g_ui_workspace, 8,   44, 148, 38, LV_SYMBOL_PLAY " Run Script", 0x00A859, FILE_ACT_RUN_SCRIPT);
        btn_primary2 = Create_Action_Btn(g_ui_workspace, 164, 44, 148, 38, LV_SYMBOL_EDIT " Edit Code",  0x0277BD, FILE_ACT_OPEN);
    }
    else if (is_bin)
    {
        btn_primary1 = Create_Action_Btn(g_ui_workspace, 8, 44, 304, 38, LV_SYMBOL_PLAY " Launch App", 0x00A859, FILE_ACT_OPEN);
    }
    else if (is_img)
    {
        btn_primary1 = Create_Action_Btn(g_ui_workspace, 8, 44, 304, 38, LV_SYMBOL_IMAGE " View Image", 0x0277BD, FILE_ACT_OPEN);
    }
    else
    {
        btn_primary1 = Create_Action_Btn(g_ui_workspace, 8, 44, 304, 38, LV_SYMBOL_EDIT " Edit Text", 0x0277BD, FILE_ACT_OPEN);
    }

    lv_obj_t *btn_ren  = Create_Action_Btn(g_ui_workspace, 8,   92,  148, 36, "Rename",                  0x455A64, FILE_ACT_RENAME);
    lv_obj_t *btn_copy = Create_Action_Btn(g_ui_workspace, 164, 92,  148, 36, LV_SYMBOL_COPY " Copy",    0x00695C, FILE_ACT_COPY);
    lv_obj_t *btn_move = Create_Action_Btn(g_ui_workspace, 8,   136, 148, 36, LV_SYMBOL_CUT " Move",     0xE65100, FILE_ACT_MOVE);
    lv_obj_t *btn_del  = Create_Action_Btn(g_ui_workspace, 164, 136, 148, 36, LV_SYMBOL_TRASH " Delete", 0xC62828, FILE_ACT_DELETE);

    if (grp != NULL)
    {
        /* Strict left-to-right, top-to-bottom order; focus primary action first */
        lv_group_add_obj(grp, btn_back);
        if (btn_primary1 != NULL) lv_group_add_obj(grp, btn_primary1);
        if (btn_primary2 != NULL) lv_group_add_obj(grp, btn_primary2);
        if (btn_primary3 != NULL) lv_group_add_obj(grp, btn_primary3);
        lv_group_add_obj(grp, btn_ren);
        lv_group_add_obj(grp, btn_copy);
        lv_group_add_obj(grp, btn_move);
        lv_group_add_obj(grp, btn_del);
        if (btn_primary1 != NULL) lv_group_focus_obj(btn_primary1);
    }
}

static void file_list_btn_event_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t * obj = lv_event_get_target(e);

    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        g_ui_pending_screen = (int8_t)UI_SCREEN_HOME;
        return;
    }

    if (code == LV_EVENT_CLICKED && file_list_obj != NULL && obj != NULL)
    {
        const char * raw_name = lv_list_get_btn_text(file_list_obj, obj);
        if (raw_name == NULL) return;

        strncpy(s_clicked_item, raw_name, sizeof(s_clicked_item) - 1U);
        s_clicked_item[sizeof(s_clicked_item) - 1U] = '\0';

        Beeper_Click();

        if (strcmp(s_clicked_item, "[ Home Screen ]") == 0)
        {
            UIManager_ShowScreen(UI_SCREEN_HOME);
            return;
        }

        if (strcmp(s_clicked_item, "[ + New File... ]") == 0)
        {
            Open_File_Name_Dialog(FNAME_MODE_NEW_FILE);
            return;
        }

        if (strcmp(s_clicked_item, "[ + New Folder... ]") == 0)
        {
            Open_File_Name_Dialog(FNAME_MODE_NEW_DIR);
            return;
        }

        if (strcmp(s_clicked_item, "[ Rename Current Folder ]") == 0)
        {
            Open_File_Name_Dialog(FNAME_MODE_RENAME_DIR);
            return;
        }

        if (strcmp(s_clicked_item, "[ Delete Empty Folder ]") == 0)
        {
            const char *cur_rel = Get_Current_Rel_Dir();
            if (cur_rel[0] != '\0' && f_unlink(cur_rel) == FR_OK)
            {
                Beeper_Beep(15);
                strncpy(s_next_path, g_dir_cache.path, sizeof(s_next_path) - 1U);
                s_next_path[sizeof(s_next_path) - 1U] = '\0';
                char *last_slash = strrchr(s_next_path, '/');
                if (last_slash == NULL || last_slash == s_next_path)
                {
                    OSTasks_RequestDirList("/");
                }
                else
                {
                    *last_slash = '\0';
                    OSTasks_RequestDirList(s_next_path);
                }
            }
            else
            {
                Beeper_ErrorAlert();
            }
            return;
        }

        if (strncmp(s_clicked_item, "[ Paste ", 8) == 0)
        {
            Paste_Clipboard_In_Current_Dir();
            return;
        }

        if (strcmp(s_clicked_item, "[ Cancel Clipboard ]") == 0)
        {
            s_clip_path[0] = '\0';
            s_clip_name[0] = '\0';
            s_clip_is_cut  = false;
            UI_Files_PopulateFromCache();
            return;
        }

        if (strcmp(s_clicked_item, ".. (Up)") == 0)
        {
            strncpy(s_next_path, g_dir_cache.path, sizeof(s_next_path) - 1U);
            s_next_path[sizeof(s_next_path) - 1U] = '\0';
            char *last_slash = strrchr(s_next_path, '/');
            if (last_slash == NULL || last_slash == s_next_path)
            {
                OSTasks_RequestDirList("/");
            }
            else
            {
                *last_slash = '\0';
                OSTasks_RequestDirList(s_next_path);
            }
            return;
        }

        for (uint32_t i = 0; i < g_dir_cache.count; i++)
        {
            if (strcmp(g_dir_cache.items[i].name, s_clicked_item) == 0)
            {
                if (g_dir_cache.items[i].is_dir)
                {
                    if (strcmp(g_dir_cache.path, "/") == 0)
                    {
                        snprintf(s_next_path, sizeof(s_next_path), "/%s", s_clicked_item);
                    }
                    else
                    {
                        snprintf(s_next_path, sizeof(s_next_path), "%.60s/%.50s", g_dir_cache.path, s_clicked_item);
                    }
                    OSTasks_RequestDirList(s_next_path);
                    return;
                }
                break;
            }
        }

        /* Build relative path for selected file and open File Action Menu */
        const char *dir = Get_Current_Rel_Dir();
        if (dir[0] == '\0')
        {
            snprintf(s_next_path, sizeof(s_next_path), "%s", s_clicked_item);
        }
        else
        {
            snprintf(s_next_path, sizeof(s_next_path), "%.60s/%.50s", dir, s_clicked_item);
        }

        Open_File_Action_Menu(s_next_path, s_clicked_item);
    }
}

void UI_Files_BuildScreen(void)
{
    file_list_obj = lv_list_create(g_ui_workspace);
    lv_obj_set_size(file_list_obj, 308, 204);
    lv_obj_align(file_list_obj, LV_ALIGN_CENTER, 0, 0);

    lv_list_add_text(file_list_obj, "Scanning SD card...");
    OSTasks_RequestDirList(g_dir_cache.path[0] != '\0' ? g_dir_cache.path : "/");
}

void UI_Files_PopulateFromCache(void)
{
    if (file_list_obj == NULL) return;

    lv_group_t * grp = lv_group_get_default();
    if (grp != NULL) lv_group_remove_all_objs(grp);

    lv_obj_clean(file_list_obj);

    lv_obj_t * home_btn = lv_list_add_btn(file_list_obj, LV_SYMBOL_HOME, "[ Home Screen ]");
    lv_obj_add_event_cb(home_btn, file_list_btn_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(home_btn, file_list_btn_event_cb, LV_EVENT_KEY, NULL);
    if (grp != NULL) lv_group_add_obj(grp, home_btn);

    if (g_dir_cache.io_success)
    {
        lv_obj_t * new_btn = lv_list_add_btn(file_list_obj, LV_SYMBOL_PLUS, "[ + New File... ]");
        lv_obj_add_event_cb(new_btn, file_list_btn_event_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_add_event_cb(new_btn, file_list_btn_event_cb, LV_EVENT_KEY, NULL);
        if (grp != NULL) lv_group_add_obj(grp, new_btn);

        lv_obj_t * dir_btn = lv_list_add_btn(file_list_obj, LV_SYMBOL_DIRECTORY, "[ + New Folder... ]");
        lv_obj_add_event_cb(dir_btn, file_list_btn_event_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_add_event_cb(dir_btn, file_list_btn_event_cb, LV_EVENT_KEY, NULL);
        if (grp != NULL) lv_group_add_obj(grp, dir_btn);

        if (s_clip_path[0] != '\0')
        {
            char paste_label[STORAGE_MAX_NAME_LEN + 24U];
            snprintf(paste_label, sizeof(paste_label), "[ Paste (%s): %.36s ]",
                     s_clip_is_cut ? "Move" : "Copy", s_clip_name);
            lv_obj_t * paste_btn = lv_list_add_btn(file_list_obj, LV_SYMBOL_PASTE, paste_label);
            lv_obj_add_event_cb(paste_btn, file_list_btn_event_cb, LV_EVENT_CLICKED, NULL);
            lv_obj_add_event_cb(paste_btn, file_list_btn_event_cb, LV_EVENT_KEY, NULL);
            if (grp != NULL) lv_group_add_obj(grp, paste_btn);

            lv_obj_t * cancel_btn = lv_list_add_btn(file_list_obj, LV_SYMBOL_CLOSE, "[ Cancel Clipboard ]");
            lv_obj_add_event_cb(cancel_btn, file_list_btn_event_cb, LV_EVENT_CLICKED, NULL);
            lv_obj_add_event_cb(cancel_btn, file_list_btn_event_cb, LV_EVENT_KEY, NULL);
            if (grp != NULL) lv_group_add_obj(grp, cancel_btn);
        }
    }

    snprintf(s_title_buf, sizeof(s_title_buf), "Folder: %s", g_dir_cache.path);
    lv_list_add_text(file_list_obj, s_title_buf);

    if (!g_dir_cache.io_success)
    {
        lv_list_add_text(file_list_obj, "SD Card Error / Not Mounted");
        return;
    }

    if (strcmp(g_dir_cache.path, "/") != 0)
    {
        lv_obj_t * up_btn = lv_list_add_btn(file_list_obj, LV_SYMBOL_UP, ".. (Up)");
        lv_obj_add_event_cb(up_btn, file_list_btn_event_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_add_event_cb(up_btn, file_list_btn_event_cb, LV_EVENT_KEY, NULL);
        if (grp != NULL) lv_group_add_obj(grp, up_btn);

        lv_obj_t * ren_dir_btn = lv_list_add_btn(file_list_obj, LV_SYMBOL_EDIT, "[ Rename Current Folder ]");
        lv_obj_add_event_cb(ren_dir_btn, file_list_btn_event_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_add_event_cb(ren_dir_btn, file_list_btn_event_cb, LV_EVENT_KEY, NULL);
        if (grp != NULL) lv_group_add_obj(grp, ren_dir_btn);

        if (g_dir_cache.count == 0U)
        {
            lv_obj_t * del_dir_btn = lv_list_add_btn(file_list_obj, LV_SYMBOL_TRASH, "[ Delete Empty Folder ]");
            lv_obj_add_event_cb(del_dir_btn, file_list_btn_event_cb, LV_EVENT_CLICKED, NULL);
            lv_obj_add_event_cb(del_dir_btn, file_list_btn_event_cb, LV_EVENT_KEY, NULL);
            if (grp != NULL) lv_group_add_obj(grp, del_dir_btn);
        }
    }

    for (uint32_t i = 0; i < g_dir_cache.count; i++)
    {
        const char *icon = g_dir_cache.items[i].is_dir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_FILE;
        lv_obj_t * btn = lv_list_add_btn(file_list_obj, icon, g_dir_cache.items[i].name);
        lv_obj_add_event_cb(btn, file_list_btn_event_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_add_event_cb(btn, file_list_btn_event_cb, LV_EVENT_KEY, NULL);
        if (grp != NULL) lv_group_add_obj(grp, btn);
    }
}
