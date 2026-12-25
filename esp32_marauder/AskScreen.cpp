#include "AskScreen.h"

#ifdef MARAUDER_CARDPUTER

#include <ArduinoJson.h>

#include "MenuFunctions.h"
#include "NeuralCore.h"
#include "SPIFFS.h"
#ifdef HAS_SD
  #include "SD.h"
#endif

using CardputerAsk::Assembler;
using CardputerAsk::wrapLine;
using CardputerMenu::Item;
using CardputerMenu::Key;
using CardputerUI::Chip;
using CardputerUI::Tone;

extern Display display_obj;
extern MenuFunctions menu_function_obj;
extern Keyboard_Class marauder_keyboard;

AskScreen ask_obj;

namespace {

constexpr const char* kSavedQuestion = "/neural_question.txt";
constexpr const char* kReportFile = "/neural_report.txt";

constexpr uint8_t kQuestionMax = 200;
constexpr uint32_t kHelloMs = 3000;         // How long the Pi gets to answer
constexpr uint32_t kBusyHelloMs = 60000;    // Longer in a job: a scan start blocks the cable
constexpr uint32_t kHeartbeatMs = 30000;
constexpr uint32_t kCancelMs = 5000;
constexpr uint32_t kApprovalMs = 125000;    // The Pi gives up after 120 s

constexpr uint8_t kAnswerLines = 6;
constexpr uint8_t kApproveLines = 8;
constexpr uint8_t kFindingLines = 6;
constexpr uint8_t kMessageLines = 8;
constexpr int16_t kLineHeight = 11;

struct Span {
  const char* label;
  uint16_t hours;
};
constexpr Span kSpans[] = {{"4 hours", 4},   {"8 hours", 8},    {"1 day", 24},    {"3 days", 72},
                           {"1 week", 168}, {"30 days", 720}, {"90 days", 2160}};
constexpr uint8_t kDefaultSpan = 2;
constexpr const char* kChecks[][2] = {
    {"services", "Everything"}, {"ports", "Up to open ports"}, {"devices", "Devices only"}};
constexpr const char* kFormLabels[] = {"Who said yes", "How they said it", "Lasts", "Checks",
                                       "Leave alone",  "Only this range",  "Allow these checks"};

uint8_t pagesFor(uint16_t lines, uint8_t per_page) {
  return lines ? (lines + per_page - 1) / per_page : 1;
}

// The first of `visible` rows, with the selected one in view
uint8_t topRow(uint8_t selected, uint8_t count, uint8_t visible) {
  if (count <= visible || selected < visible / 2) return 0;
  const uint8_t top = selected - visible / 2;
  return top < count - visible ? top : count - visible;
}

String jsonText(const char* name, const String& value) {
  return String(",\"") + name + "\":\"" + NeuralCore::escapeJson(value) + "\"";
}

}  // namespace

// --- Opening and closing --------------------------------------------------

void AskScreen::RunSetup() { this->loadQuestion(); }

void AskScreen::open() {
  if (open_) return;
  open_ = true;
  from_menu_ = false;
  held_ = marauder_keyboard.keyList();  // The key that opened this isn't typed
  if (!unseen_) {
    list_focus_ = false;
    page_ = busy_ ? Page::Working : Page::Ask;
  }
  unseen_ = false;
  this->hello(millis());
  this->show(page_);
}

void AskScreen::openNetworkCheck() {
  open_ = true;
  held_ = marauder_keyboard.keyList();
  if (busy_ || unseen_) {
    if (!unseen_) page_ = Page::Working;
  } else {
    from_menu_ = true;
    page_ = Page::Network;
    selected_ = 0;
  }
  unseen_ = false;
  this->hello(millis());
  this->show(page_);
}

void AskScreen::close() {
  open_ = false;
  if (page_ == Page::Answer) question_ = "";  // It was answered, so the next one starts empty
  menu_function_obj.repaint();
}

const char* AskScreen::notice() const {
  if (open_) return nullptr;
  if (unseen_) {
    static char text[32];
    if (page_ != Page::Approve && page_ != Page::Answer) return "The Pi has news";
    snprintf(text, sizeof(text), page_ == Page::Approve ? "%s needs your OK" : "%s answered", ai_);
    return text;
  }
  return busy_ ? "The Pi is working" : nullptr;
}

void AskScreen::main(uint32_t now) {
  if (hello_waiting_ && now - hello_at_ > (busy_ ? kBusyHelloMs : kHelloMs)) {
    hello_waiting_ = false;
    link_ = Link::Down;
    if (busy_) this->endJob("The Pi stopped answering. Check its cable and power, then ask again.");
    else if (open_ && (page_ == Page::Ask || page_ == Page::Network)) this->draw();
  }
  if (busy_ && !hello_waiting_ && now - heard_at_ > kHeartbeatMs) this->hello(now);
  if (cancel_at_ && now - cancel_at_ > kCancelMs) this->endJob(nullptr);
  if (page_ == Page::Approve && now - approval_at_ > kApprovalMs) {
    approval_id_ = 0;
    this->endJob("That request ran out of time, so nothing was done.");
  }
}

// --- Messages to the Pi ---------------------------------------------------

void AskScreen::sendOp(const char* op, const String& fields) {
  String line = "@MARAUDER:{\"protocol\":1,\"event\":\"hub\",\"op\":\"";
  line += op;
  line += "\"";
  if (key_[0]) line += jsonText("k", key_);
  line += fields;
  line += "}";
  Serial.println(line);
}

void AskScreen::hello(uint32_t now) {
  if (link_ != Link::Up) link_ = Link::Unknown;
  // What the Pi said about the network earlier may be old, so ask before offering a check
  if (page_ == Page::Network) link_ = Link::Unknown;
  hello_at_ = now;
  hello_waiting_ = true;
  hello_after_job_ = busy_;
  this->sendOp("hello");
}

void AskScreen::ask() {
  question_.trim();
  if (question_.length() == 0 || link_ == Link::Unknown) return;
  if (link_ == Link::Down) {
    this->saveQuestion();
    return;
  }
  this->sendOp("ask", jsonText("text", question_) + jsonText("screen", "ask"));
  if (SPIFFS.exists(kSavedQuestion)) SPIFFS.remove(kSavedQuestion);
  asked_ = true;
  job_page_ = Page::Ask;
  this->startWorking(question_);
}

void AskScreen::check(const char* profile, const char* label) {
  this->sendOp("check", jsonText("profile", profile));
  job_page_ = Page::Network;
  this->startWorking(label);
}

void AskScreen::allow(bool mine) {
  String fields = jsonText("network", network_) + ",\"mine\":" + (mine ? "true" : "false");
  if (!mine) {
    fields += jsonText("by", by_) + jsonText("how", how_) + ",\"hours\":" + String((unsigned)kSpans[hours_].hours);
    fields += jsonText("checks", kChecks[checks_][0]);
    if (allowed_range_.length()) fields += jsonText("range", allowed_range_);
    fields += ",\"skip\":[";
    String address;
    bool first = true;
    for (unsigned int i = 0; i <= skip_.length(); ++i) {
      const char c = i < skip_.length() ? skip_[i] : ' ';
      if (c != ' ' && c != ',') {
        address += c;
        continue;
      }
      if (address.length() == 0) continue;
      if (!first) fields += ",";
      fields += "\"" + NeuralCore::escapeJson(address) + "\"";
      first = false;
      address = "";
    }
    fields += "]";
  }
  saving_ = true;
  this->sendOp("allow", fields);
}

void AskScreen::requestFinding(uint8_t index) {
  finding_ = index;
  finding_text_ = "";
  saved_[0] = '\0';
  reader_ = {};
  this->sendOp("item", String(",\"n\":") + String((unsigned)index));
  this->show(Page::Finding);
}

void AskScreen::startWorking(const String& about) {
  busy_ = true;
  hello_after_job_ = false;
  heard_at_ = millis();
  cancel_at_ = 0;
  about_ = about;
  step_count_ = 0;
  this->addStep("Sent to the Pi");
  this->show(Page::Working);
}

void AskScreen::addStep(const char* text) {
  if (step_count_ && strncmp(steps_[step_count_ - 1], text, sizeof(steps_[0]) - 1) == 0) return;
  if (step_count_ == kSteps) {
    memmove(steps_[0], steps_[1], sizeof(steps_[0]) * (kSteps - 1));
    --step_count_;
  }
  strlcpy(steps_[step_count_++], text, sizeof(steps_[0]));
}

// The job is over without a result to show
void AskScreen::endJob(const char* problem) {
  busy_ = false;
  cancel_at_ = 0;
  if (problem) {
    this->showMessage("Ask", problem, job_page_);
  } else if (page_ == Page::Working || page_ == Page::Approve) {
    if (open_) this->show(job_page_);
    else page_ = job_page_;
    unseen_ = false;
  }
}

// --- Messages from the Pi -------------------------------------------------

const char* AskScreen::receive(const char* number, const char* part, const char* parts,
                               const char* base64) {
  switch (assembler_.add(number, part, parts, base64)) {
    case Assembler::Result::Stored:
      return nullptr;
    case Assembler::Result::OutOfOrder:
      return "OUT_OF_ORDER";
    case Assembler::Result::Invalid:
      return "INVALID_ARG";
    case Assembler::Result::NoMemory:
      return "NO_MEMORY";
    case Assembler::Result::Complete:
      break;
  }
  this->handleMessage(assembler_.message());
  assembler_.clear();
  return nullptr;
}

void AskScreen::arrive(Page page) {
  if (open_) {
    this->show(page);
    return;
  }
  page_ = page;
  unseen_ = true;
  neural_obj.playBeep();
}

void AskScreen::showMessage(const char* title, const String& text, Page back) {
  strlcpy(title_, title, sizeof(title_));
  text_ = text;
  reader_ = {};
  reader_.pages = pagesFor(wrapLine(text_.c_str(), 0, nullptr), kMessageLines);
  back_ = back;
  this->arrive(Page::Message);
}

void AskScreen::handleMessage(char* json) {
  DynamicJsonDocument doc(3072);  // Strings stay in the message itself
  if (deserializeJson(doc, json)) return;
  const char* type = doc["t"] | "";
  link_ = Link::Up;
  heard_at_ = millis();

  if (strcmp(type, "state") == 0) {
    const char* key = doc["k"] | "";
    const bool restarted = key_[0] && strcmp(key_, key) != 0;
    strlcpy(key_, key, sizeof(key_));
    strlcpy(ai_, doc["ai"] | "Claude", sizeof(ai_));
    strlcpy(network_, doc["network"] | "", sizeof(network_));
    strlcpy(range_, doc["range"] | "", sizeof(range_));
    strlcpy(permission_, doc["permission"] | "", sizeof(permission_));
    strlcpy(ends_, doc["ends"] | "", sizeof(ends_));
    strlcpy(date_, doc["date"] | "", sizeof(date_));
    waiting_ = doc["waiting"] | 0;
    hello_waiting_ = false;
    if (restarted) asked_ = false;
    if (busy_ && restarted) {
      this->endJob("The Pi restarted, so that job was lost. Ask again.");
    } else if (busy_ && hello_after_job_ && !(doc["busy"] | false)) {
      this->endJob(nullptr);
    } else if (open_) {
      if (saving_ && (page_ == Page::Form || page_ == Page::Erase)) {
        selected_ = 0;
        this->show(Page::Network);
      } else if (page_ == Page::Network || page_ == Page::Ask) {
        this->draw();
      }
    }
    saving_ = false;
  } else if (strcmp(type, "step") == 0) {
    if (!busy_) return;
    this->addStep(doc["text"] | "");
    if (page_ == Page::Approve) page_ = Page::Working;
    if (open_ && page_ == Page::Working) this->draw();
  } else if (strcmp(type, "approve") == 0) {
    approval_id_ = doc["id"] | 0;
    if (!approval_id_) return;
    approval_at_ = millis();
    approval_ = doc["title"] | "";
    for (JsonVariant line : doc["lines"].as<JsonArray>()) {
      approval_ += "\n";
      approval_ += line | "";
    }
    approval_why_ = String(ai_) + " says: " + (doc["why"] | "");
    const uint16_t lines = wrapLine(approval_.c_str(), 0, nullptr) + 1 +
                           wrapLine(approval_why_.c_str(), 0, nullptr);
    reader_ = {};
    reader_.pages = pagesFor(lines, kApproveLines);
    this->arrive(Page::Approve);
  } else if (strcmp(type, "expired") == 0) {
    if (page_ != Page::Approve || approval_id_ != (doc["id"] | 0)) return;
    approval_id_ = 0;
    this->addStep("No answer in time, so not done");
    page_ = Page::Working;
    unseen_ = false;
    if (open_) this->draw();
  } else if (strcmp(type, "answer") == 0) {
    text_ = doc["text"] | "";
    const char* menu = doc["menu"] | "";
    answer_tool_ = CardputerAsk::monitorItem(menu);
    answer_page_ = Page::Ask;
    answer_label_[0] = '\0';
    if (answer_tool_) {
      snprintf(answer_label_, sizeof(answer_label_), "Start %s", answer_tool_->label);
    } else if (strcmp(menu, "alerts") == 0) {
      answer_page_ = Page::Alerts;
      strlcpy(answer_label_, "Open alert history", sizeof(answer_label_));
    } else if (strcmp(menu, "my_network") == 0) {
      answer_page_ = Page::Network;
      strlcpy(answer_label_, "Check my network", sizeof(answer_label_));
    }
    reader_ = {};
    reader_.choices = answer_label_[0] ? 2 : 1;
    reader_.pages = pagesFor(wrapLine(text_.c_str(), 0, nullptr), kAnswerLines);
    this->arrive(Page::Answer);
  } else if (strcmp(type, "report") == 0) {
    finding_count_ = 0;
    for (JsonVariant item : doc["items"].as<JsonArray>()) {
      if (finding_count_ == kFindings) break;
      Finding& finding = findings_[finding_count_++];
      finding.level = CardputerAsk::levelFromName(item["level"] | "");
      strlcpy(finding.title, item["title"] | "", sizeof(finding.title));
      strlcpy(finding.ip, item["ip"] | "", sizeof(finding.ip));
      finding.port = item["port"] | 0;
    }
    const int devices = doc["devices"] | 0;
    snprintf(report_head_, sizeof(report_head_), "%d device%s on %s", devices, devices == 1 ? "" : "s",
             doc["network"] | "");
    report_note_ = doc["note"] | "";
    if (doc["waiting"] | false) report_note_ += String(" ") + ai_ + " can explain it once the Pi is online.";
    selected_ = 0;
    this->arrive(Page::Report);
  } else if (strcmp(type, "item") == 0) {
    if (page_ != Page::Finding || (doc["n"] | -1) != finding_) return;
    finding_text_ = doc["text"] | "";
    reader_ = {};
    reader_.pages = pagesFor(wrapLine(finding_text_.c_str(), 0, nullptr), kFindingLines);
    if (open_) this->draw();
  } else if (strcmp(type, "error") == 0) {
    saving_ = false;
    if (cancel_at_ || (!open_ && !busy_)) return;  // After X, only the end of the job matters
    const Page back = page_ == Page::Working || page_ == Page::Approve ? job_page_
                      : page_ == Page::Message                         ? back_
                      : page_ == Page::Finding                         ? Page::Report
                                                                       : page_;
    this->showMessage("Not done", doc["text"] | "", back);
  } else if (strcmp(type, "idle") == 0) {
    this->endJob(nullptr);
  }
}

// --- Drawing --------------------------------------------------------------

void AskScreen::show(Page page) {
  page_ = page;
  this->draw();
}

void AskScreen::header(const char* title) {
  CardputerUI::page(display_obj.tft, title, menu_function_obj.batteryPercent());
}

void AskScreen::draw() {
  if (!open_) return;
  shown_at_ = millis();
  auto& tft = display_obj.tft;
  switch (page_) {
    case Page::Ask: this->drawAsk(); break;
    case Page::Working: this->drawWorking(); break;
    case Page::Approve: this->drawApprove(); break;
    case Page::Answer: this->drawAnswer(); break;
    case Page::Network: this->drawNetwork(); break;
    case Page::Form: this->drawForm(); break;
    case Page::Erase: this->drawErase(); break;
    case Page::Report: this->drawReport(); break;
    case Page::Finding: this->drawFinding(); break;
    case Page::Alerts: this->drawAlerts(); break;
    case Page::Field: {
      const CardputerUI::TextEntry entry = {
          kFormLabels[field_], field_value_.c_str(), static_cast<uint8_t>(field_ < 2 ? 48 : field_ == 4 ? 96 : 18),
          field_ == 4 ? "Addresses, with a space between them" : field_ == 5 ? "Like 192.168.1.0/28" : "",
          "OK", "Cancel"};
      CardputerUI::textEntry(tft, entry);
      break;
    }
    case Page::Message: {
      static const Chip chips[] = {{"Enter", "OK"}, {CP_UP CP_DOWN, "Read"}};
      this->header(title_);
      this->drawLines(text_, 24, kMessageLines, reader_.page(), Tone::Normal);
      CardputerUI::footer(tft, chips, reader_.pages > 1 ? 2 : 1);
      break;
    }
  }
}

void AskScreen::drawLines(const String& text, int16_t y, uint8_t lines, uint8_t page, Tone tone) {
  char line[CardputerAsk::kLineChars + 1];
  const uint16_t count = wrapLine(text.c_str(), 0, nullptr);
  for (uint16_t i = 0; i < lines && page * lines + i < count; ++i) {
    wrapLine(text.c_str(), page * lines + i, line);
    CardputerUI::textLine(display_obj.tft, y + kLineHeight * i, line, tone);
  }
}

void AskScreen::drawRow(uint8_t row, uint8_t index, const char* label, const char* note,
                        uint16_t note_color) {
  CardputerUI::Row item = {};
  item.label = label;
  item.note = note;
  item.number = index < 9 ? index + 1 : 0;
  item.color = CardputerUI::kAmber;
  item.selected = index == selected_;
  item.note_color = note_color;
  CardputerUI::listRow(display_obj.tft, row, item);
}

void AskScreen::updateChoices() {
  choice_count_ = 0;
  const auto add = [this](Choice kind, const Item* tool = nullptr) {
    if (choice_count_ == kChoices) return;
    choices_[choice_count_] = kind;
    tools_[choice_count_++] = tool;
  };
  const bool linked = link_ != Link::Down;
  const Item* found[kChoices];
  if (question_.length() == 0) {
    if (linked) add(Choice::Network);
    add(Choice::Alerts);
    add(Choice::Tool, CardputerAsk::monitorItem("patrol"));
    if (linked && asked_) add(Choice::NewTopic);
  } else {
    uint8_t order[1];
    if (!linked && this->alertOrder(order, 1)) add(Choice::Alerts);
    const uint8_t count = CardputerAsk::matchTools(question_.c_str(), found, linked ? 3 : 2);
    for (uint8_t i = 0; i < count; ++i) add(Choice::Tool, found[i]);
    if (!linked) add(Choice::Save);
  }
  if (selected_ >= choice_count_) selected_ = 0;
}

void AskScreen::drawAskChoices() {
  this->updateChoices();
  auto& tft = display_obj.tft;
  CardputerUI::textLine(tft, 46,
                        link_ == Link::Unknown ? "Looking for the Pi..."
                        : link_ == Link::Down  ? "No link to the Pi. On this device:"
                        : !choice_count_       ? "Press Enter to ask."
                        : question_.length()   ? "Or go straight to:"
                                               : "Type a question, or go straight to:",
                        Tone::Dim);
  tft.fillRect(0, 60, 240, 56, TFT_BLACK);
  const uint8_t selected = selected_;
  if (!list_focus_) selected_ = 0xFF;  // Nothing is picked while typing
  for (uint8_t i = 0; i < choice_count_; ++i) {
    char note[24] = "";
    const char* label = "";
    switch (choices_[i]) {
      case Choice::Tool:
        label = tools_[i]->label;
        strlcpy(note, CardputerMenu::sectionTitle(tools_[i]->section), sizeof(note));
        break;
      case Choice::Network: label = "Check my network"; break;
      case Choice::Save: label = "Save question for later"; break;
      case Choice::NewTopic: label = "Start a new topic"; break;
      case Choice::Alerts: {
        uint8_t order[NM_ALERT_DEVICES_MAX];
        label = "Alert history";
        snprintf(note, sizeof(note), "%u seen", (unsigned)this->alertOrder(order, sizeof(order)));
        break;
      }
    }
    this->drawRow(3 + i, i, label, note);
  }
  selected_ = selected;
}

void AskScreen::drawAsk() {
  static const Chip typing_chips[] = {{"Enter", "Ask"}, {"Tab", "Pick"}, {"Del", "Erase"}, {"`", "Leave"}};
  static const Chip offline_chips[] = {{"Enter", "Save"}, {"Tab", "Pick"}, {"Del", "Erase"}, {"`", "Leave"}};
  static const Chip list_chips[] = {{"Enter", "Open"}, {CP_UP CP_DOWN, "Move"}, {"Del", "Back to text"}};
  auto& tft = display_obj.tft;
  this->header("Ask");
  CardputerUI::inputBox(tft, question_.c_str(), !list_focus_);
  this->drawAskChoices();
  if (list_focus_) CardputerUI::footer(tft, list_chips, 3);
  else CardputerUI::footer(tft, link_ == Link::Down ? offline_chips : typing_chips, 4);
}

void AskScreen::drawWorking() {
  static const Chip chips[] = {{"X", "Cancel"}, {"Del", "Leave it running"}};
  auto& tft = display_obj.tft;
  this->header("Working");
  CardputerUI::textLine(tft, 21, about_.c_str(), Tone::Dim);
  for (uint8_t i = 0; i < step_count_; ++i)
    CardputerUI::stepLine(tft, i, steps_[i], i + 1 < step_count_);
  CardputerUI::footer(tft, chips, 2);
}

void AskScreen::drawApprove() {
  static const Chip more_chips[] = {{"Enter", "Read on"}, {"Del", "No"}};
  static const Chip chips[] = {{"Enter", "Allow"}, {"Del", "No"}, {CP_UP CP_DOWN, "Read"}};
  auto& tft = display_obj.tft;
  this->header("Allow this?");
  if (reader_.pages > 1) CardputerUI::headerPosition(tft, reader_.page() + 1, reader_.pages);
  CardputerUI::textLine(tft, 19, (String(ai_) + " wants to:").c_str(), Tone::Dim);
  const uint16_t facts = wrapLine(approval_.c_str(), 0, nullptr);
  const uint16_t total = facts + 1 + wrapLine(approval_why_.c_str(), 0, nullptr);
  char line[CardputerAsk::kLineChars + 1];
  for (uint8_t i = 0; i < kApproveLines; ++i) {
    const uint16_t index = reader_.page() * kApproveLines + i;
    if (index >= total || index == facts) continue;
    if (index < facts) wrapLine(approval_.c_str(), index, line);
    else wrapLine(approval_why_.c_str(), index - facts - 1, line);
    CardputerUI::textLine(tft, 32 + kLineHeight * i, line,
                          index == 0 ? Tone::Strong : index < facts ? Tone::Normal : Tone::Dim);
  }
  if (reader_.onLastPage()) CardputerUI::footer(tft, chips, reader_.pages > 1 ? 3 : 2);
  else CardputerUI::footer(tft, more_chips, 2);
}

void AskScreen::drawAnswer() {
  static const Chip chips[] = {{"Enter", "Do it"}, {CP_UP CP_DOWN, "Move"}, {"Del", "Back"}};
  static const Chip read_chips[] = {{CP_DOWN, "Read on"}, {"Del", "Back"}};
  auto& tft = display_obj.tft;
  this->header("Answer");
  CardputerUI::headerPosition(tft, reader_.page() + 1, reader_.pages);
  this->drawLines(text_, 21, kAnswerLines, reader_.page(), Tone::Normal);
  selected_ = reader_.onLastPage() ? reader_.choice() : 0xFF;
  uint8_t index = 0;
  if (answer_label_[0]) this->drawRow(5, index++, answer_label_, "");
  this->drawRow(5 + index, index, "Ask something else", "");
  if (reader_.onLastPage()) CardputerUI::footer(tft, chips, 3);
  else CardputerUI::footer(tft, read_chips, 2);
}

uint8_t AskScreen::networkRows(NetworkRow rows[]) const {
  uint8_t count = 0;
  if (link_ != Link::Up || !network_[0]) return 0;
  if (!permission_[0]) {
    rows[count++] = NetworkRow::Mine;
    rows[count++] = NetworkRow::Visit;
    return count;
  }
  rows[count++] = NetworkRow::Devices;
  rows[count++] = NetworkRow::Ports;
  rows[count++] = NetworkRow::Services;
  if (waiting_) rows[count++] = NetworkRow::Finish;
  rows[count++] = NetworkRow::Forget;
  rows[count++] = NetworkRow::Erase;
  return count;
}

void AskScreen::drawNetwork() {
  static const Chip chips[] = {{"Enter", "Choose"}, {CP_UP CP_DOWN, "Move"}, {"Del", "Back"}};
  static const Chip retry_chips[] = {{"Enter", "Look again"}, {"Del", "Back"}};
  static const char* const labels[] = {"It's mine", "Someone else's, with permission",
                                       "Find devices", "Find open ports", "Check services too",
                                       "Explain earlier checks", "Stop allowing checks",
                                       "Erase its results"};
  auto& tft = display_obj.tft;
  NetworkRow rows[kNetworkRows];
  const uint8_t count = this->networkRows(rows);
  this->header("Check my network");
  if (!count) {
    this->drawLines(link_ == Link::Unknown ? "Looking for the Pi..."
                    : link_ == Link::Down
                        ? "No link to the Pi. The checks run there, so plug it in with the USB cable first."
                        : "The Pi isn't on a Wi-Fi network yet. Join it to the network you want to check.",
                    24, 4, 0, Tone::Normal);
    CardputerUI::footer(tft, retry_chips, 2);
    return;
  }
  if (selected_ >= count) selected_ = 0;
  char line[48];
  // Quoted, because the name is a stranger's words. A long one only fits without the label
  snprintf(line, sizeof(line), strlen(network_) > 27 ? "\"%s\"" : "Network: \"%s\"", network_);
  CardputerUI::textLine(tft, 20, line, Tone::Strong);
  if (!permission_[0]) {
    this->drawLines("Looks for devices and open services on this network only. No logins and no attacks. "
                    "Other devices may notice.", 33, 3, 0, Tone::Dim);
    CardputerUI::textLine(tft, 74, "Whose network is it?", Tone::Strong);
    for (uint8_t i = 0; i < count; ++i)
      this->drawRow(5 + i, i, labels[static_cast<uint8_t>(rows[i])], "");
  } else {
    if (strcmp(permission_, "mine") == 0) snprintf(line, sizeof(line), "Yours, %s", range_);
    else snprintf(line, sizeof(line), "Allowed until %s", ends_);
    CardputerUI::textLine(tft, 32, line, Tone::Dim);
    const uint8_t top = topRow(selected_, count, 5);
    for (uint8_t i = top; i < count && i < top + 5; ++i)
      this->drawRow(2 + i - top, i, labels[static_cast<uint8_t>(rows[i])], "");
    CardputerUI::headerPosition(tft, selected_ + 1, count);
  }
  CardputerUI::footer(tft, chips, 3);
}

String* AskScreen::fieldText(uint8_t row) {
  switch (row) {
    case 0: return &by_;
    case 1: return &how_;
    case 4: return &skip_;
    case 5: return &allowed_range_;
    default: return nullptr;
  }
}

void AskScreen::drawForm() {
  static const Chip chips[] = {{"Enter", "Change"}, {CP_UP CP_DOWN, "Move"}, {"Del", "Back"}};
  auto& tft = display_obj.tft;
  this->header("With permission");
  const uint8_t top = topRow(selected_, kFormRows, 6);
  for (uint8_t i = top; i < kFormRows && i < top + 6; ++i) {
    char note[19] = "";
    const String* text = this->fieldText(i);
    if (text && text->length()) {
      if (snprintf(note, sizeof(note), "%s", text->c_str()) >= static_cast<int>(sizeof(note)))
        strcpy(note + sizeof(note) - 4, "...");
    } else if (text) {
      strlcpy(note, i < 2 ? "needed" : i == 4 ? "nothing" : "all of it", sizeof(note));
    } else if (i == 2) {
      strlcpy(note, kSpans[hours_].label, sizeof(note));
    } else if (i == 3) {
      strlcpy(note, kChecks[checks_][1], sizeof(note));
    }
    this->drawRow(i - top, i, kFormLabels[i], note);
  }
  CardputerUI::headerPosition(tft, selected_ + 1, kFormRows);
  // The Pi has no clock battery, and the end date depends on its clock
  char line[40];
  snprintf(line, sizeof(line), "The Pi's clock: %s", date_);
  CardputerUI::listHint(tft, line, false);
  CardputerUI::footer(tft, chips, 3);
}

void AskScreen::drawErase() {
  static const Chip chips[] = {{"Enter", "Choose"}, {CP_UP CP_DOWN, "Move"}, {"Del", "Back"}};
  this->header("Erase results?");
  this->drawLines(String("Deletes the permission, checks and reports for ") + network_ +
                      " from the Pi. It can't be undone.",
                  24, 4, 0, Tone::Normal);
  this->drawRow(5, 0, "Keep them", "");
  this->drawRow(6, 1, "Erase", "");
  CardputerUI::footer(display_obj.tft, chips, 3);
}

void AskScreen::drawReport() {
  static const Chip chips[] = {{"Enter", "Explain"}, {CP_UP CP_DOWN, "Move"}, {"Del", "Back"}};
  static const uint16_t colors[] = {0, 0xFB2C, 0xFEA0, 0, 0x07E0};
  auto& tft = display_obj.tft;
  this->header("Results");
  // The note says what the check missed, so all of it stays on the screen
  uint16_t lines = wrapLine(report_note_.c_str(), 0, nullptr);
  if (lines > 6) lines = 6;
  const uint8_t visible = (102 - 11 * (lines + 1)) / 14;
  if (!finding_count_) {
    CardputerUI::textLine(tft, 24, "Nothing answered.", Tone::Strong);
  } else {
    const uint8_t top = topRow(selected_, finding_count_, visible);
    for (uint8_t i = top; i < finding_count_ && i < top + visible; ++i) {
      const Finding& finding = findings_[i];
      const bool ranked = finding.level != CardputerAsk::Level::Found;
      this->drawRow(i - top, i, finding.title, ranked ? CardputerAsk::levelLabel(finding.level) : finding.ip,
                    colors[static_cast<uint8_t>(finding.level)]);
    }
    CardputerUI::headerPosition(tft, selected_ + 1, finding_count_);
  }
  const int16_t y = 119 - 11 * (lines + 1);
  CardputerUI::textLine(tft, y, report_head_, Tone::Strong);
  this->drawLines(report_note_, y + 11, lines, 0, Tone::Dim);
  CardputerUI::footer(tft, finding_count_ ? chips : chips + 2, finding_count_ ? 3 : 1);
}

void AskScreen::drawFinding() {
  static const Chip chips[] = {{"Enter", "Next"}, {"S", "Save to SD"}, {"Del", "Back"}};
  auto& tft = display_obj.tft;
  const Finding& finding = findings_[finding_];
  this->header(CardputerAsk::levelLabel(finding.level));
  CardputerUI::headerPosition(tft, finding_ + 1, finding_count_);
  CardputerUI::textLine(tft, 20, finding.title, Tone::Strong);
  char line[40];
  if (finding.port) snprintf(line, sizeof(line), "%s, port %u", finding.ip, (unsigned)finding.port);
  else strlcpy(line, finding.ip, sizeof(line));
  CardputerUI::textLine(tft, 31, line, Tone::Dim);
  if (finding_text_.length()) this->drawLines(finding_text_, 45, kFindingLines, reader_.page(), Tone::Normal);
  else CardputerUI::textLine(tft, 45, "Loading...", Tone::Dim);
  if (saved_[0]) CardputerUI::textLine(tft, 111, saved_, Tone::Good);
  else if (!reader_.onLastPage()) CardputerUI::textLine(tft, 111, CP_DOWN " More", Tone::Dim);
  CardputerUI::footer(tft, chips, 3);
}

// Alert history slots, last seen first
uint8_t AskScreen::alertOrder(uint8_t order[], uint8_t limit) const {
  const uint32_t now = millis();
  uint8_t count = 0;
  for (uint8_t slot = 0; slot < NM_ALERT_DEVICES_MAX; ++slot) {
    const NeuralAlertDevice* device = neural_obj.alertDevice(slot);
    if (!device) continue;
    uint8_t at = count;
    while (at && now - neural_obj.alertDevice(order[at - 1])->last_seen_ms > now - device->last_seen_ms) --at;
    if (at >= limit) continue;
    if (count < limit) ++count;
    for (uint8_t i = count - 1; i > at; --i) order[i] = order[i - 1];
    order[at] = slot;
  }
  return count;
}

void AskScreen::drawAlerts() {
  static const Chip chips[] = {{CP_UP CP_DOWN, "Move"}, {"Del", "Back"}};
  auto& tft = display_obj.tft;
  uint8_t order[NM_ALERT_DEVICES_MAX];
  const uint8_t count = this->alertOrder(order, sizeof(order));
  this->header("Alert history");
  if (!count) {
    this->drawLines("No alerts since power-on. Patrol listens for trackers, Flippers and Wi-Fi attacks.", 24, 3,
                    0, Tone::Normal);
    CardputerUI::footer(tft, chips + 1, 1);
    return;
  }
  if (selected_ >= count) selected_ = count - 1;
  const uint8_t top = topRow(selected_, count, 6);
  for (uint8_t i = top; i < count && i < top + 6; ++i) {
    const NeuralAlertDevice* device = neural_obj.alertDevice(order[i]);
    char note[8];
    snprintf(note, sizeof(note), "%lux", (unsigned long)(device->count > 9999 ? 9999 : device->count));
    this->drawRow(i - top, i, device->key, note);
  }
  CardputerUI::headerPosition(tft, selected_ + 1, count);
  const NeuralAlertDevice* device = neural_obj.alertDevice(order[selected_]);
  const unsigned long ago = (millis() - device->last_seen_ms) / 1000;
  char line[40];
  snprintf(line, sizeof(line), "Last seen %lu %s ago, %d dBm", ago < 120 ? ago : ago / 60,
           ago < 120 ? "s" : "min", (int)device->rssi);
  CardputerUI::listHint(tft, line, false);
  CardputerUI::footer(tft, chips, 2);
}

// --- Keys -----------------------------------------------------------------

bool AskScreen::isFresh(const Point2D_t& key) const {
  for (const Point2D_t& old : held_)
    if (old.x == key.x && old.y == key.y) return false;
  return true;
}

void AskScreen::handleKey(Key key, const std::vector<Point2D_t>& pressed, uint32_t now) {
  const std::vector<Point2D_t> keys = pressed;  // Opening a tool reads the keyboard again
  if (this->typing()) {
    this->typeKeys(keys, now);
  } else {
    if (page_ == Page::Finding)
      for (const Point2D_t& point : keys)
        if (this->isFresh(point) && (marauder_keyboard.getKey(point) | 0x20) == 's') this->saveFinding();
    this->handleListKey(key, now);
  }
  held_ = keys;
}

// Text is read by position, because Enter and Del share codes with '(' and '*'.
void AskScreen::typeKeys(const std::vector<Point2D_t>& keys, uint32_t now) {
  constexpr int kLastColumn = 13, kEraseRow = 0, kTabRow = 1, kEnterRow = 2, kFnRow = 2;
  String& value = page_ == Page::Field ? field_value_ : question_;
  const uint8_t limit = page_ != Page::Field ? kQuestionMax : field_ < 2 ? 48 : field_ == 4 ? 96 : 18;
  bool changed = false;
  bool erasing = false;
  bool fn = false;
  for (const Point2D_t& point : keys) fn |= point.x == 0 && point.y == kFnRow;

  for (const Point2D_t& point : keys) {
    const bool fresh = this->isFresh(point);
    if (point.x == kLastColumn && point.y == kEraseRow) {
      erasing = true;
      if (!fresh && static_cast<int32_t>(now - erase_at_) < 0) continue;
      erase_at_ = now + (fresh ? 450 : 80);
      if (value.length()) {
        value.remove(value.length() - 1);
        changed = true;
      } else if (fresh && page_ == Page::Ask) {
        this->close();
        return;
      }
      continue;
    }
    if (!fresh) continue;
    if (point.x == kLastColumn && point.y == kEnterRow) {
      if (page_ == Page::Field) this->fieldDone(true);
      else this->ask();
      return;
    }
    const char typed = static_cast<char>(marauder_keyboard.getKey(point));
    const bool tab = point.x == 0 && point.y == kTabRow;
    if (page_ == Page::Ask && (tab || (fn && (typed == ';' || typed == '.')))) {
      if (!choice_count_) continue;
      list_focus_ = true;
      selected_ = typed == ';' ? choice_count_ - 1 : 0;
      this->draw();
      return;
    }
    if (tab || fn) continue;
    if (typed == '`') {
      if (page_ == Page::Field) this->fieldDone(false);
      else this->close();
      return;
    }
    if (typed < 32 || typed > 126 || value.length() >= limit) continue;
    value += typed;
    changed = true;
  }
  if (!erasing) erase_at_ = 0;
  if (!changed) return;
  if (page_ == Page::Field) {
    this->draw();
  } else {
    CardputerUI::inputBox(display_obj.tft, question_.c_str(), true);
    this->drawAskChoices();
  }
}

void AskScreen::fieldDone(bool keep) {
  if (keep) {
    field_value_.trim();
    *this->fieldText(field_) = field_value_;
    if (selected_ + 1 < kFormRows) ++selected_;
  }
  this->show(Page::Form);
}

uint8_t AskScreen::listCount() const {
  switch (page_) {
    case Page::Ask: return choice_count_;
    case Page::Form: return kFormRows;
    case Page::Erase: return 2;
    case Page::Report: return finding_count_;
    case Page::Alerts: {
      uint8_t order[NM_ALERT_DEVICES_MAX];
      return this->alertOrder(order, sizeof(order));
    }
    case Page::Network: {
      NetworkRow rows[kNetworkRows];
      return this->networkRows(rows);
    }
    default: return 0;
  }
}

void AskScreen::goBack() {
  switch (page_) {
    case Page::Ask:
      list_focus_ = false;
      this->draw();
      break;
    case Page::Approve:
      this->sendOp("deny", String(",\"id\":") + String((long)approval_id_));
      approval_id_ = 0;
      this->addStep("You said no");
      this->show(Page::Working);
      break;
    case Page::Answer:
      question_ = "";
      list_focus_ = false;
      this->show(Page::Ask);
      break;
    case Page::Message:
      this->show(back_);
      break;
    case Page::Form:
    case Page::Erase:
    case Page::Report:
      selected_ = 0;
      this->show(Page::Network);
      this->hello(millis());
      break;
    case Page::Finding:
      selected_ = finding_;
      this->show(Page::Report);
      break;
    case Page::Network:
    case Page::Alerts:
      if (from_menu_) {
        this->close();
      } else {
        list_focus_ = false;
        this->show(Page::Ask);
      }
      break;
    default:
      this->close();
      break;
  }
}

void AskScreen::handleListKey(Key key, uint32_t now) {
  const int8_t digit = CardputerMenu::digitIndex(key);
  const bool reads = page_ == Page::Approve || page_ == Page::Answer || page_ == Page::Message ||
                     page_ == Page::Finding;
  switch (key) {
    case Key::None:
      return;
    case Key::Mute:
      neural_obj.toggleMute();
      return;
    case Key::Screen:
      neural_obj.blankScreen();
      return;
    case Key::Home:
      this->close();
      return;
    case Key::Back:
    case Key::Left:
      // Left is easy to press while reading, so only Del says no to a request
      if (key == Key::Back || page_ != Page::Approve) this->goBack();
      return;
    case Key::Stop:
      if (!busy_) return;
      this->sendOp("cancel");
      approval_id_ = 0;
      cancel_at_ = now ? now : 1;
      this->addStep("Stopping");
      this->show(Page::Working);
      return;
    case Key::Up:
    case Key::Down:
      if (reads) {
        if (reader_.move(key == Key::Down)) this->draw();
      } else if (const uint8_t count = this->listCount()) {
        selected_ = CardputerMenu::moveInList(selected_, count, key);
        if (page_ == Page::Ask) this->drawAskChoices();
        else this->draw();
      }
      return;
    default:
      break;
  }

  if (digit >= 0) {
    if (page_ == Page::Answer) {
      if (reader_.onLastPage() && digit < reader_.choices) this->choose(digit);
    } else if (digit < this->listCount()) {
      selected_ = digit;
      this->choose(digit);
    }
    return;
  }
  if (key != Key::Open) return;

  switch (page_) {
    case Page::Approve:
      if (!reader_.onLastPage()) {
        reader_.move(true);
        this->draw();
      } else if (approval_id_ && CardputerAsk::mayAllow(reader_, shown_at_, now)) {
        this->sendOp("approve", String(",\"id\":") + String((long)approval_id_));
        approval_id_ = 0;
        this->addStep("You allowed it");
        this->show(Page::Working);
      }
      break;
    case Page::Answer:
      if (reader_.onLastPage()) {
        this->choose(reader_.choice());
      } else {
        reader_.move(true);
        this->draw();
      }
      break;
    case Page::Message:
      if (reader_.onLastPage()) this->goBack();
      else if (reader_.move(true)) this->draw();
      break;
    case Page::Finding:
      if (!reader_.onLastPage()) {
        reader_.move(true);
        this->draw();
      } else if (finding_ + 1 < finding_count_) {
        this->requestFinding(finding_ + 1);
      } else {
        this->goBack();
      }
      break;
    case Page::Network:
      if (this->listCount()) this->choose(selected_);
      else {
        link_ = Link::Unknown;
        this->hello(now);
        this->draw();
      }
      break;
    default:
      if (selected_ < this->listCount()) this->choose(selected_);
      break;
  }
}

void AskScreen::openTool(const Item& item) {
  open_ = false;
  neural_obj.closeLiveView();
  menu_function_obj.openFromAsk(item);
}

void AskScreen::choose(uint8_t index) {
  switch (page_) {
    case Page::Ask:
      switch (choices_[index]) {
        case Choice::Tool:
          this->openTool(*tools_[index]);
          break;
        case Choice::Save:
          this->saveQuestion();
          break;
        case Choice::NewTopic:
          this->sendOp("new");
          asked_ = false;
          list_focus_ = false;
          this->draw();
          break;
        case Choice::Alerts:
        case Choice::Network:
          from_menu_ = false;
          selected_ = 0;
          page_ = choices_[index] == Choice::Alerts ? Page::Alerts : Page::Network;
          if (page_ == Page::Network) this->hello(millis());
          this->draw();
          break;
      }
      break;

    case Page::Answer:
      if (answer_label_[0] && index == 0) {
        if (answer_tool_) {
          page_ = Page::Ask;
          this->openTool(*answer_tool_);
          return;
        }
        from_menu_ = false;
        selected_ = 0;
        page_ = answer_page_;
        if (page_ == Page::Network) this->hello(millis());
        this->draw();
      } else {
        this->goBack();
      }
      break;

    case Page::Network: {
      NetworkRow rows[kNetworkRows];
      if (index >= this->networkRows(rows)) return;
      switch (rows[index]) {
        case NetworkRow::Mine: this->allow(true); break;
        case NetworkRow::Visit:
          // Every visit needs its own answers
          by_ = how_ = skip_ = allowed_range_ = "";
          hours_ = kDefaultSpan;
          checks_ = 0;
          selected_ = 0;
          this->show(Page::Form);
          break;
        case NetworkRow::Devices: this->check("devices", "Finding devices"); break;
        case NetworkRow::Ports: this->check("ports", "Finding open ports"); break;
        case NetworkRow::Services: this->check("services", "Checking services"); break;
        case NetworkRow::Finish:
          this->sendOp("finish");
          job_page_ = Page::Network;
          this->startWorking("Explaining earlier checks");
          break;
        case NetworkRow::Forget: this->sendOp("forget"); break;
        case NetworkRow::Erase:
          selected_ = 0;
          this->show(Page::Erase);
          break;
      }
      break;
    }

    case Page::Form:
      if (String* text = this->fieldText(index)) {
        field_ = index;
        field_value_ = *text;
        this->show(Page::Field);
        return;
      }
      if (index == 2) hours_ = (hours_ + 1) % (sizeof(kSpans) / sizeof(kSpans[0]));
      if (index == 3) checks_ = (checks_ + 1) % (sizeof(kChecks) / sizeof(kChecks[0]));
      if (index == kFormRows - 1) {
        if (by_.length() && how_.length()) {
          this->allow(false);
          return;
        }
        selected_ = by_.length() ? 1 : 0;
      }
      this->draw();
      break;

    case Page::Erase:
      if (index == 0) {
        this->goBack();
      } else {
        saving_ = true;
        this->sendOp("erase");
      }
      break;

    case Page::Report:
      this->requestFinding(index);
      break;

    default:
      this->draw();
      break;
  }
}

// --- Files ----------------------------------------------------------------

void AskScreen::saveQuestion() {
  question_.trim();
  if (question_.length() == 0) return;
  File file = SPIFFS.open(kSavedQuestion, FILE_WRITE);
  const bool saved = file && file.print(question_) == question_.length();
  if (file) file.close();
  this->showMessage("Ask", saved ? "Saved. It will be here when the Pi is linked again."
                                 : "It couldn't be saved. The question is still here.", Page::Ask);
}

void AskScreen::loadQuestion() {
  File file = SPIFFS.open(kSavedQuestion, FILE_READ);
  if (!file) return;
  question_ = "";
  while (file.available() && question_.length() < kQuestionMax) {
    const char c = static_cast<char>(file.read());
    if (c >= 32 && c <= 126) question_ += c;
  }
  file.close();
}

void AskScreen::saveFinding() {
  if (!finding_text_.length()) return;
  bool saved = false;
  #ifdef HAS_SD
    if (sd_obj.supported) {
      const Finding& finding = findings_[finding_];
      File file = SD.open(kReportFile, FILE_APPEND);
      if (file) {
        saved = file.printf("%s\n%s: %s\n%s port %u\n%s\n%s\n\n", report_head_,
                            CardputerAsk::levelLabel(finding.level), finding.title, finding.ip,
                            (unsigned)finding.port, finding_text_.c_str(), report_note_.c_str()) > 0;
        file.close();
      }
    }
  #endif
  if (saved) snprintf(saved_, sizeof(saved_), "Saved to %s", kReportFile);
  else strlcpy(saved_, "Not saved. Is there an SD card?", sizeof(saved_));
  this->draw();
}

#endif
