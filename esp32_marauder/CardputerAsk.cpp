#include "CardputerAsk.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

namespace CardputerAsk {

using CardputerMenu::Action;
using CardputerMenu::Item;
using CardputerMenu::Section;

namespace {

bool number(const char* text, uint32_t& value) {
  value = 0;
  if (!text || !*text || strlen(text) > 5) return false;
  for (; *text; ++text) {
    if (*text < '0' || *text > '9') return false;
    value = value * 10 + (*text - '0');
  }
  return true;
}

int8_t sixBits(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

}  // namespace

void Assembler::clear() {
  free(buffer_);
  buffer_ = nullptr;
  length_ = 0;
  next_ = parts_ = bits_ = 0;
  bit_count_ = 0;
  padded_ = false;
}

bool Assembler::decode(const char* base64) {
  for (; *base64; ++base64) {
    if (*base64 == '=') {
      padded_ = true;
      continue;
    }
    const int8_t value = sixBits(*base64);
    if (value < 0 || padded_) return false;
    bits_ = bits_ << 6 | static_cast<uint8_t>(value);
    bit_count_ += 6;
    if (bit_count_ < 8) continue;
    bit_count_ -= 8;
    if (length_ >= kMessageMax) return false;
    buffer_[length_++] = static_cast<char>(bits_ >> bit_count_ & 0xFF);
  }
  return true;
}

Assembler::Result Assembler::add(const char* number_text, const char* part_text,
                                 const char* parts_text, const char* base64) {
  uint32_t message = 0, part = 0, parts = 0;
  if (!number(number_text, message) || !number(part_text, part) || !number(parts_text, parts) ||
      part >= parts || !base64) {
    clear();
    return Result::Invalid;
  }
  if (part == 0) {
    clear();
    buffer_ = static_cast<char*>(malloc(kMessageMax + 1));
    if (!buffer_) return Result::NoMemory;
    number_ = message;
    parts_ = parts;
  }
  if (!buffer_ || message != number_ || parts != parts_ || part != next_) {
    clear();
    return Result::OutOfOrder;
  }
  if (!decode(base64)) {
    clear();
    return Result::Invalid;
  }
  if (++next_ < parts_) return Result::Stored;
  buffer_[length_] = '\0';
  return Result::Complete;
}

uint16_t wrapLine(const char* text, uint16_t line, char* out) {
  if (out) out[0] = '\0';
  uint16_t count = 0;
  while (*text) {
    // The longest run that fits, cut at its last space when a word would split
    size_t length = 0;
    while (text[length] && text[length] != '\n' && length < kLineChars) ++length;
    size_t next = length;
    if (text[length] == '\n') {
      next = length + 1;
    } else if (text[length] == ' ') {
      while (text[next] == ' ') ++next;
    } else if (text[length]) {
      size_t space = length;
      while (space && text[space - 1] != ' ') --space;
      if (space > 1) {
        next = space;
        length = space - 1;
      }
    }
    while (length && text[length - 1] == ' ') --length;
    if (count == line && out) {
      memcpy(out, text, length);
      out[length] = '\0';
    }
    ++count;
    text += next;
  }
  return count;
}

namespace {

constexpr size_t kWordMax = 16;

// The next word in lower case, or false at the end
bool nextWord(const char*& text, char* word) {
  while (*text && !isalnum(static_cast<unsigned char>(*text))) ++text;
  size_t length = 0;
  for (; isalnum(static_cast<unsigned char>(*text)); ++text)
    if (length < kWordMax - 1) word[length++] = tolower(static_cast<unsigned char>(*text));
  word[length] = '\0';
  return length > 0;
}

// Words a person would type for what the menus call something else
const char* const kMeans[][2] = {
  {"airtag", "trackers"}, {"airtags", "trackers"}, {"follow", "trackers"},
  {"followed", "trackers"}, {"following", "trackers"}, {"stalked", "trackers"},
  {"tag", "trackers"}, {"phone", "phones"}, {"laptop", "laptops"},
  {"camera", "cameras"}, {"wlan", "network"}, {"safe", "weak"},
  {"secure", "weak"}, {"security", "weak"}, {"vulnerable", "weak"},
  {"vulnerability", "weak"}, {"vulnerabilities", "weak"}, {"router", "network"},
  {"location", "position"},
  {"where", "position"}, {"jammed", "deauth"}, {"kicked", "deauth"},
  {"disconnected", "deauth"}, {"walk", "patrol"}, {"watch", "patrol"},
};

const char* const kIgnored[] = {"the", "and", "any", "are", "for", "how", "this", "that", "what",
                                "who", "with", "you", "can", "has", "have", "does", "anything",
                                "something", "there", "from", "show", "wifi", "scan", "one"};

bool ignored(const char* word) {
  if (strlen(word) < 3) return true;
  for (const char* other : kIgnored)
    if (strcmp(word, other) == 0) return true;
  return false;
}

// 2 for the same word, 1 for an ending such as a plural
uint8_t likeness(const char* wanted, const char* text) {
  char word[kWordMax];
  uint8_t best = 0;
  while (nextWord(text, word)) {
    if (strcmp(word, wanted) == 0) return 2;
    const size_t a = strlen(word), b = strlen(wanted), shorter = a < b ? a : b;
    if (shorter >= 4 && a + b - 2 * shorter <= 2 && strncmp(word, wanted, shorter) == 0) best = 1;
  }
  return best;
}

bool offered(const Item& item) {
  switch (item.section) {
    case Section::Home:
    case Section::WifiClear:
    case Section::DeviceUpdate:
    case Section::Restart:
      return false;
    default:
      break;
  }
  if (item.action == Action::Back || CardputerMenu::isAttackSection(item.section)) return false;
  return item.action != Action::Section ||
         (!CardputerMenu::isAttackSection(item.opens) && item.opens != Section::WifiClear &&
          item.opens != Section::Restart && item.opens != Section::DeviceUpdate);
}

uint16_t fit(const Item& item, const char* question) {
  char word[kWordMax];
  uint16_t score = 0, section = 0;
  while (nextWord(question, word)) {
    if (ignored(word)) continue;
    const char* wanted = word;
    for (const auto& pair : kMeans)
      if (strcmp(word, pair[0]) == 0) wanted = pair[1];
    score += 3 * likeness(wanted, item.label) + 2 * likeness(wanted, item.hint);
    section += likeness(wanted, CardputerMenu::sectionTitle(item.section));
  }
  // The section alone isn't enough, but it decides between equals
  return score ? score + section : 0;
}

}  // namespace

uint8_t matchTools(const char* question, const Item* found[], uint8_t limit) {
  uint16_t scores[8] = {};
  if (limit > 8) limit = 8;
  uint8_t count = 0;
  for (uint8_t s = 0; s < CardputerMenu::kSectionCount; ++s) {
    const Section section = static_cast<Section>(s);
    const uint8_t items = CardputerMenu::itemCount(section);
    for (uint8_t i = 0; i < items; ++i) {
      const Item* item = CardputerMenu::itemAt(section, i);
      if (!offered(*item)) continue;
      const uint16_t score = fit(*item, question);
      if (!score) continue;
      uint8_t at = count;
      while (at && scores[at - 1] < score) --at;
      if (at >= limit) continue;
      if (count < limit) ++count;
      for (uint8_t j = count - 1; j > at; --j) {
        scores[j] = scores[j - 1];
        found[j] = found[j - 1];
      }
      scores[at] = score;
      found[at] = item;
    }
  }
  return count;
}

const Item* monitorItem(const char* id) {
  static const char* const profiles[][2] = {{"patrol", "patrol"},
                                            {"wifi_devices", "probe"},
                                            {"bluetooth_devices", "ble"},
                                            {"deauth_alarm", "watchdog"}};
  for (const auto& pair : profiles) {
    if (strcmp(id, pair[0]) != 0) continue;
    for (uint8_t i = 0; i < CardputerMenu::itemCount(Section::Monitor); ++i) {
      const Item* item = CardputerMenu::itemAt(Section::Monitor, i);
      if (strcmp(item->tool, pair[1]) == 0) return item;
    }
  }
  return nullptr;
}

Level levelFromName(const char* name) {
  if (strcmp(name, "fix_first") == 0) return Level::FixFirst;
  if (strcmp(name, "fix_soon") == 0) return Level::FixSoon;
  if (strcmp(name, "check") == 0) return Level::Check;
  if (strcmp(name, "ok") == 0) return Level::Ok;
  return Level::Found;
}

const char* levelLabel(Level level) {
  switch (level) {
    case Level::FixFirst: return "Fix first";
    case Level::FixSoon: return "Fix soon";
    case Level::Check: return "Check";
    case Level::Ok: return "OK";
    default: return "Found";
  }
}

bool Reader::move(bool down) {
  const uint8_t last = pages - 1 + (choices ? choices - 1 : 0);
  if (down ? position >= last : position == 0) return false;
  position += down ? 1 : -1;
  return true;
}

bool mayAllow(const Reader& reader, uint32_t shown_at, uint32_t now) {
  return reader.onLastPage() && now - shown_at >= kApprovalDelayMs;
}

}  // namespace CardputerAsk
