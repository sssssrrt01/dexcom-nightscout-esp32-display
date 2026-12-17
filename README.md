# Nightscout CGM Display for ESP32 (Native ESP-IDF)

A modular **ESP-IDF (native C)** boilerplate that fetches Dexcom / Nightscout CGM readings over HTTPS and renders a high-contrast blood glucose dashboard on SPI color TFT displays (**ILI9341**, **ST7789**, **ESP32-2432S028R "CYD"**, **LilyGO T-Display**, or custom wiring).

> **Note on Display Stack (`esp_lcd` + LVGL vs `TFT_eSPI`)**
> `TFT_eSPI` is an Arduino C++ library and requires compiling the `arduino-esp32` core as an IDF component. Because this project targets **native ESP-IDF**, it uses Espressif's first-party **`esp_lcd`** panel drivers (`espressif/esp_lcd_ili9341` + built-in `esp_lcd_panel_st7789`) paired with **`LVGL v9`** (`espressif/esp_lvgl_port`) to support the exact same ILI9341 / ST7789 / CYD / T-Display hardware without Arduino dependencies.

---

## Features

- **Nightscout REST API v1 Client** (`main/nightscout_client.c`)
  - Fetches `/api/v1/entries/sgv.json?count=N` for latest SGV, trend direction (`DoubleUp` through `DoubleDown` plus numeric `trend` fallback), delta (with automatic fallback calculation if omitted), device source, and epoch millisecond timestamp.
  - Optionally queries `/api/v1/status.json` at boot to auto-sync display units (`mg/dL` vs `mmol/L`) and target range thresholds.
  - Supports **public sites**, **read-only Access Tokens** (`?token=...`), and **API Secret** authentication (computed locally as SHA-1 via `mbedtls_sha1` in the `api-secret` header).
  - TLS verification using Espressif's built-in root CA bundle (`esp_crt_bundle_attach`) + SNTP time sync (`esp_netif_sntp`).
- **Configurable Glucose Units**
  - Switch between **Auto (from Nightscout)**, **`mg/dL`**, and **`mmol/L`** (`18.0182` conversion factor) via `idf.py menuconfig`.
- **Native `esp_lcd` + LVGL 9 Dashboard** (`main/display_driver.c`, `main/cgm_ui.c`)
  - Out-of-the-box presets for **CYD (`ESP32-2432S028R` ILI9341 & ST7789)**, **LilyGO TTGO T-Display (240x135 ST7789)**, and **Custom SPI TFT**.
  - Color-coded glucose value (urgent low/high red, warning amber, in-range green, stale slate).
  - Crisp vector geometric trend arrows drawn with `lv_line` (supports all 7 Dexcom/Nightscout arrows including 45° and double arrows).
  - History sparkline (`lv_chart`) plotted oldest-to-newest with dynamic Y scaling.
  - Live reading-age ticker (`"Just now"`, `"3m ago"`, `"STALE 12m"`) and LEDC PWM backlight dimming.

---

## Project Layout

```text
├── CMakeLists.txt              # Top-level ESP-IDF project file
├── partitions.csv              # 3 MB factory app partition for Wi-Fi + TLS + LVGL
├── sdkconfig.defaults          # Default Kconfig (FREERTOS_HZ=1000, TLS bundle, LVGL 9 fonts/widgets)
└── main/
    ├── CMakeLists.txt
    ├── idf_component.yml       # Managed dependencies: lvgl/lvgl, esp_lvgl_port, esp_lcd_ili9341
    ├── Kconfig.projbuild       # Menuconfig settings (Wi-Fi, Nightscout, Units, Display presets)
    ├── include/
    │   ├── nightscout_types.h
    │   ├── wifi_manager.h
    │   ├── nightscout_client.h
    │   ├── display_driver.h
    │   └── cgm_ui.h
    ├── main.c                  # Boot sequence & Nightscout polling task
    ├── wifi_manager.c          # Wi-Fi STA + background reconnect + SNTP sync
    ├── nightscout_client.c     # HTTPS GET + SHA-1 auth + cJSON parser
    ├── display_driver.c        # SPI bus + esp_lcd ILI9341/ST7789 + PWM backlight + esp_lvgl_port
    └── cgm_ui.c                # Thread-safe LVGL 9 CGM UI & sparkline chart
```

---

## Prerequisites

- **ESP-IDF v5.2 or newer** (tested against ESP-IDF v5.2–v5.4 APIs)
- Supported ESP32 board (ESP32, ESP32-S3, ESP32-C3, etc.) wired to an ILI9341 or ST7789 SPI TFT display

---

## Setup & Build

1. **Select your ESP32 chip target** (example for standard ESP32 / CYD / TTGO T-Display):

   ```bash
   idf.py set-target esp32
   ```

   *(Use `esp32s3` for ESP32-S3 boards, etc.)*

2. **Configure Wi-Fi, Nightscout URL/auth, units, and display board:**

   ```bash
   idf.py menuconfig
   ```

   Navigate to **`Nightscout ESP32 Display Configuration`**:
   - **Wi-Fi & Time Sync**: Set `Wi-Fi SSID` and `Wi-Fi Password` (2.4 GHz network).
   - **Nightscout API**:
     - Set `Nightscout Base URL` (e.g., `https://your-site.up.railway.app`, without trailing slash).
     - Choose authentication mode (`Access Token (?token=...)` is recommended; create a read-only token in your Nightscout Admin UI).
   - **Glucose Units & Thresholds**: Pick `Auto`, `mg/dL`, or `mmol/L` and customize low/high thresholds.
   - **Display Hardware (`esp_lcd` + LVGL)**: Pick your board preset or `Custom SPI TFT Display`.

3. **Build, flash, and monitor serial logs:**

   ```bash
   idf.py build flash monitor
   ```

   *(On first build, ESP-IDF Component Manager automatically downloads `lvgl/lvgl`, `espressif/esp_lvgl_port`, and `espressif/esp_lcd_ili9341`.)*

---

## Board Pinout Presets

| Preset | Controller | Resolution | SCLK | MOSI | MISO | CS | DC | RST | BL | Gap (X, Y) |
| :--- | :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| **CYD (`ESP32-2432S028R`)** | ILI9341 | 320×240 | 14 | 13 | 12 | 15 | 2 | -1 | 21 | 0, 0 |
| **CYD Dual-USB** | ST7789 | 320×240 | 14 | 13 | 12 | 15 | 2 | -1 | 21 | 0, 0 |
| **LilyGO TTGO T-Display** | ST7789 | 240×135 | 18 | 19 | -1 | 5 | 16 | 23 | 4 | 40, 53 |

---

## Troubleshooting

- **Colors look swapped (blue vs red) or negative:**
  Switch to `Custom SPI TFT Display` in `menuconfig` (using your board's pins) and toggle `Use BGR color element order`, `Invert panel colors`, or `Swap RGB565 high/low bytes`.
- **Image is mirrored or upside-down:**
  Different CYD panel batches occasionally reverse X/Y mirroring; switch to `Custom SPI TFT Display` and flip `Mirror X axis` / `Mirror Y axis`.
- **TLS connection fails on local self-hosted Nightscout:**
  If your Nightscout runs on a local LAN with a self-signed certificate, either use plain `http://` on the trusted LAN or attach a custom PEM certificate (`cert_pem`) in `main/nightscout_client.c`.
- **Want to use Arduino `TFT_eSPI` instead of `esp_lcd` + LVGL?**
  Add `espressif/arduino-esp32` to `main/idf_component.yml`, configure `User_Setup.h` for `TFT_eSPI`, and replace `display_driver.c` / `cgm_ui.c` while keeping `wifi_manager.c` and `nightscout_client.c` unchanged.
