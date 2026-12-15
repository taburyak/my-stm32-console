#include "ui_internal.h"
#include "app_loader.h"
#include "beeper.h"
#include "ccmram.h"
#include "fatfs.h"
#include "flash_fs.h"
#include "memory_map.h"
#include "sdcard_fatfs.h"
#include "uart_loader.h"
#include <stdio.h>
#include <string.h>

/* Games launcher: built-in ROM + pinned W25Q128 Flash + SD /games tiles with optional 64x64 .bmp icons */
#define GAMES_MAX_TILES      24U
#define GAME_ICON_SIZE       64
#define GAME_ICON_SLOT_BYTES ((uint32_t)GAME_ICON_SIZE * (uint32_t)GAME_ICON_SIZE * 2UL)
_Static_assert(GAMES_MAX_TILES * GAME_ICON_SLOT_BYTES <= MM_EXT_IMAGE_BUF_SIZE,
               "Game icons exceed the ext SRAM image buffer");

typedef struct {
    char file[STORAGE_MAX_NAME_LEN];
    bool builtin;
    bool is_script;
    bool from_flash;
} Game_Entry_t;

static lv_obj_t                   *games_grid_obj        = NULL;
CCMRAM_BUF static Game_Entry_t     s_games[GAMES_MAX_TILES];
static uint32_t                    s_games_count         = 0;
static lv_img_dsc_t                s_icon_dsc[GAMES_MAX_TILES];
CCMRAM_BUF static char             s_next_path[STORAGE_MAX_PATH_LEN];
CCMRAM_BUF static FlashFS_Entry_t  s_pinned_entries[GAMES_MAX_TILES];
static bool                        s_pin_mode            = false;
static bool                        s_long_press_handled  = false;

extern const uint8_t g_rom_arkanoid_bin[];
extern const uint8_t g_rom_arkanoid_bin_end[];

void UI_Games_ResetPointers(void)
{
    games_grid_obj       = NULL;
    s_long_press_handled = false;
}

static bool games_str_eq_ci(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0')
    {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
        if (ca != cb)
        {
            return false;
        }
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0');
}

static bool games_already_listed(const char *fname)
{
    for (uint32_t i = 0U; i < s_games_count; i++)
    {
        if (!s_games[i].builtin && games_str_eq_ci(s_games[i].file, fname))
        {
            return true;
        }
    }
    return false;
}

static void games_show_toast(const char *msg, uint32_t border_hex)
{
    lv_obj_t *toast = lv_obj_create(lv_layer_top());
    lv_obj_set_size(toast, 250, 38);
    lv_obj_align(toast, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_set_style_bg_color(toast, lv_color_hex(0x101828), 0);
    lv_obj_set_style_bg_opa(toast, LV_OPA_90, 0);
    lv_obj_set_style_border_color(toast, lv_color_hex(border_hex), 0);
    lv_obj_set_style_border_width(toast, 2, 0);
    lv_obj_set_style_radius(toast, 8, 0);
    lv_obj_clear_flag(toast, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *lbl = lv_label_create(toast);
    lv_label_set_text(lbl, msg);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(lbl);
    lv_obj_del_delayed(toast, 1800);
}

static void games_toggle_pin(uint32_t idx)
{
    if (idx >= s_games_count || s_games[idx].builtin)
    {
        Beeper_ErrorAlert();
        games_show_toast("ROM games are already built-in", 0xFFAE00);
        return;
    }
    if (!FlashFS_IsMounted())
    {
        Beeper_ErrorAlert();
        games_show_toast("W25Q128 FlashFS not mounted", 0xFF5555);
        return;
    }

    char fname[STORAGE_MAX_NAME_LEN];
    snprintf(fname, sizeof(fname), "%s", s_games[idx].file);

    char msg[72];
    if (s_games[idx].from_flash)
    {
        if (FlashFS_UnpinGame(fname))
        {
            Beeper_Click();
            snprintf(msg, sizeof(msg), "Unpinned: %.48s", fname);
            games_show_toast(msg, 0xFFAE00);
        }
        else
        {
            Beeper_ErrorAlert();
            games_show_toast("ERR: Unpin failed", 0xFF5555);
        }
    }
    else
    {
        uint32_t bytes = 0UL;
        if (FlashFS_PinGameFromSD(fname, &bytes))
        {
            Beeper_BootMelody();
            snprintf(msg, sizeof(msg), "Pinned %.34s (%lu KB)", fname,
                     (unsigned long)((bytes + 1023UL) / 1024UL));
            games_show_toast(msg, 0x00FF66);
        }
        else
        {
            Beeper_ErrorAlert();
            games_show_toast("ERR: Pin to W25Q failed", 0xFF5555);
        }
    }

    UI_Games_PopulateGrid();
}

/* ==========================================================================
 * 4. Games Launcher (ROM + Pinned W25Q128 Flash + SD /games icon tiles)
 * ========================================================================== */

static void games_tile_event_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        if (s_pin_mode)
        {
            s_pin_mode = false;
            UI_Games_PopulateGrid();
        }
        else
        {
            g_ui_pending_screen = (int8_t)UI_SCREEN_HOME;
        }
        return;
    }
    if (code == LV_EVENT_PRESSED)
    {
        s_long_press_handled = false;
        return;
    }
    if (code == LV_EVENT_LONG_PRESSED)
    {
        uint32_t idx = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
        s_long_press_handled = true;
        games_toggle_pin(idx);
        return;
    }
    if (code != LV_EVENT_CLICKED)
    {
        return;
    }
    if (s_long_press_handled)
    {
        s_long_press_handled = false;
        return;
    }

    uint32_t idx = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= s_games_count)
    {
        return;
    }

    if (s_pin_mode)
    {
        games_toggle_pin(idx);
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
    else if (s_games[idx].from_flash)
    {
        snprintf(s_next_path, sizeof(s_next_path), "/games/%.60s", s_games[idx].file);
        started = s_games[idx].is_script
                  ? AppLoader_LoadAndRunScriptFromFlash(s_next_path)
                  : AppLoader_LoadAndRunFromFlash(s_next_path);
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

/* Looks for "<base>.bmp" next to the game in the cached SD /games listing */
static bool Games_FindSdIcon(const char *app_name, char *out_path, size_t out_size)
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

/* Looks for "/games/<base>.bmp" on W25Q128 LittleFS */
static bool Games_FindFlashIcon(const char *app_name, char *out_path, size_t out_size)
{
    const char *dot = strrchr(app_name, '.');
    if (dot == NULL || dot == app_name)
    {
        return false;
    }
    size_t base_len = (size_t)(dot - app_name);
    if (base_len > 52U)
    {
        base_len = 52U;
    }
    snprintf(out_path, out_size, "/games/%.*s.bmp", (int)base_len, app_name);

    uint32_t sz     = 0UL;
    bool     is_dir = false;
    return FlashFS_Stat(out_path, &sz, &is_dir) && !is_dir && (sz >= 54UL);
}

static void Games_AddTile(const char *title, const char *icon_path, bool icon_from_flash,
                          uint32_t accent_hex, bool pinned_badge)
{
    uint32_t idx = s_games_count - 1U;

    lv_obj_t * btn = lv_btn_create(games_grid_obj);
    lv_obj_set_size(btn, 92, 92);
    lv_obj_set_style_pad_all(btn, 2, 0);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(s_pin_mode ? 0x2F2918 : 0x252F48), 0);
    lv_obj_set_style_border_width(btn, 2, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(accent_hex), 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(0xFFFFFF), LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(btn, 3, LV_STATE_FOCUSED);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x324164), LV_STATE_FOCUSED);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);

    uint16_t *slot = (uint16_t *)(MM_EXT_IMAGE_BUF + idx * GAME_ICON_SLOT_BYTES);
    bool icon_ok   = false;
    if (icon_path != NULL)
    {
        icon_ok = icon_from_flash
                  ? UI_LoadBmpFromFlashToBuffer(icon_path, slot, GAME_ICON_SIZE, GAME_ICON_SIZE, &s_icon_dsc[idx])
                  : UI_LoadBmpToBuffer(icon_path, slot, GAME_ICON_SIZE, GAME_ICON_SIZE, &s_icon_dsc[idx]);
    }

    if (icon_ok)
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

    if (pinned_badge)
    {
        /* Compact W25Q Flash pinned badge in top-right corner */
        lv_obj_t * badge = lv_obj_create(btn);
        lv_obj_set_size(badge, 24, 14);
        lv_obj_align(badge, LV_ALIGN_TOP_RIGHT, -2, 2);
        lv_obj_set_style_pad_all(badge, 0, 0);
        lv_obj_set_style_radius(badge, 4, 0);
        lv_obj_set_style_border_width(badge, 0, 0);
        lv_obj_set_style_bg_color(badge, lv_color_hex(0x00C853), 0);
        lv_obj_set_style_bg_opa(badge, LV_OPA_90, 0);
        lv_obj_clear_flag(badge, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

        lv_obj_t * blbl = lv_label_create(badge);
        lv_label_set_text(blbl, "FL");
        lv_obj_set_style_text_color(blbl, lv_color_hex(0x0A1018), 0);
        lv_obj_center(blbl);
    }

    lv_obj_t * lbl = lv_label_create(btn);
    lv_obj_set_size(lbl, 86, 16);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(lbl, title);
    lv_obj_align(lbl, LV_ALIGN_BOTTOM_MID, 0, 0);

    lv_obj_add_event_cb(btn, games_tile_event_cb, LV_EVENT_PRESSED, (void *)(uintptr_t)idx);
    lv_obj_add_event_cb(btn, games_tile_event_cb, LV_EVENT_LONG_PRESSED, (void *)(uintptr_t)idx);
    lv_obj_add_event_cb(btn, games_tile_event_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)idx);
    lv_obj_add_event_cb(btn, games_tile_event_cb, LV_EVENT_KEY, (void *)(uintptr_t)idx);

    lv_group_t * grp = lv_group_get_default();
    if (grp != NULL) lv_group_add_obj(grp, btn);
}

static void btn_pin_mode_cb(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        if (s_pin_mode)
        {
            s_pin_mode = false;
            UI_Games_PopulateGrid();
        }
        else
        {
            g_ui_pending_screen = (int8_t)UI_SCREEN_HOME;
        }
        return;
    }
    if (code == LV_EVENT_CLICKED)
    {
        Beeper_Click();
        s_pin_mode = !s_pin_mode;
        if (s_pin_mode)
        {
            games_show_toast("Pin Mode: tap game to Pin/Unpin", 0xFFD54F);
        }
        UI_Games_PopulateGrid();
    }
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

    /* 1. Built-in ROM games (always available without SD card) */
    strncpy(s_games[0].file, "Arkanoid", sizeof(s_games[0].file) - 1U);
    s_games[0].file[sizeof(s_games[0].file) - 1U] = '\0';
    s_games[0].builtin    = true;
    s_games[0].is_script  = false;
    s_games[0].from_flash = false;
    s_games_count = 1;
    Games_AddTile("Arkanoid", NULL, false, 0x00FF66, false);

    strncpy(s_games[1].file, "C-Demo.c", sizeof(s_games[1].file) - 1U);
    s_games[1].file[sizeof(s_games[1].file) - 1U] = '\0';
    s_games[1].builtin    = true;
    s_games[1].is_script  = true;
    s_games[1].from_flash = false;
    s_games_count = 2;
    Games_AddTile("C-Demo.c", NULL, false, 0x00E5FF, false);

    static char title[STORAGE_MAX_NAME_LEN];
    static char icon_path[STORAGE_MAX_PATH_LEN];

    /* 2. Pinned W25Q128 LittleFS games (/games/<app>.bin and .c — works without SD card!) */
    uint32_t pinned_count = 0UL;
    if (FlashFS_IsMounted())
    {
        int32_t pn = FlashFS_ListPinnedGames(s_pinned_entries, GAMES_MAX_TILES);
        for (int32_t i = 0; i < pn && s_games_count < GAMES_MAX_TILES; i++)
        {
            const char *fname = s_pinned_entries[i].name;
            bool        is_scr = UI_EndsWithIgnoreCase(fname, ".c");

            Game_Entry_t *g = &s_games[s_games_count];
            strncpy(g->file, fname, sizeof(g->file) - 1U);
            g->file[sizeof(g->file) - 1U] = '\0';
            g->builtin    = false;
            g->is_script  = is_scr;
            g->from_flash = true;
            s_games_count++;
            pinned_count++;

            strncpy(title, fname, sizeof(title) - 1U);
            title[sizeof(title) - 1U] = '\0';
            if (!is_scr)
            {
                size_t len = strlen(title);
                if (len > 4U) title[len - 4U] = '\0';
            }

            bool has_icon = Games_FindFlashIcon(fname, icon_path, sizeof(icon_path));
            Games_AddTile(title, has_icon ? icon_path : NULL, true,
                          is_scr ? 0x00E5FF : 0x00E676, true);
        }
    }

    /* 3. Unpinned SD card games (.bin native apps and .c C-scripts) */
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
        if (games_already_listed(fname))
        {
            continue; /* Already shown as pinned W25Q128 tile */
        }

        Game_Entry_t *g = &s_games[s_games_count];
        strncpy(g->file, fname, sizeof(g->file) - 1U);
        g->file[sizeof(g->file) - 1U] = '\0';
        g->builtin    = false;
        g->is_script  = is_scr;
        g->from_flash = false;
        s_games_count++;

        strncpy(title, fname, sizeof(title) - 1U);
        title[sizeof(title) - 1U] = '\0';
        if (is_bin)
        {
            size_t len = strlen(title);
            if (len > 4U) title[len - 4U] = '\0';
        }

        bool has_icon = Games_FindSdIcon(fname, icon_path, sizeof(icon_path));
        Games_AddTile(title, has_icon ? icon_path : NULL, false,
                      is_scr ? 0x00E5FF : 0xFFAE00, false);
    }

    if (!SDCard_IsMounted())
    {
        lv_obj_t * lbl = lv_label_create(games_grid_obj);
        lv_obj_set_style_text_color(lbl, lv_color_hex(pinned_count > 0UL ? 0x00E5FF : 0x888888), 0);
        if (pinned_count > 0UL)
        {
            lv_label_set_text_fmt(lbl, "No SD: ROM + %lu W25Q pinned", (unsigned long)pinned_count);
        }
        else
        {
            lv_label_set_text(lbl, "No SD card: built-in games only");
        }
    }

    /* Pin / Unpin mode toggle tile (W25Q128 Flash library management) */
    if (FlashFS_IsMounted())
    {
        lv_obj_t * pin_btn = lv_btn_create(games_grid_obj);
        lv_obj_set_size(pin_btn, 92, 92);
        lv_obj_set_style_radius(pin_btn, 10, 0);
        lv_obj_set_style_bg_color(pin_btn, lv_color_hex(s_pin_mode ? 0x4A3A00 : 0x262218), 0);
        lv_obj_set_style_border_width(pin_btn, 2, 0);
        lv_obj_set_style_border_color(pin_btn, lv_color_hex(s_pin_mode ? 0xFFEA00 : 0xFFD54F), 0);
        lv_obj_set_style_border_color(pin_btn, lv_color_hex(0xFFFFFF), LV_STATE_FOCUSED);
        lv_obj_t * pin_lbl = lv_label_create(pin_btn);
        lv_label_set_text(pin_lbl, s_pin_mode ? (LV_SYMBOL_OK "\nPin: ON") : (LV_SYMBOL_SAVE "\nPin W25Q"));
        lv_obj_set_style_text_align(pin_lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_center(pin_lbl);
        lv_obj_add_event_cb(pin_btn, btn_pin_mode_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_add_event_cb(pin_btn, btn_pin_mode_cb, LV_EVENT_KEY, NULL);
        if (grp != NULL) lv_group_add_obj(grp, pin_btn);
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
    lv_obj_scroll_to_y(games_grid_obj, 0, LV_ANIM_OFF);
}

void UI_Games_BuildScreen(void)
{
    s_pin_mode           = false;
    s_long_press_handled = false;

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
    if (SDCard_IsMounted())
    {
        OSTasks_RequestDirList("/games");
    }
}
