#ifndef BOARD_CAPS_H
#define BOARD_CAPS_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Portable hardware capability discovery contract.
 *
 * Separates compile-time board support (Board_GetCompiledCaps) from
 * live runtime availability (Board_GetRuntimeCaps), allowing OS services
 * and UI screens to degrade gracefully when optional peripherals are absent
 * or disconnected.
 */

#define BOARD_CAP_DISPLAY       (1UL << 0)  /* Primary graphical display */
#define BOARD_CAP_TOUCH         (1UL << 1)  /* Resistive/capacitive touch input */
#define BOARD_CAP_EXT_SRAM      (1UL << 2)  /* External memory bus SRAM */
#define BOARD_CAP_SD_CARD       (1UL << 3)  /* Mounted microSD filesystem */
#define BOARD_CAP_SPI_FLASH     (1UL << 4)  /* Onboard SPI NOR flash */
#define BOARD_CAP_EEPROM        (1UL << 5)  /* Onboard I2C EEPROM */
#define BOARD_CAP_USB_HOST      (1UL << 6)  /* USB Host controller initialized */
#define BOARD_CAP_USB_KBD       (1UL << 7)  /* USB HID keyboard attached */
#define BOARD_CAP_USB_MOUSE     (1UL << 8)  /* USB HID mouse attached */
#define BOARD_CAP_USB_GAMEPAD   (1UL << 9)  /* USB HID gamepad attached */
#define BOARD_CAP_AUDIO_CODEC   (1UL << 10) /* Hardware audio decoder (VS1053) */
#define BOARD_CAP_BUZZER        (1UL << 11) /* Board piezoelectric/active buzzer */
#define BOARD_CAP_EXT_TEMP      (1UL << 12) /* External ambient temp sensor (DS18B20) */
#define BOARD_CAP_COMPANION     (1UL << 13) /* Companion co-processor link online */
#define BOARD_CAP_WIFI          (1UL << 14) /* Network / Wi-Fi connected via companion */
#define BOARD_CAP_RTC           (1UL << 15) /* Hardware real-time clock */
#define BOARD_CAP_RNG           (1UL << 16) /* Hardware random number generator */

/**
 * @brief Bitmask of hardware capabilities compiled into this board image.
 */
uint32_t Board_GetCompiledCaps(void);

/**
 * @brief Bitmask of hardware capabilities currently detected/operational at runtime.
 *        Non-blocking; safe to call from UI and CLI tasks.
 */
uint32_t Board_GetRuntimeCaps(void);

/**
 * @brief Check whether all bits in cap_mask are currently active at runtime.
 */
bool Board_HasCap(uint32_t cap_mask);

/**
 * @brief Format a concise space-separated summary of active runtime capabilities
 *        (e.g. "LCD SRAM SD FLASH EEP USB AUDIO DS18B20 ESP WIFI").
 */
void Board_FormatCapsSummary(char *buf, size_t buf_size);

#ifdef __cplusplus
}
#endif

#endif /* BOARD_CAPS_H */
