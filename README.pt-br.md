# Servidor de Controle IoT NodeMCU

Um dispositivo IoT controlado pela web baseado em ESP8266 (NodeMCU) com comunicação WebSocket em tempo real, controle remoto infravermelho, gerenciamento de LED RGB, exibição de texto em matriz de LEDs e detecção de distância.

## Recursos

- **Painel de Controle Web**: Dashboard centralizado para gerenciar todos os recursos do dispositivo
- **Controle Remoto IR**: Enviar e receber comandos infravermelhos com armazenamento persistente
- **Controle de LED RGB**: Seleção de cor fixa ou animação automática de mapa colorido Jet
- **Exibição em Matriz de LEDs**: Texto rolante em 4 matrizes MAX7219
- **Detecção de Distância**: Medições do sensor VL53L0X Time-of-Flight em tempo real via WebSocket
- **Atualizações em Tempo Real**: Servidor WebSocket para transmissão de dados instantânea
- **Armazenamento Persistente**: Armazenamento de comandos IR baseado em LittleFS (10 posições)
- **Suporte mDNS**: Acesse o dispositivo em `esp8266.local`

## Requisitos de Hardware

- **Microcontrolador**: NodeMCU v2 (ESP8266)
- **Matriz de LEDs**: 4 dispositivos MAX7219 (hardware FC16)
- **LED RGB**: LED RGB com catodo comum
- **Componentes IR**: Módulos receptor e transmissor infravermelho
- **Sensor de Distância**: Sensor VL53L0X Time-of-Flight
- **Conexões**:
  - SPI da Matriz: D5 (CLK), D7 (DATA), D8 (CS)
  - LED RGB: D1 (Verde), D2 (Vermelho), D3 (Azul)
  - Receptor IR: D6
  - Transmissor IR: D0
  - I2C do Sensor: D3 (SDA), D4 (SCL)

## Configuração de Software

### Bibliotecas Necessárias

Instale estas bibliotecas via Arduino Library Manager:

- WebSocketsServer
- MD_MAX72xx
- IRremoteESP8266
- ArduinoJson
- VL53L0X

Bibliotecas integradas (núcleo ESP8266):
- ESP8266WiFi
- ESP8266WebServer
- ESP8266mDNS
- LittleFS
- Wire

### Configuração WiFi

Edite o topo de `HelloServer.ino` para definir suas credenciais WiFi:

```cpp
#define STASSID "seu_ssid"
#define STAPSK "sua_senha"
```

## Compilar e Fazer Upload

### Usando Arduino CLI

```bash
# Compilar
arduino-cli compile --fqbn esp8266:esp8266:nodemcuv2 HelloServer

# Fazer upload (ajuste a porta conforme necessário)
arduino-cli upload --fqbn esp8266:esp8266:nodemcuv2 --port /dev/ttyUSB0 HelloServer
```

### Usando Arduino IDE

1. Abra `HelloServer.ino` no Arduino IDE
2. Selecione a Placa: `NodeMCU 1.0 (ESP8266-12E)`
3. Selecione a Porta: Sua porta USB
4. Clique em Upload

## Endpoints da API Web

### Painel de Controle
- **GET** `/` - Dashboard principal com links para todos os recursos

### Controle IR
- **GET** `/ir_control` - Interface de comando IR
- **POST** `/ir_control` - Enviar comando IR de uma posição
- **GET/POST** `/ir_commands` - Gerenciar armazenamento de comandos IR (posições 0-9)
- **GET** `/ir_receiver` - Receptor IR com assistente de salvamento

### Controle de LED
- **GET/POST** `/pick_color` - Controle de LED RGB (cor fixa ou animação Jet)
- **GET/POST** `/show_text` - Exibir texto rolante na matriz
- **GET/POST** `/set_delay` - Ajustar velocidade de rolagem do texto (1-1000ms)

### Sensores
- **GET** `/distance` - Exibição de sensor de distância em tempo real

### Utilitários
- **GET** `/gif` - Gerador de GIF com cores aleatórias
- **GET** `/inline` - Endpoint de verificação de integridade

## Servidor WebSocket

**Porta**: 81

### Formato de Mensagem

**Dados do Sensor de Distância:**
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

**Dados do Receptor IR:**
```json
{
  "protocol": "NEC",
  "code": "0x1234ABCD",
  "bits": 32,
  "timestamp": 12345678
}
```

## Convenções de Nomenclatura

Este projeto segue estas convenções de nomenclatura para consistência e manutenibilidade:

### Convenções de Código C++

#### Variáveis

- **Variáveis globais**: `camelCase` com nomes descritivos
  - Exemplos: `scrollDelay`, `lastDistance`, `newMessageAvailable`
  - Evite letras únicas, exceto para contadores de loop (`i`, `j`, `k`)

- **Constantes**: `UPPER_SNAKE_CASE`
  - Exemplos: `MAX_DEVICES`, `MESG_SIZE`, `PIN_GREEN`
  - Definições de pino: `PIN_<FUNCAO>` (ex: `PIN_IR_RECV`)

- **Variáveis locais**: `camelCase`
  - Mantenha nomes concisos mas significativos
  - Exemplo: `delayValue`, `distanceData`

#### Funções

- **Funções manipuladoras**: `handle<Recurso>` (prefixo PascalCase)
  - Exemplos: `handleDistance()`, `handleIRReceiver()`, `handlePickColor()`

- **Funções auxiliares**: `<verbo><Substantivo>` (camelCase)
  - Exemplos: `parseHexColor()`, `updateJetColorAnimation()`, `broadcastDistanceData()`

- **Funções de inicialização**: `init<Componente>`
  - Exemplos: `initVL53LXX()`, `initMatrix()`

#### Arquivos

- **Sketch principal**: `HelloServer.ino` (PascalCase)
- **Arquivos web**: servidos dinamicamente, sem arquivos separados
- **Configuração**: `CLAUDE.md` para orientação de IA, `README.md` para documentação

#### Elementos HTML/CSS/JavaScript

- **IDs**: `kebab-case` (minúsculas com hífens)
  - Exemplos: `status-dot`, `distance-box`, `color-picker`

- **Classes**: `kebab-case`
  - Exemplos: `.container`, `.distance-label`, `.send-btn`

- **Atributos de dados**: `data-<nome>` (minúsculas)
  - Exemplos: `data-slot`, `data-protocol`

### Convenções de Comentários

- **Comentários de função**: Breve descrição antes da assinatura da função
  ```cpp
  // Manipula página de controle IR - lista comandos salvos e os envia
  void handleIRControl() { ... }
  ```

- **Lógica complexa**: Comentários inline explicando "por quê", não "o quê"
  ```cpp
  // Medição assíncrona não-bloqueante para evitar congelar loop principal
  if (millis() - lastReadTime >= DISTANCE_READ_INTERVAL) { ... }
  ```

- **Comentários TODO**: Use formato `// TODO:` com contexto
  ```cpp
  // TODO: Adicionar rotação EEPROM para histórico de comandos
  ```

## Estrutura do Projeto

```
HelloServer/
├── HelloServer.ino      # Sketch principal com todos os recursos
├── README.md            # Documentação em inglês
├── README.pt-br.md      # Documentação em português
└── CLAUDE.md            # Orientação para assistente de IA
```

## Formato de Armazenamento JSON

### Arquivo de Comandos IR (`/ir_commands.json`)

```json
{
  "commands": [
    {
      "protocol": "NEC",
      "code": "0x1234ABCD",
      "bits": 32,
      "description": "TV Ligar"
    },
    null,
    null,
    ...
  ]
}
```

## Solução de Problemas

### Problemas de Conexão WiFi
- Verifique SSID e senha no código
- Verifique a intensidade do sinal WiFi
- Reinicie o dispositivo

### Matriz de LEDs Não Exibe
- Verifique as conexões de pino SPI (D5, D7, D8)
- Verifique se a biblioteca `MD_MAX72xx` está instalada
- Certifique-se de que os 4 dispositivos MAX7219 estão conectados em série corretamente

### Sensor de Distância Não Funciona
- Verifique conexões I2C (D3=SDA, D4=SCL)
- Verifique endereço I2C do VL53L0X: 0x29
- Monitore a saída Serial para mensagens de inicialização

### Conexão WebSocket Falha
- Certifique-se de que o servidor WebSocket está em execução (porta 81)
- Verifique as configurações do firewall
- Verifique se o nome do host/IP é acessível

## Dicas de Desempenho

- Rolagem de texto usa máquina de estado não-bloqueante para UI responsiva
- Leituras do sensor de distância são assíncronas com intervalo de 100ms
- Transmissões WebSocket enviam apenas quando há novos dados disponíveis
- Comandos LittleFS são rápidos e não bloqueiam o loop principal

## Melhorias Futuras

- [ ] Agendamento/automação de comandos
- [ ] Histórico de comandos baseado em EEPROM
- [ ] Atualizações OTA de firmware
- [ ] Suporte para sensores adicionais
- [ ] Interface de aplicativo móvel

## Licença

Este projeto é fornecido como está para uso educacional e pessoal.

## Suporte

Para dúvidas ou problemas, consulte:
- CLAUDE.md para orientação de desenvolvimento
- Monitor Serial do Arduino IDE para depuração (115200 baud)
- Logs do console em DevTools do navegador para problemas do lado do cliente
