#include "board_caps.h"
#include "board_config.h"
#include "esp_companion.h"
#include "sdcard_fatfs.h"
#include "system_post.h"
#include "temp_sensor.h"
#include "usb_host_manager.h"
#include "vs1053.h"
#include <stdio.h>
#include <string.h>

uint32_t Board_GetCompiledCaps(void)
{
    uint32_t caps = 0UL;

#if BOARD_HAS_DISPLAY
    caps |= BOARD_CAP_DISPLAY;
#endif
#if BOARD_HAS_TOUCH
    caps |= BOARD_CAP_TOUCH;
#endif
#if BOARD_HAS_EXT_SRAM
    caps |= BOARD_CAP_EXT_SRAM;
#endif
#if BOARD_HAS_SD_CARD
    caps |= BOARD_CAP_SD_CARD;
#endif
#if BOARD_HAS_SPI_FLASH
    caps |= BOARD_CAP_SPI_FLASH;
#endif
#if BOARD_HAS_EEPROM
    caps |= BOARD_CAP_EEPROM;
#endif
#if BOARD_HAS_USB_HOST
    caps |= BOARD_CAP_USB_HOST | BOARD_CAP_USB_KBD | BOARD_CAP_USB_MOUSE | BOARD_CAP_USB_GAMEPAD;
#endif
#if BOARD_HAS_AUDIO_CODEC
    caps |= BOARD_CAP_AUDIO_CODEC;
#endif
#if BOARD_HAS_BUZZER
    caps |= BOARD_CAP_BUZZER;
#endif
#if BOARD_HAS_EXT_TEMP
    caps |= BOARD_CAP_EXT_TEMP;
#endif
#if BOARD_HAS_COMPANION
    caps |= BOARD_CAP_COMPANION | BOARD_CAP_WIFI;
#endif
#if BOARD_HAS_RTC
    caps |= BOARD_CAP_RTC;
#endif
#if BOARD_HAS_RNG
    caps |= BOARD_CAP_RNG;
#endif

    return caps;
}

uint32_t Board_GetRuntimeCaps(void)
{
    const POST_Report_t *rep  = POST_GetReport();
    uint32_t             caps = 0UL;

#if BOARD_HAS_DISPLAY
    if (rep != NULL && rep->display_ok)
    {
        caps |= BOARD_CAP_DISPLAY;
    }
#endif
#if BOARD_HAS_TOUCH
    if (rep != NULL && rep->display_ok)
    {
        caps |= BOARD_CAP_TOUCH;
    }
#endif
#if BOARD_HAS_EXT_SRAM
    if (rep != NULL && rep->sram_ok)
    {
        caps |= BOARD_CAP_EXT_SRAM;
    }
#endif
#if BOARD_HAS_SD_CARD
    if (SDCard_IsMounted())
    {
        caps |= BOARD_CAP_SD_CARD;
    }
#endif
#if BOARD_HAS_SPI_FLASH
    if (rep != NULL && rep->flash_ok)
    {
        caps |= BOARD_CAP_SPI_FLASH;
    }
#endif
#if BOARD_HAS_EEPROM
    if (rep != NULL && rep->eeprom_ok)
    {
        caps |= BOARD_CAP_EEPROM;
    }
#endif
#if BOARD_HAS_USB_HOST
    if (rep != NULL && rep->usb_host_ok)
    {
        caps |= BOARD_CAP_USB_HOST;
    }
    if (USBHostManager_IsKeyboardReady())
    {
        caps |= BOARD_CAP_USB_KBD;
    }
    if (USBHostManager_IsMouseReady())
    {
        caps |= BOARD_CAP_USB_MOUSE;
    }
    if (USBHostManager_IsGamepadReady())
    {
        caps |= BOARD_CAP_USB_GAMEPAD;
    }
#endif
#if BOARD_HAS_AUDIO_CODEC
    if (VS1053_IsPresent())
    {
        caps |= BOARD_CAP_AUDIO_CODEC;
    }
#endif
#if BOARD_HAS_BUZZER
    caps |= BOARD_CAP_BUZZER;
#endif
#if BOARD_HAS_EXT_TEMP
    {
        bool ext_ok = false;
        (void)TempSensor_GetCachedExtDeciC(&ext_ok);
        if (ext_ok)
        {
            caps |= BOARD_CAP_EXT_TEMP;
        }
    }
#endif
#if BOARD_HAS_COMPANION
    if (ESPCompanion_IsConnected())
    {
        caps |= BOARD_CAP_COMPANION;
    }
    if (ESPCompanion_IsWifiConnected())
    {
        caps |= BOARD_CAP_WIFI;
    }
#endif
#if BOARD_HAS_RTC
    caps |= BOARD_CAP_RTC;
#endif
#if BOARD_HAS_RNG
    caps |= BOARD_CAP_RNG;
#endif

    return caps;
}

bool Board_HasCap(uint32_t cap_mask)
{
    return (Board_GetRuntimeCaps() & cap_mask) == cap_mask;
}

void Board_FormatCapsSummary(char *buf, size_t buf_size)
{
    if (buf == NULL || buf_size == 0U)
    {
        return;
    }

    static const struct {
        uint32_t    bit;
        const char *tag;
    } s_tags[] = {
        { BOARD_CAP_DISPLAY,     "LCD"   },
        { BOARD_CAP_EXT_SRAM,    "SRAM"  },
        { BOARD_CAP_SD_CARD,     "SD"    },
        { BOARD_CAP_SPI_FLASH,   "NOR"   },
        { BOARD_CAP_EEPROM,      "EEP"   },
        { BOARD_CAP_USB_HOST,    "USB"   },
        { BOARD_CAP_AUDIO_CODEC, "VS1053"},
        { BOARD_CAP_EXT_TEMP,    "DS18"  },
        { BOARD_CAP_COMPANION,   "ESP"   },
        { BOARD_CAP_WIFI,        "WIFI"  }
    };

    uint32_t caps = Board_GetRuntimeCaps();
    size_t   pos  = 0U;
    buf[0]        = '\0';

    for (size_t i = 0U; i < (sizeof(s_tags) / sizeof(s_tags[0])); i++)
    {
        if ((caps & s_tags[i].bit) != 0UL)
        {
            int n = snprintf(buf + pos, buf_size - pos, "%s%s", (pos > 0U) ? " " : "", s_tags[i].tag);
            if (n < 0 || (size_t)n >= (buf_size - pos))
            {
                break;
            }
            pos += (size_t)n;
        }
    }
}
