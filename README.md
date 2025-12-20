# NodeMCU IoT Control Server

A comprehensive web-controlled IoT device built on ESP8266 (NodeMCU) featuring real-time WebSocket communication, IR remote control, RGB LED management, LED matrix text display, and distance sensing.

## Features

- **Web Control Panel**: Centralized dashboard to manage all device features
- **IR Remote Control**: Send and receive infrared commands with persistent storage
- **RGB LED Control**: Fixed color selection or automatic jet colormap animation
- **LED Matrix Display**: Scrolling text on 4x MAX7219 LED matrices
- **Distance Sensing**: Real-time VL53L0X Time-of-Flight sensor measurements via WebSocket
- **Real-time Updates**: WebSocket server for instant data streaming
- **Persistent Storage**: LittleFS-based IR command storage (10 slots)
- **mDNS Support**: Access device at `esp8266.local`

## Hardware Requirements

- **Microcontroller**: NodeMCU v2 (ESP8266)
- **LED Matrix**: 4x MAX7219 devices (FC16 hardware)
- **RGB LED**: Common cathode RGB LED
- **IR Components**: IR receiver and transmitter modules
- **Distance Sensor**: VL53L0X Time-of-Flight sensor
- **Connections**:
  - Matrix SPI: D5 (CLK), D7 (DATA), D8 (CS)
  - RGB LED: D1 (Green), D2 (Red), D3 (Blue)
  - IR Receiver: D6
  - IR Transmitter: D0
  - Distance Sensor I2C: D3 (SDA), D4 (SCL)

## Software Setup

### Required Libraries

Install these libraries via Arduino Library Manager:

- WebSocketsServer
- MD_MAX72xx
- IRremoteESP8266
- ArduinoJson
- VL53L0X

Built-in libraries (ESP8266 core):
- ESP8266WiFi
- ESP8266WebServer
- ESP8266mDNS
- LittleFS
- Wire

### WiFi Configuration

Edit the top of `HelloServer.ino` to set your WiFi credentials:

```cpp
#define STASSID "your_ssid"
#define STAPSK "your_password"
```

## Build and Upload

### Using Arduino CLI

```bash
# Compile
arduino-cli compile --fqbn esp8266:esp8266:nodemcuv2 HelloServer

# Upload (adjust port as needed)
arduino-cli upload --fqbn esp8266:esp8266:nodemcuv2 --port /dev/ttyUSB0 HelloServer
```

### Using Arduino IDE

1. Open `HelloServer.ino` in Arduino IDE
2. Select Board: `NodeMCU 1.0 (ESP8266-12E)`
3. Select Port: Your USB port
4. Click Upload

## Web API Endpoints

### Control Panel
- **GET** `/` - Main dashboard with links to all features

### IR Control
- **GET** `/ir_control` - IR command interface
- **POST** `/ir_control` - Send IR command from slot
- **GET/POST** `/ir_commands` - Manage IR command storage (slots 0-9)
- **GET** `/ir_receiver` - IR receiver with save wizard

### LED Control
- **GET/POST** `/pick_color` - RGB LED control (fixed color or jet animation)
- **GET/POST** `/show_text` - Display scrolling text on matrix
- **GET/POST** `/set_delay` - Adjust text scroll speed (1-1000ms)

### Sensors
- **GET** `/distance` - Real-time distance sensor display

### Utilities
- **GET** `/gif` - Random-colored GIF generator
- **GET** `/inline` - Health check endpoint

## WebSocket Server

**Port**: 81

### Message Format

**Distance Sensor Data:**
```json
{
  "type": "distance",
  "mm": 150,
  "cm": 15.0,
  "ready": true,
  "error": false,
  "timestamp": 12345678
}
```

**IR Receiver Data:**
```json
{
  "protocol": "NEC",
  "code": "0x1234ABCD",
  "bits": 32,
  "timestamp": 12345678
}
```

## Naming Conventions

This project follows these naming conventions for consistency and maintainability:

### C++ Code Conventions

#### Variables

- **Global variables**: `camelCase` with descriptive names
  - Examples: `scrollDelay`, `lastDistance`, `newMessageAvailable`
  - Avoid single letters except for loop counters (`i`, `j`, `k`)

- **Constants**: `UPPER_SNAKE_CASE`
  - Examples: `MAX_DEVICES`, `MESG_SIZE`, `PIN_GREEN`
  - Pin definitions: `PIN_<FUNCTION>` (e.g., `PIN_IR_RECV`)

- **Local variables**: `camelCase`
  - Keep names concise but meaningful
  - Example: `delayValue`, `distanceData`

#### Functions

- **Handler functions**: `handle<Feature>` (PascalCase prefix)
  - Examples: `handleDistance()`, `handleIRReceiver()`, `handlePickColor()`

- **Helper functions**: `<verb><Noun>` (camelCase)
  - Examples: `parseHexColor()`, `updateJetColorAnimation()`, `broadcastDistanceData()`

- **Initialization functions**: `init<Component>`
  - Examples: `initVL53LXX()`, `initMatrix()`

#### Files

- **Main sketch**: `HelloServer.ino` (PascalCase)
- **Web files**: served dynamically, no separate files
- **Configuration**: `CLAUDE.md` for AI guidance, `README.md` for documentation

#### HTML/CSS/JavaScript Elements

- **IDs**: `kebab-case` (lowercase with hyphens)
  - Examples: `status-dot`, `distance-box`, `color-picker`

- **Classes**: `kebab-case`
  - Examples: `.container`, `.distance-label`, `.send-btn`

- **Data attributes**: `data-<name>` (lowercase)
  - Examples: `data-slot`, `data-protocol`

### Commenting Conventions

- **Function comments**: Brief description before function signature
  ```cpp
  // Handles IR control page - lists saved commands and sends them
  void handleIRControl() { ... }
  ```

- **Complex logic**: Inline comments explaining "why", not "what"
  ```cpp
  // Non-blocking async distance measurement to avoid freezing main loop
  if (millis() - lastReadTime >= DISTANCE_READ_INTERVAL) { ... }
  ```

- **TODO comments**: Use `// TODO:` format with context
  ```cpp
  // TODO: Add EEPROM rotation for command history
  ```

## Project Structure

```
HelloServer/
├── HelloServer.ino      # Main sketch with all features
├── README.md            # English documentation
├── README.pt-br.md      # Portuguese documentation
└── CLAUDE.md            # AI assistant guidance
```

## JSON Storage Format

### IR Commands File (`/ir_commands.json`)

```json
{
  "commands": [
    {
      "protocol": "NEC",
      "code": "0x1234ABCD",
      "bits": 32,
      "description": "TV Power"
    },
    null,
    null,
    ...
  ]
}
```

## Troubleshooting

### WiFi Connection Issues
- Verify SSID and password in code
- Check WiFi signal strength
- Restart the device

### LED Matrix Not Displaying
- Verify SPI pin connections (D5, D7, D8)
- Check if `MD_MAX72xx` library is installed
- Ensure 4 MAX7219 devices are properly daisy-chained

### Distance Sensor Not Working
- Verify I2C connections (D3=SDA, D4=SCL)
- Check VL53L0X I2C address: 0x29
- Monitor Serial output for initialization messages

### WebSocket Connection Fails
- Ensure WebSocket server is running (port 81)
- Check firewall settings
- Verify hostname/IP is accessible

## Performance Tips

- Text scrolling uses non-blocking state machine for responsive UI
- Distance sensor reads asynchronously at 100ms intervals
- WebSocket broadcasts only send when new data is available
- LittleFS commands are fast but don't block the main loop

## Future Enhancements

- [ ] Command scheduling/automation
- [ ] EEPROM-based command history
- [ ] OTA firmware updates
- [ ] Additional sensor support
- [ ] Mobile app interface

## License

This project is provided as-is for educational and personal use.

## Support

For questions or issues, refer to:
- CLAUDE.md for development guidance
- Arduino IDE Serial Monitor for debugging (115200 baud)
- Console logs in web browser DevTools for client-side issues
