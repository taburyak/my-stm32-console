#include "usb_host_manager.h"
#include "status_led.h"
#include "beeper.h"
#include "app_loader.h"
#include "uart_loader.h"
#include <stdio.h>
#include <string.h>

#define KBD_QUEUE_SIZE 16

static volatile bool is_kbd_ready     = false;
static volatile bool is_mouse_ready   = false;
static volatile bool is_gamepad_ready = false;

/* Global debug info for Watch window & LCD HUD */
volatile USB_DebugInfo_t g_usb_dbg = {0};

/* Keyboard Queue (LVGL UI navigation) */
static USB_KeyboardEvent_t kbd_queue[KBD_QUEUE_SIZE];
static volatile uint8_t kbd_head = 0;
static volatile uint8_t kbd_tail = 0;

/* App Keyboard Event Queue (raw press + release events for SDK apps) */
static USB_KeyboardEvent_t app_kbd_queue[KBD_QUEUE_SIZE];
static volatile uint8_t app_kbd_head = 0;
static volatile uint8_t app_kbd_tail = 0;

/* Previous keyboard report for key-press edge detection */
static hid_keyboard_report_t prev_kbd_report = {0};

/* Current Mouse State */
static USB_MouseEvent_t current_mouse_state = {
    .x = 160, .y = 120,
    .delta_x = 0, .delta_y = 0,
    .btn_left = false, .btn_right = false, .btn_middle = false
};

/* Current Gamepad State */
static USB_GamepadState_t current_gamepad_state = {0};

/* Virtual Web Gamepad State (from ESP32 Web Studio over USART6) */
static volatile uint16_t s_vpad_mask       = 0U;
static volatile uint16_t s_vpad_latch_mask = 0U;
static volatile int8_t   s_vpad_lx         = 0;
static volatile int8_t   s_vpad_ly         = 0;
static volatile uint32_t s_vpad_last_tick  = 0U;
static volatile uint32_t s_vpad_exit_tick  = 0U;

/* Lookup table: HID Scancode to ASCII [unshifted, shifted] */
static uint8_t const keycode2ascii[128][2] = { HID_KEYCODE_TO_ASCII };

/* Role of each mounted HID interface, decided from its protocol and report descriptor */
typedef enum
{
    HID_ITF_KIND_NONE = 0,
    HID_ITF_KIND_KEYBOARD,
    HID_ITF_KIND_MOUSE,
    HID_ITF_KIND_GAMEPAD,
    HID_ITF_KIND_MEDIA      /* Consumer Control only (multimedia keys of a keyboard) */
} HidItfKind_t;

#define MEDIA_RID_NONE    0xFFFFU
#define MEDIA_QUEUE_SIZE  8U

static HidItfKind_t      s_itf_kind[CFG_TUH_HID];
static uint16_t          s_media_rid[CFG_TUH_HID];  /* Consumer report ID (0 = no IDs), MEDIA_RID_NONE */
static volatile uint16_t s_media_held = 0U;
static volatile uint16_t s_media_queue[MEDIA_QUEUE_SIZE];
static volatile uint8_t  s_media_head = 0U;
static volatile uint8_t  s_media_tail = 0U;

static void enqueue_app_key(uint8_t scancode, uint8_t ascii, bool is_pressed, uint8_t modifiers)
{
    if (!AppLoader_IsRunning())
    {
        return;
    }

    uint8_t next_head = (app_kbd_head + 1U) % KBD_QUEUE_SIZE;
    if (next_head != app_kbd_tail)
    {
        app_kbd_queue[app_kbd_head].scancode   = scancode;
        app_kbd_queue[app_kbd_head].ascii      = ascii;
        app_kbd_queue[app_kbd_head].is_pressed = is_pressed;
        app_kbd_queue[app_kbd_head].modifiers  = modifiers;
        app_kbd_head = next_head;
    }
}

static void enqueue_key(uint8_t scancode, uint8_t ascii, bool is_pressed)
{
    /* Do not enqueue LVGL navigation keys while a native Sandbox app owns the screen */
    if (AppLoader_IsRunning())
    {
        return;
    }

    uint8_t next_head = (kbd_head + 1U) % KBD_QUEUE_SIZE;
    if (next_head != kbd_tail)
    {
        kbd_queue[kbd_head].scancode   = scancode;
        kbd_queue[kbd_head].ascii      = ascii;
        kbd_queue[kbd_head].is_pressed = is_pressed;
        kbd_queue[kbd_head].modifiers  = 0U;
        kbd_head = next_head;
    }
}

void USBHostManager_FlushInputQueues(void)
{
    kbd_head = 0;
    kbd_tail = 0;
    app_kbd_head = 0;
    app_kbd_tail = 0;
    s_vpad_mask       = 0U;
    s_vpad_latch_mask = 0U;
    s_vpad_lx         = 0;
    s_vpad_ly         = 0;
    s_vpad_exit_tick  = 0U;
    memset(&prev_kbd_report, 0, sizeof(prev_kbd_report));
}

void USBHostManager_Init(void)
{
    is_kbd_ready     = false;
    is_mouse_ready   = false;
    is_gamepad_ready = false;

    kbd_head = 0;
    kbd_tail = 0;
    memset(&prev_kbd_report, 0, sizeof(prev_kbd_report));

    current_mouse_state.x          = 160;
    current_mouse_state.y          = 120;
    current_mouse_state.delta_x    = 0;
    current_mouse_state.delta_y    = 0;
    current_mouse_state.btn_left   = false;
    current_mouse_state.btn_right  = false;
    current_mouse_state.btn_middle = false;

    memset(&current_gamepad_state, 0, sizeof(current_gamepad_state));
    current_gamepad_state.hat = 0x0F;

    g_usb_dbg.last_host_id      = 0U;
    g_usb_dbg.detected_dev_type = USB_DEV_TYPE_NONE;
    g_usb_dbg.hid_state         = 0U;
    g_usb_dbg.mouse_x           = 160;
    g_usb_dbg.mouse_y           = 120;

    /* Reset OTG_FS core so a warm/SWD reset never inherits stale host-channel state */
    __HAL_RCC_USB_OTG_FS_FORCE_RESET();
    HAL_Delay(5);
    __HAL_RCC_USB_OTG_FS_RELEASE_RESET();

    /* STM32F407 OTG_FS Host hardware transceiver setup:
     * Enable internal FS transceiver power (PWRDWN) and bypass VBUS sensing
     * (NOVBUSSENS) since PA9 VBUS is not routed on this board. */
    USB_OTG_FS->GCCFG |= USB_OTG_GCCFG_PWRDWN | USB_OTG_GCCFG_NOVBUSSENS;
    USB_OTG_FS->GCCFG &= ~(USB_OTG_GCCFG_VBUSBSEN | USB_OTG_GCCFG_VBUSASEN);

    /* Initialize TinyUSB Host stack on Root Hub Port 0 */
    tusb_rhport_init_t host_init = {
        .role  = TUSB_ROLE_HOST,
        .speed = TUSB_SPEED_FULL
    };
    tusb_init(0, &host_init);
}

void USBHostManager_TaskPoll(void)
{
    /* Non-blocking TinyUSB Host task dispatcher (called every 5ms from InputAudioTask) */
    tuh_task_ext(0, false);
}

bool USBHostManager_IsKeyboardReady(void)
{
    return is_kbd_ready;
}

bool USBHostManager_IsMouseReady(void)
{
    return is_mouse_ready;
}

bool USBHostManager_IsGamepadReady(void)
{
    return is_gamepad_ready;
}

bool USBHostManager_GetKey(char *ch)
{
    USB_KeyboardEvent_t event;
    while (USBHostManager_GetKeyEvent(&event))
    {
        if (event.is_pressed && event.ascii != 0)
        {
            if (ch) *ch = (char)event.ascii;
            return true;
        }
    }
    return false;
}

bool USBHostManager_GetKeyEvent(USB_KeyboardEvent_t *event)
{
    if (kbd_tail == kbd_head)
    {
        return false;
    }
    if (event)
    {
        *event = kbd_queue[kbd_tail];
    }
    kbd_tail = (kbd_tail + 1U) % KBD_QUEUE_SIZE;
    return true;
}

bool USBHostManager_GetAppKeyEvent(USB_KeyboardEvent_t *event)
{
    if (app_kbd_tail == app_kbd_head)
    {
        return false;
    }
    if (event)
    {
        *event = app_kbd_queue[app_kbd_tail];
    }
    app_kbd_tail = (app_kbd_tail + 1U) % KBD_QUEUE_SIZE;
    return true;
}

bool USBHostManager_GetMouseState(USB_MouseEvent_t *state)
{
    if (!is_mouse_ready || state == NULL)
    {
        return false;
    }
    *state = current_mouse_state;
    return true;
}

bool USBHostManager_GetGamepadState(USB_GamepadState_t *state)
{
    if (state == NULL)
    {
        return false;
    }

    uint16_t vmask = USBHostManager_GetVirtualGameMask();
    bool vactive = (vmask != 0U || s_vpad_lx != 0 || s_vpad_ly != 0);

    if (!is_gamepad_ready && !vactive)
    {
        return false;
    }

    if (is_gamepad_ready)
    {
        *state = current_gamepad_state;
    }
    else
    {
        memset(state, 0, sizeof(*state));
        state->hat = 0x0FU;
    }

    if (vactive)
    {
        if ((vmask & APP_KEY_LEFT) != 0U)  state->dpad_left  = true;
        if ((vmask & APP_KEY_RIGHT) != 0U) state->dpad_right = true;
        if ((vmask & APP_KEY_UP) != 0U)    state->dpad_up    = true;
        if ((vmask & APP_KEY_DOWN) != 0U)  state->dpad_down  = true;
        if ((vmask & APP_KEY_A) != 0U)     state->btn_a      = true;
        if ((vmask & APP_KEY_B) != 0U)     state->btn_x      = true;
        if ((vmask & APP_KEY_X) != 0U)     state->btn_y      = true;
        if ((vmask & APP_KEY_START) != 0U) state->btn_start  = true;
        if ((vmask & APP_KEY_EXIT) != 0U)  state->btn_b      = true;
        if (s_vpad_lx != 0)                state->left_x     = s_vpad_lx;
        if (s_vpad_ly != 0)                state->left_y     = s_vpad_ly;
    }
    return true;
}

void USBHostManager_SetVirtualPad(uint16_t mask, int8_t lx, int8_t ly)
{
    uint32_t now = HAL_GetTick();
    uint16_t prev = USBHostManager_GetVirtualGameMask();
    uint16_t pressed = (uint16_t)(mask & ~prev);

    s_vpad_mask        = mask;
    s_vpad_latch_mask |= pressed;
    s_vpad_lx          = lx;
    s_vpad_ly          = ly;
    s_vpad_last_tick   = now;

    if (AppLoader_IsRunning())
    {
        if ((mask & APP_KEY_EXIT) != 0U)
        {
            if (s_vpad_exit_tick == 0U)
            {
                s_vpad_exit_tick = now;
            }
            else if ((now - s_vpad_exit_tick) >= 500U)
            {
                /* Force-exit running app if EXIT/ESC is held >= 500 ms (matches physical KEY3 hold) */
                AppLoader_RequestExit();
                s_vpad_exit_tick = 0U;
            }
        }
        else
        {
            s_vpad_exit_tick = 0U;
        }
        return;
    }

    s_vpad_exit_tick = 0U;

    /* Enqueue LVGL navigation edges when in OS UI */
    if ((pressed & APP_KEY_UP) != 0U)                     enqueue_key(0x52, 0, true);    /* Up Arrow */
    if ((pressed & APP_KEY_DOWN) != 0U)                   enqueue_key(0x51, 0, true);    /* Down Arrow */
    if ((pressed & APP_KEY_LEFT) != 0U)                   enqueue_key(0x50, 0, true);    /* Left Arrow */
    if ((pressed & APP_KEY_RIGHT) != 0U)                  enqueue_key(0x4F, 0, true);    /* Right Arrow */
    if ((pressed & APP_KEY_A) != 0U)                      enqueue_key(0x28, '\r', true); /* Enter / Open */
    if ((pressed & (APP_KEY_B | APP_KEY_EXIT)) != 0U)     enqueue_key(0x29, 0, true);    /* Esc / Back */
    if ((pressed & APP_KEY_X) != 0U)                      enqueue_key(0x2B, 0, true);    /* Tab / Next */
}

uint16_t USBHostManager_GetVirtualGameMask(void)
{
    if (s_vpad_mask != 0U || s_vpad_lx != 0 || s_vpad_ly != 0)
    {
        if ((HAL_GetTick() - s_vpad_last_tick) > 1200U)
        {
            s_vpad_mask      = 0U;
            s_vpad_lx        = 0;
            s_vpad_ly        = 0;
            s_vpad_exit_tick = 0U;
            return 0U;
        }
    }
    return s_vpad_mask;
}

uint16_t USBHostManager_ConsumeVirtualGameMask(void)
{
    uint16_t held = USBHostManager_GetVirtualGameMask();
    __disable_irq();
    uint16_t latched = s_vpad_latch_mask;
    s_vpad_latch_mask = 0U;
    __enable_irq();
    return (uint16_t)(held | latched);
}

/* ==========================================================================
 * Report Parsers (Keyboard, 8/16-bit Mouse, STK-7024X Gamepad)
 * ========================================================================== */

static bool is_key_in_report(hid_keyboard_report_t const *report, uint8_t keycode)
{
    for (uint8_t i = 0; i < 6U; i++)
    {
        if (report->keycode[i] == keycode) return true;
    }
    return false;
}

uint32_t USBHostManager_GetKeyboardGameMask(void)
{
    if (!is_kbd_ready)
    {
        return 0U;
    }

    uint32_t mask = 0U;
    for (uint8_t i = 0; i < 6U; i++)
    {
        uint8_t kc = prev_kbd_report.keycode[i];
        if (kc == 0U) continue;

        if (kc == 0x50U || kc == 0x04U) mask |= APP_KEY_LEFT;  /* Left Arrow  or 'A' */
        if (kc == 0x4FU || kc == 0x07U) mask |= APP_KEY_RIGHT; /* Right Arrow or 'D' */
        if (kc == 0x52U || kc == 0x1AU) mask |= APP_KEY_UP;    /* Up Arrow    or 'W' */
        if (kc == 0x51U || kc == 0x16U) mask |= APP_KEY_DOWN;  /* Down Arrow  or 'S' */
        if (kc == 0x2CU || kc == 0x28U) mask |= APP_KEY_A;     /* Spacebar or Enter -> Start / Rotate */
        if (kc == 0x1BU || kc == 0x1DU) mask |= APP_KEY_B;     /* 'X' or 'Z' -> Secondary / Hard Drop */
        if (kc == 0x06U)                mask |= APP_KEY_X;     /* 'C' */
        if (kc == 0x13U)                mask |= APP_KEY_START; /* 'P' -> Pause */
        if (kc == 0x29U || kc == 0x2AU) mask |= APP_KEY_EXIT;  /* ESC -> Exit game */
    }
    return mask;
}

static void Parse_Keyboard_Report(uint8_t const *buf, uint16_t len)
{
    if (len < sizeof(hid_keyboard_report_t)) return;

    hid_keyboard_report_t const *kbd_report = (hid_keyboard_report_t const *)buf;
    bool is_shift = (kbd_report->modifier & (KEYBOARD_MODIFIER_LEFTSHIFT | KEYBOARD_MODIFIER_RIGHTSHIFT)) != 0;

    /* 1. Detect released keys (present in prev_kbd_report, absent in kbd_report) */
    for (uint8_t i = 0; i < 6U; i++)
    {
        uint8_t prev_sc = prev_kbd_report.keycode[i];
        if (prev_sc != 0U && !is_key_in_report(kbd_report, prev_sc))
        {
            uint8_t ascii = (prev_sc < 128U) ? keycode2ascii[prev_sc][is_shift ? 1 : 0] : 0U;
            enqueue_app_key(prev_sc, ascii, false, kbd_report->modifier);
        }
    }

    /* 2. Detect newly pressed keys */
    for (uint8_t i = 0; i < 6U; i++)
    {
        uint8_t scancode = kbd_report->keycode[i];
        if (scancode != 0U && !is_key_in_report(&prev_kbd_report, scancode))
        {
            uint8_t ascii = 0U;
            if (scancode < 128U)
            {
                ascii = keycode2ascii[scancode][is_shift ? 1 : 0];
            }

            g_usb_dbg.last_scancode = scancode;
            g_usb_dbg.last_ascii    = ascii;

            enqueue_key(scancode, ascii, true);
            enqueue_app_key(scancode, ascii, true, kbd_report->modifier);

            /* PrintScreen (0x46) or F12 (0x45) triggers a screenshot to SD:/screenshots/ */
            if (scancode == 0x46U || scancode == 0x45U)
            {
                Screenshot_Request();
            }
        }
    }

    prev_kbd_report = *kbd_report;
}

static void Parse_Mouse_Report(uint8_t const *buf, uint16_t len)
{
    if (len < 3U) return;

    uint8_t b0 = buf[0];
    uint8_t b1 = buf[1];
    uint8_t b2 = buf[2];
    uint8_t b3 = (len > 3U) ? buf[3] : 0U;

    int16_t dx = 0;
    int16_t dy = 0;

    /* 16-bit mouse vs 8-bit Boot mouse */
    if (len > 4U)
    {
        dx = (int8_t)b1;
        dy = (int8_t)b3;
    }
    else
    {
        dx = (int8_t)b1;
        dy = (int8_t)b2;
    }

    current_mouse_state.delta_x = (int8_t)dx;
    current_mouse_state.delta_y = (int8_t)dy;

    /* Calculate absolute coordinates on 320x240 screen */
    int16_t new_x = current_mouse_state.x + dx;
    int16_t new_y = current_mouse_state.y + dy;

    if (new_x < 0)   new_x = 0;
    if (new_x > 319) new_x = 319;
    if (new_y < 0)   new_y = 0;
    if (new_y > 239) new_y = 239;

    current_mouse_state.x = new_x;
    current_mouse_state.y = new_y;

    /* Buttons: bit0 = Left, bit1 = Right, bit2 = Middle */
    current_mouse_state.btn_left   = ((b0 & 0x01U) != 0U);
    current_mouse_state.btn_right  = ((b0 & 0x02U) != 0U);
    current_mouse_state.btn_middle = ((b0 & 0x04U) != 0U);

    /* Update diagnostic variables for HUD and Debugger */
    g_usb_dbg.mouse_x    = new_x;
    g_usb_dbg.mouse_y    = new_y;
    g_usb_dbg.mouse_dx   = (int8_t)dx;
    g_usb_dbg.mouse_dy   = (int8_t)dy;
    g_usb_dbg.mouse_btns = b0 & 0x07U;
}

static uint8_t s_stick_deadzone = 8U;

void USBHostManager_SetStickDeadzone(uint8_t deadzone)
{
    if (deadzone > 64U) deadzone = 64U;
    s_stick_deadzone = deadzone;
}

uint8_t USBHostManager_GetStickDeadzone(void)
{
    return s_stick_deadzone;
}

static int8_t Axis_U8_To_I8(uint8_t raw)
{
    int16_t centered = (int16_t)raw - 128;
    if (centered < -127) centered = -127;
    if (centered >  127) centered =  127;
    int16_t dz = (int16_t)s_stick_deadzone;
    if (centered >= -dz && centered <= dz) centered = 0;
    return (int8_t)centered;
}

static void Parse_Gamepad_Report(uint8_t const *buf, uint16_t len)
{
    if (len < 3U) return;

    uint8_t copy_len = (len <= 8U) ? (uint8_t)len : 8U;
    current_gamepad_state.raw_len = copy_len;
    for (uint8_t i = 0U; i < copy_len; i++)
    {
        current_gamepad_state.raw[i] = buf[i];
    }
    for (uint8_t i = copy_len; i < 8U; i++)
    {
        current_gamepad_state.raw[i] = 0U;
    }

    /* 1. BUTTONS: byte buf[0] (face + shoulders) and buf[1] (Select/Start/L3/R3 on STK-7024X) */
    bool btn_a      = ((buf[0] & 0x04U) != 0U); /* Button A */
    bool btn_b      = ((buf[0] & 0x02U) != 0U); /* Button B */
    bool btn_x      = ((buf[0] & 0x08U) != 0U); /* Button X */
    bool btn_y      = ((buf[0] & 0x01U) != 0U); /* Button Y */
    bool btn_l1     = ((buf[0] & 0x10U) != 0U); /* L1 / LB */
    bool btn_r1     = ((buf[0] & 0x20U) != 0U); /* R1 / RB */
    bool btn_l2     = ((buf[0] & 0x40U) != 0U); /* L2 / LT */
    bool btn_r2     = ((buf[0] & 0x80U) != 0U); /* R2 / RT */

    bool btn_select = ((buf[1] & 0x01U) != 0U); /* Select / Back */
    bool btn_start  = ((buf[1] & 0x02U) != 0U); /* Start */
    bool btn_l3     = ((buf[1] & 0x04U) != 0U); /* L3 (left stick press) */
    bool btn_r3     = ((buf[1] & 0x08U) != 0U); /* R3 (right stick press) */

    /* 2. D-PAD CROSS (Byte buf[2]) */
    uint8_t hat = buf[2] & 0x0FU; /* 0=Up, 2=Right, 4=Down, 6=Left, 0x0F=Neutral */

    /* 3. ANALOG STICKS (Bytes buf[3..6] when present: LX, LY, RX, RY centered at 0x7F/0x80) */
    int8_t lx = (len >= 5U) ? Axis_U8_To_I8(buf[3]) : 0;
    int8_t ly = (len >= 5U) ? Axis_U8_To_I8(buf[4]) : 0;
    int8_t rx = (len >= 7U) ? Axis_U8_To_I8(buf[5]) : 0;
    int8_t ry = (len >= 7U) ? Axis_U8_To_I8(buf[6]) : 0;

    bool up    = (hat == 0U || hat == 1U || hat == 7U) || (ly < -64);
    bool right = (hat == 1U || hat == 2U || hat == 3U) || (lx >  64);
    bool down  = (hat == 3U || hat == 4U || hat == 5U) || (ly >  64);
    bool left  = (hat == 5U || hat == 6U || hat == 7U) || (lx < -64);

    /* Gamepad combo: Select + R1 triggers a screenshot */
    if (btn_select && btn_r1 && !(current_gamepad_state.btn_select && current_gamepad_state.btn_r1))
    {
        Screenshot_Request();
    }

    /* Edge detection: push LVGL navigation keys on press (ignored if Sandbox app is active) */
    if (up && !current_gamepad_state.dpad_up)       enqueue_key(0x52, 0, true);    /* Up Arrow */
    if (down && !current_gamepad_state.dpad_down)   enqueue_key(0x51, 0, true);    /* Down Arrow */
    if (left && !current_gamepad_state.dpad_left)   enqueue_key(0x50, 0, true);    /* Left Arrow */
    if (right && !current_gamepad_state.dpad_right) enqueue_key(0x4F, 0, true);    /* Right Arrow */
    if (btn_a && !current_gamepad_state.btn_a)      enqueue_key(0x28, '\r', true); /* Enter (LV_KEY_ENTER) */
    if (btn_b && !current_gamepad_state.btn_b)      enqueue_key(0x29, 0, true);    /* Escape (LV_KEY_ESC) */
    if (btn_x && !current_gamepad_state.btn_x)      enqueue_key(0x2A, 0, true);    /* Backspace (LV_KEY_BACKSPACE) */
    if (btn_y && !current_gamepad_state.btn_y)      enqueue_key(0x2B, 0, true);    /* Tab (LV_KEY_TAB) */
    if (btn_l1 && !current_gamepad_state.btn_l1)    enqueue_key(0x52, 0, true);    /* Up Arrow */
    if (btn_r1 && !current_gamepad_state.btn_r1)    enqueue_key(0x4F, 0, true);    /* Right Arrow */

    /* Save current state */
    current_gamepad_state.left_x     = lx;
    current_gamepad_state.left_y     = ly;
    current_gamepad_state.right_x    = rx;
    current_gamepad_state.right_y    = ry;
    current_gamepad_state.hat        = hat;
    current_gamepad_state.buttons    = (uint16_t)buf[0] | ((uint16_t)(buf[1] & 0x0FU) << 8);
    current_gamepad_state.dpad_up    = up;
    current_gamepad_state.dpad_down  = down;
    current_gamepad_state.dpad_left  = left;
    current_gamepad_state.dpad_right = right;
    current_gamepad_state.btn_a      = btn_a;
    current_gamepad_state.btn_b      = btn_b;
    current_gamepad_state.btn_x      = btn_x;
    current_gamepad_state.btn_y      = btn_y;
    current_gamepad_state.btn_l1     = btn_l1;
    current_gamepad_state.btn_r1     = btn_r1;
    current_gamepad_state.btn_l2     = btn_l2;
    current_gamepad_state.btn_r2     = btn_r2;
    current_gamepad_state.btn_select = btn_select;
    current_gamepad_state.btn_start  = btn_start;
    current_gamepad_state.btn_l3     = btn_l3;
    current_gamepad_state.btn_r3     = btn_r3;
}

/* ==========================================================================
 * TinyUSB Host HID Callbacks
 * ========================================================================== */

/* Consumer Control (media keys) report: [report ID] + one 16-bit usage, 0 = released */
static void Parse_Media_Report(uint8_t instance, uint8_t const *report, uint16_t len)
{
    uint16_t rid = s_media_rid[instance];
    if (rid != 0U)
    {
        if (len < 1U || report[0] != (uint8_t)rid)
        {
            return; /* other collections of the interface, e.g. System Control (power / sleep) */
        }
        report++;
        len--;
    }
    uint16_t usage = (len >= 2U) ? (uint16_t)(report[0] | ((uint16_t)report[1] << 8))
                                 : ((len == 1U) ? report[0] : 0U);
    if (usage != 0U && usage != s_media_held)
    {
        uint8_t next = (uint8_t)((s_media_head + 1U) % MEDIA_QUEUE_SIZE);
        if (next != s_media_tail)
        {
            s_media_queue[s_media_head] = usage;
            s_media_head = next;
        }
    }
    s_media_held = usage;
}

bool USBHostManager_TakeMediaKey(uint16_t *usage)
{
    if (usage == NULL || s_media_tail == s_media_head)
    {
        return false;
    }
    *usage = s_media_queue[s_media_tail];
    s_media_tail = (uint8_t)((s_media_tail + 1U) % MEDIA_QUEUE_SIZE);
    return true;
}

uint16_t USBHostManager_GetMediaKeyHeld(void)
{
    return s_media_held;
}

void tuh_hid_mount_cb(uint8_t dev_addr, uint8_t instance, uint8_t const* desc_report, uint16_t desc_len)
{
    uint8_t const itf_protocol = tuh_hid_interface_protocol(dev_addr, instance);
    if (instance >= CFG_TUH_HID)
    {
        return;
    }

    /* Look at the top-level collections: a keyboard's second interface often holds only
     * Consumer Control (media keys) and System Control, which must not become a keyboard or gamepad */
    tuh_hid_report_info_t info[4];
    uint8_t n = tuh_hid_parse_report_descriptor(info, 4U, desc_report, desc_len);
    bool has_kbd = false, has_mouse = false, has_pad = false;
    s_media_rid[instance] = MEDIA_RID_NONE;
    for (uint8_t i = 0U; i < n; i++)
    {
        if (info[i].usage_page == HID_USAGE_PAGE_CONSUMER && info[i].usage == HID_USAGE_CONSUMER_CONTROL)
        {
            s_media_rid[instance] = info[i].report_id;
        }
        else if (info[i].usage_page == HID_USAGE_PAGE_DESKTOP)
        {
            has_kbd   |= (info[i].usage == HID_USAGE_DESKTOP_KEYBOARD);
            has_mouse |= (info[i].usage == HID_USAGE_DESKTOP_MOUSE);
            has_pad   |= (info[i].usage == HID_USAGE_DESKTOP_JOYSTICK) || (info[i].usage == HID_USAGE_DESKTOP_GAMEPAD);
        }
    }

    HidItfKind_t kind;
    if (s_media_rid[instance] != MEDIA_RID_NONE && !has_kbd && !has_mouse && !has_pad)
    {
        kind = HID_ITF_KIND_MEDIA;
        /* Boot protocol (set on enumeration for boot-class interfaces) carries no media usages */
        if (itf_protocol != HID_ITF_PROTOCOL_NONE)
        {
            (void)tuh_hid_set_protocol(dev_addr, instance, HID_PROTOCOL_REPORT);
        }
    }
    else if (itf_protocol == HID_ITF_PROTOCOL_KEYBOARD)
    {
        kind = HID_ITF_KIND_KEYBOARD;
    }
    else if (itf_protocol == HID_ITF_PROTOCOL_MOUSE)
    {
        kind = HID_ITF_KIND_MOUSE;
    }
    else
    {
        kind = HID_ITF_KIND_GAMEPAD; /* Generic HID (Protocol 0) -> Gamepad STK-7024X */
    }
    s_itf_kind[instance] = kind;

    g_usb_dbg.last_host_id = 2U; /* CLASS_ACTIVE */
    g_usb_dbg.hid_state    = 6U; /* POLL */

    if (kind == HID_ITF_KIND_KEYBOARD)
    {
        is_kbd_ready = true;
        g_usb_dbg.detected_dev_type = USB_DEV_TYPE_KEYBOARD;
        printf("[USB] HID Keyboard Mounted (addr=%u, inst=%u)\r\n", dev_addr, instance);
        Beeper_BootMelody();
    }
    else if (kind == HID_ITF_KIND_MOUSE)
    {
        is_mouse_ready = true;
        current_mouse_state.x = 160;
        current_mouse_state.y = 120;
        g_usb_dbg.mouse_x     = 160;
        g_usb_dbg.mouse_y     = 120;
        g_usb_dbg.detected_dev_type = USB_DEV_TYPE_MOUSE;
        printf("[USB] HID Mouse Mounted (addr=%u, inst=%u)\r\n", dev_addr, instance);
        Beeper_BootMelody();
    }
    else if (kind == HID_ITF_KIND_MEDIA)
    {
        s_media_held = 0U;
        printf("[USB] HID Media Keys Mounted (addr=%u, inst=%u, report id %u)\r\n", dev_addr, instance,
               (unsigned int)s_media_rid[instance]);
    }
    else
    {
        is_gamepad_ready = true;
        g_usb_dbg.detected_dev_type = USB_DEV_TYPE_GAMEPAD;
        printf("[USB] HID Gamepad Mounted (addr=%u, inst=%u)\r\n", dev_addr, instance);
        Beeper_BootMelody();
    }

    (void)tuh_hid_receive_report(dev_addr, instance);
}

void tuh_hid_umount_cb(uint8_t dev_addr, uint8_t instance)
{
    HidItfKind_t kind = (instance < CFG_TUH_HID) ? s_itf_kind[instance] : HID_ITF_KIND_NONE;

    if (kind == HID_ITF_KIND_KEYBOARD)
    {
        is_kbd_ready = false;
    }
    else if (kind == HID_ITF_KIND_MOUSE)
    {
        is_mouse_ready = false;
    }
    else if (kind == HID_ITF_KIND_GAMEPAD)
    {
        is_gamepad_ready = false;
    }
    else if (kind == HID_ITF_KIND_MEDIA)
    {
        s_media_held = 0U;
    }
    if (instance < CFG_TUH_HID)
    {
        s_itf_kind[instance]  = HID_ITF_KIND_NONE;
        s_media_rid[instance] = MEDIA_RID_NONE;
    }

    if (!is_kbd_ready && !is_mouse_ready && !is_gamepad_ready)
    {
        g_usb_dbg.last_host_id      = 0U;
        g_usb_dbg.detected_dev_type = USB_DEV_TYPE_NONE;
        g_usb_dbg.hid_state         = 0U;
    }

    printf("[USB] HID Device Unmounted (addr=%u, inst=%u)\r\n", dev_addr, instance);
    Beeper_Click();
}

void tuh_hid_report_received_cb(uint8_t dev_addr, uint8_t instance, uint8_t const* report, uint16_t len)
{
    g_usb_dbg.irq_event_count++;

    uint8_t copy_len = (len < 8U) ? (uint8_t)len : 8U;
    for (uint8_t i = 0; i < copy_len; i++)
    {
        g_usb_dbg.raw_report[i] = report[i];
    }

    HidItfKind_t kind = (instance < CFG_TUH_HID) ? s_itf_kind[instance] : HID_ITF_KIND_NONE;
    if (kind == HID_ITF_KIND_KEYBOARD)
    {
        Parse_Keyboard_Report(report, len);
    }
    else if (kind == HID_ITF_KIND_MOUSE)
    {
        Parse_Mouse_Report(report, len);
    }
    else if (kind == HID_ITF_KIND_MEDIA)
    {
        Parse_Media_Report(instance, report, len);
    }
    else if (kind == HID_ITF_KIND_GAMEPAD)
    {
        Parse_Gamepad_Report(report, len);
    }

    (void)tuh_hid_receive_report(dev_addr, instance);
}
