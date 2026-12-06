# Roadmap

Single living list of planned work. Analysis behind items: [MASTER_PLAN.md](MASTER_PLAN.md), [architecture/memory-and-resource-strategy.md](architecture/memory-and-resource-strategy.md).
Legend: `[x]` done · `[~]` in progress · `[ ]` planned.

## Done — safety, SDK v2/v3 & games

- [x] Memory step M0: `memory_map.h`, linker reservation of the app sandbox, heap overlap fix, buffer validation, sandbox stack inside the sandbox (step 1); project-owned linker script, SVCall priority 14 after scheduler start, `svc 0` only from MSP (step 2); syscall gate (step 3); task-per-launch lifecycle, fault containment, KEY3 kill (step 4); MPU narrowing + crash test cases (step 5).
- [x] Memory step M1 (CCM rebalance, step 6): FreeRTOS internal heap (`ucHeapInternal`, 15 KB) and `g_dir_cache` (4.4 KB) moved to CCM RAM.
- [x] Syscall gate for blocking calls: `save/load_state`, `sys_sleep_ms`, `sys_lcd_blit`, file API (SVC 31–38), and EEPROM / W25Q flash APIs (SVC 40–44).
- [x] Games launcher with icon tiles, built-in Arkanoid (ROM app built from `sdk_apps/arkanoid.c`), "Set as wallpaper" in the BMP viewer.
- [x] SDK v2 part 1: `console_abi.h`, gamepad / mouse / info syscalls, `sys_sleep_ms`.
- [x] SDK v2 part 2: app header (`SDK_AppHeader_t`) + CRC-32 (`sdk_apps/sdk_app_crc.cmake`), `app_main()` runtime (`sdk_runtime.c`), CMake build of all apps (`sdk_apps/console_sdk_app.cmake`).
- [x] SDK v2 part 3: file API (SVC 31–38) with per-app SD namespace (`SD:/appdata/<name>/` and `res:` → `SD:/games/<name>/`).
- [x] SDK v2 part 4: EEPROM window (`0x80..0xFF`) and W25Q partition (SVC 40–44).
- [x] SDK v2 part 5 (API v3): hardware RNG (`sys_random`), input snapshot (`sys_input_get_state`), LCD blit (`sys_lcd_blit`), note sequences (`sys_audio_play`), GPIO skeleton.
- [x] SDK game helpers (`sdk_frame_sync` frame pacing, `SDK_Input_t` with DAS/ARR auto-repeat) + games: Snake (`snake.c`), Tetris rewrite (`tetris.c`), Arkanoid rewrite (`arkanoid.c`), Space Invaders (`invaders.c`), Flappy Bird (`flappy.c`), Pac-Man (`pacman.c`), and Lode Runner (`loderunner.c`).
- [x] IWDG for the kernel (`MX_IWDG_Init`, refreshed in `StartDefaultTask` and during app load/fault handling).
- [x] FreeRTOS runtime statistics via 32-bit `TIM5` (`configGENERATE_RUN_TIME_STATS = 1`) + live CPU load & free heap display in SysInfo.

- [x] Non-blocking LCD flush (`DMA2_Stream0` IRQ → `lv_disp_flush_ready` with a single 320×40 buffer in `MM_EXT_LVGL_DRAW_BUF`, configurable via `LVGL_PORT_USE_DMA_IT`).
- [x] DMA fill for SVC 5/12 (`lcdFillConstantDMA`: mem-to-mem with fixed source for ≥ 256 pixels).
- [x] Gamepad & Keyboard SDK expansion: analog sticks (`left_x/y`, `right_x/y`), `SDK_PAD_L3/R3`, and raw 8-byte HID report in `SDK_GamepadState_t`; raw keyboard press/release event queue via `sys_get_key_event` (SVC 22).
- [x] Built-in C-Script interpreter (`Core/Src/script_engine.c`): executes `/games/*.c` and SD Explorer `.c` scripts in unprivileged `SandboxTask` from MCU Flash (0 WS) with source/tokens/symbols/arrays in the 512 KB external SRAM sandbox (`0x68080000`); includes built-in `C-Demo.c` ROM script and `sdk_apps/star_catcher.c`.
- [x] Full external SRAM test (data bus D0..D15 + NBL0/1, address bus A0..A18, 512 KB PRBS-32 March) in `system_post.c` + interactive "Test SRAM" button and SDK API version in SysInfo (`ui_manager.c`) + under-load FSMC DMA/SDIO stress test app (`sdk_apps/sram_test.c`).
- [x] Asset conversion tooling (`tools/img2rgb565.py`: PNG/BMP/JPG → RGB565 C header, `.raw`, `.simg`, or 16-bit `.bmp` icons/wallpapers with optional Bayer dithering), linker map budget analyzer (`tools/map_budget.py`), and debug automation (`.vscode/launch.json` with `add-symbol-file` at `0x20018000` + `.vscode/tasks.json`).
- [x] Upload `.bin` / `.c` / `.bmp` over USART3 (`Core/Src/uart_loader.c` + `tools/uart_upload.py`): supports both zero-touch framed upload (`"UPLD!\n"` auto-wake + IEEE CRC-32 + save to SD + instant RAM launch) and standard XMODEM-CRC / XMODEM-1K via the **UART Rx** tile in Games Hub.
- [x] Screenshot to SD (`SD:/screenshots/shot_NNN.bmp`) and live PC capture (`python tools/uart_upload.py --screenshot shot.bmp`): reads 320×240 GRAM via `ILI9341_MEMORYREAD` (`lcdReadPixelsRGB565`), triggered by `KEY2` long-press, USB keyboard `PrintScreen`/`F12`, Gamepad `Select + R1`, or `--screenshot` over `USART3`.
- [x] Internal MCU temperature sensor (`ADC1` `IN16`/`IN17` with `VREFINT` calibration + overheat alarm) & external 1-Wire `DS18B20` (`PA15`, `Libs/DS18B20`, `Core/Src/temp_sensor.c`), exposed to SDK apps via `sys_get_mcu_temp_deci()` / `sys_get_ext_temp_deci()` (SVC 49) and C-scripts (`temp_mcu()` / `temp_ext()`).
- [x] Settings & EEPROM persistence (`AT24C02` `0x00..0x0B`): 4-point `XPT2046` touchscreen calibration wizard (`Run_Touch_Calibration_Wizard`), gamepad analog stick deadzone configuration (`4..32`), and 4 UI color themes (`Cyber Blue`, `Emerald`, `Retro Amber`, `Synthwave`).
- [x] Interactive Text & C-Script Editor and File Manager in SD Explorer (`Core/Src/ui_manager.c`, `Libs/lvgl_port/lv_port_console.c`): multi-line `lv_textarea` editor (up to 8 KB in `MM_EXT_TEXT_PREVIEW`) with block cursor, USB keyboard navigation (`Up`/`Down`/`Left`/`Right`/`Home`/`End`/`Del`), toggleable on-screen touch `lv_keyboard`, `Save` to SD card, instant `Run` button for `.c` scripts, plus full file & directory operations (`[ + New File... ]` with custom name & supported extension selector `.c`/`.txt`/`.h`/`.md`/`.ini`/`.cfg`, `[ + New Folder... ]` via `f_mkdir`, `[ Rename Current Folder ]`, `[ Delete Empty Folder ]`, file `Rename`, `Copy`, `Move`, `Paste`, and `Delete` with confirmation).
- [x] Multi-page Home Dashboard (`lv_tileview` swipe left/right between 4-tile Launcher page and 4-tile Widgets page), full-screen Weather Station (`UI_SCREEN_WEATHER` with `Open-Meteo` outdoor weather + 3-day forecast via `ESP32-C6`, indoor `DS18B20` & `MCU` temperatures, procedural + SD `.bmp` weather icons), interactive Monthly Calendar (`UI_SCREEN_CALENDAR` synced with NTP/RTC), and 3-stage Network & `USART6` Companion Link SpeedTest (`UI_SCREEN_SPEEDTEST`).
- [x] `ESP32-C6-LCD-1.47` Wi-Fi 6 Companion Co-Processor on `USART6` (`PC6`/`PC7` @ `921600` baud, circular DMA RX + flow-controlled binary streaming): 3-page status HUD + Dual-Screen Game HUD & WS2812 RGB LED API (`SDK_SVC_ESP_CTL` / C-Script `esp_hud_*`, `esp_led`, `weather_temp`), plus **Web Studio (`http://stm32-console.local`)** with SD Explorer, universal editor, inline image viewer, live screen capture, and virtual web gamepad.
- [x] **Idle Screensaver / Desk Weather Clock** (`UI_SCREEN_SCREENSAVER` + `ESP32-C6` `STANDBY WEATHER`): configurable timeout (`Off` / `1m` / `3m` / `5m` / `10m` persisted in `AT24C02` EEPROM v3), tracks keyboard/mouse/touch/gamepad/board-keys + Web Studio activity, shows large `28px` clock, date/weekday, `Open-Meteo` weather (when online) and `DS18B20` + `MCU` temperatures, dims `ESP32-C6` backlight via `STM32:IDLE,1`/`0`, and consumes wake events cleanly via `lv_indev_wait_release()`.
- [x] **Interactive PC Terminal CLI over `USART3`** (`115200` 8N1, alongside `"UPLD!\n"` binary loader; `Core/Src/uart_cli.c`):
  - Human-friendly text shell with 8-entry Up/Down arrow history, `Ctrl+C` / `Ctrl+L` / `clear`, file management (`pwd`, `cd`, `ls`, `mkdir`, `cp`, `mv`, `rm`, `cat`, `rx` XMODEM-CRC/1K), memory & disk report (`df` / `mem`), app control (`run`, `stop`), diagnostics (`sysinfo`, `temp`, `shot`), `fwupdate`, and `reboot`.
  - `esp <status|wifi [ssid pass]|wth|sync|speedtest>` bridge command to query/configure/benchmark the ESP32-C6 companion directly from the PC serial terminal.
- [x] **Firmware Update Architecture (Wi-Fi OTA & Serial Terminal DFU)**:
  - **ESP32-C6 Companion OTA**: `min_spiffs.csv` dual-OTA partition table (`1.9 MB` × 2 slots) + `POST /api/ota/esp32` with live ST7789 progress bar and `⚡ OTA` modal in Web Studio.
  - **STM32F407 Console Bootloader & OTA/UART DFU** (`bootloader/`): 23 KB bare-metal bootloader in Flash Sectors 0–3 (`0x08000000`, 64 KB) with polling SDIO/FatFs + landscape ILI9341 progress UI; validates `SD:/system/fw_update.bin` (`4WFU` header + IEEE `CRC-32` via `tools/pack_fw.py`) before erasing Sectors 4–11 (`0x08010000`, 960 KB); supports Wi-Fi staging from Web Studio (`POST /api/sys/reboot`), `fwupdate` XMODEM-1K CLI / `tools/uart_upload.py --fw`, and `KEY0` SD-less UART3 Rescue DFU.
- [x] **Memory step M2-a (LVGL 128 KB pool in External SRAM + 64 KB 0-WS App Sandbox, SDK API v4)**:
  - Moved LVGL widget heap (`LV_MEM_ADR = 0x68040000`, `128 KB`) to External FSMC SRAM, dropping internal OS `RAM` utilization to ~50% (`32 KB / 64 KB`).
  - Expanded 0-WS internal SRAM `APP_RAM` sandbox from `32 KB` to **`64 KB`** (`0x20010000..0x2001FFFF`: `60 KB` code+data+bss + `4 KB` stack, MPU Region 2 `64 KB`), doubled C-Script VM capacity (`4096` tokens, `384` idents, `64` functions), and preserved transparent loader compatibility with legacy SDK v1–v3 `.bin` binaries linked at `0x20018000`.

- [x] Widget Tile #4: `Timer` app with persistent Stopwatch state (Start/Pause, Reset, 4 rolling Laps) and Countdown Timer with `-1m/-10s/+10s/+1m` controls, completion buzzer/RGB LED, and ESP32-C6 Game HUD telemetry.

## Next

- [ ] Office screen (`Notes`, `Todo`, and related productivity tools) with its own 4-tile workspace.
- [ ] Pinned W25Q128 Games & Assets Library (`16 MB SPI Flash`, SD-independent) -- postponed:
  - Current Games Hub remains SD-based: built-in games plus `.bin` / `.c` files and optional BMP icons from `SD:/games`.
  - Initial pinning prototype did not appear in the Hub and caused a system reset/lost USB keyboard on one game, so all pin action and startup paths are disabled.
  - Before re-enabling, validate catalog persistence, non-overlapping W25Q regions, shared external-SRAM buffers, SPI write/erase timing, and failure recovery independently of Games UI.
- [x] UART3 OTA baud negotiation: keep interactive CLI/debug at `115200`, request a temporary `230400` XMODEM mode with an explicit PC/console handshake, and restore `115200` after success, timeout, or failure.
- [~] Architecture portability & hardware-capability revision:
  - [x] Phase 1 — audit, warning-free hygiene, product config & UI modularization: consolidated board constants/EEPROM offsets/SD paths/compile flags into `Core/Inc/board_config.h`, added runtime hardware capability discovery (`Core/Inc/board_caps.h`, `Core/Src/board_caps.c`, exposed via CLI `sysinfo`), decomposed monolithic `Core/Src/ui_manager.c` (6.6k LOC) into focused screen modules (`ui_manager.c`, `ui_files.c`, `ui_games.c`, `ui_media.c`, `ui_widgets.c`, `ui_settings.c` + `ui_internal.h`), fixed remaining compiler warnings, and synced `PROJECT_REFERENCE.md` / `README.md` / `ROADMAP_ESP32_C6.md`.
  - [ ] Phase 2 — separate board support from portable OS/services/apps: move MCU/HAL-specific code, pin maps, memory layout, DMA constraints, clock/peripheral setup, and BSP calls behind `board/` or `bsp/` adapters with explicit degradable peripheral contracts.
  - [ ] Phase 3 — produce an MCU migration guide with required adapter APIs and validation checklist for display init/window drawing, UART debug/CLI, block storage, input polling/events, RTC/time, audio, companion link, and firmware update.

## Later

- [~] Audio: centralized `VS1053` MP3/WAV/MIDI/Ogg/FLAC audio decoder module on STM32 console (SPI + DREQ/XDCS/XCS pins, stereo 3.5mm jack / line-out):
  - [x] Hardware link & driver (`Libs/VS1053`): `SPI2` (`PB13` SCK, `PC3` MOSI, `PC2` MISO via header `P19`), `PB12` XCS, `PC0` XDCS, `PC13` DREQ, `PA2` XRESET (header `P15`, CAN2/RS-485 jumpers removed); hardware + soft reset, RT-MIDI boot-mode fix, `SCI_CLOCKF` 3.0x with SPI 1.3 → 5.25 MHz, volume, sine test; CLI `snd [info|init|test [hz] [sec]|vol <l> [r]]`. Module SD slot unused; `PC6` (`USART6_TX` to ESP32) left unconnected. Use 3-pole stereo headphones/speakers on `SPK` (a 4-pole TRRS headset loses ground and cancels mono audio).
  - [x] SD playback (`Core/Src/audio_player.c`): background `AudioPlayer` task (2 KB stack in CCM, 2 KB read buffer + `FIL` in ext SRAM `MM_EXT_AUDIO_BUF`), `SPI2_TX` DMA on `DMA1 Stream4` in DREQ-paced 32-byte bursts, bus mutex shared with SCI access, datasheet end-of-file / `SM_CANCEL` handling; CLI `snd play <file>|stop|pause|status`, `snd diff on|off` (SM_DIFF for TRRS headsets); SD-Card file menu shows Play / Pause / Stop for audio files. Verified with 192 kbps MP3; WAV must be 8/16-bit PCM (24-bit is not supported by VS1053).
  - Plan (agreed): the VS1053 decodes one stream at a time, so a single owner wins by priority **game > music player > system sounds**; a game with audio pauses the music and resumes it on exit.
  - [x] Step 1 — audio service (`Core/Src/audio_service.c`): volume 0–100 %, bass (0–15 dB < 100 Hz) and treble (−8..+7 × 1.5 dB > 3 kHz) via `SCI_VOL` / `SCI_BASS`, persisted in its own EEPROM block (`0x20`, magic + checksum); system sounds `Off` / `Buzzer` / `Speaker` (speaker = VS1053 when idle, buzzer while music plays): `Beeper_Click` / `Beeper_ErrorAlert` / `Beeper_BootMelody` go through a hook, the player synthesizes click / error / notify as a 16 kHz WAV stream (no RAM buffers, no files); Settings → **Sound** screen (−/+ rows, mode, Test) and CLI `snd vol|bass|treble|sys`.
  - [x] Step 2 — **Media** home page (third swipe page: Music, Sound settings, Radio / More placeholders) with a **Music** player screen: folder playlist in directory order, Prev (restart after 3 s) / Play-Pause / Next / Stop, play modes Normal / Repeat all / Repeat one / Shuffle (saved in the audio EEPROM block) with auto-advance, ID3v2 title/artist (file name fallback when the UI font lacks the glyphs), progress bar and duration estimate, ♪ indicator in the status bar, now-playing line on the screensaver; CLI `snd next|prev|mode` and `ui <screen>` (switch console screens from the PC for diagnostics).
  - [x] Step 3 — `sys_audio_*` for SDK games via VS1053 **RT-MIDI** (`Libs/VS1053/rtmidi1053b.h` VLSI plugin via `SCI_AIADDR=0x0050`): `sys_audio_play` / `sys_audio_stop` / `sys_audio_is_playing` run a background 16-channel MIDI note sequencer in `AudioPlayerTask` (auto-fallback to buzzer when VS1053 is absent or a game MP3 plays); `SDK_SVC_AUDIO_CTL` (SVC 51) exposes `sys_midi_available`, `sys_midi_program`, `sys_midi_bank_program`, `sys_midi_note_on/off`, `sys_midi_cc`, `sys_midi_all_off`, and `sys_audio_play_file` (`res:` MP3/MIDI tracks); C-Script bindings (`midi_available`, `midi_prog`, `midi_note`, `midi_cc`, `midi_off`, `audio_stop`) + Web Studio autocomplete; owner priority **game > music player > system sounds** (playing music pauses and seeks back on game exit). Optional later: software PCM mixer (4 ch, 22 kHz, MOD music).
  - [x] Step 4 — Internet radio (`UI_SCREEN_RADIO` on the Media page): station list loaded from editable `SD:/system/radio.cfg` (`Name | http://...`, auto-created with Ukrainian rock/electronic/hit stations + SomaFM MP3 presets if missing), last station index persisted in EEPROM (`audio_service.c`); ESP32-C6 fetches the HTTP MP3 stream and sends Base64-framed 384 B chunks (`ESP32:RAD_B64,<seq>,<crc16>,<b64>`) over `USART6` (921600 baud) with CRC-16 verification, ACK/NAK stop-and-wait retransmit (`STM32:RAD_ACK`/`RAD_NAK`), and flow control (`STM32:RAD_FLOW,0|1`) into a 48 KB external SRAM ring buffer (`MM_EXT_RADIO_BUF`, 16 KB prebuffer = 1 s, 28–40 KB steady cushion) feeding `AudioPlayerTask` → VS1053; CLI `snd radio <url|stop|status>` and `ui radio`.
  - [x] Web Studio Audio/Radio Remote & ESP32 "Now Playing": `STM32:AUD` telemetry + `ESP32:AUD_CTL` RPC (`POST /api/audio`), compact **Audio** panel in Web Studio (Now Playing badge, Prev/Play-Pause/Next/Stop/Mute, volume slider, `SD:/system/radio.cfg` station picker, click-to-play audio files in SD Explorer), live `[MUS]`/`[RAD]` Now Playing line on ESP32-C6 Pages 2 & 3 (and Standby).
  - [ ] Extras: alarm / timer melody on the speaker, VLSI patch package (fixes + FLAC), VLSI spectrum analyzer visualizer, voice recorder (if the module has a mic / line-in).
  - [x] Keyboard multimedia keys: HID interfaces are classified by their report descriptor (`tuh_hid_parse_report_descriptor`), a Consumer Control–only interface is switched to report protocol and handled as media keys (not keyboard / gamepad): volume ±5 % with auto-repeat and on-screen toast (saved 1 s after the last change), mute (status bar indicator, not persisted), play/pause (starts `SD:/Music` when idle), stop, next/prev, "media player" key opens Music.
  - [x] Album folders: Music screen browses `..` / sub-folders / tracks (playlist = one album folder, follows the playing album), idle Play picks the first album under `SD:/Music`. SD names must be Latin: FatFs uses code page 850, so Cyrillic / Romanian long names fall back to unreadable 8.3 names (CLI now accepts bytes >= 0x80 to address them).
  - [x] Robustness: TinyUSB host request-queue waits bounded (~2 ms) in a project copy `Libs/tinyusb_patch/hcd_dwc2.c` (a hung USB device used to spin `InputAudioTask` forever, freezing UI/CLI while music kept playing); console boot sends `GHUD_EXIT` + `IDLE,0` so the ESP32 screen drops stale Game HUD / screensaver; CLI `wdtest` verifies the IWDG reset.
  - Keeps wiring clean: audio decoder is strictly on the console board, only 4 wires remain between STM32 and ESP32.
  - Buzzer stays for hardware POST / fallback error alerts.
- [ ] LittleFS on W25Q128 + VFS (`/sd`, `/flash`); key-value store for settings and saves.
- [~] Wallpapers: single wallpaper from the BMP viewer and UI color themes done; per-screen wallpapers open.
- [ ] USB hub (multiple HID devices); USB MSC device mode to expose the SD card to a PC.
- [ ] TE (tearing effect) sync if the pin is routed on the board.
- [ ] Ethernet + LwIP: upload games over FTP/HTTP (if the PHY is present).
- [ ] Script VM for small apps (Lua / Berry / wasm3 / PicoC).
- [ ] App GPIO API (activate the skeleton) + DS18B20 example.
- [ ] Relocatable modules or overlays for apps larger than the sandbox.
- [ ] UART link multiplayer between two consoles.
- [~] Rich LVGL apps: text & C-script editor, Weather Station, Monthly Calendar, and SpeedTest done; Google Calendar event sync open.

## Engineering hygiene

- [x] Release (`-Os`) profile for daily use; Debug with `-Og` (`cmake/gcc-arm-none-eabi.cmake`).
- [x] Map-file analysis script with memory budget checks (`tools/map_budget.py`).
- [x] `-Wextra` for project-owned sources and SDK apps (warning-free build) + `.clang-format` project style (vendor trees excluded via `.clang-format-ignore`).
- [ ] cppcheck / clang-tidy static analysis.
- [x] Firmware version (`CONSOLE_FW_VERSION_STR`) & SDK API version (`SDK_API_VERSION`) shown in SysInfo.
- [ ] Host-side unit tests for game logic.
