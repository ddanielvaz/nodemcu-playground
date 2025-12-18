# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Build and Upload

This is an Arduino project for ESP8266 (NodeMCU). Use the Arduino IDE or arduino-cli:

```bash
# Compile
arduino-cli compile --fqbn esp8266:esp8266:nodemcuv2 HelloServer

# Upload (adjust port as needed)
arduino-cli upload --fqbn esp8266:esp8266:nodemcuv2 --port /dev/ttyUSB0 HelloServer
```

Required board: ESP8266 boards package (`esp8266:esp8266`)

## Required Libraries

- ESP8266WiFi (built-in with ESP8266 core)
- ESP8266WebServer (built-in with ESP8266 core)
- ESP8266mDNS (built-in with ESP8266 core)
- LittleFS (built-in with ESP8266 core)
- MD_MAX72xx (LED matrix driver)
- IRremoteESP8266 (infrared TX/RX)
- ArduinoJson (JSON parsing for IR commands storage)

## Architecture

Single-file Arduino sketch (`HelloServer.ino`) implementing a web-controlled IoT device:

**Hardware interfaces:**
- MAX7219 LED matrix (4 devices, FC16 hardware) via SPI on D5/D7/D8
- RGB LED on D0 (green), D1 (red), D2 (blue) with PWM control
- IR receiver on D4, IR transmitter on D6

**Web server endpoints (port 80, mDNS: esp8266.local):**
- `/` - Control panel with links to all features
- `/ir_control` - Send saved IR commands (GET=UI, POST=send from slot)
- `/pick_color` - RGB LED control with fixed color or jet colormap animation modes
- `/show_text` - Scrolling text display on LED matrix
- `/set_delay` - Adjust scroll speed (1-1000ms)
- `/ir_receiver` - IR receiver page with polling updates and save wizard
- `/ir_commands` - IR commands storage API (GET=list, POST=save to slot 0-9)
- `/gif` - Random-colored GIF generator
- `/inline` - Simple test endpoint

**LittleFS storage:**
- `/ir_commands.json` - Stores up to 10 IR commands with descriptions (max 32 chars)

**Main loop functions:**
- `scrollText()` - State machine for LED matrix text scrolling
- `updateJetColorAnimation()` - RGB LED color cycling when in jet mode
- `handleIRReceiver()` - Logs received IR codes to Serial

## WiFi Configuration

Credentials are defined via macros at the top of the file:
```cpp
#define STASSID "your_ssid"
#define STAPSK "your_password"
```
