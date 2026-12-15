# GEMINI.md — AI Development Guide & Rules for `my-stm32-console`

This file is the working rulebook and technical reference for AI assistants working on **STM32F407 Console OS (`my-stm32-console`)**. Follow these rules strictly on every task.

---

## 1. Project Identity & Target Hardware

- **Project**: DIY retro game & developer console OS with FreeRTOS, LVGL 8.3 desktop, MPU-isolated native `.bin` SDK sandbox, built-in C-Script interpreter, VS1053 audio/internet radio, interactive UART3 CLI/uploader, and optional ESP32-C6 Wi-Fi 6 / Dual-Screen companion.
- **Primary MCU**: **STM32F407ZGT6** (ARM Cortex-M4F @ **168 MHz** from 8 MHz HSE, LSE 32.768 kHz for RTC)
  - **Internal Flash**: 1 MB (`0x08000000`–`0x080FFFFF`) — 64 KB Bootloader + 960 KB OS
  - **Internal SRAM**: 128 KB (`0x20000000`–`0x2001FFFF`: 112 KB SRAM1 + 16 KB SRAM2) — 64 KB OS + 64 KB App Sandbox
  - **CCM RAM**: 64 KB (`0x10000000`–`0x1000FFFF`, 0-WS, **CPU-only, NO DMA**)
  - **External FSMC SRAM**: 1 MB `IS62WV51216BLL-55` (`0x68000000`–`0x680FFFFF`, Bank1 NE3)
- **Optional Companion MCU**: **ESP32-C6-LCD-1.47** (RISC-V @ 160 MHz, 172×320 ST7789 LCD, WS2812 RGB LED, Wi-Fi 6 / BLE 5) connected over `USART6` (`PC6`/`PC7` @ 921600 baud). Repo submodule: `Libs/esp32_companion`.
- **Current Versions**: Firmware `1.2.0` (`CONSOLE_FW_VERSION_STR` in `Core/Inc/main.h`), SDK ABI `v4` (`SDK_API_VERSION` in `sdk_apps/console_abi.h`).

---

## 2. Language, Code Style & Hygiene Rules

1. **Official Project Language = English**:
   - All source code comments, identifiers, UART/CLI logs, `printf` output, and `.md` project documentation **must be written in English** (see `my-stm32-console-rule.md`).
2. **Code Formatting**:
   - Follow `.clang-format` (LLVM-based, 4-space indentation, 120-column limit, Allman braces for functions and control statements, right-aligned pointers).
   - Format **only new or edited code**; never mass-reformat existing or vendor files (`.clang-format-ignore` excludes vendor trees).
3. **Compiler Warnings**:
   - Project-owned sources (`CONSOLE_OWNED_SOURCES` in `CMakeLists.txt`) are compiled with `-Wall -Wextra`. Keep all builds **warning-free**.
4. **Embedded C Standards**:
   - C11 (`CMAKE_C_STANDARD 11`). Use `<stdint.h>` (`uint8_t`, `int16_t`, `uint32_t`, `size_t`) and `<stdbool.h>` — avoid bare `int`/`long` for hardware or ABI data.
   - Avoid `malloc()`/`free()`/`calloc()` in OS code; prefer static allocation or explicit `memory_map.h` / FreeRTOS `heap_5` regions.
   - Always check `HAL_StatusTypeDef` (`HAL_OK`, etc.) on critical peripheral calls.

---

## 3. Sources of Truth & File Protection Rules

### Authority Hierarchy (Highest → Lowest)
1. **`my-stm32-console.ioc`** — **Supreme single source of truth** for clocks, GPIO pinout, FSMC timings, DMA streams, NVIC priorities, and peripheral modes. If schematics or docs disagree with `.ioc`, `.ioc` wins.
2. **`Core/Inc/memory_map.h`** & **`linker/STM32F407ZG_console.ld`** — Single source of truth for RAM/Flash layout. Never hard-code new RAM addresses outside `memory_map.h`. (Note: CubeMX's `STM32F407xx_FLASH.ld` is stripped by `CMakeLists.txt` and is **not** used.)
3. **`sdk_apps/console_abi.h`** — Single source of truth for SVC numbers, ABI structs, key masks, and error codes. Never reuse retired SVC numbers (e.g., SVC 7); only append fields to the end of ABI structs.
4. **`docs/ROADMAP.md`** & **`CMakeLists.txt`** — Authoritative current feature status and build targets. *(Note: `docs/PROJECT_REFERENCE.md` contains some pre-M2-a/pre-VS1053 details; verify against `.ioc`, `memory_map.h`, and `ROADMAP.md`.)*

### STM32CubeMX Regeneration Protection
- **NEVER** add, edit, or delete code outside `/* USER CODE BEGIN ... */` and `/* USER CODE END ... */` blocks in CubeMX-managed files (`Core/Src/main.c`, `Core/Inc/main.h`, `Core/Src/stm32f4xx_it.c`, `Core/Src/stm32f4xx_hal_msp.c`, `Core/Src/freertos.c`, `FATFS/`).

### Third-Party & Custom Drivers Policy
- **Strictly Read-Only**: `Drivers/` (STM32 HAL/CMSIS), `Middlewares/` (FreeRTOS, FatFs), `Libs/lvgl/`, `Libs/tinyusb/`, `Libs/littlefs/`. Configure only via config headers (`FreeRTOSConfig.h`, `ffconf.h`, `tusb_config.h`, `lv_conf.h`), compile definitions, callbacks, or project wrappers/patches (e.g., `Libs/tinyusb_patch/hcd_dwc2.c`).
- **Custom Drivers (`Libs/ILI9341`, `Libs/XPT2046`, `Libs/AT24XXX`, `Libs/W25QXX`, `Libs/DS18B20`, `Libs/VS1053`)**:
  - Config macro tweaks are allowed.
  - **Before changing core driver logic or fixing bugs**: notify the user first, explain why, wait for confirmation, and afterwards remind the user to `git commit` & `git push`.

---

## 4. Repository Structure

| Path | Purpose |
|------|---------|
| `Core/Inc/`, `Core/Src/` | Main OS firmware: `main.c`, `board_config.h`, `board_caps.c`, `os_tasks.c`, modular UI (`ui_manager.c`, `ui_files.c`, `ui_games.c`, `ui_media.c`, `ui_widgets.c`, `ui_settings.c`, `ui_office.c`, `ui_internal.h`), `app_loader.c`, `app_files.c`, `app_storage.c`, `app_services.c`, `script_engine.c` (C-Script VM), `audio_player.c`, `audio_service.c`, `esp_companion.c`, `uart_cli.c`, `uart_loader.c`, `usb_host_manager.c`, `sdcard_fatfs.c`, `flash_fs.c` (LittleFS + KV), `sram_ext.c`, `ccmram.c`, `system_post.c`, `temp_sensor.c`, `buttons_manager.c`, `beeper.c`, `status_led.c`, `memory_map.h`, `fw_update.h`. |
| `bootloader/` | Standalone 64 KB bare-metal bootloader (`0x08000000`, `STM32F407ZG_boot.ld`): validates `SD:/system/fw_update.bin` (`4WFU` + CRC-32), flashes Sectors 4–11 (`0x08010000`), and supports `KEY0` UART3 XMODEM Rescue DFU. |
| `linker/` | Project-owned OS linker script `STM32F407ZG_console.ld` (`FLASH @ 0x08010000`, 960 KB; `RAM` 64 KB; `APP_RAM` 64 KB; `CCMRAM` 64 KB; `EXTSRAM` 1 MB). |
| `sdk_apps/` | Native SDK v4 (`console_abi.h`, `console_sdk.h`, `sdk_runtime.c`, `app_sram.ld`, `console_sdk_app.cmake`, `sdk_app_crc.cmake`), `.bin` games (`arkanoid` also ROM-embedded, `tetris`, `snake`, `invaders`, `flappy`, `pacman`, `loderunner`, `arkanoid_deluxe`, `stack_up`), test apps (`sdk_test`, `crash_test`, `file_test`, `storage_test`, `media_test`, `sram_test`), `.c` scripts (`star_catcher.c`, `dual_hud_demo.c`), and 64×64 `.bmp` icons. |
| `Libs/` | Hardware drivers (`ILI9341`, `XPT2046`, `AT24XXX`, `W25QXX`, `DS18B20`, `VS1053`), `littlefs` (v2.9.3), `lvgl` (v8.3) + `lvgl_port`, `tinyusb` + `tinyusb_patch/hcd_dwc2.c`, and git submodule `esp32_companion`. |
| `FATFS/` | CubeMX FatFs integration + SDIO 4-bit DMA `sd_diskio.c` / `bsp_driver_sd.c`. |
| `Drivers/`, `Middlewares/` | ST CMSIS, STM32F4xx HAL, FreeRTOS, FatFs (read-only). |
| `cmake/` | Toolchain files (`gcc-arm-none-eabi.cmake`, `starm-clang.cmake`) and `stm32cubemx/CMakeLists.txt`. |
| `tools/` | PC utilities: `uart_upload.py` (zero-touch upload/SD mgmt/screenshot/UART OTA), `pack_fw.py` (`4WFU` OTA packer), `img2rgb565.py` (icon/wallpaper/sprite converter), `map_budget.py` (memory budget analyzer). |
| `doc/`, `docs/` | Manuals (`doc/C_SCRIPT_MANUAL.md`, `doc/UART_AND_TOOLS_MANUAL.md`), reference (`docs/PROJECT_REFERENCE.md`), roadmaps (`docs/ROADMAP.md`, `docs/ROADMAP_ESP32_C6.md`), `docs/MASTER_PLAN.md`, `docs/architecture/`, and `docs/hardware/` (RM0090 PDF, schematic PDF). |
| `.vscode/` | VS Code settings (`cube-cmake`, Ninja, clangd) and Cortex-Debug `launch.json` (ST-Link SWD). |

### SD Card Directory Layout
- `/games` — Native `.bin` SDK apps, `.c` C-Scripts, optional 64×64 `<name>.bmp` icons, and `res:` per-app read-only assets (`/games/<app>/`).
- `/assets` — Wallpapers (`wall.bmp`) and optional custom weather icons (`/assets/weather/*.bmp`).
- `/saves` & `/appdata/<app>/` — Legacy save blobs & per-app writable data.
- `/screenshots` — Captured `.bmp` screenshots (`shot_NNN.bmp`).
- `/system` — `wifi.cfg`, `wallpaper.cfg`, `radio.cfg`, and staged OTA image `fw_update.bin`.
- `/Music` — Audio files / album folders for the VS1053 Music Player (use Latin filenames: FatFs uses CP850).
- `/office` — Office workspace files (`notes/*.txt` and `todo.txt`).

---

## 5. Peripherals, Memory Map & RTOS Rules

### Hardware Peripheral Map (verify against `my-stm32-console.ioc` & `Core/Inc/main.h`)

| Peripheral | Interface / DMA | Pins / Addresses | Driver / Module |
|---|---|---|---|
| **External SRAM** (`IS62WV51216`, 1 MB) | FSMC Bank1 NE3 (`PG10`) | `0x68000000`–`0x680FFFFF` (A0..A18, D0..D15, NBL0/1=`PE0`/`PE1`) | `Core/Src/sram_ext.c` |
| **LCD** (`ILI9341`, 320×240 RGB565) | FSMC Bank1 NE4 (`PG12`) + `DMA2_Stream0` (Mem-to-Mem) | Cmd `0x6C000000`, Data `0x6C002000`, Backlight `PF10` (`LCD_BL`) | `Libs/ILI9341`, `Libs/lvgl_port` |
| **Touchscreen** (`XPT2046`) | Bit-banged SPI + EXTI | `T_CLK=PA5`, `T_CS=PB0`, `T_MOSI=PB1`, `T_MISO=PB2`, `T_PEN=PF11` | `Libs/XPT2046` |
| **microSD Card** | SDIO 4-bit + `DMA2_Stream3`/`Stream6` | `PC8..PC12`, `PD2` | `FATFS/`, `Core/Src/sdcard_fatfs.c` |
| **Audio Decoder** (`VS1053`) | `SPI2` + `DMA1_Stream4` (TX) | `PB13` SCK, `PC3` MOSI, `PC2` MISO, `PB12` XCS, `PC0` XDCS, `PC13` DREQ, `PA2` XRESET | `Libs/VS1053`, `Core/Src/audio_player.c`, `audio_service.c` |
| **ESP32-C6 Companion** | `USART6` (921600 8N1) + DMA RX circular | `PC6` TX, `PC7` RX (Header `P13`) | `Core/Src/esp_companion.c` |
| **Debug / CLI / Uploader** | `USART3` (115200 8N1; 230400 fast OTA) | `PB10` TX, `PB11` RX | `Core/Src/uart_cli.c`, `uart_loader.c` |
| **USB Host FS** (Keyboard/Mouse/Gamepad) | `USB_OTG_FS` | `PA11`, `PA12` | `Libs/tinyusb`, `Libs/tinyusb_patch/hcd_dwc2.c`, `Core/Src/usb_host_manager.c` |
| **SPI NOR Flash** (`W25Q128`, 16 MB) | `SPI1` | `PB3`/`PB4`/`PB5`, `W25_CS=PG8` (`0x00000000..0x00EFFFFF` 15 MB LittleFS + KV; `0x00F00000..0x00FFFFFF` 1 MB SDK app partition) | `Libs/W25QXX`, `Libs/littlefs`, `Core/Src/flash_fs.c` |
| **EEPROM** (`AT24C02`, 256 B) | `I2C1` (`0x50`) | `PB8`/`PB9` (`0x00..0x7F` OS/Audio config, `0x80..0xFF` shared SDK apps) | `Libs/AT24XXX` |
| **Temp Sensors** | 1-Wire GPIO & `ADC1` (`IN16`/`IN17`) | External `DS18B20` on `PA15`; Internal MCU temp + `VREFINT` | `Libs/DS18B20`, `Core/Src/temp_sensor.c` |
| **Board Keys** (`KEY0..KEY3`) | GPIO EXTI9_5 (active-low) | `PF6..PF9` (`KEY0`=Boot Rescue, `KEY2` hold=Screenshot, `KEY3` hold=Kill app) | `Core/Src/buttons_manager.c` |
| **LEDs & Buzzer** | GPIO | `LD0=PE3` (heartbeat), `LD1=PE4`, `LD2=PG9` (active-low); `BEEPER=PG7` (active) | `Core/Src/status_led.c`, `beeper.c` |
| **System Peripherals** | `RTC` (LSE), `IWDG`, `TIM4` (HAL tick), `TIM5` (32-bit RTOS stats), `CRC`, `RNG` | Internal | CubeMX HAL |

### Memory Map Summary (`Core/Inc/memory_map.h` & `linker/STM32F407ZG_console.ld`)
- **Flash**: `0x08000000` (64 KB Bootloader, Sectors 0–3) | `0x08010000` (960 KB Main OS, Sectors 4–11).
- **Internal SRAM (128 KB)**:
  - `0x20000000`–`0x2000FFFF` (64 KB): OS `.data`/`.bss` & MSP (`_estack = 0x20010000`).
  - `0x20010000`–`0x2001FFFF` (64 KB, MPU Region 2): `APP_RAM` sandbox — 60 KB app image (`0x20010000`–`0x2001EFFF`, backward-compatible with legacy v1–v3 apps at `0x20018000`) + 4 KB `sandboxTask` stack (`0x2001F000`).
- **CCM RAM (64 KB, `0x10000000`)**: `.ccmram` (`NOLOAD`, zeroed in `main()`): FreeRTOS `heap_5` region 1, static RTOS task stacks (`InputAudioTask`, `StorageIoTask`, `AudioPlayerTask`), `g_dir_cache`. **NEVER use for DMA.**
- **External FSMC SRAM (1 MB, `0x68000000`)**:
  - `0x68000000` (32 KB): LVGL draw buffer (`MM_EXT_LVGL_DRAW_BUF`)
  - `0x68008000` (8 KB): Text/code editor buffer (`MM_EXT_TEXT_PREVIEW`)
  - `0x6800A000` (8 KB): BMP line buffer (`MM_EXT_BMP_LINE_BUF`)
  - `0x6800C000` (4 KB): Audio SD read buffer + `FIL` (`MM_EXT_AUDIO_BUF`)
  - `0x68010000` (192 KB): Decoded image/wallpaper buffer (`MM_EXT_IMAGE_BUF`)
  - `0x68040000` (128 KB): LVGL dynamic widget pool (`MM_EXT_LVGL_MEM_BASE`)
  - `0x68060000` (80 KB): FreeRTOS `heap_5` region 2 (`MM_EXT_OS_HEAP_BASE`)
  - `0x68074000` (48 KB): Internet radio ring buffer (`MM_EXT_RADIO_BUF`)
  - `0x68080000` (512 KB, MPU): App `.ext_bss` / C-Script VM data sandbox (`MM_EXT_APP_BASE`)

### Mandatory Peripheral & RTOS Rules
1. **No Code Execution from FSMC External SRAM**: App code must always execute from internal SRAM (`APP_RAM`) or MCU Flash; External SRAM is strictly data-only (see `docs/architecture/trouble.md`).
2. **CCM RAM Is Not DMA-Accessible**: Never pass CCM buffers or task-stack local arrays (when stack is in CCM) to SDIO DMA, SPI DMA, UART DMA, or `DMA2_Stream0` LCD transfers.
3. **Use CubeMX Pin Macros**: Always use `KEY_0_Pin`, `LD0_GPIO_Port`, `VS_XCS_Pin`, etc. from `Core/Inc/main.h` instead of raw port/pin literals.
4. **ISRs Must Be Non-Blocking**: Mark shared ISR variables `volatile`; never call `HAL_Delay()`, blocking I/O, or `printf()` inside interrupts.
5. **Interrupt Priorities**: `configMAX_SYSCALL_INTERRUPT_PRIORITY = 5`. SVCall starts at priority 0 for FreeRTOS `svc 0` and is lowered to 14 once `StartDefaultTask` runs. Keep `TIM4` (HAL tick) at priority 1; peripheral IRQs calling FreeRTOS APIs must be numerically `>= 5`.
6. **LVGL Thread Safety**: Call LVGL APIs **only** from `StartDefaultTask` (`GuiRenderTask`). Defer screen changes (`s_pending_screen`) and communicate from background tasks via queues (`qStorageReq`/`qGuiEvent`).
7. **SVC & Sandbox Isolation**:
   - All SDK SVC wrappers must be `__attribute__((noinline))`.
   - Never block or wait inside an SVC exception handler; route blocking operations (FatFs, `osDelay`, DMA blit, EEPROM/W25Q, ESP/Audio) through the privileged syscall gate.
   - Always validate user pointers with `AppLoader_IsUserBufferValid()` before dereferencing in kernel space.
8. **Audio Ownership Priority**: VS1053 decodes one stream at a time — enforce priority **`game > music player > system sounds`** via `audio_player.c` / `audio_service.c`, sharing the SPI2 mutex between SCI and SDI DMA.
9. **Watchdog (`IWDG`)**: Keep `IWDG` refreshed in `StartDefaultTask` and during long blocking loops (loading apps, fault recovery, UART transfers).
10. **Graceful Peripheral Degradation**: Optional hardware (ESP32-C6, VS1053, SD card, USB HID devices, touch) may be absent or disconnected; missing peripherals must never hang boot or break other UI/input paths.

---

## 6. Build, Analysis & Flashing Commands

Toolchain: **STM32CubeCLT** (`C:\ST\STM32CubeCLT_1.22.0\`) — `cmake`, `ninja`, `arm-none-eabi-gcc`, `STM32_Programmer_CLI`, plus Python 3 (`pyserial`, optional `Pillow`).

### Configure & Build (OS + Bootloader + All SDK Apps + OTA/Full Images)
```powershell
# Debug build (-O0 -g3)
cmake --preset Debug
cmake --build build/Debug

# Release build (-Os -g0, recommended for daily use)
cmake --preset Release
cmake --build build/Release
```

### Build Artifacts (`build/<Preset>/`)
- `my-stm32-console.elf` / `.bin` / `.map` — Main OS firmware linked at `0x08010000`
- `console_bootloader.elf` / `.bin` — 64 KB Bootloader linked at `0x08000000`
- `console_full.bin` — Combined 64 KB padded bootloader + OS image (for full SWD flash at `0x08000000`)
- `fw_update.bin` — Packed OTA/UART DFU image (`4WFU` 32-byte header + IEEE CRC-32 via `tools/pack_fw.py`)
- `sdk_apps/<name>.bin` / `.elf` / `.map` — Compiled native SDK v4 apps (copy to `SD:/games/`)

### Memory Budget Report
```powershell
python tools/map_budget.py --build-dir build/Debug --top 10
```

### Flashing the STM32F407

1. **SWD via ST-Link — Full Image (Bootloader + OS, use on blank chip or after bootloader changes)**:
   ```powershell
   STM32_Programmer_CLI -c port=SWD -w build/Debug/console_full.bin 0x08000000 -v -rst
   ```
2. **SWD via ST-Link — Main OS Only (keeps existing bootloader at `0x08000000`)**:
   ```powershell
   STM32_Programmer_CLI -c port=SWD -w build/Debug/my-stm32-console.bin 0x08010000 -v -rst
   ```
   *(Or press `F5` in VS Code using `.vscode/launch.json` `Cortex Debug` with ST-Link SWD.)*
3. **UART3 Fast OTA (`230400` baud XMODEM-1K via `fwupdate-fast`, stages to `SD:/system/fw_update.bin` and reboots into bootloader)**:
   ```powershell
   python tools/uart_upload.py --fw build/Debug/fw_update.bin --fast --port COM9
   ```
   *(Omit `--fast` to transfer at `115200` baud; or hold **KEY0** during power-on/reset for SD-less Bootloader UART3 Rescue DFU at `115200`.)*
4. **Wi-Fi OTA via ESP32-C6 Web Studio**:
   - Open `http://stm32-console.local` → **`⚡ OTA`** → upload `build/<Preset>/fw_update.bin` (or ESP32 firmware binary for ESP32-C6 dual-OTA).

### Uploading SDK Apps, C-Scripts, Assets & Diagnostics over UART3
```powershell
# Upload & immediately run a native .bin app or .c script (zero-touch wake via "UPLD!\n")
python tools/uart_upload.py build/Debug/sdk_apps/tetris.bin --port COM9 --run
python tools/uart_upload.py sdk_apps/star_catcher.c --port COM9 --run

# Upload icon + binary in one session
python tools/uart_upload.py sdk_apps/stack_up.bmp build/Debug/sdk_apps/stack_up.bin --port COM9 --run

# SD management & live screenshot capture
python tools/uart_upload.py --ls --port COM9
python tools/uart_upload.py --pull appdata/sram_test/report.txt --port COM9
python tools/uart_upload.py --screenshot shot.bmp --port COM9

# Convert images to 64x64 icon (.bmp), 320x216 wallpaper, or C sprite header (.h)
python tools/img2rgb565.py art.png -o sdk_apps/my_game.bmp --icon --dither
```

---

## 7. Documentation Index

| Document | Contents |
|---|---|
| `README.md` | High-level overview, features, controls, SD card layout |
| `my-stm32-console-rule.md` | Original project rules (language, CubeMX blocks, driver edit protocol) |
| `docs/ROADMAP.md` | Living roadmap — completed milestones, Next, Later, Engineering hygiene |
| `docs/ROADMAP_ESP32_C6.md` | ESP32-C6 companion hardware wiring, architecture, and staged roadmap |
| `docs/PROJECT_REFERENCE.md` | Hardware summary, tasks, syscalls, pitfalls *(check `memory_map.h` / `ROADMAP.md` for latest updates)* |
| `docs/MASTER_PLAN.md` | Consolidated engineering analysis and step plans |
| `doc/C_SCRIPT_MANUAL.md` | Built-in C-Script language specification & API reference |
| `doc/UART_AND_TOOLS_MANUAL.md` | `uart_upload.py`, XMODEM, `img2rgb565.py`, `map_budget.py`, VS Code tasks |
| `docs/architecture/os-platform-guide.md` | Kernel bring-up, MPU, display pipeline, RTOS task architecture |
| `docs/architecture/memory-and-resource-strategy.md` | RAM/CCM/FSMC budget analysis & M0/M1/M2 decisions |
| `docs/architecture/display-driver-strategy.md` | ILI9341 FSMC + DMA2 strategy |
| `docs/architecture/trouble.md` | Post-mortem on why code execution from FSMC SRAM fails |
| `docs/hardware/en.DM00031020.pdf` | STM32F407 Reference Manual (RM0090) |
| `docs/hardware/MCU STM32F407 Development board schematic diagram/` | Board schematic PDF *(advisory — defer to `.ioc` on conflicts)* |

---

## 8. Roadmap Snapshot (from `docs/ROADMAP.md` & `docs/ROADMAP_ESP32_C6.md`)

### Completed Highlights
- 64 KB Bootloader + Wi-Fi/UART3 OTA (`4WFU` + CRC-32, 230400 baud fast negotiation) + `KEY0` Rescue DFU.
- FreeRTOS + MPU 64 KB 0-WS App Sandbox (`APP_RAM`) + 512 KB External SRAM `.ext_bss` + LVGL 128 KB pool in External SRAM (M0, M1, M2-a).
- SDK v4 ABI (syscalls 1–51, RNG, gamepad analog sticks, keyboard events, file/dir API, EEPROM/W25Q, DMA blit, temp sensors, ESP32 Game HUD, VS1053 RT-MIDI & audio tracks) + 9 playable games & test apps.
- Built-in C-Script VM + on-device SD File Manager & Code Editor + interactive USART3 CLI (`uart_cli.c`).
- VS1053 audio driver, background SD Music Player (albums, ID3, modes, multimedia keys), audio service (EQ/volume/system sounds in EEPROM), RT-MIDI game sequencer, and Internet Radio (`ESP32-C6` → `USART6` → `MM_EXT_RADIO_BUF` → `VS1053`).
- ESP32-C6 Companion (ST7789 3-page HUD + Game HUD + WS2812, Wi-Fi 6, SNTP RTC sync, Open-Meteo Weather, Idle Screensaver, Web Studio SPA with editor/autocomplete/gamepad/screenshot/audio remote/OTA).
- 4-page swipeable Home Dashboard (`Launcher`, `Widgets` [Weather/Calendar/SpeedTest/Timer], `Media` [Music/Radio/Sound/Visualizer], `Office` [Notes/Todo/Calculator/Pomodoro]).
- W25Q128 15 MB LittleFS filesystem + atomic `/kv` Key-Value store + `SD ↔ Flash` copy bridge (`Core/Src/flash_fs.c`, CLI `flash ...`, strictly isolated from the 1 MB SDK Flash partition).
- Pinned W25Q128 Games & Assets Library (`Flash:/games/*.bin`, `.c`, `.bmp`, `res:` assets): SD-independent launch (`AppLoader_LoadAndRunFromFlash` / `LoadAndRunScriptFromFlash`), on-device Pin/Unpin (`Pin W25Q` mode + long-press, `FL` tile badge), and CLI `flash games|pin|unpin|run`.

### Next Priorities
- [~] **Architecture portability & hardware-capability revision**: Phase 1 done (`board_config.h`, `board_caps.h/.c`, UI split into modular `ui_*.c`, zero-warning build, synced docs); next: Phase 2 (`bsp/` adapters) & Phase 3 (MCU migration guide).
- [ ] **Context-Aware Screensaver & Dual-Screen ESP32-C6 Idle Modes**: suppress screensaver during active Visualizer/Timer/Pomodoro/SpeedTest; offload Radio live spectrum/effects & SD Music animated visuals + WS2812 sync to ESP32-C6 ST7789 (see `docs/ROADMAP.md`).

### Later / Engineering Hygiene
- [ ] **VS1053 extras**: VLSI patch package (FLAC + fixes), voice recorder.
- [ ] **ESP32-C6 E5**: BLE 5 gamepad/keyboard bridge, ESP-NOW wireless multiplayer, Google Calendar event sync.
- [ ] **System extras**: per-screen wallpapers, USB hub / USB MSC device mode, TE sync, Ethernet + LwIP, app GPIO API activation, relocatable modules/overlays, UART link multiplayer.
- [ ] **Tooling & QA**: `cppcheck` / `clang-tidy` static analysis and host-side unit tests for game logic.
