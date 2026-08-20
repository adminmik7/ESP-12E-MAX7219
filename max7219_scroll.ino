// Бегущий текст на 4 каскадированных матрицах MAX7219 (8x8) по шине DATA/CLK/LOAD.
// Wi-Fi: подключение к заданной сети, веб-интерфейс для настройки текста/скорости/яркости.

#include <LedControl.h>
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <ArduinoJson.h>
#include <EEPROM.h>
#include <avr/pgmspace.h>

#define DATA_PIN    13
#define CLK_PIN     14
#define LOAD_PIN    4
#define NUM_DEVICES 4

LedControl lc = LedControl(DATA_PIN, CLK_PIN, LOAD_PIN, NUM_DEVICES);

// ---------------- Wi-Fi (только STA) ----------------
#define DEF_WIFI_SSID    "sis"
#define DEF_WIFI_PASS    "+3752961846@"
#define CONNECT_TIMEOUT_MS 15000L

// ---------------- Настройки дисплея ----------------
#define MAX_MSG   32
#define MAX_SSID  32
#define MAX_PASS  64

const int FONT_W     = 5;
const char SPACING   = 2;
const uint8_t TOTAL_COLS = NUM_DEVICES * 8;

// Зеркала (компиляционные флаги).
#define MIRROR_H       true
#define MIRROR_GLYPH   true
#define MIRROR_MODULES true
#define TEST_DOT       false

// ---------- Шрифт 5x7: [символ][колонка], бит 0 = верхняя строка ----------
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

// ---------------- Состояние дисплея ----------------
uint8_t bitmap[256];
int msgWidth = 0;
int scrollPos = 0;   // позиция скролла: 0 .. (msgWidth + TOTAL_COLS - 1)

#define DEFAULT_TEXT        "HELLO ESP12E"
#define DEFAULT_BRIGHTNESS  8
#define DEFAULT_SPEED       25

char     message[MAX_MSG + 1] = DEFAULT_TEXT;
uint8_t  brightness          = DEFAULT_BRIGHTNESS;
int      speed               = DEFAULT_SPEED;

// Сохранённая Wi-Fi сеть.
char ssid[MAX_SSID + 1] = DEF_WIFI_SSID;
char passw[MAX_PASS + 1] = DEF_WIFI_PASS;

// ---------------- EEPROM ----------------
#define EE_MAGIC    0xA7
#define EE_OFFSET   0

void saveConfig() {
    int len = strlen(message);
    if (len > MAX_MSG) len = MAX_MSG;
    EEPROM.write(EE_OFFSET, EE_MAGIC);
    for (int i = 0; i < MAX_MSG; i++)
        EEPROM.write(EE_OFFSET + 1 + i, i < len ? message[i] : 0x00);
    int b = EE_OFFSET + 1 + MAX_MSG;
    int s = b + 1;
    int ssid0 = s + 1;
    int pass0 = ssid0 + MAX_SSID;
    EEPROM.write(b, brightness);
    EEPROM.write(s, (uint8_t)(speed & 0xFF));
    for (int i = 0; i < MAX_SSID; i++) {
        char c = (i < (int)strlen(ssid)) ? ssid[i] : 0;
        EEPROM.write(ssid0 + i, c);
    }
    for (int i = 0; i < MAX_PASS; i++) {
        char c = (i < (int)strlen(passw)) ? passw[i] : 0;
        EEPROM.write(pass0 + i, c);
    }
    EEPROM.commit();
}

void loadConfig() {
    if (EEPROM.read(EE_OFFSET) != EE_MAGIC) return;
    for (int i = 0; i < MAX_MSG; i++) message[i] = EEPROM.read(EE_OFFSET + 1 + i);
    message[MAX_MSG] = 0;
    int b = EE_OFFSET + 1 + MAX_MSG;
    int s = b + 1;
    int ssid0 = s + 1;
    int pass0 = ssid0 + MAX_SSID;
    brightness = EEPROM.read(b);
    speed      = EEPROM.read(s);
    for (int i = 0; i < MAX_SSID; i++) { char c = EEPROM.read(ssid0 + i); ssid[i] = c ? c : 0; if (!c) break; }
    for (int i = 0; i < MAX_PASS; i++) { char c = EEPROM.read(pass0 + i); passw[i] = c ? c : 0; if (!c) break; }
    ssid[MAX_SSID] = 0;
    passw[MAX_PASS] = 0;
    if (brightness > 15) brightness = DEFAULT_BRIGHTNESS;
    if (speed < 5 || speed > 200) speed = DEFAULT_SPEED;
}

// ---------------- Логика дисплея ----------------
int charIndex(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a';
    if (c >= '0' && c <= '9') return 26 + (c - '0');
    return -1;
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
            int gc = FONT_W - 1 - c;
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

void restartMessage() {
    buildBitmap(message);
#if TEST_DOT
    scrollPos = 0;
#else
    scrollPos = 0;
#endif
}

// Рендер одного кадра: экранная колонка x -> колонка текста.
// Формула: tc = (msgWidth - TOTAL_COLS) + x + scrollPos
// При scrollPos=0 текст целиком справа за экраном, при росте — движется влево.
void renderFrame() {
#if TEST_DOT
    for (int d = 0; d < NUM_DEVICES; d++) lc.clearDisplay(d);
    int x = scrollPos % TOTAL_COLS;
    int dIdx, col8;
    if (MIRROR_MODULES) {
        dIdx = NUM_DEVICES - 1 - x / 8;
        col8 = x % 8;
    } else {
        dIdx = x / 8;
        col8 = x % 8;
    }
    lc.setLed(dIdx, 4, col8, true);
#else
    for (int x = 0; x < TOTAL_COLS; x++) {
        int tc = scrollPos + x - TOTAL_COLS;

        uint8_t val = 0;
        if (tc >= 0 && tc < msgWidth) {
            val = bitmap[tc];
#if MIRROR_H
            val = bitReverse(val);
#endif
        }

        int dIdx, col8;
        if (MIRROR_MODULES) {
            dIdx = NUM_DEVICES - 1 - x / 8;
            col8 = x % 8;
        } else {
            dIdx = x / 8;
            col8 = x % 8;
        }

        lc.setColumn(dIdx, col8, val);
    }
#endif
}

// ---------------- Веб-сервер ----------------
ESP8266WebServer server(80);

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
  .status{text-align:center;margin-top:12px;padding:8px;border-radius:4px;font-weight:bold}
  .ok{background:#d4edda;color:#155724}
</style>
</head><body>

<h2>ESP Config</h2>

<div class="card">
  <label>Текст на дисплее:</label>
  <input type="text" id="msg" maxlength="32" placeholder="сообщение...">

  <label>Яркость (0-15):</label>
  <input type="range" id="br" min="0" max="15" value="8" oninput="document.getElementById('bv').textContent=this.value">
  <span id="bv"></span>

  <label>Скорость (мс, меньше=быстрее):</label>
  <input type="range" id="spd" min="2" max="200" value="25" oninput="document.getElementById('sv').textContent=this.value">
  <span id="sv"></span>

  <button onclick="saveDisplay()">Сохранить дисплей</button>
</div>

<div class="card">
  <h3 style="margin-top:0">Wi-Fi (для смены сети)</h3>
  <label>SSID:</label>
  <input type="text" id="wssid" placeholder="название сети...">
  <label>Пароль:</label>
  <input type="password" id="wpass" placeholder="пароль...">
  <button onclick="saveWifi()">Подключиться</button>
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

async function saveWifi(){
  const s=document.getElementById('wssid').value;
  const p=document.getElementById('wpass').value;
  document.getElementById('status').innerHTML='<div class="ok">Подключение...</div>';
  try{
    await fetch('/wifi',{method:'POST',body:new URLSearchParams({ssid:s,pass:p})});
    document.getElementById('status').innerHTML='<div class="ok">Сохранено. Перезагрузка...</div>';
    setTimeout(()=>location.reload(),3000);
  }catch(e){
    document.getElementById('status').innerHTML='<div class="err">Ошибка</div>';
  }
}

async function loadState(){
  const s=await api('/state');
  if(s.msg)document.getElementById('msg').value=s.msg;
  if(s.brightness!==undefined){document.getElementById('br').value=s.brightness;document.getElementById('bv').textContent=s.brightness;}
  if(s.speed!==undefined){document.getElementById('spd').value=s.speed;document.getElementById('sv').textContent=s.speed;}
}
loadState();
</script>
</body></html>
)=====";

void handleRoot() { server.send_P(200, "text/html", HTML_INDEX); }

void handleState() {
    StaticJsonDocument<512> doc;
    doc["msg"] = message;
    doc["brightness"] = brightness;
    doc["speed"] = speed;
    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}

void handleWifiConnect() {
    String s = server.arg("ssid");
    String p = server.arg("pass");
    if (s.length() == 0) {
        server.send(400, "application/json", "{\"error\":\"empty ssid\"}");
        return;
    }
    strncpy(ssid, s.c_str(), MAX_SSID);
    ssid[MAX_SSID] = 0;
    strncpy(passw, p.c_str(), MAX_PASS);
    passw[MAX_PASS] = 0;
    saveConfig();
    server.send(200, "application/json", "{\"ok\":true}");
    delay(500);
    ESP.restart();
}

void handleSettings() {
    String t = server.arg("text");
    if (t.length() <= MAX_MSG) {
        strncpy(message, t.c_str(), MAX_MSG + 1);
        message[MAX_MSG] = 0;
    }
    uint8_t b = server.arg("brightness").toInt();
    if (b >= 0 && b <= 15) brightness = b;
    int spd = server.arg("speed").toInt();
    if (spd >= 2 && spd <= 200) speed = spd;
    restartMessage();
    applyBrightness();
    saveConfig();
    server.send(200, "application/json", "{\"ok\":true}");
}

void handleNotFound() { server.send(404); }

// ---------------- Setup / Loop ----------------
unsigned long connectStart = 0;

void setup() {
    Serial.begin(115200);
    Serial.setDebugOutput(true);
    Serial.println();
    Serial.println("=== ESP12E MAX7219 Scroll ===");

    EEPROM.begin(512);
    loadConfig();

    // Инициализация матриц.
    for (int d = 0; d < NUM_DEVICES; d++) {
        lc.shutdown(d, false);
        lc.clearDisplay(d);
    }
    restartMessage();
    applyBrightness();

    // Wi-Fi STA: подключаемся к сохранённой сети.
    WiFi.mode(WIFI_STA);
    WiFi.begin(ssid, passw);
    connectStart = millis();
    Serial.printf("Подключение к '%s'...\n", ssid);

    server.on("/", handleRoot);
    server.on("/api/state", handleState);
    server.on("/wifi", HTTP_POST, handleWifiConnect);
    server.on("/settings", HTTP_POST, handleSettings);
    server.onNotFound(handleNotFound);
    server.begin();
    Serial.println("Web-сервер запущен.");
}

void loop() {
    // Веб-сервер.
    if (WiFi.status() == WL_CONNECTED) {
        server.handleClient();
    } else if (millis() - connectStart > CONNECT_TIMEOUT_MS && millis() < 120000UL) {
        // Периодически пробуем переподключиться в первые 2 минуты.
        Serial.print(".");
        delay(10);
    }

    // Бегущий текст.
    static unsigned long lastFrame = 0;
    if (millis() - lastFrame >= speed) {
        lastFrame = millis();
        renderFrame();

        int totalScroll = msgWidth + TOTAL_COLS;
        scrollPos++;
        if (scrollPos >= totalScroll) scrollPos = 0;
    }
}
