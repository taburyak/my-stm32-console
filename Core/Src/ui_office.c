#include "ui_internal.h"
#include "audio_player.h"
#include "beeper.h"
#include "ccmram.h"
#include "esp_companion.h"
#include "fatfs.h"
#include "memory_map.h"
#include "sdcard_fatfs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ==========================================================================
 * Office Workspace Module
 *   1. Notes       (SD:/office/notes .txt files, uses MM_EXT_TEXT_PREVIEW 8 KB)
 *   2. Todo List   (SD:/office/todo.txt, Markdown checkbox lines)
 *   3. Calculator  (DEC + HEX programmer mode with live DEC/HEX/BIN view)
 *   4. Pomodoro    (25m / 5m / 15m focus timer + speaker/LED + ESP32 HUD)
 * ========================================================================== */

#define OFFICE_TEXT_BUF      ((char *)MM_EXT_TEXT_PREVIEW)
#define OFFICE_TEXT_BUF_SIZE MM_EXT_TEXT_PREVIEW_SIZE

/* DMA-safe FatFs DIR object in internal SRAM (never CCMRAM) */
static DIR s_office_dir;

static void office_back_to_page_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_CLICKED || (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC))
    {
        Beeper_Click();
        g_ui_home_active_col = 3U;
        g_ui_pending_screen  = (int8_t)UI_SCREEN_HOME;
    }
}

static bool office_ensure_dirs(void)
{
    if (!SDCard_IsMounted())
    {
        return false;
    }
    FRESULT r = f_mkdir(BOARD_SD_OFFICE_DIR);
    if (r != FR_OK && r != FR_EXIST)
    {
        return false;
    }
    r = f_mkdir(BOARD_SD_NOTES_DIR);
    return (r == FR_OK || r == FR_EXIST);
}

static lv_obj_t *office_make_btn(lv_obj_t *parent, int16_t x, int16_t y, int16_t w, int16_t h,
                                 const char *txt, uint32_t bg_hex, lv_event_cb_t cb, void *udata)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_pos(btn, x, y);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
    lv_obj_set_style_radius(btn, 5, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(0x455A64), 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(0xFFFFFF), LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(btn, 2, LV_STATE_FOCUSED);
    lv_obj_set_style_pad_all(btn, 0, 0);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, txt);
    lv_obj_center(lbl);

    if (cb != NULL)
    {
        lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, udata);
        lv_obj_add_event_cb(btn, cb, LV_EVENT_KEY, udata);
    }
    return btn;
}

/* ==========================================================================
 * 1. NOTES (SD:/office/notes .txt files)
 * ========================================================================== */

#define NOTES_MAX_ITEMS 24U
#define NOTES_NAME_MAX  32U

CCMRAM_BUF static char s_notes_names[NOTES_MAX_ITEMS][NOTES_NAME_MAX];
static uint8_t         s_notes_count = 0U;
static bool            s_notes_editing = false;
static bool            s_notes_dirty   = false;
static char            s_note_cur_name[NOTES_NAME_MAX];
static lv_obj_t       *s_note_list     = NULL;
static lv_obj_t       *s_note_ta       = NULL;
static lv_obj_t       *s_note_kb       = NULL;
static lv_obj_t       *s_note_save_lbl = NULL;

static void notes_scan_dir(void)
{
    s_notes_count = 0U;
    if (!SDCard_IsMounted())
    {
        return;
    }
    if (f_opendir(&s_office_dir, BOARD_SD_NOTES_DIR) != FR_OK)
    {
        return;
    }
    while (s_notes_count < NOTES_MAX_ITEMS)
    {
        if (f_readdir(&s_office_dir, &g_ui_fno) != FR_OK || g_ui_fno.fname[0] == '\0')
        {
            break;
        }
        if ((g_ui_fno.fattrib & AM_DIR) != 0U || g_ui_fno.fname[0] == '.')
        {
            continue;
        }
        if (!UI_EndsWithIgnoreCase(g_ui_fno.fname, ".txt"))
        {
            continue;
        }
        snprintf(s_notes_names[s_notes_count], NOTES_NAME_MAX, "%.*s", (int)(NOTES_NAME_MAX - 1U), g_ui_fno.fname);
        s_notes_count++;
    }
    (void)f_closedir(&s_office_dir);
}

static void notes_set_kb_visible(bool visible)
{
    if (s_note_ta == NULL || s_note_kb == NULL)
    {
        return;
    }
    if (visible)
    {
        lv_obj_set_size(s_note_ta, 304, 78);
        lv_obj_clear_flag(s_note_kb, LV_OBJ_FLAG_HIDDEN);
        lv_keyboard_set_textarea(s_note_kb, s_note_ta);
    }
    else
    {
        lv_obj_add_flag(s_note_kb, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_size(s_note_ta, 304, 174);
        lv_group_t *grp = lv_group_get_default();
        if (grp != NULL)
        {
            lv_group_focus_obj(s_note_ta);
        }
    }
}

static bool notes_save_current(void)
{
    if (s_note_ta == NULL || s_note_cur_name[0] == '\0' || !office_ensure_dirs())
    {
        return false;
    }

    char path[64];
    snprintf(path, sizeof(path), "%s/%s", BOARD_SD_NOTES_DIR, s_note_cur_name);

    const char *txt = lv_textarea_get_text(s_note_ta);
    if (txt == NULL)
    {
        txt = "";
    }
    size_t len = strlen(txt);
    if (len >= OFFICE_TEXT_BUF_SIZE)
    {
        len = OFFICE_TEXT_BUF_SIZE - 1U;
    }
    memcpy(OFFICE_TEXT_BUF, txt, len);
    OFFICE_TEXT_BUF[len] = '\0';

    if (f_open(&g_ui_fil, path, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK)
    {
        return false;
    }
    UINT bw = 0U;
    FRESULT fr = FR_OK;
    if (len > 0U)
    {
        fr = f_write(&g_ui_fil, OFFICE_TEXT_BUF, (UINT)len, &bw);
    }
    (void)f_close(&g_ui_fil);

    if (fr != FR_OK || bw != (UINT)len)
    {
        return false;
    }
    s_notes_dirty = false;
    if (s_note_save_lbl != NULL)
    {
        lv_label_set_text(s_note_save_lbl, LV_SYMBOL_OK " Saved");
    }
    return true;
}

static void notes_open_editor(const char *fname, bool is_new)
{
    snprintf(s_note_cur_name, sizeof(s_note_cur_name), "%.*s", (int)(sizeof(s_note_cur_name) - 1U), fname);
    OFFICE_TEXT_BUF[0] = '\0';

    if (!is_new && SDCard_IsMounted())
    {
        char path[64];
        snprintf(path, sizeof(path), "%s/%s", BOARD_SD_NOTES_DIR, s_note_cur_name);
        if (f_open(&g_ui_fil, path, FA_READ) == FR_OK)
        {
            UINT br = 0U;
            if (f_read(&g_ui_fil, OFFICE_TEXT_BUF, OFFICE_TEXT_BUF_SIZE - 1U, &br) == FR_OK)
            {
                OFFICE_TEXT_BUF[br] = '\0';
            }
            (void)f_close(&g_ui_fil);
        }
    }

    s_notes_editing     = true;
    s_notes_dirty       = is_new;
    g_ui_pending_screen = (int8_t)UI_SCREEN_NOTES;
}

static void notes_new_btn_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        office_back_to_page_cb(e);
        return;
    }
    if (code != LV_EVENT_CLICKED)
    {
        return;
    }
    if (!office_ensure_dirs())
    {
        Beeper_ErrorAlert();
        return;
    }
    Beeper_Click();

    char candidate[NOTES_NAME_MAX];
    char full[64];
    for (uint16_t n = 1U; n <= 999U; n++)
    {
        snprintf(candidate, sizeof(candidate), "note_%03u.txt", (unsigned int)n);
        snprintf(full, sizeof(full), "%s/%s", BOARD_SD_NOTES_DIR, candidate);
        if (f_stat(full, &g_ui_fno) != FR_OK)
        {
            notes_open_editor(candidate, true);
            return;
        }
    }
    Beeper_ErrorAlert();
}

static void notes_list_item_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        office_back_to_page_cb(e);
        return;
    }
    if (code != LV_EVENT_CLICKED)
    {
        return;
    }
    uint32_t idx = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx < s_notes_count)
    {
        Beeper_Click();
        notes_open_editor(s_notes_names[idx], false);
    }
}

static void notes_editor_ta_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_VALUE_CHANGED)
    {
        if (!s_notes_dirty)
        {
            s_notes_dirty = true;
            if (s_note_save_lbl != NULL)
            {
                lv_label_set_text(s_note_save_lbl, LV_SYMBOL_SAVE " Save*");
            }
        }
    }
    else if (code == LV_EVENT_KEY)
    {
        uint32_t key = lv_event_get_key(e);
        if (key == LV_KEY_ESC)
        {
            Beeper_Click();
            s_notes_editing     = false;
            g_ui_pending_screen = (int8_t)UI_SCREEN_NOTES;
        }
    }
}

static void notes_editor_kb_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL)
    {
        Beeper_Click();
        notes_set_kb_visible(false);
    }
}

static void notes_editor_action_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        s_notes_editing     = false;
        g_ui_pending_screen = (int8_t)UI_SCREEN_NOTES;
        return;
    }
    if (code != LV_EVENT_CLICKED)
    {
        return;
    }

    uintptr_t act = (uintptr_t)lv_event_get_user_data(e);
    if (act == 1U) /* Save */
    {
        if (notes_save_current())
        {
            Beeper_Click();
        }
        else
        {
            Beeper_ErrorAlert();
        }
    }
    else if (act == 2U) /* Toggle keyboard */
    {
        Beeper_Click();
        bool hidden = (s_note_kb != NULL) && lv_obj_has_flag(s_note_kb, LV_OBJ_FLAG_HIDDEN);
        notes_set_kb_visible(hidden);
    }
    else if (act == 3U) /* Delete */
    {
        char path[64];
        snprintf(path, sizeof(path), "%s/%s", BOARD_SD_NOTES_DIR, s_note_cur_name);
        (void)f_unlink(path);
        Beeper_Click();
        s_notes_editing     = false;
        g_ui_pending_screen = (int8_t)UI_SCREEN_NOTES;
    }
    else if (act == 4U) /* Back to list */
    {
        Beeper_Click();
        s_notes_editing     = false;
        g_ui_pending_screen = (int8_t)UI_SCREEN_NOTES;
    }
}

void UI_Office_FormatNotesTile(char *out, size_t out_size)
{
    if (!SDCard_IsMounted())
    {
        snprintf(out, out_size, "#00E5FF " LV_SYMBOL_EDIT " Notes#\n#FFFFFF Quick Pad#\n#90A4AE No SD card#");
        return;
    }
    notes_scan_dir();
    snprintf(out, out_size, "#00E5FF " LV_SYMBOL_EDIT " Notes#\n#FFFFFF %u note%s#\n#90A4AE /office/notes#",
             (unsigned int)s_notes_count, (s_notes_count == 1U) ? "" : "s");
}

void UI_Office_BuildNotesScreen(void)
{
    uint32_t    accent = g_ui_themes[g_ui_theme_id % UI_THEME_COUNT].title_col;
    lv_group_t *grp    = lv_group_get_default();

    if (s_notes_editing)
    {
        lv_label_set_text_fmt(g_ui_screen_title, "Note: %s", s_note_cur_name);

        lv_obj_t *b_save = office_make_btn(g_ui_workspace, 8, 4, 78, 24,
                                           s_notes_dirty ? LV_SYMBOL_SAVE " Save*" : LV_SYMBOL_SAVE " Save",
                                           0x00695C, notes_editor_action_cb, (void *)1U);
        s_note_save_lbl  = lv_obj_get_child(b_save, 0);

        lv_obj_t *b_kbd  = office_make_btn(g_ui_workspace, 90, 4, 68, 24, LV_SYMBOL_KEYBOARD " Kbd",
                                           0x0277BD, notes_editor_action_cb, (void *)2U);
        lv_obj_t *b_del  = office_make_btn(g_ui_workspace, 162, 4, 68, 24, LV_SYMBOL_TRASH " Del",
                                           0x8E2424, notes_editor_action_cb, (void *)3U);
        lv_obj_t *b_list = office_make_btn(g_ui_workspace, 234, 4, 78, 24, LV_SYMBOL_LEFT " List",
                                           0x37474F, notes_editor_action_cb, (void *)4U);

        s_note_ta = lv_textarea_create(g_ui_workspace);
        lv_obj_set_pos(s_note_ta, 8, 32);
        lv_obj_set_size(s_note_ta, 304, 174);
        lv_textarea_set_max_length(s_note_ta, OFFICE_TEXT_BUF_SIZE - 1U);
        lv_textarea_set_text(s_note_ta, OFFICE_TEXT_BUF);
        lv_obj_set_style_bg_color(s_note_ta, lv_color_hex(0x0D131F), 0);
        lv_obj_set_style_text_color(s_note_ta, lv_color_hex(0xECEFF1), 0);
        lv_obj_set_style_border_color(s_note_ta, lv_color_hex(accent), 0);
        lv_obj_set_style_border_width(s_note_ta, 1, 0);
        lv_obj_set_style_pad_all(s_note_ta, 6, 0);
        UI_StyleEditorCursor(s_note_ta, accent);
        lv_obj_add_event_cb(s_note_ta, notes_editor_ta_cb, LV_EVENT_VALUE_CHANGED, NULL);
        lv_obj_add_event_cb(s_note_ta, notes_editor_ta_cb, LV_EVENT_KEY, NULL);

        s_note_kb = lv_keyboard_create(g_ui_workspace);
        lv_obj_set_size(s_note_kb, 320, 102);
        lv_obj_align(s_note_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_add_flag(s_note_kb, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_event_cb(s_note_kb, notes_editor_kb_cb, LV_EVENT_READY, NULL);
        lv_obj_add_event_cb(s_note_kb, notes_editor_kb_cb, LV_EVENT_CANCEL, NULL);

        if (grp != NULL)
        {
            lv_group_add_obj(grp, s_note_ta);
            lv_group_add_obj(grp, b_save);
            lv_group_add_obj(grp, b_kbd);
            lv_group_add_obj(grp, b_del);
            lv_group_add_obj(grp, b_list);
            lv_group_focus_obj(s_note_ta);
        }
        return;
    }

    /* Notes list view */
    notes_scan_dir();

    lv_obj_t *b_new  = office_make_btn(g_ui_workspace, 8, 4, 96, 26, LV_SYMBOL_PLUS " New Note",
                                       0x00695C, notes_new_btn_cb, NULL);
    lv_obj_t *lbl_st = lv_label_create(g_ui_workspace);
    lv_obj_set_pos(lbl_st, 112, 10);
    lv_obj_set_style_text_color(lbl_st, lv_color_hex(0x90A4AE), 0);
    if (SDCard_IsMounted())
    {
        lv_label_set_text_fmt(lbl_st, "%u / %u notes", (unsigned int)s_notes_count, (unsigned int)NOTES_MAX_ITEMS);
    }
    else
    {
        lv_label_set_text(lbl_st, "SD not mounted");
    }

    lv_obj_t *b_back = office_make_btn(g_ui_workspace, 224, 4, 88, 26, LV_SYMBOL_LEFT " Office",
                                       0x37474F, office_back_to_page_cb, NULL);

    s_note_list = lv_list_create(g_ui_workspace);
    lv_obj_set_pos(s_note_list, 8, 34);
    lv_obj_set_size(s_note_list, 304, 174);
    lv_obj_set_style_bg_color(s_note_list, lv_color_hex(0x0F1522), 0);
    lv_obj_set_style_border_color(s_note_list, lv_color_hex(0x2E3B55), 0);
    lv_obj_set_style_pad_all(s_note_list, 4, 0);

    if (grp != NULL)
    {
        lv_group_add_obj(grp, b_new);
    }

    if (s_notes_count == 0U)
    {
        lv_list_add_text(s_note_list, SDCard_IsMounted() ? "No notes yet. Click '+ New Note'."
                                                         : "Insert microSD card to store notes.");
    }
    else
    {
        for (uint8_t i = 0U; i < s_notes_count; i++)
        {
            lv_obj_t *item = lv_list_add_btn(s_note_list, LV_SYMBOL_FILE, s_notes_names[i]);
            lv_obj_add_event_cb(item, notes_list_item_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
            lv_obj_add_event_cb(item, notes_list_item_cb, LV_EVENT_KEY, (void *)(uintptr_t)i);
            if (grp != NULL)
            {
                lv_group_add_obj(grp, item);
            }
        }
    }

    if (grp != NULL)
    {
        lv_group_add_obj(grp, b_back);
        lv_group_focus_obj(b_new);
    }
}

/* ==========================================================================
 * 2. TODO CHECKLIST (SD:/office/todo.txt)
 * ========================================================================== */

#define TODO_MAX_ITEMS 24U
#define TODO_TEXT_MAX  52U

typedef struct {
    bool done;
    char text[TODO_TEXT_MAX];
} Todo_Item_t;

typedef enum {
    TODO_FILTER_ALL = 0,
    TODO_FILTER_OPEN,
    TODO_FILTER_DONE
} Todo_Filter_t;

CCMRAM_BUF static Todo_Item_t s_todos[TODO_MAX_ITEMS];
static uint8_t                s_todo_count  = 0U;
static bool                   s_todo_loaded = false;
static Todo_Filter_t          s_todo_filter = TODO_FILTER_ALL;
static bool                   s_todo_adding = false;
static lv_obj_t              *s_todo_list   = NULL;
static lv_obj_t              *s_todo_ta     = NULL;
static lv_obj_t              *s_todo_kb     = NULL;

static void todo_load(bool force)
{
    if (s_todo_loaded && !force)
    {
        return;
    }
    s_todo_count = 0U;
    if (!SDCard_IsMounted())
    {
        return;
    }
    s_todo_loaded = true;

    if (f_open(&g_ui_fil, BOARD_SD_TODO_FILE, FA_READ) != FR_OK)
    {
        return;
    }
    char line[96];
    while (s_todo_count < TODO_MAX_ITEMS && f_gets(line, (int)sizeof(line), &g_ui_fil) != NULL)
    {
        size_t len = strlen(line);
        while (len > 0U && (line[len - 1U] == '\r' || line[len - 1U] == '\n'))
        {
            line[--len] = '\0';
        }
        const char *p = line;
        while (*p == ' ' || *p == '\t' || *p == '-')
        {
            p++;
        }
        bool done = false;
        if (p[0] == '[' && (p[1] == 'x' || p[1] == 'X' || p[1] == ' ') && p[2] == ']')
        {
            done = (p[1] == 'x' || p[1] == 'X');
            p += 3;
            while (*p == ' ')
            {
                p++;
            }
        }
        if (*p == '\0')
        {
            continue;
        }
        s_todos[s_todo_count].done = done;
        snprintf(s_todos[s_todo_count].text, TODO_TEXT_MAX, "%.*s", (int)(TODO_TEXT_MAX - 1U), p);
        s_todo_count++;
    }
    (void)f_close(&g_ui_fil);
}

static bool todo_save(void)
{
    if (!office_ensure_dirs())
    {
        return false;
    }
    if (f_open(&g_ui_fil, BOARD_SD_TODO_FILE, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK)
    {
        return false;
    }
    for (uint8_t i = 0U; i < s_todo_count; i++)
    {
        char line[TODO_TEXT_MAX + 8U];
        int  n = snprintf(line, sizeof(line), "[%c] %s\r\n", s_todos[i].done ? 'x' : ' ', s_todos[i].text);
        if (n > 0)
        {
            UINT bw = 0U;
            (void)f_write(&g_ui_fil, line, (UINT)n, &bw);
        }
    }
    (void)f_close(&g_ui_fil);
    return true;
}

static void todo_toggle_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        office_back_to_page_cb(e);
        return;
    }
    if (code != LV_EVENT_CLICKED)
    {
        return;
    }
    uint32_t idx = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx < s_todo_count)
    {
        s_todos[idx].done = !s_todos[idx].done;
        (void)todo_save();
        Beeper_Click();
        g_ui_pending_screen = (int8_t)UI_SCREEN_TODO;
    }
}

static void todo_commit_new(void)
{
    if (s_todo_ta == NULL)
    {
        return;
    }
    const char *txt = lv_textarea_get_text(s_todo_ta);
    while (txt != NULL && (*txt == ' ' || *txt == '\t'))
    {
        txt++;
    }
    if (txt != NULL && txt[0] != '\0' && s_todo_count < TODO_MAX_ITEMS)
    {
        s_todos[s_todo_count].done = false;
        snprintf(s_todos[s_todo_count].text, TODO_TEXT_MAX, "%.*s", (int)(TODO_TEXT_MAX - 1U), txt);
        s_todo_count++;
        (void)todo_save();
        Beeper_Click();
    }
    s_todo_adding       = false;
    g_ui_pending_screen = (int8_t)UI_SCREEN_TODO;
}

static void todo_ta_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY)
    {
        todo_commit_new();
    }
    else if (code == LV_EVENT_KEY)
    {
        uint32_t key = lv_event_get_key(e);
        if (key == LV_KEY_ENTER)
        {
            todo_commit_new();
        }
        else if (key == LV_KEY_ESC)
        {
            Beeper_Click();
            s_todo_adding       = false;
            g_ui_pending_screen = (int8_t)UI_SCREEN_TODO;
        }
    }
}

static void todo_kb_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY)
    {
        todo_commit_new();
    }
    else if (code == LV_EVENT_CANCEL)
    {
        Beeper_Click();
        s_todo_adding       = false;
        g_ui_pending_screen = (int8_t)UI_SCREEN_TODO;
    }
}

static void todo_toolbar_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        if (s_todo_adding)
        {
            Beeper_Click();
            s_todo_adding       = false;
            g_ui_pending_screen = (int8_t)UI_SCREEN_TODO;
        }
        else
        {
            office_back_to_page_cb(e);
        }
        return;
    }
    if (code != LV_EVENT_CLICKED)
    {
        return;
    }

    uintptr_t act = (uintptr_t)lv_event_get_user_data(e);
    Beeper_Click();
    if (act == 1U)
    {
        s_todo_filter = TODO_FILTER_ALL;
    }
    else if (act == 2U)
    {
        s_todo_filter = TODO_FILTER_OPEN;
    }
    else if (act == 3U)
    {
        s_todo_filter = TODO_FILTER_DONE;
    }
    else if (act == 4U) /* Add new */
    {
        if (s_todo_count >= TODO_MAX_ITEMS)
        {
            Beeper_ErrorAlert();
            return;
        }
        s_todo_adding = true;
    }
    else if (act == 5U) /* Clear done */
    {
        uint8_t dst = 0U;
        for (uint8_t i = 0U; i < s_todo_count; i++)
        {
            if (!s_todos[i].done)
            {
                if (dst != i)
                {
                    s_todos[dst] = s_todos[i];
                }
                dst++;
            }
        }
        s_todo_count = dst;
        (void)todo_save();
    }
    else if (act == 6U) /* Confirm add */
    {
        todo_commit_new();
        return;
    }
    else if (act == 7U) /* Cancel add */
    {
        s_todo_adding = false;
    }
    g_ui_pending_screen = (int8_t)UI_SCREEN_TODO;
}

void UI_Office_FormatTodoTile(char *out, size_t out_size)
{
    if (!SDCard_IsMounted())
    {
        snprintf(out, out_size, "#00FF66 " LV_SYMBOL_OK " Todo#\n#FFFFFF Checklist#\n#90A4AE No SD card#");
        return;
    }
    todo_load(false);
    uint8_t open_cnt = 0U;
    uint8_t done_cnt = 0U;
    for (uint8_t i = 0U; i < s_todo_count; i++)
    {
        if (s_todos[i].done)
        {
            done_cnt++;
        }
        else
        {
            open_cnt++;
        }
    }
    snprintf(out, out_size, "#00FF66 " LV_SYMBOL_OK " Todo#\n#FFFFFF %u open#\n#90A4AE %u done / %u#",
             (unsigned int)open_cnt, (unsigned int)done_cnt, (unsigned int)s_todo_count);
}

void UI_Office_BuildTodoScreen(void)
{
    uint32_t    accent = g_ui_themes[g_ui_theme_id % UI_THEME_COUNT].title_col;
    lv_group_t *grp    = lv_group_get_default();
    todo_load(false);

    if (s_todo_adding)
    {
        lv_obj_t *lbl = lv_label_create(g_ui_workspace);
        lv_obj_set_pos(lbl, 10, 8);
        lv_obj_set_style_text_color(lbl, lv_color_hex(accent), 0);
        lv_label_set_text(lbl, "New task:");

        s_todo_ta = lv_textarea_create(g_ui_workspace);
        lv_obj_set_pos(s_todo_ta, 8, 28);
        lv_obj_set_size(s_todo_ta, 304, 38);
        lv_textarea_set_one_line(s_todo_ta, true);
        lv_textarea_set_max_length(s_todo_ta, TODO_TEXT_MAX - 1U);
        lv_textarea_set_placeholder_text(s_todo_ta, "Type task and press Enter...");
        lv_obj_set_style_bg_color(s_todo_ta, lv_color_hex(0x0D131F), 0);
        lv_obj_set_style_text_color(s_todo_ta, lv_color_hex(0xFFFFFF), 0);
        lv_obj_set_style_border_color(s_todo_ta, lv_color_hex(accent), 0);
        UI_StyleEditorCursor(s_todo_ta, accent);
        lv_obj_add_event_cb(s_todo_ta, todo_ta_cb, LV_EVENT_READY, NULL);
        lv_obj_add_event_cb(s_todo_ta, todo_ta_cb, LV_EVENT_KEY, NULL);

        lv_obj_t *b_ok  = office_make_btn(g_ui_workspace, 8, 72, 146, 28, LV_SYMBOL_OK " Add Task",
                                          0x00695C, todo_toolbar_cb, (void *)6U);
        lv_obj_t *b_can = office_make_btn(g_ui_workspace, 166, 72, 146, 28, LV_SYMBOL_CLOSE " Cancel",
                                          0x455A64, todo_toolbar_cb, (void *)7U);

        s_todo_kb = lv_keyboard_create(g_ui_workspace);
        lv_obj_set_size(s_todo_kb, 320, 108);
        lv_obj_align(s_todo_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_keyboard_set_textarea(s_todo_kb, s_todo_ta);
        lv_obj_add_event_cb(s_todo_kb, todo_kb_cb, LV_EVENT_READY, NULL);
        lv_obj_add_event_cb(s_todo_kb, todo_kb_cb, LV_EVENT_CANCEL, NULL);

        if (grp != NULL)
        {
            lv_group_add_obj(grp, s_todo_ta);
            lv_group_add_obj(grp, b_ok);
            lv_group_add_obj(grp, b_can);
            lv_group_focus_obj(s_todo_ta);
        }
        return;
    }

    /* Top toolbar */
    lv_obj_t *b_all  = office_make_btn(g_ui_workspace, 6,   4, 42, 24, "All",
                                       (s_todo_filter == TODO_FILTER_ALL) ? 0x0277BD : 0x263238, todo_toolbar_cb, (void *)1U);
    lv_obj_t *b_open = office_make_btn(g_ui_workspace, 51,  4, 48, 24, "Open",
                                       (s_todo_filter == TODO_FILTER_OPEN) ? 0x0277BD : 0x263238, todo_toolbar_cb, (void *)2U);
    lv_obj_t *b_done = office_make_btn(g_ui_workspace, 102, 4, 48, 24, "Done",
                                       (s_todo_filter == TODO_FILTER_DONE) ? 0x0277BD : 0x263238, todo_toolbar_cb, (void *)3U);
    lv_obj_t *b_add  = office_make_btn(g_ui_workspace, 154, 4, 54, 24, LV_SYMBOL_PLUS " Add",
                                       0x00695C, todo_toolbar_cb, (void *)4U);
    lv_obj_t *b_clr  = office_make_btn(g_ui_workspace, 211, 4, 46, 24, "Clr",
                                       0x8E2424, todo_toolbar_cb, (void *)5U);
    lv_obj_t *b_back = office_make_btn(g_ui_workspace, 260, 4, 54, 24, LV_SYMBOL_LEFT,
                                       0x37474F, office_back_to_page_cb, NULL);

    s_todo_list = lv_list_create(g_ui_workspace);
    lv_obj_set_pos(s_todo_list, 6, 32);
    lv_obj_set_size(s_todo_list, 308, 178);
    lv_obj_set_style_bg_color(s_todo_list, lv_color_hex(0x0F1522), 0);
    lv_obj_set_style_border_color(s_todo_list, lv_color_hex(0x2E3B55), 0);
    lv_obj_set_style_pad_all(s_todo_list, 4, 0);

    if (grp != NULL)
    {
        lv_group_add_obj(grp, b_add);
        lv_group_add_obj(grp, b_all);
        lv_group_add_obj(grp, b_open);
        lv_group_add_obj(grp, b_done);
        lv_group_add_obj(grp, b_clr);
    }

    uint8_t shown = 0U;
    for (uint8_t i = 0U; i < s_todo_count; i++)
    {
        if ((s_todo_filter == TODO_FILTER_OPEN && s_todos[i].done) ||
            (s_todo_filter == TODO_FILTER_DONE && !s_todos[i].done))
        {
            continue;
        }
        lv_obj_t *row = lv_list_add_btn(s_todo_list,
                                        s_todos[i].done ? LV_SYMBOL_OK : LV_SYMBOL_MINUS,
                                        s_todos[i].text);
        if (s_todos[i].done)
        {
            lv_obj_set_style_text_color(row, lv_color_hex(0x78909C), 0);
        }
        else
        {
            lv_obj_set_style_text_color(row, lv_color_hex(0xFFFFFF), 0);
        }
        lv_obj_add_event_cb(row, todo_toggle_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        lv_obj_add_event_cb(row, todo_toggle_cb, LV_EVENT_KEY, (void *)(uintptr_t)i);
        if (grp != NULL)
        {
            lv_group_add_obj(grp, row);
        }
        shown++;
    }

    if (shown == 0U)
    {
        lv_list_add_text(s_todo_list, "No tasks in this view. Click '+ Add'.");
    }

    if (grp != NULL)
    {
        lv_group_add_obj(grp, b_back);
        lv_group_focus_obj(b_add);
    }
}

/* ==========================================================================
 * 3. DEVELOPER CALCULATOR (DEC + HEX/BIN)
 * ========================================================================== */

static int64_t   s_calc_acc      = 0;
static int64_t   s_calc_cur      = 0;
static char      s_calc_op       = 0;
static bool      s_calc_hex_mode = false;
static bool      s_calc_fresh    = true;
static bool      s_calc_err      = false;
static lv_obj_t *s_calc_lbl_main = NULL;
static lv_obj_t *s_calc_lbl_sub  = NULL;

static void calc_format_bin16(uint16_t v, char *out, size_t out_size)
{
    if (out_size < 20U)
    {
        return;
    }
    size_t p = 0U;
    for (int8_t bit = 15; bit >= 0; bit--)
    {
        out[p++] = ((v & (1U << (uint8_t)bit)) != 0U) ? '1' : '0';
        if (bit > 0 && (bit % 4) == 0)
        {
            out[p++] = ' ';
        }
    }
    out[p] = '\0';
}

static void calc_refresh_display(void)
{
    if (s_calc_lbl_main == NULL || s_calc_lbl_sub == NULL)
    {
        return;
    }
    if (s_calc_err)
    {
        lv_label_set_text(s_calc_lbl_main, "ERR (div/0)");
        lv_label_set_text(s_calc_lbl_sub, "Press C to clear");
        return;
    }

    char op_buf[24] = "";
    if (s_calc_op != 0)
    {
        if (s_calc_hex_mode)
        {
            snprintf(op_buf, sizeof(op_buf), "0x%lX %c  ", (unsigned long)((uint32_t)s_calc_acc), s_calc_op);
        }
        else
        {
            snprintf(op_buf, sizeof(op_buf), "%ld %c  ", (long)s_calc_acc, s_calc_op);
        }
    }

    if (s_calc_hex_mode)
    {
        lv_label_set_text_fmt(s_calc_lbl_main, "%s0x%08lX", op_buf, (unsigned long)((uint32_t)s_calc_cur));
    }
    else
    {
        lv_label_set_text_fmt(s_calc_lbl_main, "%s%ld", op_buf, (long)s_calc_cur);
    }

    char bin16[24];
    calc_format_bin16((uint16_t)(s_calc_cur & 0xFFFFLL), bin16, sizeof(bin16));
    if (s_calc_hex_mode)
    {
        lv_label_set_text_fmt(s_calc_lbl_sub, "DEC:%ld  B16:%s", (long)s_calc_cur, bin16);
    }
    else
    {
        lv_label_set_text_fmt(s_calc_lbl_sub, "HEX:0x%lX  B16:%s", (unsigned long)((uint32_t)s_calc_cur), bin16);
    }
}

static void calc_apply_pending(void)
{
    if (s_calc_op == 0)
    {
        s_calc_acc = s_calc_cur;
        return;
    }
    switch (s_calc_op)
    {
        case '+': s_calc_acc = s_calc_acc + s_calc_cur; break;
        case '-': s_calc_acc = s_calc_acc - s_calc_cur; break;
        case '*': s_calc_acc = s_calc_acc * s_calc_cur; break;
        case '/':
            if (s_calc_cur == 0)
            {
                s_calc_err = true;
            }
            else
            {
                s_calc_acc = s_calc_acc / s_calc_cur;
            }
            break;
        case '&': s_calc_acc = (int64_t)((uint32_t)s_calc_acc & (uint32_t)s_calc_cur); break;
        case '|': s_calc_acc = (int64_t)((uint32_t)s_calc_acc | (uint32_t)s_calc_cur); break;
        case '^': s_calc_acc = (int64_t)((uint32_t)s_calc_acc ^ (uint32_t)s_calc_cur); break;
        default: break;
    }
    if (s_calc_hex_mode)
    {
        s_calc_acc = (int64_t)((uint32_t)s_calc_acc);
    }
    s_calc_cur = s_calc_acc;
}

static void calc_press_char(char ch)
{
    if (ch == 'C')
    {
        s_calc_acc   = 0;
        s_calc_cur   = 0;
        s_calc_op    = 0;
        s_calc_fresh = true;
        s_calc_err   = false;
        calc_refresh_display();
        return;
    }
    if (ch == 'M') /* Toggle DEC <-> HEX */
    {
        s_calc_hex_mode = !s_calc_hex_mode;
        if (s_calc_hex_mode)
        {
            s_calc_cur = (int64_t)((uint32_t)s_calc_cur);
            s_calc_acc = (int64_t)((uint32_t)s_calc_acc);
        }
        g_ui_pending_screen = (int8_t)UI_SCREEN_CALC;
        return;
    }
    if (s_calc_err)
    {
        return;
    }

    int digit = -1;
    if (ch >= '0' && ch <= '9')
    {
        digit = ch - '0';
    }
    else if (s_calc_hex_mode && ch >= 'A' && ch <= 'F')
    {
        digit = 10 + (ch - 'A');
    }
    else if (s_calc_hex_mode && ch >= 'a' && ch <= 'f')
    {
        digit = 10 + (ch - 'a');
    }

    if (digit >= 0)
    {
        int64_t base = s_calc_hex_mode ? 16LL : 10LL;
        if (s_calc_fresh)
        {
            s_calc_cur   = digit;
            s_calc_fresh = false;
        }
        else if (s_calc_hex_mode)
        {
            s_calc_cur = (int64_t)(((uint32_t)s_calc_cur << 4) | (uint32_t)digit);
        }
        else
        {
            if (s_calc_cur >= -200000000LL && s_calc_cur <= 200000000LL)
            {
                s_calc_cur = (s_calc_cur >= 0) ? (s_calc_cur * base + digit) : (s_calc_cur * base - digit);
            }
        }
        calc_refresh_display();
        return;
    }

    if (ch == 'B') /* Backspace */
    {
        if (!s_calc_fresh)
        {
            s_calc_cur = s_calc_hex_mode ? (int64_t)((uint32_t)s_calc_cur >> 4) : (s_calc_cur / 10LL);
        }
        calc_refresh_display();
        return;
    }
    if (ch == 'N') /* +/- */
    {
        s_calc_cur = -s_calc_cur;
        calc_refresh_display();
        return;
    }
    if (ch == '+' || ch == '-' || ch == '*' || ch == '/' || ch == '&' || ch == '|' || ch == '^')
    {
        if (!s_calc_fresh)
        {
            calc_apply_pending();
        }
        else if (s_calc_op == 0)
        {
            s_calc_acc = s_calc_cur;
        }
        s_calc_op    = ch;
        s_calc_fresh = true;
        calc_refresh_display();
        return;
    }
    if (ch == '=')
    {
        calc_apply_pending();
        s_calc_op    = 0;
        s_calc_fresh = true;
        calc_refresh_display();
    }
}

static void calc_btn_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY)
    {
        uint32_t key = lv_event_get_key(e);
        if (key == LV_KEY_ESC)
        {
            office_back_to_page_cb(e);
            return;
        }
        if (key == LV_KEY_BACKSPACE)
        {
            Beeper_Click();
            calc_press_char('B');
            return;
        }
        if (key == LV_KEY_DEL)
        {
            Beeper_Click();
            calc_press_char('C');
            return;
        }
        if (key >= '0' && key <= '9')
        {
            Beeper_Click();
            calc_press_char((char)key);
            return;
        }
        if (s_calc_hex_mode && ((key >= 'a' && key <= 'f') || (key >= 'A' && key <= 'F')))
        {
            Beeper_Click();
            char hex_ch = (key >= 'A' && key <= 'F') ? (char)(key + 32U) : (char)key;
            calc_press_char(hex_ch);
            return;
        }
        if (key == '+' || key == '-' || key == '*' || key == '/' || key == '=' ||
            key == '&' || key == '|' || key == '^')
        {
            Beeper_Click();
            calc_press_char((char)key);
            return;
        }
        if (!s_calc_hex_mode && (key == 'c' || key == 'C'))
        {
            Beeper_Click();
            calc_press_char('C');
            return;
        }
        if (key == 'h' || key == 'H')
        {
            Beeper_Click();
            calc_press_char('M');
            return;
        }
        return;
    }
    if (code != LV_EVENT_CLICKED)
    {
        return;
    }
    char ch = (char)(uintptr_t)lv_event_get_user_data(e);
    Beeper_Click();
    if (ch == 'Q')
    {
        g_ui_home_active_col = 3U;
        g_ui_pending_screen  = (int8_t)UI_SCREEN_HOME;
        return;
    }
    calc_press_char(ch);
}

void UI_Office_BuildCalcScreen(void)
{
    uint32_t    accent = g_ui_themes[g_ui_theme_id % UI_THEME_COUNT].title_col;
    lv_group_t *grp    = lv_group_get_default();

    /* Display panel (304 x 48) */
    lv_obj_t *disp = lv_obj_create(g_ui_workspace);
    lv_obj_set_pos(disp, 8, 4);
    lv_obj_set_size(disp, 304, 48);
    lv_obj_clear_flag(disp, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(disp, lv_color_hex(0x0D131F), 0);
    lv_obj_set_style_border_color(disp, lv_color_hex(accent), 0);
    lv_obj_set_style_border_width(disp, 1, 0);
    lv_obj_set_style_pad_all(disp, 4, 0);

    s_calc_lbl_main = lv_label_create(disp);
    lv_obj_align(s_calc_lbl_main, LV_ALIGN_TOP_RIGHT, -2, 0);
    lv_obj_set_style_text_color(s_calc_lbl_main, lv_color_hex(0xFFFFFF), 0);

    s_calc_lbl_sub = lv_label_create(disp);
    lv_obj_align(s_calc_lbl_sub, LV_ALIGN_BOTTOM_RIGHT, -2, 0);
    lv_obj_set_style_text_color(s_calc_lbl_sub, lv_color_hex(0x00E5FF), 0);

    calc_refresh_display();

    typedef struct {
        const char *label;
        char        code;
        uint32_t    color;
    } Calc_Key_t;

    static const Calc_Key_t s_dec_keys[4][5] = {
        { { "7", '7', 0x263238 }, { "8", '8', 0x263238 }, { "9", '9', 0x263238 }, { "/", '/', 0x0277BD }, { "C",    'C', 0x8E2424 } },
        { { "4", '4', 0x263238 }, { "5", '5', 0x263238 }, { "6", '6', 0x263238 }, { "*", '*', 0x0277BD }, { "BS",   'B', 0x455A64 } },
        { { "1", '1', 0x263238 }, { "2", '2', 0x263238 }, { "3", '3', 0x263238 }, { "-", '-', 0x0277BD }, { "+/-",  'N', 0x455A64 } },
        { { "0", '0', 0x263238 }, { "HEX", 'M', 0xE65100 }, { "=", '=', 0x00695C }, { "+", '+', 0x0277BD }, { LV_SYMBOL_LEFT, 'Q', 0x37474F } }
    };

    static const Calc_Key_t s_hex_keys[5][5] = {
        { { "A", 'A', 0x37474F }, { "B", 'B', 0x37474F }, { "C", 'C', 0x37474F }, { "D", 'D', 0x37474F }, { "E", 'E', 0x37474F } },
        { { "7", '7', 0x263238 }, { "8", '8', 0x263238 }, { "9", '9', 0x263238 }, { "F", 'F', 0x37474F }, { "CLR", 'C', 0x8E2424 } },
        { { "4", '4', 0x263238 }, { "5", '5', 0x263238 }, { "6", '6', 0x263238 }, { "&", '&', 0x6A1B9A }, { "|", '|', 0x6A1B9A } },
        { { "1", '1', 0x263238 }, { "2", '2', 0x263238 }, { "3", '3', 0x263238 }, { "^", '^', 0x6A1B9A }, { "=", '=', 0x00695C } },
        { { "0", '0', 0x263238 }, { "DEC", 'M', 0xE65100 }, { "+", '+', 0x0277BD }, { "-", '-', 0x0277BD }, { LV_SYMBOL_LEFT, 'Q', 0x37474F } }
    };

    /* Note: in HEX mode key 'C' is hex digit 0xC, while "CLR" uses a separate action? Fix below! */
    uint8_t rows = s_calc_hex_mode ? 5U : 4U;
    int16_t kh   = s_calc_hex_mode ? 28 : 36;
    int16_t gap  = 4;
    int16_t kw   = 57;
    lv_obj_t *first_btn = NULL;

    for (uint8_t r = 0U; r < rows; r++)
    {
        for (uint8_t c = 0U; c < 5U; c++)
        {
            const Calc_Key_t *k = s_calc_hex_mode ? &s_hex_keys[r][c] : &s_dec_keys[r][c];
            char code_ch = k->code;
            /* Disambiguate hex digit C (row 0 col 2) vs CLR button (row 1 col 4) and hex B vs BS */
            if (s_calc_hex_mode && r == 0U && c == 1U)
            {
                code_ch = 'b'; /* hex digit 0xB handled below */
            }
            else if (s_calc_hex_mode && r == 0U && c == 2U)
            {
                code_ch = 'c'; /* hex digit 0xC */
            }

            int16_t x = (int16_t)(8 + c * (kw + gap));
            int16_t y = (int16_t)(56 + r * (kh + gap));
            lv_obj_t *btn = office_make_btn(g_ui_workspace, x, y, kw, kh, k->label, k->color,
                                            calc_btn_cb, (void *)(uintptr_t)(uint8_t)code_ch);
            if (first_btn == NULL)
            {
                first_btn = btn;
            }
            if (grp != NULL)
            {
                lv_group_add_obj(grp, btn);
            }
        }
    }

    if (grp != NULL && first_btn != NULL)
    {
        lv_group_focus_obj(first_btn);
    }
}

/* ==========================================================================
 * 4. POMODORO FOCUS TIMER (25 / 5 / 15 min + Speaker / ESP32 HUD)
 * ========================================================================== */

typedef enum {
    POMO_PHASE_FOCUS = 0,
    POMO_PHASE_SHORT_BREAK,
    POMO_PHASE_LONG_BREAK
} Pomo_Phase_t;

static const uint32_t s_pomo_durations_ms[3] = {
    25UL * 60UL * 1000UL,
    5UL  * 60UL * 1000UL,
    15UL * 60UL * 1000UL
};

static Pomo_Phase_t s_pomo_phase        = POMO_PHASE_FOCUS;
static bool         s_pomo_running      = false;
static uint32_t     s_pomo_started_tick = 0U;
static uint32_t     s_pomo_remaining_ms = 25UL * 60UL * 1000UL;
static uint16_t     s_pomo_sessions     = 0U;
static uint32_t     s_pomo_last_hud_sec = 0xFFFFFFFFUL;
static lv_obj_t    *s_pomo_lbl_time     = NULL;
static lv_obj_t    *s_pomo_lbl_phase    = NULL;
static lv_obj_t    *s_pomo_lbl_primary  = NULL;
static lv_obj_t    *s_pomo_bar          = NULL;

static const char *pomo_phase_name(Pomo_Phase_t ph)
{
    if (ph == POMO_PHASE_SHORT_BREAK) return "SHORT BREAK";
    if (ph == POMO_PHASE_LONG_BREAK)  return "LONG BREAK";
    return "FOCUS SESSION";
}

static uint32_t pomo_current_remaining(void)
{
    if (!s_pomo_running)
    {
        return s_pomo_remaining_ms;
    }
    uint32_t elapsed = HAL_GetTick() - s_pomo_started_tick;
    return (elapsed >= s_pomo_remaining_ms) ? 0UL : (s_pomo_remaining_ms - elapsed);
}

static void pomo_set_phase(Pomo_Phase_t ph, bool auto_start)
{
    s_pomo_phase        = ph;
    s_pomo_remaining_ms = s_pomo_durations_ms[(uint8_t)ph];
    s_pomo_running      = auto_start;
    s_pomo_started_tick = HAL_GetTick();
    s_pomo_last_hud_sec = 0xFFFFFFFFUL;
}

static void pomo_update_hud(uint32_t rem_ms)
{
    if (!ESPCompanion_IsConnected() || g_ui_current_screen != UI_SCREEN_POMODORO)
    {
        return;
    }
    uint32_t sec = (rem_ms + 999UL) / 1000UL;
    if (sec == s_pomo_last_hud_sec)
    {
        return;
    }
    s_pomo_last_hud_sec = sec;

    char line[32];
    (void)ESPCompanion_HudSetLine(1U, pomo_phase_name(s_pomo_phase));
    snprintf(line, sizeof(line), "TIME: %02lu:%02lu", (unsigned long)(sec / 60UL), (unsigned long)(sec % 60UL));
    (void)ESPCompanion_HudSetLine(2U, line);
    snprintf(line, sizeof(line), "SESSIONS: %u  %s", (unsigned int)s_pomo_sessions,
             s_pomo_running ? "RUN" : "PAUSE");
    (void)ESPCompanion_HudSetLine(3U, line);
}

static void pomo_btn_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        office_back_to_page_cb(e);
        return;
    }
    if (code != LV_EVENT_CLICKED)
    {
        return;
    }

    uintptr_t act = (uintptr_t)lv_event_get_user_data(e);
    Beeper_Click();

    if (act == 1U) /* Focus 25m */
    {
        pomo_set_phase(POMO_PHASE_FOCUS, false);
        g_ui_pending_screen = (int8_t)UI_SCREEN_POMODORO;
    }
    else if (act == 2U) /* Short Break 5m */
    {
        pomo_set_phase(POMO_PHASE_SHORT_BREAK, false);
        g_ui_pending_screen = (int8_t)UI_SCREEN_POMODORO;
    }
    else if (act == 3U) /* Long Break 15m */
    {
        pomo_set_phase(POMO_PHASE_LONG_BREAK, false);
        g_ui_pending_screen = (int8_t)UI_SCREEN_POMODORO;
    }
    else if (act == 4U) /* Start / Pause */
    {
        if (s_pomo_running)
        {
            s_pomo_remaining_ms = pomo_current_remaining();
            s_pomo_running      = false;
        }
        else
        {
            if (s_pomo_remaining_ms == 0UL)
            {
                s_pomo_remaining_ms = s_pomo_durations_ms[(uint8_t)s_pomo_phase];
            }
            s_pomo_started_tick = HAL_GetTick();
            s_pomo_running      = true;
        }
        if (s_pomo_lbl_primary != NULL)
        {
            lv_label_set_text(s_pomo_lbl_primary, s_pomo_running ? LV_SYMBOL_PAUSE " Pause" : LV_SYMBOL_PLAY " Start");
        }
        s_pomo_last_hud_sec = 0xFFFFFFFFUL;
        pomo_update_hud(pomo_current_remaining());
    }
    else if (act == 5U) /* Reset */
    {
        pomo_set_phase(s_pomo_phase, false);
        g_ui_pending_screen = (int8_t)UI_SCREEN_POMODORO;
    }
    else if (act == 6U) /* Skip to next phase */
    {
        if (s_pomo_phase == POMO_PHASE_FOCUS)
        {
            s_pomo_sessions++;
            pomo_set_phase(((s_pomo_sessions % 4U) == 0U) ? POMO_PHASE_LONG_BREAK : POMO_PHASE_SHORT_BREAK, false);
        }
        else
        {
            pomo_set_phase(POMO_PHASE_FOCUS, false);
        }
        g_ui_pending_screen = (int8_t)UI_SCREEN_POMODORO;
    }
}

void UI_Office_FormatPomodoroTile(char *out, size_t out_size)
{
    uint32_t rem = pomo_current_remaining();
    uint32_t sec = (rem + 999UL) / 1000UL;
    const char *st = s_pomo_running ? "Running"
                   : ((s_pomo_phase == POMO_PHASE_FOCUS) ? "Focus 25m" : "Break");
    snprintf(out, out_size, "#FF40FF " LV_SYMBOL_BELL " Pomodoro#\n#FFFFFF %02lu:%02lu#\n#90A4AE %s (%u)#",
             (unsigned long)(sec / 60UL), (unsigned long)(sec % 60UL), st, (unsigned int)s_pomo_sessions);
}

void UI_Office_BuildPomodoroScreen(void)
{
    uint32_t    accent = g_ui_themes[g_ui_theme_id % UI_THEME_COUNT].title_col;
    lv_group_t *grp    = lv_group_get_default();
    uint32_t    rem    = pomo_current_remaining();
    uint32_t    total  = s_pomo_durations_ms[(uint8_t)s_pomo_phase];
    uint32_t    sec    = (rem + 999UL) / 1000UL;

    /* Preset row */
    lv_obj_t *b_foc = office_make_btn(g_ui_workspace, 8,   6, 98, 26, "Focus 25m",
                                      (s_pomo_phase == POMO_PHASE_FOCUS) ? 0x8E24AA : 0x263238, pomo_btn_cb, (void *)1U);
    lv_obj_t *b_brk = office_make_btn(g_ui_workspace, 111, 6, 98, 26, "Short 5m",
                                      (s_pomo_phase == POMO_PHASE_SHORT_BREAK) ? 0x00695C : 0x263238, pomo_btn_cb, (void *)2U);
    lv_obj_t *b_lng = office_make_btn(g_ui_workspace, 214, 6, 98, 26, "Long 15m",
                                      (s_pomo_phase == POMO_PHASE_LONG_BREAK) ? 0x0277BD : 0x263238, pomo_btn_cb, (void *)3U);

    /* Center timer card */
    lv_obj_t *card = lv_obj_create(g_ui_workspace);
    lv_obj_set_pos(card, 8, 38);
    lv_obj_set_size(card, 304, 126);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x0F1522), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(accent), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_pad_all(card, 8, 0);

    s_pomo_lbl_phase = lv_label_create(card);
    lv_obj_align(s_pomo_lbl_phase, LV_ALIGN_TOP_MID, 0, 2);
    lv_obj_set_style_text_color(s_pomo_lbl_phase, lv_color_hex(0xFF40FF), 0);
    lv_label_set_text_fmt(s_pomo_lbl_phase, "%s  |  Done: %u", pomo_phase_name(s_pomo_phase),
                          (unsigned int)s_pomo_sessions);

    s_pomo_lbl_time = lv_label_create(card);
    lv_obj_align(s_pomo_lbl_time, LV_ALIGN_CENTER, 0, -4);
    lv_obj_set_style_text_font(s_pomo_lbl_time, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_pomo_lbl_time, lv_color_hex(0xFFFFFF), 0);
    lv_label_set_text_fmt(s_pomo_lbl_time, "%02lu:%02lu", (unsigned long)(sec / 60UL), (unsigned long)(sec % 60UL));

    s_pomo_bar = lv_bar_create(card);
    lv_obj_set_size(s_pomo_bar, 276, 12);
    lv_obj_align(s_pomo_bar, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_bar_set_range(s_pomo_bar, 0, 100);
    int32_t pct = (total > 0UL) ? (int32_t)(((total - rem) * 100UL) / total) : 0;
    lv_bar_set_value(s_pomo_bar, pct, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_pomo_bar, lv_color_hex(0x1E293B), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_pomo_bar, lv_color_hex(0xFF40FF), LV_PART_INDICATOR);

    /* Bottom transport buttons */
    lv_obj_t *b_play = office_make_btn(g_ui_workspace, 8,   172, 92, 34,
                                       s_pomo_running ? LV_SYMBOL_PAUSE " Pause" : LV_SYMBOL_PLAY " Start",
                                       0x00695C, pomo_btn_cb, (void *)4U);
    s_pomo_lbl_primary = lv_obj_get_child(b_play, 0);

    lv_obj_t *b_rst  = office_make_btn(g_ui_workspace, 105, 172, 66, 34, LV_SYMBOL_REFRESH " Rst",
                                       0x455A64, pomo_btn_cb, (void *)5U);
    lv_obj_t *b_skip = office_make_btn(g_ui_workspace, 176, 172, 66, 34, LV_SYMBOL_NEXT " Skip",
                                       0x0277BD, pomo_btn_cb, (void *)6U);
    lv_obj_t *b_back = office_make_btn(g_ui_workspace, 247, 172, 65, 34, LV_SYMBOL_LEFT,
                                       0x37474F, office_back_to_page_cb, NULL);

    if (grp != NULL)
    {
        lv_group_add_obj(grp, b_play);
        lv_group_add_obj(grp, b_rst);
        lv_group_add_obj(grp, b_skip);
        lv_group_add_obj(grp, b_foc);
        lv_group_add_obj(grp, b_brk);
        lv_group_add_obj(grp, b_lng);
        lv_group_add_obj(grp, b_back);
        lv_group_focus_obj(b_play);
    }

    if (ESPCompanion_IsConnected())
    {
        (void)ESPCompanion_HudClear();
        (void)ESPCompanion_HudSetPersistent(true);
        (void)ESPCompanion_HudSetLine(0U, "=== POMODORO FOCUS ===");
        s_pomo_last_hud_sec = 0xFFFFFFFFUL;
        pomo_update_hud(rem);
    }
}

/* ==========================================================================
 * Module Lifecycle Hooks (called from ui_manager.c)
 * ========================================================================== */

void UI_Office_ResetPointers(void)
{
    s_note_list        = NULL;
    s_note_ta          = NULL;
    s_note_kb          = NULL;
    s_note_save_lbl    = NULL;
    s_todo_list        = NULL;
    s_todo_ta          = NULL;
    s_todo_kb          = NULL;
    s_calc_lbl_main    = NULL;
    s_calc_lbl_sub     = NULL;
    s_pomo_lbl_time    = NULL;
    s_pomo_lbl_phase   = NULL;
    s_pomo_lbl_primary = NULL;
    s_pomo_bar         = NULL;
}

void UI_Office_Update(void)
{
    if (!s_pomo_running)
    {
        return;
    }

    uint32_t rem = pomo_current_remaining();
    if (rem == 0UL)
    {
        bool was_focus = (s_pomo_phase == POMO_PHASE_FOCUS);
        if (was_focus)
        {
            s_pomo_sessions++;
            pomo_set_phase(((s_pomo_sessions % 4U) == 0U) ? POMO_PHASE_LONG_BREAK : POMO_PHASE_SHORT_BREAK, false);
        }
        else
        {
            pomo_set_phase(POMO_PHASE_FOCUS, false);
        }

        /* Alert via VS1053 speaker alarm melody (if enabled) or buzzer + ESP32 WS2812 LED */
        Beeper_AlarmMelody();
        if (ESPCompanion_IsConnected())
        {
            (void)ESPCompanion_SetLedRgb(0U, was_focus ? 255U : 220U, was_focus ? 80U : 255U);
        }

        if (g_ui_current_screen == UI_SCREEN_POMODORO)
        {
            g_ui_pending_screen = (int8_t)UI_SCREEN_POMODORO;
        }
        else if (g_ui_current_screen == UI_SCREEN_HOME && g_ui_home_active_col == 3U && g_ui_pending_screen < 0)
        {
            g_ui_pending_screen = (int8_t)UI_SCREEN_HOME;
        }
        return;
    }

    if (g_ui_current_screen == UI_SCREEN_POMODORO && s_pomo_lbl_time != NULL)
    {
        uint32_t sec   = (rem + 999UL) / 1000UL;
        uint32_t total = s_pomo_durations_ms[(uint8_t)s_pomo_phase];
        lv_label_set_text_fmt(s_pomo_lbl_time, "%02lu:%02lu", (unsigned long)(sec / 60UL), (unsigned long)(sec % 60UL));
        if (s_pomo_bar != NULL && total > 0UL)
        {
            int32_t pct = (int32_t)(((total - rem) * 100UL) / total);
            lv_bar_set_value(s_pomo_bar, pct, LV_ANIM_OFF);
        }
        pomo_update_hud(rem);
    }
}
