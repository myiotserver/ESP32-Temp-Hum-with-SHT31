#include <Arduino.h>
#include <Adafruit_SHT31.h>
#include <ArduinoJson.h>
#include <PubSubClient.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <Wire.h>
#include <esp_system.h>
#include <esp_random.h>

namespace {
constexpr uint8_t SDA_PIN = 21;
constexpr uint8_t SCL_PIN = 22;
constexpr uint32_t SENSOR_INTERVAL_MS = 5000;
constexpr uint32_t WIFI_RETRY_INTERVAL_MS = 10000;
constexpr uint32_t WIFI_AP_FALLBACK_MS = 30000;
constexpr uint32_t MQTT_RETRY_INTERVAL_MS = 5000;
constexpr uint32_t MQTT_SETUP_AP_DURATION_MS = 10UL * 60UL * 1000UL;
constexpr char SETUP_AP_PASSWORD[] = "sht31setup";

struct Settings {
  String wifiSsid;
  String wifiPassword;
  String mqttHost;
  uint16_t mqttPort = 1883;
  String mqttUser;
  String mqttPassword;
  String topicPrefix;
  String discoveryPrefix = "homeassistant";
};

Settings settings;
Preferences preferences;
WebServer webServer(80);
WiFiClient networkClient;
PubSubClient mqtt(networkClient);
Adafruit_SHT31 sht31 = Adafruit_SHT31();

String deviceId;
String deviceName;
String stateTopic;
String availabilityTopic;
String setupApCommandTopic;
bool sensorReady = false;
bool setupApActive = false;
bool mqttSetupApActive = false;
uint8_t pendingSetupApCommand = 0;
uint32_t mqttSetupApStarted = 0;
uint32_t lastSensorRead = 0;
uint32_t lastWifiAttempt = 0;
uint32_t disconnectedSince = 0;
uint32_t lastMqttAttempt = 0;

String htmlEscape(const String& value) {
  String escaped;
  escaped.reserve(value.length());
  for (size_t i = 0; i < value.length(); ++i) {
    char character = value[i];
    switch (character) {
      case '&': escaped += F("&amp;"); break;
      case '<': escaped += F("&lt;"); break;
      case '>': escaped += F("&gt;"); break;
      case '"': escaped += F("&quot;"); break;
      case '\'': escaped += F("&#39;"); break;
      default: escaped += character; break;
    }
  }
  return escaped;
}

String makeDeviceId() {
  String mac = WiFi.macAddress();
  mac.toLowerCase();
  mac.replace(":", "");
  return "esp32_sht31_" + mac;
}

String randomDeviceName() {
  constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
  char name[7] = {};
  bool hasLetter, hasDigit;
  do {
    hasLetter = hasDigit = false;
    for (uint8_t i = 0; i < 6; ++i) {
      name[i] = alphabet[esp_random() % (sizeof(alphabet) - 1)];
      hasLetter |= name[i] >= 'A' && name[i] <= 'Z';
      hasDigit |= name[i] >= '0' && name[i] <= '9';
    }
  } while (!hasLetter || !hasDigit);
  return String(name);
}

void loadSettings() {
  deviceName = randomDeviceName();
  // Read-write mode creates the namespace on first boot.
  if (!preferences.begin("sht31mon", false)) {
    Serial.println(F("[NVS] Gagal membuka konfigurasi; menggunakan default/setup AP"));
    return;
  }
  if (preferences.isKey("device_name")) {
    deviceName = preferences.getString("device_name", deviceName);
  } else if (preferences.putString("device_name", deviceName) != deviceName.length()) {
    Serial.println(F("[NVS] Gagal menyimpan device name; nama dapat berubah setelah restart"));
  }
  settings.wifiSsid = preferences.getString("wifi_ssid", "");
  settings.wifiPassword = preferences.getString("wifi_pass", "");
  settings.mqttHost = preferences.getString("mqtt_host", "");
  settings.mqttPort = preferences.getUShort("mqtt_port", 1883);
  settings.mqttUser = preferences.getString("mqtt_user", "");
  settings.mqttPassword = preferences.getString("mqtt_pass", "");
  settings.topicPrefix = preferences.getString("topic", "");
  settings.discoveryPrefix = preferences.getString("discovery", "homeassistant");
  preferences.end();
  Serial.println(settings.wifiSsid.length() ? F("[NVS] Konfigurasi Wi-Fi tersedia")
                                          : F("[NVS] Wi-Fi belum dikonfigurasi"));
}

bool saveSettings() {
  if (!preferences.begin("sht31mon", false)) return false;
  bool saved = true;
  // Core 2.x returns zero for both a successfully stored empty string and failure.
  auto putString = [](const char* key, const String& value) {
    size_t written = preferences.putString(key, value);
    if (value.length()) return written == value.length();
    return preferences.isKey(key) && preferences.getString(key, "invalid").length() == 0;
  };
  saved &= putString("wifi_ssid", settings.wifiSsid);
  saved &= putString("wifi_pass", settings.wifiPassword);
  saved &= putString("mqtt_host", settings.mqttHost);
  saved &= preferences.putUShort("mqtt_port", settings.mqttPort) == sizeof(uint16_t);
  saved &= putString("mqtt_user", settings.mqttUser);
  saved &= putString("mqtt_pass", settings.mqttPassword);
  saved &= putString("topic", settings.topicPrefix);
  saved &= putString("discovery", settings.discoveryPrefix);
  preferences.end();
  return saved;
}

String configPage() {
  String page = F(
      "<!doctype html><html lang='id'><head><meta charset='utf-8'>"
      "<meta name='viewport' content='width=device-width,initial-scale=1'>"
      "<title>ESP32 SHT31 Setup</title><style>"
      "body{font:16px system-ui;max-width:620px;margin:2rem auto;padding:0 1rem;"
      "background:#f4f6f8;color:#17202a}main{background:white;padding:1.5rem;"
      "border-radius:12px}label{display:block;margin:.9rem 0 .25rem}"
      "input,select{box-sizing:border-box;width:100%;padding:.65rem;border:1px solid #aab;"
      "border-radius:6px}button{margin-top:1.2rem;padding:.7rem 1.2rem;"
      "background:#1769aa;color:white;border:0;border-radius:6px}small{color:#555}"
      "</style></head><body><main><h1>ESP32 + SHT31</h1>"
      "<p>Isi Wi-Fi dan broker MQTT. Simpan konfigurasi akan me-restart ESP32.</p>"
      "<form method='post' action='/save'>");

  page += F("<h2>Wi-Fi</h2><button type='button' id='scan'>Scan Wi-Fi</button>"
            "<p id='scan-status' role='status' aria-live='polite'></p>"
            "<label for='networks'>Jaringan tersedia</label>"
            "<select id='networks' disabled><option value=''>Tekan Scan Wi-Fi</option></select>"
            "<label for='wifi-ssid'>SSID terpilih / hidden SSID</label>"
            "<input id='wifi-ssid' name='wifi_ssid' required maxlength='32' value='");
  page += htmlEscape(settings.wifiSsid);
  page += F("'><label>Password Wi-Fi</label><input name='wifi_password' type='password' "
            "autocomplete='new-password' placeholder='Kosongkan untuk mempertahankan password'>");
  page += F("<h2>MQTT</h2><label>Host / IP broker</label><input name='mqtt_host' required "
            "maxlength='128' value='");
  page += htmlEscape(settings.mqttHost);
  page += F("'><label>Port</label><input name='mqtt_port' type='number' min='1' max='65535' value='");
  page += String(settings.mqttPort);
  page += F("'><label>Username (opsional)</label><input name='mqtt_user' maxlength='64' value='");
  page += htmlEscape(settings.mqttUser);
  page += F("'><label>Password MQTT</label><input name='mqtt_password' type='password' "
            "autocomplete='new-password' placeholder='Kosongkan untuk mempertahankan password'>"
            "<label>Topic prefix telemetry</label><input name='topic' maxlength='128' value='");
  page += htmlEscape(settings.topicPrefix);
  page += F("'><small>Default dibuat otomatis dari MAC perangkat.</small>"
            "<label>Home Assistant discovery prefix</label><input name='discovery' "
            "maxlength='64' value='");
  page += htmlEscape(settings.discoveryPrefix);
  page += F("'><small>Biasanya: homeassistant</small><br><button type='submit'>Simpan &amp; restart</button>"
            "</form><p><small>Alamat AP setup: ESP32-SHT31-XXXXXX, password: sht31setup</small></p>"
            "</main>");
  page += F(R"JS(<script>
const scanButton = document.getElementById('scan');
const networks = document.getElementById('networks');
const scanStatus = document.getElementById('scan-status');
networks.addEventListener('change', () => {
  if (networks.value) document.getElementById('wifi-ssid').value = networks.value;
});
scanButton.addEventListener('click', async () => {
  scanButton.disabled = true;
  networks.disabled = true;
  networks.replaceChildren(new Option('Pilih jaringan', ''));
  scanStatus.textContent = 'Memindai Wi-Fi...';
  try {
    for (let attempt = 0; attempt < 15; ++attempt) {
      const controller = new AbortController();
      const timer = setTimeout(() => controller.abort(), 8000);
      let response, result;
      try {
        response = await fetch('/wifi-scan' + (attempt === 0 ? '?start=1' : ''),
                               {cache: 'no-store', signal: controller.signal});
        result = await response.json();
      } finally {
        clearTimeout(timer);
      }
      if (!response.ok) throw new Error(result.error || 'Scan Wi-Fi gagal.');
      if (result.status === 'scanning') {
        await new Promise(resolve => setTimeout(resolve, 1000));
        continue;
      }
      result.networks.sort((a, b) => b.rssi - a.rssi);
      const seen = new Set();
      for (const network of result.networks) {
        if (!network.ssid || seen.has(network.ssid)) continue;
        seen.add(network.ssid);
        networks.add(new Option(network.ssid + ' (' + network.rssi + ' dBm, ' +
                                (network.secure ? 'terproteksi' : 'terbuka') + ')', network.ssid));
      }
      networks.disabled = seen.size === 0;
      scanStatus.textContent = seen.size ? 'Pilih jaringan, lalu isi password Wi-Fi.' :
        'Tidak ada jaringan ditemukan. Scan ulang atau masukkan SSID manual.';
      return;
    }
    throw new Error('Scan melewati batas waktu. Coba lagi.');
  } catch (error) {
    scanStatus.textContent = error.name === 'AbortError' ?
      'Koneksi ke ESP32 timeout. Coba scan lagi.' : error.message;
  } finally {
    scanButton.disabled = false;
  }
});
</script></body></html>)JS");
  return page;
}

void handleWifiScan() {
  webServer.sendHeader("Cache-Control", "no-store");
  int16_t count = WiFi.scanComplete();
  if (webServer.arg("start") == "1" && count != WIFI_SCAN_RUNNING) {
    count = WiFi.scanNetworks(true);
  }
  if (count == WIFI_SCAN_RUNNING) {
    webServer.send(202, "application/json", "{\"status\":\"scanning\"}");
    return;
  }
  if (count < 0) {
    WiFi.scanDelete();
    webServer.send(503, "application/json", "{\"error\":\"Scan Wi-Fi gagal. Coba lagi.\"}");
    return;
  }

  JsonDocument document;
  document["status"] = "complete";
  JsonArray networks = document["networks"].to<JsonArray>();
  // WiFi scan accessors in core 2.x use uint8_t indices. Bound JSON memory usage.
  for (int16_t i = 0; i < count && i < 50; ++i) {
    String ssid = WiFi.SSID(i);
    if (!ssid.length()) continue;
    JsonObject network = networks.add<JsonObject>();
    network["ssid"] = ssid;
    network["rssi"] = WiFi.RSSI(i);
    network["secure"] = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
  }
  WiFi.scanDelete();
  if (document.overflowed()) {
    webServer.send(503, "application/json", "{\"error\":\"Memori scan tidak cukup. Coba lagi.\"}");
    return;
  }
  String payload;
  serializeJson(document, payload);
  webServer.send(200, "application/json", payload);
}

void handleSave() {
  String ssid = webServer.arg("wifi_ssid");
  String host = webServer.arg("mqtt_host");
  String portText = webServer.arg("mqtt_port");
  String topic = webServer.arg("topic");
  String discovery = webServer.arg("discovery");
  long port = portText.toInt();

  if (ssid.length() == 0 || host.length() == 0 || port < 1 || port > 65535 ||
      topic.indexOf(' ') >= 0 || discovery.indexOf(' ') >= 0) {
    webServer.send(400, "text/plain; charset=utf-8", "Konfigurasi tidak valid.");
    return;
  }

  settings.wifiSsid = ssid;
  settings.mqttHost = host;
  settings.mqttPort = static_cast<uint16_t>(port);
  settings.mqttUser = webServer.arg("mqtt_user");
  settings.topicPrefix = topic;
  settings.discoveryPrefix = discovery.length() ? discovery : "homeassistant";

  String wifiPassword = webServer.arg("wifi_password");
  String mqttPassword = webServer.arg("mqtt_password");
  if (wifiPassword.length()) settings.wifiPassword = wifiPassword;
  if (mqttPassword.length()) settings.mqttPassword = mqttPassword;

  if (!saveSettings()) {
    Serial.println(F("[NVS] Gagal menyimpan konfigurasi"));
    webServer.send(500, "text/plain; charset=utf-8", "Gagal menyimpan konfigurasi. Coba simpan kembali; lihat Serial Monitor.");
    return;
  }
  webServer.send(200, "text/html; charset=utf-8",
                 "<!doctype html><meta charset='utf-8'><p>Konfigurasi tersimpan. ESP32 akan restart...</p>");
  delay(800);
  ESP.restart();
}

void startSetupAP() {
  if (setupApActive) return;

  Serial.println(F("[AP] Memulai setup access point"));
  if (!WiFi.mode(WIFI_AP_STA)) {
    Serial.println(F("[AP] Gagal mengaktifkan mode AP+STA"));
    return;
  }
  String suffix = deviceId.substring(deviceId.length() - 6);
  String apName = "ESP32-SHT31-" + suffix;
  if (!WiFi.softAP(apName.c_str(), SETUP_AP_PASSWORD)) {
    Serial.println(F("Gagal memulai setup access point"));
    return;
  }
  setupApActive = true;
  Serial.print(F("Setup AP aktif: "));
  Serial.print(apName);
  Serial.print(F(" | IP: "));
  Serial.println(WiFi.softAPIP());
}

void stopSetupAP() {
  if (!setupApActive) return;
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  setupApActive = false;
}

void handleMqttMessage(char* topic, byte* payload, unsigned int length) {
  if (setupApCommandTopic != topic) return;
  // PubSubClient payload is length-delimited, not null-terminated.
  if (length == 2 && payload[0] == 'O' && payload[1] == 'N') {
    pendingSetupApCommand = 1;
  } else if (length == 3 && payload[0] == 'O' && payload[1] == 'F' && payload[2] == 'F') {
    pendingSetupApCommand = 2;
  } else {
    Serial.println(F("[MQTT] Perintah setup AP tidak valid; gunakan ON/OFF"));
  }
}

void handleSetupApCommand() {
  // Run Wi-Fi changes outside the MQTT callback.
  if (pendingSetupApCommand == 1) {
    startSetupAP();
    mqttSetupApActive = setupApActive;
    mqttSetupApStarted = millis();
    if (mqttSetupApActive) Serial.println(F("[AP] Setup via MQTT aktif selama 10 menit"));
  } else if (pendingSetupApCommand == 2) {
    mqttSetupApActive = false;
    if (WiFi.status() == WL_CONNECTED) stopSetupAP();
    Serial.println(F("[AP] Setup via MQTT dihentikan; fallback tetap tersedia jika Wi-Fi putus"));
  }
  pendingSetupApCommand = 0;
  if (mqttSetupApActive && millis() - mqttSetupApStarted >= MQTT_SETUP_AP_DURATION_MS) {
    mqttSetupApActive = false;
    if (WiFi.status() == WL_CONNECTED) stopSetupAP();
    Serial.println(F("[AP] Waktu setup via MQTT berakhir"));
  }
}

bool connectWifi(uint32_t timeoutMs) {
  if (settings.wifiSsid.length() == 0) return false;
  WiFi.begin(settings.wifiSsid.c_str(), settings.wifiPassword.c_str());
  Serial.print(F("Menghubungkan ke Wi-Fi"));
  uint32_t startedAt = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - startedAt < timeoutMs) {
    delay(250);
    Serial.print('.');
  }
  Serial.println();
  if (WiFi.status() != WL_CONNECTED) return false;
  Serial.print(F("Wi-Fi terhubung. IP: "));
  Serial.println(WiFi.localIP());
  disconnectedSince = 0;
  stopSetupAP();
  return true;
}

void setupWebServer() {
  webServer.on("/", HTTP_GET, []() {
    webServer.sendHeader("Location", "/config");
    webServer.send(302, "text/plain", "Buka /config");
  });
  webServer.on("/config", HTTP_GET, []() {
    webServer.send(200, "text/html; charset=utf-8", configPage());
  });
  webServer.on("/save", HTTP_POST, handleSave);
  webServer.on("/wifi-scan", HTTP_GET, handleWifiScan);
  webServer.onNotFound([]() {
    webServer.send(404, "text/plain; charset=utf-8", "Halaman tidak ditemukan. Buka /config.");
  });
  webServer.begin();
  Serial.println(F("[HTTP] Web server siap, buka /config"));
}

String discoveryPayload(const char* measurement, const char* unit, const char* deviceClass) {
  StaticJsonDocument<768> document;
  document["name"] = String("SHT31 ") + measurement;
  document["unique_id"] = deviceId + "_" + measurement;
  document["state_topic"] = stateTopic;
  document["availability_topic"] = availabilityTopic;
  document["payload_available"] = "online";
  document["payload_not_available"] = "offline";
  document["value_template"] = String("{{ value_json.") + measurement + " }}";
  document["unit_of_measurement"] = unit;
  document["device_class"] = deviceClass;
  document["state_class"] = "measurement";

  JsonObject device = document.createNestedObject("device");
  JsonArray identifiers = device.createNestedArray("identifiers");
  identifiers.add(deviceId);
  device["name"] = "ESP32-Dev-" + deviceName;
  device["manufacturer"] = "DIY by V-Labs";
  device["model"] = "ESP32-WROOM + SHT31";

  String payload;
  serializeJson(document, payload);
  return payload;
}

bool publishDiscovery(const char* measurement, const char* unit, const char* deviceClass) {
  String discoveryTopic = settings.discoveryPrefix + "/sensor/" + deviceId + "/" +
                          measurement + "/config";
  String payload = discoveryPayload(measurement, unit, deviceClass);
  return mqtt.publish(discoveryTopic.c_str(), payload.c_str(), true);
}

bool publishSetupApDiscovery() {
  JsonDocument document;
  document["name"] = "Aktifkan AP konfigurasi";
  document["unique_id"] = deviceId + "_setup_ap";
  document["command_topic"] = setupApCommandTopic;
  document["payload_press"] = "ON";
  document["retain"] = false;
  document["entity_category"] = "config";
  document["icon"] = "mdi:access-point";
  document["availability_topic"] = availabilityTopic;
  JsonObject device = document["device"].to<JsonObject>();
  device["identifiers"].to<JsonArray>().add(deviceId);
  device["name"] = "ESP32-Dev-" + deviceName;
  device["manufacturer"] = "DIY by V-Labs";
  device["model"] = "ESP32-WROOM + SHT31";
  device["configuration_url"] = "http://" + WiFi.localIP().toString() + "/config";
  String payload;
  serializeJson(document, payload);
  String topic = settings.discoveryPrefix + "/button/" + deviceId + "/setup_ap/config";
  return mqtt.publish(topic.c_str(), payload.c_str(), true);
}

void publishTelemetry() {
  if (!sensorReady) return;
  float temperature = sht31.readTemperature();
  float humidity = sht31.readHumidity();
  if (isnan(temperature) || isnan(humidity)) {
    Serial.println(F("Pembacaan SHT31 tidak valid"));
    return;
  }

  StaticJsonDocument<128> document;
  document["temperature"] = temperature;
  document["humidity"] = humidity;
  String payload;
  serializeJson(document, payload);

  Serial.print(F("Temperature: "));
  Serial.print(temperature, 2);
  Serial.print(F(" °C | Humidity: "));
  Serial.print(humidity, 2);
  Serial.println(F(" %"));

  if (!mqtt.publish(stateTopic.c_str(), payload.c_str(), true)) {
    Serial.println(F("Gagal publish telemetry MQTT"));
  }
}

void connectMqtt() {
  if (WiFi.status() != WL_CONNECTED || settings.mqttHost.length() == 0) return;
  mqtt.setServer(settings.mqttHost.c_str(), settings.mqttPort);
  mqtt.setBufferSize(1024);
  String clientId = deviceId;
  bool connected = mqtt.connect(
      clientId.c_str(), settings.mqttUser.length() == 0 ? nullptr : settings.mqttUser.c_str(),
      settings.mqttPassword.length() == 0 ? nullptr : settings.mqttPassword.c_str(),
      availabilityTopic.c_str(), 1, true, "offline");
  if (!connected) {
    Serial.print(F("Koneksi MQTT gagal, state="));
    Serial.println(mqtt.state());
    return;
  }

  Serial.println(F("MQTT terhubung"));
  if (!mqtt.subscribe(setupApCommandTopic.c_str(), 1)) {
    Serial.println(F("[MQTT] Subscribe perintah setup AP gagal; mencoba ulang koneksi"));
    mqtt.disconnect();
    return;
  }
  if (!publishSetupApDiscovery()) Serial.println(F("[MQTT] Discovery tombol setup AP gagal"));
  mqtt.publish(availabilityTopic.c_str(), "online", true);
  if (!publishDiscovery("temperature", "°C", "temperature") ||
      !publishDiscovery("humidity", "%", "humidity")) {
    Serial.println(F("Gagal mengirim MQTT Home Assistant discovery"));
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.printf("\n[BOOT] ESP32 SHT31 | reset_reason=%d | free_heap=%u\n",
                static_cast<int>(esp_reset_reason()), ESP.getFreeHeap());
  loadSettings();

  Serial.println(F("[WiFi] Inisialisasi STA"));
  if (!WiFi.mode(WIFI_STA)) Serial.println(F("[WiFi] Gagal mengaktifkan mode STA"));
  WiFi.setSleep(false);
  deviceId = makeDeviceId();
  if (settings.topicPrefix.length() == 0) settings.topicPrefix = "esp32_sht31/" + deviceId;
  stateTopic = settings.topicPrefix + "/state";
  availabilityTopic = settings.topicPrefix + "/availability";
  setupApCommandTopic = settings.topicPrefix + "/setup_ap/set";
  mqtt.setCallback(handleMqttMessage);

  // Make configuration available before probing external sensor hardware.
  if (settings.wifiSsid.length() != 0) connectWifi(15000);
  if (WiFi.status() != WL_CONNECTED) startSetupAP();
  setupWebServer();

  Serial.println(F("[I2C] Inisialisasi SHT31"));
  if (Wire.begin(SDA_PIN, SCL_PIN)) {
    Wire.setTimeOut(50);
    sensorReady = sht31.begin(0x44);
    if (!sensorReady) sensorReady = sht31.begin(0x45);
  } else {
    Serial.println(F("[I2C] Gagal memulai bus"));
  }
  if (!sensorReady) {
    Serial.println(F("SHT31 tidak ditemukan pada alamat 0x44 atau 0x45"));
  }

  if (WiFi.status() == WL_CONNECTED && settings.mqttHost.length() != 0) connectMqtt();
  lastWifiAttempt = millis();
  lastMqttAttempt = millis();
  Serial.println(F("[BOOT] Setup selesai"));
}

void loop() {
  webServer.handleClient();
  handleSetupApCommand();

  uint32_t now = millis();
  if (WiFi.status() != WL_CONNECTED) {
    if (disconnectedSince == 0) disconnectedSince = now;
    if (settings.wifiSsid.length() != 0 && now - lastWifiAttempt >= WIFI_RETRY_INTERVAL_MS &&
        WiFi.scanComplete() != WIFI_SCAN_RUNNING) {
      lastWifiAttempt = now;
      WiFi.begin(settings.wifiSsid.c_str(), settings.wifiPassword.c_str());
    }
    if (now - disconnectedSince >= WIFI_AP_FALLBACK_MS) startSetupAP();
  } else if (setupApActive && !mqttSetupApActive) {
    stopSetupAP();
  }

  if (WiFi.status() == WL_CONNECTED) {
    if (!mqtt.connected() && now - lastMqttAttempt >= MQTT_RETRY_INTERVAL_MS) {
      lastMqttAttempt = now;
      connectMqtt();
    }
    mqtt.loop();
    if (mqtt.connected() && now - lastSensorRead >= SENSOR_INTERVAL_MS) {
      lastSensorRead = now;
      publishTelemetry();
    }
  }
}
