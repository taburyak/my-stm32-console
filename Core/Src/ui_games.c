#include "ui_internal.h"
#include "app_loader.h"
#include "beeper.h"
#include "ccmram.h"
#include "fatfs.h"
#include "memory_map.h"
#include "sdcard_fatfs.h"
#include "uart_loader.h"
#include <stdio.h>
#include <string.h>

/* Games launcher: built-in ROM game + games/<name>.bin tiles with optional games/<name>.bmp icons */
#define GAMES_MAX_TILES      24U
#define GAME_ICON_SIZE       64
#define GAME_ICON_SLOT_BYTES ((uint32_t)GAME_ICON_SIZE * (uint32_t)GAME_ICON_SIZE * 2UL)
_Static_assert(GAMES_MAX_TILES * GAME_ICON_SLOT_BYTES <= MM_EXT_IMAGE_BUF_SIZE,
               "Game icons exceed the ext SRAM image buffer");

typedef struct {
    char file[STORAGE_MAX_NAME_LEN];
    bool builtin;
    bool is_script;
} Game_Entry_t;

static lv_obj_t               *games_grid_obj = NULL;
CCMRAM_BUF static Game_Entry_t s_games[GAMES_MAX_TILES];
static uint32_t                s_games_count = 0;
static lv_img_dsc_t            s_icon_dsc[GAMES_MAX_TILES];
CCMRAM_BUF static char         s_next_path[STORAGE_MAX_PATH_LEN];

extern const uint8_t g_rom_arkanoid_bin[];
extern const uint8_t g_rom_arkanoid_bin_end[];

void UI_Games_ResetPointers(void)
{
    games_grid_obj = NULL;
}

/* ==========================================================================
 * 4. Games Launcher (built-in ROM game + games/<name>.bin as icon tiles)
 * ========================================================================== */

static void games_tile_event_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        g_ui_pending_screen = (int8_t)UI_SCREEN_HOME;
        return;
    }
    if (code != LV_EVENT_CLICKED)
    {
        return;
    }

    uint32_t idx = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= s_games_count)
    {
        return;
    }

    Beeper_Click();
    bool started;
    if (s_games[idx].builtin && s_games[idx].is_script)
    {
        /* Built-in ROM C-script demo (works even without SD card) */
        static const char s_rom_script_demo[] =
            "// Built-in C-Script Demo (Starfield & Bounce)\n"
            "int sx[24];\n"
            "int sy[24];\n"
            "int spd[24];\n"
            "void draw_hud(int score, int best) {\n"
            "    fill_rect(0, 0, 320, 20, COLOR_PANEL_BG);\n"
            "    draw_text(8, 6, \"C-SCRIPT DEMO   SCORE:\", COLOR_NEON_GREEN, COLOR_PANEL_BG, 1);\n"
            "    draw_num(146, 6, score, COLOR_YELLOW, COLOR_PANEL_BG, 1, 3);\n"
            "    draw_text(192, 6, \"BEST:\", COLOR_WHITE, COLOR_PANEL_BG, 1);\n"
            "    draw_num(226, 6, best, COLOR_CYAN, COLOR_PANEL_BG, 1, 3);\n"
            "}\n"
            "void main() {\n"
            "    for (int i = 0; i < 24; i++) {\n"
            "        sx[i] = rand_range(6, 314);\n"
            "        sy[i] = rand_range(24, 212);\n"
            "        spd[i] = rand_range(1, 4);\n"
            "    }\n"
            "    int best = load_int(\"best.dat\", 0);\n"
            "    int bx = 160, by = 90, vx = 3, vy = 2, score = 0;\n"
            "    int px = 136, old_px = 136;\n"
            "    clear_screen(COLOR_DARK_BG);\n"
            "    draw_hud(score, best);\n"
            "    fill_rect(px, 220, 48, 5, COLOR_CYAN);\n"
            "    fill_rect(bx - 4, by - 4, 9, 9, COLOR_AMBER);\n"
            "    while (1) {\n"
            "        int k = input_poll();\n"
            "        if (input_pressed(KEY_EXIT)) break;\n"
            "        old_px = px;\n"
            "        if (k & KEY_LEFT)  px -= 5;\n"
            "        if (k & KEY_RIGHT) px += 5;\n"
            "        px += pad_lx() / 24;\n"
            "        px = clamp(px, 4, 268);\n"
            "        if (px != old_px) {\n"
            "            fill_rect(old_px, 220, 48, 5, COLOR_DARK_BG);\n"
            "            fill_rect(px, 220, 48, 5, COLOR_CYAN);\n"
            "        }\n"
            "        for (int i = 0; i < 24; i++) {\n"
            "            if (sx[i] < bx - 6 || sx[i] > bx + 6 || sy[i] < by - 6 || sy[i] > by + 6) {\n"
            "                draw_pixel(sx[i], sy[i], COLOR_DARK_BG);\n"
            "            }\n"
            "            sy[i] += spd[i];\n"
            "            if (sy[i] >= 214) { sy[i] = 24; sx[i] = rand_range(6, 314); }\n"
            "            if (sx[i] < bx - 6 || sx[i] > bx + 6 || sy[i] < by - 6 || sy[i] > by + 6) {\n"
            "                draw_pixel(sx[i], sy[i], (spd[i] > 2) ? COLOR_CYAN : COLOR_WHITE);\n"
            "            }\n"
            "        }\n"
            "        int old_bx = bx, old_by = by;\n"
            "        bx += vx; by += vy;\n"
            "        if (bx <= 8)   { bx = 8;   vx = -vx; beep(15); }\n"
            "        if (bx >= 311) { bx = 311; vx = -vx; beep(15); }\n"
            "        if (by <= 26)  { by = 26;  vy = -vy; beep(15); }\n"
            "        if (vy > 0 && by >= 214 && by <= 222 && bx >= px - 4 && bx <= px + 52) {\n"
            "            by = 214;\n"
            "            vy = -vy;\n"
            "            vx = clamp((bx - (px + 24)) / 5, -5, 5);\n"
            "            if (vx == 0) vx = 2;\n"
            "            score++;\n"
            "            if (score > best) {\n"
            "                best = score;\n"
            "                save_int(\"best.dat\", best);\n"
            "            }\n"
            "            draw_hud(score, best);\n"
            "            beep(30);\n"
            "        } else if (by > 232) {\n"
            "            beep(120);\n"
            "            score = 0;\n"
            "            draw_hud(score, best);\n"
            "            bx = 160; by = 80; vy = 2;\n"
            "        }\n"
            "        fill_rect(old_bx - 4, old_by - 4, 9, 9, COLOR_DARK_BG);\n"
            "        fill_rect(bx - 4, by - 4, 9, 9, COLOR_AMBER);\n"
            "        fill_rect(px, 220, 48, 5, COLOR_CYAN);\n"
            "        frame_sync(16);\n"
            "    }\n"
            "}\n";
        started = AppLoader_LoadAndRunScriptText("c_demo", s_rom_script_demo,
                                                 (uint32_t)(sizeof(s_rom_script_demo) - 1U));
    }
    else if (s_games[idx].builtin)
    {
        started = AppLoader_LoadAndRunImage(g_rom_arkanoid_bin,
                                            (uint32_t)(g_rom_arkanoid_bin_end - g_rom_arkanoid_bin));
    }
    else if (s_games[idx].is_script)
    {
        snprintf(s_next_path, sizeof(s_next_path), "games/%.60s", s_games[idx].file);
        started = AppLoader_LoadAndRunScript(s_next_path);
    }
    else
    {
        snprintf(s_next_path, sizeof(s_next_path), "games/%.60s", s_games[idx].file);
        started = AppLoader_LoadAndRun(s_next_path);
    }
    if (!started)
    {
        UI_ShowAppLoadError();
    }
}

/* Looks for "<base>.bmp" next to the game in the cached /games listing */
static bool Games_FindIcon(const char *app_name, char *out_path, size_t out_size)
{
    const char *dot = strrchr(app_name, '.');
    if (dot == NULL || dot == app_name)
    {
        return false;
    }
    size_t base_len = (size_t)(dot - app_name);

    for (uint32_t i = 0; i < g_dir_cache.count; i++)
    {
        const char *name = g_dir_cache.items[i].name;
        if (!g_dir_cache.items[i].is_dir && strlen(name) == base_len + 4U &&
            strncmp(name, app_name, base_len) == 0 && UI_EndsWithIgnoreCase(name, ".bmp"))
        {
            snprintf(out_path, out_size, "games/%.60s", name);
            return true;
        }
    }
    return false;
}

static void Games_AddTile(const char *title, const char *icon_path, uint32_t accent_hex)
{
    uint32_t idx = s_games_count - 1U;

    lv_obj_t * btn = lv_btn_create(games_grid_obj);
    lv_obj_set_size(btn, 92, 92);
    lv_obj_set_style_pad_all(btn, 2, 0);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x252F48), 0);
    lv_obj_set_style_border_width(btn, 2, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(accent_hex), 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(0xFFFFFF), LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(btn, 3, LV_STATE_FOCUSED);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x324164), LV_STATE_FOCUSED);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);

    uint16_t *slot = (uint16_t *)(MM_EXT_IMAGE_BUF + idx * GAME_ICON_SLOT_BYTES);
    if (icon_path != NULL &&
        UI_LoadBmpToBuffer(icon_path, slot, GAME_ICON_SIZE, GAME_ICON_SIZE, &s_icon_dsc[idx]))
    {
        lv_obj_t * img = lv_img_create(btn);
        lv_img_set_src(img, &s_icon_dsc[idx]);
        lv_obj_align(img, LV_ALIGN_TOP_MID, 0, 2);
    }
    else
    {
        /* Default icon: accent tile with the first letter of the game */
        lv_obj_t * box = lv_obj_create(btn);
        lv_obj_set_size(box, GAME_ICON_SIZE, GAME_ICON_SIZE);
        lv_obj_align(box, LV_ALIGN_TOP_MID, 0, 2);
        lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_radius(box, 8, 0);
        lv_obj_set_style_border_width(box, 0, 0);
        lv_obj_set_style_bg_color(box, lv_color_hex(accent_hex), 0);
        lv_obj_set_style_bg_opa(box, LV_OPA_70, 0);

        lv_obj_t * sym = lv_label_create(box);
        char letter = (title[0] >= 'a' && title[0] <= 'z') ? (char)(title[0] - 32) : title[0];
        lv_label_set_text_fmt(sym, LV_SYMBOL_PLAY "\n%c", letter);
        lv_obj_set_style_text_align(sym, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_color(sym, lv_color_hex(0x10141C), 0);
        lv_obj_center(sym);
    }

    lv_obj_t * lbl = lv_label_create(btn);
    lv_obj_set_width(lbl, 86);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(lbl, title);
    lv_obj_align(lbl, LV_ALIGN_BOTTOM_MID, 0, 0);

    lv_obj_add_event_cb(btn, games_tile_event_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)idx);
    lv_obj_add_event_cb(btn, games_tile_event_cb, LV_EVENT_KEY, (void *)(uintptr_t)idx);

    lv_group_t * grp = lv_group_get_default();
    if (grp != NULL) lv_group_add_obj(grp, btn);
}

static void btn_uart_rx_cb(lv_event_t * e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED)
    {
        Beeper_Click();
        (void)UARTLoader_RunSession(false);
        if (!AppLoader_IsRunning())
        {
            g_ui_pending_screen = (int8_t)UI_SCREEN_GAMES;
        }
    }
}

void UI_Games_PopulateGrid(void)
{
    if (games_grid_obj == NULL) return;

    lv_group_t * grp = lv_group_get_default();
    if (grp != NULL) lv_group_remove_all_objs(grp);

    lv_obj_clean(games_grid_obj);
    s_games_count = 0;

    /* 1. Built-in games (work without an SD card) */
    strncpy(s_games[0].file, "Arkanoid", sizeof(s_games[0].file) - 1U);
    s_games[0].file[sizeof(s_games[0].file) - 1U] = '\0';
    s_games[0].builtin   = true;
    s_games[0].is_script = false;
    s_games_count = 1;
    Games_AddTile("Arkanoid", NULL, 0x00FF66);

    strncpy(s_games[1].file, "C-Demo.c", sizeof(s_games[1].file) - 1U);
    s_games[1].file[sizeof(s_games[1].file) - 1U] = '\0';
    s_games[1].builtin   = true;
    s_games[1].is_script = true;
    s_games_count = 2;
    Games_AddTile("C-Demo.c", NULL, 0x00E5FF);

    /* 2. SD card games (.bin native apps and .c C-scripts) */
    static char title[STORAGE_MAX_NAME_LEN];
    static char icon_path[STORAGE_MAX_PATH_LEN];
    bool games_listed = g_dir_cache.io_success && (strcmp(g_dir_cache.path, "/games") == 0);

    for (uint32_t i = 0; games_listed && i < g_dir_cache.count && s_games_count < GAMES_MAX_TILES; i++)
    {
        const char *fname = g_dir_cache.items[i].name;
        bool is_bin = !g_dir_cache.items[i].is_dir && UI_EndsWithIgnoreCase(fname, ".bin");
        bool is_scr = !g_dir_cache.items[i].is_dir && UI_EndsWithIgnoreCase(fname, ".c");
        if (!is_bin && !is_scr)
        {
            continue;
        }

        Game_Entry_t *g = &s_games[s_games_count];
        strncpy(g->file, fname, sizeof(g->file) - 1U);
        g->file[sizeof(g->file) - 1U] = '\0';
        g->builtin   = false;
        g->is_script = is_scr;
        s_games_count++;

        strncpy(title, fname, sizeof(title) - 1U);
        title[sizeof(title) - 1U] = '\0';
        if (is_bin)
        {
            size_t len = strlen(title);
            if (len > 4U) title[len - 4U] = '\0';
        }

        bool has_icon = Games_FindIcon(fname, icon_path, sizeof(icon_path));
        Games_AddTile(title, has_icon ? icon_path : NULL, is_scr ? 0x00E5FF : 0xFFAE00);
    }

    if (!SDCard_IsMounted())
    {
        lv_obj_t * lbl = lv_label_create(games_grid_obj);
        lv_obj_set_style_text_color(lbl, lv_color_hex(0x888888), 0);
        lv_label_set_text(lbl, "No SD card: built-in games only");
    }

    /* UART Receive tile (XMODEM-CRC / uart_upload.py over USART3) */
    lv_obj_t * uart_btn = lv_btn_create(games_grid_obj);
    lv_obj_set_size(uart_btn, 92, 92);
    lv_obj_set_style_radius(uart_btn, 10, 0);
    lv_obj_set_style_bg_color(uart_btn, lv_color_hex(0x182B3A), 0);
    lv_obj_set_style_border_width(uart_btn, 2, 0);
    lv_obj_set_style_border_color(uart_btn, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_color(uart_btn, lv_color_hex(0xFFFFFF), LV_STATE_FOCUSED);
    lv_obj_t * uart_lbl = lv_label_create(uart_btn);
    lv_label_set_text(uart_lbl, LV_SYMBOL_DOWNLOAD "\nUART Rx");
    lv_obj_set_style_text_align(uart_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(uart_lbl);
    lv_obj_add_event_cb(uart_btn, btn_uart_rx_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(uart_btn, UI_GlobalKeyEventCb, LV_EVENT_KEY, NULL);
    if (grp != NULL) lv_group_add_obj(grp, uart_btn);

    /* Home tile for touch / mouse users (keys: ESC / gamepad B) */
    lv_obj_t * home = lv_btn_create(games_grid_obj);
    lv_obj_set_size(home, 92, 92);
    lv_obj_set_style_radius(home, 10, 0);
    lv_obj_set_style_bg_color(home, lv_color_hex(0x1B2234), 0);
    lv_obj_set_style_border_width(home, 2, 0);
    lv_obj_set_style_border_color(home, lv_color_hex(0x555555), 0);
    lv_obj_set_style_border_color(home, lv_color_hex(0xFFFFFF), LV_STATE_FOCUSED);
    lv_obj_t * home_lbl = lv_label_create(home);
    lv_label_set_text(home_lbl, LV_SYMBOL_HOME "\nHome");
    lv_obj_set_style_text_align(home_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(home_lbl);
    lv_obj_add_event_cb(home, UI_BtnBackHomeCb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(home, UI_GlobalKeyEventCb, LV_EVENT_KEY, NULL);
    if (grp != NULL) lv_group_add_obj(grp, home);

    if (grp != NULL)
    {
        lv_obj_t * first = lv_obj_get_child(games_grid_obj, 0);
        if (first != NULL) lv_group_focus_obj(first);
    }
}

void UI_Games_BuildScreen(void)
{
    games_grid_obj = lv_obj_create(g_ui_workspace);
    lv_obj_set_size(games_grid_obj, 320, 216);
    lv_obj_align(games_grid_obj, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_radius(games_grid_obj, 0, 0);
    lv_obj_set_style_border_width(games_grid_obj, 0, 0);
    lv_obj_set_style_bg_opa(games_grid_obj, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(games_grid_obj, 8, 0);
    lv_obj_set_style_pad_row(games_grid_obj, 8, 0);
    lv_obj_set_style_pad_column(games_grid_obj, 8, 0);
    lv_obj_set_flex_flow(games_grid_obj, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_scroll_dir(games_grid_obj, LV_DIR_VER);

    UI_Games_PopulateGrid();
    OSTasks_RequestDirList("/games");
}
