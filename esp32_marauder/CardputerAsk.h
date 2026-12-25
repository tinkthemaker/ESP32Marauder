#pragma once

#include <stddef.h>
#include <stdint.h>

#include "CardputerMenu.h"

// The parts of the Ask screen that need no Arduino or display code, so the native
// tests can check them. The Pi's side of the messages is hub/PROTOCOL.md.
namespace CardputerAsk {

constexpr uint16_t kMessageMax = 4500;  // Decoded bytes in one message
constexpr uint8_t kLineChars = 38;

// Joins the parts of one message from the Pi. Holds memory only until clear().
class Assembler {
 public:
  enum class Result : uint8_t { Stored, Complete, OutOfOrder, Invalid, NoMemory };
  Assembler() = default;
  Assembler(const Assembler&) = delete;
  Assembler& operator=(const Assembler&) = delete;
  ~Assembler() { clear(); }

  Result add(const char* number, const char* part, const char* parts, const char* base64);
  char* message() { return buffer_; }  // After Complete, and ends in a zero
  void clear();

 private:
  bool decode(const char* base64);
  char* buffer_ = nullptr;
  uint16_t length_ = 0;
  uint32_t number_ = 0;
  uint32_t next_ = 0;
  uint32_t parts_ = 0;
  uint32_t bits_ = 0;
  uint8_t bit_count_ = 0;
  bool padded_ = false;
};

// Copies one line of word-wrapped text to `out` (kLineChars + 1 bytes, or null)
// and returns how many lines there are.
uint16_t wrapLine(const char* text, uint16_t line, char* out);

// Menu entries that fit a question, best first. Never an attack, and never
// anything that erases, updates or restarts.
uint8_t matchTools(const char* question, const CardputerMenu::Item* found[], uint8_t limit);
// The Monitor entry for a menu id from the Pi, or null
const CardputerMenu::Item* monitorItem(const char* id);

enum class Level : uint8_t { Found, FixFirst, FixSoon, Check, Ok };
Level levelFromName(const char* name);
const char* levelLabel(Level level);

// One Up/Down position that first turns the pages of a text, then moves over the
// choices below it.
struct Reader {
  uint8_t pages = 1;
  uint8_t choices = 0;
  uint8_t position = 0;
  uint8_t page() const { return position < pages ? position : pages - 1; }
  uint8_t choice() const { return position < pages ? 0 : position - pages + 1; }
  bool onLastPage() const { return position + 1 >= pages; }
  bool move(bool down);
};

// An approval can only be given once all of it has been on the screen for a
// moment, so a key pressed for the page before can't allow anything.
constexpr uint32_t kApprovalDelayMs = 700;
bool mayAllow(const Reader& reader, uint32_t shown_at, uint32_t now);

}  // namespace CardputerAsk
