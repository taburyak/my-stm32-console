#ifndef BOARD_CONFIG_H
#define BOARD_CONFIG_H

/*
 * Single source of truth for board-level product configuration, non-volatile
 * layout offsets, system SD paths, and compile-time hardware capability flags.
 *
 * Pinout, clocks, DMA streams, and NVIC priorities remain owned by
 * my-stm32-console.ioc; RAM/Flash addresses remain owned by memory_map.h.
 */

/* ---- Board / MCU Identity ---- */
#define BOARD_NAME_STR              "STM32F407 Console"
#define BOARD_MCU_STR               "STM32F407ZGT6"
#define BOARD_CPU_CLOCK_MHZ         168U
#define BOARD_FLASH_TOTAL_KB        1024U
#define BOARD_BOOTLOADER_KB         64U
#define BOARD_OS_FLASH_KB           960U
#define BOARD_INTERNAL_SRAM_KB      128U
#define BOARD_CCMRAM_KB             64U
#define BOARD_EXT_SRAM_KB           1024U

/* ---- Display & UI Geometry ---- */
#define BOARD_DISP_WIDTH            320U
#define BOARD_DISP_HEIGHT           240U
#define BOARD_UI_STATUS_BAR_H       24U
#define BOARD_UI_WORKSPACE_H        (BOARD_DISP_HEIGHT - BOARD_UI_STATUS_BAR_H) /* 216 px */

/* ---- Serial Link Baud Rates ---- */
#define BOARD_CLI_UART_BAUD         115200UL
#define BOARD_OTA_FAST_BAUD         230400UL
#define BOARD_COMPANION_UART_BAUD   921600UL

/* ---- AT24C02 EEPROM Layout (256 B total) ----
 * 0x00..0x7F : OS & Services (0x00 UI config, 0x20 Audio config)
 * 0x80..0xFF : Shared SDK App window (console_abi.h)
 */
#define BOARD_EEPROM_OS_CFG_ADDR    0x00U
#define BOARD_EEPROM_AUDIO_CFG_ADDR 0x20U
#define BOARD_EEPROM_SDK_BASE       0x80U
#define BOARD_EEPROM_SDK_SIZE       0x80U

/* ---- W25Q128 SPI NOR Flash Layout (16 MB total, 4 KB erase sectors) ----
 * 0x00000000..0x00EFFFFF : 15 MB LittleFS volume (3840 sectors, OS / KV / files)
 * 0x00F00000..0x00FFFFFF :  1 MB Shared SDK App flash window (app_storage.c, SVC 42-44)
 */
#define BOARD_FLASH_LFS_BASE        0x00000000UL
#define BOARD_FLASH_LFS_BLOCK_SIZE  4096UL
#define BOARD_FLASH_LFS_BLOCK_COUNT 3840UL
#define BOARD_FLASH_LFS_SIZE        (BOARD_FLASH_LFS_BLOCK_COUNT * BOARD_FLASH_LFS_BLOCK_SIZE)
#define BOARD_FLASH_SDK_BASE        0x00F00000UL
#define BOARD_FLASH_SDK_SIZE        (1024UL * 1024UL)

/* ---- SD Card System Paths (relative to FatFs root) ---- */
#define BOARD_SD_WALLPAPER_CFG      "system/wallpaper.cfg"
#define BOARD_SD_WIFI_CFG           "system/wifi.cfg"
#define BOARD_SD_RADIO_CFG          "system/radio.cfg"
#define BOARD_SD_FW_UPDATE_PATH     "system/fw_update.bin"
#define BOARD_SD_OFFICE_DIR         "office"
#define BOARD_SD_NOTES_DIR          "office/notes"
#define BOARD_SD_TODO_FILE          "office/todo.txt"

/* ---- Compile-Time Board Hardware Support Flags ----
 * Every optional peripheral is degradable at runtime via board_caps.h.
 * Ports to other boards/MCUs override these flags to 0U if absent.
 */
#define BOARD_HAS_DISPLAY           1U
#define BOARD_HAS_TOUCH             1U
#define BOARD_HAS_EXT_SRAM          1U
#define BOARD_HAS_SD_CARD           1U
#define BOARD_HAS_SPI_FLASH         1U
#define BOARD_HAS_EEPROM            1U
#define BOARD_HAS_USB_HOST          1U
#define BOARD_HAS_AUDIO_CODEC       1U
#define BOARD_HAS_BUZZER            1U
#define BOARD_HAS_EXT_TEMP          1U
#define BOARD_HAS_COMPANION         1U
#define BOARD_HAS_RTC               1U
#define BOARD_HAS_RNG               1U

#endif /* BOARD_CONFIG_H */
