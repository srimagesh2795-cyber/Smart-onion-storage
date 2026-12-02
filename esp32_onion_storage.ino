/*
 * Onion Storage Monitor & Controller - ESP32
 *
 * Sensors : DHT22 (temp + humidity), MQ-135 (ammonia / spoilage gas)
 * Outputs : Relay 1 = ventilation fan, Relay 2 = dehumidifier/heater, Buzzer alarm
 * Extras  : Wi-Fi web dashboard (auto-refresh) + JSON endpoint at /data
 *
 * Libraries (Arduino Library Manager):
 *   - "DHT sensor library" by Adafruit
 *   - "Adafruit Unified Sensor"
 *
 * Wiring:
 *   DHT22 data  -> GPIO 4  (10k pull-up to 3.3V)
 *   MQ-135 AO   -> GPIO 34 (use a voltage divider if the module outputs 5V)
 *   Fan relay   -> GPIO 26
 *   Dehum relay -> GPIO 27
 *   Buzzer      -> GPIO 25
 */

#include <WiFi.h>
#include <WebServer.h>
#include "DHT.h"

// ---------- USER SETTINGS ----------
const char* WIFI_SSID = "YOUR_WIFI_NAME";
const char* WIFI_PASS = "YOUR_WIFI_PASSWORD";

// Ideal range for cured onions in ambient ventilated storage.
// For cold storage (0-4 C) change these values.
float TEMP_MAX     = 30.0;   // C  - fan ON above this
float TEMP_MIN     = 20.0;   // C  - below this, fan OFF
float HUM_MAX      = 70.0;   // %  - dehumidifier ON above this
float HUM_MIN      = 60.0;   // %  - dehumidifier OFF below this
int   GAS_ALARM    = 2200;   // raw ADC (0-4095); calibrate in fresh air first
const float HYST   = 1.0;    // hysteresis to avoid relay chatter

// ---------- PINS ----------
#define DHT_PIN     4
#define DHT_TYPE    DHT22
#define GAS_PIN     34
#define FAN_PIN     26
#define DEHUM_PIN   27
#define BUZZER_PIN  25

// Most relay modules are active LOW. Set to false if yours is active HIGH.
const bool RELAY_ACTIVE_LOW = true;

// ---------- GLOBALS ----------
DHT dht(DHT_PIN, DHT_TYPE);
WebServer server(80);

float temperature = NAN;
float humidity    = NAN;
int   gasValue    = 0;
bool  fanOn       = false;
bool  dehumOn     = false;
bool  alarmOn     = false;

unsigned long lastRead = 0;
const unsigned long READ_INTERVAL = 5000;  // ms

// ---------- HELPERS ----------
void setRelay(uint8_t pin, bool on) {
  digitalWrite(pin, (on ^ RELAY_ACTIVE_LOW) ? HIGH : LOW);
}

int readGasAveraged() {
  long sum = 0;
  for (int i = 0; i < 10; i++) {
    sum += analogRead(GAS_PIN);
    delay(5);
  }
  return sum / 10;
}

void readSensors() {
  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (!isnan(t)) temperature = t;
  if (!isnan(h)) humidity = h;
  gasValue = readGasAveraged();
}

void controlLogic() {
  if (isnan(temperature) || isnan(humidity)) return;  // keep last state on sensor error

  // Ventilation fan: on when hot, or when gas is high (to flush ammonia/CO2)
  if (temperature > TEMP_MAX || gasValue > GAS_ALARM) fanOn = true;
  else if (temperature < TEMP_MAX - HYST && gasValue < GAS_ALARM - 200) fanOn = false;

  // Dehumidifier: on when too humid
  if (humidity > HUM_MAX) dehumOn = true;
  else if (humidity < HUM_MAX - 5.0 * HYST) dehumOn = false;

  // Alarm: gas high, or conditions well outside safe range
  alarmOn = (gasValue > GAS_ALARM) || (temperature > TEMP_MAX + 5) || (humidity > HUM_MAX + 15);

  setRelay(FAN_PIN, fanOn);
  setRelay(DEHUM_PIN, dehumOn);
  digitalWrite(BUZZER_PIN, alarmOn ? HIGH : LOW);
}

String statusText() {
  if (alarmOn) return "ALERT";
  if (humidity > HUM_MAX || temperature > TEMP_MAX) return "WARNING";
  return "OK";
}

// ---------- WEB ----------
void handleData() {
  String json = "{";
  json += "\"temperature\":" + String(temperature, 1) + ",";
  json += "\"humidity\":" + String(humidity, 1) + ",";
  json += "\"gas\":" + String(gasValue) + ",";
  json += "\"fan\":" + String(fanOn ? "true" : "false") + ",";
  json += "\"dehumidifier\":" + String(dehumOn ? "true" : "false") + ",";
  json += "\"status\":\"" + statusText() + "\"}";
  server.send(200, "application/json", json);
}

const char PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html><head>
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Onion Storage</title>
<style>
 body{font-family:sans-serif;background:#f4efe6;margin:0;padding:16px;color:#333}
 h1{font-size:1.4rem}
 .grid{display:grid;grid-template-columns:repeat(2,1fr);gap:12px}
 .card{background:#fff;border-radius:12px;padding:14px;box-shadow:0 1px 4px #0002}
 .big{font-size:1.8rem;font-weight:bold}
 .OK{color:#2e7d32}.WARNING{color:#ef6c00}.ALERT{color:#c62828}
</style></head><body>
<h1>Onion Storage Monitor</h1>
<div class="card"><div>Status</div><div id="status" class="big">--</div></div><br>
<div class="grid">
 <div class="card"><div>Temperature</div><div class="big"><span id="t">--</span> &deg;C</div></div>
 <div class="card"><div>Humidity</div><div class="big"><span id="h">--</span> %</div></div>
 <div class="card"><div>Gas (raw)</div><div class="big" id="g">--</div></div>
 <div class="card"><div>Fan / Dehumidifier</div><div class="big" id="r">--</div></div>
</div>
<script>
async function load(){
  try{
    const d=await (await fetch('/data')).json();
    t.textContent=d.temperature; h.textContent=d.humidity; g.textContent=d.gas;
    r.textContent=(d.fan?'ON':'OFF')+' / '+(d.dehumidifier?'ON':'OFF');
    status.textContent=d.status; status.className='big '+d.status;
  }catch(e){}
}
load(); setInterval(load,5000);
</script></body></html>
)rawliteral";

void handleRoot() { server.send_P(200, "text/html", PAGE); }

// ---------- SETUP / LOOP ----------
void setup() {
  Serial.begin(115200);
  pinMode(FAN_PIN, OUTPUT);
  pinMode(DEHUM_PIN, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  setRelay(FAN_PIN, false);
  setRelay(DEHUM_PIN, false);
  digitalWrite(BUZZER_PIN, LOW);

  analogReadResolution(12);
  dht.begin();

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Connecting to Wi-Fi");
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
    delay(500);
    Serial.print(".");
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("\nConnected. Open http://");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("\nWi-Fi failed. Running offline (control still works).");
  }

  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.begin();
}

void loop() {
  server.handleClient();

  // Reconnect Wi-Fi if dropped
  static unsigned long lastWifiTry = 0;
  if (WiFi.status() != WL_CONNECTED && millis() - lastWifiTry > 30000) {
    lastWifiTry = millis();
    WiFi.reconnect();
  }

  if (millis() - lastRead >= READ_INTERVAL) {
    lastRead = millis();
    readSensors();
    controlLogic();
    Serial.printf("T=%.1fC H=%.1f%% Gas=%d Fan=%d Dehum=%d Status=%s\n",
                  temperature, humidity, gasValue, fanOn, dehumOn, statusText().c_str());
  }
}
