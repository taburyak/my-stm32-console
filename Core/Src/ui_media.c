#include "ui_internal.h"
#include "app_loader.h"
#include "audio_player.h"
#include "audio_service.h"
#include "beeper.h"
#include "ccmram.h"
#include "esp_companion.h"
#include "fatfs.h"
#include "sdcard_fatfs.h"
#include "usb_host_manager.h"
#include "vs1053.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lv_obj_t *s_snd_lbl_vol    = NULL;
static lv_obj_t *s_snd_lbl_bass   = NULL;
static lv_obj_t *s_snd_lbl_treble = NULL;
static lv_obj_t *s_snd_lbl_sys    = NULL;
static lv_obj_t *s_mus_lbl_title  = NULL;
static lv_obj_t *s_mus_lbl_info   = NULL;
static lv_obj_t *s_mus_lbl_time   = NULL;
static lv_obj_t *s_mus_bar        = NULL;
static lv_obj_t *s_mus_list       = NULL;
static lv_obj_t *s_mus_lbl_play   = NULL;
static lv_obj_t *s_mus_lbl_mode   = NULL;
static lv_obj_t *s_rad_lbl_title  = NULL;
static lv_obj_t *s_rad_lbl_info   = NULL;
static lv_obj_t *s_rad_lbl_time   = NULL;
static lv_obj_t *s_rad_bar        = NULL;
static lv_obj_t *s_rad_list       = NULL;
static lv_obj_t *s_vis_lbl_title  = NULL;
static lv_obj_t *s_vis_lbl_info   = NULL;
static lv_obj_t *s_vis_lbl_play   = NULL;
static lv_obj_t *s_vis_panel      = NULL;
static uint8_t   s_vis_band_val[AUDIO_VIS_BANDS];
static uint8_t   s_vis_peak_val[AUDIO_VIS_BANDS];
static uint8_t   s_vis_vu_l_val   = 0U;
static uint8_t   s_vis_vu_r_val   = 0U;
static uint32_t  s_vis_last_draw  = 0U;
static uint32_t  s_vis_last_meta  = 0U;

void UI_Media_ResetPointers(void)
{
    s_snd_lbl_vol    = NULL;
    s_snd_lbl_bass   = NULL;
    s_snd_lbl_treble = NULL;
    s_snd_lbl_sys    = NULL;
    s_mus_lbl_title  = NULL;
    s_mus_lbl_info   = NULL;
    s_mus_lbl_time   = NULL;
    s_mus_bar        = NULL;
    s_mus_list       = NULL;
    s_mus_lbl_play   = NULL;
    s_mus_lbl_mode   = NULL;
    s_rad_lbl_title  = NULL;
    s_rad_lbl_info   = NULL;
    s_rad_lbl_time   = NULL;
    s_rad_bar        = NULL;
    s_rad_list       = NULL;
    s_vis_lbl_title  = NULL;
    s_vis_lbl_info   = NULL;
    s_vis_lbl_play   = NULL;
    s_vis_panel      = NULL;
}

/* ==========================================================================
 * Sound Settings Screen (volume, tone, system sounds; persisted by audio_service)
 * ========================================================================== */

typedef enum {
    SND_ACT_VOL_DN = 1,
    SND_ACT_VOL_UP,
    SND_ACT_BASS_DN,
    SND_ACT_BASS_UP,
    SND_ACT_TREBLE_DN,
    SND_ACT_TREBLE_UP,
    SND_ACT_SYS_MODE,
    SND_ACT_TEST,
    SND_ACT_BACK
} Sound_Action_t;

#define SND_VOLUME_STEP 5U

static void Sound_UpdateLabels(void)
{
    if (s_snd_lbl_vol == NULL)
    {
        return;
    }
    lv_label_set_text_fmt(s_snd_lbl_vol, "%u%%", (unsigned int)AudioSvc_GetVolume());
    lv_label_set_text_fmt(s_snd_lbl_bass, "+%d dB", (int)AudioSvc_GetBass());
    int t15 = (int)AudioSvc_GetTreble() * 15;
    lv_label_set_text_fmt(s_snd_lbl_treble, "%s%d.%d dB", (t15 < 0) ? "-" : "+", abs(t15) / 10, abs(t15) % 10);
    lv_label_set_text_fmt(s_snd_lbl_sys, "System sounds: %s", AudioSvc_SysModeName(AudioSvc_GetSysMode()));
}

static void sound_btn_cb(lv_event_t * e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED)
    {
        return;
    }
    Sound_Action_t act = (Sound_Action_t)(uintptr_t)lv_event_get_user_data(e);
    uint8_t vol = AudioSvc_GetVolume();
    switch (act)
    {
        case SND_ACT_VOL_DN:    AudioSvc_SetVolume((vol > SND_VOLUME_STEP) ? (uint8_t)(vol - SND_VOLUME_STEP) : 0U); break;
        case SND_ACT_VOL_UP:    AudioSvc_SetVolume((uint8_t)(vol + SND_VOLUME_STEP)); break;
        case SND_ACT_BASS_DN:   AudioSvc_SetBass((int8_t)(AudioSvc_GetBass() - 1)); break;
        case SND_ACT_BASS_UP:   AudioSvc_SetBass((int8_t)(AudioSvc_GetBass() + 1)); break;
        case SND_ACT_TREBLE_DN: AudioSvc_SetTreble((int8_t)(AudioSvc_GetTreble() - 1)); break;
        case SND_ACT_TREBLE_UP: AudioSvc_SetTreble((int8_t)(AudioSvc_GetTreble() + 1)); break;
        case SND_ACT_SYS_MODE:
            AudioSvc_SetSysMode((AudioSvc_SysMode_t)(((uint32_t)AudioSvc_GetSysMode() + 1U) % (uint32_t)AUDIO_SYS_COUNT));
            break;
        case SND_ACT_BACK:
            Beeper_Click();
            if (g_ui_sound_return == UI_SCREEN_HOME)
            {
                g_ui_home_active_col = 2U;
            }
            g_ui_pending_screen = (int8_t)g_ui_sound_return;
            return;
        default:
            break;
    }
    AudioSvc_Save();
    Sound_UpdateLabels();
    /* Preview with the new settings: a click for volume/tone steps, the notify chime for mode and test */
    if (act == SND_ACT_SYS_MODE || act == SND_ACT_TEST)
    {
        Beeper_BootMelody();
    }
    else
    {
        Beeper_Click();
    }
}

static lv_obj_t *Sound_CreateBtn(int16_t x, int16_t y, int16_t w, const char *txt, Sound_Action_t act, uint32_t bg)
{
    lv_obj_t *btn = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn, w, 30);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg), 0);
    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, txt);
    lv_obj_center(lbl);
    lv_obj_add_event_cb(btn, sound_btn_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)act);
    lv_obj_add_event_cb(btn, UI_GlobalKeyEventCb, LV_EVENT_KEY, NULL);
    lv_group_t *grp = lv_group_get_default();
    if (grp != NULL) lv_group_add_obj(grp, btn);
    return btn;
}

static lv_obj_t *Sound_CreateRow(int16_t y, const char *name, Sound_Action_t dn, Sound_Action_t up,
                                 lv_obj_t **out_up_btn)
{
    lv_obj_t *lbl = lv_label_create(g_ui_workspace);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_pos(lbl, 10, y + 7);
    lv_label_set_text(lbl, name);

    (void)Sound_CreateBtn(104, y, 44, LV_SYMBOL_MINUS, dn, 0x455A64);
    lv_obj_t *val = lv_label_create(g_ui_workspace);
    lv_obj_set_style_text_color(val, lv_color_hex(g_ui_themes[g_ui_theme_id % UI_THEME_COUNT].title_col), 0);
    lv_obj_set_width(val, 112);
    lv_obj_set_style_text_align(val, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(val, 152, y + 7);
    lv_obj_t *up_btn = Sound_CreateBtn(268, y, 44, LV_SYMBOL_PLUS, up, 0x00695C);
    if (out_up_btn != NULL)
    {
        *out_up_btn = up_btn;
    }
    return val;
}

void UI_Media_BuildSoundScreen(void)
{
    lv_obj_t *vol_up = NULL;
    s_snd_lbl_vol    = Sound_CreateRow(8, LV_SYMBOL_VOLUME_MAX " Volume", SND_ACT_VOL_DN, SND_ACT_VOL_UP, &vol_up);
    s_snd_lbl_bass   = Sound_CreateRow(46, "Bass", SND_ACT_BASS_DN, SND_ACT_BASS_UP, NULL);
    s_snd_lbl_treble = Sound_CreateRow(84, "Treble", SND_ACT_TREBLE_DN, SND_ACT_TREBLE_UP, NULL);

    lv_obj_t *btn_sys = Sound_CreateBtn(10, 122, 302, "", SND_ACT_SYS_MODE, 0x37474F);
    s_snd_lbl_sys = lv_obj_get_child(btn_sys, 0);

    lv_obj_t *hint = lv_label_create(g_ui_workspace);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x90A4AE), 0);
    lv_obj_set_pos(hint, 10, 156);
    lv_label_set_text(hint, VS1053_IsPresent() ? "Speaker = VS1053 when idle, buzzer during music"
                                               : "VS1053 not detected: buzzer only");

    (void)Sound_CreateBtn(10, 176, 148, LV_SYMBOL_LEFT " Back", SND_ACT_BACK, 0x37474F);
    (void)Sound_CreateBtn(164, 176, 148, LV_SYMBOL_AUDIO " Test", SND_ACT_TEST, 0x0277BD);

    Sound_UpdateLabels();
    lv_group_t *grp = lv_group_get_default();
    if (grp != NULL && vol_up != NULL)
    {
        lv_group_focus_obj(vol_up);
    }
}

/* ==========================================================================
 * Keyboard Multimedia Keys (HID Consumer Control) + on-screen volume toast
 * ========================================================================== */

#define MEDIA_VOL_STEP         5U
#define MEDIA_REPEAT_DELAY_MS  400U
#define MEDIA_REPEAT_RATE_MS   120U
#define MEDIA_SAVE_DELAY_MS    1000U
#define MEDIA_TOAST_MS         1200U

static lv_obj_t *s_media_toast       = NULL;
static uint32_t  s_media_toast_tick  = 0U;
static uint32_t  s_media_repeat_tick = 0U;
static uint32_t  s_media_save_tick   = 0U;
static bool      s_media_save_due    = false;

static void Media_ShowToast(const char *text)
{
    if (s_media_toast == NULL)
    {
        /* Top layer: survives screen rebuilds (lv_obj_clean of the workspace) */
        s_media_toast = lv_label_create(lv_layer_top());
        lv_obj_set_style_bg_color(s_media_toast, lv_color_hex(0x101826), 0);
        lv_obj_set_style_bg_opa(s_media_toast, LV_OPA_90, 0);
        lv_obj_set_style_border_color(s_media_toast, lv_color_hex(0xFF40FF), 0);
        lv_obj_set_style_border_width(s_media_toast, 1, 0);
        lv_obj_set_style_radius(s_media_toast, 6, 0);
        lv_obj_set_style_pad_all(s_media_toast, 6, 0);
        lv_obj_set_style_text_color(s_media_toast, lv_color_hex(0xFFFFFF), 0);
        lv_obj_align(s_media_toast, LV_ALIGN_TOP_MID, 0, 30);
    }
    lv_label_set_text(s_media_toast, text);
    lv_obj_clear_flag(s_media_toast, LV_OBJ_FLAG_HIDDEN);
    s_media_toast_tick = HAL_GetTick();
}

static void Media_ChangeVolume(int32_t delta)
{
    int32_t vol = (int32_t)AudioSvc_GetVolume() + delta;
    if (vol < 0) vol = 0;
    if (vol > (int32_t)AUDIO_VOLUME_MAX) vol = (int32_t)AUDIO_VOLUME_MAX;
    AudioSvc_SetVolume((uint8_t)vol);
    s_media_save_due  = true;
    s_media_save_tick = HAL_GetTick();
    char txt[24];
    snprintf(txt, sizeof(txt), "%s %u%%", (vol == 0) ? LV_SYMBOL_MUTE : LV_SYMBOL_VOLUME_MAX, (unsigned int)vol);
    Media_ShowToast(txt);
    Sound_UpdateLabels();
}

void UI_Media_KeysProcess(void)
{
    uint32_t now = HAL_GetTick();
    uint16_t usage;
    while (USBHostManager_TakeMediaKey(&usage))
    {
        lv_disp_trig_activity(NULL); /* media keys count as user activity for the screensaver */
        s_media_repeat_tick = now + MEDIA_REPEAT_DELAY_MS;
        switch (usage)
        {
            case HID_USAGE_CONSUMER_VOLUME_INCREMENT: Media_ChangeVolume((int32_t)MEDIA_VOL_STEP);  break;
            case HID_USAGE_CONSUMER_VOLUME_DECREMENT: Media_ChangeVolume(-(int32_t)MEDIA_VOL_STEP); break;
            case HID_USAGE_CONSUMER_MUTE:
                AudioSvc_SetMuted(!AudioSvc_IsMuted());
                Media_ShowToast(AudioSvc_IsMuted() ? LV_SYMBOL_MUTE " Muted" : LV_SYMBOL_VOLUME_MAX " Unmuted");
                break;
            case HID_USAGE_CONSUMER_PLAY_PAUSE:
                AudioPlayer_TogglePause();
                break;
            case HID_USAGE_CONSUMER_STOP:
                AudioPlayer_Stop();
                Media_ShowToast(LV_SYMBOL_STOP " Stop");
                break;
            case HID_USAGE_CONSUMER_SCAN_NEXT_TRACK:
                AudioPlayer_Next();
                Media_ShowToast(LV_SYMBOL_NEXT " Next");
                break;
            case HID_USAGE_CONSUMER_SCAN_PREVIOUS_TRACK:
                AudioPlayer_Prev();
                Media_ShowToast(LV_SYMBOL_PREV " Previous");
                break;
            case HID_USAGE_CONSUMER_AL_CONSUMER_CONTROL_CONFIGURATION:
                if (!AppLoader_IsRunning())
                {
                    g_ui_pending_screen = (int8_t)UI_SCREEN_MUSIC; /* "media player" key opens the player */
                }
                break;
            default:
                printf("[MEDIA] Unhandled consumer usage 0x%04X\r\n", (unsigned int)usage);
                break;
        }
    }

    /* Held volume keys repeat (the keyboard only reports press and release) */
    uint16_t held = USBHostManager_GetMediaKeyHeld();
    if ((held == HID_USAGE_CONSUMER_VOLUME_INCREMENT || held == HID_USAGE_CONSUMER_VOLUME_DECREMENT) &&
        (int32_t)(now - s_media_repeat_tick) >= 0)
    {
        s_media_repeat_tick = now + MEDIA_REPEAT_RATE_MS;
        Media_ChangeVolume((held == HID_USAGE_CONSUMER_VOLUME_INCREMENT) ? (int32_t)MEDIA_VOL_STEP
                                                                          : -(int32_t)MEDIA_VOL_STEP);
    }

    /* Persist the volume once the user stops adjusting it */
    if (s_media_save_due && held == 0U && (now - s_media_save_tick) >= MEDIA_SAVE_DELAY_MS)
    {
        s_media_save_due = false;
        AudioSvc_Save();
    }
    if (s_media_toast != NULL && (now - s_media_toast_tick) >= MEDIA_TOAST_MS)
    {
        lv_obj_add_flag(s_media_toast, LV_OBJ_FLAG_HIDDEN);
    }
}

/* ==========================================================================
 * Music Player Screen (folder playlist on top of the background AudioPlayer task)
 * ========================================================================== */

typedef enum {
    MUS_ACT_PREV = 1,
    MUS_ACT_PLAY_PAUSE,
    MUS_ACT_NEXT,
    MUS_ACT_STOP,
    MUS_ACT_MODE,
    MUS_ACT_BACK
} Music_Action_t;

#define MUS_LIST_MAX 48U

/* user_data of playlist rows */
#define MUS_ITEM_FILE   0U
#define MUS_ITEM_FOLDER 1U
#define MUS_ITEM_UP     2U

CCMRAM_BUF static DIR                  s_mus_dir_obj;
CCMRAM_BUF static AudioPlayer_Status_t s_mus_st;
static char     s_music_dir[96]    = "";
static char     s_music_browse[96] = "";  /* folder picked by the user ("" = follow the playing track) */
static char     s_mus_track_dir[96] = ""; /* folder of the last track seen, to follow album changes */
static uint32_t s_mus_count      = 0U;
static uint32_t s_mus_seq        = 0xFFFFFFFFU;
static uint32_t s_mus_last_tick  = 0U;

static const char *Music_ModeSymbol(AudioPlayer_Mode_t mode)
{
    switch (mode)
    {
        case AUDIO_MODE_REPEAT_ALL: return LV_SYMBOL_LOOP;
        case AUDIO_MODE_REPEAT_ONE: return LV_SYMBOL_LOOP "1";
        case AUDIO_MODE_SHUFFLE:    return LV_SYMBOL_SHUFFLE;
        default:                    return LV_SYMBOL_RIGHT LV_SYMBOL_RIGHT;
    }
}

/* Folder of a FatFs path ("" = root) */
static void Music_DirOf(const char *path, char *dir, size_t size)
{
    const char *slash = strrchr(path, '/');
    size_t len = (slash != NULL) ? (size_t)(slash - path) : 0U;
    if (len >= size) len = size - 1U;
    memcpy(dir, path, len);
    dir[len] = '\0';
}

static void Music_PlayListItem(lv_obj_t *btn)
{
    const char *name = (s_mus_list != NULL && btn != NULL) ? lv_list_get_btn_text(s_mus_list, btn) : NULL;
    if (name == NULL)
    {
        return;
    }
    char path[AUDIO_PLAYER_PATH_MAX];
    if (s_music_dir[0] != '\0') snprintf(path, sizeof(path), "%s/%s", s_music_dir, name);
    else                        snprintf(path, sizeof(path), "%s", name);
    if (!AudioPlayer_Play(path))
    {
        Beeper_ErrorAlert();
    }
}

static void music_key_cb(lv_event_t * e)
{
    if (lv_event_get_code(e) == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        g_ui_home_active_col = 2U;
        g_ui_pending_screen = (int8_t)UI_SCREEN_HOME;
    }
}

static void music_list_cb(lv_event_t * e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED)
    {
        return;
    }
    lv_obj_t *btn  = lv_event_get_target(e);
    uint32_t  kind = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (kind == MUS_ITEM_FILE)
    {
        Music_PlayListItem(btn);
        return;
    }
    Beeper_Click();
    if (kind == MUS_ITEM_UP)
    {
        Music_DirOf(s_music_dir, s_music_browse, sizeof(s_music_browse));
    }
    else
    {
        const char *name = lv_list_get_btn_text(s_mus_list, btn);
        if (name == NULL)
        {
            return;
        }
        if (s_music_dir[0] != '\0') snprintf(s_music_browse, sizeof(s_music_browse), "%.47s/%.47s", s_music_dir, name);
        else                        snprintf(s_music_browse, sizeof(s_music_browse), "%s", name);
    }
    if (s_music_browse[0] == '\0')
    {
        snprintf(s_music_browse, sizeof(s_music_browse), "/"); /* SD root */
    }
    g_ui_pending_screen = (int8_t)UI_SCREEN_MUSIC;
}

/* First track row of the playlist (folders and ".." come first), NULL if the folder has no tracks */
static lv_obj_t *Music_FirstTrackRow(void)
{
    uint32_t cnt = (s_mus_list != NULL) ? lv_obj_get_child_cnt(s_mus_list) : 0U;
    for (uint32_t i = 0U; i < cnt; i++)
    {
        lv_obj_t *b = lv_obj_get_child(s_mus_list, (int32_t)i);
        if (lv_obj_check_type(b, &lv_list_btn_class) && lv_obj_has_flag(b, LV_OBJ_FLAG_USER_1))
        {
            return b;
        }
    }
    return NULL;
}

static void music_btn_cb(lv_event_t * e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED)
    {
        return;
    }
    Music_Action_t act = (Music_Action_t)(uintptr_t)lv_event_get_user_data(e);
    switch (act)
    {
        case MUS_ACT_PREV: AudioPlayer_Prev(); break;
        case MUS_ACT_NEXT: AudioPlayer_Next(); break;
        case MUS_ACT_STOP: AudioPlayer_Stop(); break;
        case MUS_ACT_MODE:
            Beeper_Click();
            AudioSvc_CyclePlayMode();
            break;
        case MUS_ACT_PLAY_PAUSE:
            if (AudioPlayer_GetState() == AUDIO_STATE_IDLE && s_mus_st.path[0] == '\0')
            {
                /* Nothing played yet: start the first track of the folder */
                lv_obj_t *first = Music_FirstTrackRow();
                if (first != NULL)
                {
                    Music_PlayListItem(first);
                }
                else
                {
                    AudioPlayer_TogglePause(); /* player falls back to SD:/Music and its sub-folders */
                }
            }
            else
            {
                AudioPlayer_TogglePause();
            }
            break;
        case MUS_ACT_BACK:
            Beeper_Click();
            g_ui_home_active_col = 2U;
            g_ui_pending_screen = (int8_t)UI_SCREEN_HOME;
            break;
        default:
            break;
    }
}

static lv_obj_t *Music_CreateBtn(int16_t x, int16_t y, int16_t w, int16_t h, const char *txt, Music_Action_t act,
                                 uint32_t bg)
{
    lv_obj_t *btn = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg), 0);
    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, txt);
    lv_obj_center(lbl);
    lv_obj_add_event_cb(btn, music_btn_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)act);
    lv_obj_add_event_cb(btn, music_key_cb, LV_EVENT_KEY, NULL);
    return btn;
}

static void Music_Refresh(bool force)
{
    if (s_mus_lbl_title == NULL)
    {
        return;
    }
    AudioPlayer_GetStatus(&s_mus_st);
    bool changed = force || (s_mus_st.track_seq != s_mus_seq);
    s_mus_seq = s_mus_st.track_seq;

    if (changed)
    {
        bool active = (s_mus_st.state != AUDIO_STATE_IDLE);
        lv_label_set_text(s_mus_lbl_title, (s_mus_st.title[0] != '\0') ? s_mus_st.title : "No track selected");
        lv_label_set_text(s_mus_lbl_play, (s_mus_st.state == AUDIO_STATE_PLAYING) ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
        lv_label_set_text(s_mus_lbl_mode, Music_ModeSymbol(s_mus_st.mode));

        /* Highlight the playing file in the folder list */
        const char *base = strrchr(s_mus_st.path, '/');
        base = (base != NULL) ? (base + 1) : s_mus_st.path;
        uint32_t cnt = (s_mus_list != NULL) ? lv_obj_get_child_cnt(s_mus_list) : 0U;
        if (!active && s_mus_list != NULL)
        {
            lv_obj_scroll_to_y(s_mus_list, 0, LV_ANIM_OFF);
        }
        for (uint32_t i = 0U; i < cnt; i++)
        {
            lv_obj_t *b = lv_obj_get_child(s_mus_list, (int32_t)i);
            const char *t = lv_list_get_btn_text(s_mus_list, b);
            if (active && t != NULL && lv_obj_has_flag(b, LV_OBJ_FLAG_USER_1) && strcmp(t, base) == 0)
            {
                lv_obj_add_state(b, LV_STATE_CHECKED);
                lv_obj_scroll_to_view(b, LV_ANIM_OFF);
            }
            else
            {
                lv_obj_clear_state(b, LV_STATE_CHECKED);
            }
        }
    }

    uint32_t pos = s_mus_st.decode_sec;
    uint32_t dur = s_mus_st.duration_sec;
    if (s_mus_st.state == AUDIO_STATE_IDLE)
    {
        lv_label_set_text_fmt(s_mus_lbl_info, "%s  -  %s", AudioPlayer_ModeName(s_mus_st.mode),
                              VS1053_IsPresent() ? "stopped" : "VS1053 not detected");
        lv_label_set_text(s_mus_lbl_time, "--:--");
        lv_bar_set_value(s_mus_bar, 0, LV_ANIM_OFF);
        return;
    }
    if (s_mus_st.artist[0] != '\0')
    {
        lv_label_set_text_fmt(s_mus_lbl_info, "%s  -  %s %lu kbps", s_mus_st.artist, s_mus_st.format,
                              (unsigned long)s_mus_st.kbps);
    }
    else
    {
        lv_label_set_text_fmt(s_mus_lbl_info, "%s %lu kbps  %lu Hz %s", s_mus_st.format, (unsigned long)s_mus_st.kbps,
                              (unsigned long)s_mus_st.sample_rate, s_mus_st.stereo ? "stereo" : "mono");
    }
    lv_label_set_text_fmt(s_mus_lbl_time, "%02lu:%02lu / %02lu:%02lu", (unsigned long)(pos / 60U),
                          (unsigned long)(pos % 60U), (unsigned long)(dur / 60U), (unsigned long)(dur % 60U));
    uint32_t pct = (s_mus_st.file_size > 0U) ?
                   (uint32_t)(((uint64_t)s_mus_st.bytes_sent * 100U) / s_mus_st.file_size) : 0U;
    lv_bar_set_value(s_mus_bar, (int32_t)((pct > 100U) ? 100U : pct), LV_ANIM_OFF);
}

void UI_Media_MusicUpdate(void)
{
    if (g_ui_current_screen != UI_SCREEN_MUSIC || s_mus_lbl_title == NULL || (HAL_GetTick() - s_mus_last_tick) < 500U)
    {
        return;
    }
    s_mus_last_tick = HAL_GetTick();
    Music_Refresh(false);

    /* The playing album changed (auto-advance to another folder, SD Explorer, keyboard Play):
     * follow it, but leave the user's own browsing alone while the same album keeps playing */
    char dir[sizeof(s_music_dir)];
    Music_DirOf(s_mus_st.path, dir, sizeof(dir));
    if (s_mus_st.state != AUDIO_STATE_IDLE && strcmp(dir, s_mus_track_dir) != 0)
    {
        snprintf(s_mus_track_dir, sizeof(s_mus_track_dir), "%s", dir);
        if (strcmp(dir, s_music_dir) != 0)
        {
            s_music_browse[0] = '\0';
            g_ui_pending_screen  = (int8_t)UI_SCREEN_MUSIC;
        }
    }
}

void UI_Media_BuildMusicScreen(void)
{
    uint32_t accent = g_ui_themes[g_ui_theme_id % UI_THEME_COUNT].title_col;
    AudioPlayer_GetStatus(&s_mus_st);
    Music_DirOf(s_mus_st.path, s_mus_track_dir, sizeof(s_mus_track_dir));
    if (strcmp(s_music_browse, "/") == 0)
    {
        s_music_dir[0] = '\0';
    }
    else if (s_music_browse[0] != '\0')
    {
        snprintf(s_music_dir, sizeof(s_music_dir), "%s", s_music_browse);
    }
    else if (s_mus_st.path[0] != '\0')
    {
        snprintf(s_music_dir, sizeof(s_music_dir), "%s", s_mus_track_dir);
    }
    else if (f_stat("Music", &g_ui_fno) == FR_OK && (g_ui_fno.fattrib & AM_DIR) != 0U)
    {
        snprintf(s_music_dir, sizeof(s_music_dir), "Music");
    }
    else
    {
        s_music_dir[0] = '\0';
    }

    lv_obj_t *back = Music_CreateBtn(6, 4, 60, 26, LV_SYMBOL_LEFT " Back", MUS_ACT_BACK, 0x37474F);
    lv_obj_t *lbl_dir = lv_label_create(g_ui_workspace);
    lv_obj_set_style_text_color(lbl_dir, lv_color_hex(0x90A4AE), 0);
    lv_obj_set_pos(lbl_dir, 74, 9);
    lv_obj_set_width(lbl_dir, 240);
    lv_label_set_long_mode(lbl_dir, LV_LABEL_LONG_DOT);
    lv_label_set_text_fmt(lbl_dir, LV_SYMBOL_DIRECTORY " /%s", s_music_dir);

    /* Now-playing card */
    lv_obj_t *card = lv_obj_create(g_ui_workspace);
    lv_obj_set_size(card, 308, 62);
    lv_obj_set_pos(card, 6, 34);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x101826), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(accent), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_pad_all(card, 4, 0);

    s_mus_lbl_title = lv_label_create(card);
    lv_obj_set_style_text_color(s_mus_lbl_title, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_width(s_mus_lbl_title, 296);
    lv_obj_set_pos(s_mus_lbl_title, 0, 0);
    lv_label_set_long_mode(s_mus_lbl_title, LV_LABEL_LONG_SCROLL_CIRCULAR);

    s_mus_lbl_info = lv_label_create(card);
    lv_obj_set_style_text_color(s_mus_lbl_info, lv_color_hex(0x90A4AE), 0);
    lv_obj_set_width(s_mus_lbl_info, 296);
    lv_obj_set_pos(s_mus_lbl_info, 0, 18);
    lv_label_set_long_mode(s_mus_lbl_info, LV_LABEL_LONG_DOT);

    s_mus_bar = lv_bar_create(card);
    lv_obj_set_size(s_mus_bar, 180, 8);
    lv_obj_set_pos(s_mus_bar, 0, 42);
    lv_bar_set_range(s_mus_bar, 0, 100);
    lv_obj_set_style_bg_color(s_mus_bar, lv_color_hex(accent), LV_PART_INDICATOR);

    s_mus_lbl_time = lv_label_create(card);
    lv_obj_set_style_text_color(s_mus_lbl_time, lv_color_hex(accent), 0);
    lv_obj_set_width(s_mus_lbl_time, 112);
    lv_obj_set_style_text_align(s_mus_lbl_time, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(s_mus_lbl_time, 184, 37);

    /* Folder playlist: ".." first, then sub-folders (albums), then tracks */
    s_mus_list = lv_list_create(g_ui_workspace);
    lv_obj_set_size(s_mus_list, 308, 78);
    lv_obj_set_pos(s_mus_list, 6, 100);
    lv_obj_set_style_pad_all(s_mus_list, 2, 0);
    uint32_t count = 0U;
    uint32_t rows  = 0U;
    if (s_music_dir[0] != '\0')
    {
        lv_obj_t *up = lv_list_add_btn(s_mus_list, LV_SYMBOL_UP, "..");
        lv_obj_set_style_pad_ver(up, 4, 0);
        lv_obj_add_event_cb(up, music_list_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)MUS_ITEM_UP);
        lv_obj_add_event_cb(up, music_key_cb, LV_EVENT_KEY, NULL);
        rows++;
    }
    for (uint32_t pass = 0U; pass < 2U && SDCard_IsMounted(); pass++)
    {
        if (f_opendir(&s_mus_dir_obj, s_music_dir) != FR_OK)
        {
            break;
        }
        while (rows < MUS_LIST_MAX && f_readdir(&s_mus_dir_obj, &g_ui_fno) == FR_OK && g_ui_fno.fname[0] != '\0')
        {
            bool is_dir  = (g_ui_fno.fattrib & AM_DIR) != 0U;
            bool is_hide = (g_ui_fno.fattrib & (AM_HID | AM_SYS)) != 0U || g_ui_fno.fname[0] == '.';
            if (is_hide || (pass == 0U && !is_dir) ||
                (pass == 1U && (is_dir || !AudioPlayer_IsAudioFile(g_ui_fno.fname))))
            {
                continue;
            }
            lv_obj_t *b = lv_list_add_btn(s_mus_list, is_dir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_AUDIO, g_ui_fno.fname);
            lv_obj_set_style_pad_ver(b, 4, 0);
            lv_obj_add_event_cb(b, music_list_cb, LV_EVENT_CLICKED,
                                (void *)(uintptr_t)(is_dir ? MUS_ITEM_FOLDER : MUS_ITEM_FILE));
            lv_obj_add_event_cb(b, music_key_cb, LV_EVENT_KEY, NULL);
            if (!is_dir)
            {
                lv_obj_add_flag(b, LV_OBJ_FLAG_USER_1); /* track row: highlight target */
                lv_obj_set_style_bg_color(b, lv_color_hex(0x00695C), LV_STATE_CHECKED);
                lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_CHECKED);
                count++;
            }
            rows++;
        }
        (void)f_closedir(&s_mus_dir_obj);
    }
    s_mus_count = count;
    if (rows == 0U)
    {
        lv_list_add_text(s_mus_list, SDCard_IsMounted() ? "No audio files here (mp3, ogg, wav, mid...)"
                                                        : "SD card not mounted");
    }

    /* Transport controls */
    lv_obj_t *prev = Music_CreateBtn(6,   182, 58, 30, LV_SYMBOL_PREV, MUS_ACT_PREV, 0x455A64);
    lv_obj_t *play = Music_CreateBtn(68,  182, 58, 30, LV_SYMBOL_PLAY, MUS_ACT_PLAY_PAUSE, 0x00A859);
    lv_obj_t *next = Music_CreateBtn(130, 182, 58, 30, LV_SYMBOL_NEXT, MUS_ACT_NEXT, 0x455A64);
    lv_obj_t *stop = Music_CreateBtn(192, 182, 58, 30, LV_SYMBOL_STOP, MUS_ACT_STOP, 0x8E2424);
    lv_obj_t *mode = Music_CreateBtn(254, 182, 60, 30, "", MUS_ACT_MODE, 0x0277BD);
    s_mus_lbl_play = lv_obj_get_child(play, 0);
    s_mus_lbl_mode = lv_obj_get_child(mode, 0);

    lv_group_t *grp = lv_group_get_default();
    if (grp != NULL)
    {
        lv_group_add_obj(grp, prev);
        lv_group_add_obj(grp, play);
        lv_group_add_obj(grp, next);
        lv_group_add_obj(grp, stop);
        lv_group_add_obj(grp, mode);
        for (uint32_t i = 0U; i < rows; i++)
        {
            lv_group_add_obj(grp, lv_obj_get_child(s_mus_list, (int32_t)i));
        }
        lv_group_add_obj(grp, back);
        lv_group_focus_obj(play);
    }

    Music_Refresh(true);
    s_mus_last_tick = HAL_GetTick();
}

/* ==========================================================================
 * Internet Radio Screen (stations from SD:/system/radio.cfg, last idx in EEPROM)
 * ========================================================================== */

#define RADIO_CFG_PATH      BOARD_SD_RADIO_CFG
#define RADIO_MAX_STATIONS  16U
#define RADIO_NAME_MAX      32U
#define RADIO_URL_MAX       160U

typedef struct
{
    char name[RADIO_NAME_MAX];
    char url[RADIO_URL_MAX];
} Radio_Station_t;

typedef enum
{
    RAD_ACT_PREV = 1,
    RAD_ACT_PLAY,
    RAD_ACT_NEXT,
    RAD_ACT_STOP,
    RAD_ACT_RELOAD,
    RAD_ACT_BACK
} Radio_Action_t;

static const Radio_Station_t s_radio_defaults[] = {
    { "Radio ROKS",           "http://online.radioroks.ua/RadioROKS"           },
    { "Radio ROKS Hard",      "http://online.radioroks.ua/RadioROKS_HardnHeavy"},
    { "Radio ROKS New Rock",  "http://online.radioroks.ua/RadioROKS_NewRock"   },
    { "Hit FM Ukraine",       "http://online.hitfm.ua/HitFM"                   },
    { "Kiss FM Ukraine",      "http://online.kissfm.ua/KissFM"                 },
    { "Kiss FM Deep",         "http://online.kissfm.ua/KissFM_Deep"            },
    { "Radio Bayraktar",      "http://online.radiobayraktar.ua/RadioBayraktar" },
    { "SomaFM Groove Salad",  "http://ice1.somafm.com/groovesalad-128-mp3"     },
    { "SomaFM Defcon",        "http://ice1.somafm.com/defcon-128-mp3"          },
    { "SomaFM Space Station", "http://ice1.somafm.com/spacestation-128-mp3"    },
    { "SomaFM Drone Zone",    "http://ice1.somafm.com/dronezone-128-mp3"       },
    { "SomaFM Vaporwaves",    "http://ice1.somafm.com/vaporwaves-128-mp3"      },
};

CCMRAM_BUF static Radio_Station_t s_radio_list[RADIO_MAX_STATIONS];
static uint8_t  s_radio_count     = 0U;
static uint8_t  s_radio_sel       = 0U;
static bool     s_radio_loaded    = false;
static uint32_t s_rad_last_tick   = 0U;

static void Radio_TrimSpaces(char *s)
{
    size_t len = strlen(s);
    while (len > 0U && (s[len - 1U] == ' ' || s[len - 1U] == '\t' || s[len - 1U] == '\r' || s[len - 1U] == '\n'))
    {
        s[--len] = '\0';
    }
    char *p = s;
    while (*p == ' ' || *p == '\t')
    {
        p++;
    }
    if (p != s)
    {
        memmove(s, p, strlen(p) + 1U);
    }
}

static void Radio_WriteDefaultConfig(void)
{
    if (!SDCard_IsMounted())
    {
        return;
    }
    (void)f_mkdir("system");
    if (f_open(&g_ui_fil, RADIO_CFG_PATH, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK)
    {
        return;
    }
    static const char hdr[] = "# Internet Radio stations: Name | http://stream-url\r\n";
    UINT bw = 0U;
    (void)f_write(&g_ui_fil, hdr, (UINT)(sizeof(hdr) - 1U), &bw);
    char line[220];
    for (uint32_t i = 0U; i < sizeof(s_radio_defaults) / sizeof(s_radio_defaults[0]); i++)
    {
        int n = snprintf(line, sizeof(line), "%s | %s\r\n", s_radio_defaults[i].name, s_radio_defaults[i].url);
        if (n > 0)
        {
            (void)f_write(&g_ui_fil, line, (UINT)n, &bw);
        }
    }
    (void)f_close(&g_ui_fil);
}

static void Radio_LoadStations(bool force_reload)
{
    if (s_radio_loaded && !force_reload)
    {
        return;
    }
    s_radio_count = 0U;

    if (SDCard_IsMounted())
    {
        if (f_stat(RADIO_CFG_PATH, &g_ui_fno) != FR_OK)
        {
            Radio_WriteDefaultConfig();
        }
        if (f_open(&g_ui_fil, RADIO_CFG_PATH, FA_READ) == FR_OK)
        {
            char line[220];
            while (s_radio_count < RADIO_MAX_STATIONS && f_gets(line, (int)sizeof(line), &g_ui_fil) != NULL)
            {
                Radio_TrimSpaces(line);
                if (line[0] == '\0' || line[0] == '#')
                {
                    continue;
                }
                char *sep = strchr(line, '|');
                if (sep == NULL)
                {
                    continue;
                }
                *sep = '\0';
                char *name = line;
                char *url  = sep + 1;
                Radio_TrimSpaces(name);
                Radio_TrimSpaces(url);
                if (name[0] != '\0' && strncmp(url, "http://", 7) == 0)
                {
                    snprintf(s_radio_list[s_radio_count].name, RADIO_NAME_MAX, "%.31s", name);
                    snprintf(s_radio_list[s_radio_count].url, RADIO_URL_MAX, "%.159s", url);
                    s_radio_count++;
                }
            }
            (void)f_close(&g_ui_fil);
        }
    }

    if (s_radio_count == 0U)
    {
        uint32_t def_n = sizeof(s_radio_defaults) / sizeof(s_radio_defaults[0]);
        if (def_n > RADIO_MAX_STATIONS) def_n = RADIO_MAX_STATIONS;
        for (uint32_t i = 0U; i < def_n; i++)
        {
            s_radio_list[i] = s_radio_defaults[i];
        }
        s_radio_count = (uint8_t)def_n;
    }

    uint8_t saved = AudioSvc_GetRadioIdx();
    s_radio_sel   = (saved < s_radio_count) ? saved : 0U;
    s_radio_loaded = true;
}

static void Radio_PlaySelected(uint8_t idx)
{
    if (idx >= s_radio_count)
    {
        return;
    }
    s_radio_sel = idx;
    AudioSvc_SetRadioIdx(idx);
    if (!AudioPlayer_RadioStart(s_radio_list[idx].name, s_radio_list[idx].url))
    {
        Beeper_ErrorAlert();
    }
}

static void radio_key_cb(lv_event_t * e)
{
    if (lv_event_get_code(e) == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        g_ui_home_active_col = 2U;
        g_ui_pending_screen  = (int8_t)UI_SCREEN_HOME;
    }
}

static void radio_list_cb(lv_event_t * e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED)
    {
        uint8_t idx = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
        Beeper_Click();
        Radio_PlaySelected(idx);
    }
}

static void radio_btn_cb(lv_event_t * e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED)
    {
        return;
    }
    Radio_Action_t act = (Radio_Action_t)(uintptr_t)lv_event_get_user_data(e);
    switch (act)
    {
        case RAD_ACT_PREV:
            if (s_radio_count > 0U)
            {
                Radio_PlaySelected((s_radio_sel == 0U) ? (uint8_t)(s_radio_count - 1U) : (uint8_t)(s_radio_sel - 1U));
            }
            break;
        case RAD_ACT_NEXT:
            if (s_radio_count > 0U)
            {
                Radio_PlaySelected((uint8_t)((s_radio_sel + 1U) % s_radio_count));
            }
            break;
        case RAD_ACT_PLAY:
            Radio_PlaySelected(s_radio_sel);
            break;
        case RAD_ACT_STOP:
            AudioPlayer_RadioStop();
            break;
        case RAD_ACT_RELOAD:
            Beeper_Click();
            Radio_LoadStations(true);
            g_ui_pending_screen = (int8_t)UI_SCREEN_RADIO;
            break;
        case RAD_ACT_BACK:
            Beeper_Click();
            g_ui_home_active_col = 2U;
            g_ui_pending_screen  = (int8_t)UI_SCREEN_HOME;
            break;
        default:
            break;
    }
}

static lv_obj_t *Radio_CreateBtn(int16_t x, int16_t y, int16_t w, int16_t h, const char *txt, Radio_Action_t act,
                                 uint32_t bg)
{
    lv_obj_t *btn = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg), 0);
    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, txt);
    lv_obj_center(lbl);
    lv_obj_add_event_cb(btn, radio_btn_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)act);
    lv_obj_add_event_cb(btn, radio_key_cb, LV_EVENT_KEY, NULL);
    return btn;
}

static void Radio_Refresh(void)
{
    if (s_rad_lbl_title == NULL)
    {
        return;
    }
    CCMRAM_BUF static AudioPlayer_Status_t st;
    AudioPlayer_GetStatus(&st);

    if (s_rad_list != NULL)
    {
        uint32_t cnt = lv_obj_get_child_cnt(s_rad_list);
        for (uint32_t i = 0U; i < cnt; i++)
        {
            lv_obj_t *b = lv_obj_get_child(s_rad_list, (int32_t)i);
            if (i == s_radio_sel)
            {
                lv_obj_add_state(b, LV_STATE_CHECKED);
            }
            else
            {
                lv_obj_clear_state(b, LV_STATE_CHECKED);
            }
        }
    }

    if (st.is_radio && st.state != AUDIO_STATE_IDLE)
    {
        uint32_t pct = AudioPlayer_GetRadioBufferPct();
        lv_label_set_text(s_rad_lbl_title, st.title);
        if (st.kbps > 0U)
        {
            lv_label_set_text_fmt(s_rad_lbl_info, "%s %lu kbps  %lu Hz %s", st.format, (unsigned long)st.kbps,
                                  (unsigned long)st.sample_rate, st.stereo ? "stereo" : "mono");
        }
        else
        {
            lv_label_set_text(s_rad_lbl_info, AudioPlayer_GetRadioInfo());
        }
        lv_bar_set_value(s_rad_bar, (int32_t)((pct > 100U) ? 100U : pct), LV_ANIM_OFF);
        lv_label_set_text_fmt(s_rad_lbl_time, "%02lu:%02lu  %lu%%", (unsigned long)(st.decode_sec / 60U),
                              (unsigned long)(st.decode_sec % 60U), (unsigned long)pct);
    }
    else
    {
        const char *name = (s_radio_sel < s_radio_count) ? s_radio_list[s_radio_sel].name : "No stations";
        lv_label_set_text(s_rad_lbl_title, name);
        if (!VS1053_IsPresent())
        {
            lv_label_set_text(s_rad_lbl_info, "VS1053 not detected");
        }
        else if (!ESPCompanion_IsWifiConnected())
        {
            lv_label_set_text(s_rad_lbl_info, "Wi-Fi offline (check ESP32)");
        }
        else if (AudioPlayer_GetRadioNetState() == AUDIO_RADIO_ERROR)
        {
            lv_label_set_text(s_rad_lbl_info, AudioPlayer_GetRadioInfo());
        }
        else
        {
            lv_label_set_text(s_rad_lbl_info, "Stopped - tap a station or Play");
        }
        lv_bar_set_value(s_rad_bar, 0, LV_ANIM_OFF);
        lv_label_set_text(s_rad_lbl_time, "IDLE");
    }
}

void UI_Media_RadioUpdate(void)
{
    if (g_ui_current_screen != UI_SCREEN_RADIO || s_rad_lbl_title == NULL || (HAL_GetTick() - s_rad_last_tick) < 500U)
    {
        return;
    }
    s_rad_last_tick = HAL_GetTick();
    Radio_Refresh();
}

void UI_Media_BuildRadioScreen(void)
{
    uint32_t accent = g_ui_themes[g_ui_theme_id % UI_THEME_COUNT].title_col;
    Radio_LoadStations(false);

    lv_obj_t *back   = Radio_CreateBtn(6,   4, 60, 26, LV_SYMBOL_LEFT " Back", RAD_ACT_BACK, 0x37474F);
    lv_obj_t *reload = Radio_CreateBtn(254, 4, 60, 26, LV_SYMBOL_REFRESH, RAD_ACT_RELOAD, 0x0277BD);

    lv_obj_t *lbl_cfg = lv_label_create(g_ui_workspace);
    lv_obj_set_style_text_color(lbl_cfg, lv_color_hex(0x90A4AE), 0);
    lv_obj_set_pos(lbl_cfg, 72, 9);
    lv_obj_set_width(lbl_cfg, 178);
    lv_label_set_long_mode(lbl_cfg, LV_LABEL_LONG_DOT);
    lv_label_set_text(lbl_cfg, LV_SYMBOL_WIFI " /system/radio.cfg");

    /* Now-playing card */
    lv_obj_t *card = lv_obj_create(g_ui_workspace);
    lv_obj_set_size(card, 308, 62);
    lv_obj_set_pos(card, 6, 34);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x101826), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(accent), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_pad_all(card, 4, 0);

    s_rad_lbl_title = lv_label_create(card);
    lv_obj_set_style_text_color(s_rad_lbl_title, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_width(s_rad_lbl_title, 296);
    lv_obj_set_pos(s_rad_lbl_title, 0, 0);
    lv_label_set_long_mode(s_rad_lbl_title, LV_LABEL_LONG_SCROLL_CIRCULAR);

    s_rad_lbl_info = lv_label_create(card);
    lv_obj_set_style_text_color(s_rad_lbl_info, lv_color_hex(0x90A4AE), 0);
    lv_obj_set_width(s_rad_lbl_info, 296);
    lv_obj_set_pos(s_rad_lbl_info, 0, 18);
    lv_label_set_long_mode(s_rad_lbl_info, LV_LABEL_LONG_DOT);

    s_rad_bar = lv_bar_create(card);
    lv_obj_set_size(s_rad_bar, 180, 8);
    lv_obj_set_pos(s_rad_bar, 0, 42);
    lv_bar_set_range(s_rad_bar, 0, 100);
    lv_obj_set_style_bg_color(s_rad_bar, lv_color_hex(0x00FF66), LV_PART_INDICATOR);

    s_rad_lbl_time = lv_label_create(card);
    lv_obj_set_style_text_color(s_rad_lbl_time, lv_color_hex(0x00FF66), 0);
    lv_obj_set_width(s_rad_lbl_time, 112);
    lv_obj_set_style_text_align(s_rad_lbl_time, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(s_rad_lbl_time, 184, 37);

    /* Station list */
    s_rad_list = lv_list_create(g_ui_workspace);
    lv_obj_set_size(s_rad_list, 308, 78);
    lv_obj_set_pos(s_rad_list, 6, 100);
    lv_obj_set_style_pad_all(s_rad_list, 2, 0);
    for (uint8_t i = 0U; i < s_radio_count; i++)
    {
        lv_obj_t *b = lv_list_add_btn(s_rad_list, LV_SYMBOL_WIFI, s_radio_list[i].name);
        lv_obj_set_style_pad_ver(b, 4, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x00695C), LV_STATE_CHECKED);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_CHECKED);
        lv_obj_add_event_cb(b, radio_list_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        lv_obj_add_event_cb(b, radio_key_cb, LV_EVENT_KEY, NULL);
    }

    /* Controls */
    lv_obj_t *prev = Radio_CreateBtn(6,   182, 72, 30, LV_SYMBOL_PREV, RAD_ACT_PREV, 0x455A64);
    lv_obj_t *play = Radio_CreateBtn(84,  182, 72, 30, LV_SYMBOL_PLAY, RAD_ACT_PLAY, 0x00A859);
    lv_obj_t *next = Radio_CreateBtn(162, 182, 72, 30, LV_SYMBOL_NEXT, RAD_ACT_NEXT, 0x455A64);
    lv_obj_t *stop = Radio_CreateBtn(240, 182, 74, 30, LV_SYMBOL_STOP, RAD_ACT_STOP, 0x8E2424);

    lv_group_t *grp = lv_group_get_default();
    if (grp != NULL)
    {
        lv_group_add_obj(grp, prev);
        lv_group_add_obj(grp, play);
        lv_group_add_obj(grp, next);
        lv_group_add_obj(grp, stop);
        for (uint8_t i = 0U; i < s_radio_count; i++)
        {
            lv_group_add_obj(grp, lv_obj_get_child(s_rad_list, (int32_t)i));
        }
        lv_group_add_obj(grp, reload);
        lv_group_add_obj(grp, back);
        lv_group_focus_obj(play);
    }

    Radio_Refresh();
    s_rad_last_tick = HAL_GetTick();
}

/* ==========================================================================
 * Live 16-Band Audio Spectrum Visualizer & Stereo VU Meter
 * ========================================================================== */

typedef enum {
    VIS_ACT_PREV = 1,
    VIS_ACT_PLAY,
    VIS_ACT_NEXT,
    VIS_ACT_STOP,
    VIS_ACT_BACK
} Vis_Action_t;

#define VIS_PANEL_H  118
#define VIS_BAR_BASE 96
#define VIS_BAR_MAXH 86

static const uint32_t s_vis_bar_colors[AUDIO_VIS_BANDS] = {
    0x00E5FFU, 0x00E5D4U, 0x00F2AAU, 0x00FF66U,
    0x44FF44U, 0x88FF22U, 0xCCFF00U, 0xFFD600U,
    0xFFAE00U, 0xFF8800U, 0xFF6622U, 0xFF4466U,
    0xFF40AAU, 0xFF40FFU, 0xCC66FFU, 0x9988FFU
};

static void vis_panel_draw_cb(lv_event_t *e)
{
    lv_obj_t      *obj = lv_event_get_target(e);
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    if (ctx == NULL)
    {
        return;
    }

    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);
    int16_t ox = coords.x1;
    int16_t oy = coords.y1;

    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.radius       = 0;
    dsc.border_width = 0;
    dsc.bg_opa       = LV_OPA_COVER;

    /* 16 spectrum bars + 2 px peak-hold caps (single flat-rect pass, zero child objects) */
    for (uint32_t i = 0U; i < AUDIO_VIS_BANDS; i++)
    {
        int16_t bx = (int16_t)(ox + 9 + (int16_t)(i * 18U));
        int16_t h  = (int16_t)(((uint32_t)s_vis_band_val[i] * VIS_BAR_MAXH) / 100U);
        if (h < 2) h = 2;

        lv_area_t bar_a;
        bar_a.x1    = bx;
        bar_a.x2    = (int16_t)(bx + 13);
        bar_a.y2    = (int16_t)(oy + VIS_BAR_BASE);
        bar_a.y1    = (int16_t)(bar_a.y2 - h + 1);
        dsc.bg_color = lv_color_hex(s_vis_bar_colors[i]);
        lv_draw_rect(ctx, &dsc, &bar_a);

        int16_t ph = (int16_t)(((uint32_t)s_vis_peak_val[i] * VIS_BAR_MAXH) / 100U);
        if (ph < 2) ph = 2;
        lv_area_t pk_a;
        pk_a.x1     = bx;
        pk_a.x2     = (int16_t)(bx + 13);
        pk_a.y2     = (int16_t)(oy + VIS_BAR_BASE - ph - 1);
        pk_a.y1     = (int16_t)(pk_a.y2 - 1);
        dsc.bg_color = lv_color_hex(0xFFFFFFU);
        lv_draw_rect(ctx, &dsc, &pk_a);
    }

    /* Stereo L / R VU tracks + fills inside the same draw pass */
    int16_t vu_y1 = (int16_t)(oy + VIS_BAR_BASE + 8);
    int16_t vu_y2 = (int16_t)(vu_y1 + 7);
    lv_area_t bg_l = { (int16_t)(ox + 10), vu_y1, (int16_t)(ox + 145), vu_y2 };
    lv_area_t bg_r = { (int16_t)(ox + 158), vu_y1, (int16_t)(ox + 293), vu_y2 };
    dsc.bg_color = lv_color_hex(0x1E293BU);
    lv_draw_rect(ctx, &dsc, &bg_l);
    lv_draw_rect(ctx, &dsc, &bg_r);

    if (s_vis_vu_l_val > 0U)
    {
        int16_t wl = (int16_t)(((uint32_t)s_vis_vu_l_val * 136U) / 100U);
        if (wl > 0)
        {
            lv_area_t fl = { (int16_t)(ox + 10), vu_y1, (int16_t)(ox + 9 + wl), vu_y2 };
            dsc.bg_color = lv_color_hex(0x00FF66U);
            lv_draw_rect(ctx, &dsc, &fl);
        }
    }
    if (s_vis_vu_r_val > 0U)
    {
        int16_t wr = (int16_t)(((uint32_t)s_vis_vu_r_val * 136U) / 100U);
        if (wr > 0)
        {
            lv_area_t fr = { (int16_t)(ox + 158), vu_y1, (int16_t)(ox + 157 + wr), vu_y2 };
            dsc.bg_color = lv_color_hex(0x00E5FFU);
            lv_draw_rect(ctx, &dsc, &fr);
        }
    }
}

static void vis_key_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC)
    {
        Beeper_Click();
        g_ui_home_active_col = 2U;
        g_ui_pending_screen  = (int8_t)UI_SCREEN_HOME;
    }
}

static void vis_btn_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED)
    {
        return;
    }
    Vis_Action_t act = (Vis_Action_t)(uintptr_t)lv_event_get_user_data(e);
    switch (act)
    {
        case VIS_ACT_PREV:
            AudioPlayer_Prev();
            break;
        case VIS_ACT_PLAY:
            if (AudioPlayer_GetState() == AUDIO_STATE_IDLE)
            {
                if (!AudioPlayer_Play("Music"))
                {
                    /* Start first track in SD:/Music via Media_PlayFirstInDir fallback */
                    g_ui_pending_screen = (int8_t)UI_SCREEN_MUSIC;
                }
            }
            else
            {
                AudioPlayer_TogglePause();
            }
            break;
        case VIS_ACT_NEXT:
            AudioPlayer_Next();
            break;
        case VIS_ACT_STOP:
            if (AudioPlayer_IsRadioActive())
            {
                AudioPlayer_RadioStop();
            }
            else
            {
                AudioPlayer_Stop();
            }
            break;
        case VIS_ACT_BACK:
            Beeper_Click();
            g_ui_home_active_col = 2U;
            g_ui_pending_screen  = (int8_t)UI_SCREEN_HOME;
            return;
        default:
            break;
    }
    s_vis_last_meta = 0U;
}

static lv_obj_t *vis_create_btn(int16_t x, int16_t y, int16_t w, const char *txt, Vis_Action_t act, uint32_t bg)
{
    lv_obj_t *btn = lv_btn_create(g_ui_workspace);
    lv_obj_set_size(btn, w, 30);
    lv_obj_set_pos(btn, x, y);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg), 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(0xFFFFFF), LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(btn, 2, LV_STATE_FOCUSED);
    lv_obj_set_style_pad_all(btn, 0, 0);
    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, txt);
    lv_obj_center(lbl);
    lv_obj_add_event_cb(btn, vis_btn_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)act);
    lv_obj_add_event_cb(btn, vis_key_cb, LV_EVENT_KEY, NULL);
    return btn;
}

static void vis_refresh_meta(void)
{
    if (s_vis_lbl_title == NULL || s_vis_lbl_info == NULL)
    {
        return;
    }
    CCMRAM_BUF static AudioPlayer_Status_t st;
    AudioPlayer_GetStatus(&st);

    if (st.state == AUDIO_STATE_IDLE)
    {
        lv_label_set_text(s_vis_lbl_title, VS1053_IsPresent() ? "Idle - open Music or Radio" : "VS1053 not detected");
        lv_label_set_text_fmt(s_vis_lbl_info, "Vol %u%% | Bass +%d dB",
                              (unsigned int)AudioSvc_GetVolume(), (int)AudioSvc_GetBass());
        if (s_vis_lbl_play != NULL) lv_label_set_text(s_vis_lbl_play, LV_SYMBOL_AUDIO);
    }
    else
    {
        char title[40];
        UI_Ellipsize(title, sizeof(title), st.title, 28U);
        lv_label_set_text_fmt(s_vis_lbl_title, "%s %s", st.is_radio ? "[RAD]" : "[MUS]", title);
        if (st.is_radio)
        {
            lv_label_set_text_fmt(s_vis_lbl_info, "Radio %lu kbps | Buf %lu%% | %02lu:%02lu",
                                  (unsigned long)st.kbps,
                                  (unsigned long)AudioPlayer_GetRadioBufferPct(),
                                  (unsigned long)(st.decode_sec / 60U),
                                  (unsigned long)(st.decode_sec % 60U));
        }
        else
        {
            lv_label_set_text_fmt(s_vis_lbl_info, "%s %lu.%lu kHz %lu kbps %s | %02lu:%02lu",
                                  (st.format != NULL) ? st.format : "AUD",
                                  (unsigned long)(st.sample_rate / 1000U),
                                  (unsigned long)((st.sample_rate % 1000U) / 100U),
                                  (unsigned long)st.kbps,
                                  st.stereo ? "ST" : "MO",
                                  (unsigned long)(st.decode_sec / 60U),
                                  (unsigned long)(st.decode_sec % 60U));
        }
        if (s_vis_lbl_play != NULL)
        {
            lv_label_set_text(s_vis_lbl_play, (st.state == AUDIO_STATE_PLAYING) ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
        }
    }
}

void UI_Media_VisualizerUpdate(void)
{
    if (g_ui_current_screen != UI_SCREEN_VISUALIZER || s_vis_panel == NULL)
    {
        return;
    }
    uint32_t now      = HAL_GetTick();
    bool     is_radio = AudioPlayer_IsRadioActive();
    uint32_t interval = is_radio ? 140U : 100U;
    if ((now - s_vis_last_draw) < interval)
    {
        return;
    }
    s_vis_last_draw = now;

    /* Protect Internet Radio stream: skip redraw if buffer is low so USART6 drains immediately */
    if (is_radio && AudioPlayer_GetRadioBufferPct() < 40U)
    {
        return;
    }

    uint8_t bands[AUDIO_VIS_BANDS];
    uint8_t vu_l = 0U;
    uint8_t vu_r = 0U;
    AudioPlayer_GetVisualizer(bands, &vu_l, &vu_r);

    if (AudioSvc_IsMuted() || AudioSvc_GetVolume() == 0U)
    {
        memset(bands, 0, sizeof(bands));
        vu_l = 0U;
        vu_r = 0U;
    }

    bool changed = false;
    for (uint32_t i = 0U; i < AUDIO_VIS_BANDS; i++)
    {
        uint8_t v = (uint8_t)((bands[i] / 3U) * 3U);
        if (v != s_vis_band_val[i])
        {
            s_vis_band_val[i] = v;
            changed           = true;
        }

        uint8_t pk = s_vis_peak_val[i];
        if (v >= pk)
        {
            pk = v;
        }
        else if (pk > 4U)
        {
            pk = (uint8_t)(pk - 4U);
        }
        else
        {
            pk = 0U;
        }
        if (pk != s_vis_peak_val[i])
        {
            s_vis_peak_val[i] = pk;
            changed           = true;
        }
    }

    if (vu_l != s_vis_vu_l_val || vu_r != s_vis_vu_r_val)
    {
        s_vis_vu_l_val = vu_l;
        s_vis_vu_r_val = vu_r;
        changed        = true;
    }

    if (changed)
    {
        lv_obj_invalidate(s_vis_panel);
    }

    if ((now - s_vis_last_meta) >= 1000U)
    {
        s_vis_last_meta = now;
        vis_refresh_meta();
    }
}

void UI_Media_BuildVisualizerScreen(void)
{
    uint32_t accent = g_ui_themes[g_ui_theme_id % UI_THEME_COUNT].title_col;
    memset(s_vis_band_val, 0, sizeof(s_vis_band_val));
    memset(s_vis_peak_val, 0, sizeof(s_vis_peak_val));
    s_vis_vu_l_val = 0U;
    s_vis_vu_r_val = 0U;

    /* Header strip */
    s_vis_lbl_title = lv_label_create(g_ui_workspace);
    lv_obj_set_pos(s_vis_lbl_title, 8, 4);
    lv_obj_set_width(s_vis_lbl_title, 304);
    lv_label_set_long_mode(s_vis_lbl_title, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_color(s_vis_lbl_title, lv_color_hex(0xFFFFFF), 0);

    s_vis_lbl_info = lv_label_create(g_ui_workspace);
    lv_obj_set_pos(s_vis_lbl_info, 8, 22);
    lv_obj_set_width(s_vis_lbl_info, 304);
    lv_obj_set_style_text_color(s_vis_lbl_info, lv_color_hex(accent), 0);

    /* Single-pass custom-drawn 16-Band Spectrum + Stereo VU Panel (zero child objects) */
    s_vis_panel = lv_obj_create(g_ui_workspace);
    lv_obj_set_pos(s_vis_panel, 8, 44);
    lv_obj_set_size(s_vis_panel, 304, VIS_PANEL_H);
    lv_obj_clear_flag(s_vis_panel, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(s_vis_panel, 0, 0);
    lv_obj_set_style_bg_color(s_vis_panel, lv_color_hex(0x0A0F1A), 0);
    lv_obj_set_style_border_color(s_vis_panel, lv_color_hex(0x2E3B55), 0);
    lv_obj_set_style_border_width(s_vis_panel, 1, 0);
    lv_obj_set_style_pad_all(s_vis_panel, 0, 0);
    lv_obj_add_event_cb(s_vis_panel, vis_panel_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    /* Bottom transport bar */
    lv_obj_t *b_prev = vis_create_btn(8,   176, 56, LV_SYMBOL_PREV, VIS_ACT_PREV, 0x455A64);
    lv_obj_t *b_play = vis_create_btn(68,  176, 62, LV_SYMBOL_PLAY, VIS_ACT_PLAY, 0x00695C);
    s_vis_lbl_play   = lv_obj_get_child(b_play, 0);
    lv_obj_t *b_next = vis_create_btn(134, 176, 56, LV_SYMBOL_NEXT, VIS_ACT_NEXT, 0x455A64);
    lv_obj_t *b_stop = vis_create_btn(194, 176, 56, LV_SYMBOL_STOP, VIS_ACT_STOP, 0x8E2424);
    lv_obj_t *b_back = vis_create_btn(254, 176, 58, LV_SYMBOL_LEFT, VIS_ACT_BACK, 0x37474F);

    lv_group_t *grp = lv_group_get_default();
    if (grp != NULL)
    {
        lv_group_add_obj(grp, b_play);
        lv_group_add_obj(grp, b_prev);
        lv_group_add_obj(grp, b_next);
        lv_group_add_obj(grp, b_stop);
        lv_group_add_obj(grp, b_back);
        lv_group_focus_obj(b_play);
    }

    s_vis_last_draw = 0U;
    s_vis_last_meta = 0U;
    vis_refresh_meta();
    UI_Media_VisualizerUpdate();
}
