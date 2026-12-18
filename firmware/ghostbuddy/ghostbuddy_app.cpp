// =====================================================================
//  GhostBuddy - ESP32 DevKit V1 + OLED 1.3" SH1106 (I2C)
//  Hora (NTP), clima (Open-Meteo), notificacoes do PC e carinha animada.
//
//  Bibliotecas (Gerenciador de Bibliotecas da Arduino IDE):
//    - U8g2 (olikraus)
//    - ArduinoJson (Benoit Blanchon) v7
//  Placa: "ESP32 Dev Module" (pacote esp32 da Espressif)
//
//  Notificacoes chegam de 2 jeitos:
//    1) Pelo USB (Serial 115200), linha:  NOTIFY|app|titulo|texto
//       (o script pc/notify_bridge.py faz isso sozinho)
//    2) Pela rede: http://<ip-do-esp32>/notify?app=X&title=Y&body=Z
//  O PC tambem pode mandar a hora pelo USB:  TIME|<epoch>
//  Botao (BUTTON_PIN, padrao D4 -> GND) ou BOOT (GPIO0): troca de tela.
//  Toque curto = proxima tela / fecha notificacao. Segurar 1 s = volta pra carinha.
// =====================================================================
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <Wire.h>
#include <time.h>
#include <sys/time.h>
#include <U8g2lib.h>
#include <ArduinoJson.h>
#include "config.h"

#ifndef BUTTON_PIN
#define BUTTON_PIN 4
#endif
#ifndef AUTO_ROTATE
#define AUTO_ROTATE 0
#endif

#ifndef DISPLAY_SSD1306
#define DISPLAY_SSD1306 0
#endif
#if DISPLAY_SSD1306
U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(DISPLAY_ROTATION == 2 ? U8G2_R2 : U8G2_R0, U8X8_PIN_NONE);
#else
U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(DISPLAY_ROTATION == 2 ? U8G2_R2 : U8G2_R0, U8X8_PIN_NONE);
#endif
WebServer server(80);

// ----------------------------- estado --------------------------------
enum Screen { SCR_FACE, SCR_CLOCK, SCR_WEATHER, SCR_COUNT };
enum Mood { MOOD_HAPPY, MOOD_SURPRISED, MOOD_SLEEPY, MOOD_SAD };

Screen screen = SCR_FACE;
uint32_t screenSince = 0;
uint32_t manualUntil = 0;          // pausa o rodizio depois de apertar o botao

struct Notification { String app, title, body; };
const int QMAX = 6;
Notification queue_[QMAX];
int qHead = 0, qCount = 0;
bool showingNotif = false;
uint32_t notifSince = 0;
Notification current;
uint16_t notifToday = 0;
int lastDay = -1;

// clima
bool weatherOk = false;
float tempNow = 0, tempMax = 0, tempMin = 0;
int humidity = 0, wcode = 0, isDay = 1;
uint32_t lastWeather = 0;
bool weatherPending = true;

// carinha
uint32_t nextBlink = 0, blinkUntil = 0;
int lookX = 0, lookTarget = 0;
uint32_t nextLook = 0;
uint32_t surprisedUntil = 0;

// serial
String serialLine;

// ----------------------------- util ----------------------------------
bool timeValid() { return time(nullptr) > 1700000000; }

bool localNow(struct tm &t) {
  if (!timeValid()) return false;
  time_t now = time(nullptr);
  localtime_r(&now, &t);
  return true;
}

const char *DIAS[] = {"Domingo", "Segunda", "Terca", "Quarta", "Quinta", "Sexta", "Sabado"};
const char *MESES[] = {"jan", "fev", "mar", "abr", "mai", "jun", "jul", "ago", "set", "out", "nov", "dez"};

const char *weatherText(int c) {
  if (c == 0) return "Ceu limpo";
  if (c <= 2) return "Poucas nuvens";
  if (c == 3) return "Nublado";
  if (c == 45 || c == 48) return "Neblina";
  if (c >= 51 && c <= 57) return "Garoa";
  if (c >= 61 && c <= 67) return "Chuva";
  if (c >= 71 && c <= 77) return "Neve";
  if (c >= 80 && c <= 82) return "Pancadas";
  if (c >= 95) return "Tempestade";
  return "--";
}

Mood baseMood() {
  struct tm t;
  if (WiFi.status() != WL_CONNECTED && !timeValid()) return MOOD_SAD;
  if (localNow(t)) {
    int h = t.tm_hour;
    bool sleepy = SLEEP_HOUR_START > SLEEP_HOUR_END ? (h >= SLEEP_HOUR_START || h < SLEEP_HOUR_END)
                                                    : (h >= SLEEP_HOUR_START && h < SLEEP_HOUR_END);
    if (sleepy) return MOOD_SLEEPY;
  }
  return MOOD_HAPPY;
}

// --------------------------- notificacoes ----------------------------
String clip(const String &s, int n) { return s.length() > (unsigned)n ? s.substring(0, n) : s; }

void pushNotification(const String &app, const String &title, const String &body) {
  Notification n{clip(app, 40), clip(title, 80), clip(body, 240)};
  if (qCount == QMAX) { qHead = (qHead + 1) % QMAX; qCount--; }   // descarta a mais antiga
  queue_[(qHead + qCount) % QMAX] = n;
  qCount++;
  notifToday++;
  surprisedUntil = millis() + 1200;    // carinha leva um susto antes de mostrar
  Serial.printf("OK|%s\n", n.title.c_str());
}

bool popNotification(Notification &n) {
  if (!qCount) return false;
  n = queue_[qHead];
  qHead = (qHead + 1) % QMAX;
  qCount--;
  return true;
}

// ------------------------------ serial -------------------------------
// separa "A|B|C|D" em ate 4 partes
int splitPipe(const String &s, String out[], int maxParts) {
  int n = 0, start = 0;
  while (n < maxParts - 1) {
    int p = s.indexOf('|', start);
    if (p < 0) break;
    out[n++] = s.substring(start, p);
    start = p + 1;
  }
  out[n++] = s.substring(start);
  return n;
}

void handleSerialLine(String line) {
  line.trim();
  if (!line.length()) return;
  String parts[4];
  int n = splitPipe(line, parts, 4);
  if (parts[0] == "NOTIFY" && n >= 3) {
    String body = n >= 4 ? parts[3] : "";
    body.replace("\\n", " ");
    pushNotification(parts[1], parts[2], body);
  } else if (parts[0] == "TIME" && n >= 2) {
    if (!timeValid() || WiFi.status() != WL_CONNECTED) {
      struct timeval tv = {(time_t)parts[1].toInt(), 0};
      settimeofday(&tv, nullptr);
    }
    Serial.println("OK|TIME");
  } else if (parts[0] == "PING") {
    Serial.println("PONG|GhostBuddy");
  } else if (parts[0] == "SCREEN" && n >= 2) {
    screen = (Screen)(parts[1].toInt() % SCR_COUNT);
    screenSince = millis();
    manualUntil = millis() + 60000;
  }
}

void pollSerial() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n') { handleSerialLine(serialLine); serialLine = ""; }
    else if (c != '\r' && serialLine.length() < 600) serialLine += c;
  }
}

// ------------------------------- web ---------------------------------
void setupWeb() {
  server.on("/", []() {
    String ip = WiFi.localIP().toString();
    server.send(200, "text/plain; charset=utf-8",
                "GhostBuddy online\nEnvie: http://" + ip + "/notify?app=PC&title=Oi&body=Teste\n");
  });
  server.on("/notify", []() {
    if (!server.hasArg("title")) { server.send(400, "text/plain", "falta title"); return; }
    pushNotification(server.hasArg("app") ? server.arg("app") : "Rede", server.arg("title"),
                     server.hasArg("body") ? server.arg("body") : "");
    server.send(200, "text/plain", "ok");
  });
  server.begin();
}

// ------------------------------ clima --------------------------------
void fetchWeather() {
  if (WiFi.status() != WL_CONNECTED) return;
  WiFiClientSecure client;
  client.setInsecure();                       // Open-Meteo e publico; nao valida certificado
  HTTPClient http;
  char url[300];
  snprintf(url, sizeof(url),
           "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
           "&current=temperature_2m,relative_humidity_2m,weather_code,is_day"
           "&daily=temperature_2m_max,temperature_2m_min&timezone=auto&forecast_days=1",
           (double)LATITUDE, (double)LONGITUDE);
  http.setTimeout(8000);
  if (!http.begin(client, url)) return;
  int code = http.GET();
  if (code == 200) {
    JsonDocument doc;
    if (!deserializeJson(doc, http.getStream())) {
      tempNow = doc["current"]["temperature_2m"] | 0.0f;
      humidity = doc["current"]["relative_humidity_2m"] | 0;
      wcode = doc["current"]["weather_code"] | 0;
      isDay = doc["current"]["is_day"] | 1;
      tempMax = doc["daily"]["temperature_2m_max"][0] | 0.0f;
      tempMin = doc["daily"]["temperature_2m_min"][0] | 0.0f;
      weatherOk = true;
    }
  }
  http.end();
  lastWeather = millis();
}

// ------------------------------ desenho ------------------------------
// carinha do GhostBuddy (olhos ovais + sorriso)
void drawFace(int cx, int cy, float scale, Mood mood) {
  uint32_t now = millis();
  bool blinking = now < blinkUntil;
  int ex = (int)(17 * scale), ew = (int)(7 * scale), eh = (int)(10 * scale);
  int dx = lookX;

  for (int s = -1; s <= 1; s += 2) {
    int x = cx + s * ex + dx, y = cy - (int)(6 * scale);
    if (mood == MOOD_SURPRISED) {
      u8g2.drawFilledEllipse(x, y, ew + 1, eh + 2);
      u8g2.setDrawColor(0); u8g2.drawDisc(x, y + 2, 2); u8g2.setDrawColor(1);
    } else if (mood == MOOD_SLEEPY || blinking) {
      u8g2.drawBox(x - ew, y + (mood == MOOD_SLEEPY ? 2 : 0), ew * 2 + 1, 2);
    } else if (mood == MOOD_SAD) {
      u8g2.drawFilledEllipse(x, y + 2, ew, eh - 3);
      u8g2.drawLine(x - ew, y - eh + 2 - s * 2, x + ew, y - eh + 2 + s * 2);
    } else {
      u8g2.drawFilledEllipse(x, y, ew, eh);
      u8g2.setDrawColor(0); u8g2.drawDisc(x + dx / 2 - 2, y - 3, 2); u8g2.setDrawColor(1);   // brilho
    }
  }

  int my = cy + (int)(10 * scale);
  int mw = (int)(14 * scale);
  if (mood == MOOD_SURPRISED) {
    u8g2.drawEllipse(cx + dx, my + 2, 4, 5);
  } else if (mood == MOOD_SAD) {
    for (int i = -mw; i <= mw; i++) u8g2.drawPixel(cx + i, my + 4 - (int)(4.0f * (1 - (float)(i * i) / (mw * mw))));
  } else if (mood == MOOD_SLEEPY) {
    u8g2.drawEllipse(cx, my + 1, 3, 2);
    u8g2.setFont(u8g2_font_6x10_tf);
    int zz = (now / 600) % 3;
    u8g2.drawStr(cx + ex + ew + 4, cy - 10 - zz * 3, "z");
    if (zz > 0) u8g2.drawStr(cx + ex + ew + 9, cy - 16 - zz * 3, "z");
  } else {
    // sorriso: arco grosso
    for (int i = -mw; i <= mw; i++) {
      int yy = my + (int)(6.0f * scale * (1 - (float)(i * i) / (mw * mw)));
      u8g2.drawVLine(cx + i + dx / 2, yy - 1, 2);
    }
  }
}

void updateFaceAnim() {
  uint32_t now = millis();
  if (now > nextBlink) { blinkUntil = now + 140; nextBlink = now + random(2200, 6000); }
  if (now > nextLook) { lookTarget = random(-4, 5); nextLook = now + random(1500, 4500); }
  if (lookX < lookTarget) lookX++; else if (lookX > lookTarget) lookX--;
}

void drawStatusIcons() {
  // wifi: 3 barrinhas
  if (WiFi.status() == WL_CONNECTED) {
    u8g2.drawBox(120, 6, 2, 2); u8g2.drawBox(123, 4, 2, 4); u8g2.drawBox(126, 1, 2, 7);
  } else {
    u8g2.drawLine(120, 1, 127, 8); u8g2.drawLine(127, 1, 120, 8);
  }
  if (notifToday) {
    char b[6]; snprintf(b, sizeof(b), "%u", notifToday > 99 ? 99 : notifToday);
    u8g2.setFont(u8g2_font_5x7_tf);
    u8g2.drawRFrame(0, 0, 6 + 5 * strlen(b), 9, 2);
    u8g2.drawStr(3, 7, b);
  }
}

void drawScreenFace() {
  Mood m = millis() < surprisedUntil ? MOOD_SURPRISED : baseMood();
  drawFace(64, 28, 1.0f, m);
  struct tm t;
  u8g2.setFont(u8g2_font_6x10_tf);
  if (localNow(t)) {
    char b[8]; strftime(b, sizeof(b), "%H:%M", &t);
    u8g2.drawStr(64 - u8g2.getStrWidth(b) / 2, 63, b);
  }
  if (weatherOk) {
    char b[10]; snprintf(b, sizeof(b), "%.0f\xb0", tempNow);
    u8g2.drawStr(127 - u8g2.getStrWidth(b), 63, b);
  }
  drawStatusIcons();
}

void drawScreenClock() {
  struct tm t;
  if (!localNow(t)) {
    u8g2.setFont(u8g2_font_6x12_tf);
    u8g2.drawStr(8, 30, "Acertando a hora...");
    u8g2.drawStr(8, 46, WiFi.status() == WL_CONNECTED ? "(NTP)" : "(sem Wi-Fi)");
    return;
  }
  char hm[6], ss[4], d[24];
  strftime(hm, sizeof(hm), "%H:%M", &t);
  snprintf(ss, sizeof(ss), "%02d", t.tm_sec);
  u8g2.setFont(u8g2_font_logisoso32_tn);
  int w = u8g2.getStrWidth(hm);
  u8g2.drawStr((128 - w - 14) / 2, 42, hm);
  u8g2.setFont(u8g2_font_6x10_tf);
  u8g2.drawStr((128 - w - 14) / 2 + w + 3, 42, ss);
  snprintf(d, sizeof(d), "%s, %d %s", DIAS[t.tm_wday], t.tm_mday, MESES[t.tm_mon]);
  u8g2.drawStr(64 - u8g2.getStrWidth(d) / 2, 60, d);
  // mini carinha no canto
  drawFace(10, 8, 0.35f, millis() < surprisedUntil ? MOOD_SURPRISED : baseMood());
  drawStatusIcons();
}

void drawWeatherIcon(int x, int y, int c, bool day) {
  if (c <= 1) {
    if (day) { u8g2.drawDisc(x, y, 7); for (int a = 0; a < 8; a++) { float r = a * PI / 4; u8g2.drawLine(x + cos(r) * 10, y + sin(r) * 10, x + cos(r) * 13, y + sin(r) * 13); } }
    else { u8g2.drawDisc(x, y, 8); u8g2.setDrawColor(0); u8g2.drawDisc(x + 4, y - 3, 7); u8g2.setDrawColor(1); }
    return;
  }
  // nuvem
  u8g2.drawDisc(x - 6, y + 2, 5); u8g2.drawDisc(x + 1, y - 2, 7); u8g2.drawDisc(x + 8, y + 2, 5);
  u8g2.drawBox(x - 6, y + 2, 15, 6);
  if ((c >= 51 && c <= 67) || (c >= 80 && c <= 82))
    for (int i = -6; i <= 8; i += 5) u8g2.drawLine(x + i, y + 11, x + i - 2, y + 16);
  if (c >= 95) { u8g2.drawLine(x + 1, y + 9, x - 2, y + 14); u8g2.drawLine(x - 2, y + 14, x + 2, y + 14); u8g2.drawLine(x + 2, y + 14, x - 1, y + 19); }
}

void drawScreenWeather() {
  u8g2.setFont(u8g2_font_6x10_tf);
  u8g2.drawStr(0, 9, CITY_NAME);
  drawStatusIcons();
  if (!weatherOk) {
    u8g2.drawStr(0, 36, WiFi.status() == WL_CONNECTED ? "Buscando clima..." : "Sem Wi-Fi p/ clima");
    return;
  }
  drawWeatherIcon(20, 32, wcode, isDay);
  char b[16];
  snprintf(b, sizeof(b), "%.0f\xb0" "C", tempNow);
  u8g2.setFont(u8g2_font_logisoso22_tf);
  u8g2.drawUTF8(44, 42, b);
  u8g2.setFont(u8g2_font_6x10_tf);
  u8g2.drawStr(0, 63, weatherText(wcode));
  snprintf(b, sizeof(b), "%.0f/%.0f %d%%", tempMax, tempMin, humidity);
  u8g2.drawStr(127 - u8g2.getStrWidth(b), 63, b);
}

// quebra texto UTF-8 em linhas que cabem em maxW pixels
int drawWrapped(const String &text, int x, int y, int maxW, int lineH, int maxLines) {
  String word, line;
  int lines = 0;
  auto flush = [&](bool last) {
    if (lines < maxLines) {
      String l = line;
      if (lines == maxLines - 1 && !last) l += "...";
      u8g2.drawUTF8(x, y + lines * lineH, l.c_str());
    }
    lines++; line = "";
  };
  String t = text + " ";
  for (unsigned i = 0; i < t.length(); i++) {
    char c = t[i];
    if (c == ' ') {
      String cand = line.length() ? line + " " + word : word;
      if (u8g2.getUTF8Width(cand.c_str()) > maxW && line.length()) { flush(false); line = word; }
      else line = cand;
      word = "";
      if (lines >= maxLines) return lines;
    } else word += c;
  }
  if (line.length()) flush(true);
  return lines;
}

void drawNotification() {
  u8g2.setDrawColor(1);
  u8g2.drawBox(0, 0, 128, 12);
  u8g2.setDrawColor(0);
  u8g2.setFont(u8g2_font_6x10_tf);
  String app = current.app.length() ? current.app : "PC";
  u8g2.drawUTF8(14, 9, clip(app, 18).c_str());
  if (qCount) { char b[6]; snprintf(b, sizeof(b), "+%d", qCount); u8g2.drawStr(127 - u8g2.getStrWidth(b), 9, b); }
  // mini carinha surpresa no cabecalho
  u8g2.drawDisc(5, 5, 4); u8g2.setDrawColor(1); u8g2.drawPixel(4, 4); u8g2.drawPixel(6, 4);
  u8g2.setFont(u8g2_font_7x13B_tf);
  drawWrapped(current.title, 0, 25, 127, 13, 1);
  u8g2.setFont(u8g2_font_6x10_tf);
  drawWrapped(current.body, 0, 39, 127, 11, 3);
  // barra de tempo
  uint32_t el = millis() - notifSince;
  int w = 128 - (int)(128.0f * min(el, (uint32_t)(NOTIFY_SECONDS * 1000)) / (NOTIFY_SECONDS * 1000));
  u8g2.drawHLine(0, 63, w);
}

// ------------------------------ botao --------------------------------
void pollButton() {
  static bool last = HIGH;
  static uint32_t lastChange = 0, pressedAt = 0;
  static bool longDone = false;
  bool v = digitalRead(BUTTON_PIN) && digitalRead(0);   // qualquer um dos dois
  uint32_t now = millis();
  if (v != last && now - lastChange > 40) {
    lastChange = now;
    last = v;
    if (v == LOW) { pressedAt = now; longDone = false; }
    else if (!longDone) {                                  // soltou: toque curto
      if (showingNotif) showingNotif = false;              // fecha a notificacao
      else { screen = (Screen)((screen + 1) % SCR_COUNT); screenSince = now; manualUntil = now + 60000; }
    }
  }
  if (last == LOW && !longDone && now - pressedAt > 1000) {  // segurou 1 s
    longDone = true;
    showingNotif = false;
    screen = SCR_FACE; screenSince = now;
  }
}

// ------------------------------ setup --------------------------------
void setup() {
  Serial.begin(115200);
  pinMode(0, INPUT_PULLUP);
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  Wire.begin(PIN_SDA, PIN_SCL);
  // diagnostico: procura o display no I2C e mostra no Serial Monitor
  int found = 0, addr = 0;
  for (int a = 1; a < 127; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) { Serial.printf("I2C|0x%02X\n", a); found++; if (a == 0x3C || a == 0x3D) addr = a; }
  }
  if (!found) Serial.printf("I2C|nada encontrado (confira SDA=%d SCL=%d, 3V3 e GND)\n", PIN_SDA, PIN_SCL);
  if (addr == 0x3D) u8g2.setI2CAddress(0x3D * 2);
  u8g2.begin();
  u8g2.enableUTF8Print();
  randomSeed(esp_random());

  u8g2.clearBuffer();
  drawFace(64, 26, 1.0f, MOOD_HAPPY);
  u8g2.setFont(u8g2_font_6x10_tf);
  u8g2.drawStr(64 - u8g2.getStrWidth("GhostBuddy") / 2, 62, "GhostBuddy");
  u8g2.sendBuffer();

  WiFi.mode(WIFI_STA);
  WiFi.setHostname("ghostbuddy");
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  configTzTime(TIMEZONE, "a.st1.ntp.br", "pool.ntp.org", "time.google.com");
  setupWeb();
  screenSince = millis();
  Serial.println("PONG|GhostBuddy");
}

// ------------------------------- loop --------------------------------
void loop() {
  static uint32_t lastFrame = 0, lastWifiTry = 0;
  static bool wasConnected = false;
  uint32_t now = millis();

  pollSerial();
  pollButton();
  server.handleClient();

  bool conn = WiFi.status() == WL_CONNECTED;
  if (conn && !wasConnected) { Serial.printf("WIFI|%s\n", WiFi.localIP().toString().c_str()); weatherPending = true; }
  wasConnected = conn;
  if (!conn && now - lastWifiTry > 20000) { lastWifiTry = now; WiFi.disconnect(); WiFi.begin(WIFI_SSID, WIFI_PASSWORD); }

  if (conn && (weatherPending || now - lastWeather > WEATHER_UPDATE_MIN * 60000UL)) {
    weatherPending = false;
    fetchWeather();
  }

  struct tm t;
  if (localNow(t)) {
    if (lastDay != -1 && t.tm_mday != lastDay) notifToday = 0;
    lastDay = t.tm_mday;
#if DIM_AT_NIGHT
    static int lastContrast = -1;
    int c = baseMood() == MOOD_SLEEPY ? 10 : 200;
    if (c != lastContrast) { u8g2.setContrast(c); lastContrast = c; }
#endif
  }

  // notificacoes: espera o "susto" da carinha e mostra a proxima
  if (showingNotif && now - notifSince > NOTIFY_SECONDS * 1000UL) showingNotif = false;
  if (!showingNotif && qCount && now > surprisedUntil) {
    popNotification(current);
    showingNotif = true;
    notifSince = now;
  }

  // rodizio de telas
  if (AUTO_ROTATE && !showingNotif && now > manualUntil && now - screenSince > SCREEN_SECONDS * 1000UL) {
    screen = (Screen)((screen + 1) % SCR_COUNT);
    screenSince = now;
  }

  if (now - lastFrame >= 40) {        // ~25 fps
    lastFrame = now;
    updateFaceAnim();
    u8g2.clearBuffer();
    if (showingNotif) drawNotification();
    else if (now < surprisedUntil) { drawFace(64, 30, 1.2f, MOOD_SURPRISED); }
    else if (screen == SCR_FACE) drawScreenFace();
    else if (screen == SCR_CLOCK) drawScreenClock();
    else drawScreenWeather();
    u8g2.sendBuffer();
  }
}
