#include "NeuralCore.h"

#include "WiFiScan.h"
#include "settings.h"
#include "CommandLine.h"

#ifdef HAS_SD
  #include "SDInterface.h"
  #include "SD.h"
#endif

#ifdef HAS_BATTERY
  #include "BatteryInterface.h"
#endif

#ifdef HAS_GPS
  #include "GpsInterface.h"
#endif

#ifdef HAS_NEOPIXEL_LED
  #include "LedInterface.h"
#endif

#ifdef HAS_SCREEN
  #include "Display.h"
  #include "MenuFunctions.h"
  #include "Keyboard.h"
  #include "AskScreen.h"
#endif

#include "SPIFFS.h"
#include <ArduinoJson.h>
#include <math.h>
#include <string.h>

#ifdef MARAUDER_CARDPUTER
  #include <ESP_I2S.h>
#endif

extern WiFiScan wifi_scan_obj;
extern Settings settings_obj;
extern CommandLine cli_obj;
extern LinkedList<AccessPoint>* access_points;
extern LinkedList<Station>* stations;
extern LinkedList<BleDevice>* ble_devices;
extern LinkedList<ProbeReqSsid>* probe_req_ssids;
extern const String PROGMEM version_number;

#ifdef HAS_SD
  extern SDInterface sd_obj;
#endif
#ifdef HAS_BATTERY
  extern BatteryInterface battery_obj;
#endif
#ifdef HAS_GPS
  extern GpsInterface gps_obj;
#endif
#ifdef HAS_NEOPIXEL_LED
  extern LedInterface led_obj;
#endif
#ifdef HAS_SCREEN
  extern Display display_obj;
  extern MenuFunctions menu_function_obj;
  extern void backlightOn();
  extern void backlightOff();
#endif

#ifdef HAS_SD
  static File nm_ble_file;
#endif

static const char* NM_WATCHLIST_PATH = "/neural_watchlist.json";

String NeuralCore::escapeJson(const String& s) {
  String out;
  out.reserve(s.length() + 8);
  for (size_t i = 0; i < s.length(); ++i) {
    char c = s[i];
    if (c == '\\') out += "\\\\";
    else if (c == '"') out += "\\\"";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else if ((uint8_t)c >= 0x20) out += c;
  }
  return out;
}

String NeuralCore::macToStr(const uint8_t mac[6]) {
  char buf[18];
  snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return String(buf);
}

void NeuralCore::RunSetup() {
  loadWatchlist();
  refreshSdStats(true);

  #ifdef HAS_NEOPIXEL_LED
    // Keep LedInterface in MODE_CUSTOM so it does not call strip.show() every 1ms loop
    led_obj.setMode(MODE_CUSTOM);
    manual_led_override = false;
  #endif

  #ifdef MARAUDER_CARDPUTER
    playChime(); // The Home screen is up. The HUD opens when something runs.
  #endif
}

void NeuralCore::main(uint32_t currentTime) {
  drainEvents(currentTime);
  updateMission();
  updateLed(currentTime);

  #ifdef HAS_SD
    if (ble_log_active && nm_ble_file && (currentTime - ble_last_flush_ms >= 3000)) {
      nm_ble_file.flush();
      ble_pending_flush = 0;
      ble_last_flush_ms = currentTime;
    }
  #endif

  #ifdef MARAUDER_CARDPUTER
    trackRunState(currentTime);
  #endif

  if (ownsScreen()) {
    #ifdef HAS_SCREEN
      if (display_obj.display_buffer != nullptr && display_obj.display_buffer->size() > 0) {
        display_obj.display_buffer->clear();
        display_obj.printing = false;
      }
    #endif
    if (hud_active && currentTime - last_hud_ms >= 1000) {
      renderHud(false);
      last_hud_ms = currentTime;
    }
  }
}

void NeuralCore::queueBleEvent(const uint8_t mac[6], int8_t rssi, const char* name,
                               const char* device_type, uint16_t mfg_id, const char* svc_uuid) {
  uint8_t next = (evt_head + 1) % NM_EVENT_QUEUE_SIZE;
  if (next == evt_tail) return; // Drop newest on overflow rather than blocking callback
  NeuralQueuedEvent& e = event_queue[evt_head];
  memset(&e, 0, sizeof(e));
  e.type = NM_EVT_BLE;
  memcpy(e.mac, mac, 6);
  e.rssi = rssi;
  e.extra = mfg_id;
  if (name) strlcpy(e.text1, name, sizeof(e.text1));
  if (device_type) strlcpy(e.text2, device_type, sizeof(e.text2));
  if (svc_uuid) strlcpy(e.text3, svc_uuid, sizeof(e.text3));
  evt_head = next;
}

void NeuralCore::queueProbeEvent(const uint8_t mac[6], int8_t rssi, uint8_t channel, const char* ssid) {
  uint8_t next = (evt_head + 1) % NM_EVENT_QUEUE_SIZE;
  if (next == evt_tail) return;
  NeuralQueuedEvent& e = event_queue[evt_head];
  memset(&e, 0, sizeof(e));
  e.type = NM_EVT_PROBE;
  memcpy(e.mac, mac, 6);
  e.rssi = rssi;
  e.channel = channel;
  if (ssid) strlcpy(e.text1, ssid, sizeof(e.text1));
  evt_head = next;
}

void NeuralCore::queueDeauthEvent(const uint8_t src_mac[6], const uint8_t dst_mac[6],
                                  int8_t rssi, uint8_t channel, uint16_t reason) {
  uint8_t next = (evt_head + 1) % NM_EVENT_QUEUE_SIZE;
  if (next == evt_tail) return;
  NeuralQueuedEvent& e = event_queue[evt_head];
  memset(&e, 0, sizeof(e));
  e.type = NM_EVT_DEAUTH;
  memcpy(e.mac, src_mac, 6);
  memcpy(e.mac2, dst_mac, 6);
  e.rssi = rssi;
  e.channel = channel;
  e.extra = reason;
  evt_head = next;
}

void NeuralCore::queueAlertEvent(const char* kind, const char* detail, int8_t rssi, uint8_t channel) {
  uint8_t next = (evt_head + 1) % NM_EVENT_QUEUE_SIZE;
  if (next == evt_tail) return;
  NeuralQueuedEvent& e = event_queue[evt_head];
  memset(&e, 0, sizeof(e));
  e.type = NM_EVT_ALERT;
  e.rssi = rssi;
  e.channel = channel;
  if (kind) strlcpy(e.text1, kind, sizeof(e.text1));
  if (detail) strlcpy(e.text2, detail, sizeof(e.text2));
  evt_head = next;
}

void NeuralCore::drainEvents(uint32_t now) {
  while (evt_tail != evt_head) {
    NeuralQueuedEvent e = event_queue[evt_tail];
    evt_tail = (evt_tail + 1) % NM_EVENT_QUEUE_SIZE;

    if (e.type == NM_EVT_BLE) {
      String mac_s = macToStr(e.mac);
      processBleLog(e, now);
      checkWatchlist(mac_s.c_str(), e.text1, now);
      if (stream_json) {
        Serial.printf(
          "@MARAUDER:{\"protocol\":1,\"event\":\"ble\",\"ts\":%lu,"
          "\"mac\":\"%s\",\"rssi\":%d,\"name\":\"%s\",\"type\":\"%s\","
          "\"mfg\":\"0x%04x\",\"svc\":\"%s\"}\n",
          (unsigned long)now, mac_s.c_str(), (int)e.rssi,
          escapeJson(e.text1).c_str(), escapeJson(e.text2).c_str(),
          (unsigned int)e.extra, escapeJson(e.text3).c_str()
        );
      }
    }
    else if (e.type == NM_EVT_PROBE) {
      String mac_s = macToStr(e.mac);
      checkWatchlist(mac_s.c_str(), e.text1, now);
      if (stream_json) {
        Serial.printf(
          "@MARAUDER:{\"protocol\":1,\"event\":\"probe\",\"ts\":%lu,"
          "\"mac\":\"%s\",\"rssi\":%d,\"ch\":%u,\"ssid\":\"%s\"}\n",
          (unsigned long)now, mac_s.c_str(), (int)e.rssi,
          (unsigned int)e.channel, escapeJson(e.text1).c_str()
        );
      }
    }
    else if (e.type == NM_EVT_DEAUTH) {
      deauth_total++;
      if (now - deauth_window_start_ms > 5000) {
        deauth_window_start_ms = now;
        deauth_window_count = 1;
      } else {
        deauth_window_count++;
      }

      String src_s = macToStr(e.mac);
      String dst_s = macToStr(e.mac2);
      checkWatchlist(src_s.c_str(), nullptr, now);
      checkWatchlist(dst_s.c_str(), nullptr, now);

      if (stream_json) {
        Serial.printf(
          "@MARAUDER:{\"protocol\":1,\"event\":\"deauth\",\"ts\":%lu,"
          "\"src\":\"%s\",\"dst\":\"%s\",\"rssi\":%d,\"ch\":%u,\"reason\":%u}\n",
          (unsigned long)now, src_s.c_str(), dst_s.c_str(),
          (int)e.rssi, (unsigned int)e.channel, (unsigned int)e.extra
        );
      }

      if (deauth_window_count >= 5 && (now - last_deauth_alarm_ms >= 5000)) {
        last_deauth_alarm_ms = now;
        char msg[24];
        snprintf(msg, sizeof(msg), "CH%u %s", (unsigned int)e.channel, src_s.c_str());
        triggerAlert("DEAUTH BURST", msg, e.rssi, e.channel, true);
      }
    }
    else if (e.type == NM_EVT_ALERT) {
      if (recordAlert(e.text1, e.text2, e.rssi, now))
        announceAlert(e.text1, e.text2, e.rssi, e.channel, false);
    }
  }
}

// Scans report the same tracker over and over. Alert on the first sighting (or
// when it returns after NM_ALERT_REARM_MS) and only count the rest.
bool NeuralCore::recordAlert(const char* kind, const char* detail, int8_t rssi, uint32_t now) {
  char key[sizeof(alert_devices[0].key)];
  snprintf(key, sizeof(key), "%s:%s", kind, detail);

  int slot = 0;
  for (int i = 0; i < NM_ALERT_DEVICES_MAX; ++i) {
    NeuralAlertDevice& d = alert_devices[i];
    // Different scan modes report "Flipper" and "FLIPPER" for the same device
    if (d.count > 0 && strcasecmp(d.key, key) == 0) {
      const bool returned = now - d.last_seen_ms >= NM_ALERT_REARM_MS;
      d.count++;
      d.last_seen_ms = now;
      d.rssi = rssi;
      last_alert_device = i;
      if (!returned) alert_repeats++;
      return returned;
    }
    // Otherwise take a free slot, or the one unseen for longest
    if (alert_devices[slot].count > 0 &&
        (d.count == 0 || now - d.last_seen_ms > now - alert_devices[slot].last_seen_ms))
      slot = i;
  }

  strlcpy(alert_devices[slot].key, key, sizeof(alert_devices[slot].key));
  alert_devices[slot].count = 1;
  alert_devices[slot].first_seen_ms = now;
  alert_devices[slot].last_seen_ms = now;
  alert_devices[slot].rssi = rssi;
  last_alert_device = slot;
  return true;
}

void NeuralCore::triggerAlert(const char* kind, const char* detail, int8_t rssi, uint8_t channel, bool siren) {
  recordAlert(kind ? kind : "ALERT", detail ? detail : "", rssi, millis());
  announceAlert(kind, detail, rssi, channel, siren);
}

// Alert history, so a host that connects later still sees what happened.
String NeuralCore::alertsJson() const {
  const uint32_t now = millis();
  const uint32_t epoch = epochNow();
  String out = "[";
  for (int i = 0; i < NM_ALERT_DEVICES_MAX; ++i) {
    const NeuralAlertDevice& d = alert_devices[i];
    if (d.count == 0) continue;
    const uint32_t ago_s = (now - d.last_seen_ms) / 1000UL;
    const char* detail = strchr(d.key, ':');
    if (out.length() > 1) out += ",";
    out += "{\"kind\":\"" + escapeJson(String(d.key).substring(0, detail ? detail - d.key : 0)) + "\"";
    out += ",\"detail\":\"" + escapeJson(detail ? detail + 1 : d.key) + "\"";
    out += ",\"count\":" + String((unsigned long)d.count);
    out += ",\"rssi\":" + String((int)d.rssi);
    out += ",\"first_seen_s_ago\":" + String((unsigned long)((now - d.first_seen_ms) / 1000UL));
    out += ",\"last_seen_s_ago\":" + String((unsigned long)ago_s);
    out += ",\"last_seen_epoch\":" + String((unsigned long)(epoch ? epoch - ago_s : 0)) + "}";
  }
  out += "]";
  return out;
}

uint32_t NeuralCore::epochNow() {
  const time_t now = time(nullptr);
  return now >= NM_EPOCH_MIN ? (uint32_t)now : 0;
}

bool NeuralCore::setEpoch(uint32_t epoch) {
  if (epoch < NM_EPOCH_MIN) return false;
  const timeval tv = {(time_t)epoch, 0};
  return settimeofday(&tv, nullptr) == 0;
}

void NeuralCore::showMessage(const String& text) {
  strlcpy(message_text, text.c_str(), sizeof(message_text));
  message_ms = millis();
  if (text.length()) playBeep();
  if (hud_active && !backlight_blanked) renderHud(false);
}

void NeuralCore::announceAlert(const char* kind, const char* detail, int8_t rssi, uint8_t channel, bool siren) {
  uint32_t now = millis();
  alert_total++;
  last_alert_ms = now;
  snprintf(last_alert_text, sizeof(last_alert_text), "%s: %s",
           kind ? kind : "ALERT", detail ? detail : "");

  Serial.printf(
    "@MARAUDER:{\"protocol\":1,\"event\":\"alert\",\"ts\":%lu,"
    "\"kind\":\"%s\",\"detail\":\"%s\",\"rssi\":%d,\"ch\":%u}\n",
    (unsigned long)now,
    escapeJson(kind ? kind : "alert").c_str(),
    escapeJson(detail ? detail : "").c_str(),
    (int)rssi, (unsigned int)channel
  );

  if (siren) playSiren();
  else playAlert();
}

void NeuralCore::checkWatchlist(const char* mac_str, const char* text_str, uint32_t now) {
  for (int i = 0; i < NM_WATCHLIST_MAX; ++i) {
    if (!watchlist[i].used) continue;
    if (now - watchlist[i].last_hit_ms < 10000) continue;

    bool hit = false;
    if (watchlist[i].is_mac && mac_str) {
      String m = String(mac_str);
      m.toUpperCase();
      String p = String(watchlist[i].pattern);
      p.toUpperCase();
      if (m.indexOf(p) >= 0) hit = true;
    } else if (!watchlist[i].is_mac && text_str && text_str[0] != '\0') {
      String t = String(text_str);
      t.toLowerCase();
      String p = String(watchlist[i].pattern);
      p.toLowerCase();
      if (t.indexOf(p) >= 0) hit = true;
    }

    if (hit) {
      watchlist[i].last_hit_ms = now;
      triggerAlert(watchlist[i].is_mac ? "WATCH MAC" : "WATCH SSID",
                   watchlist[i].pattern, 0, 0, true);
    }
  }
}

#ifdef HAS_SD
// One directory pass. Probing ble_0, ble_1, ... with SD.exists() rescans the
// directory for every candidate and took 13.7 s with ~250 logs.
static int nextBleLogIndex() {
  int next = 0;
  File dir = SD.open("/ble");
  if (!dir) return next;
  for (String path = dir.getNextFileName(); path.length(); path = dir.getNextFileName()) {
    int idx = -1;
    if (sscanf(path.c_str(), "/ble/ble_%d.jsonl", &idx) == 1 && idx >= next) next = idx + 1;
  }
  dir.close();
  return next;
}
#endif

bool NeuralCore::startBleLog() {
  #ifdef HAS_SD
    if (ble_log_active) return true;
    if (!sd_obj.supported) return false;
    if (!SD.exists("/ble")) SD.mkdir("/ble");

    // Remember the next index; rescan only on first use or if the card changed.
    static int next_idx = -1;
    char candidate[32];
    if (next_idx >= 0) snprintf(candidate, sizeof(candidate), "/ble/ble_%d.jsonl", next_idx);
    if (next_idx < 0 || SD.exists(candidate)) {
      next_idx = nextBleLogIndex();
      snprintf(candidate, sizeof(candidate), "/ble/ble_%d.jsonl", next_idx);
    }
    nm_ble_file = SD.open(candidate, FILE_WRITE);
    if (!nm_ble_file) return false;
    next_idx++;

    strlcpy(ble_log_path, candidate, sizeof(ble_log_path));
    ble_log_active = true;
    ble_logged_total = 0;
    ble_logged_unique = 0;
    ble_pending_flush = 0;
    ble_last_flush_ms = millis();
    memset(ble_lru, 0, sizeof(ble_lru));
    ble_lru_cursor = 0;
    return true;
  #else
    return false;
  #endif
}

void NeuralCore::stopBleLog() {
  #ifdef HAS_SD
    if (ble_log_active && nm_ble_file) {
      nm_ble_file.flush();
      nm_ble_file.close();
    }
  #endif
  ble_log_active = false;
}

void NeuralCore::processBleLog(const NeuralQueuedEvent& evt, uint32_t now) {
  #ifdef HAS_SD
    if (!ble_log_active || !nm_ble_file) return;

    int found = -1;
    for (int i = 0; i < NM_BLE_LRU_SIZE; ++i) {
      if (ble_lru[i].used && memcmp(ble_lru[i].mac, evt.mac, 6) == 0) {
        found = i;
        break;
      }
    }
    if (found >= 0) {
      if (now - ble_lru[found].last_logged_ms < 5000) return;
      ble_lru[found].last_logged_ms = now;
    } else {
      ble_lru[ble_lru_cursor].used = true;
      memcpy(ble_lru[ble_lru_cursor].mac, evt.mac, 6);
      ble_lru[ble_lru_cursor].last_logged_ms = now;
      ble_lru_cursor = (ble_lru_cursor + 1) % NM_BLE_LRU_SIZE;
      ble_logged_unique++;
    }

    String mac_s = macToStr(evt.mac);
    nm_ble_file.printf(
      "{\"epoch\":%lu,\"ts\":%lu,\"mac\":\"%s\",\"rssi\":%d,\"name\":\"%s\",\"type\":\"%s\","
      "\"mfg\":\"0x%04x\",\"svc\":\"%s\"}\n",
      (unsigned long)epochNow(), (unsigned long)now, mac_s.c_str(), (int)evt.rssi,
      escapeJson(evt.text1).c_str(), escapeJson(evt.text2).c_str(),
      (unsigned int)evt.extra, escapeJson(evt.text3).c_str()
    );
    ble_logged_total++;
    ble_pending_flush++;
    if (ble_pending_flush >= 10) {
      nm_ble_file.flush();
      ble_pending_flush = 0;
      ble_last_flush_ms = now;
    }
  #else
    (void)evt;
    (void)now;
  #endif
}

bool NeuralCore::isAudioMuted() const {
  return stealth_active || settings_obj.loadSetting<bool>("StealthAudio");
}

bool NeuralCore::isLedEnabled() const {
  return !stealth_active && settings_obj.loadSetting<bool>("EnableLED");
}

// Stealth only overrides the user's audio and LED settings while it runs.
void NeuralCore::setStealth(bool enabled) {
  if (stealth_active == enabled) return;
  stealth_active = enabled;
  #ifdef HAS_SCREEN
    if (enabled) {
      backlightOff();
      backlight_blanked = true;
    } else if (backlight_blanked) {
      backlightOn();
      backlight_blanked = false;
      hud_needs_full_redraw = true;
    }
  #endif
}

bool NeuralCore::setAudioMuted(bool muted) {
  return settings_obj.saveSetting<bool>("StealthAudio", muted);
}

void NeuralCore::playTone(uint16_t freq_hz, uint16_t dur_ms, float vol) {
  #ifdef MARAUDER_CARDPUTER
    if (isAudioMuted() || freq_hz == 0 || dur_ms == 0) return;
    if (vol < 0.01f) vol = 0.01f;
    if (vol > 0.6f) vol = 0.6f;

    I2SClass i2s;
    i2s.setPins(NM_I2S_BCLK, NM_I2S_WS, NM_I2S_DOUT);
    if (!i2s.begin(I2S_MODE_STD, 16000, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO)) {
      return;
    }

    const uint32_t sample_rate = 16000;
    const uint32_t total_samples = (sample_rate * dur_ms) / 1000;
    const float amp = 32767.0f * vol;
    const float omega = 2.0f * 3.14159265f * (float)freq_hz / (float)sample_rate;
    int16_t buf[256];
    uint32_t generated = 0;

    while (generated < total_samples) {
      uint32_t chunk = total_samples - generated;
      if (chunk > 256) chunk = 256;
      for (uint32_t i = 0; i < chunk; ++i) {
        uint32_t idx = generated + i;
        float env = 1.0f;
        if (idx < 80) env = (float)idx / 80.0f;
        else if (total_samples - idx < 80) env = (float)(total_samples - idx) / 80.0f;
        buf[i] = (int16_t)(sinf(omega * (float)idx) * amp * env);
      }
      i2s.write((const uint8_t*)buf, chunk * sizeof(int16_t));
      generated += chunk;
    }
    i2s.end();
  #else
    (void)freq_hz; (void)dur_ms; (void)vol;
  #endif
}

void NeuralCore::playChime() {
  playTone(587, 55, 0.18f);
  playTone(880, 75, 0.20f);
}

void NeuralCore::playBeep() {
  playTone(1046, 45, 0.18f);
}

void NeuralCore::playAlert() {
  playTone(1318, 60, 0.22f);
  delay(25);
  playTone(1568, 80, 0.22f);
}

void NeuralCore::playSiren() {
  playTone(987, 70, 0.25f);
  playTone(1480, 90, 0.25f);
  playTone(987, 70, 0.25f);
}

static void nmIrMark(uint16_t us) {
  ledcWrite(NM_IR_PIN, 85); // ~33% duty cycle
  delayMicroseconds(us);
  ledcWrite(NM_IR_PIN, 0);
}

static void nmIrSpace(uint16_t us) {
  ledcWrite(NM_IR_PIN, 0);
  delayMicroseconds(us);
}

bool NeuralCore::sendIrNec(uint16_t addr, uint8_t cmd) {
  #ifdef MARAUDER_CARDPUTER
    if (!ledcAttach(NM_IR_PIN, 38000, 8)) return false;
    ledcWrite(NM_IR_PIN, 0);

    uint32_t frame = 0;
    if (addr <= 0xFF) {
      uint8_t a = (uint8_t)addr;
      frame = (uint32_t)a | ((uint32_t)((uint8_t)~a) << 8) |
              ((uint32_t)cmd << 16) | ((uint32_t)((uint8_t)~cmd) << 24);
    } else {
      frame = (uint32_t)addr | ((uint32_t)cmd << 16) | ((uint32_t)((uint8_t)~cmd) << 24);
    }

    nmIrMark(9000);
    nmIrSpace(4500);
    for (int bit = 0; bit < 32; ++bit) {
      nmIrMark(562);
      nmIrSpace((frame & (1UL << bit)) ? 1687 : 562);
    }
    nmIrMark(562);
    ledcWrite(NM_IR_PIN, 0);
    ledcDetach(NM_IR_PIN);
    return true;
  #else
    (void)addr; (void)cmd;
    return false;
  #endif
}

bool NeuralCore::sendIrRaw(uint32_t freq_hz, const uint16_t* timings, size_t count) {
  #ifdef MARAUDER_CARDPUTER
    if (!timings || count == 0 || freq_hz < 10000 || freq_hz > 100000) return false;
    if (!ledcAttach(NM_IR_PIN, freq_hz, 8)) return false;
    ledcWrite(NM_IR_PIN, 0);
    for (size_t i = 0; i < count; ++i) {
      if ((i & 1) == 0) nmIrMark(timings[i]);
      else nmIrSpace(timings[i]);
    }
    ledcWrite(NM_IR_PIN, 0);
    ledcDetach(NM_IR_PIN);
    return true;
  #else
    (void)freq_hz; (void)timings; (void)count;
    return false;
  #endif
}

void NeuralCore::notifySyncActivity() {
  last_sync_ms = millis();
  refreshSdStats(true);
}

void NeuralCore::onScanStopped() {
  stopBleLog();
  if (!mission_stepping && !mission_active) {
    setStealth(false);
    strlcpy(active_profile, "IDLE", sizeof(active_profile));
  }
}

void NeuralCore::refreshSdStats(bool force) {
  #ifdef HAS_SD
    uint32_t now = millis();
    if (!force && (now - last_sd_check_ms < 15000)) return;
    if (wifi_scan_obj.scanning()) return;
    last_sd_check_ms = now;
    if (!sd_obj.supported) {
      sd_free_mb = 0;
      sd_total_mb = 0;
      return;
    }
    uint64_t total_b = SD.totalBytes();
    uint64_t used_b = SD.usedBytes();
    sd_total_mb = (uint32_t)(total_b / (1024ULL * 1024ULL));
    sd_free_mb = total_b >= used_b ? (uint32_t)((total_b - used_b) / (1024ULL * 1024ULL)) : 0;
  #else
    (void)force;
  #endif
}

void NeuralCore::updateLed(uint32_t now) {
  #ifdef HAS_NEOPIXEL_LED
    if (now - last_led_ms < 80) return;
    last_led_ms = now;

    if (!isLedEnabled()) {
      if (last_led_r != 0 || last_led_g != 0 || last_led_b != 0) {
        led_obj.setColor(0, 0, 0);
        last_led_r = last_led_g = last_led_b = 0;
      }
      return;
    }

    if (manual_led_override || led_obj.getMode() == MODE_RAINBOW) return;

    uint8_t r = 0, g = 0, b = 0;
    if (last_alert_ms > 0 && (now - last_alert_ms < 3000)) {
      bool on = ((now / 180) % 2) == 0;
      r = on ? 160 : 12;
    }
    else if (last_sync_ms > 0 && (now - last_sync_ms < 1500)) {
      r = 0; g = 110; b = 20;
    }
    else if (wifi_scan_obj.scanning()) {
      uint8_t phase = (uint8_t)((now / 30) & 0x3F);
      uint8_t tri = phase < 32 ? phase : (63 - phase);
      uint8_t val = 35 + tri * 3;
      if (wifi_scan_obj.currentScanMode == BT_SCAN_ALL ||
          wifi_scan_obj.currentScanMode == BT_SCAN_AIRTAG ||
          wifi_scan_obj.currentScanMode == BT_SCAN_FLIPPER ||
          wifi_scan_obj.currentScanMode == BT_SCAN_FLOCK ||
          wifi_scan_obj.currentScanMode == BT_SCAN_SKIMMERS) {
        r = val / 3; g = val / 2; b = val;
      } else {
        r = val; g = val / 2; b = 0;
      }
    }
    else {
      uint8_t phase = (uint8_t)((now / 70) & 0x3F);
      uint8_t tri = phase < 32 ? phase : (63 - phase);
      r = 8 + tri;
      g = (8 + tri) / 2;
      b = 0;
    }

    if (r != last_led_r || g != last_led_g || b != last_led_b) {
      led_obj.setColor(r, g, b);
      last_led_r = r;
      last_led_g = g;
      last_led_b = b;
    }
  #else
    (void)now;
  #endif
}

// Skip the write when already on; patrol gets here every cycle.
void NeuralCore::enablePcapSaving() {
  if (!settings_obj.loadSetting<bool>("SavePCAP"))
    settings_obj.saveSetting<bool>("SavePCAP", true);
}

bool NeuralCore::runProfile(const String& raw_name) {
  String name = raw_name;
  name.trim();
  name.toLowerCase();

  if (!mission_stepping) {
    stopMission(); // Picking a profile replaces any mission
    #ifdef MARAUDER_CARDPUTER
      run_start_ms = millis();
    #endif
  }
  if (name != "stealth") setStealth(false);

  if (name == "patrol") {
    if (!startMission(NM_PATROL_SPEC, true)) return false;
    patrol_active = true;
    return true;
  }

  if (wifi_scan_obj.scanning()) {
    cli_obj.runCommand("stopscan");
    delay(150);
  }

  if (name == "probe") {
    strlcpy(active_profile, "PROBE", sizeof(active_profile));
    enablePcapSaving();
    cli_obj.runCommand("recon wifi");
    playBeep();
    return true;
  }
  if (name == "ble") {
    strlcpy(active_profile, "BLE", sizeof(active_profile));
    startBleLog();
    cli_obj.runCommand("sniffbt");
    playBeep();
    return true;
  }
  if (name == "watchdog") {
    strlcpy(active_profile, "WATCHDOG", sizeof(active_profile));
    cli_obj.runCommand("sniffdeauth");
    playBeep();
    return true;
  }
  if (name == "wardrive") {
    strlcpy(active_profile, "WARDRIVE", sizeof(active_profile));
    enablePcapSaving();
    cli_obj.runCommand("wardrive");
    #ifdef MARAUDER_CARDPUTER
      // Without a GPS module nothing starts
      if (!wifi_scan_obj.scanning()) strlcpy(active_profile, "IDLE", sizeof(active_profile));
    #endif
    playBeep();
    return true;
  }
  if (name == "stealth") {
    strlcpy(active_profile, "STEALTH", sizeof(active_profile));
    setStealth(true);
    cli_obj.runCommand("sniffprobe");
    return true;
  }
  return false;
}

static bool mapMissionTokenToCli(const String& token, String& out_cmd) {
  String t = token;
  t.trim();
  String low = t;
  low.toLowerCase();
  if (low == "probe" || low == "ble" || low == "watchdog" || low == "wardrive" || low == "stealth") {
    out_cmd = "profile run " + low;
    return true;
  }
  if (low == "sleep" || low == "idle") {
    out_cmd = "stopscan";
    return true;
  }
  if (low == "sniffprobe" || low == "sniffbeacon" || low == "sniffraw" ||
      low == "sniffdeauth" || low == "sniffbt" || low == "recon wifi" ||
      low == "recon ble" || low == "wardrive") {
    out_cmd = t;
    return true;
  }
  return false;
}

bool NeuralCore::startMission(const String& spec, bool loop_mission) {
  stopMission();

  String work = spec;
  work.trim();
  if (work.length() == 0) return false;

  uint8_t count = 0;
  int start = 0;
  while (start < (int)work.length() && count < NM_MISSION_MAX_STEPS) {
    int comma = work.indexOf(',', start);
    String part = (comma < 0) ? work.substring(start) : work.substring(start, comma);
    start = (comma < 0) ? work.length() : comma + 1;

    part.trim();
    if (part.length() == 0) continue;

    int colon = part.lastIndexOf(':');
    if (colon <= 0) return false;

    String token = part.substring(0, colon);
    long secs = part.substring(colon + 1).toInt();
    if (secs <= 0 || secs > 86400) return false;

    String cli_cmd;
    if (!mapMissionTokenToCli(token, cli_cmd)) return false;

    strlcpy(mission_steps[count].cmd, cli_cmd.c_str(), sizeof(mission_steps[count].cmd));
    mission_steps[count].duration_ms = (uint32_t)secs * 1000UL;
    count++;
  }

  if (count == 0) return false;

  mission_step_count = count;
  mission_step_idx = 0;
  mission_loop = loop_mission;
  mission_active = true;
  mission_step_start_ms = millis();

  refreshSdStats(true);
  #ifdef HAS_SD
    if (sd_obj.supported && sd_total_mb > 0 && sd_free_mb < 16) {
      triggerAlert("SD LOW SPACE", String(sd_free_mb).c_str(), 0, 0, true);
      stopMission();
      return false;
    }
  #endif

  runMissionStep();
  return true;
}

void NeuralCore::runMissionStep() {
  setStealth(false); // A stealth step turns it back on
  mission_stepping = true;
  cli_obj.runCommand(String(mission_steps[mission_step_idx].cmd));
  mission_stepping = false;
}

void NeuralCore::stopMission() {
  if (!mission_active) return;
  mission_active = false;
  patrol_active = false;
  mission_step_count = 0;
  mission_step_idx = 0;
  strlcpy(active_profile, "IDLE", sizeof(active_profile));
  setStealth(false);
}

void NeuralCore::updateMission() {
  if (!mission_active || mission_step_count == 0) return;

  // Not the loop's timestamp: a step started later in the same loop pass would
  // look like it began in the future and expire at once.
  const uint32_t now = millis();

  if (now - mission_step_start_ms < mission_steps[mission_step_idx].duration_ms) {
    return;
  }

  mission_stepping = true;
  if (wifi_scan_obj.scanning()) {
    cli_obj.runCommand("stopscan");
    delay(250);
  }
  mission_stepping = false;

  refreshSdStats(true);
  #ifdef HAS_SD
    if (sd_obj.supported && sd_total_mb > 0 && sd_free_mb < 16) {
      triggerAlert("SD LOW SPACE", String(sd_free_mb).c_str(), 0, 0, true);
      stopMission();
      return;
    }
  #endif

  mission_step_idx++;
  if (mission_step_idx >= mission_step_count) {
    if (mission_loop) {
      mission_step_idx = 0;
    } else {
      stopMission();
      playChime();
      return;
    }
  }

  mission_step_start_ms = millis();
  runMissionStep();
}

String NeuralCore::missionStatusJson() const {
  uint32_t rem_s = 0;
  if (mission_active && mission_step_idx < mission_step_count) {
    uint32_t elapsed = millis() - mission_step_start_ms;
    uint32_t dur = mission_steps[mission_step_idx].duration_ms;
    rem_s = (elapsed < dur) ? (dur - elapsed) / 1000UL : 0;
  }
  String out = "{\"active\":";
  out += mission_active ? "true" : "false";
  out += ",\"loop\":";
  out += mission_loop ? "true" : "false";
  out += ",\"step\":";
  out += String(mission_active ? mission_step_idx + 1 : 0);
  out += ",\"total_steps\":";
  out += String(mission_step_count);
  out += ",\"remaining_s\":";
  out += String(rem_s);
  out += ",\"cmd\":\"";
  out += (mission_active && mission_step_idx < mission_step_count)
           ? escapeJson(mission_steps[mission_step_idx].cmd)
           : "";
  out += "\"}";
  return out;
}

void NeuralCore::loadWatchlist() {
  memset(watchlist, 0, sizeof(watchlist));
  if (!SPIFFS.exists(NM_WATCHLIST_PATH)) return;
  File f = SPIFFS.open(NM_WATCHLIST_PATH, FILE_READ);
  if (!f) return;
  DynamicJsonDocument doc(2048);
  if (deserializeJson(doc, f) == DeserializationError::Ok) {
    JsonArray arr = doc.as<JsonArray>();
    int idx = 0;
    for (JsonObject item : arr) {
      if (idx >= NM_WATCHLIST_MAX) break;
      const char* pat = item["pattern"] | "";
      if (pat[0] == '\0') continue;
      watchlist[idx].used = true;
      watchlist[idx].is_mac = item["mac"] | false;
      strlcpy(watchlist[idx].pattern, pat, sizeof(watchlist[idx].pattern));
      idx++;
    }
  }
  f.close();
}

void NeuralCore::saveWatchlist() {
  DynamicJsonDocument doc(2048);
  JsonArray arr = doc.to<JsonArray>();
  for (int i = 0; i < NM_WATCHLIST_MAX; ++i) {
    if (!watchlist[i].used) continue;
    JsonObject obj = arr.createNestedObject();
    obj["mac"] = watchlist[i].is_mac;
    obj["pattern"] = watchlist[i].pattern;
  }
  File f = SPIFFS.open(NM_WATCHLIST_PATH, FILE_WRITE);
  if (f) {
    serializeJson(doc, f);
    f.close();
  }
}

bool NeuralCore::addWatchItem(bool is_mac, const String& pattern) {
  String clean = pattern;
  clean.trim();
  if (clean.length() == 0) return false;
  for (int i = 0; i < NM_WATCHLIST_MAX; ++i) {
    if (!watchlist[i].used) {
      watchlist[i].used = true;
      watchlist[i].is_mac = is_mac;
      watchlist[i].last_hit_ms = 0;
      strlcpy(watchlist[i].pattern, clean.c_str(), sizeof(watchlist[i].pattern));
      saveWatchlist();
      return true;
    }
  }
  return false;
}

bool NeuralCore::removeWatchItem(int index) {
  int logical = 0;
  for (int i = 0; i < NM_WATCHLIST_MAX; ++i) {
    if (!watchlist[i].used) continue;
    if (logical == index) {
      watchlist[i].used = false;
      saveWatchlist();
      return true;
    }
    logical++;
  }
  return false;
}

void NeuralCore::clearWatchlist() {
  memset(watchlist, 0, sizeof(watchlist));
  saveWatchlist();
}

int NeuralCore::watchCount() const {
  int c = 0;
  for (int i = 0; i < NM_WATCHLIST_MAX; ++i) {
    if (watchlist[i].used) c++;
  }
  return c;
}

String NeuralCore::watchlistJson() const {
  String out = "[";
  int logical = 0;
  for (int i = 0; i < NM_WATCHLIST_MAX; ++i) {
    if (!watchlist[i].used) continue;
    if (logical > 0) out += ",";
    out += "{\"index\":";
    out += String(logical);
    out += ",\"type\":\"";
    out += watchlist[i].is_mac ? "mac" : "ssid";
    out += "\",\"pattern\":\"";
    out += escapeJson(watchlist[i].pattern);
    out += "\"}";
    logical++;
  }
  out += "]";
  return out;
}

void NeuralCore::setHudActive(bool active) {
  hud_active = active;
  #ifdef HAS_SCREEN
    if (active) {
      hud_needs_full_redraw = true;
      renderHud(true);
    } else {
      display_obj.clearScreen();
      menu_function_obj.orientDisplay();
    }
  #endif
}

bool NeuralCore::isProfileRunning() const {
  return mission_active || (strcmp(active_profile, "IDLE") != 0 && wifi_scan_obj.scanning());
}

bool NeuralCore::ownsScreen() const {
  #ifdef MARAUDER_CARDPUTER
    return hud_active || ask_obj.isOpen() || isProfileRunning();
  #else
    return hud_active;
  #endif
}

#ifdef MARAUDER_CARDPUTER

// Opens the running screen when a run starts, closes it when the run ends, and
// redraws after a new scan has drawn its own title over the screen.
void NeuralCore::trackRunState(uint32_t currentTime) {
  (void)currentTime;
  const bool running = isProfileRunning();
  const uint8_t scan_mode = wifi_scan_obj.currentScanMode;

  if (running && !was_running) {
    if (!hud_active && settings_obj.loadSetting<bool>("AgentHud")) openLiveView();
    else menu_function_obj.repaint();
  } else if (!running && was_running) {
    if (wifi_scan_obj.scanning()) {
      // Another tool took over and has drawn its own screen
      if (hud_active) menu_function_obj.repaint();
    } else if (hud_active && !isBjornConnected()) {
      hud_active = false;
      menu_function_obj.goHome();
    } else {
      menu_function_obj.repaint();
    }
  } else if (scan_mode != last_scan_mode && ownsScreen()) {
    menu_function_obj.repaint();
  }
  // Ask stays on top, so put it back after anything that drew on the screen
  if ((running != was_running || scan_mode != last_scan_mode) && ask_obj.isOpen()) ask_obj.draw();
  was_running = running;
  last_scan_mode = scan_mode;
}

bool NeuralCore::hasLiveView() const {
  return isProfileRunning() || isBjornConnected();
}

void NeuralCore::openLiveView() {
  hud_active = true;
  renderHud(true);
}

bool NeuralCore::startFromMenu(const char* profile) {
  runProfile(profile);
  if (!isProfileRunning()) return false;
  openLiveView();
  return true;
}

void NeuralCore::stopRun() {
  stopMission();
  if (wifi_scan_obj.scanning()) cli_obj.runCommand("stopscan");
}

bool NeuralCore::toggleMute() {
  const bool muted = !settings_obj.loadSetting<bool>("StealthAudio");
  setAudioMuted(muted);
  if (!muted) playBeep();
  return muted;
}

void NeuralCore::blankScreen() {
  backlight_blanked = true;
  backlightOff();
}

bool NeuralCore::handleBlankedKey(CardputerMenu::Key key) {
  using CardputerMenu::Key;
  if (!backlight_blanked || key == Key::None) return false;
  if (stealth_active) {
    // Easy to bump in a pocket, so only B wakes it. X still stops it.
    if (key == Key::Stop) return false;
    if (key != Key::Screen) return true;
  }
  backlight_blanked = false;
  backlightOn();
  menu_function_obj.repaint();
  return true;
}

bool NeuralCore::isPatrolAutorun() const {
  return settings_obj.loadSetting<String>("AutorunCmd") == NM_PATROL_AUTORUN;
}

// Start patrol at power-on. Leaves any other autorun command alone.
void NeuralCore::togglePatrolAutorun() {
  const String current = settings_obj.loadSetting<String>("AutorunCmd");
  if (current.length() > 0 && current != NM_PATROL_AUTORUN) {
    triggerAlert("AUTORUN", "other command set", 0, 0);
    return;
  }
  settings_obj.saveSetting<bool>("AutorunCmd", String(current.length() ? "" : NM_PATROL_AUTORUN));
  playBeep();
}

void NeuralCore::handleHudKey(CardputerMenu::Key key) {
  using CardputerMenu::Key;
  switch (key) {
    case Key::Stop:
      stopRun();
      playBeep();
      hud_active = false;
      menu_function_obj.goHome();
      break;
    case Key::Mute:
      toggleMute();
      renderHud(false);
      break;
    case Key::Screen:
      blankScreen();
      break;
    case Key::Home:
    case Key::Back:
      hud_active = false;
      menu_function_obj.goHome();
      break;
    default:
      break;
  }
}

bool NeuralCore::currentNotice(char* text, size_t size, bool& alert) const {
  const uint32_t now = millis();
  alert = last_alert_ms > 0 && now - last_alert_ms < 10000;
  if (alert) snprintf(text, size, "! %s", last_alert_text);
  else if (message_text[0] && now - message_ms < 60000) snprintf(text, size, "> %s", message_text);
  else return false;
  return true;
}

const char* NeuralCore::profileLabel(const char* profile) {
  if (strcasecmp(profile, "PROBE") == 0) return "Wi-Fi devices";
  if (strcasecmp(profile, "BLE") == 0) return "Bluetooth";
  if (strcasecmp(profile, "WATCHDOG") == 0) return "Deauth alarm";
  if (strcasecmp(profile, "WARDRIVE") == 0) return "Wardrive";
  if (strcasecmp(profile, "STEALTH") == 0) return "Stealth";
  return "Listening";
}

const char* NeuralCore::liveTitle() const {
  if (patrol_active) return "Patrol";
  if (mission_active) return "Mission";
  if (isProfileRunning()) return profileLabel(active_profile);
  return wifi_scan_obj.scanning() ? "Scan" : "Not running";
}

bool NeuralCore::isRunningProfile(const char* name) const {
  if (!isProfileRunning()) return false;
  if (mission_active) return patrol_active && strcmp(name, "patrol") == 0;
  return strcasecmp(name, active_profile) == 0;
}

void NeuralCore::fillLiveStatus(CardputerUI::LiveStatus& s) const {
  s = {};
  const uint32_t now = millis();
  const bool scanning = wifi_scan_obj.scanning();
  strlcpy(s.title, liveTitle(), sizeof(s.title));
  s.running = isProfileRunning() || scanning;
  s.progress = -1;

  if (mission_active) {
    const uint32_t elapsed = now - mission_step_start_ms;
    const uint32_t duration = mission_steps[mission_step_idx].duration_ms;
    snprintf(s.now, sizeof(s.now), "Now: %s (%u of %u)", profileLabel(active_profile),
             (unsigned)mission_step_idx + 1, (unsigned)mission_step_count);
    const uint32_t left = elapsed < duration ? (duration - elapsed) / 1000UL : 0;
    snprintf(s.clock, sizeof(s.clock), "%lus", (unsigned long)left);
    s.progress = elapsed < duration ? (int8_t)(elapsed / (duration / 100UL)) : 100;
  } else if (s.running) {
    if (strcmp(active_profile, "WATCHDOG") == 0)
      snprintf(s.now, sizeof(s.now), "Channel %u, deauths: %lu",
               (unsigned)wifi_scan_obj.set_channel, (unsigned long)deauth_total);
    else if (strcmp(active_profile, "BLE") == 0)
      strlcpy(s.now, "Listening", sizeof(s.now));
    else
      snprintf(s.now, sizeof(s.now), "Listening on channel %u", (unsigned)wifi_scan_obj.set_channel);
    const uint32_t seconds = (now - run_start_ms) / 1000UL;
    snprintf(s.clock, sizeof(s.clock), "%lu:%02lu", (unsigned long)(seconds / 60 % 10000),
             (unsigned long)(seconds % 60));
  } else {
    strlcpy(s.now, "Pick something in Monitor", sizeof(s.now));
  }

  s.networks = access_points ? access_points->size() : 0;
  s.clients = stations ? stations->size() : 0;
  s.probes = probe_req_ssids ? probe_req_ssids->size() : 0;
  s.bluetooth = ble_devices ? ble_devices->size() : 0;

  if (!currentNotice(s.alert, sizeof(s.alert), s.alerting)) {
    if (last_alert_device >= 0) {
      const NeuralAlertDevice& d = alert_devices[last_alert_device];
      snprintf(s.alert, sizeof(s.alert), "Last alert: %.20s (%lux)", d.key, (unsigned long)d.count);
    } else {
      strlcpy(s.alert, "Last alert: none", sizeof(s.alert));
    }
  }

  #ifdef HAS_SD
    if (!sd_obj.supported) strlcpy(s.saving, "No SD card", sizeof(s.saving));
    else if (sd_free_mb < 16) snprintf(s.saving, sizeof(s.saving), "SD nearly full: %lu MB", (unsigned long)sd_free_mb);
    else if (s.running && (ble_log_active || settings_obj.loadSetting<bool>("SavePCAP")))
      strlcpy(s.saving, "Saving to SD", sizeof(s.saving));
    else strlcpy(s.saving, "Not saving", sizeof(s.saving));
  #endif
  strlcpy(s.sound, isAudioMuted() ? "Sound off" : "Sound on", sizeof(s.sound));

  s.battery = -1;
  #ifdef HAS_BATTERY
    s.battery = battery_obj.battery_level;
  #endif
}

#endif

void NeuralCore::updateBjornTelemetry(uint16_t lan_hosts, uint16_t alive_hosts,
                                      uint16_t open_ports, uint16_t alerts,
                                      uint32_t xp, uint16_t epoch,
                                      const char* mode, const char* note) {
  bjorn_lan_hosts = lan_hosts;
  bjorn_alive_hosts = alive_hosts;
  bjorn_open_ports = open_ports;
  bjorn_alerts = alerts;
  bjorn_xp = xp;
  bjorn_epoch = epoch;
  strlcpy(bjorn_mode, (mode && mode[0]) ? mode : "idle", sizeof(bjorn_mode));
  if (note && note[0]) strlcpy(bjorn_note, note, sizeof(bjorn_note));
  else strlcpy(bjorn_note, "SYNTHESIS ACTIVE", sizeof(bjorn_note));
  bjorn_last_seen_ms = millis();
  if (bjorn_last_seen_ms == 0) bjorn_last_seen_ms = 1;
  if (hud_active && !backlight_blanked) renderHud(false);
}

void NeuralCore::clearBjornLink() {
  bjorn_last_seen_ms = 0;
  if (hud_active && !backlight_blanked) renderHud(false);
}

bool NeuralCore::isBjornConnected() const {
  return bjorn_last_seen_ms > 0 && (millis() - bjorn_last_seen_ms) < 60000UL;
}

String NeuralCore::bjornStatusJson() const {
  String out = "@MARAUDER:{\"protocol\":1,\"command\":\"bjorn\",\"status\":\"success\",";
  out += "\"connected\":" + String(isBjornConnected() ? "true" : "false") + ",";
  out += "\"lan_hosts\":" + String(bjorn_lan_hosts) + ",";
  out += "\"alive_hosts\":" + String(bjorn_alive_hosts) + ",";
  out += "\"open_ports\":" + String(bjorn_open_ports) + ",";
  out += "\"alerts\":" + String(bjorn_alerts) + ",";
  out += "\"xp\":" + String((unsigned long)bjorn_xp) + ",";
  out += "\"epoch\":" + String(bjorn_epoch) + ",";
  out += "\"mode\":\"" + escapeJson(bjorn_mode) + "\",";
  out += "\"note\":\"" + escapeJson(bjorn_note) + "\"}";
  return out;
}

void NeuralCore::renderHud(bool force) {
  #if defined(HAS_SCREEN) && defined(MARAUDER_CARDPUTER)
    if (!hud_active || backlight_blanked || menu_function_obj.isHelpOpen() || ask_obj.isOpen()) return;
    auto& tft = display_obj.tft;

    tft.setFreeFont(NULL);
    tft.setTextWrap(false);
    tft.setTextSize(1);

    const bool want_bjorn = isBjornConnected();
    if (want_bjorn != hud_showing_bjorn) {
      hud_showing_bjorn = want_bjorn;
      hud_needs_full_redraw = true;
    }

    if (hud_showing_bjorn) {
      if (force || hud_needs_full_redraw) {
        tft.fillScreen(NM_BG);
        tft.fillRect(0, 0, SCREEN_WIDTH, 16, NM_DARK);
        tft.setTextColor(NM_GOLD, NM_DARK);
        tft.setCursor(4, 4);
        tft.print("BJORN x NEURAL");
        tft.setTextColor(NM_GREEN, NM_DARK);
        tft.setCursor(136, 4);
        tft.print("LINK");

        tft.drawFastHLine(0, 16, SCREEN_WIDTH, NM_DIM);
        tft.drawFastHLine(0, 35, SCREEN_WIDTH, NM_DIM);
        tft.drawFastVLine(120, 36, 50, NM_DIM);
        tft.drawFastHLine(0, 86, SCREEN_WIDTH, NM_DIM);
        tft.drawFastHLine(0, 102, SCREEN_WIDTH, NM_DIM);
        tft.drawFastHLine(0, 120, SCREEN_WIDTH, NM_DIM);

        tft.setTextColor(NM_GOLD, NM_BG);
        tft.setCursor(4, 39);
        tft.print("BJORN LAN");
        tft.setCursor(126, 39);
        tft.print("CARDPUTER RF");

        static const CardputerUI::Chip chips[] = {{"X", "Stop"}, {"H", "Home"}, {"M", "Mute"}, {"B", "Screen"}};
        CardputerUI::footer(tft, chips, 4);

        hud_cache.reset();
        hud_needs_full_redraw = false;
      }

      // Battery (top-right)
      int bat = -1;
      #ifdef HAS_BATTERY
        bat = battery_obj.battery_level;
      #endif
      if (bat != hud_cache.bat) {
        hud_cache.bat = bat;
        tft.setTextColor(bat >= 0 && bat <= 25 ? NM_RED : NM_AMBER, NM_DARK);
        tft.setCursor(172, 4);
        if (bat >= 0) tft.printf("BAT:%3d%%", bat);
        else tft.print("BAT: -- ");
      }

      // Pi Brain row
      if (strcmp(bjorn_mode, hud_cache.bjorn_mode) != 0 ||
          bjorn_epoch != hud_cache.bjorn_epoch ||
          bjorn_xp != hud_cache.bjorn_xp) {
        strlcpy(hud_cache.bjorn_mode, bjorn_mode, sizeof(hud_cache.bjorn_mode));
        hud_cache.bjorn_epoch = bjorn_epoch;
        hud_cache.bjorn_xp = bjorn_xp;
        char mode_up[12];
        strlcpy(mode_up, bjorn_mode, sizeof(mode_up));
        for (size_t i = 0; mode_up[i]; ++i) mode_up[i] = (char)toupper(mode_up[i]);
        tft.setTextColor(NM_GOLD, NM_BG);
        tft.setCursor(4, 22);
        tft.printf("PI:%-8s E%-3u XP:%-5lu ", mode_up, (unsigned)bjorn_epoch, (unsigned long)bjorn_xp);
      }

      uint8_t ch = wifi_scan_obj.set_channel;
      if (ch != hud_cache.ch) {
        hud_cache.ch = ch;
        tft.setTextColor(NM_DIM, NM_BG);
        tft.setCursor(196, 22);
        tft.printf("CH:%02u", (unsigned)ch);
      }

      // Left panel: Bjorn LAN
      if (bjorn_lan_hosts != hud_cache.bjorn_lan || bjorn_alive_hosts != hud_cache.bjorn_alive) {
        hud_cache.bjorn_lan = bjorn_lan_hosts;
        hud_cache.bjorn_alive = bjorn_alive_hosts;
        tft.setTextColor(NM_AMBER, NM_BG);
        tft.setCursor(4, 51);
        tft.printf("HOSTS:%-3u(%u)  ", (unsigned)bjorn_lan_hosts, (unsigned)bjorn_alive_hosts);
      }
      if (bjorn_open_ports != hud_cache.bjorn_ports) {
        hud_cache.bjorn_ports = bjorn_open_ports;
        tft.setTextColor(NM_AMBER, NM_BG);
        tft.setCursor(4, 63);
        tft.printf("PORTS:%-5u  ", (unsigned)bjorn_open_ports);
      }
      if (bjorn_alerts != hud_cache.bjorn_alerts) {
        hud_cache.bjorn_alerts = bjorn_alerts;
        tft.setTextColor(bjorn_alerts > 0 ? NM_RED : NM_DIM, NM_BG);
        tft.setCursor(4, 75);
        tft.printf("ALRT :%-5u  ", (unsigned)bjorn_alerts);
      }

      // Right panel: Cardputer RF
      int ap_n = access_points ? access_points->size() : 0;
      int ble_n = ble_devices ? ble_devices->size() : 0;
      int prb_n = probe_req_ssids ? probe_req_ssids->size() : 0;
      if (ap_n != hud_cache.ap) {
        hud_cache.ap = ap_n;
        tft.setTextColor(NM_AMBER, NM_BG);
        tft.setCursor(126, 51);
        tft.printf("APs  :%-5d  ", ap_n);
      }
      if (ble_n != hud_cache.ble) {
        hud_cache.ble = ble_n;
        tft.setTextColor(NM_AMBER, NM_BG);
        tft.setCursor(126, 63);
        tft.printf("BLE  :%-5d  ", ble_n);
      }
      if (prb_n != hud_cache.probe) {
        hud_cache.probe = prb_n;
        tft.setTextColor(NM_AMBER, NM_BG);
        tft.setCursor(126, 75);
        tft.printf("PRB  :%-5d  ", prb_n);
      }

      // Hardware strip
      #ifdef HAS_SD
        if (sd_obj.supported != hud_cache.sd_ok || sd_free_mb != hud_cache.sd_mb) {
          hud_cache.sd_ok = sd_obj.supported;
          hud_cache.sd_mb = sd_free_mb;
          tft.setCursor(4, 91);
          if (sd_obj.supported) {
            tft.setTextColor(sd_free_mb < 16 ? NM_RED : NM_AMBER, NM_BG);
            tft.printf("SD:%-5luM", (unsigned long)sd_free_mb);
          } else {
            tft.setTextColor(NM_RED, NM_BG);
            tft.print("SD:NO    ");
          }
        }
      #endif
      int8_t cur_muted = isAudioMuted() ? 1 : 0;
      if (cur_muted != hud_cache.muted) {
        hud_cache.muted = cur_muted;
        tft.setCursor(68, 91);
        tft.setTextColor(cur_muted ? NM_DIM : NM_AMBER, NM_BG);
        tft.print(cur_muted ? "AUD:MUTE" : "AUD:ON  ");
      }
      int8_t cur_led = isLedEnabled() ? 1 : 0;
      if (cur_led != hud_cache.led_on) {
        hud_cache.led_on = cur_led;
        tft.setCursor(128, 91);
        tft.setTextColor(cur_led ? NM_AMBER : NM_DIM, NM_BG);
        tft.print(cur_led ? "LED:ON " : "LED:OFF");
      }
      int8_t rf_run = wifi_scan_obj.scanning() ? 1 : 0;
      if (rf_run != hud_cache.rf_running) {
        hud_cache.rf_running = rf_run;
        tft.setCursor(184, 91);
        tft.setTextColor(rf_run ? NM_GREEN : NM_DIM, NM_BG);
        tft.print(rf_run ? "RF:RUN" : "RF:IDL");
      }

      // Note / alert banner
      bool local_alert = last_alert_ms > 0 && (millis() - last_alert_ms < 10000);
      bool show_alert = local_alert || bjorn_alerts > 0;
      int8_t alert_flag = show_alert ? 1 : 0;
      char banner_buf[44];
      if (local_alert) {
        snprintf(banner_buf, sizeof(banner_buf), "! %-36s", last_alert_text);
      } else if (bjorn_alerts > 0) {
        snprintf(banner_buf, sizeof(banner_buf), "! %-36s", bjorn_note);
      } else {
        snprintf(banner_buf, sizeof(banner_buf), "PI: %-34s", bjorn_note);
      }
      if (alert_flag != hud_cache.alert_active || strcmp(banner_buf, hud_cache.banner_text) != 0) {
        hud_cache.alert_active = alert_flag;
        strlcpy(hud_cache.banner_text, banner_buf, sizeof(hud_cache.banner_text));
        uint16_t bg = show_alert ? NM_RED : NM_BG;
        uint16_t fg = show_alert ? TFT_WHITE : NM_AMBER;
        tft.fillRect(0, 103, SCREEN_WIDTH, 16, bg);
        tft.setTextColor(fg, bg);
        tft.setCursor(4, 107);
        tft.print(banner_buf);
      }
      return;
    }

    CardputerUI::LiveStatus status;
    fillLiveStatus(status);
    CardputerUI::live(tft, status, shown_live, force || hud_needs_full_redraw);
    hud_needs_full_redraw = false;
  #else
    (void)force;
  #endif
}

String NeuralCore::statusJson() {
  refreshSdStats(false);
  int bat = -1;
  #ifdef HAS_BATTERY
    bat = battery_obj.battery_level;
  #endif
  bool gps_present = false;
  bool gps_fix = false;
  int gps_sats = 0;
  #ifdef HAS_GPS
    gps_present = gps_obj.getGpsModuleStatus();
    gps_fix = gps_obj.getFixStatus();
    gps_sats = gps_obj.getNumSats();
  #endif
  bool sd_ok = false;
  #ifdef HAS_SD
    sd_ok = sd_obj.supported;
  #endif

  String autorun = settings_obj.loadSetting<String>("AutorunCmd");
  String out = "@MARAUDER:{\"protocol\":1,\"command\":\"status\",\"status\":\"success\",";
  out += "\"brand\":\"NEURAL MARAUDER\",";
  out += "\"version\":\"" + escapeJson(NEURAL_VERSION) + "\",";
  out += "\"base_version\":\"" + escapeJson(version_number) + "\",";
  out += "\"hardware\":\"" + escapeJson(HARDWARE_NAME) + "\",";
  out += "\"uptime_ms\":" + String((unsigned long)millis()) + ",";
  out += "\"epoch\":" + String((unsigned long)epochNow()) + ",";
  out += "\"free_heap\":" + String((unsigned long)esp_get_free_heap_size()) + ",";
  out += "\"battery_pct\":" + String(bat) + ",";
  out += "\"temp_c\":" + String(temperatureRead(), 1) + ",";
  out += "\"scanning\":" + String(wifi_scan_obj.scanning() ? "true" : "false") + ",";
  out += "\"scan_mode\":" + String((int)wifi_scan_obj.currentScanMode) + ",";
  out += "\"profile\":\"" + escapeJson(active_profile) + "\",";
  out += "\"channel\":" + String((int)wifi_scan_obj.set_channel) + ",";
  out += "\"sd_ready\":" + String(sd_ok ? "true" : "false") + ",";
  out += "\"sd_free_mb\":" + String((unsigned long)sd_free_mb) + ",";
  out += "\"sd_total_mb\":" + String((unsigned long)sd_total_mb) + ",";
  out += "\"gps_present\":" + String(gps_present ? "true" : "false") + ",";
  out += "\"gps_fix\":" + String(gps_fix ? "true" : "false") + ",";
  out += "\"gps_sats\":" + String(gps_sats) + ",";
  out += "\"counts\":{\"ap\":" + String(access_points ? access_points->size() : 0) +
         ",\"sta\":" + String(stations ? stations->size() : 0) +
         ",\"probe\":" + String(probe_req_ssids ? probe_req_ssids->size() : 0) +
         ",\"ble\":" + String(ble_devices ? ble_devices->size() : 0) +
         ",\"deauth\":" + String((unsigned long)deauth_total) +
         ",\"alerts\":" + String((unsigned long)alert_total) +
         ",\"alert_repeats\":" + String((unsigned long)alert_repeats) + "},";
  out += "\"ble_log\":{\"active\":" + String(ble_log_active ? "true" : "false") +
         ",\"path\":\"" + escapeJson(ble_log_path) + "\"" +
         ",\"logged\":" + String((unsigned long)ble_logged_total) +
         ",\"unique\":" + String((unsigned long)ble_logged_unique) + "},";
  out += "\"mission\":" + missionStatusJson() + ",";
  out += "\"patrol\":" + String(patrol_active ? "true" : "false") + ",";
  out += "\"stealth\":" + String(stealth_active ? "true" : "false") + ",";
  out += "\"stream_json\":" + String(stream_json ? "true" : "false") + ",";
  out += "\"hud_active\":" + String(hud_active ? "true" : "false") + ",";
  out += "\"bjorn_connected\":" + String(isBjornConnected() ? "true" : "false") + ",";
  out += "\"audio_muted\":" + String(isAudioMuted() ? "true" : "false") + ",";
  out += "\"led_enabled\":" + String(isLedEnabled() ? "true" : "false") + ",";
  out += "\"watchlist_count\":" + String(watchCount()) + ",";
  out += "\"autorun\":\"" + escapeJson(autorun) + "\"";
  out += "}";
  return out;
}
