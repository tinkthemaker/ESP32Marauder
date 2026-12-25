#include "CardputerMenu.h"

#include <string.h>

namespace CardputerMenu {

namespace {

constexpr Item opens(Section in, const char* label, const char* hint, Section target) {
  return {in, label, hint, Action::Section, target, Source::None, "", NEEDS_NOTHING};
}

constexpr Item profile(const char* label, const char* hint, const char* name,
                       uint8_t needs = NEEDS_NOTHING) {
  return {Section::Monitor, label, hint, Action::Profile, Section::Monitor,
          Source::None, name, needs};
}

constexpr Item tool(Section in, const char* label, const char* hint, Source source,
                    const char* name, uint8_t needs = NEEDS_NOTHING) {
  return {in, label, hint, Action::Tool, in, source, name, needs};
}

// Same name in the menu as in the shared Marauder menu.
constexpr Item tool(Section in, const char* name, Source source) {
  return {in, name, "", Action::Tool, in, source, name, NEEDS_NOTHING};
}

// Items of one section must stay together: their order here is their number.
constexpr Item kItems[] = {
  opens(Section::Home, "Monitor", "", Section::Monitor),
  opens(Section::Home, "Wi-Fi", "", Section::Wifi),
  opens(Section::Home, "Bluetooth", "", Section::Bluetooth),
  opens(Section::Home, "GPS", "", Section::Gps),
  opens(Section::Home, "Attacks", "", Section::Attacks),
  opens(Section::Home, "Device", "", Section::Device),

  profile("Wi-Fi devices", "Phones and laptops nearby", "probe"),
  profile("Bluetooth devices", "Logs what it hears to SD", "ble"),
  profile("Deauth alarm", "Sounds if someone is kicked off Wi-Fi", "watchdog"),
  profile("Wardrive", "Maps networks as you move", "wardrive", NEEDS_GPS),
  profile("Patrol", "Repeats 1, 2 and 3 in turn", "patrol"),
  profile("Stealth", "Screen, sound and LED off. B wakes it", "stealth"),

  tool(Section::Wifi, "Scan networks", "Finds networks and who is on them",
       Source::WifiSniffer, "Scan AP/STA"),
  opens(Section::Wifi, "Watch traffic", "Probes, beacons, channels, packets", Section::WifiWatch),
  opens(Section::Wifi, "Find a device", "Track or spot specific hardware", Section::WifiFind),
  opens(Section::Wifi, "Capture to SD", "Handshakes and raw packets", Section::WifiCapture),
  opens(Section::Wifi, "My network", "Join Wi-Fi, then scan what is on it", Section::WifiNetwork),
  opens(Section::Wifi, "Saved lists", "Networks, clients and names you picked", Section::WifiLists),

  tool(Section::WifiWatch, "Probe Request Sniff", Source::WifiSniffer),
  tool(Section::WifiWatch, "Beacon Sniff", Source::WifiSniffer),
  tool(Section::WifiWatch, "Deauth Sniff", Source::WifiSniffer),
  tool(Section::WifiWatch, "Packet Monitor", Source::WifiSniffer),
  tool(Section::WifiWatch, "Packet Count", Source::WifiSniffer),
  tool(Section::WifiWatch, "Channel Analyzer", Source::WifiSniffer),
  tool(Section::WifiWatch, "Channel Summary", Source::WifiSniffer),
  tool(Section::WifiWatch, "Recon dashboard", "Networks and clients coming and going",
       Source::Recon, "Start WiFi"),

  tool(Section::WifiFind, "Fox Hunt", Source::WifiSniffer),
  tool(Section::WifiFind, "MAC Monitor", Source::WifiSniffer),
  tool(Section::WifiFind, "Remote ID Scan", Source::WifiSniffer),
  tool(Section::WifiFind, "Remote ID Devices", Source::WifiSniffer),
  tool(Section::WifiFind, "Detect Pineapple", Source::WifiSniffer),
  tool(Section::WifiFind, "Detect Pwnagotchi", Source::WifiSniffer),
  tool(Section::WifiFind, "Detect MultiSSID", Source::WifiSniffer),
  tool(Section::WifiFind, "CSI Motion Monitor", Source::WifiSniffer),

  tool(Section::WifiCapture, "EAPOL/PMKID Scan", Source::WifiSniffer),
  tool(Section::WifiCapture, "SAE Commit", Source::WifiSniffer),
  tool(Section::WifiCapture, "Raw Capture", Source::WifiSniffer),

  {Section::WifiNetwork, "Check for weak spots", "The Pi looks for open services", Action::PiCheck,
   Section::WifiNetwork, Source::None, "", NEEDS_NOTHING},
  tool(Section::WifiNetwork, "Join WiFi", Source::WifiGeneral),
  tool(Section::WifiNetwork, "Join Saved WiFi", Source::WifiGeneral),
  tool(Section::WifiNetwork, "Manage Saved WiFi", Source::WifiGeneral),
  tool(Section::WifiNetwork, "Start AP", Source::WifiGeneral),
  tool(Section::WifiNetwork, "Host AP Info", Source::WifiGeneral),
  tool(Section::WifiNetwork, "Ping Scan", Source::WifiScanner),
  tool(Section::WifiNetwork, "ARP Scan", Source::WifiScanner),
  tool(Section::WifiNetwork, "Port Scan All", Source::WifiScanner),
  opens(Section::WifiNetwork, "Service scans", "SSH, web, mail, DNS and remote desktop",
        Section::WifiServices),
  tool(Section::WifiNetwork, "Shutdown WiFi", Source::WifiGeneral),

  tool(Section::WifiServices, "SSH Scan", Source::WifiScanner),
  tool(Section::WifiServices, "Telnet Scan", Source::WifiScanner),
  tool(Section::WifiServices, "SMTP Scan", Source::WifiScanner),
  tool(Section::WifiServices, "DNS Scan", Source::WifiScanner),
  tool(Section::WifiServices, "HTTP Scan", Source::WifiScanner),
  tool(Section::WifiServices, "HTTPS Scan", Source::WifiScanner),
  tool(Section::WifiServices, "RDP Scan", Source::WifiScanner),

  tool(Section::WifiLists, "Select APs", Source::WifiGeneral),
  tool(Section::WifiLists, "View AP Info", Source::WifiGeneral),
  tool(Section::WifiLists, "Select Stations", Source::WifiGeneral),
  tool(Section::WifiLists, "Select probe SSIDs", Source::WifiGeneral),
  tool(Section::WifiLists, "Add SSIDs", Source::WifiGeneral),
  tool(Section::WifiLists, "Generate SSIDs", Source::WifiGeneral),
  opens(Section::WifiLists, "Clear a list", "Names, networks or clients", Section::WifiClear),
  tool(Section::WifiLists, "Set MACs", Source::WifiGeneral),

  tool(Section::WifiClear, "Clear SSIDs", "Clears at once", Source::WifiGeneral, "Clear SSIDs"),
  tool(Section::WifiClear, "Clear APs", "Clears at once", Source::WifiGeneral, "Clear APs"),
  tool(Section::WifiClear, "Clear Stations", "Clears at once", Source::WifiGeneral, "Clear Stations"),

  tool(Section::Bluetooth, "Scan everything", "Lists every device in range",
       Source::BtSniffer, "Bluetooth Sniffer"),
  opens(Section::Bluetooth, "Find a device", "Track one device by signal", Section::BtFind),
  opens(Section::Bluetooth, "Spot by type", "Trackers, Flippers, cameras, skimmers", Section::BtType),
  tool(Section::Bluetooth, "Signal graph", "How busy Bluetooth is right now",
       Source::BtSniffer, "Bluetooth Analyzer"),
  tool(Section::Bluetooth, "Recon dashboard", "Devices coming and going",
       Source::Recon, "Start BLE"),

  tool(Section::BtFind, "Fox Hunt", Source::BtSniffer),
  tool(Section::BtFind, "FindMy Monitor", Source::BtSniffer),
  tool(Section::BtFind, "iBeacon Info", Source::BtSniffer),

  tool(Section::BtType, "FindMy Sniff", Source::BtSniffer),
  tool(Section::BtType, "Flipper Sniff", Source::BtSniffer),
  tool(Section::BtType, "iBeacon Sniff", Source::BtSniffer),
  tool(Section::BtType, "Flock Sniff", Source::BtSniffer),
  tool(Section::BtType, "Meta Detect", Source::BtSniffer),
  tool(Section::BtType, "Detect Card Skimmers", Source::BtSniffer),

  tool(Section::Gps, "Position", "Where you are and how good the fix is",
       Source::Gps, "GPS Data", NEEDS_GPS),
  tool(Section::Gps, "Track my route", "Saves your path to SD", Source::Gps, "GPS Tracker", NEEDS_GPS),
  tool(Section::Gps, "Mark this spot", "Saves a point of interest", Source::Gps, "GPS POI", NEEDS_GPS),
  tool(Section::Gps, "Geofences", "Places that trigger an action", Source::Device, "Geofences"),
  tool(Section::Gps, "Raw GPS data", "What the module sends", Source::Gps, "NMEA Stream", NEEDS_GPS),

  opens(Section::Attacks, "Wi-Fi attacks", "Only on networks you may test", Section::AttacksWifi),
  opens(Section::Attacks, "Bluetooth attacks", "Only on devices you may test", Section::AttacksBt),

  tool(Section::AttacksWifi, "Deauth Flood", Source::WifiAttack),
  tool(Section::AttacksWifi, "Evil Portal", Source::WifiAttack),
  tool(Section::AttacksWifi, "Portal page", "The HTML file Evil Portal shows",
       Source::WifiGeneral, "Select EP HTML File"),
  tool(Section::AttacksWifi, "Karma", Source::WifiAttack),
  tool(Section::AttacksWifi, "Beacon Spam List", Source::WifiAttack),
  tool(Section::AttacksWifi, "Beacon Spam Random", Source::WifiAttack),
  tool(Section::AttacksWifi, "Funny SSID Beacon", Source::WifiAttack),
  tool(Section::AttacksWifi, "Rick Roll Beacon", Source::WifiAttack),
  tool(Section::AttacksWifi, "AP Clone Spam", Source::WifiAttack),
  tool(Section::AttacksWifi, "Probe Req Flood", Source::WifiAttack),
  tool(Section::AttacksWifi, "SAE Commit Flood", Source::WifiAttack),
  tool(Section::AttacksWifi, "Bad Msg", Source::WifiAttack),
  tool(Section::AttacksWifi, "Assoc Sleep", Source::WifiAttack),
  tool(Section::AttacksWifi, "Channel Switch", Source::WifiAttack),
  tool(Section::AttacksWifi, "Quiet Time", Source::WifiAttack),

  tool(Section::AttacksBt, "Sour Apple", Source::BtAttack),
  tool(Section::AttacksBt, "Apple Juice", Source::BtAttack),
  tool(Section::AttacksBt, "Swiftpair Spam", Source::BtAttack),
  tool(Section::AttacksBt, "Samsung BLE Spam", Source::BtAttack),
  tool(Section::AttacksBt, "Google BLE Spam", Source::BtAttack),
  tool(Section::AttacksBt, "Flipper BLE Spam", Source::BtAttack),
  tool(Section::AttacksBt, "BLE Spam All", Source::BtAttack),
  tool(Section::AttacksBt, "Spoof Airtag", Source::BtAttack),
  tool(Section::AttacksBt, "FindMy Sound", Source::BtAttack),

  tool(Section::Device, "Settings", "Sound, LED, saving, start-up", Source::Device, "Settings"),
  tool(Section::Device, "Files on SD", "Browse and delete", Source::Device, "SD File Browser", NEEDS_SD),
  tool(Section::Device, "Save or load lists", "Networks, names and AirTags",
       Source::Device, "Save/Load Files"),
  tool(Section::Device, "Upload logs", "WiGLE and WDGWars",
       Source::WifiGeneral, "Upload Wardrive Logs", NEEDS_SD),
  opens(Section::Device, "Update and backup", "Firmware and settings", Section::DeviceUpdate),
  tool(Section::Device, "About this device", "Version, memory, battery", Source::Device, "Device Info"),
  opens(Section::Device, "Restart", "Asks before it restarts", Section::Restart),

  tool(Section::DeviceUpdate, "Update firmware", "Installs a .bin file from SD",
       Source::Device, "Update Firmware", NEEDS_SD),
  tool(Section::DeviceUpdate, "Back up settings", "Copies them to SD",
       Source::Device, "Backup SPIFFS", NEEDS_SD),
  tool(Section::DeviceUpdate, "Restore settings", "Replaces them from SD",
       Source::Device, "Restore SPIFFS", NEEDS_SD),

  {Section::Restart, "Cancel", "Keeps running", Action::Back, Section::Device, Source::None, "",
   NEEDS_NOTHING},
  tool(Section::Restart, "Restart now", "Stops what is running", Source::Main, "Reboot"),
};

constexpr size_t kItemTotal = sizeof(kItems) / sizeof(kItems[0]);

}  // namespace

const char* sectionTitle(Section section) {
  switch (section) {
    case Section::Home: return "HOME";
    case Section::Restart: return "RESTART?";
    default: break;
  }
  // Every other section is named after the item that opens it.
  for (size_t i = 0; i < kItemTotal; ++i)
    if (kItems[i].action == Action::Section && kItems[i].opens == section)
      return kItems[i].label;
  return "";
}

Section sectionParent(Section section) {
  for (size_t i = 0; i < kItemTotal; ++i)
    if (kItems[i].action == Action::Section && kItems[i].opens == section)
      return kItems[i].section;
  return Section::Home;
}

bool isAttackSection(Section section) {
  return section == Section::Attacks || section == Section::AttacksWifi ||
         section == Section::AttacksBt;
}

uint8_t itemCount(Section section) {
  uint8_t count = 0;
  for (size_t i = 0; i < kItemTotal; ++i)
    if (kItems[i].section == section) ++count;
  return count;
}

const Item* itemAt(Section section, uint8_t index) {
  for (size_t i = 0; i < kItemTotal; ++i)
    if (kItems[i].section == section && index-- == 0) return &kItems[i];
  return nullptr;
}

Section homeForSource(Source source) {
  switch (source) {
    case Source::WifiScanner: return Section::WifiNetwork;
    case Source::WifiSniffer:
    case Source::WifiGeneral: return Section::Wifi;
    case Source::WifiAttack: return Section::AttacksWifi;
    case Source::BtSniffer: return Section::Bluetooth;
    case Source::BtAttack: return Section::AttacksBt;
    case Source::Device: return Section::Device;
    case Source::Gps: return Section::Gps;
    default: return Section::Home;
  }
}

bool sameName(const char* a, const char* b) {
  size_t a_len = strlen(a);
  size_t b_len = strlen(b);
  while (a_len && a[a_len - 1] == ' ') --a_len;
  while (b_len && b[b_len - 1] == ' ') --b_len;
  return a_len == b_len && strncmp(a, b, a_len) == 0;
}

const char kKeyChars[] = "?;.,/123456789(`*hHxXmMbBaA ";

Key keyFromChar(char c) {
  if (c >= '1' && c <= '9')
    return static_cast<Key>(static_cast<uint8_t>(Key::Digit1) + (c - '1'));
  switch (c) {
    case ';': return Key::Up;
    case '.': return Key::Down;
    case ',': return Key::Left;
    case '/': return Key::Right;
    case '(': return Key::Open;   // Enter, see KEY_ENTER
    case '*':                     // Del, see KEY_BACKSPACE
    case '`': return Key::Back;
    case 'h': case 'H': return Key::Home;
    case 'x': case 'X': return Key::Stop;
    case 'm': case 'M': return Key::Mute;
    case 'b': case 'B': return Key::Screen;
    case 'a': case 'A': return Key::AutoStart;
    case '?': return Key::Help;
    case ' ': return Key::Ask;
    default: return Key::Other;
  }
}

int8_t digitIndex(Key key) {
  const uint8_t first = static_cast<uint8_t>(Key::Digit1);
  const uint8_t value = static_cast<uint8_t>(key);
  return value >= first && value < first + 9 ? value - first : -1;
}

Key KeyRepeat::update(Key down, uint32_t now) {
  if (down == last_) {
    if ((down != Key::Up && down != Key::Down) || now - pressed_at_ < kHoldDelayMs ||
        now - repeated_at_ < kRepeatMs)
      return Key::None;
    repeated_at_ = now;
    return down;
  }
  // ? is Shift and /. Letting go of Shift first must not count as Right.
  const bool shift_released = last_ == Key::Help && down == Key::Right;
  last_ = down;
  pressed_at_ = repeated_at_ = now;
  return shift_released ? Key::None : down;
}

uint8_t moveOnHome(uint8_t selected, Key key) {
  switch (key) {
    case Key::Left: return (selected + kHomeTiles - 1) % kHomeTiles;
    case Key::Right: return (selected + 1) % kHomeTiles;
    case Key::Up:
    case Key::Down: return (selected + kHomeColumns) % kHomeTiles;
    default: return selected;
  }
}

uint16_t moveInList(uint16_t selected, uint16_t count, Key key) {
  if (count == 0) return 0;
  if (key == Key::Up) return (selected + count - 1) % count;
  if (key == Key::Down) return (selected + 1) % count;
  return selected;
}

uint16_t firstVisibleRow(uint16_t selected, uint16_t count) {
  if (count <= kListRows || selected < kListRows / 2) return 0;
  const uint16_t top = selected - kListRows / 2;
  const uint16_t last_top = count - kListRows;
  return top < last_top ? top : last_top;
}

}  // namespace CardputerMenu
