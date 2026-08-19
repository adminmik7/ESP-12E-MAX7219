// Бегущий текст на 4 каскадированных матрицах MAX7219 (8x8) по шине DATA/CLK/LOAD.
// + Веб-интерфейс: настройка текста/скорости/яркости, поиск и подключение Wi-Fi.
//   Если сеть не найдена -> плата сама поднимает точку доступа "esp32"/"12345678"
//   и показывает страницу выбора сети. Настройки (текст + Wi-Fi) хранятся в EEPROM.

#include <LedControl.h>
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>   // класс ESP8266WebServer
#include <DNSServer.h>          // captive portal DNS
#include <ArduinoJson.h>        // JSON-ответы для веб-API
#include <EEPROM.h>
#include <avr/pgmspace.h>       // PROGMEM / pgm_read_byte (на ESP8266 no-op shim)

#define DATA_PIN    13      // SI/DIN на первый модуль каскада
#define CLK_PIN     14      // CLK, общий для всех модулей
#define LOAD_PIN    4       // LAT/CS (LOAD), общий для всех модулей
#define NUM_DEVICES 4       // количество матриц в каскаде

LedControl lc = LedControl(DATA_PIN, CLK_PIN, LOAD_PIN, NUM_DEVICES);

// ---------------- Wi-Fi ----------------
#define DEF_WIFI_SSID    "sis"             // сеть по умолчанию при первом запуске
#define DEF_WIFI_PASS    "+3752961846@"
#define AP_SSID          "esp32"           // точка доступа для настройки
#define AP_PASS          "12345678"
#define CONNECT_TIMEOUT_MS 20000L         // сколько ждать сеть перед переходом в AP

// ---------------- Настройки дисплея (управляются с веб-страницы) ----------------
#define MAX_MSG   32        // максимальная длина текста, символов
#define MAX_SSID  32
#define MAX_PASS  64

const int FONT_W     = 5;                       // ширина глифа, колонок
const char SPACING   = 2;                       // межсимвольный интервал, колонок
const uint8_t TOTAL_COLS = NUM_DEVICES * 8;     // 32 колонки полосы

// Зеркала — компиляционные флаги (изменение требует пересборки).
#define MIRROR_H       false   // переворот всей ленты по горизонтали + направление анимации
#define MIRROR_GLYPH   true    // зеркало каждой буквы отдельно
#define MIRROR_MODULES true    // порядок модулей в каскаде перевёрнут
// ДИАГНОСТИКА: одна бегущая точка вместо текста.
#define TEST_DOT       false

// ---------- Шрифт 5x7: [символ][строка], бит 0 = верхняя строка ----------
const uint8_t FONT[][5] PROGMEM = {
    /*A*/{0x0E,0x11,0x11,0x11,0x0E},  /*B*/{0x1F,0x11,0x1F,0x11,0x1F},
    /*C*/{0x0E,0x11,0x11,0x11,0x0E},  /*D*/{0x1F,0x11,0x11,0x11,0x1F},
    /*E*/{0x1F,0x10,0x1E,0x10,0x1F},  /*F*/{0x1F,0x10,0x1E,0x10,0x10},
    /*G*/{0x0E,0x11,0x17,0x11,0x0F},  /*H*/{0x11,0x11,0x1F,0x11,0x11},
    /*I*/{0x0E,0x04,0x04,0x04,0x0E},  /*J*/{0x07,0x02,0x02,0x02,0x0C},
    /*K*/{0x11,0x12,0x1C,0x12,0x11},  /*L*/{0x10,0x10,0x10,0x10,0x1F},
    /*M*/{0x11,0x1B,0x15,0x11,0x11},  /*N*/{0x11,0x19,0x15,0x13,0x11},
    /*O*/{0x0E,0x11,0x11,0x11,0x0E},  /*P*/{0x1F,0x11,0x1F,0x10,0x10},
    /*Q*/{0x0E,0x11,0x15,0x12,0x0D},  /*R*/{0x1F,0x11,0x1F,0x14,0x13},
    /*S*/{0x0F,0x10,0x0E,0x01,0x1E},  /*T*/{0x1F,0x04,0x04,0x04,0x04},
    /*U*/{0x11,0x11,0x11,0x11,0x0E},  /*V*/{0x11,0x11,0x11,0x0A,0x04},
    /*W*/{0x11,0x11,0x15,0x1B,0x11},  /*X*/{0x11,0x0A,0x04,0x0A,0x11},
    /*Y*/{0x11,0x11,0x0E,0x04,0x04},  /*Z*/{0x1F,0x02,0x04,0x08,0x1F},
    /*0*/{0x0E,0x11,0x13,0x15,0x0E},  /*1*/{0x04,0x0C,0x04,0x04,0x0E},
    /*2*/{0x0E,0x01,0x0E,0x10,0x1F},  /*3*/{0x0E,0x01,0x06,0x01,0x0E},
    /*4*/{0x02,0x06,0x0C,0x1F,0x02},  /*5*/{0x1F,0x10,0x1E,0x01,0x0E},
    /*6*/{0x06,0x08,0x1E,0x11,0x0E},  /*7*/{0x1F,0x02,0x04,0x08,0x08},
    /*8*/{0x0E,0x11,0x0E,0x11,0x0E},  /*9*/{0x0E,0x11,0x0F,0x01,0x0E},
};

// ---------------- Состояние ----------------
uint8_t bitmap[256];       // растр сообщения: по байту на колонку дисплея
int msgWidth = 0;          // ширина сообщения в колонках (включая интервалы)
int pos      = TOTAL_COLS; // позиция: где сейчас находится 0-я колонка текста

// Значения по умолчанию.
#define DEFAULT_TEXT        "HELLO ESP12E MAX7219"
#define DEFAULT_BRIGHTNESS  8    // яркость 0..15
#define DEFAULT_SPEED       25   // мс между шагами (меньше = быстрее)

char     message[MAX_MSG + 1] = DEFAULT_TEXT;         // текущий текст
uint8_t  brightness          = DEFAULT_BRIGHTNESS;
int      speed               = DEFAULT_SPEED;

// Сохранённая Wi-Fi сеть.
char ssid[MAX_SSID + 1] = DEF_WIFI_SSID;
char passw[MAX_PASS + 1] = DEF_WIFI_PASS;
bool wifiSaved = false;        // в EEPROM уже записана сеть (иначе дефолт)

// ---------------- Хранение в EEPROM ----------------
#define EE_MAGIC    0xA7     // маркер: настройки уже были сохранены
#define EE_OFFSET   0        // начало области настроек

void saveConfig() {
    int len = strlen(message);
    if (len > MAX_MSG) len = MAX_MSG;
    EEPROM.write(EE_OFFSET, EE_MAGIC);
    for (int i = 0; i < MAX_MSG; i++)
        EEPROM.write(EE_OFFSET + 1 + i, i < len ? message[i] : 0x00); // нулевой хвост
    int b = EE_OFFSET + 1 + MAX_MSG;               // яркость (1 байт)
    int s = b + 1;                                  // скорость (1 байт)
    int wflag = s + 1;                              // флаг «сеть сохранена»
    int ssid0 = wflag + 1;                          // SSID (MAX_SSID)
    int pass0 = ssid0 + MAX_SSID;                   // пароль (MAX_PASS)
    EEPROM.write(b, brightness);
    EEPROM.write(s, (uint8_t)(speed & 0xFF));       // до 255 мс достаточно
    EEPROM.write(wflag, wifiSaved ? 1 : 0);
    for (int i = 0; i < MAX_SSID; i++) {
        char c = (i < (int)strlen(ssid)) ? ssid[i] : 0;
        EEPROM.write(ssid0 + i, c);
    }
    for (int i = 0; i < MAX_PASS; i++) {
        char c = (i < (int)strlen(passw)) ? passw[i] : 0;
        EEPROM.write(pass0 + i, c);
    }
    EEPROM.commit();                                // обязательно для ESP8266
}

void loadConfig() {
    if (EEPROM.read(EE_OFFSET) != EE_MAGIC) return;   // нет сохранённых -> дефолты
    for (int i = 0; i < MAX_MSG; i++) message[i] = EEPROM.read(EE_OFFSET + 1 + i);
    message[MAX_MSG] = 0;
    int b = EE_OFFSET + 1 + MAX_MSG;
    int s = b + 1;
    int wflag = s + 1;
    int ssid0 = wflag + 1;
    int pass0 = ssid0 + MAX_SSID;
    brightness = EEPROM.read(b);
    speed      = EEPROM.read(s);
    wifiSaved  = (EEPROM.read(wflag) != 0);
    for (int i = 0; i < MAX_SSID; i++) { char c = EEPROM.read(ssid0 + i); ssid[i] = c ? c : 0; if (!c) break; }
    for (int i = 0; i < MAX_PASS; i++) { char c = EEPROM.read(pass0 + i); passw[i] = c ? c : 0; if (!c) break; }
    ssid[MAX_SSID] = 0;
    passw[MAX_PASS] = 0;
    if (brightness > 15) brightness = DEFAULT_BRIGHTNESS;
    if (speed < 5)       speed = DEFAULT_SPEED;
}

// ---------------- Логика дисплея ----------------
int charIndex(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';         // 0..25
    if (c >= 'a' && c <= 'z') return c - 'a';         // строчные -> A-Z
    if (c >= '0' && c <= '9') return 26 + (c - '0');  // 26..35
    return -1;                                        // пробел/прочее
}

uint8_t bitReverse(uint8_t v) {
    uint8_t r = 0;
    for (int i = 0; i < 8; i++) if (v & (1 << i)) r |= (1 << (7 - i));
    return r;
}

void buildBitmap(const char *s) {
    msgWidth = 0;
    for (int ch = 0; s[ch]; ch++) {
        int idx = charIndex(s[ch]);
        if (idx < 0) {
            for (int k = 0; k < FONT_W + SPACING && msgWidth < (int)sizeof(bitmap); k++)
                bitmap[msgWidth++] = 0x00;
            continue;
        }
        for (int c = 0; c < FONT_W && msgWidth < (int)sizeof(bitmap); c++) {
#if MIRROR_GLYPH
            int gc = FONT_W - 1 - c;             // зеркало каждой буквы
#else
            int gc = c;
#endif
            uint8_t colVal = 0;
            for (int row = 0; row < FONT_W; row++)
                if (pgm_read_byte(&FONT[idx][row]) & (1 << gc))
                    colVal |= (1 << row);
            bitmap[msgWidth++] = colVal;
        }
        for (int k = 0; k < SPACING && msgWidth < (int)sizeof(bitmap); k++)
            bitmap[msgWidth++] = 0x00;
    }
}

void applyBrightness() {
    for (int d = 0; d < NUM_DEVICES; d++) lc.setIntensity(d, brightness);
}

// Пересборка растра и сброс позиции после изменения текста.
void restartMessage() {
    buildBitmap(message);
#if TEST_DOT
    pos = 0;
#else
    pos = TOTAL_COLS;               // старт за правым краем (движение влево)
#endif
}

// ---------------- Wi-Fi: режимы ----------------
enum WifiMode { WM_CONNECTING, WM_AP };
WifiMode wifiMode = WM_CONNECTING;

void startAP() {
    WiFi.mode(WIFI_AP);
    WiFi.softAPConfig(IPAddress(192, 168, 4, 1), IPAddress(192, 168, 4, 1), IPAddress(255, 255, 255, 0));
    WiFi.softAP(AP_SSID, AP_PASS);
    Serial.println();
    Serial.print("Сеть не найдена. Подключитесь к точке ");
    Serial.print(AP_SSID);
    Serial.print(" (пароль ");
    Serial.print(AP_PASS);
    Serial.println("), затем откройте http://192.168.4.1");
}

// ---------------- DNS-сервер для captive portal ----------------
DNSServer dnsServer;
const IPAddress DNS_ADDR(192, 168, 4, 1);

void startDNS() {
    dnsServer.start(53, "*", DNS_ADDR);   // все *.ap -> 192.168.4.1
}

// ---------------- Веб-сервер ----------------
ESP8266WebServer server(80);

// HTML-страница captive portal / настройки.
const char HTML_INDEX[] PROGMEM = R"=====(
<!DOCTYPE html>
<html><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>ESP Config</title>
<style>
  body{font-family:system-ui,sans-serif;max-width:420px;margin:30px auto;padding:0 16px;background:#f5f5f5;color:#222}
  h2{text-align:center;font-size:1.4em;margin-bottom:8px}
  .card{background:#fff;border-radius:8px;padding:16px;margin:12px 0;box-shadow:0 1px 3px rgba(0,0,0,.1)}
  label{font-weight:600;display:block;margin-top:8px}
  input[type=text],input[type=password]{width:100%;padding:8px;border:1px solid #ccc;border-radius:4px;box-sizing:border-box;font-size:14px;margin-top:2px}
  button{background:#0070e0;color:#fff;border:none;padding:10px 20px;border-radius:6px;font-size:15px;cursor:pointer;width:100%;margin-top:10px}
  button:hover{background:#005bb5}
  .net-list{list-style:none;padding:0;margin:8px 0 0}
  .net-list li{padding:8px 12px;border-bottom:1px solid #eee;display:flex;justify-content:space-between;align-items:center}
  .net-name{font-weight:600;font-size:14px}
  .net-sig{font-size:12px;color:#888}
  .status{text-align:center;margin-top:12px;padding:8px;border-radius:4px;font-weight:bold}
  .ok{background:#d4edda;color:#155724}
  .err{background:#f8d7da;color:#721c24}
</style>
</head><body>

<h2>⚙️ ESP Config</h2>

<div class="card">
  <label>Текст на дисплее:</label>
  <input type="text" id="msg" maxlength="32" placeholder="сообщение...">

  <label>Яркость (0-15):</label>
  <input type="range" id="br" min="0" max="15" value="8" oninput="document.getElementById('bv').textContent=this.value">
  <span id="bv"></span>

  <label>Скорость (мс, меньше=быстрее):</label>
  <input type="range" id="spd" min="2" max="200" value="25" oninput="document.getElementById('sv').textContent=this.value">
  <span id="sv"></span>

  <button onclick="saveDisplay()">💾 Сохранить дисплей</button>
</div>

<div class="card">
  <h3 style="margin-top:0">📶 Подключение к Wi-Fi</h3>
  <button onclick="scanNets()" id="scanBtn">🔍 Сканировать сети</button>
  <ul class="net-list" id="netList"></ul>

  <form onsubmit="connectWiFi(event)" style="margin-top:10px" id="connForm" hidden>
    <label>SSID:</label>
    <input type="text" name="ssid" readonly style="background:#f9f9f9">
    <label>Пароль:</label>
    <input type="password" name="pass" required placeholder="пароль сети...">
    <button type="submit">📡 Подключиться</button>
  </form>

  <div id="status"></div>
</div>

<script>
function api(path){return fetch('/api'+path).then(r=>r.json())}

async function saveDisplay(){
  const msg=document.getElementById('msg').value;
  const br=parseInt(document.getElementById('br').value);
  const spd=parseInt(document.getElementById('spd').value);
  await fetch('/settings?text='+encodeURIComponent(msg)+'&brightness='+br+'&speed='+spd,{method:'POST'});
}

async function scanNets(){
  document.getElementById('scanBtn').disabled=true;
  document.getElementById('netList').innerHTML='<li>Сканирование...</li>';
  const nets=await api('/wifi?scan=1');
  document.getElementById('scanBtn').disabled=false;
  if(!nets.length){document.getElementById('netList').innerHTML='<li style="color:#999">Ничего не найдено</li>';return}
  let html='';
  nets.forEach(n=>{
    const dbm=n.rssi||0;
    const level=dbm>-65?'🟢':dbm>-78?'🟡':'🔴';
    html+=`<li>
      <span><span class="net-name">${n.ssid}</span> ${level}<br><span class="net-sig">RSSI: ${dbm} dBm</span></span>
      <button style="width:auto;padding:4px 12px;margin:0;font-size:13px" onclick="showPass('${n.ssid.replace(/'/g,"\\'")}')">→</button>
    </li>`;
  });
  document.getElementById('netList').innerHTML=html;
}

function showPass(ssid){
  const f=document.getElementById('connForm');
  f.hidden=false;
  f.ssid.value=ssid;
  f.pass.focus();
}

async function connectWiFi(ev){
  ev.preventDefault();
  const fd=new FormData(ev.target);
  document.getElementById('status').innerHTML='<div class="ok">Подключение...</div>';
  try{
    await fetch('/wifi',{method:'POST',body:fd});
    document.getElementById('status').innerHTML='<div class="ok">✓ Подключено! Перезагрузка через 3 сек...</div>';
    setTimeout(()=>location.href='/connected',2000);
  }catch(e){
    document.getElementById('status').innerHTML='<div class="err">✗ Ошибка подключения</div>';
  }
}

async function loadState(){
  const s=await api('/state');
  if(s.msg)document.getElementById('msg').value=s.msg;
  if(s.brightness!==undefined){
    document.getElementById('br').value=s.brightness;
    document.getElementById('bv').textContent=s.brightness;
  }
  if(s.speed!==undefined){
    document.getElementById('spd').value=s.speed;
    document.getElementById('sv').textContent=s.speed;
  }
}

// Автозагрузка состояния при открытии страницы.
loadState();
</script>
</body></html>
)=====";

const char HTML_CONNECTED[] PROGMEM = R"=====(
<!DOCTYPE html><html><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>ESP Connected</title>
<style>body{font-family:system-ui,sans-serif;max-width:420px;margin:60px auto;text-align:center;padding:0 16px}
.card{background:#fff;border-radius:8px;padding:24px;box-shadow:0 1px 3px rgba(0,0,0,.1)}
.ok{color:#155724;font-size:2em;margin-bottom:8px}</h2>
.ips{font-family:monospace;background:#f5f5f5;padding:8px;border-radius:4px;margin:12px 0;word-break:break-all}
a{color:#0070e0}
</style></head><body>
<div class="card">
<div class="ok">✓</div>
<h2>Подключено к Wi-Fi</h2>
<p>IP-адрес устройства:</p>
<div class="ips">%IP%</div>
<p><a href="/">⚙️ Настройки</a></p>
<script>setTimeout(()=>location.href='/',30000)</script>
</div></body></html>
)=====";

// ---------- Обработчики API ----------
void handleRoot() {
    server.send_P(200, "text/html", HTML_INDEX);
}

void handleConnected() {
    String html = HTML_CONNECTED;
    html.replace("%IP%", WiFi.localIP().toString());
    server.send_P(200, "text/html", html.c_str());
}

// GET /api/state — текущее состояние (для автозагрузки страницы).
void handleState() {
    StaticJsonDocument<512> doc;
    doc["msg"] = message;
    doc["brightness"] = brightness;
    doc["speed"] = speed;
    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}

// GET /api/wifi?scan=1 — список доступных сетей.
void handleWifiScan() {
    if (server.argName(0) != "scan") { server.send(404); return; }

    int n = WiFi.scanNetworks(false, false);  // синхронное сканирование
    StaticJsonDocument<2048> doc;
    JsonArray arr = doc.to<JsonArray>();
    for (int i = 0; i < n; i++) {
        JsonObject o = arr.createNestedObject();
        o["ssid"] = WiFi.SSID(i);
        o["rssi"] = WiFi.RSSI(i);
        o["channel"] = WiFi.channel(i);
    }
    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);

    // Освободить ресурсы сканирования.
    WiFi.scanDelete();
}

// POST /wifi — подключение к выбранной сети.
void handleWifiConnect() {
    String s = server.arg("ssid");
    String p = server.arg("pass");

    if (s.length() == 0) {
        server.send(400, "application/json", "{\"error\":\"empty ssid\"}");
        return;
    }

    // Сохраняем в EEPROM.
    strncpy(ssid, s.c_str(), MAX_SSID);
    ssid[MAX_SSID] = 0;
    strncpy(passw, p.c_str(), MAX_PASS);
    passw[MAX_PASS] = 0;
    wifiSaved = true;

    // Пробуем подключиться (AP остаётся живым — WIFI_AP_STA).
    WiFi.disconnect(true);
    WiFi.mode(WIFI_AP_STA);
    WiFi.begin(ssid, passw);

    // Ждём подключения с таймаутом.
    int tries = 0;
    while (WiFi.status() != WL_CONNECTED && tries < 20) {
        delay(500);
        Serial.print('.');
        tries++;
    }
    Serial.println();

    if (WiFi.status() == WL_CONNECTED) {
        saveConfig();   // сохраняем только при успешном подключении
        String resp = "{\"ok\":true,\"ip\":\"";
        resp += WiFi.localIP().toString();
        resp += "\"}";
        server.send(200, "application/json", resp);
    } else {
        String resp = "{\"error\":\"connection_failed\"}";
        server.send(500, "application/json", resp);
    }
}

// POST /settings — сохранение параметров дисплея.
void handleSettings() {
    String t = server.arg("text");
    if (t.length() <= MAX_MSG) {
        strncpy(message, t.c_str(), MAX_MSG + 1);
        message[MAX_MSG] = 0;
    }

    uint8_t b = server.arg("brightness").toInt();
    if (b <= 15) brightness = b;

    int spd = server.arg("speed").toInt();
    if (spd >= 2 && spd <= 200) speed = spd;

    restartMessage();
    applyBrightness();
    saveConfig();
    server.send(200, "application/json", "{\"ok\":true}");
}

// ---------- Прочие маршруты ----------
void handleNotFound() { server.send(404); }

// ---------------- Setup / Loop ----------------
unsigned long connectStart = 0;
bool serving = false;   // true = AP запущен, обслуживаем веб-сервер

// Добавить все маршруты веб-сервера.
void addRoutes() {
    server.on("/", handleRoot);
    server.on("/connected", handleConnected);
    server.on("/api/state", handleState);
    server.on("/api/wifi", HTTP_GET, handleWifiScan);
    server.on("/wifi", HTTP_POST, handleWifiConnect);
    server.on("/settings", HTTP_POST, handleSettings);
    server.onNotFound(handleNotFound);
}

void setup() {
    Serial.begin(115200);
    Serial.setDebugOutput(true);   // отладка Wi-Fi в Serial
    Serial.println();
    Serial.println("=== ESP12E MAX7219 Scroll ===");

    EEPROM.begin(512);
    loadConfig();
    restartMessage();
    applyBrightness();

    // Включаем матрицы.
    lc.shutdown(0, false);  // разблокировать LED-драйвер (нормальный режим)
    lc.shutdown(1, false);
    lc.shutdown(2, false);
    lc.shutdown(3, false);
    lc.clearDisplay(0);
    lc.clearDisplay(1);
    lc.clearDisplay(2);
    lc.clearDisplay(3);

    // ---------- Определяем режим запуска ----------
    if (wifiSaved) {
        Serial.printf("EEPROM: сеть '%s' сохранена. Пробую подключиться...\r\n", ssid);
        WiFi.mode(WIFI_STA);
        WiFi.begin(ssid, passw);
        connectStart = millis();
        wifiMode = WM_CONNECTING;
    } else {
        Serial.println("EEPROM пусто — запускаю точку доступа.");
        startAP();
        addRoutes();
        startDNS();
        wifiMode = WM_AP;
        serving = true;
    }

    // Сервер запускаем всегда (работает на любом интерфейсе).
    server.begin();
    Serial.println("Web-сервер запущен.");
}

void loop() {
    // ===== Ждём подключения к сохранённой сети =====
    if (!serving && wifiMode == WM_CONNECTING) {
        server.handleClient();  // на случай если клиент подключился по уже существующей AP

        if (WiFi.status() == WL_CONNECTED) {
            Serial.printf("\r\n✓ Подключено к '%s'. IP: %s\r\n", ssid, WiFi.localIP().toString().c_str());
            startAP();
            addRoutes();
            startDNS();
            wifiMode = WM_AP;
            serving = true;
        }

        // Таймаут: поднимаем AP, если сеть не появилась.
        if (millis() - connectStart > CONNECT_TIMEOUT_MS) {
            Serial.printf("\r\n⚠ Не подключился к '%s' за %d мс. Запускаю точку доступа...\r\n", ssid, CONNECT_TIMEOUT_MS);
            startAP();
            addRoutes();
            startDNS();
            wifiMode = WM_AP;
            serving = true;
        }
    }

    // ===== AP запущен — обслуживаем веб-сервер и DNS =====
    if (serving) {
        dnsServer.processNextRequest();
        server.handleClient();
    }

    // ---------- Бегущий текст (всегда работает) ----------
    static unsigned long lastFrame = 0;
    if (millis() - lastFrame >= speed) {
        lastFrame = millis();
#if TEST_DOT
        // Одна точка бегает туда-сюда.
        lc.clearDisplay(0); lc.clearDisplay(1); lc.clearDisplay(2); lc.clearDisplay(3);
        int d = (pos % NUM_DEVICES);
        int col = pos % 8;
        lc.setLed(d, 7 - col, 4, true);   // середина матрицы
#else
        if (MIRROR_MODULES) {
            // Модули идут справа-налево: индекс модуля = (NUM_DEVICES - 1 - col/8).
            for (int x = 0; x < TOTAL_COLS && x < msgWidth + NUM_DEVICES; x++) {
                int px = pos + x;                          // колонка на виртуальной полосе
                if (px >= msgWidth) break;                 // за текстом пусто
                int dIdx = (NUM_DEVICES - 1 - ((TOTAL_COLS - 1 - (x % NUM_DEVICES))) / 1);
                if (dIdx < 0 || dIdx >= NUM_DEVICES) continue;
                int col8 = px % 8;
                uint8_t val = bitmap[px];
#if MIRROR_H
                val = bitReverse(val);
#endif
                for (int row = 0; row < 8; row++) {
                    lc.setLed(dIdx, row, col8, (val & (1 << row)));
                }
            }
        } else {
            // Прямой порядок модулей.
            for (int x = 0; x < TOTAL_COLS && x < msgWidth + NUM_DEVICES; x++) {
                int px = pos + x;
                if (px >= msgWidth) break;
                int dIdx = (TOTAL_COLS - 1 - x) / 8;
                int col8 = (TOTAL_COLS - 1 - x) % 8;
                uint8_t val = bitmap[px];
#if MIRROR_H
                val = bitReverse(val);
#endif
                for (int row = 0; row < 8; row++) {
                    lc.setLed(dIdx, row, col8, (val & (1 << row)));
                }
            }
        }
#endif
    }
}
