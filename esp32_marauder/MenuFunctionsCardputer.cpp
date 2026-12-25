#include "MenuFunctions.h"

#ifdef MARAUDER_CARDPUTER

#include "AskScreen.h"
#include "CommandLine.h"
#include "CsiMotionMonitor.h"
#include "MenuMarquee.h"
#include "NeuralCore.h"

extern LinkedList<ssid>* ssids;

// The Cardputer's Home screen, numbered sections and keys. The tools themselves
// are the shared ones: a section entry finds its tool by name in the shared menu
// that builds it, then runs it.

using CardputerMenu::Action;
using CardputerMenu::Item;
using CardputerMenu::Key;
using CardputerMenu::Section;
using CardputerMenu::Source;

extern Display display_obj;
extern WiFiScan wifi_scan_obj;
#ifdef HAS_SD
  extern SDInterface sd_obj;
#endif
#ifdef HAS_GPS
  extern GpsInterface gps_obj;
#endif
#ifdef HAS_BATTERY
  extern BatteryInterface battery_obj;
#endif

namespace {

constexpr uint32_t TOAST_MS = 2500;
constexpr uint32_t REFRESH_MS = 500;

bool gpsReady() {
  #ifdef HAS_GPS
    return gps_obj.getGpsModuleStatus();
  #else
    return false;
  #endif
}

bool sdReady() {
  #ifdef HAS_SD
    return sd_obj.supported;
  #else
    return false;
  #endif
}

bool isSettingNode(const MenuNode& node) {
  return node.icon == SETTINGS && node.color == TFTLIGHTGREY;
}

}  // namespace

// --- Sections -------------------------------------------------------------

void MenuFunctions::setupSections() {
  for (uint8_t i = 0; i < CardputerMenu::kSectionCount; ++i) {
    const Section section = static_cast<Section>(i);
    section_menus[i].name = CardputerMenu::sectionTitle(section);
    section_menus[i].buildKind = MenuBuildKind::CARDPUTER_SECTION;
    section_menus[i].parentMenu = section == Section::Home
        ? nullptr : &section_menus[static_cast<uint8_t>(CardputerMenu::sectionParent(section))];
  }
}

Menu* MenuFunctions::sectionMenu(Section section) {
  return &section_menus[static_cast<uint8_t>(section)];
}

int MenuFunctions::sectionOf(const Menu* menu) const {
  for (uint8_t i = 0; i < CardputerMenu::kSectionCount; ++i)
    if (menu == &section_menus[i]) return i;
  return -1;
}

bool MenuFunctions::atSection(Section section) const {
  return this->sectionOf(current_menu) == static_cast<int>(section);
}

Menu* MenuFunctions::sourceMenu(Source source) {
  switch (source) {
    case Source::Main: return &mainMenu;
    case Source::Recon: return &reconMenu;
    case Source::WifiScanner: return &wifiScannerMenu;
    case Source::WifiSniffer: return &wifiSnifferMenu;
    case Source::WifiAttack: return &wifiAttackMenu;
    case Source::WifiGeneral: return &wifiGeneralMenu;
    case Source::BtSniffer: return &bluetoothSnifferMenu;
    case Source::BtAttack: return &bluetoothAttackMenu;
    case Source::Device: return &deviceMenu;
    #ifdef HAS_GPS
      case Source::Gps: return &gpsMenu;
    #endif
    default: return nullptr;
  }
}

// Shared tools return to the shared menu they came from. Here that means the
// section the tool was opened from.
Menu* MenuFunctions::resolveMenu(Menu* menu) {
  if (!menu) return nullptr;
  if (menu == &mainMenu) return this->sectionMenu(Section::Home);

  Section fallback = Section::Home;
  bool shared = menu == &wifiMenu || menu == &bluetoothMenu;
  if (menu == &wifiMenu) fallback = Section::Wifi;
  if (menu == &bluetoothMenu) fallback = Section::Bluetooth;
  for (uint8_t i = static_cast<uint8_t>(Source::Recon); i <= static_cast<uint8_t>(Source::Gps); ++i) {
    const Source source = static_cast<Source>(i);
    if (menu != this->sourceMenu(source)) continue;
    shared = true;
    fallback = CardputerMenu::homeForSource(source);
  }
  if (!shared) return menu;

  keep_selection = true;
  return this->sectionMenu(last_section == Section::Home ? fallback : last_section);
}

void MenuFunctions::buildSection(Menu* menu) {
  const int index = this->sectionOf(menu);
  if (index < 0) return;
  const Section section = static_cast<Section>(index);
  const uint8_t count = CardputerMenu::itemCount(section);
  for (uint8_t i = 0; i < count; ++i) {
    const Item* item = CardputerMenu::itemAt(section, i);
    this->addNodes(menu, item->label, TFTORANGE, 0, [this, item]() { this->openItem(*item); });
  }
}

const char* MenuFunctions::unavailableReason(const Item& item) const {
  if ((item.needs & CardputerMenu::NEEDS_GPS) && !gpsReady()) return "Needs the GPS module";
  if ((item.needs & CardputerMenu::NEEDS_SD) && !sdReady()) return "Needs an SD card";
  return nullptr;
}

void MenuFunctions::openItem(const Item& item) {
  const char* reason = this->unavailableReason(item);
  if (reason) {
    this->toast(reason);
    return;
  }
  switch (item.action) {
    case Action::Section:
      this->changeMenu(this->sectionMenu(item.opens), true);
      break;
    case Action::Profile:
      if (!neural_obj.startFromMenu(item.tool)) this->toast("Could not start. Try again");
      break;
    case Action::Tool:
      this->runTool(item);
      break;
    case Action::PiCheck:
      ask_obj.openNetworkCheck();
      break;
    case Action::Back:
      this->goBack();
      break;
  }
}

void MenuFunctions::runTool(const Item& item) {
  // Two things can't use the radio at once
  if (neural_obj.isProfileRunning()) neural_obj.stopRun();

  Menu* source = this->sourceMenu(item.source);
  std::function<void()> run;
  if (source && source->buildKind != MenuBuildKind::EAGER) {
    this->buildLazyMenu(source);
    for (int i = 0; i < source->list->size() && !run; ++i) {
      const MenuNode node = source->list->get(i);
      if (CardputerMenu::sameName(node.name.c_str(), item.tool)) run = node.callable;
    }
    this->releaseLazyMenu(source);
  }
  if (!run) {
    this->toast("Not available right now");
    return;
  }

  Menu* before = current_menu;
  run();
  // Backup and restore only report over USB
  if (item.section == Section::DeviceUpdate && current_menu == before)
    this->toast("Finished. Details are on USB");
}

// --- Drawing --------------------------------------------------------------

bool MenuFunctions::hasBackRow(const Menu* menu) {
  return menu && menu->list && menu->list->size() > 0 && menu->list->get(0).name == "Back";
}

// Rows the person can see: the shared menus' Back row is hidden, Del does that.
uint16_t MenuFunctions::rowCount(const Menu* menu) const {
  if (!menu || !menu->list) return 0;
  return menu->list->size() - (hasBackRow(menu) ? 1 : 0);
}

// Lists that a scan fills, so an empty one needs a word of explanation
bool MenuFunctions::isPickList(const Menu* menu) const {
  return menu == &wifiAPMenu || menu == &ssidsMenu || menu == &wifiStationMenu ||
         menu == &wifiIPMenu || menu == &selectProbeSSIDsMenu || menu == &htmlMenu ||
         menu == &remoteIdMenu || menu == &iBeaconMenu;
}

// True while the menus own the screen, false while a tool draws its own.
bool MenuFunctions::menuOnScreen() const {
  if (neural_obj.ownsScreen()) return true;
  switch (wifi_scan_obj.currentScanMode) {
    case WIFI_SCAN_OFF:
    case WIFI_CONNECTED:
    case OTA_UPDATE:
    case ESP_UPDATE:
    case SHOW_INFO:
    case WIFI_SCAN_GPS_DATA:
    case WIFI_SCAN_GPS_NMEA:
    case GPS_POI:
    case GPS_TRACKER:
      return true;
    default:
      return false;
  }
}

int MenuFunctions::batteryPercent() const {
  #ifdef HAS_BATTERY
    return battery_obj.battery_level;
  #else
    return -1;
  #endif
}

void MenuFunctions::toast(const char* text) {
  strlcpy(toast_text, text, sizeof(toast_text));
  toast_ms = millis();
  this->refreshMenuScreen(toast_ms, true);
}

void MenuFunctions::currentHomeStatus(CardputerUI::HomeStatus& status) {
  status = {};
  char notice[44];
  bool alert = false;
  const bool has_notice = neural_obj.currentNotice(notice, sizeof(notice), alert);
  const bool has_toast = toast_text[0] && millis() - toast_ms < TOAST_MS;

  if (neural_obj.hasLiveView()) strlcpy(status.right, "H view", sizeof(status.right));
  if (has_notice && alert) {
    status.tone = CardputerUI::HomeStatus::Alert;
    strlcpy(status.left, notice, sizeof(status.left));
  } else if (ask_obj.notice()) {
    status.tone = CardputerUI::HomeStatus::Running;
    strlcpy(status.left, ask_obj.notice(), sizeof(status.left));
    strlcpy(status.right, "Space view", sizeof(status.right));
  } else if (has_toast || has_notice) {
    strlcpy(status.left, has_toast ? toast_text : notice, sizeof(status.left));
  } else if (neural_obj.isProfileRunning()) {
    status.tone = CardputerUI::HomeStatus::Running;
    snprintf(status.left, sizeof(status.left), "%s running", neural_obj.liveTitle());
  } else if (neural_obj.isBjornConnected()) {
    strlcpy(status.left, "Bjorn Pi linked", sizeof(status.left));
  } else {
    strlcpy(status.left, "Ready", sizeof(status.left));
    snprintf(status.right, sizeof(status.right), "%s   %s", sdReady() ? "SD ok" : "No SD",
             gpsReady() ? "GPS ok" : "GPS none");
  }
}

void MenuFunctions::currentHint(char* text, size_t size, bool& alert) {
  alert = false;
  text[0] = '\0';
  const bool has_notice = neural_obj.currentNotice(text, size, alert);
  if (has_notice && alert) return;
  if (toast_text[0] && millis() - toast_ms < TOAST_MS) {
    strlcpy(text, toast_text, size);
    return;
  }
  if (has_notice) return;
  if (ask_obj.notice()) {
    snprintf(text, size, "%s. Space to view", ask_obj.notice());
    return;
  }
  const int section = this->sectionOf(current_menu);
  if (section < 0) return;
  const Item* item = CardputerMenu::itemAt(static_cast<Section>(section), current_menu->selected);
  if (!item) return;
  const char* reason = this->unavailableReason(*item);
  strlcpy(text, reason ? reason : item->hint, size);
}

void MenuFunctions::drawMenuRow(uint16_t row, uint16_t label_offset) {
  const uint16_t hidden = hasBackRow(current_menu) ? 1 : 0;
  const uint16_t count = this->rowCount(current_menu);
  if (row >= count) return;
  const uint16_t selected = current_menu->selected - hidden;
  const uint16_t top = CardputerMenu::firstVisibleRow(selected, count);
  if (row < top || row >= top + CardputerMenu::kListRows) return;

  const MenuNode node = current_menu->list->get(row + hidden);
  const int section = this->sectionOf(current_menu);
  CardputerUI::Row item = {};
  item.note = "";
  item.number = row < 9 ? row + 1 : 0;
  item.color = CardputerUI::kAmber;
  item.selected = row == selected;

  if (section >= 0) {
    const Section id = static_cast<Section>(section);
    const Item* entry = CardputerMenu::itemAt(id, row);
    if (CardputerMenu::isAttackSection(id)) item.color = CardputerUI::kAttack;
    item.submenu = entry->action == Action::Section;
    item.disabled = this->unavailableReason(*entry) != nullptr;
    if (item.disabled)
      item.note = entry->needs & CardputerMenu::NEEDS_GPS ? "needs GPS" : "needs SD";
    else if (entry->action == Action::Profile && neural_obj.isRunningProfile(entry->tool))
      item.note = "running";
    else if (entry->action == Action::Profile && strcmp(entry->tool, "patrol") == 0 &&
             neural_obj.isPatrolAutorun())
      item.note = "auto-start on";
  } else if (isSettingNode(node)) {
    item.note = node.selected ? "On" : "Off";
  } else {
    if (node.selected) item.note = "[x]";
    // Scan results use colour for signal strength. Blues are unreadable here.
    if (node.icon == 255 && (node.color == TFTGREEN || node.color == TFTYELLOW ||
                             node.color == TFTRED || node.color == TFTORANGE))
      item.color = this->getColor(node.color);
  }

  const char* label = node.name.c_str();
  const size_t length = node.name.length();
  item.label = label + (label_offset < length ? label_offset : 0);
  CardputerUI::listRow(display_obj.tft, row - top, item);

  if (item.selected && label_offset == 0) {
    const size_t note = strlen(item.note);
    const size_t room = CardputerUI::kRowChars - (note ? note + 1 : 0);
    marquee_menu = current_menu;
    marquee_selected = current_menu->selected;
    marquee_selected_since = millis();
    marquee_rendered_offset = 0;
    marquee_max_offset = length > room ? length - room : 0;
  }
}

void MenuFunctions::drawMenuRows() {
  const uint16_t count = this->rowCount(current_menu);
  const uint16_t selected = current_menu->selected - (hasBackRow(current_menu) ? 1 : 0);
  const uint16_t top = CardputerMenu::firstVisibleRow(selected, count);
  for (uint16_t row = top; row < count && row < top + CardputerMenu::kListRows; ++row)
    this->drawMenuRow(row);
  const int section = this->sectionOf(current_menu);
  const bool attack = section >= 0 && CardputerMenu::isAttackSection(static_cast<Section>(section));
  CardputerUI::listScrollbar(display_obj.tft, top, count,
                             attack ? CardputerUI::kAttack : CardputerUI::kAmber);
  CardputerUI::headerPosition(display_obj.tft, selected + 1, count);
}

void MenuFunctions::drawMenu() {
  using CardputerUI::Chip;
  static const Chip home_chips[] = {{CP_LEFT CP_UP CP_DOWN CP_RIGHT, "Move"}, {"Enter", "Open"},
                                    {"?", "Help"}, {"Space", "Ask"}};
  static const Chip list_chips[] = {{"Enter", "Open"}, {"Del", "Back"}, {"H", "Home"}, {"?", "Help"}};
  static const Chip monitor_chips[] = {{"Enter", "Start"}, {"Del", "Back"}, {"A", "Auto-start"}};

  auto& tft = display_obj.tft;
  if (help_open) {
    CardputerUI::help(tft);
    return;
  }
  if (ask_obj.isOpen()) return;
  if (neural_obj.isHudActive()) return; // Drawn when the running screen closes
  if (current_menu == &miniKbMenu) return; // typeText() draws that page

  tft.fillScreen(TFT_BLACK);
  shown_battery = this->batteryPercent();
  CardputerUI::header(tft, current_menu->name.c_str(), shown_battery);

  if (this->atSection(Section::Home)) {
    for (uint8_t i = 0; i < CardputerMenu::kHomeTiles; ++i)
      CardputerUI::homeTile(tft, i, CardputerMenu::itemAt(Section::Home, i)->label,
                            i == current_menu->selected);
    CardputerUI::footer(tft, home_chips, 4);
  } else if (this->rowCount(current_menu) > 0) {
    this->drawMenuRows();
    if (this->atSection(Section::Monitor)) CardputerUI::footer(tft, monitor_chips, 3);
    else CardputerUI::footer(tft, list_chips, 4);
  } else {
    // A page: the tool writes its text below the header
    CardputerUI::headerBackChip(tft);
    if (this->isPickList(current_menu))
      CardputerUI::listHint(tft, "Nothing here yet. Run a scan first.", false);
  }
  this->refreshMenuScreen(millis(), true);
  // Tools print from wherever the cursor is, in plain text
  tft.setCursor(0, SCREEN_HEIGHT / 3);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
}

// Keeps the header, status line and long names up to date.
void MenuFunctions::refreshMenuScreen(uint32_t now, bool force) {
  if (!current_menu || help_open || !this->menuOnScreen() || neural_obj.isHudActive() ||
      ask_obj.isOpen()) return;
  const bool list = this->rowCount(current_menu) > 0;

  if (list && marquee_menu == current_menu && marquee_selected == current_menu->selected &&
      marquee_max_offset > 0 && !this->atSection(Section::Home)) {
    const uint16_t offset = MenuMarquee::offsetForElapsed(now - marquee_selected_since, marquee_max_offset);
    if (offset != marquee_rendered_offset) {
      const uint32_t since = marquee_selected_since;
      this->drawMenuRow(current_menu->selected - (hasBackRow(current_menu) ? 1 : 0), offset);
      marquee_selected_since = since;
      marquee_rendered_offset = offset;
    }
  }

  if (!force && now - last_screen_ms < REFRESH_MS) return;
  last_screen_ms = now;

  const int battery = this->batteryPercent();
  if (battery != shown_battery) {
    shown_battery = battery;
    CardputerUI::headerBattery(display_obj.tft, battery);
  }
  if (this->atSection(Section::Home)) {
    CardputerUI::HomeStatus status;
    this->currentHomeStatus(status);
    if (force || status.tone != shown_status.tone || strcmp(status.left, shown_status.left) != 0 ||
        strcmp(status.right, shown_status.right) != 0) {
      shown_status = status;
      CardputerUI::homeStatus(display_obj.tft, status);
    }
  } else if (list) {
    char hint[sizeof(shown_hint)];
    bool alert;
    this->currentHint(hint, sizeof(hint), alert);
    if (force || alert != shown_hint_alert || strcmp(hint, shown_hint) != 0) {
      strlcpy(shown_hint, hint, sizeof(shown_hint));
      shown_hint_alert = alert;
      CardputerUI::listHint(display_obj.tft, hint, alert);
    }
  }
}

// Redraws whatever is showing, after something else drew over it.
void MenuFunctions::repaint() {
  if (ask_obj.isOpen()) ask_obj.draw();
  else if (!help_open && neural_obj.isHudActive()) neural_obj.renderHud(true);
  else this->drawMenu();
}

// Opens an entry the way a person would, so Back and the section stay right.
void MenuFunctions::openFromAsk(const Item& item) {
  this->changeMenu(this->sectionMenu(item.section), true);
  for (uint8_t i = 0; i < CardputerMenu::itemCount(item.section); ++i)
    if (CardputerMenu::itemAt(item.section, i) == &item) current_menu->selected = i;
  this->drawMenu();
  this->openItem(item);
}

// --- Keys -----------------------------------------------------------------

Key MenuFunctions::readKey(uint32_t now) {
  this->updateKeyboard();
  Key down = Key::None;
  if (marauder_keyboard.isPressed()) {
    for (const char* c = CardputerMenu::kKeyChars; *c && down == Key::None; ++c)
      if (marauder_keyboard.isKeyPressed(*c)) down = CardputerMenu::keyFromChar(*c);
    // Any other character still counts for "press any key". Shift alone doesn't.
    for (size_t i = 0; i < sizeof(marauder_keyboard._ascii_list) && down == Key::None; ++i)
      if (marauder_keyboard.isKeyPressed(marauder_keyboard._ascii_list[i])) down = Key::Other;
  }
  return key_repeat.update(down, now);
}

// Text entry starts listening at once, so the key that opened it must be up.
void MenuFunctions::waitForKeyRelease() {
  const uint32_t start = millis();
  do {
    this->updateKeyboard();
    delay(5);
  } while (marauder_keyboard.isPressed() && millis() - start < 1000);
}

// The page for typing a password or a name. The keys are read by position:
// Enter and Del share their codes with '(' and '*', which passwords can hold.
bool MenuFunctions::typeText(CardputerUI::TextEntry& entry, String& value) {
  constexpr int kEraseColumn = 13, kEraseRow = 0, kTabRow = 1, kEnterRow = 2;
  std::vector<Point2D_t> held;
  uint32_t erase_at = 0;
  value = "";
  entry.text = value.c_str();
  this->waitForKeyRelease();
  CardputerUI::textEntry(display_obj.tft, entry);

  while (true) {
    this->updateKeyboard();
    const std::vector<Point2D_t> keys = marauder_keyboard.keyList();
    bool changed = false;
    bool erasing = false;
    for (const Point2D_t& key : keys) {
      bool fresh = true;
      for (const Point2D_t& old : held)
        if (old.x == key.x && old.y == key.y) fresh = false;

      if (key.x == kEraseColumn && key.y == kEraseRow) {
        erasing = true;
        if (!fresh && static_cast<int32_t>(millis() - erase_at) < 0) continue;
        erase_at = millis() + (fresh ? 450 : 80);
        if (value.length() == 0) continue;
        value.remove(value.length() - 1);
        changed = true;
        continue;
      }
      if (!fresh) continue;
      if (key.x == kEraseColumn && key.y == kEnterRow) {
        if (value.length() == 0) continue;
        this->waitForKeyRelease();
        return true;
      }
      if (key.x == 0 && key.y == kTabRow) continue;
      const char typed = static_cast<char>(marauder_keyboard.getKey(key));
      if (typed == '`') {
        this->waitForKeyRelease();
        return false;
      }
      if (typed < 32 || typed > 126 || value.length() >= entry.max_length) continue;
      value += typed;
      changed = true;
    }
    if (!erasing) erase_at = 0;
    held = keys;
    if (changed) {
      entry.text = value.c_str();
      CardputerUI::textEntryValue(display_obj.tft, entry);
    }
    delay(10);
  }
}

String MenuFunctions::enterPassword(Menu* page) {
  const bool named = page->name != "Mini Keyboard";
  CardputerUI::TextEntry entry = {named ? page->name.c_str() : "Wi-Fi password", "", 63, "", "OK",
                                  "Cancel"};
  String value;
  if (!this->typeText(entry, value)) value = "";
  this->changeMenu(page->parentMenu, true);
  // Geofence names borrow this page, so hand it back as it was
  page->name = "Mini Keyboard";
  page->parentMenu = &wifiGeneralMenu;
  return value;
}

void MenuFunctions::enterNames(Menu* page) {
  char note[39] = "";
  CardputerUI::TextEntry entry = {"Add network names", "", 32, note, "Add", "Done"};
  String value;
  while (this->typeText(entry, value)) {
    ssid added = {value, static_cast<uint8_t>(random(1, 12)), {}, false};
    for (uint8_t& octet : added.bssid) octet = random(256);
    ssids->unshift(added);
    snprintf(note, sizeof(note), "Added %.32s", value.c_str());
  }
  this->changeMenu(page->parentMenu, true);
}

void MenuFunctions::goHome() {
  // Step back through a tool's own pages, so each one can clean up
  for (uint8_t i = 0; i < 8 && this->sectionOf(current_menu) < 0; ++i) this->goBack();
  this->changeMenu(this->sectionMenu(Section::Home), true);
}

void MenuFunctions::goBack() {
  if (this->sectionOf(current_menu) < 0 && !neural_obj.isProfileRunning() && current_menu->list &&
      current_menu->list->size() > 0) {
    const MenuNode first = current_menu->list->get(0);
    if (first.name == "Back" || first.name == "Cancel") {
      keep_selection = true;
      first.callable();
      keep_selection = false;
      return;
    }
  }
  if (!current_menu->parentMenu) return;
  keep_selection = true;
  this->changeMenu(current_menu->parentMenu, true);
}

void MenuFunctions::openSelected() {
  if (this->rowCount(current_menu) == 0) return;
  Menu* before = current_menu;
  const MenuNode node = current_menu->list->get(current_menu->selected);
  if (!node.callable) return;
  this->waitForKeyRelease();
  node.callable();

  if (before == &settingsMenu && current_menu == &specSettingMenu) {
    // A setting flips in place instead of opening a page that says it flipped
    keep_selection = true;
    this->changeMenu(&settingsMenu, true);
  } else if (current_menu == before && this->sectionOf(before) < 0 && this->menuOnScreen()) {
    this->drawMenuRow(current_menu->selected - (hasBackRow(current_menu) ? 1 : 0));
  }
}

void MenuFunctions::handleMenuKey(Key key) {
  if (key == Key::None) return;
  toast_text[0] = '\0';
  const bool home = this->atSection(Section::Home);
  const uint16_t hidden = hasBackRow(current_menu) ? 1 : 0;
  const uint16_t count = this->rowCount(current_menu);

  const int8_t digit = CardputerMenu::digitIndex(key);
  if (digit >= 0) {
    if (digit >= count) return;
    const uint16_t previous = current_menu->selected;
    current_menu->selected = digit + hidden;
    if (previous != current_menu->selected) {
      if (home) {
        this->drawMenu();
      } else {
        this->drawMenuRows();
        this->refreshMenuScreen(millis(), true);
      }
    }
    this->openSelected();
    return;
  }

  switch (key) {
    case Key::Help:
      help_open = true;
      this->repaint();
      break;
    case Key::Ask:
      ask_obj.open();
      break;
    case Key::Home:
      if (!home) this->goHome();
      else if (neural_obj.hasLiveView()) neural_obj.openLiveView();
      else this->toast("Nothing is running");
      break;
    case Key::Stop:
      if (neural_obj.isProfileRunning()) {
        neural_obj.stopRun();
        this->toast("Stopped");
      } else if (count == 0) {
        this->goBack();
      }
      break;
    case Key::Mute:
      this->toast(neural_obj.toggleMute() ? "Sound off" : "Sound on");
      break;
    case Key::Screen:
      neural_obj.blankScreen();
      break;
    case Key::AutoStart:
      if (this->atSection(Section::Monitor)) {
        neural_obj.togglePatrolAutorun();
        this->drawMenu();
      }
      break;
    case Key::Open:
      if (count) this->openSelected();
      else this->goBack();
      break;
    case Key::Back:
      this->goBack();
      break;
    case Key::Up:
    case Key::Down:
    case Key::Left:
    case Key::Right:
      if (home) {
        const uint8_t old = current_menu->selected;
        current_menu->selected = CardputerMenu::moveOnHome(old, key);
        CardputerUI::homeTile(display_obj.tft, old, CardputerMenu::itemAt(Section::Home, old)->label, false);
        CardputerUI::homeTile(display_obj.tft, current_menu->selected,
                              CardputerMenu::itemAt(Section::Home, current_menu->selected)->label, true);
      } else if (key == Key::Left) {
        this->goBack();
      } else if (key != Key::Right && count) {
        current_menu->selected =
            CardputerMenu::moveInList(current_menu->selected - hidden, count, key) + hidden;
        this->drawMenuRows();
        this->refreshMenuScreen(millis(), true);
      }
      break;
    default:
      break;
  }
}

// A tool is running and drawing its own screen.
void MenuFunctions::handleToolKey(Key key) {
  switch (key) {
    case Key::Stop:
    case Key::Open:
    case Key::Back:
      this->stopTool();
      break;
    case Key::Home:
      this->stopTool();
      this->goHome();
      break;
    case Key::Ask:
      this->stopTool();
      ask_obj.open();
      break;
    case Key::Mute: neural_obj.toggleMute(); break;
    case Key::Screen: neural_obj.blankScreen(); break;
    case Key::Up: this->nudgeTool(true); break;
    case Key::Down: this->nudgeTool(false); break;
    default: break;
  }
}

void MenuFunctions::stopTool() {
  wifi_scan_obj.StartScan(WIFI_SCAN_OFF);
  // Restore display state without a full reinit, which would flash the screen
  display_obj.tft.setRotation(SCREEN_ORIENTATION);
  this->changeMenu(current_menu, true);
}

void MenuFunctions::nudgeTool(bool up) {
  switch (wifi_scan_obj.currentScanMode) {
    case WIFI_PACKET_MONITOR:
    case WIFI_SCAN_EAPOL:
    case WIFI_SCAN_CHAN_ANALYZER:
    case WIFI_SCAN_PACKET_RATE:
    case WIFI_SCAN_RAW_CAPTURE:
    case WIFI_SCAN_AP:
    case BT_SCAN_FLOCK:
    case WIFI_SCAN_PROBE:
    case WIFI_SCAN_DEAUTH:
    case WIFI_SCAN_SIG_STREN: {
      const uint8_t channel = wifi_scan_obj.set_channel;
      if (up) wifi_scan_obj.changeChannel(channel < 14 ? channel + 1 : 1);
      else wifi_scan_obj.changeChannel(channel > 1 ? channel - 1 : 14);
      break;
    }
    #if defined(HAS_CSI_BUTTON_CONTROLS) && defined(HAS_CSI_MOTION)
      case WIFI_SCAN_CSI_MOTION:
        if (up) csi_motion_obj.recalibrate();
        break;
    #endif
    case WIFI_SCAN_CHAN_ACT:
      if (up && wifi_scan_obj.activity_page < MAX_CHANNEL / CHAN_PER_PAGE) wifi_scan_obj.activity_page++;
      else if (!up && wifi_scan_obj.activity_page > 1) wifi_scan_obj.activity_page--;
      wifi_scan_obj.drawChannelLine();
      break;
    default:
      break;
  }
}

#endif
