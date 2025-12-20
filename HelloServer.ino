#include <ESP8266WiFi.h>
#include <WiFiClient.h>
#include <ESP8266WebServer.h>
#include <ESP8266mDNS.h>
#include <WebSocketsServer.h>
#include <MD_MAX72xx.h>
#include <IRremoteESP8266.h>
#include <IRrecv.h>
#include <IRsend.h>
#include <IRutils.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <VL53L0X.h>
#include <Wire.h>

#ifndef STASSID
#define STASSID "Davi"
#define STAPSK "81880282"
#endif

#define DNS_NAME "esp8266"

// Define the number of devices we have in the chain and the hardware interface
#define HARDWARE_TYPE MD_MAX72XX::FC16_HW
#define MAX_DEVICES	4

// Pin definition for nodemcu esp-12e
#define CLK_PIN   D5  // or SCK
#define DATA_PIN  D7  // or MOSI
#define CS_PIN    D8  // or SS

// Global message buffers shared by Wifi and Scrolling functions
const uint8_t MESG_SIZE = 125;
const uint8_t CHAR_SPACING = 1;
uint16_t scrollDelay = 100;  // Adjustable scroll delay in ms

char curMessage[MESG_SIZE];
char newMessage[MESG_SIZE];
bool newMessageAvailable = false;

// RGB LED pin aliases (D0=Green, D1=Red, D2=Blue)
const uint8_t PIN_GREEN = D1;
const uint8_t PIN_RED = D2;
// const uint8_t PIN_BLUE = D3;

// Infrared receiver pin
const uint8_t PIN_IR_RECV = D6;

// Infrared emitter pin
const uint8_t PIN_IR_SEND = D0;

// LED mode: 0 = fixed color, 1 = jet colormap animation
uint8_t ledMode = 0;
// Jet colormap animation settings
uint16_t jetAnimationSpeed = 50;  // Animation speed in ms
bool jetAnimationDirection = true;  // true = forward (blue to red), false = reverse

const char* ssid = STASSID;
const char* password = STAPSK;

// Web server
ESP8266WebServer server(80);
// WebSocket server for IR receiver (port 81)
WebSocketsServer webSocket(81);
// SPI hardware interface
MD_MAX72XX mx = MD_MAX72XX(HARDWARE_TYPE, CS_PIN, MAX_DEVICES);
// Infrared receiver
IRrecv irReceiver(PIN_IR_RECV);

// Infrared emitter
IRsend irSender(PIN_IR_SEND);

// Last received IR command storage
String lastIRProtocol = "";
String lastIRCode = "";
uint16_t lastIRBits = 0;
unsigned long lastIRTimestamp = 0;
bool hasReceivedIR = false;  // Flag to indicate at least one IR command was received

// IR commands storage file path
const char* IR_COMMANDS_FILE = "/ir_commands.json";
const uint8_t MAX_IR_COMMANDS = 10;
const uint8_t MAX_DESCRIPTION_LENGTH = 32;

// VL53L0X Time-of-Flight sensor
VL53L0X distanceSensor;
uint16_t lastDistance = 0;  // Last measured distance in mm
bool distanceSensorReady = false;
bool distanceSensorError = false;
const uint32_t DISTANCE_READ_INTERVAL = 100;  // Read every 100ms

// Initializes VL53L0X Time-of-Flight distance sensor via I2C
// I2C pins: SDA=D3(GPIO0), SCL=D4(GPIO2) on ESP8266
void initVL53LXX() {
  Wire.begin(D3, D4);  // SDA on D3, SCL on D4
  delay(100);

  if (!distanceSensor.init()) {
    Serial.println("Failed to detect and initialize VL53L0X!");
    distanceSensorReady = false;
    distanceSensorError = true;
    return;
  }

  distanceSensor.setTimeout(500);
  distanceSensorReady = true;
  distanceSensorError = false;
  Serial.println("VL53L0X sensor initialized successfully");
}

// Non-blocking async distance measurement (call from loop)
// Reads sensor every DISTANCE_READ_INTERVAL milliseconds and broadcasts via WebSocket
void updateDistanceMeasurement() {
  static uint32_t lastReadTime = 0;

  if (!distanceSensorReady) return;

  // Check if it's time to read
  if (millis() - lastReadTime >= DISTANCE_READ_INTERVAL) {
    lastReadTime = millis();

    // Read distance from sensor
    uint16_t distance = distanceSensor.readRangeSingleMillimeters();

    // Check for timeout or error
    if (distanceSensor.timeoutOccurred()) {
      distanceSensorError = true;
      Serial.println("VL53L0X timeout!");
    } else {
      distanceSensorError = false;
      lastDistance = distance;
    }

    // Broadcast distance data to all connected WebSocket clients
    broadcastDistanceData();
  }
}

// Broadcast distance data to all connected WebSocket clients
void broadcastDistanceData() {
  String json = "{\"type\":\"distance\",";
  json += "\"mm\":" + String(lastDistance) + ",";
  json += "\"cm\":" + String(lastDistance / 10.0) + ",";
  json += "\"ready\":" + String(distanceSensorReady ? "true" : "false") + ",";
  json += "\"error\":" + String(distanceSensorError ? "true" : "false") + ",";
  json += "\"timestamp\":" + String(millis()) + "}";
  webSocket.broadcastTXT(json);
}

void scrollDataSink(uint8_t dev, MD_MAX72XX::transformType_t t, uint8_t col)
// Callback function for data that is being scrolled off the display
{
}

uint8_t scrollDataSource(uint8_t dev, MD_MAX72XX::transformType_t t)
// Callback function for data that is required for scrolling into the display
{
  static enum { S_IDLE, S_NEXT_CHAR, S_SHOW_CHAR, S_SHOW_SPACE } state = S_IDLE;
  static char *p;
  static uint16_t curLen, showLen;
  static uint8_t  cBuf[8];
  uint8_t colData = 0;

  // finite state machine to control what we do on the callback
  switch (state)
  {
  case S_IDLE: // reset the message pointer and check for new message to load
    p = curMessage;      // reset the pointer to start of message
    if (newMessageAvailable)  // there is a new message waiting
    {
      strcpy(curMessage, newMessage); // copy it in
      newMessageAvailable = false;
    }
    state = S_NEXT_CHAR;
    break;

  case S_NEXT_CHAR: // Load the next character from the font table
    if (*p == '\0')
      state = S_IDLE;
    else
    {
      showLen = mx.getChar(*p++, sizeof(cBuf) / sizeof(cBuf[0]), cBuf);
      curLen = 0;
      state = S_SHOW_CHAR;
    }
    break;

  case S_SHOW_CHAR: // display the next part of the character
    colData = cBuf[curLen++];
    if (curLen < showLen)
      break;

    // set up the inter character spacing
    showLen = (*p != '\0' ? CHAR_SPACING : (MAX_DEVICES*COL_SIZE)/2);
    curLen = 0;
    state = S_SHOW_SPACE;
    // fall through

  case S_SHOW_SPACE:  // display inter-character spacing (blank column)
    curLen++;
    if (curLen == showLen)
      state = S_NEXT_CHAR;
    break;

  default:
    state = S_IDLE;
  }

  return(colData);
}

void scrollText(void)
{
  static uint32_t	prevTime = 0;

  // Is it time to scroll the text?
  if (millis() - prevTime >= scrollDelay)
  {
    mx.transform(MD_MAX72XX::TSL);  // scroll along - the callback will load all the data
    prevTime = millis();            // starting point for next time
  }
}

// Sets RGB LED color using PWM (values 0-255)
void setRgbColor(uint8_t red, uint8_t green, uint8_t blue) {
  analogWrite(PIN_RED, red);
  analogWrite(PIN_GREEN, green);
  // analogWrite(PIN_BLUE, blue);
}

// Parses a hex color string "#RRGGBB" into red, green, blue values (0-255)
// Returns true on success, false if the string format is invalid
bool parseHexColor(const String& hexColor, uint8_t& red, uint8_t& green, uint8_t& blue) {
  // Check minimum length: "#RRGGBB" = 7 characters
  if (hexColor.length() < 7) {
    return false;
  }
  // Check that it starts with '#'
  if (hexColor.charAt(0) != '#') {
    return false;
  }
  // Extract 2-digit hex values
  red = (uint8_t)strtol(hexColor.substring(1, 3).c_str(), NULL, 16);
  green = (uint8_t)strtol(hexColor.substring(3, 5).c_str(), NULL, 16);
  blue = (uint8_t)strtol(hexColor.substring(5, 7).c_str(), NULL, 16);
  return true;
}

// Controls RGB LED from a hex color string "#RRGGBB"
void rgbLedControl(const String& hexColor) {
  uint8_t red, green, blue;
  if (parseHexColor(hexColor, red, green, blue)) {
    setRgbColor(red, green, blue);
  }
}

// Converts a value (0.0 to 1.0) to RGB using jet colormap
// Jet colormap: blue -> cyan -> green -> yellow -> red
void jetColormap(float value, uint8_t& red, uint8_t& green, uint8_t& blue) {
  // Clamp value to [0, 1]
  if (value < 0.0f) value = 0.0f;
  if (value > 1.0f) value = 1.0f;

  // Jet colormap has 4 segments:
  // 0.00 - 0.25: blue to cyan   (R:0, G:0->255, B:255)
  // 0.25 - 0.50: cyan to green  (R:0, G:255, B:255->0)
  // 0.50 - 0.75: green to yellow (R:0->255, G:255, B:0)
  // 0.75 - 1.00: yellow to red  (R:255, G:255->0, B:0)

  if (value < 0.25f) {
    // Blue to Cyan
    float t = value / 0.25f;
    red = 0;
    green = (uint8_t)(255 * t);
    blue = 255;
  } else if (value < 0.50f) {
    // Cyan to Green
    float t = (value - 0.25f) / 0.25f;
    red = 0;
    green = 255;
    blue = (uint8_t)(255 * (1.0f - t));
  } else if (value < 0.75f) {
    // Green to Yellow
    float t = (value - 0.50f) / 0.25f;
    red = (uint8_t)(255 * t);
    green = 255;
    blue = 0;
  } else {
    // Yellow to Red
    float t = (value - 0.75f) / 0.25f;
    red = 255;
    green = (uint8_t)(255 * (1.0f - t));
    blue = 0;
  }
}

// Sets RGB LED color using jet colormap
// value: 0.0 (blue/cold) to 1.0 (red/hot)
void setJetColor(float value) {
  uint8_t red, green, blue;
  jetColormap(value, red, green, blue);
  setRgbColor(red, green, blue);
}

// Updates jet colormap animation (call from loop)
void updateJetColorAnimation() {
  static uint32_t prevTime = 0;
  static float jetValue = 0.0f;

  if (ledMode != 1) return;  // Only run in jet mode

  if (millis() - prevTime >= jetAnimationSpeed) {
    prevTime = millis();

    // Update jet value based on direction
    float step = 0.01f;
    if (jetAnimationDirection) {
      jetValue += step;
      if (jetValue >= 1.0f) {
        jetValue = 1.0f;
        jetAnimationDirection = false;
      }
    } else {
      jetValue -= step;
      if (jetValue <= 0.0f) {
        jetValue = 0.0f;
        jetAnimationDirection = true;
      }
    }

    setJetColor(jetValue);
  }
}

// Prints WiFi status every 5 seconds (call from loop)
void printWiFiStatus() {
  static uint32_t prevTime = 0;
  const uint32_t interval = 5000;

  if (millis() - prevTime >= interval) {
    prevTime = millis();
    Serial.print("WiFi Status: ");
    if (WiFi.status() == WL_CONNECTED) {
      Serial.print("Connected | IP: ");
      Serial.println(WiFi.localIP());
    } else {
      Serial.println("Disconnected");
    }
  }
}

// Attempts to reconnect to WiFi when disconnected (call from loop)
// Non-blocking: uses state machine to avoid freezing the main loop
void checkWiFiReconnect() {
  static uint32_t lastAttemptTime = 0;
  static uint8_t reconnectAttempts = 0;
  static bool wasConnected = true;
  const uint32_t reconnectInterval = 10000;  // Wait 10 seconds between attempts
  const uint8_t maxAttempts = 5;  // Max attempts before longer delay

  if (WiFi.status() == WL_CONNECTED) {
    // Connected - reset state
    if (!wasConnected) {
      Serial.println("WiFi reconnected successfully!");
      Serial.print("IP address: ");
      Serial.println(WiFi.localIP());
      // Restart mDNS after reconnection
      MDNS.begin(DNS_NAME);
    }
    wasConnected = true;
    reconnectAttempts = 0;
    return;
  }

  // WiFi is disconnected
  if (wasConnected) {
    Serial.println("WiFi connection lost! Starting reconnection...");
    wasConnected = false;
    lastAttemptTime = 0;  // Trigger immediate first attempt
  }

  // Check if it's time for a reconnect attempt
  uint32_t currentInterval = reconnectInterval;
  if (reconnectAttempts >= maxAttempts) {
    currentInterval = 60000;  // Wait 1 minute after max attempts
  }

  if (millis() - lastAttemptTime >= currentInterval) {
    lastAttemptTime = millis();
    reconnectAttempts++;

    Serial.print("WiFi reconnect attempt ");
    Serial.print(reconnectAttempts);
    Serial.println("...");

    WiFi.disconnect();
    WiFi.begin(ssid, password);

    if (reconnectAttempts >= maxAttempts) {
      Serial.println("Max reconnect attempts reached. Waiting 1 minute before retry.");
      reconnectAttempts = 0;  // Reset counter for next cycle
    }
  }
}

// Reads and processes infrared remote control signals (call from loop)
void handleIRReceiver() {
  decode_results irResults;
  if (irReceiver.decode(&irResults)) {
    // Store last received IR command
    lastIRProtocol = typeToString(irResults.decode_type);
    lastIRCode = resultToHexidecimal(&irResults);
    lastIRBits = irResults.bits;
    lastIRTimestamp = millis();
    hasReceivedIR = true;  // Mark that we have valid IR data

    Serial.println("========== IR Signal Received ==========");
    Serial.print("Protocol: ");
    Serial.println(lastIRProtocol);
    Serial.print("Code: 0x");
    Serial.println(lastIRCode);
    Serial.print("Bits: ");
    Serial.println(lastIRBits);
    Serial.print("Raw data: ");
    Serial.println(irResults.value, HEX);
    Serial.println("=========================================");
    Serial.println();

    // Broadcast to all connected WebSocket clients
    broadcastIRData();

    irReceiver.resume();  // Prepare to receive next signal
  }
}

// Broadcast IR data to all connected WebSocket clients (safe: checks flag first)
void broadcastIRData() {
  if (!hasReceivedIR) return;  // Only broadcast if we have valid IR data

  String json = "{\"protocol\":\"" + lastIRProtocol + "\",";
  json += "\"code\":\"" + lastIRCode + "\",";
  json += "\"bits\":" + String(lastIRBits) + ",";
  json += "\"timestamp\":" + String(lastIRTimestamp) + "}";
  webSocket.broadcastTXT(json);
}

// WebSocket event handler for IR receiver
void webSocketEvent(uint8_t num, WStype_t type, uint8_t * payload, size_t length) {
  switch(type) {
    case WStype_DISCONNECTED:
      Serial.printf("[WS] Client %u disconnected\n", num);
      break;
    case WStype_CONNECTED:
      Serial.printf("[WS] Client %u connected\n", num);
      // Send current IR data to newly connected client (if available)
      broadcastIRData();
      break;
    case WStype_TEXT:
      // Client sent text (not used, but could be extended)
      break;
    default:
      break;
  }
}

// Transmits an infrared code using the specified protocol
// protocol: IR protocol type (e.g., NEC, SONY, RC5, RC6, SAMSUNG, LG, etc.)
// code: The IR code to transmit
// bits: Number of bits in the code (protocol-dependent, e.g., 32 for NEC)
void sendIRCode(decode_type_t protocol, uint64_t code, uint16_t bits) {
  Serial.println("========== IR Transmitting ==========");
  Serial.print("Protocol: ");
  Serial.println(typeToString(protocol));
  Serial.print("Code: 0x");
  Serial.println((unsigned long)code, HEX);
  Serial.print("Bits: ");
  Serial.println(bits);

  irSender.send(protocol, code, bits);

  Serial.println("IR code sent!");
  Serial.println("=====================================");
  Serial.println();
}

// Loads IR commands from LittleFS JSON file
// Returns a JSON document with the commands array
JsonDocument loadIRCommands() {
  JsonDocument doc;

  if (!LittleFS.exists(IR_COMMANDS_FILE)) {
    // Create empty array with 10 null slots
    JsonArray commands = doc["commands"].to<JsonArray>();
    for (int i = 0; i < MAX_IR_COMMANDS; i++) {
      commands.add(nullptr);
    }
    return doc;
  }

  File file = LittleFS.open(IR_COMMANDS_FILE, "r");
  if (!file) {
    Serial.println("Failed to open IR commands file");
    JsonArray commands = doc["commands"].to<JsonArray>();
    for (int i = 0; i < MAX_IR_COMMANDS; i++) {
      commands.add(nullptr);
    }
    return doc;
  }

  DeserializationError error = deserializeJson(doc, file);
  file.close();

  if (error) {
    Serial.print("Failed to parse IR commands file: ");
    Serial.println(error.c_str());
    doc.clear();
    JsonArray commands = doc["commands"].to<JsonArray>();
    for (int i = 0; i < MAX_IR_COMMANDS; i++) {
      commands.add(nullptr);
    }
  }

  return doc;
}

// Saves an IR command to a specific slot (0-9)
bool saveIRCommand(uint8_t slot, const String& protocol, const String& code, uint16_t bits, const String& description) {
  if (slot >= MAX_IR_COMMANDS) {
    return false;
  }

  JsonDocument doc = loadIRCommands();
  JsonArray commands = doc["commands"].as<JsonArray>();

  // Create command object
  JsonDocument cmdDoc;
  cmdDoc["protocol"] = protocol;
  cmdDoc["code"] = code;
  cmdDoc["bits"] = bits;

  // Truncate description to max length
  String desc = description.substring(0, MAX_DESCRIPTION_LENGTH);
  cmdDoc["description"] = desc;

  // Replace the slot
  commands[slot] = cmdDoc;

  // Save to file
  File file = LittleFS.open(IR_COMMANDS_FILE, "w");
  if (!file) {
    Serial.println("Failed to open IR commands file for writing");
    return false;
  }

  serializeJson(doc, file);
  file.close();

  Serial.print("Saved IR command to slot ");
  Serial.println(slot);
  return true;
}

// Gets the IR commands as JSON string for API response
String getIRCommandsJSON() {
  JsonDocument doc = loadIRCommands();
  String result;
  serializeJson(doc, result);
  return result;
}

// Handles IR control page - lists saved commands and sends them
void handleIRControl() {
  if (server.method() == HTTP_POST) {
    // Send IR command from a slot
    if (server.hasArg("slot")) {
      int slot = server.arg("slot").toInt();
      if (slot < 0 || slot >= MAX_IR_COMMANDS) {
        server.send(400, F("text/plain"), F("Slot invalido"));
        return;
      }

      JsonDocument doc = loadIRCommands();
      JsonArray commands = doc["commands"].as<JsonArray>();
      JsonVariant cmd = commands[slot];

      if (cmd.isNull() || !cmd.containsKey("protocol")) {
        server.send(400, F("text/plain"), F("Slot vazio"));
        return;
      }

      String protocol = cmd["protocol"].as<String>();
      String codeStr = cmd["code"].as<String>();
      uint16_t bits = cmd["bits"].as<uint16_t>();

      // Convert hex string to uint64_t (remove 0x prefix if present)
      if (codeStr.startsWith("0x") || codeStr.startsWith("0X")) {
        codeStr = codeStr.substring(2);
      }
      uint64_t code = strtoull(codeStr.c_str(), NULL, 16);

      // Convert protocol string to decode_type_t
      decode_type_t protocolType = strToDecodeType(protocol.c_str());
      if (protocolType == UNKNOWN) {
        server.send(400, F("text/plain"), F("Protocolo desconhecido"));
        return;
      }

      sendIRCode(protocolType, code, bits);
      server.send(200, F("text/plain"), F("Comando enviado!"));
    } else {
      server.send(400, F("text/plain"), F("Parametro ausente"));
    }
  } else {
    // Serve the IR control HTML page using chunked response
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, F("text/html"), "");

    // HTML head
    server.sendContent(F("<!DOCTYPE html><html><head><meta charset='UTF-8'>"));
    server.sendContent(F("<meta name='viewport' content='width=device-width, initial-scale=1'>"));
    server.sendContent(F("<title>Controle IR</title><style>"));
    server.sendContent(F("body{font-family:Arial,sans-serif;display:flex;justify-content:center;align-items:center;min-height:100vh;margin:0;padding-top:60px;background:linear-gradient(135deg,#667eea 0%,#764ba2 100%);box-sizing:border-box}"));
    server.sendContent(F(".navbar{position:fixed;top:0;left:0;right:0;height:50px;background:rgba(255,255,255,.95);box-shadow:0 2px 10px rgba(0,0,0,.1);display:flex;align-items:center;padding:0 20px;z-index:100}"));
    server.sendContent(F(".nav-home{display:flex;align-items:center;text-decoration:none;color:#667eea;font-weight:700;font-size:15px;gap:6px}.nav-home:hover{color:#764ba2}"));
    server.sendContent(F(".container{text-align:center;background:#fff;padding:30px;border-radius:15px;box-shadow:0 4px 20px rgba(0,0,0,.2);min-width:320px;max-width:400px}"));
    server.sendContent(F("h1{color:#333;margin-bottom:20px;font-size:1.4em}.icon{font-size:1.8em;margin-bottom:10px}"));
    server.sendContent(F(".cmd-list{text-align:left;margin:15px 0}"));
    server.sendContent(F(".cmd-item{display:flex;align-items:center;justify-content:space-between;padding:12px;margin:8px 0;background:#f8f9fa;border-radius:10px;border:1px solid #eee}"));
    server.sendContent(F(".cmd-info{flex:1;overflow:hidden}"));
    server.sendContent(F(".cmd-slot{font-size:12px;color:#888;margin-bottom:2px}"));
    server.sendContent(F(".cmd-desc{font-size:15px;color:#333;font-weight:500;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}"));
    server.sendContent(F(".cmd-protocol{font-size:11px;color:#667eea;margin-top:2px}"));
    server.sendContent(F(".send-btn{padding:10px 18px;font-size:14px;background:#4CAF50;color:#fff;border:none;border-radius:8px;cursor:pointer;margin-left:10px;white-space:nowrap}"));
    server.sendContent(F(".send-btn:hover{background:#45a049}.send-btn:active{transform:scale(0.95)}"));
    server.sendContent(F(".send-btn:disabled{background:#ccc;cursor:not-allowed}"));
    server.sendContent(F(".no-cmds{color:#999;font-style:italic;padding:20px}"));
    server.sendContent(F(".result{margin-top:15px;padding:10px;border-radius:8px;font-size:14px;min-height:20px}"));
    server.sendContent(F(".result.success{background:#d4edda;color:#155724}.result.error{background:#f8d7da;color:#721c24}"));
    server.sendContent(F("</style></head><body>"));
    server.sendContent(F("<nav class='navbar'><a class='nav-home' href='/'>&#127968; Inicio</a></nav>"));

    // Container
    server.sendContent(F("<div class='container'><div class='icon'>&#128225;</div><h1>Controle IR</h1>"));
    server.sendContent(F("<div class='cmd-list' id='cmdList'>"));

    // Load and display commands
    JsonDocument doc = loadIRCommands();
    JsonArray commands = doc["commands"].as<JsonArray>();
    bool hasCommands = false;

    for (int i = 0; i < MAX_IR_COMMANDS; i++) {
      JsonVariant cmd = commands[i];
      if (!cmd.isNull() && cmd.containsKey("protocol")) {
        hasCommands = true;
        String desc = cmd["description"] | "Sem descricao";
        String protocol = cmd["protocol"].as<String>();

        server.sendContent(F("<div class='cmd-item'><div class='cmd-info'><div class='cmd-slot'>Posicao "));
        server.sendContent(String(i + 1));
        server.sendContent(F("</div><div class='cmd-desc'>"));
        server.sendContent(desc);
        server.sendContent(F("</div><div class='cmd-protocol'>"));
        server.sendContent(protocol);
        server.sendContent(F("</div></div><button class='send-btn' onclick='sendCmd("));
        server.sendContent(String(i));
        server.sendContent(F(")'>Enviar</button></div>"));
      }
    }

    if (!hasCommands) {
      server.sendContent(F("<p class='no-cmds'>Nenhum comando salvo.<br>Use o Receptor IR para salvar comandos.</p>"));
    }

    server.sendContent(F("</div><div class='result' id='result'></div></div>"));

    // JavaScript
    server.sendContent(F("<script>function sendCmd(slot){var r=document.getElementById('result');"));
    server.sendContent(F("r.className='result';r.innerText='Enviando...';"));
    server.sendContent(F("fetch('/ir_control',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'slot='+slot})"));
    server.sendContent(F(".then(function(res){return res.text().then(function(t){return{ok:res.ok,text:t}})})"));
    server.sendContent(F(".then(function(d){r.className='result '+(d.ok?'success':'error');r.innerText=d.text})"));
    server.sendContent(F(".catch(function(e){r.className='result error';r.innerText='Erro: '+e})}</script>"));

    server.sendContent(F("</body></html>"));
    server.sendContent("");
  }
}

void handleRoot() {
  digitalWrite(LED_BUILTIN, 1);
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, F("text/html"), "");

  server.sendContent(F("<!DOCTYPE html><html><head><meta charset='UTF-8'>"));
  server.sendContent(F("<meta name='viewport' content='width=device-width, initial-scale=1'>"));
  server.sendContent(F("<title>ESP8266 - Painel de Controle</title><style>"));
  server.sendContent(F("body{font-family:Arial,sans-serif;margin:0;padding:20px;background:linear-gradient(135deg,#667eea 0%,#764ba2 100%);min-height:100vh}"));
  server.sendContent(F(".container{max-width:600px;margin:0 auto}"));
  server.sendContent(F("h1{color:#fff;text-align:center;text-shadow:2px 2px 4px rgba(0,0,0,.3)}"));
  server.sendContent(F(".subtitle{color:rgba(255,255,255,.8);text-align:center;margin-bottom:30px}"));
  server.sendContent(F(".card{background:#fff;border-radius:10px;padding:20px;margin-bottom:15px;box-shadow:0 4px 15px rgba(0,0,0,.2);transition:transform .2s}"));
  server.sendContent(F(".card:hover{transform:translateY(-3px)}"));
  server.sendContent(F(".card a{text-decoration:none;color:#333;display:block}"));
  server.sendContent(F(".card h2{margin:0 0 10px 0;color:#667eea;font-size:1.3em}"));
  server.sendContent(F(".card p{margin:0;color:#666;line-height:1.5}"));
  server.sendContent(F(".icon{font-size:1.5em;margin-right:10px}"));
  server.sendContent(F("</style></head><body><div class='container'>"));
  server.sendContent(F("<h1>ESP8266 NodeMCU</h1><p class='subtitle'>Painel de Controle</p>"));

  server.sendContent(F("<div class='card'><a href='/ir_control'>"));
  server.sendContent(F("<h2><span class='icon'>&#128225;</span>Controle IR</h2>"));
  server.sendContent(F("<p>Envie comandos infravermelhos salvos. Gerencie seus controles remotos de forma simples.</p></a></div>"));

  server.sendContent(F("<div class='card'><a href='/pick_color'>"));
  server.sendContent(F("<h2><span class='icon'>&#127912;</span>Controle LED RGB</h2>"));
  server.sendContent(F("<p>Controle o LED RGB com dois modos: cor fixa (escolha qualquer cor) ou Jet Colormap (animacao automatica de cores do azul ao vermelho). Ajuste a velocidade da animacao.</p></a></div>"));

  server.sendContent(F("<div class='card'><a href='/show_text'>"));
  server.sendContent(F("<h2><span class='icon'>&#128221;</span>Exibir Texto</h2>"));
  server.sendContent(F("<p>Digite um texto para ser exibido na matriz de LEDs. O texto sera mostrado em rolagem na tela.</p></a></div>"));

  server.sendContent(F("<div class='card'><a href='/set_delay'>"));
  server.sendContent(F("<h2><span class='icon'>&#9201;</span>Velocidade da Rolagem</h2>"));
  server.sendContent(F("<p>Ajuste a velocidade de rolagem do texto na matriz de LEDs. Valores menores resultam em rolagem mais rapida.</p></a></div>"));

  server.sendContent(F("<div class='card'><a href='/gif'>"));
  server.sendContent(F("<h2><span class='icon'>&#127912;</span>Imagem GIF</h2>"));
  server.sendContent(F("<p>Exibe uma imagem GIF com cores aleatorias. Cada acesso gera uma nova combinacao de cores.</p></a></div>"));

  server.sendContent(F("<div class='card'><a href='/ir_receiver'>"));
  server.sendContent(F("<h2><span class='icon'>&#128225;</span>Receptor IR</h2>"));
  server.sendContent(F("<p>Visualize o ultimo comando infravermelho recebido. Util para identificar codigos de controles remotos.</p></a></div>"));

  server.sendContent(F("<div class='card'><a href='/distance'>"));
  server.sendContent(F("<h2><span class='icon'>📏</span>Sensor de Distancia</h2>"));
  server.sendContent(F("<p>Visualize as medidas do sensor VL53L0X em tempo real. WebSocket para atualizacoes rapidas sem polling.</p></a></div>"));

  server.sendContent(F("<div class='card'><a href='/inline'>"));
  server.sendContent(F("<h2><span class='icon'>&#128269;</span>Teste Inline</h2>"));
  server.sendContent(F("<p>Endpoint de teste simples que retorna uma mensagem de texto. Util para verificar se o servidor esta funcionando.</p></a></div>"));

  server.sendContent(F("</div></body></html>"));
  server.sendContent("");
  digitalWrite(LED_BUILTIN, 0);
}

void handlePickColor() {
  if (server.method() == HTTP_POST) {
    // Handle mode and color submission
    if (server.hasArg("mode")) {
      String mode = server.arg("mode");
      if (mode == "fixed") {
        ledMode = 0;
        if (server.hasArg("color")) {
          String color = server.arg("color");
          Serial.print("Fixed color mode, color: ");
          Serial.println(color);
          rgbLedControl(color);
          server.send(200, "text/plain", "Modo cor fixa ativado: " + color);
        } else {
          server.send(200, "text/plain", "Modo cor fixa ativado");
        }
      } else if (mode == "jet") {
        ledMode = 1;
        if (server.hasArg("speed")) {
          int speed = server.arg("speed").toInt();
          if (speed >= 10 && speed <= 500) {
            jetAnimationSpeed = speed;
          }
        }
        Serial.print("Jet colormap mode, speed: ");
        Serial.println(jetAnimationSpeed);
        server.send(200, "text/plain", "Modo Jet Colormap ativado, velocidade: " + String(jetAnimationSpeed) + " ms");
      } else {
        server.send(400, "text/plain", "Modo invalido");
      }
    } else if (server.hasArg("color")) {
      // Legacy support: just color without mode
      ledMode = 0;
      String color = server.arg("color");
      Serial.print("Color selected: ");
      Serial.println(color);
      rgbLedControl(color);
      server.send(200, "text/plain", "Cor recebida: " + color);
    } else {
      server.send(400, "text/plain", "Parametro ausente");
    }
  } else {
    // Serve the color picker HTML page using chunked response
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, F("text/html"), "");

    server.sendContent(F("<!DOCTYPE html><html><head><meta charset='UTF-8'>"));
    server.sendContent(F("<meta name='viewport' content='width=device-width, initial-scale=1'>"));
    server.sendContent(F("<title>Controle LED RGB</title><style>"));
    server.sendContent(F("body{font-family:Arial,sans-serif;display:flex;justify-content:center;align-items:center;min-height:100vh;margin:0;padding-top:60px;background:linear-gradient(135deg,#667eea 0%,#764ba2 100%);box-sizing:border-box}"));
    server.sendContent(F(".navbar{position:fixed;top:0;left:0;right:0;height:50px;background:rgba(255,255,255,.95);box-shadow:0 2px 10px rgba(0,0,0,.1);display:flex;align-items:center;padding:0 20px;z-index:100}"));
    server.sendContent(F(".nav-home{display:flex;align-items:center;text-decoration:none;color:#667eea;font-weight:700;font-size:15px;gap:6px}.nav-home:hover{color:#764ba2}"));
    server.sendContent(F(".container{text-align:center;background:#fff;padding:30px;border-radius:15px;box-shadow:0 4px 20px rgba(0,0,0,.2);max-width:400px;width:90%}"));
    server.sendContent(F("h1{color:#333;margin-bottom:25px}"));
    server.sendContent(F(".mode-selector{display:flex;justify-content:center;gap:10px;margin-bottom:25px}"));
    server.sendContent(F(".mode-btn{padding:12px 25px;font-size:16px;border:2px solid #667eea;background:#fff;color:#667eea;border-radius:25px;cursor:pointer;transition:all .3s}"));
    server.sendContent(F(".mode-btn.active{background:#667eea;color:#fff}"));
    server.sendContent(F(".mode-btn:hover{background:#764ba2;color:#fff;border-color:#764ba2}"));
    server.sendContent(F(".panel{display:none;padding:20px;border:1px solid #eee;border-radius:10px;margin-bottom:20px}"));
    server.sendContent(F(".panel.active{display:block}"));
    server.sendContent(F("input[type='color']{width:120px;height:120px;border:none;cursor:pointer;border-radius:10px}"));
    server.sendContent(F("input[type='range']{width:100%;margin:15px 0}"));
    server.sendContent(F(".speed-label{font-size:14px;color:#666}"));
    server.sendContent(F(".jet-preview{height:30px;border-radius:5px;background:linear-gradient(to right,#00f,#0ff,#0f0,#ff0,#f00);margin:15px 0}"));
    server.sendContent(F("button.send-btn{margin-top:15px;padding:15px 40px;font-size:18px;background:#4CAF50;color:#fff;border:none;border-radius:8px;cursor:pointer;transition:background .3s}"));
    server.sendContent(F("button.send-btn:hover{background:#45a049}"));
    server.sendContent(F("#result{margin-top:15px;font-size:16px;color:#666;min-height:24px}"));
    server.sendContent(F(".current-mode{font-size:14px;color:#888;margin-bottom:20px}"));
    server.sendContent(F("</style></head><body>"));
    server.sendContent(F("<nav class='navbar'><a class='nav-home' href='/'>&#127968; Inicio</a></nav>"));
    server.sendContent(F("<div class='container'><h1>Controle LED RGB</h1>"));
    server.sendContent(F("<p class='current-mode'>Modo atual: <strong id='currentMode'>"));
    server.sendContent(ledMode == 0 ? F("Cor Fixa") : F("Jet Colormap"));
    server.sendContent(F("</strong></p>"));

    // Mode selector buttons
    server.sendContent(F("<div class='mode-selector'>"));
    server.sendContent(F("<button class='mode-btn"));
    if (ledMode == 0) server.sendContent(F(" active"));
    server.sendContent(F("' id='btnFixed' onclick='selectMode(\"fixed\")'>Cor Fixa</button>"));
    server.sendContent(F("<button class='mode-btn"));
    if (ledMode == 1) server.sendContent(F(" active"));
    server.sendContent(F("' id='btnJet' onclick='selectMode(\"jet\")'>Jet Colormap</button></div>"));

    // Fixed color panel
    server.sendContent(F("<div class='panel"));
    if (ledMode == 0) server.sendContent(F(" active"));
    server.sendContent(F("' id='panelFixed'><p>Escolha uma cor para o LED:</p>"));
    server.sendContent(F("<input type='color' id='colorPicker' value='#ff0000'></div>"));

    // Jet colormap panel
    server.sendContent(F("<div class='panel"));
    if (ledMode == 1) server.sendContent(F(" active"));
    server.sendContent(F("' id='panelJet'><p>Animacao de cores estilo Jet Colormap</p>"));
    server.sendContent(F("<div class='jet-preview'></div><p class='speed-label'>Velocidade: <span id='speedValue'>"));
    server.sendContent(String(jetAnimationSpeed));
    server.sendContent(F("</span> ms</p><input type='range' id='speedSlider' min='10' max='500' value='"));
    server.sendContent(String(jetAnimationSpeed));
    server.sendContent(F("' oninput='updateSpeedLabel()'>"));
    server.sendContent(F("<p class='speed-label'>Rapido &lt;---&gt; Lento</p></div>"));

    server.sendContent(F("<button class='send-btn' onclick='sendSettings()'>Aplicar</button>"));
    server.sendContent(F("<p id='result'></p></div>"));

    // JavaScript
    server.sendContent(F("<script>var currentMode='"));
    server.sendContent(ledMode == 0 ? F("fixed") : F("jet"));
    server.sendContent(F("';function selectMode(m){currentMode=m;"));
    server.sendContent(F("document.getElementById('btnFixed').classList.toggle('active',m==='fixed');"));
    server.sendContent(F("document.getElementById('btnJet').classList.toggle('active',m==='jet');"));
    server.sendContent(F("document.getElementById('panelFixed').classList.toggle('active',m==='fixed');"));
    server.sendContent(F("document.getElementById('panelJet').classList.toggle('active',m==='jet')}"));
    server.sendContent(F("function updateSpeedLabel(){document.getElementById('speedValue').innerText=document.getElementById('speedSlider').value}"));
    server.sendContent(F("function sendSettings(){var b='mode='+currentMode;"));
    server.sendContent(F("if(currentMode==='fixed'){b+='&color='+encodeURIComponent(document.getElementById('colorPicker').value)}"));
    server.sendContent(F("else{b+='&speed='+document.getElementById('speedSlider').value}"));
    server.sendContent(F("fetch('/pick_color',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:b})"));
    server.sendContent(F(".then(function(r){return r.text()}).then(function(d){document.getElementById('result').innerText=d;"));
    server.sendContent(F("document.getElementById('currentMode').innerText=currentMode==='fixed'?'Cor Fixa':'Jet Colormap'})"));
    server.sendContent(F(".catch(function(e){document.getElementById('result').innerText='Erro: '+e})}</script></body></html>"));
    server.sendContent("");
  }
}

void handleShowText() {
  if (server.method() == HTTP_POST) {
    if (server.hasArg("text")) {
      String text = server.arg("text");
      Serial.print("Text received: ");
      Serial.println(text);
      text.toCharArray(newMessage, MESG_SIZE);
      newMessageAvailable = true;
      server.send(200, "text/plain", "Text received: " + text);
    } else {
      server.send(400, "text/plain", "Missing text parameter");
    }
  } else {
    // Serve the show text HTML page using chunked response
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, F("text/html"), "");

    server.sendContent(F("<!DOCTYPE html><html><head><meta charset='UTF-8'>"));
    server.sendContent(F("<meta name='viewport' content='width=device-width, initial-scale=1'>"));
    server.sendContent(F("<title>Show Text</title><style>"));
    server.sendContent(F("body{font-family:Arial,sans-serif;display:flex;justify-content:center;align-items:center;min-height:100vh;margin:0;padding-top:60px;background:linear-gradient(135deg,#667eea 0%,#764ba2 100%);box-sizing:border-box}"));
    server.sendContent(F(".navbar{position:fixed;top:0;left:0;right:0;height:50px;background:rgba(255,255,255,.95);box-shadow:0 2px 10px rgba(0,0,0,.1);display:flex;align-items:center;padding:0 20px;z-index:100}"));
    server.sendContent(F(".nav-home{display:flex;align-items:center;text-decoration:none;color:#667eea;font-weight:700;font-size:15px;gap:6px}.nav-home:hover{color:#764ba2}"));
    server.sendContent(F(".container{text-align:center;background:#fff;padding:30px;border-radius:15px;box-shadow:0 4px 20px rgba(0,0,0,.2)}"));
    server.sendContent(F("h1{color:#333}"));
    server.sendContent(F("input[type='text']{width:250px;padding:10px;font-size:16px;border:1px solid #ccc;border-radius:5px}"));
    server.sendContent(F("button{margin-top:20px;padding:15px 30px;font-size:18px;background:#4CAF50;color:#fff;border:none;border-radius:5px;cursor:pointer}"));
    server.sendContent(F("button:hover{background:#45a049}"));
    server.sendContent(F("#result{margin-top:15px;font-size:16px;color:#666}"));
    server.sendContent(F("</style></head><body>"));
    server.sendContent(F("<nav class='navbar'><a class='nav-home' href='/'>&#127968; Inicio</a></nav>"));
    server.sendContent(F("<div class='container'><h1>Show Text</h1>"));
    server.sendContent(F("<input type='text' id='textInput' placeholder='Enter text...'>"));
    server.sendContent(F("<br><button onclick='sendText()'>Send Text</button>"));
    server.sendContent(F("<p id='result'></p></div>"));
    server.sendContent(F("<script>function sendText(){var t=document.getElementById('textInput').value;"));
    server.sendContent(F("fetch('/show_text',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'text='+encodeURIComponent(t)})"));
    server.sendContent(F(".then(function(r){return r.text()}).then(function(d){document.getElementById('result').innerText=d})"));
    server.sendContent(F(".catch(function(e){document.getElementById('result').innerText='Error: '+e})}</script></body></html>"));
    server.sendContent("");
  }
}

void handleSetDelay() {
  if (server.method() == HTTP_POST) {
    if (server.hasArg("delay")) {
      int delayValue = server.arg("delay").toInt();
      if (delayValue > 0 && delayValue <= 1000) {
        scrollDelay = delayValue;
        server.send(200, "text/plain", "Scroll delay set to: " + String(scrollDelay) + " ms");
      } else {
        server.send(400, "text/plain", "Invalid delay value. Must be between 1 and 1000 ms");
      }
    } else {
      server.send(400, "text/plain", "Missing delay parameter");
    }
  } else {
    // Serve the set delay HTML page using chunked response
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, F("text/html"), "");

    server.sendContent(F("<!DOCTYPE html><html><head><meta charset='UTF-8'>"));
    server.sendContent(F("<meta name='viewport' content='width=device-width, initial-scale=1'>"));
    server.sendContent(F("<title>Set Scroll Delay</title><style>"));
    server.sendContent(F("body{font-family:Arial,sans-serif;display:flex;justify-content:center;align-items:center;min-height:100vh;margin:0;padding-top:60px;background:linear-gradient(135deg,#667eea 0%,#764ba2 100%);box-sizing:border-box}"));
    server.sendContent(F(".navbar{position:fixed;top:0;left:0;right:0;height:50px;background:rgba(255,255,255,.95);box-shadow:0 2px 10px rgba(0,0,0,.1);display:flex;align-items:center;padding:0 20px;z-index:100}"));
    server.sendContent(F(".nav-home{display:flex;align-items:center;text-decoration:none;color:#667eea;font-weight:700;font-size:15px;gap:6px}.nav-home:hover{color:#764ba2}"));
    server.sendContent(F(".container{text-align:center;background:#fff;padding:30px;border-radius:15px;box-shadow:0 4px 20px rgba(0,0,0,.2)}"));
    server.sendContent(F("h1{color:#333}"));
    server.sendContent(F("input[type='number']{width:150px;padding:10px;font-size:16px;border:1px solid #ccc;border-radius:5px;text-align:center}"));
    server.sendContent(F("button{margin-top:20px;padding:15px 30px;font-size:18px;background:#4CAF50;color:#fff;border:none;border-radius:5px;cursor:pointer}"));
    server.sendContent(F("button:hover{background:#45a049}"));
    server.sendContent(F("#result{margin-top:15px;font-size:16px;color:#666}"));
    server.sendContent(F(".current{margin-bottom:20px;font-size:14px;color:#888}"));
    server.sendContent(F("</style></head><body>"));
    server.sendContent(F("<nav class='navbar'><a class='nav-home' href='/'>&#127968; Inicio</a></nav>"));
    server.sendContent(F("<div class='container'><h1>Set Scroll Delay</h1>"));
    server.sendContent(F("<p class='current'>Current delay: "));
    server.sendContent(String(scrollDelay));
    server.sendContent(F(" ms</p><input type='number' id='delayInput' min='1' max='1000' value='"));
    server.sendContent(String(scrollDelay));
    server.sendContent(F("' placeholder='1-1000 ms'>"));
    server.sendContent(F("<br><button onclick='sendDelay()'>Set Delay</button>"));
    server.sendContent(F("<p id='result'></p></div>"));
    server.sendContent(F("<script>function sendDelay(){var d=document.getElementById('delayInput').value;"));
    server.sendContent(F("fetch('/set_delay',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'delay='+encodeURIComponent(d)})"));
    server.sendContent(F(".then(function(r){return r.text()}).then(function(d){document.getElementById('result').innerText=d})"));
    server.sendContent(F(".catch(function(e){document.getElementById('result').innerText='Error: '+e})}</script></body></html>"));
    server.sendContent("");
  }
}

void handleIRReceiverPage() {
  // Serve the IR receiver HTML page with WebSocket and save wizard
  // Using chunked response to avoid RAM exhaustion
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, F("text/html"), "");

  // Send HTML in chunks using F() macro to keep strings in flash
  server.sendContent(F("<!DOCTYPE html><html><head><meta charset='UTF-8'>"));
  server.sendContent(F("<meta name='viewport' content='width=device-width, initial-scale=1'>"));
  server.sendContent(F("<title>Receptor IR</title><style>"));
  server.sendContent(F("body{font-family:Arial,sans-serif;display:flex;justify-content:center;align-items:center;min-height:100vh;margin:0;padding-top:60px;background:linear-gradient(135deg,#667eea 0%,#764ba2 100%);box-sizing:border-box}"));
  server.sendContent(F(".navbar{position:fixed;top:0;left:0;right:0;height:50px;background:rgba(255,255,255,.95);box-shadow:0 2px 10px rgba(0,0,0,.1);display:flex;align-items:center;padding:0 20px;z-index:100}"));
  server.sendContent(F(".nav-home{display:flex;align-items:center;text-decoration:none;color:#667eea;font-weight:700;font-size:15px;gap:6px}.nav-home:hover{color:#764ba2}"));
  server.sendContent(F(".container{text-align:center;background:#fff;padding:30px;border-radius:15px;box-shadow:0 4px 20px rgba(0,0,0,.2);min-width:320px;max-width:400px}"));
  server.sendContent(F("h1{color:#333;margin-bottom:10px;font-size:1.4em}"));
  server.sendContent(F(".ir-data{background:#f8f9fa;border-radius:10px;padding:20px;margin:15px 0}"));
  server.sendContent(F(".ir-field{display:flex;justify-content:space-between;padding:10px 0;border-bottom:1px solid #eee}"));
  server.sendContent(F(".ir-field:last-child{border-bottom:none}.ir-label{color:#666;font-weight:700}"));
  server.sendContent(F(".ir-value{color:#333;font-family:monospace;font-size:1.1em}.ir-code{color:#667eea;font-size:1.2em;font-weight:700}"));
  server.sendContent(F(".no-signal{color:#999;font-style:italic}"));
  server.sendContent(F(".status{display:flex;align-items:center;justify-content:center;gap:8px;margin-bottom:15px}"));
  server.sendContent(F(".status-dot{width:10px;height:10px;border-radius:50%;background:#ccc}"));
  server.sendContent(F(".status-dot.connected{background:#4CAF50;animation:pulse 1.5s infinite}"));
  server.sendContent(F(".status-dot.disconnected{background:#f44336}"));
  server.sendContent(F("@keyframes pulse{0%,100%{opacity:1}50%{opacity:.5}}"));
  server.sendContent(F(".status-text{font-size:13px}.icon{font-size:1.8em;margin-bottom:10px}"));
  server.sendContent(F(".flash{animation:flash .3s}@keyframes flash{0%,100%{background:#f8f9fa}50%{background:#e3f2fd}}"));
  server.sendContent(F(".save-btn{margin-top:12px;padding:10px 20px;font-size:15px;background:#667eea;color:#fff;border:none;border-radius:8px;cursor:pointer}"));
  server.sendContent(F(".save-btn:hover{background:#764ba2}.save-btn:disabled{background:#ccc;cursor:not-allowed}"));
  server.sendContent(F(".modal{display:none;position:fixed;top:0;left:0;width:100%;height:100%;background:rgba(0,0,0,.6);justify-content:center;align-items:center;z-index:1000}"));
  server.sendContent(F(".modal.active{display:flex}"));
  server.sendContent(F(".modal-content{background:#fff;padding:25px;border-radius:15px;max-width:360px;width:90%;max-height:80vh;overflow-y:auto}"));
  server.sendContent(F(".modal-title{color:#333;margin:0 0 15px;font-size:1.2em}.wizard-step{display:none}.wizard-step.active{display:block}"));
  server.sendContent(F(".desc-input{width:100%;padding:10px;font-size:15px;border:2px solid #ddd;border-radius:8px;box-sizing:border-box;margin-bottom:8px}"));
  server.sendContent(F(".desc-input:focus{border-color:#667eea;outline:none}.char-count{font-size:11px;color:#888;text-align:right}"));
  server.sendContent(F(".slot-list{text-align:left;margin:12px 0;max-height:280px;overflow-y:auto}"));
  server.sendContent(F(".slot-item{display:flex;align-items:center;padding:10px;margin:6px 0;border:2px solid #eee;border-radius:8px;cursor:pointer}"));
  server.sendContent(F(".slot-item:hover{border-color:#667eea;background:#f8f9ff}.slot-item.selected{border-color:#667eea;background:#e8eeff}"));
  server.sendContent(F(".slot-number{width:26px;height:26px;background:#667eea;color:#fff;border-radius:50%;display:flex;align-items:center;justify-content:center;font-weight:700;margin-right:10px;font-size:13px}"));
  server.sendContent(F(".slot-info{flex:1;overflow:hidden}.slot-status{font-size:13px;color:#4CAF50}.slot-status.occupied{color:#ff9800}"));
  server.sendContent(F(".slot-desc{font-size:12px;color:#666;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}"));
  server.sendContent(F(".btn-row{display:flex;gap:8px;margin-top:15px}"));
  server.sendContent(F(".btn{flex:1;padding:10px;font-size:14px;border:none;border-radius:8px;cursor:pointer}"));
  server.sendContent(F(".btn-primary{background:#667eea;color:#fff}.btn-primary:hover{background:#764ba2}"));
  server.sendContent(F(".btn-secondary{background:#eee;color:#333}.btn-secondary:hover{background:#ddd}"));
  server.sendContent(F(".btn-danger{background:#f44336;color:#fff}.btn-danger:hover{background:#d32f2f}"));
  server.sendContent(F(".confirm-box{background:#fff3cd;border:1px solid #ffc107;border-radius:8px;padding:12px;margin:12px 0}"));
  server.sendContent(F(".confirm-box p{margin:0 0 8px;color:#856404;font-size:14px}"));
  server.sendContent(F(".result-msg{padding:12px;border-radius:8px;margin:12px 0;font-size:14px}"));
  server.sendContent(F(".result-msg.success{background:#d4edda;color:#155724}.result-msg.error{background:#f8d7da;color:#721c24}"));
  server.sendContent(F("</style></head><body>"));
  server.sendContent(F("<nav class='navbar'><a class='nav-home' href='/'>&#127968; Inicio</a></nav>"));

  // Main container
  server.sendContent(F("<div class='container'><div class='icon'>&#128225;</div><h1>Receptor IR</h1>"));
  server.sendContent(F("<div class='status'><div class='status-dot' id='statusDot'></div><span class='status-text' id='statusText'>Conectando...</span></div>"));
  server.sendContent(F("<div class='ir-data' id='irData'><p class='no-signal'>Aguardando sinal IR...</p></div>"));
  server.sendContent(F("<button class='save-btn' id='saveBtn' onclick='openWizard()' disabled>&#128190; Salvar Comando</button></div>"));

  // Modal wizard
  server.sendContent(F("<div class='modal' id='wizardModal'><div class='modal-content'>"));

  // Step 1
  server.sendContent(F("<div class='wizard-step active' id='step1'><h2 class='modal-title'>&#128221; Descricao</h2>"));
  server.sendContent(F("<p>Digite uma descricao (max 32 chars):</p>"));
  server.sendContent(F("<input type='text' class='desc-input' id='descInput' maxlength='32' placeholder='Ex: TV Ligar'>"));
  server.sendContent(F("<p class='char-count'><span id='charCount'>0</span>/32</p><div class='btn-row'>"));
  server.sendContent(F("<button class='btn btn-secondary' onclick='closeWizard()'>Cancelar</button>"));
  server.sendContent(F("<button class='btn btn-primary' onclick='goToStep2()'>Proximo</button></div></div>"));

  // Step 2
  server.sendContent(F("<div class='wizard-step' id='step2'><h2 class='modal-title'>&#128203; Posicao</h2>"));
  server.sendContent(F("<p>Selecione onde salvar:</p><div class='slot-list' id='slotList'></div><div class='btn-row'>"));
  server.sendContent(F("<button class='btn btn-secondary' onclick='goToStep1()'>Voltar</button>"));
  server.sendContent(F("<button class='btn btn-primary' id='selectSlotBtn' onclick='selectSlot()' disabled>Selecionar</button></div></div>"));

  // Step 3
  server.sendContent(F("<div class='wizard-step' id='step3'><h2 class='modal-title'>&#9888; Confirmar</h2>"));
  server.sendContent(F("<div class='confirm-box'><p><strong>Atencao!</strong> Posicao ocupada:</p><p id='overwriteDesc'></p></div>"));
  server.sendContent(F("<p>Deseja sobrescrever?</p><div class='btn-row'>"));
  server.sendContent(F("<button class='btn btn-secondary' onclick='goToStep2()'>Voltar</button>"));
  server.sendContent(F("<button class='btn btn-danger' onclick='confirmSave()'>Sobrescrever</button></div></div>"));

  // Step 4
  server.sendContent(F("<div class='wizard-step' id='step4'><h2 class='modal-title' id='resultTitle'>Resultado</h2>"));
  server.sendContent(F("<div class='result-msg' id='resultMsg'></div><div class='btn-row'>"));
  server.sendContent(F("<button class='btn btn-primary' onclick='closeWizard()'>Fechar</button></div></div>"));

  server.sendContent(F("</div></div>"));

  // JavaScript - WebSocket
  server.sendContent(F("<script>var currentIR=null,savedCommands=[],selectedSlot=-1,description='',lastTs=0,ws=null;"));
  server.sendContent(F("function connectWS(){var h=window.location.hostname;ws=new WebSocket('ws://'+h+':81/');"));
  server.sendContent(F("ws.onopen=function(){document.getElementById('statusDot').className='status-dot connected';"));
  server.sendContent(F("document.getElementById('statusText').innerText='Aguardando sinais IR...'};"));
  server.sendContent(F("ws.onclose=function(){document.getElementById('statusDot').className='status-dot disconnected';"));
  server.sendContent(F("document.getElementById('statusText').innerText='Desconectado';setTimeout(connectWS,2000)};"));
  server.sendContent(F("ws.onerror=function(){ws.close()};"));
  server.sendContent(F("ws.onmessage=function(e){var d=JSON.parse(e.data);"));
  server.sendContent(F("if(d.timestamp>0&&d.timestamp!==lastTs){lastTs=d.timestamp;currentIR=d;"));
  server.sendContent(F("var el=document.getElementById('irData');"));
  server.sendContent(F("el.innerHTML='<div class=\"ir-field\"><span class=\"ir-label\">Protocolo:</span><span class=\"ir-value\">'+d.protocol+'</span></div>';"));
  server.sendContent(F("el.innerHTML+='<div class=\"ir-field\"><span class=\"ir-label\">Codigo:</span><span class=\"ir-value ir-code\">0x'+d.code+'</span></div>';"));
  server.sendContent(F("el.innerHTML+='<div class=\"ir-field\"><span class=\"ir-label\">Bits:</span><span class=\"ir-value\">'+d.bits+'</span></div>';"));
  server.sendContent(F("el.classList.remove('flash');void el.offsetWidth;el.classList.add('flash');"));
  server.sendContent(F("document.getElementById('saveBtn').disabled=false}}};"));

  server.sendContent(F("document.addEventListener('DOMContentLoaded',function(){"));
  server.sendContent(F("document.getElementById('descInput').addEventListener('input',function(){"));
  server.sendContent(F("document.getElementById('charCount').innerText=this.value.length})});"));

  server.sendContent(F("function openWizard(){if(!currentIR)return;selectedSlot=-1;description='';"));
  server.sendContent(F("document.getElementById('descInput').value='';document.getElementById('charCount').innerText='0';"));
  server.sendContent(F("showStep(1);document.getElementById('wizardModal').classList.add('active');loadSavedCommands()}"));
  server.sendContent(F("function closeWizard(){document.getElementById('wizardModal').classList.remove('active')}"));
  server.sendContent(F("function showStep(s){document.querySelectorAll('.wizard-step').forEach(function(e){e.classList.remove('active')});"));
  server.sendContent(F("document.getElementById('step'+s).classList.add('active')}"));
  server.sendContent(F("function goToStep1(){showStep(1)}"));
  server.sendContent(F("function goToStep2(){description=document.getElementById('descInput').value.trim();"));
  server.sendContent(F("if(!description){alert('Digite uma descricao');return}renderSlotList();showStep(2)}"));

  server.sendContent(F("function loadSavedCommands(){fetch('/ir_commands').then(function(r){return r.json()}).then(function(d){"));
  server.sendContent(F("savedCommands=d.commands||[]}).catch(function(){savedCommands=[]})}"));

  server.sendContent(F("function renderSlotList(){var l=document.getElementById('slotList');l.innerHTML='';"));
  server.sendContent(F("for(var i=0;i<10;i++){var c=savedCommands[i],o=c&&c!==null,d=document.createElement('div');"));
  server.sendContent(F("d.className='slot-item'+(selectedSlot===i?' selected':'');"));
  server.sendContent(F("d.onclick=(function(x){return function(){selectSlotItem(x)}})(i);"));
  server.sendContent(F("d.innerHTML='<div class=\"slot-number\">'+(i+1)+'</div><div class=\"slot-info\">';"));
  server.sendContent(F("if(o){d.innerHTML+='<div class=\"slot-status occupied\">Ocupado</div>';"));
  server.sendContent(F("d.innerHTML+='<div class=\"slot-desc\">'+(c.description||'Sem desc')+'</div>'}"));
  server.sendContent(F("else{d.innerHTML+='<div class=\"slot-status\">Vazio</div><div class=\"slot-desc\">Disponivel</div>'}"));
  server.sendContent(F("d.innerHTML+='</div>';l.appendChild(d)}}"));

  server.sendContent(F("function selectSlotItem(x){selectedSlot=x;document.querySelectorAll('.slot-item').forEach(function(e,i){"));
  server.sendContent(F("e.classList.toggle('selected',i===x)});document.getElementById('selectSlotBtn').disabled=false}"));
  server.sendContent(F("function selectSlot(){if(selectedSlot<0)return;var c=savedCommands[selectedSlot];"));
  server.sendContent(F("if(c&&c!==null){document.getElementById('overwriteDesc').innerText='\"'+(c.description||'Sem desc')+'\"';showStep(3)}else{confirmSave()}}"));

  server.sendContent(F("function confirmSave(){var b='slot='+selectedSlot+'&protocol='+encodeURIComponent(currentIR.protocol);"));
  server.sendContent(F("b+='&code='+encodeURIComponent(currentIR.code)+'&bits='+currentIR.bits+'&description='+encodeURIComponent(description);"));
  server.sendContent(F("fetch('/ir_commands',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:b})"));
  server.sendContent(F(".then(function(r){return r.json()}).then(function(d){"));
  server.sendContent(F("if(d.success){document.getElementById('resultTitle').innerHTML='&#10004; Sucesso!';"));
  server.sendContent(F("document.getElementById('resultMsg').className='result-msg success';"));
  server.sendContent(F("document.getElementById('resultMsg').innerText='Salvo na posicao '+(selectedSlot+1);loadSavedCommands()}"));
  server.sendContent(F("else{document.getElementById('resultTitle').innerHTML='&#10008; Erro';"));
  server.sendContent(F("document.getElementById('resultMsg').className='result-msg error';"));
  server.sendContent(F("document.getElementById('resultMsg').innerText=d.error||'Erro'}showStep(4)})"));
  server.sendContent(F(".catch(function(e){document.getElementById('resultTitle').innerHTML='&#10008; Erro';"));
  server.sendContent(F("document.getElementById('resultMsg').className='result-msg error';"));
  server.sendContent(F("document.getElementById('resultMsg').innerText='Erro: '+e;showStep(4)})}"));

  server.sendContent(F("connectWS();</script></body></html>"));

  server.sendContent("");  // End chunked response
}

// Handle IR commands API endpoint
void handleIRCommands() {
  if (server.method() == HTTP_GET) {
    // Return list of all saved IR commands
    server.send(200, "application/json", getIRCommandsJSON());
  } else if (server.method() == HTTP_POST) {
    // Save IR command to a slot
    if (!server.hasArg("slot") || !server.hasArg("protocol") ||
        !server.hasArg("code") || !server.hasArg("bits") ||
        !server.hasArg("description")) {
      server.send(400, "application/json", "{\"error\":\"Missing parameters\"}");
      return;
    }

    int slot = server.arg("slot").toInt();
    String protocol = server.arg("protocol");
    String code = server.arg("code");
    int bits = server.arg("bits").toInt();
    String description = server.arg("description");

    if (slot < 0 || slot >= MAX_IR_COMMANDS) {
      server.send(400, "application/json", "{\"error\":\"Invalid slot (0-9)\"}");
      return;
    }

    if (description.length() > MAX_DESCRIPTION_LENGTH) {
      description = description.substring(0, MAX_DESCRIPTION_LENGTH);
    }

    if (saveIRCommand(slot, protocol, code, bits, description)) {
      server.send(200, "application/json", "{\"success\":true,\"slot\":" + String(slot) + "}");
    } else {
      server.send(500, "application/json", "{\"error\":\"Failed to save command\"}");
    }
  }
}

void handleNotFound() {
  digitalWrite(LED_BUILTIN, 1);
  String message = "File Not Found\n\n";
  message += "URI: ";
  message += server.uri();
  message += "\nMethod: ";
  message += (server.method() == HTTP_GET) ? "GET" : "POST";
  message += "\nArguments: ";
  message += server.args();
  message += "\n";
  for (uint8_t i = 0; i < server.args(); i++) { message += " " + server.argName(i) + ": " + server.arg(i) + "\n"; }
  server.send(404, "text/plain", message);
  digitalWrite(LED_BUILTIN, 0);
}

// Handles distance sensor display page with WebSocket client
void handleDistance() {
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, F("text/html"), "");

  server.sendContent(F("<!DOCTYPE html><html><head><meta charset='UTF-8'>"));
  server.sendContent(F("<meta name='viewport' content='style=device-width, initial-scale=1'>"));
  server.sendContent(F("<title>Sensor de Distância</title><style>"));
  server.sendContent(F("body{font-family:Arial,sans-serif;display:flex;justify-content:center;align-items:center;min-height:100vh;margin:0;padding-top:60px;background:linear-gradient(135deg,#667eea 0%,#764ba2 100%);box-sizing:border-box}"));
  server.sendContent(F(".navbar{position:fixed;top:0;left:0;right:0;height:50px;background:rgba(255,255,255,.95);box-shadow:0 2px 10px rgba(0,0,0,.1);display:flex;align-items:center;padding:0 20px;z-index:100}"));
  server.sendContent(F(".nav-home{display:flex;align-items:center;text-decoration:none;color:#667eea;font-weight:700;font-size:15px;gap:6px}.nav-home:hover{color:#764ba2}"));
  server.sendContent(F(".container{text-align:center;background:#fff;padding:40px;border-radius:15px;box-shadow:0 4px 20px rgba(0,0,0,.2);max-width:400px;width:90%}"));
  server.sendContent(F(".icon{font-size:3em;margin-bottom:20px}h1{color:#333;margin-bottom:10px;font-size:1.6em}"));
  server.sendContent(F(".status{display:flex;align-items:center;justify-content:center;gap:8px;margin-bottom:20px}"));
  server.sendContent(F(".status-dot{width:12px;height:12px;border-radius:50%;background:#ccc}"));
  server.sendContent(F(".status-dot.ready{background:#4CAF50;animation:pulse 1.5s infinite}"));
  server.sendContent(F(".status-dot.error{background:#f44336}.status-text{font-size:14px;color:#666}"));
  server.sendContent(F("@keyframes pulse{0%,100%{opacity:1}50%{opacity:.5}}"));
  server.sendContent(F(".distance-box{background:linear-gradient(135deg,#667eea 0%,#764ba2 100%);color:#fff;padding:30px;border-radius:12px;margin:20px 0;min-height:120px;display:flex;flex-direction:column;justify-content:center}"));
  server.sendContent(F(".distance-label{font-size:14px;opacity:.9;margin-bottom:10px}.distance-value{font-size:56px;font-weight:700;line-height:1}"));
  server.sendContent(F(".distance-unit{font-size:16px;margin-top:5px;opacity:.9}.distance-cm{font-size:18px;margin-top:15px;opacity:.85}"));
  server.sendContent(F(".sensor-info{background:#f8f9fa;padding:15px;border-radius:8px;margin:15px 0;font-size:13px;color:#666;text-align:left}"));
  server.sendContent(F(".info-row{display:flex;justify-content:space-between;padding:8px 0;border-bottom:1px solid #eee}"));
  server.sendContent(F(".info-row:last-child{border-bottom:none}.info-label{font-weight:600}.info-value{color:#333;font-family:monospace}"));
  server.sendContent(F(".ws-status{font-size:12px;color:#999;margin-top:15px}"));
  server.sendContent(F("</style></head><body>"));
  server.sendContent(F("<nav class='navbar'><a class='nav-home' href='/'>&#127968; Inicio</a></nav>"));

  server.sendContent(F("<div class='container'><div class='icon'>📏</div><h1>Sensor de Distância</h1>"));
  server.sendContent(F("<div class='status'><div class='status-dot' id='statusDot'></div><span class='status-text' id='statusText'>Conectando...</span></div>"));
  server.sendContent(F("<div class='distance-box' id='distanceBox'><div class='distance-label'>Aguardando dados...</div></div>"));
  server.sendContent(F("<div class='sensor-info'>"));
  server.sendContent(F("<div class='info-row'><span class='info-label'>Tipo de Sensor:</span><span class='info-value'>VL53L0X</span></div>"));
  server.sendContent(F("<div class='info-row'><span class='info-label'>Intervalo de Leitura:</span><span class='info-value'>100 ms</span></div>"));
  server.sendContent(F("<div class='info-row'><span class='info-label'>Conexão:</span><span class='info-value' id='connStatus'>Desconectado</span></div>"));
  server.sendContent(F("</div><p class='ws-status'>Atualizações em tempo real via WebSocket</p></div>"));

  server.sendContent(F("<script>"));
  server.sendContent(F("var ws=null,lastUpdate=0;"));
  server.sendContent(F("function connectWS(){var h=window.location.hostname;"));
  server.sendContent(F("ws=new WebSocket('ws://'+h+':81/');"));
  server.sendContent(F("ws.onopen=function(){"));
  server.sendContent(F("document.getElementById('statusDot').className='status-dot ready';"));
  server.sendContent(F("document.getElementById('statusText').innerText='Conectado';"));
  server.sendContent(F("document.getElementById('connStatus').innerText='Conectado'};"));
  server.sendContent(F("ws.onclose=function(){"));
  server.sendContent(F("document.getElementById('statusDot').className='status-dot';"));
  server.sendContent(F("document.getElementById('statusText').innerText='Desconectado';"));
  server.sendContent(F("document.getElementById('connStatus').innerText='Desconectado';"));
  server.sendContent(F("setTimeout(connectWS,2000)};"));
  server.sendContent(F("ws.onerror=function(){ws.close()};"));
  server.sendContent(F("ws.onmessage=function(e){"));
  server.sendContent(F("try{var d=JSON.parse(e.data);"));
  server.sendContent(F("if(d.type==='distance'){"));
  server.sendContent(F("lastUpdate=Date.now();"));
  server.sendContent(F("var box=document.getElementById('distanceBox');"));
  server.sendContent(F("box.innerHTML='<div class=\"distance-label\">Distância Atual</div>';"));
  server.sendContent(F("box.innerHTML+='<div class=\"distance-value\">'+d.mm+'</div>';"));
  server.sendContent(F("box.innerHTML+='<div class=\"distance-unit\">mm</div>';"));
  server.sendContent(F("box.innerHTML+='<div class=\"distance-cm\">'+d.cm.toFixed(1)+' cm</div>';"));
  server.sendContent(F("if(!d.ready){box.style.background='#f8d7da';box.style.color='#721c24'}"));
  server.sendContent(F("else if(d.error){box.style.background='#fff3cd';box.style.color='#856404'}"));
  server.sendContent(F("else{box.style.background='linear-gradient(135deg,#667eea 0%,#764ba2 100%)';box.style.color='#fff'}}}"));
  server.sendContent(F("catch(e){console.log('Parse error:',e)}}};"));
  server.sendContent(F("window.addEventListener('load',connectWS);"));
  server.sendContent(F("</script></body></html>"));
  server.sendContent("");
}

void setup(void) {
  Serial.begin(115200);
  // Initialize RGB LED pins as output
  pinMode(PIN_RED, OUTPUT);
  pinMode(PIN_GREEN, OUTPUT);
  // pinMode(PIN_BLUE, OUTPUT);
  // Initialize IR receiver pin as input
  pinMode(PIN_IR_RECV, INPUT);
  irReceiver.enableIRIn();
  Serial.println("IR receiver started");

  // Initialize IR emitter
  irSender.begin();
  Serial.println("IR emitter started on D6 (GPIO12)");

  // Initialize VL53L0X Time-of-Flight distance sensor
  initVL53LXX();

  // setup initial text message
  curMessage[0] = newMessage[0] = '\0';
  strcpy(curMessage, "Desafie-se!");

  // Initialize LittleFS for IR commands storage
  if (!LittleFS.begin()) {
    Serial.println("LittleFS mount failed! Formatting...");
    LittleFS.format();
    if (!LittleFS.begin()) {
      Serial.println("LittleFS mount failed after format!");
    }
  } else {
    Serial.println("LittleFS mounted successfully");
  }

  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);

  Serial.println("");

  // Wait for connection
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("");
  Serial.print("Connected to ");
  Serial.println(ssid);
  Serial.print("IP address: ");
  Serial.println(WiFi.localIP());

  if (MDNS.begin(DNS_NAME)) { Serial.println("MDNS responder started"); }

  server.on("/", handleRoot);
  server.on("/ir_control", HTTP_GET, handleIRControl);
  server.on("/ir_control", HTTP_POST, handleIRControl);
  server.on("/pick_color", HTTP_GET, handlePickColor);
  server.on("/pick_color", HTTP_POST, handlePickColor);
  server.on("/show_text", HTTP_GET, handleShowText);
  server.on("/show_text", HTTP_POST, handleShowText);
  server.on("/set_delay", HTTP_GET, handleSetDelay);
  server.on("/set_delay", HTTP_POST, handleSetDelay);
  server.on("/ir_receiver", HTTP_GET, handleIRReceiverPage);
  server.on("/ir_commands", HTTP_GET, handleIRCommands);
  server.on("/ir_commands", HTTP_POST, handleIRCommands);
  server.on("/distance", HTTP_GET, handleDistance);
  server.on("/inline", []() {
    server.send(200, "text/plain", "this works as well");
  });

  server.on("/gif", []() {
    static const uint8_t gif[] PROGMEM = {
      0x47, 0x49, 0x46, 0x38, 0x37, 0x61, 0x10, 0x00, 0x10, 0x00, 0x80, 0x01,
      0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0x2c, 0x00, 0x00, 0x00, 0x00,
      0x10, 0x00, 0x10, 0x00, 0x00, 0x02, 0x19, 0x8c, 0x8f, 0xa9, 0xcb, 0x9d,
      0x00, 0x5f, 0x74, 0xb4, 0x56, 0xb0, 0xb0, 0xd2, 0xf2, 0x35, 0x1e, 0x4c,
      0x0c, 0x24, 0x5a, 0xe6, 0x89, 0xa6, 0x4d, 0x01, 0x00, 0x3b
    };
    char gif_colored[sizeof(gif)];
    memcpy_P(gif_colored, gif, sizeof(gif));
    // Set the background to a random set of colors
    gif_colored[16] = millis() % 256;
    gif_colored[17] = millis() % 256;
    gif_colored[18] = millis() % 256;
    server.send(200, "image/gif", gif_colored, sizeof(gif_colored));
  });

  server.onNotFound(handleNotFound);

  if (!mx.begin())
    Serial.println("Led Matrix failed to start");

  mx.setShiftDataInCallback(scrollDataSource);
  mx.setShiftDataOutCallback(scrollDataSink);

  server.begin();
  Serial.println("HTTP server started");

  // Start WebSocket server for IR receiver
  webSocket.begin();
  webSocket.onEvent(webSocketEvent);
  Serial.println("WebSocket server started on port 81");
}

void loop(void) {
  server.handleClient();
  webSocket.loop();
  MDNS.update();
  scrollText();
  updateJetColorAnimation();
  handleIRReceiver();
  updateDistanceMeasurement();  // Read distance sensor and broadcast via WebSocket
  printWiFiStatus();
  checkWiFiReconnect();
}
