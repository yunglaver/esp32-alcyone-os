# Alcyone OS

Alcyone OS is a small keypad-first operating-system shell for an ESP32-S3 button phone. It targets a 240×320 ST7789 display, a 4×4 keypad and an ESP32-S3 with PSRAM.

It includes a Nokia-inspired UI, files browser, Wi-Fi settings, clock, multitap text input, notes, Forgotten Warrior through the J2ME runtime, and an experimental Telegram client.

## Status

This is a hardware-specific hobby project under active development. The Telegram client is experimental and needs the user's own Telegram API credentials. Do not use it as a security-critical client.

## Hardware wiring

The pins are currently fixed in source code:

| Device | ESP32-S3 pins |
| --- | --- |
| ST7789 SCLK | GPIO 12 |
| ST7789 MOSI | GPIO 11 |
| ST7789 RST | GPIO 10 |
| ST7789 DC | GPIO 9 |
| ST7789 CS | GPIO 8 |
| Keypad rows | GPIO 18, 17, 16, 15 |
| Keypad columns | GPIO 7, 6, 5, 4 |

The keypad map is `1–9`, `*`, `0`, `#`, `U`, `D`, `Y`, `N`.

## Controls

| Key | Action |
| --- | --- |
| `Y` | Open Menu, select an item, launch an app, send a message in Telegram |
| `N` | Back; short press in text input deletes one character |
| `U` / `D` | Move selection up / down |
| Hold `N` in a Telegram chat | Return to the dialogs list |
| Hold `#` in Forgotten Warrior | Close the game and return to Games |

## Prerequisites

- ESP-IDF `v5.5.2`
- Python environment installed by ESP-IDF
- ESP32-S3 board with octal PSRAM enabled
- A serial USB connection to the board

The project currently expects two sibling projects in the same parent directory:

```text
ESP32_Projects/
├── alcyone-os/
├── forgotten_warrior_esp32/   # provides forgotten_warrior_runtime
└── ESP32-J2ME/
    └── files/                # FAT storage image source
```

`forgotten_warrior_esp32` supplies the J2ME runtime component. `ESP32-J2ME/files` is packed into the `storage` partition during each build.

## Configuration

Load the ESP-IDF environment, then configure the target and your Telegram credentials:

```bash
cd /path/to/alcyone-os
. "$HOME/esp/esp-idf/export.sh" # or source your local ESP-IDF export script
idf.py set-target esp32s3
idf.py menuconfig
```

In `Alcyone Telegram`, set your own API ID and API hash from <https://my.telegram.org>. Never commit the generated `sdkconfig`: it may contain private values.

## Build, flash and monitor

```bash
cd /path/to/alcyone-os
. "$HOME/esp/esp-idf/export.sh"
idf.py build
idf.py -p /dev/cu.usbmodem101 flash monitor
```

Replace `/dev/cu.usbmodem101` with the serial port of your board. Quit the monitor with `Ctrl+]`.

## Project layout

```text
main/
├── apps/       Native applications: notes, files, Telegram, game bridge
├── assets/     Wallpapers and generated bitmap fonts
├── settings/   Wi-Fi and date/time settings
├── system/     App manager, input, multitap, Wi-Fi and clock services
├── telegram/   MTProto transport, auth, dialog/chat and avatar code
└── ui/         Shared chrome, lists, menu and status bar
docs/           Short architecture notes
```

## Repository hygiene

Build output, IDE metadata, serial logs and local `sdkconfig` files are ignored. The generated files can always be recreated with `idf.py build`.

Before creating a public repository, review the source for local Wi-Fi defaults and replace them with your own non-secret configuration. This repository intentionally does not include build products or Telegram API credentials.
