#include <ESP8266WiFi.h>
#include <WiFiClient.h>
#include <ESP8266WebServer.h>
#include <ESP8266mDNS.h>
#include <MD_MAX72xx.h>
#include <IRremoteESP8266.h>
#include <IRrecv.h>
#include <IRsend.h>
#include <IRutils.h>
#include <WebSocketsServer.h>

#ifndef STASSID
#define STASSID "Davi"
#define STAPSK "81880282"
#endif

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
const uint8_t PIN_GREEN = D0;
const uint8_t PIN_RED = D1;
const uint8_t PIN_BLUE = D2;

// Infrared receiver pin
const uint8_t PIN_IR_RECV = D4;

// Infrared emitter pin
const uint8_t PIN_IR_SEND = D6;

// LED mode: 0 = fixed color, 1 = jet colormap animation
uint8_t ledMode = 0;
// Jet colormap animation settings
uint16_t jetAnimationSpeed = 50;  // Animation speed in ms
bool jetAnimationDirection = true;  // true = forward (blue to red), false = reverse

const char* ssid = STASSID;
const char* password = STAPSK;

// Web server
ESP8266WebServer server(80);
// WebSocket server on port 81
WebSocketsServer webSocket(81);
// SPI hardware interface
MD_MAX72XX mx = MD_MAX72XX(HARDWARE_TYPE, CS_PIN, MAX_DEVICES);
// Infrared receiver
IRrecv irReceiver(PIN_IR_RECV);
decode_results irResults;

// Infrared emitter
IRsend irSender(PIN_IR_SEND);

// Last received IR command storage
String lastIRProtocol = "";
String lastIRCode = "";
uint16_t lastIRBits = 0;
unsigned long lastIRTimestamp = 0;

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
  analogWrite(PIN_BLUE, blue);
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

// Reads and processes infrared remote control signals (call from loop)
void handleIRReceiver() {
  if (irReceiver.decode(&irResults)) {
    // Store last received IR command
    lastIRProtocol = typeToString(irResults.decode_type);
    lastIRCode = resultToHexidecimal(&irResults);
    lastIRBits = irResults.bits;
    lastIRTimestamp = millis();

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

    // Broadcast to WebSocket clients
    String json = "{\"protocol\":\"" + lastIRProtocol + "\",";
    json += "\"code\":\"" + lastIRCode + "\",";
    json += "\"bits\":" + String(lastIRBits) + "}";
    webSocket.broadcastTXT(json);

    irReceiver.resume();  // Prepare to receive next signal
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

// Decreases the LG air conditioner temperature
void decreaseACTemperature() {
  sendIRCode(LG2, 0x8808956, 28);
}

// Increases the LG air conditioner temperature
void increaseACTemperature() {
  sendIRCode(LG2, 0x8808A57, 28);
}

void handleACControl() {
  if (server.method() == HTTP_POST) {
    if (server.hasArg("action")) {
      String action = server.arg("action");
      if (action == "increase") {
        increaseACTemperature();
        server.send(200, "text/plain", "Temperatura aumentada");
      } else if (action == "decrease") {
        decreaseACTemperature();
        server.send(200, "text/plain", "Temperatura diminuida");
      } else {
        server.send(400, "text/plain", "Acao invalida");
      }
    } else {
      server.send(400, "text/plain", "Parametro ausente");
    }
  } else {
    String html = "<!DOCTYPE html><html><head>";
    html += "<meta charset='UTF-8'>";
    html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
    html += "<title>Controle Ar Condicionado</title>";
    html += "<style>";
    html += "body { font-family: Arial, sans-serif; display: flex; justify-content: center; align-items: center; min-height: 100vh; margin: 0; background: linear-gradient(135deg, #667eea 0%, #764ba2 100%); }";
    html += ".container { text-align: center; background: white; padding: 40px; border-radius: 15px; box-shadow: 0 4px 20px rgba(0,0,0,0.2); }";
    html += "h1 { color: #333; margin-bottom: 30px; }";
    html += ".temp-controls { display: flex; gap: 20px; justify-content: center; margin-bottom: 20px; }";
    html += ".btn { width: 80px; height: 80px; font-size: 40px; border: none; border-radius: 50%; cursor: pointer; transition: all 0.3s; box-shadow: 0 4px 10px rgba(0,0,0,0.2); }";
    html += ".btn-up { background: linear-gradient(135deg, #ff6b6b, #ee5a5a); color: white; }";
    html += ".btn-up:hover { background: linear-gradient(135deg, #ff5252, #e53935); transform: scale(1.1); }";
    html += ".btn-down { background: linear-gradient(135deg, #4fc3f7, #29b6f6); color: white; }";
    html += ".btn-down:hover { background: linear-gradient(135deg, #29b6f6, #03a9f4); transform: scale(1.1); }";
    html += ".btn:active { transform: scale(0.95); }";
    html += "#result { margin-top: 20px; font-size: 16px; color: #666; min-height: 24px; }";
    html += ".icon { font-size: 24px; margin-bottom: 10px; }";
    html += "</style></head><body>";
    html += "<div class='container'>";
    html += "<div class='icon'>&#10052;</div>";
    html += "<h1>Ar Condicionado LG</h1>";
    html += "<div class='temp-controls'>";
    html += "<button class='btn btn-down' onclick='sendAction(\"decrease\")' title='Diminuir temperatura'>-</button>";
    html += "<button class='btn btn-up' onclick='sendAction(\"increase\")' title='Aumentar temperatura'>+</button>";
    html += "</div>";
    html += "<p id='result'></p>";
    html += "</div>";
    html += "<script>";
    html += "function sendAction(action) {";
    html += "  document.getElementById('result').innerText = 'Enviando...';";
    html += "  fetch('/ac_control', { method: 'POST', headers: { 'Content-Type': 'application/x-www-form-urlencoded' }, body: 'action=' + action })";
    html += "  .then(response => response.text())";
    html += "  .then(data => { document.getElementById('result').innerText = data; })";
    html += "  .catch(error => { document.getElementById('result').innerText = 'Erro: ' + error; });";
    html += "}";
    html += "</script></body></html>";
    server.send(200, "text/html", html);
  }
}

void handleRoot() {
  digitalWrite(LED_BUILTIN, 1);
  String html = "<!DOCTYPE html><html><head>";
  html += "<meta charset='UTF-8'>";
  html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
  html += "<title>ESP8266 - Painel de Controle</title>";
  html += "<style>";
  html += "body { font-family: Arial, sans-serif; margin: 0; padding: 20px; background: linear-gradient(135deg, #667eea 0%, #764ba2 100%); min-height: 100vh; }";
  html += ".container { max-width: 600px; margin: 0 auto; }";
  html += "h1 { color: white; text-align: center; text-shadow: 2px 2px 4px rgba(0,0,0,0.3); }";
  html += ".subtitle { color: rgba(255,255,255,0.8); text-align: center; margin-bottom: 30px; }";
  html += ".card { background: white; border-radius: 10px; padding: 20px; margin-bottom: 15px; box-shadow: 0 4px 15px rgba(0,0,0,0.2); transition: transform 0.2s; }";
  html += ".card:hover { transform: translateY(-3px); }";
  html += ".card a { text-decoration: none; color: #333; display: block; }";
  html += ".card h2 { margin: 0 0 10px 0; color: #667eea; font-size: 1.3em; }";
  html += ".card p { margin: 0; color: #666; line-height: 1.5; }";
  html += ".icon { font-size: 1.5em; margin-right: 10px; }";
  html += "</style></head><body>";
  html += "<div class='container'>";
  html += "<h1>ESP8266 NodeMCU</h1>";
  html += "<p class='subtitle'>Painel de Controle</p>";

  html += "<div class='card'><a href='/ac_control'>";
  html += "<h2><span class='icon'>&#10052;</span>Ar Condicionado LG</h2>";
  html += "<p>Controle a temperatura do ar condicionado LG. Aumente ou diminua a temperatura com botoes simples.</p>";
  html += "</a></div>";

  html += "<div class='card'><a href='/pick_color'>";
  html += "<h2><span class='icon'>&#127912;</span>Controle LED RGB</h2>";
  html += "<p>Controle o LED RGB com dois modos: cor fixa (escolha qualquer cor) ou Jet Colormap (animacao automatica de cores do azul ao vermelho). Ajuste a velocidade da animacao.</p>";
  html += "</a></div>";

  html += "<div class='card'><a href='/show_text'>";
  html += "<h2><span class='icon'>&#128221;</span>Exibir Texto</h2>";
  html += "<p>Digite um texto para ser exibido na matriz de LEDs. O texto sera mostrado em rolagem na tela.</p>";
  html += "</a></div>";

  html += "<div class='card'><a href='/set_delay'>";
  html += "<h2><span class='icon'>&#9201;</span>Velocidade da Rolagem</h2>";
  html += "<p>Ajuste a velocidade de rolagem do texto na matriz de LEDs. Valores menores resultam em rolagem mais rapida.</p>";
  html += "</a></div>";

  html += "<div class='card'><a href='/gif'>";
  html += "<h2><span class='icon'>&#127912;</span>Imagem GIF</h2>";
  html += "<p>Exibe uma imagem GIF com cores aleatorias. Cada acesso gera uma nova combinacao de cores.</p>";
  html += "</a></div>";

  html += "<div class='card'><a href='/ir_receiver'>";
  html += "<h2><span class='icon'>&#128225;</span>Receptor IR</h2>";
  html += "<p>Visualize o ultimo comando infravermelho recebido. Util para identificar codigos de controles remotos.</p>";
  html += "</a></div>";

  html += "<div class='card'><a href='/inline'>";
  html += "<h2><span class='icon'>&#128269;</span>Teste Inline</h2>";
  html += "<p>Endpoint de teste simples que retorna uma mensagem de texto. Util para verificar se o servidor esta funcionando.</p>";
  html += "</a></div>";

  html += "</div></body></html>";
  server.send(200, "text/html", html);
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
    // Serve the color picker HTML page
    String html = "<!DOCTYPE html><html><head>";
    html += "<meta charset='UTF-8'>";
    html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
    html += "<title>Controle LED RGB</title>";
    html += "<style>";
    html += "body { font-family: Arial, sans-serif; display: flex; justify-content: center; align-items: center; min-height: 100vh; margin: 0; background: linear-gradient(135deg, #667eea 0%, #764ba2 100%); }";
    html += ".container { text-align: center; background: white; padding: 30px; border-radius: 15px; box-shadow: 0 4px 20px rgba(0,0,0,0.2); max-width: 400px; width: 90%; }";
    html += "h1 { color: #333; margin-bottom: 25px; }";
    html += ".mode-selector { display: flex; justify-content: center; gap: 10px; margin-bottom: 25px; }";
    html += ".mode-btn { padding: 12px 25px; font-size: 16px; border: 2px solid #667eea; background: white; color: #667eea; border-radius: 25px; cursor: pointer; transition: all 0.3s; }";
    html += ".mode-btn.active { background: #667eea; color: white; }";
    html += ".mode-btn:hover { background: #764ba2; color: white; border-color: #764ba2; }";
    html += ".panel { display: none; padding: 20px; border: 1px solid #eee; border-radius: 10px; margin-bottom: 20px; }";
    html += ".panel.active { display: block; }";
    html += "input[type='color'] { width: 120px; height: 120px; border: none; cursor: pointer; border-radius: 10px; }";
    html += "input[type='range'] { width: 100%; margin: 15px 0; }";
    html += ".speed-label { font-size: 14px; color: #666; }";
    html += ".jet-preview { height: 30px; border-radius: 5px; background: linear-gradient(to right, #0000ff, #00ffff, #00ff00, #ffff00, #ff0000); margin: 15px 0; }";
    html += "button.send-btn { margin-top: 15px; padding: 15px 40px; font-size: 18px; background: #4CAF50; color: white; border: none; border-radius: 8px; cursor: pointer; transition: background 0.3s; }";
    html += "button.send-btn:hover { background: #45a049; }";
    html += "#result { margin-top: 15px; font-size: 16px; color: #666; min-height: 24px; }";
    html += ".current-mode { font-size: 14px; color: #888; margin-bottom: 20px; }";
    html += "</style></head><body>";
    html += "<div class='container'>";
    html += "<h1>Controle LED RGB</h1>";
    html += "<p class='current-mode'>Modo atual: <strong id='currentMode'>" + String(ledMode == 0 ? "Cor Fixa" : "Jet Colormap") + "</strong></p>";

    // Mode selector buttons
    html += "<div class='mode-selector'>";
    html += "<button class='mode-btn" + String(ledMode == 0 ? " active" : "") + "' id='btnFixed' onclick='selectMode(\"fixed\")'>Cor Fixa</button>";
    html += "<button class='mode-btn" + String(ledMode == 1 ? " active" : "") + "' id='btnJet' onclick='selectMode(\"jet\")'>Jet Colormap</button>";
    html += "</div>";

    // Fixed color panel
    html += "<div class='panel" + String(ledMode == 0 ? " active" : "") + "' id='panelFixed'>";
    html += "<p>Escolha uma cor para o LED:</p>";
    html += "<input type='color' id='colorPicker' value='#ff0000'>";
    html += "</div>";

    // Jet colormap panel
    html += "<div class='panel" + String(ledMode == 1 ? " active" : "") + "' id='panelJet'>";
    html += "<p>Animacao de cores estilo Jet Colormap</p>";
    html += "<div class='jet-preview'></div>";
    html += "<p class='speed-label'>Velocidade: <span id='speedValue'>" + String(jetAnimationSpeed) + "</span> ms</p>";
    html += "<input type='range' id='speedSlider' min='10' max='500' value='" + String(jetAnimationSpeed) + "' oninput='updateSpeedLabel()'>";
    html += "<p class='speed-label'>Rapido &lt;---&gt; Lento</p>";
    html += "</div>";

    html += "<button class='send-btn' onclick='sendSettings()'>Aplicar</button>";
    html += "<p id='result'></p>";
    html += "</div>";

    // JavaScript
    html += "<script>";
    html += "var currentMode = '" + String(ledMode == 0 ? "fixed" : "jet") + "';";
    html += "function selectMode(mode) {";
    html += "  currentMode = mode;";
    html += "  document.getElementById('btnFixed').classList.toggle('active', mode === 'fixed');";
    html += "  document.getElementById('btnJet').classList.toggle('active', mode === 'jet');";
    html += "  document.getElementById('panelFixed').classList.toggle('active', mode === 'fixed');";
    html += "  document.getElementById('panelJet').classList.toggle('active', mode === 'jet');";
    html += "}";
    html += "function updateSpeedLabel() {";
    html += "  document.getElementById('speedValue').innerText = document.getElementById('speedSlider').value;";
    html += "}";
    html += "function sendSettings() {";
    html += "  var body = 'mode=' + currentMode;";
    html += "  if (currentMode === 'fixed') {";
    html += "    body += '&color=' + encodeURIComponent(document.getElementById('colorPicker').value);";
    html += "  } else {";
    html += "    body += '&speed=' + document.getElementById('speedSlider').value;";
    html += "  }";
    html += "  fetch('/pick_color', { method: 'POST', headers: { 'Content-Type': 'application/x-www-form-urlencoded' }, body: body })";
    html += "  .then(response => response.text())";
    html += "  .then(data => {";
    html += "    document.getElementById('result').innerText = data;";
    html += "    document.getElementById('currentMode').innerText = currentMode === 'fixed' ? 'Cor Fixa' : 'Jet Colormap';";
    html += "  })";
    html += "  .catch(error => { document.getElementById('result').innerText = 'Erro: ' + error; });";
    html += "}";
    html += "</script></body></html>";
    server.send(200, "text/html", html);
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
    String html = "<!DOCTYPE html><html><head>";
    html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
    html += "<title>Show Text</title>";
    html += "<style>";
    html += "body { font-family: Arial, sans-serif; display: flex; justify-content: center; align-items: center; height: 100vh; margin: 0; background: #f0f0f0; }";
    html += ".container { text-align: center; background: white; padding: 30px; border-radius: 10px; box-shadow: 0 2px 10px rgba(0,0,0,0.1); }";
    html += "h1 { color: #333; }";
    html += "input[type='text'] { width: 250px; padding: 10px; font-size: 16px; border: 1px solid #ccc; border-radius: 5px; }";
    html += "button { margin-top: 20px; padding: 15px 30px; font-size: 18px; background: #4CAF50; color: white; border: none; border-radius: 5px; cursor: pointer; }";
    html += "button:hover { background: #45a049; }";
    html += "#result { margin-top: 15px; font-size: 16px; color: #666; }";
    html += "</style></head><body>";
    html += "<div class='container'>";
    html += "<h1>Show Text</h1>";
    html += "<input type='text' id='textInput' placeholder='Enter text...'>";
    html += "<br><button onclick='sendText()'>Send Text</button>";
    html += "<p id='result'></p>";
    html += "</div>";
    html += "<script>";
    html += "function sendText() {";
    html += "  var text = document.getElementById('textInput').value;";
    html += "  fetch('/show_text', { method: 'POST', headers: { 'Content-Type': 'application/x-www-form-urlencoded' }, body: 'text=' + encodeURIComponent(text) })";
    html += "  .then(response => response.text())";
    html += "  .then(data => { document.getElementById('result').innerText = data; })";
    html += "  .catch(error => { document.getElementById('result').innerText = 'Error: ' + error; });";
    html += "}";
    html += "</script></body></html>";
    server.send(200, "text/html", html);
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
    String html = "<!DOCTYPE html><html><head>";
    html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
    html += "<title>Set Scroll Delay</title>";
    html += "<style>";
    html += "body { font-family: Arial, sans-serif; display: flex; justify-content: center; align-items: center; height: 100vh; margin: 0; background: #f0f0f0; }";
    html += ".container { text-align: center; background: white; padding: 30px; border-radius: 10px; box-shadow: 0 2px 10px rgba(0,0,0,0.1); }";
    html += "h1 { color: #333; }";
    html += "input[type='number'] { width: 150px; padding: 10px; font-size: 16px; border: 1px solid #ccc; border-radius: 5px; text-align: center; }";
    html += "button { margin-top: 20px; padding: 15px 30px; font-size: 18px; background: #4CAF50; color: white; border: none; border-radius: 5px; cursor: pointer; }";
    html += "button:hover { background: #45a049; }";
    html += "#result { margin-top: 15px; font-size: 16px; color: #666; }";
    html += ".current { margin-bottom: 20px; font-size: 14px; color: #888; }";
    html += "</style></head><body>";
    html += "<div class='container'>";
    html += "<h1>Set Scroll Delay</h1>";
    html += "<p class='current'>Current delay: " + String(scrollDelay) + " ms</p>";
    html += "<input type='number' id='delayInput' min='1' max='1000' value='" + String(scrollDelay) + "' placeholder='1-1000 ms'>";
    html += "<br><button onclick='sendDelay()'>Set Delay</button>";
    html += "<p id='result'></p>";
    html += "</div>";
    html += "<script>";
    html += "function sendDelay() {";
    html += "  var delay = document.getElementById('delayInput').value;";
    html += "  fetch('/set_delay', { method: 'POST', headers: { 'Content-Type': 'application/x-www-form-urlencoded' }, body: 'delay=' + encodeURIComponent(delay) })";
    html += "  .then(response => response.text())";
    html += "  .then(data => { document.getElementById('result').innerText = data; })";
    html += "  .catch(error => { document.getElementById('result').innerText = 'Error: ' + error; });";
    html += "}";
    html += "</script></body></html>";
    server.send(200, "text/html", html);
  }
}

void handleIRReceiverPage() {
  // Serve the IR receiver HTML page with WebSocket
  String html = "<!DOCTYPE html><html><head>";
  html += "<meta charset='UTF-8'>";
  html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
  html += "<title>Receptor IR</title>";
  html += "<style>";
  html += "body { font-family: Arial, sans-serif; display: flex; justify-content: center; align-items: center; min-height: 100vh; margin: 0; background: linear-gradient(135deg, #667eea 0%, #764ba2 100%); }";
  html += ".container { text-align: center; background: white; padding: 40px; border-radius: 15px; box-shadow: 0 4px 20px rgba(0,0,0,0.2); min-width: 350px; }";
  html += "h1 { color: #333; margin-bottom: 10px; }";
  html += ".ir-data { background: #f8f9fa; border-radius: 10px; padding: 25px; margin: 20px 0; }";
  html += ".ir-field { display: flex; justify-content: space-between; padding: 12px 0; border-bottom: 1px solid #eee; }";
  html += ".ir-field:last-child { border-bottom: none; }";
  html += ".ir-label { color: #666; font-weight: bold; }";
  html += ".ir-value { color: #333; font-family: 'Courier New', monospace; font-size: 1.1em; }";
  html += ".ir-code { color: #667eea; font-size: 1.3em; font-weight: bold; }";
  html += ".no-signal { color: #999; font-style: italic; }";
  html += ".status { display: flex; align-items: center; justify-content: center; gap: 10px; margin-bottom: 20px; }";
  html += ".status-dot { width: 12px; height: 12px; border-radius: 50%; background: #ccc; }";
  html += ".status-dot.connected { background: #4CAF50; animation: pulse 1.5s infinite; }";
  html += ".status-dot.disconnected { background: #f44336; }";
  html += "@keyframes pulse { 0%, 100% { opacity: 1; } 50% { opacity: 0.5; } }";
  html += ".status-text { font-size: 14px; }";
  html += ".icon { font-size: 2em; margin-bottom: 15px; }";
  html += ".flash { animation: flash 0.3s; }";
  html += "@keyframes flash { 0%, 100% { background: #f8f9fa; } 50% { background: #e3f2fd; } }";
  html += "</style></head><body>";
  html += "<div class='container'>";
  html += "<div class='icon'>&#128225;</div>";
  html += "<h1>Receptor Infravermelho</h1>";
  html += "<div class='status'><div class='status-dot' id='statusDot'></div><span class='status-text' id='statusText'>Conectando...</span></div>";
  html += "<div class='ir-data' id='irData'>";
  html += "<p class='no-signal'>Aguardando sinal IR...</p>";
  html += "</div>";
  html += "</div>";

  // JavaScript for WebSocket
  html += "<script>";
  html += "var ws;";
  html += "var reconnectInterval;";
  html += "function connect() {";
  html += "  ws = new WebSocket('ws://' + location.hostname + ':81/');";
  html += "  ws.onopen = function() {";
  html += "    document.getElementById('statusDot').className = 'status-dot connected';";
  html += "    document.getElementById('statusText').innerText = 'Aguardando sinais IR...';";
  html += "    if (reconnectInterval) { clearInterval(reconnectInterval); reconnectInterval = null; }";
  html += "  };";
  html += "  ws.onclose = function() {";
  html += "    document.getElementById('statusDot').className = 'status-dot disconnected';";
  html += "    document.getElementById('statusText').innerText = 'Desconectado. Reconectando...';";
  html += "    if (!reconnectInterval) { reconnectInterval = setInterval(connect, 3000); }";
  html += "  };";
  html += "  ws.onmessage = function(event) {";
  html += "    var data = JSON.parse(event.data);";
  html += "    var irData = document.getElementById('irData');";
  html += "    irData.innerHTML = '<div class=\"ir-field\"><span class=\"ir-label\">Protocolo:</span><span class=\"ir-value\">' + data.protocol + '</span></div>';";
  html += "    irData.innerHTML += '<div class=\"ir-field\"><span class=\"ir-label\">Codigo:</span><span class=\"ir-value ir-code\">0x' + data.code + '</span></div>';";
  html += "    irData.innerHTML += '<div class=\"ir-field\"><span class=\"ir-label\">Bits:</span><span class=\"ir-value\">' + data.bits + '</span></div>';";
  html += "    irData.classList.remove('flash');";
  html += "    void irData.offsetWidth;";
  html += "    irData.classList.add('flash');";
  html += "  };";
  html += "}";
  html += "connect();";
  html += "</script></body></html>";

  server.send(200, "text/html", html);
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

void setup(void) {
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, 0);

  // Initialize RGB LED pins as output
  pinMode(PIN_RED, OUTPUT);
  pinMode(PIN_GREEN, OUTPUT);
  pinMode(PIN_BLUE, OUTPUT);

  // setup initial text message
  curMessage[0] = newMessage[0] = '\0';
  strcpy(curMessage, "Desafie-se!");

  Serial.begin(115200);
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

  if (MDNS.begin("esp8266")) { Serial.println("MDNS responder started"); }

  server.on("/", handleRoot);
  server.on("/ac_control", HTTP_GET, handleACControl);
  server.on("/ac_control", HTTP_POST, handleACControl);
  server.on("/pick_color", HTTP_GET, handlePickColor);
  server.on("/pick_color", HTTP_POST, handlePickColor);
  server.on("/show_text", HTTP_GET, handleShowText);
  server.on("/show_text", HTTP_POST, handleShowText);
  server.on("/set_delay", HTTP_GET, handleSetDelay);
  server.on("/set_delay", HTTP_POST, handleSetDelay);
  server.on("/ir_receiver", HTTP_GET, handleIRReceiverPage);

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

  // Initialize IR receiver pin as input
  pinMode(PIN_IR_RECV, INPUT);
  irReceiver.enableIRIn();
  Serial.println("IR receiver started");

  // Initialize IR emitter
  irSender.begin();
  Serial.println("IR emitter started on D6");

  // Initialize WebSocket server
  webSocket.begin();
  Serial.println("WebSocket server started on port 81");

  server.begin();
  Serial.println("HTTP server started");
}

void loop(void) {
  server.handleClient();
  webSocket.loop();
  MDNS.update();
  scrollText();
  updateJetColorAnimation();
  handleIRReceiver();
}
