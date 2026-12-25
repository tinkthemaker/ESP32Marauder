#pragma once

#ifndef CARDPUTER_UI_HOST
  #include "configs.h"
#endif

#ifdef MARAUDER_CARDPUTER

#include <TFT_eSPI.h>
#include <stdint.h>

// Draws the Cardputer's 240x135 screens. Callers pass plain values in, so this
// file never touches the menus or the radio itself.
namespace CardputerUI {

// Arrow glyphs for key chips, at their CP437 positions
#define CP_UP    "\x18"
#define CP_DOWN  "\x19"
#define CP_RIGHT "\x1a"
#define CP_LEFT  "\x1b"

struct Chip {
  const char* key;
  const char* label;
};

constexpr uint16_t kAmber = 0xFD20;
constexpr uint16_t kAttack = 0xFB2C;

// Bar at the top. battery is a percentage, or -1 when unknown.
void header(TFT_eSPI& tft, const char* title, int battery);
void headerBattery(TFT_eSPI& tft, int battery);
void headerPosition(TFT_eSPI& tft, uint16_t index, uint16_t count);
void headerBackChip(TFT_eSPI& tft);  // For pages that fill the space below
void footer(TFT_eSPI& tft, const Chip* chips, uint8_t count);

struct HomeStatus {
  char left[28];
  char right[24];
  enum Tone : uint8_t { Idle, Running, Alert } tone;
};
void homeStatus(TFT_eSPI& tft, const HomeStatus& status);
void homeTile(TFT_eSPI& tft, uint8_t index, const char* label, bool selected);

struct Row {
  const char* label;
  const char* note;  // Right side, or ""
  uint8_t number;    // 0 = none
  uint16_t color;
  bool selected;
  bool disabled;
  bool submenu;
  uint16_t note_color;  // 0 = same as the label
};
constexpr uint8_t kRowChars = 35;
void listRow(TFT_eSPI& tft, uint8_t row, const Row& item);
void listScrollbar(TFT_eSPI& tft, uint16_t top, uint16_t count, uint16_t color);
void listHint(TFT_eSPI& tft, const char* text, bool alert);

void help(TFT_eSPI& tft);

// Plain pages: a cleared screen with a header, then one line at a time
enum class Tone : uint8_t { Strong, Normal, Dim, Good };
constexpr uint8_t kLineChars = 38;
void page(TFT_eSPI& tft, const char* title, int battery);
void textLine(TFT_eSPI& tft, int16_t y, const char* text, Tone tone);
void stepLine(TFT_eSPI& tft, uint8_t row, const char* text, bool done);
void inputBox(TFT_eSPI& tft, const char* text, bool active);  // Shows the end of a long text

struct TextEntry {
  const char* title;
  const char* text;
  uint8_t max_length;
  const char* note;         // Line under the box, or ""
  const char* enter_label;  // What Enter does
  const char* leave_label;  // What ` does
};
void textEntry(TFT_eSPI& tft, const TextEntry& entry);      // The whole page
void textEntryValue(TFT_eSPI& tft, const TextEntry& entry);  // After each key

struct LiveStatus {
  char title[20];
  char now[31];
  char clock[9];
  int8_t progress;  // 0-100, or -1 for no bar
  bool running;
  uint16_t networks;
  uint16_t clients;
  uint16_t probes;
  uint16_t bluetooth;
  char alert[40];
  bool alerting;
  char saving[24];
  char sound[10];
  int battery;
};
// Draws only what changed since `shown`, or everything when `all` is set.
void live(TFT_eSPI& tft, const LiveStatus& status, LiveStatus& shown, bool all);

}  // namespace CardputerUI

#endif
