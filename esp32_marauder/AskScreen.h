#pragma once

#include "configs.h"

#ifdef MARAUDER_CARDPUTER

#include <Arduino.h>
#include <vector>

#include "CardputerAsk.h"
#include "CardputerUI.h"
#include "Keyboard.h"

// The Ask screen: questions for Claude, its approvals and the network check. Claude
// runs on the Pi, and hub/PROTOCOL.md lists the messages that pass over USB.
// While it's open it owns the screen and the keys, like the running screen does.
class AskScreen {
 public:
  void RunSetup();
  void main(uint32_t now);

  bool isOpen() const { return open_; }
  void open();              // Space
  void openNetworkCheck();  // From the My network menu
  void close();
  void draw();
  void handleKey(CardputerMenu::Key key, const std::vector<Point2D_t>& keys, uint32_t now);
  // Something that waits here while the screen is closed, or null
  const char* notice() const;

  // One `hub` command line. Returns null when stored, or an error code.
  const char* receive(const char* number, const char* part, const char* parts, const char* base64);

 private:
  enum class Page : uint8_t {
    Ask, Working, Approve, Answer, Message, Network, Form, Field, Erase, Report, Finding, Alerts
  };
  enum class Link : uint8_t { Unknown, Up, Down };
  enum class Choice : uint8_t { Tool, Network, Alerts, Save, NewTopic };

  static constexpr uint8_t kChoices = 4;
  static constexpr uint8_t kSteps = 6;
  static constexpr uint8_t kFindings = 12;
  static constexpr uint8_t kNetworkRows = 6;
  static constexpr uint8_t kFormRows = 7;

  // Messages out
  void sendOp(const char* op, const String& fields = String());
  void hello(uint32_t now);
  void ask();
  void check(const char* profile, const char* label);
  void allow(bool mine);
  void requestFinding(uint8_t index);

  // Messages in
  void handleMessage(char* json);
  void showMessage(const char* title, const String& text, Page back);
  void arrive(Page page);  // Shows a page the Pi sent, or keeps it for later
  void startWorking(const String& about);
  void addStep(const char* text);

  // Pages
  void show(Page page);
  void drawAsk();
  void drawAskChoices();
  void drawWorking();
  void drawApprove();
  void drawAnswer();
  void drawNetwork();
  void drawForm();
  void drawReport();
  void drawFinding();
  void drawAlerts();
  void drawErase();
  void drawLines(const String& text, int16_t y, uint8_t lines, uint8_t page, CardputerUI::Tone tone);
  void drawRow(uint8_t row, uint8_t index, const char* label, const char* note, uint16_t note_color = 0);
  void header(const char* title);

  // Keys
  bool typing() const { return page_ == Page::Field || (page_ == Page::Ask && !list_focus_); }
  void typeKeys(const std::vector<Point2D_t>& keys, uint32_t now);
  void fieldDone(bool keep);
  void handleListKey(CardputerMenu::Key key, uint32_t now);
  void goBack();
  bool isFresh(const Point2D_t& key) const;
  void choose(uint8_t index);
  void updateChoices();
  uint8_t listCount() const;
  void openTool(const CardputerMenu::Item& item);
  void saveFinding();
  void endJob(const char* problem);
  void saveQuestion();
  void loadQuestion();

  String* fieldText(uint8_t row);
  enum class NetworkRow : uint8_t { Mine, Visit, Devices, Ports, Services, Finish, Forget, Erase };
  uint8_t networkRows(NetworkRow rows[]) const;
  uint8_t alertOrder(uint8_t order[], uint8_t limit) const;

  bool open_ = false;
  bool unseen_ = false;  // A page arrived while the screen was closed
  bool busy_ = false;    // The Pi is working on something asked for here
  bool asked_ = false;   // A conversation has started
  bool list_focus_ = false;    // Tab moved from the text to the list
  bool from_menu_ = false;     // The network page was opened from the menus
  bool saving_ = false;        // A permission or an erase was sent, so `state` closes its page
  uint32_t cancel_at_ = 0;     // 0 when no cancel is waiting for an answer
  Page page_ = Page::Ask;
  Page back_ = Page::Ask;
  Page job_page_ = Page::Ask;  // Where to go when a job ends without a result
  uint8_t selected_ = 0;
  uint32_t shown_at_ = 0;

  Link link_ = Link::Unknown;
  uint32_t heard_at_ = 0;
  uint32_t hello_at_ = 0;
  bool hello_waiting_ = false;
  bool hello_after_job_ = false;  // So the next `state` really knows about the job

  std::vector<Point2D_t> held_;
  uint32_t erase_at_ = 0;

  // From `state`
  char key_[33] = {};
  char ai_[13] = "Claude";  // What the Pi calls the model that answers
  char network_[33] = {};
  char range_[19] = {};
  char permission_[6] = {};
  char ends_[17] = {};
  char date_[17] = {};
  uint8_t waiting_ = 0;

  String question_;
  Choice choices_[kChoices] = {};
  const CardputerMenu::Item* tools_[kChoices] = {};
  uint8_t choice_count_ = 0;

  String about_;  // What the running job is for
  char steps_[kSteps][39] = {};
  uint8_t step_count_ = 0;

  int32_t approval_id_ = 0;
  uint32_t approval_at_ = 0;
  String approval_;      // Written by the hub
  String approval_why_;  // Written by the model, and shown as such
  CardputerAsk::Reader reader_;  // Approval, answer, message or finding

  String text_;  // The answer or message on the screen
  char title_[21] = {};
  char saved_[39] = {};
  const CardputerMenu::Item* answer_tool_ = nullptr;
  Page answer_page_ = Page::Ask;  // Alerts or Network when the answer offers one
  char answer_label_[36] = {};

  struct Finding {
    CardputerAsk::Level level;
    char title[31];
    char ip[16];
    uint16_t port;
  };
  Finding findings_[kFindings] = {};
  uint8_t finding_count_ = 0;
  uint8_t finding_ = 0;
  String finding_text_;
  String report_note_;
  char report_head_[39] = {};

  // The visit form
  uint8_t field_ = 0;
  String field_value_;
  String by_, how_, skip_, allowed_range_;
  uint8_t hours_ = 0;
  uint8_t checks_ = 0;

  CardputerAsk::Assembler assembler_;
};

extern AskScreen ask_obj;

#endif
