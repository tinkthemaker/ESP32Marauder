#pragma once

#ifndef NeuralCore_h
#define NeuralCore_h

#include "configs.h"
#include <Arduino.h>

#ifdef MARAUDER_CARDPUTER
  #include "CardputerMenu.h"
  #include "CardputerUI.h"
#endif

// Tactical Amber 16-bit RGB565 palette
#define NM_AMBER  0xFD20
#define NM_GOLD   0xFEA0
#define NM_DIM    0x7A40
#define NM_DARK   0x20E0
#define NM_BG     0x0000
#define NM_RED    0xF800
#define NM_GREEN  0x07E0

// Cardputer v1.0 onboard I2S speaker (NS4168) & IR TX pins
#define NM_I2S_BCLK 41
#define NM_I2S_WS   43
#define NM_I2S_DOUT 42
#define NM_IR_PIN   44

#define NM_EVENT_QUEUE_SIZE 16
#define NM_BLE_LRU_SIZE     64
#define NM_WATCHLIST_MAX    16
#define NM_MISSION_MAX_STEPS 8
#define NM_ALERT_DEVICES_MAX 32
#define NM_EPOCH_MIN         1700000000UL // Anything earlier means the clock was never set
#define NM_ALERT_REARM_MS    600000UL // Alert again if unseen for 10 minutes

#define NM_PATROL_SPEC    "probe:60,ble:45,watchdog:30"
#define NM_PATROL_AUTORUN "profile run patrol"

enum NeuralEventType : uint8_t {
  NM_EVT_NONE = 0,
  NM_EVT_BLE = 1,
  NM_EVT_PROBE = 2,
  NM_EVT_DEAUTH = 3,
  NM_EVT_ALERT = 4
};

struct NeuralQueuedEvent {
  NeuralEventType type;
  uint8_t mac[6];
  uint8_t mac2[6];
  int8_t rssi;
  uint8_t channel;
  uint16_t extra;     // mfg_id (BLE) or reason (deauth)
  char text1[33];     // name (BLE), ssid (probe), kind (alert)
  char text2[24];     // device_type (BLE), detail (alert)
  char text3[16];     // service_uuid short (BLE)
};

struct NeuralWatchItem {
  bool used;
  bool is_mac;
  char pattern[33];
  uint32_t last_hit_ms;
};

struct NeuralMissionStep {
  char cmd[48];
  uint32_t duration_ms;
};

struct NeuralBleLruEntry {
  uint8_t mac[6];
  uint32_t last_logged_ms;
  bool used;
};

struct NeuralAlertDevice {
  char key[40];       // "KIND:detail"
  uint32_t count;     // 0 = unused slot
  uint32_t first_seen_ms;
  uint32_t last_seen_ms;
  int8_t rssi;
};

class NeuralCore {
 public:
  void RunSetup();
  void main(uint32_t currentTime);

  // Lock-free callback-safe event enqueueing (zero heap, zero Serial/SD I/O)
  void queueBleEvent(const uint8_t mac[6], int8_t rssi, const char* name,
                     const char* device_type, uint16_t mfg_id, const char* svc_uuid);
  void queueProbeEvent(const uint8_t mac[6], int8_t rssi, uint8_t channel, const char* ssid);
  void queueDeauthEvent(const uint8_t src_mac[6], const uint8_t dst_mac[6],
                        int8_t rssi, uint8_t channel, uint16_t reason);
  void queueAlertEvent(const char* kind, const char* detail, int8_t rssi, uint8_t channel);

  // Audio (NS4168 I2S on Cardputer v1.0)
  void playTone(uint16_t freq_hz, uint16_t dur_ms, float vol = 0.22f);
  void playChime();
  void playBeep();
  void playAlert();
  void playSiren();
  bool isAudioMuted() const;
  bool setAudioMuted(bool muted);
  bool isLedEnabled() const;

  // IR TX (GPIO44 on Cardputer v1.0)
  bool sendIrNec(uint16_t addr, uint8_t cmd);
  bool sendIrRaw(uint32_t freq_hz, const uint16_t* timings, size_t count);

  // HUD & Display
  bool isHudActive() const { return hud_active; }
  void setHudActive(bool active);
  void renderHud(bool force = false);
  bool isBacklightBlanked() const { return backlight_blanked; }
  // A profile or mission is running, with or without the running screen open
  bool isProfileRunning() const;
  // True when scans must not draw: the HUD or a menu is on top of them
  bool ownsScreen() const;

  #ifdef MARAUDER_CARDPUTER
    // The HUD is the "running screen". These connect it to the menus.
    void handleHudKey(CardputerMenu::Key key);
    bool handleBlankedKey(CardputerMenu::Key key); // True if the key only woke the screen
    void blankScreen();
    bool toggleMute();                             // Returns true when now muted
    bool hasLiveView() const;
    void openLiveView();
    void closeLiveView() { hud_active = false; }
    const char* liveTitle() const;
    bool isRunningProfile(const char* name) const;
    bool startFromMenu(const char* profile);
    void stopRun();
    bool isPatrolAutorun() const;
    void togglePatrolAutorun();
    // A recent alert or a message from the host. False when there is none.
    bool currentNotice(char* text, size_t size, bool& alert) const;
  #endif

  // Streaming & BLE JSONL Logger
  void setStreamJson(bool enabled) { stream_json = enabled; }
  bool isStreamJson() const { return stream_json; }
  bool startBleLog();
  void stopBleLog();
  bool isBleLogActive() const { return ble_log_active; }
  const char* bleLogPath() const { return ble_log_path; }
  uint32_t bleLoggedTotal() const { return ble_logged_total; }
  uint32_t bleLoggedUnique() const { return ble_logged_unique; }

  // Profiles & Timed Missions
  bool runProfile(const String& name);
  bool startMission(const String& spec, bool loop_mission);
  void stopMission();
  // True while a mission is switching steps, so its own stopscan can't end it
  bool isMissionStepping() const { return mission_stepping; }
  bool isMissionActive() const { return mission_active; }
  String missionStatusJson() const;
  const char* activeProfileName() const { return active_profile; }

  // Watchlist (persisted in SPIFFS /neural_watchlist.json)
  bool addWatchItem(bool is_mac, const String& pattern);
  bool removeWatchItem(int index);
  void clearWatchlist();
  String watchlistJson() const;
  int watchCount() const;

  // Bjorn Pi synthesis link telemetry
  void updateBjornTelemetry(uint16_t lan_hosts, uint16_t alive_hosts, uint16_t open_ports,
                            uint16_t alerts, uint32_t xp, uint16_t epoch,
                            const char* mode, const char* note);
  void clearBjornLink();
  bool isBjornConnected() const;
  String bjornStatusJson() const;

  // Status / Telemetry / Notifications
  void notifySyncActivity();
  void notifyManualLedOverride(bool manual) { manual_led_override = manual; }
  void onScanStopped();
  void refreshSdStats(bool force = false);
  uint32_t sdFreeMb() const { return sd_free_mb; }
  uint32_t sdTotalMb() const { return sd_total_mb; }
  uint32_t deauthTotal() const { return deauth_total; }
  uint32_t alertTotal() const { return alert_total; }
  String alertsJson() const;
  // One device from the alert history, or null for an unused slot
  const NeuralAlertDevice* alertDevice(uint8_t slot) const {
    return slot < NM_ALERT_DEVICES_MAX && alert_devices[slot].count ? &alert_devices[slot] : nullptr;
  }

  // Wall clock, set by the host over serial. 0 until then; lost at power-off.
  static uint32_t epochNow();
  static bool setEpoch(uint32_t epoch);

  // Short text from the host or an AI agent, shown on the HUD for a minute
  void showMessage(const String& text);
  String statusJson();

  static String escapeJson(const String& s);
  static String macToStr(const uint8_t mac[6]);

 private:
  void drainEvents(uint32_t currentTime);
  void processBleLog(const NeuralQueuedEvent& evt, uint32_t now);
  void checkWatchlist(const char* mac_str, const char* text_str, uint32_t now);
  void triggerAlert(const char* kind, const char* detail, int8_t rssi, uint8_t channel, bool siren = false);
  bool recordAlert(const char* kind, const char* detail, int8_t rssi, uint32_t now);
  void announceAlert(const char* kind, const char* detail, int8_t rssi, uint8_t channel, bool siren);
  void setStealth(bool enabled);
  void enablePcapSaving();
  void runMissionStep();
  void updateLed(uint32_t currentTime);
  void updateMission();
  void loadWatchlist();
  void saveWatchlist();

  // Ring buffer
  NeuralQueuedEvent event_queue[NM_EVENT_QUEUE_SIZE] = {};
  volatile uint8_t evt_head = 0;
  volatile uint8_t evt_tail = 0;

  // BLE JSONL logger state
  bool ble_log_active = false;
  char ble_log_path[32] = {};
  uint32_t ble_logged_total = 0;
  uint32_t ble_logged_unique = 0;
  uint8_t ble_pending_flush = 0;
  uint32_t ble_last_flush_ms = 0;
  NeuralBleLruEntry ble_lru[NM_BLE_LRU_SIZE] = {};
  uint8_t ble_lru_cursor = 0;

  // Watchlist & Deauth watchdog
  NeuralWatchItem watchlist[NM_WATCHLIST_MAX] = {};
  uint32_t deauth_window_start_ms = 0;
  uint16_t deauth_window_count = 0;
  uint32_t last_deauth_alarm_ms = 0;
  uint32_t deauth_total = 0;
  uint32_t alert_total = 0;
  uint32_t alert_repeats = 0;
  NeuralAlertDevice alert_devices[NM_ALERT_DEVICES_MAX] = {};
  int8_t last_alert_device = -1;

  // Alert banner state
  char last_alert_text[44] = {};
  uint32_t last_alert_ms = 0;
  char message_text[38] = {};
  uint32_t message_ms = 0;
  uint32_t last_sync_ms = 0;

  // Stream / Profile / Mission
  bool stream_json = false;
  char active_profile[20] = "IDLE";
  bool mission_active = false;
  bool mission_loop = false;
  bool mission_stepping = false;
  bool patrol_active = false;
  bool stealth_active = false; // Overrides audio/LED/backlight; never saved
  uint8_t mission_step_count = 0;
  uint8_t mission_step_idx = 0;
  uint32_t mission_step_start_ms = 0;
  NeuralMissionStep mission_steps[NM_MISSION_MAX_STEPS] = {};

  // LED & HUD state
  bool manual_led_override = false;
  uint32_t last_led_ms = 0;
  uint8_t last_led_r = 255;
  uint8_t last_led_g = 255;
  uint8_t last_led_b = 255;

  bool hud_active = false;
  bool hud_needs_full_redraw = true;
  bool hud_showing_bjorn = false;
  bool backlight_blanked = false;
  uint32_t last_hud_ms = 0;

  #ifdef MARAUDER_CARDPUTER
    void trackRunState(uint32_t currentTime);
    void fillLiveStatus(CardputerUI::LiveStatus& status) const;
    static const char* profileLabel(const char* profile);
    CardputerUI::LiveStatus shown_live = {};
    bool was_running = false;
    uint8_t last_scan_mode = 0;
    uint32_t run_start_ms = 0;
  #endif

  // Bjorn Pi link state
  uint16_t bjorn_lan_hosts = 0;
  uint16_t bjorn_alive_hosts = 0;
  uint16_t bjorn_open_ports = 0;
  uint16_t bjorn_alerts = 0;
  uint32_t bjorn_xp = 0;
  uint16_t bjorn_epoch = 0;
  char bjorn_mode[16] = "idle";
  char bjorn_note[40] = "SYNTHESIS ACTIVE";
  uint32_t bjorn_last_seen_ms = 0;

  struct HudCache { // Bjorn view only
    int bat = -999;
    uint8_t ch = 255;
    int ap = -1;
    int probe = -1;
    int ble = -1;
    bool sd_ok = false;
    uint32_t sd_mb = 0xFFFFFFFFUL;
    int8_t muted = -1;
    int8_t led_on = -1;
    int8_t alert_active = -1;
    char banner_text[44] = {};
    int8_t rf_running = -1;
    uint16_t bjorn_lan = 0xFFFF;
    uint16_t bjorn_alive = 0xFFFF;
    uint16_t bjorn_ports = 0xFFFF;
    uint16_t bjorn_alerts = 0xFFFF;
    uint32_t bjorn_xp = 0xFFFFFFFFUL;
    uint16_t bjorn_epoch = 0xFFFF;
    char bjorn_mode[16] = {};
    void reset() { *this = HudCache(); }
  } hud_cache;

  // SD stats cache (updated safely when not scanning)
  uint32_t sd_free_mb = 0;
  uint32_t sd_total_mb = 0;
  uint32_t last_sd_check_ms = 0;
};

extern NeuralCore neural_obj;

#endif
