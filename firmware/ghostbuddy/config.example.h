// ===================== GhostBuddy - configuracao =====================
// Copie este arquivo para config.h (mesma pasta) e edite. O config.h nao vai pro Git.

// --- Wi-Fi (rede 2.4 GHz; o ESP32 nao conecta em 5 GHz) ---
#define WIFI_SSID      "NOME_DA_SUA_REDE"
#define WIFI_PASSWORD  "SENHA_DA_REDE"

// --- Fuso horario (POSIX). Brasilia/Sao Paulo, sem horario de verao: ---
#define TIMEZONE       "<-03>3"

// --- Localizacao para o clima (Open-Meteo, nao precisa de chave) ---
// Pegue no Google Maps: botao direito no mapa -> copie as coordenadas.
#define LATITUDE       -23.55
#define LONGITUDE      -46.63
#define CITY_NAME      "Sao Paulo"

// --- Display ---
// 0 = normal, 2 = girado 180 graus (se a tela aparecer de cabeca pra baixo)
#define DISPLAY_ROTATION 0
// 1 = display SSD1306 (0.96" ou alguns 1.3"); 0 = SH1106 (padrao do 1.3")
#define DISPLAY_SSD1306 1
// Pinos I2C do display (DevKit V1: SDA=21, SCL=22)
#define PIN_SDA 21
#define PIN_SCL 22

// --- Botao de trocar tela ---
// Botao entre este pino e o GND (sem resistor). O BOOT da placa tambem funciona.
// Toque curto = proxima tela; segurar 1 s = volta pra carinha.
#define BUTTON_PIN 4                // D4
#define AUTO_ROTATE 0               // 1 = tambem troca de tela sozinho

// --- Comportamento ---
#define SCREEN_SECONDS        8     // tempo de cada tela no rodizio (se AUTO_ROTATE 1)
#define NOTIFY_SECONDS        10    // tempo que a notificacao fica na tela
#define WEATHER_UPDATE_MIN    15    // atualizar clima a cada X minutos
#define SLEEP_HOUR_START      23    // carinha com sono a partir de...
#define SLEEP_HOUR_END        7     // ...ate
#define DIM_AT_NIGHT          1     // 1 = diminui o brilho a noite
