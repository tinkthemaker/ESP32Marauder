#include "CardputerUI.h"

#ifdef MARAUDER_CARDPUTER

#include <stdio.h>
#include <string.h>

namespace CardputerUI {

namespace {

constexpr uint16_t kBlack = 0x0000;
constexpr uint16_t kWhite = 0xFFFF;
constexpr uint16_t kGold = 0xFEA0;
constexpr uint16_t kBar = 0x20E0;
constexpr uint16_t kSecondary = 0xBC66;
constexpr uint16_t kLine = 0x49C0;
constexpr uint16_t kRed = 0xF800;
constexpr uint16_t kGreen = 0x07E0;

constexpr int16_t kWidth = 240;
constexpr int16_t kHeight = 135;
constexpr int16_t kHeaderHeight = 16;

int16_t width(const char* text, uint8_t size = 1) {
  return static_cast<int16_t>(strlen(text)) * 6 * size;
}

// TFT_eSPI drops control characters, so the arrows are drawn here.
void arrow(TFT_eSPI& tft, char c, int16_t x, int16_t y, uint16_t color, uint16_t back) {
  static const uint8_t glyphs[4][5] = {
    {0x08, 0x04, 0x7E, 0x04, 0x08},  // up
    {0x10, 0x20, 0x7E, 0x20, 0x10},  // down
    {0x08, 0x08, 0x2A, 0x1C, 0x08},  // right
    {0x08, 0x1C, 0x2A, 0x08, 0x08},  // left
  };
  tft.fillRect(x, y, 6, 8, back);
  const uint8_t* glyph = glyphs[c - 0x18];
  for (uint8_t column = 0; column < 5; ++column)
    for (uint8_t row = 0; row < 8; ++row)
      if (glyph[column] >> row & 1) tft.fillRect(x + column, y + row, 1, 1, color);
}

int16_t text(TFT_eSPI& tft, const char* value, int16_t x, int16_t y, uint16_t color,
             uint16_t back, uint8_t size = 1) {
  tft.setFreeFont(NULL);
  tft.setTextWrap(false);
  tft.setTextSize(size);
  tft.setTextColor(color, back);
  char one[2] = {0, 0};
  for (; *value; ++value, x += 6 * size) {
    if (*value >= 0x18 && *value <= 0x1B) {
      arrow(tft, *value, x, y, color, back);
      continue;
    }
    one[0] = *value;
    tft.setCursor(x, y);
    tft.print(one);
  }
  tft.setTextSize(1);
  return x;
}

// x is the last pixel column the text may use.
void textRight(TFT_eSPI& tft, const char* value, int16_t x, int16_t y, uint16_t color,
               uint16_t back) {
  text(tft, value, x - width(value) + 1, y, color, back);
}

void textCenter(TFT_eSPI& tft, const char* value, int16_t x, int16_t y, uint16_t color,
                uint16_t back, uint8_t size = 1) {
  text(tft, value, x - (width(value, size) - size) / 2, y, color, back, size);
}

int16_t chip(TFT_eSPI& tft, const Chip& item, int16_t x, int16_t y, uint16_t back) {
  const int16_t box = width(item.key) + 3;
  tft.fillRect(x, y - 2, box, 11, kAmber);
  text(tft, item.key, x + 2, y, kBlack, kAmber);
  return text(tft, item.label, x + box + 3, y, kSecondary, back) + 5;
}

struct Block {
  uint8_t x, y, w, h;
};

// 16x16 icons in Home order, as rectangles
const Block kMonitorIcon[] = {
  {0, 2, 16, 1}, {0, 12, 16, 1}, {0, 2, 1, 11}, {15, 2, 1, 11}, {2, 7, 3, 2}, {5, 5, 1, 2},
  {6, 4, 1, 2}, {7, 6, 1, 2}, {8, 9, 1, 2}, {9, 10, 1, 2}, {10, 8, 1, 2}, {11, 7, 3, 2},
  {5, 14, 6, 1}};
const Block kWifiIcon[] = {
  {3, 1, 10, 2}, {1, 2, 2, 2}, {13, 2, 2, 2}, {5, 5, 6, 2}, {3, 6, 2, 2}, {11, 6, 2, 2},
  {0, 4, 1, 1}, {15, 4, 1, 1}, {7, 9, 2, 2}, {6, 12, 4, 3}};
const Block kBluetoothIcon[] = {
  {7, 0, 2, 16}, {9, 1, 1, 1}, {10, 2, 1, 1}, {11, 3, 1, 1}, {12, 4, 1, 1}, {11, 5, 1, 1},
  {10, 6, 1, 1}, {9, 7, 1, 2}, {10, 9, 1, 1}, {11, 10, 1, 1}, {12, 11, 1, 1}, {11, 12, 1, 1},
  {10, 13, 1, 1}, {9, 14, 1, 1}, {6, 6, 1, 1}, {5, 5, 1, 1}, {4, 4, 1, 1}, {3, 3, 1, 1},
  {6, 9, 1, 1}, {5, 10, 1, 1}, {4, 11, 1, 1}, {3, 12, 1, 1}};
const Block kGpsIcon[] = {
  {5, 0, 6, 2}, {3, 1, 2, 2}, {11, 1, 2, 2}, {2, 3, 2, 5}, {12, 3, 2, 5}, {3, 8, 2, 2},
  {11, 8, 2, 2}, {4, 10, 2, 2}, {10, 10, 2, 2}, {6, 12, 4, 2}, {7, 14, 2, 2}, {7, 4, 2, 3}};
const Block kAttackIcon[] = {
  {9, 0, 3, 2}, {8, 2, 3, 2}, {7, 4, 3, 2}, {5, 6, 7, 2}, {7, 8, 3, 2}, {6, 10, 3, 2},
  {5, 12, 2, 2}, {4, 14, 2, 2}};
const Block kDeviceIcon[] = {
  {3, 0, 10, 1}, {3, 15, 10, 1}, {2, 1, 1, 14}, {13, 1, 1, 14}, {4, 2, 8, 6}, {4, 10, 2, 1},
  {7, 10, 2, 1}, {10, 10, 2, 1}, {4, 13, 2, 1}, {7, 13, 2, 1}, {10, 13, 2, 1}};

struct Icon {
  const Block* blocks;
  uint8_t count;
};
#define CP_ICON(blocks) {blocks, sizeof(blocks) / sizeof(blocks[0])}
const Icon kIcons[] = {CP_ICON(kMonitorIcon), CP_ICON(kWifiIcon), CP_ICON(kBluetoothIcon),
                       CP_ICON(kGpsIcon), CP_ICON(kAttackIcon), CP_ICON(kDeviceIcon)};
#undef CP_ICON
constexpr uint8_t kAttackTile = 4;

}  // namespace

void headerBattery(TFT_eSPI& tft, int battery) {
  tft.fillRect(182, 0, kWidth - 182, kHeaderHeight, kBar);
  if (battery < 0) return;
  if (battery > 100) battery = 100;
  const uint16_t color = battery <= 25 ? kRed : kAmber;
  char value[6];
  snprintf(value, sizeof(value), "%d%%", battery);
  textRight(tft, value, 208, 5, color, kBar);
  tft.fillRect(212, 4, 20, 9, color);
  tft.fillRect(213, 5, 18, 7, kBar);
  tft.fillRect(214, 6, (16 * battery + 50) / 100, 5, color);
  tft.fillRect(232, 6, 2, 5, color);
}

void header(TFT_eSPI& tft, const char* title, int battery) {
  tft.fillRect(0, 0, kWidth, kHeaderHeight, kBar);
  char upper[21];
  size_t length = 0;
  for (; title[length] && length < sizeof(upper) - 1; ++length) {
    const char c = title[length];
    upper[length] = c >= 'a' && c <= 'z' ? c - 32 : c;
  }
  while (length && upper[length - 1] == ' ') --length;
  upper[length] = '\0';
  text(tft, upper, 4, 5, kGold, kBar);
  headerBattery(tft, battery);
}

void headerPosition(TFT_eSPI& tft, uint16_t index, uint16_t count) {
  char value[14];
  snprintf(value, sizeof(value), "%u of %u", (unsigned)index, (unsigned)count);
  tft.fillRect(126, 0, 55, kHeaderHeight, kBar);
  textRight(tft, value, 180, 5, kSecondary, kBar);
}

void headerBackChip(TFT_eSPI& tft) {
  tft.fillRect(126, 0, 55, kHeaderHeight, kBar);
  chip(tft, {"Del", "Back"}, 130, 5, kBar);
}

void footer(TFT_eSPI& tft, const Chip* chips, uint8_t count) {
  tft.fillRect(0, 120, kWidth, kHeight - 120, kBlack);
  tft.fillRect(0, 120, kWidth, 1, kLine);
  int16_t x = 3;
  for (uint8_t i = 0; i < count; ++i) x = chip(tft, chips[i], x, 125, kBlack);
}

void homeStatus(TFT_eSPI& tft, const HomeStatus& status) {
  const bool running = status.tone == HomeStatus::Running;
  const uint16_t back = status.tone == HomeStatus::Alert ? kRed : running ? kLine : kBlack;
  tft.fillRect(0, 17, kWidth, 14, back);
  int16_t x = 5;
  if (running) {
    tft.fillRect(5, 21, 6, 6, kGreen);
    x = 16;
  }
  const uint16_t strong = status.tone == HomeStatus::Alert ? kWhite : kGold;
  text(tft, status.left, x, 20, status.tone == HomeStatus::Idle ? kAmber : strong, back);
  textRight(tft, status.right, 236, 20, status.tone == HomeStatus::Idle ? kSecondary : strong, back);
}

void homeTile(TFT_eSPI& tft, uint8_t index, const char* label, bool selected) {
  if (index >= sizeof(kIcons) / sizeof(kIcons[0])) return;
  const int16_t x = 3 + (index % 3) * 79;
  const int16_t y = 33 + (index / 3) * 43;
  const uint16_t color = index == kAttackTile ? kAttack : kAmber;
  const uint16_t back = selected ? color : kBlack;
  const uint16_t front = selected ? kBlack : color;
  tft.fillRect(x, y, 76, 41, selected ? color : kLine);
  tft.fillRect(x + 1, y + 1, 74, 39, back);
  const char number[2] = {static_cast<char>('1' + index), '\0'};
  text(tft, number, x + 4, y + 4, selected ? kBlack : kSecondary, back);
  for (uint8_t i = 0; i < kIcons[index].count; ++i) {
    const Block& block = kIcons[index].blocks[i];
    tft.fillRect(x + 30 + block.x, y + 6 + block.y, block.w, block.h, front);
  }
  textCenter(tft, label, x + 38, y + 28, front, back);
}

void listRow(TFT_eSPI& tft, uint8_t row, const Row& item) {
  const int16_t y = 18 + 14 * row;
  const uint16_t color = item.disabled ? kSecondary : item.color;
  const uint16_t back = item.selected ? color : kBlack;
  const uint16_t front = item.selected ? kBlack : color;
  tft.fillRect(0, y, 234, 14, back);
  if (item.number > 0 && item.number < 10) {
    const char number[2] = {static_cast<char>('0' + item.number), '\0'};
    text(tft, number, 5, y + 3, item.selected ? kBlack : kSecondary, back);
  }
  const size_t note_length = strlen(item.note) + (item.submenu ? 1 : 0);
  char label[kRowChars + 1];
  size_t room = kRowChars;
  if (note_length) room = note_length + 1 < room ? room - note_length - 1 : 0;
  strncpy(label, item.label, room);
  label[room] = '\0';
  text(tft, label, 17, y + 3, front, back);
  if (item.submenu) textRight(tft, CP_RIGHT, 228, y + 3, front, back);
  else if (item.note[0])
    textRight(tft, item.note, 228, y + 3,
              item.selected || item.disabled || !item.note_color ? front : item.note_color, back);
}

void listScrollbar(TFT_eSPI& tft, uint16_t top, uint16_t count, uint16_t color) {
  constexpr int16_t height = 84;
  constexpr uint16_t rows = 6;
  if (count <= rows) return;
  int32_t bar = height * rows / count;
  if (bar < 4) bar = 4;
  tft.fillRect(237, 18, 2, height, kLine);
  tft.fillRect(237, 18 + static_cast<int32_t>(height - bar) * top / (count - rows), 2, bar, color);
}

void listHint(TFT_eSPI& tft, const char* value, bool alert) {
  const uint16_t back = alert ? kRed : kBlack;
  tft.fillRect(0, 103, 236, 15, back);
  char line[40];
  strncpy(line, value, sizeof(line) - 1);
  line[sizeof(line) - 1] = '\0';
  text(tft, line, 5, 107, alert ? kWhite : kSecondary, back);
}

void page(TFT_eSPI& tft, const char* title, int battery) {
  tft.fillScreen(kBlack);
  header(tft, title, battery);
}

void textLine(TFT_eSPI& tft, int16_t y, const char* value, Tone tone) {
  static const uint16_t colors[] = {kGold, kAmber, kSecondary, kGreen};
  char line[kLineChars + 1];
  strncpy(line, value, kLineChars);
  line[kLineChars] = '\0';
  tft.fillRect(0, y, kWidth, 8, kBlack);
  text(tft, line, 5, y, colors[static_cast<uint8_t>(tone)], kBlack);
}

void stepLine(TFT_eSPI& tft, uint8_t row, const char* value, bool done) {
  const int16_t y = 36 + 13 * row;
  char line[kLineChars - 1];
  strncpy(line, value, sizeof(line) - 1);
  line[sizeof(line) - 1] = '\0';
  tft.fillRect(0, y, kWidth, 8, kBlack);
  tft.fillRect(5, y + 1, 6, 6, done ? kGreen : kAmber);
  text(tft, line, 16, y, kAmber, kBlack);
}

void inputBox(TFT_eSPI& tft, const char* value, bool active) {
  constexpr size_t kShown = 36;
  const size_t length = strlen(value);
  tft.drawRect(3, 20, 234, 18, active ? kAmber : kLine);
  tft.fillRect(4, 21, 232, 16, kBlack);
  const int16_t end =
      text(tft, length > kShown ? value + length - kShown : value, 8, 25, kGold, kBlack);
  if (active) tft.fillRect(end, 25, 5, 8, kGold);
}

void textEntryValue(TFT_eSPI& tft, const TextEntry& entry) {
  // The end of a long value stays in view, with its cursor
  constexpr size_t kShown = 36;
  const size_t length = strlen(entry.text);
  const char* tail = length > kShown ? entry.text + length - kShown : entry.text;
  tft.fillRect(6, 41, 228, 18, kBlack);
  const int16_t end = text(tft, tail, 8, 46, kGold, kBlack);
  tft.fillRect(end, 54, 6, 2, kGold);

  char count[12];
  snprintf(count, sizeof(count), "%u of %u", static_cast<unsigned>(length), entry.max_length);
  tft.fillRect(0, 66, kWidth, 8, kBlack);
  textRight(tft, count, 235, 66, kSecondary, kBlack);
  tft.fillRect(0, 84, kWidth, 8, kBlack);
  char line[39];
  strncpy(line, entry.note, sizeof(line) - 1);
  line[sizeof(line) - 1] = '\0';
  text(tft, line, 5, 84, kSecondary, kBlack);
}

void textEntry(TFT_eSPI& tft, const TextEntry& entry) {
  tft.fillScreen(kBlack);
  header(tft, entry.title, -1);
  text(tft, "Type it, then press Enter", 5, 26, kAmber, kBlack);
  tft.drawRect(4, 39, 232, 22, kAmber);
  textEntryValue(tft, entry);
  const Chip chips[] = {{"Enter", entry.enter_label}, {"Del", "Erase"}, {"`", entry.leave_label}};
  footer(tft, chips, sizeof(chips) / sizeof(chips[0]));
}

void help(TFT_eSPI& tft) {
  static const Chip rows[] = {
    {CP_LEFT CP_UP CP_DOWN CP_RIGHT, "Move"},
    {"1-9", "Jump straight to an item"},
    {"Enter", "Open or start"},
    {"Del", "Back one step"},
    {"H", "Home, or the running screen"},
    {"Space", "Ask Claude, or find a tool"},
    {"X", "Stop what is running"},
    {"M  B", "Mute, screen off"},
  };
  tft.fillScreen(kBlack);
  header(tft, "Keys", -1);
  for (uint8_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i) {
    const int16_t y = 20 + 12 * i;
    tft.fillRect(5, y - 2, width(rows[i].key) + 3, 11, kAmber);
    text(tft, rows[i].key, 7, y, kBlack, kAmber);
    text(tft, rows[i].label, 52, y, kAmber, kBlack);
  }
  static const Chip close[] = {{"Any key", "Close"}};
  footer(tft, close, 1);
}

void live(TFT_eSPI& tft, const LiveStatus& status, LiveStatus& shown, bool all) {
  static const Chip chips[] = {{"X", "Stop"}, {"H", "Home"}, {"M", "Mute"}, {"B", "Screen"}};
  static const char* const labels[] = {"Networks", "Clients", "Probes", "Bluetooth"};

  if (all) tft.fillScreen(kBlack);
  if (all || strcmp(status.title, shown.title) != 0 || status.running != shown.running) {
    header(tft, status.title, status.battery);
    if (status.running) {
      tft.fillRect(146, 6, 5, 5, kGreen);
      text(tft, "ON", 154, 5, kGreen, kBar);
    }
  } else if (status.battery != shown.battery) {
    headerBattery(tft, status.battery);
  }

  if (all || strcmp(status.now, shown.now) != 0 || strcmp(status.clock, shown.clock) != 0) {
    char line[39];
    const int room = 38 - static_cast<int>(strlen(status.clock));
    snprintf(line, sizeof(line), "%-*.*s", room, room, status.now);
    text(tft, line, 5, 20, kAmber, kBlack);
    textRight(tft, status.clock, 235, 20, kGold, kBlack);
  }
  if (all || status.progress != shown.progress) {
    const int16_t done = status.progress > 0 ? 230 * status.progress / 100 : 0;
    tft.fillRect(5, 30, done, 3, kAmber);
    tft.fillRect(5 + done, 30, 230 - done, 3, kLine);
  }

  const uint16_t counts[] = {status.networks, status.clients, status.probes, status.bluetooth};
  const uint16_t before[] = {shown.networks, shown.clients, shown.probes, shown.bluetooth};
  for (uint8_t i = 0; i < 4; ++i) {
    const int16_t x = 3 + i * 59;
    if (all) {
      tft.fillRect(x, 38, 57, 42, kLine);
      tft.fillRect(x + 1, 39, 55, 40, kBlack);
      textCenter(tft, labels[i], x + 28, 67, kSecondary, kBlack);
    }
    if (all || counts[i] != before[i]) {
      char value[6];
      snprintf(value, sizeof(value), "%u", (unsigned)(counts[i] > 9999 ? 9999 : counts[i]));
      tft.fillRect(x + 1, 45, 55, 16, kBlack);
      textCenter(tft, value, x + 28, 45, kGold, kBlack, 2);
    }
  }

  if (all || status.alerting != shown.alerting || strcmp(status.alert, shown.alert) != 0) {
    const uint16_t back = status.alerting ? kRed : kBlack;
    tft.fillRect(0, 85, kWidth, 15, back);
    text(tft, status.alert, 5, 89, status.alerting ? kWhite : kSecondary, back);
  }
  if (all || strcmp(status.saving, shown.saving) != 0 || strcmp(status.sound, shown.sound) != 0) {
    tft.fillRect(0, 105, kWidth, 12, kBlack);
    text(tft, status.saving, 5, 107, kSecondary, kBlack);
    textRight(tft, status.sound, 235, 107, kSecondary, kBlack);
  }
  if (all) footer(tft, chips, 4);
  shown = status;
}

}  // namespace CardputerUI

#endif
