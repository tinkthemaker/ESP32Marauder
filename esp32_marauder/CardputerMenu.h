#pragma once

#include <stddef.h>
#include <stdint.h>

// What the Cardputer's menus contain and what its keys do. No Arduino or
// display code in here, so the native tests can check all of it.
namespace CardputerMenu {

enum class Section : uint8_t {
  Home,
  Monitor,
  Wifi,
  WifiWatch,
  WifiFind,
  WifiCapture,
  WifiNetwork,
  WifiServices,
  WifiLists,
  WifiClear,
  Bluetooth,
  BtFind,
  BtType,
  Gps,
  Attacks,
  AttacksWifi,
  AttacksBt,
  Device,
  DeviceUpdate,
  Restart,
  Count
};

constexpr uint8_t kSectionCount = static_cast<uint8_t>(Section::Count);

// The shared Marauder menu that a tool's code still lives in.
enum class Source : uint8_t {
  None,
  Main,
  Recon,
  WifiScanner,
  WifiSniffer,
  WifiAttack,
  WifiGeneral,
  BtSniffer,
  BtAttack,
  Device,
  Gps
};

enum class Action : uint8_t {
  Section,  // Open another section
  Profile,  // Start a monitor profile (tool = its name)
  Tool,     // Run the entry called `tool` from the menu `source`
  PiCheck,  // Open the network check, which runs on the Pi
  Back      // Do nothing and go back
};

enum Needs : uint8_t { NEEDS_NOTHING = 0, NEEDS_GPS = 1, NEEDS_SD = 2 };

struct Item {
  Section section;
  const char* label;
  const char* hint;
  Action action;
  Section opens;
  Source source;
  const char* tool;
  uint8_t needs;
};

const char* sectionTitle(Section section);
Section sectionParent(Section section);
bool isAttackSection(Section section);
uint8_t itemCount(Section section);
const Item* itemAt(Section section, uint8_t index);
// The section to land on when a shared menu asks for one of its old parents.
Section homeForSource(Source source);
// Compares names without the trailing space some of them carry.
bool sameName(const char* a, const char* b);

enum class Key : uint8_t {
  None,
  Up,
  Down,
  Left,
  Right,
  Open,
  Back,
  Home,
  Stop,
  Mute,
  Screen,
  AutoStart,
  Help,
  Ask,
  Other,
  Digit1  // Digits 1-9 follow in order. Keep last.
};

// Characters to look for on the keyboard, in the order they win.
extern const char kKeyChars[];
Key keyFromChar(char c);
int8_t digitIndex(Key key);  // 0-8, or -1 for other keys

// Turns "this key is down" into single presses. Up and down repeat when held.
class KeyRepeat {
 public:
  static constexpr uint32_t kHoldDelayMs = 450;
  static constexpr uint32_t kRepeatMs = 110;
  Key update(Key down, uint32_t now);

 private:
  Key last_ = Key::None;
  uint32_t pressed_at_ = 0;
  uint32_t repeated_at_ = 0;
};

constexpr uint8_t kHomeColumns = 3;
constexpr uint8_t kHomeTiles = 6;
constexpr uint8_t kListRows = 6;

uint8_t moveOnHome(uint8_t selected, Key key);
uint16_t moveInList(uint16_t selected, uint16_t count, Key key);
uint16_t firstVisibleRow(uint16_t selected, uint16_t count);

}  // namespace CardputerMenu
