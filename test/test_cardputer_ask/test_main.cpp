#include <stdio.h>
#include <string.h>
#include <unity.h>

#include "CardputerAsk.h"

using namespace CardputerAsk;
using CardputerMenu::Item;
using CardputerMenu::Section;
using Result = Assembler::Result;

void test_a_message_is_joined_from_its_parts() {
  Assembler assembler;
  // {"t":"idle"} cut where a Base64 group is split between two parts
  TEST_ASSERT_TRUE(assembler.add("7", "0", "2", "eyJ0Ijoi") == Result::Stored);
  TEST_ASSERT_TRUE(assembler.add("7", "1", "2", "aWRsZSJ9") == Result::Complete);
  TEST_ASSERT_EQUAL_STRING("{\"t\":\"idle\"}", assembler.message());
  TEST_ASSERT_TRUE(assembler.add("8", "0", "3", "eyJ0I") == Result::Stored);
  TEST_ASSERT_TRUE(assembler.add("8", "1", "3", "joiaWR") == Result::Stored);
  TEST_ASSERT_TRUE(assembler.add("8", "2", "3", "sZSJ9") == Result::Complete);
  TEST_ASSERT_EQUAL_STRING("{\"t\":\"idle\"}", assembler.message());
  TEST_ASSERT_TRUE(assembler.add("9", "0", "1", "aGk=") == Result::Complete);
  TEST_ASSERT_EQUAL_STRING("hi", assembler.message());
}

void test_missing_and_mixed_parts_are_dropped() {
  Assembler assembler;
  TEST_ASSERT_TRUE(assembler.add("1", "1", "2", "aaaa") == Result::OutOfOrder);
  assembler.add("1", "0", "3", "aaaa");
  TEST_ASSERT_TRUE(assembler.add("1", "2", "3", "aaaa") == Result::OutOfOrder);
  TEST_ASSERT_TRUE(assembler.add("1", "1", "3", "aaaa") == Result::OutOfOrder);
  assembler.add("2", "0", "2", "aaaa");
  TEST_ASSERT_TRUE(assembler.add("3", "1", "2", "aaaa") == Result::OutOfOrder);
  // A new first part always starts again
  assembler.add("4", "0", "2", "aaaa");
  TEST_ASSERT_TRUE(assembler.add("5", "0", "1", "aGk=") == Result::Complete);
}

void test_bad_parts_are_refused() {
  Assembler assembler;
  TEST_ASSERT_TRUE(assembler.add("x", "0", "1", "aGk=") == Result::Invalid);
  TEST_ASSERT_TRUE(assembler.add("1", "-1", "1", "aGk=") == Result::Invalid);
  TEST_ASSERT_TRUE(assembler.add("1", "1", "1", "aGk=") == Result::Invalid);
  TEST_ASSERT_TRUE(assembler.add("1", "0", "0", "aGk=") == Result::Invalid);
  TEST_ASSERT_TRUE(assembler.add("1", "0", "99999999999", "aGk=") == Result::Invalid);
  TEST_ASSERT_TRUE(assembler.add("1", "0", "1", "a\"k=") == Result::Invalid);
  TEST_ASSERT_TRUE(assembler.add("1", "0", "1", "aG=k") == Result::Invalid);
}

void test_an_oversized_message_never_leaves_the_buffer() {
  Assembler assembler;
  char part[221];
  memset(part, 'A', sizeof(part) - 1);
  part[220] = '\0';
  Result result = Result::Stored;
  uint8_t parts = 0;
  for (; parts < 60 && result == Result::Stored; ++parts) {
    char index[4];
    snprintf(index, sizeof(index), "%u", parts);
    result = assembler.add("1", index, "60", part);
  }
  TEST_ASSERT_TRUE(result == Result::Invalid);
  TEST_ASSERT_EQUAL_UINT8(kMessageMax / 165 + 1, parts);
  TEST_ASSERT_NULL(assembler.message());
}

void checkLine(const char* text, uint16_t line, const char* expected) {
  char out[kLineChars + 1];
  wrapLine(text, line, out);
  TEST_ASSERT_EQUAL_STRING(expected, out);
}

void test_text_wraps_at_words() {
  const char* text = "Maybe. An AirTag has been near you for 22 minutes.\n\nSecond part";
  TEST_ASSERT_EQUAL_UINT16(4, wrapLine(text, 0, nullptr));
  checkLine(text, 0, "Maybe. An AirTag has been near you for");
  checkLine(text, 1, "22 minutes.");
  checkLine(text, 2, "");
  checkLine(text, 3, "Second part");
  checkLine(text, 4, "");
  TEST_ASSERT_EQUAL_UINT16(0, wrapLine("", 0, nullptr));
}

void test_long_words_are_cut() {
  const char* text = "0123456789012345678901234567890123456789 end";
  TEST_ASSERT_EQUAL_UINT16(2, wrapLine(text, 0, nullptr));
  checkLine(text, 0, "01234567890123456789012345678901234567");
  checkLine(text, 1, "89 end");
}

bool offers(const char* question, const char* label) {
  const Item* found[4];
  const uint8_t count = matchTools(question, found, 4);
  for (uint8_t i = 0; i < count; ++i)
    if (strcmp(found[i]->label, label) == 0) return true;
  return false;
}

void test_questions_find_tools() {
  TEST_ASSERT_TRUE(offers("is anything following me?", "Spot by type"));
  TEST_ASSERT_TRUE(offers("is my network safe", "Check for weak spots"));
  TEST_ASSERT_TRUE(offers("start patrol", "Patrol"));
  TEST_ASSERT_TRUE(offers("Flippers nearby?", "Flipper Sniff"));
  const Item* found[4];
  TEST_ASSERT_EQUAL_UINT8(0, matchTools("", found, 4));
  TEST_ASSERT_EQUAL_UINT8(0, matchTools("what is the", found, 4));
}

void test_attacks_and_changes_are_never_suggested() {
  const char* questions[] = {"deauth flood attacks spam karma portal", "beacon spam list random rick roll",
                             "restart now restore settings update firmware", "clear stations clear list names",
                             "sour apple juice swiftpair samsung google flipper airtag sound"};
  for (const char* question : questions) {
    const Item* found[8];
    const uint8_t count = matchTools(question, found, 8);
    for (uint8_t i = 0; i < count; ++i) {
      TEST_ASSERT_FALSE_MESSAGE(CardputerMenu::isAttackSection(found[i]->section), found[i]->label);
      TEST_ASSERT_FALSE_MESSAGE(CardputerMenu::isAttackSection(found[i]->opens), found[i]->label);
      TEST_ASSERT_TRUE_MESSAGE(found[i]->section != Section::Restart && found[i]->opens != Section::Restart &&
                                   found[i]->section != Section::DeviceUpdate &&
                                   found[i]->section != Section::WifiClear,
                               found[i]->label);
    }
  }
}

void test_a_long_question_stays_in_bounds() {
  char question[201];
  memset(question, 'a', 200);
  question[200] = '\0';
  const Item* found[4];
  TEST_ASSERT_EQUAL_UINT8(0, matchTools(question, found, 4));
  question[0] = '\0';
  while (strlen(question) + 7 < sizeof(question)) strcat(question, "patrol ");
  TEST_ASSERT_TRUE(matchTools(question, found, 4) >= 1);
  TEST_ASSERT_EQUAL_STRING("Patrol", found[0]->label);
}

void test_menu_ids_from_the_pi() {
  TEST_ASSERT_EQUAL_STRING("patrol", monitorItem("patrol")->tool);
  TEST_ASSERT_EQUAL_STRING("probe", monitorItem("wifi_devices")->tool);
  TEST_ASSERT_EQUAL_STRING("ble", monitorItem("bluetooth_devices")->tool);
  TEST_ASSERT_EQUAL_STRING("watchdog", monitorItem("deauth_alarm")->tool);
  TEST_ASSERT_NULL(monitorItem("stealth"));
  TEST_ASSERT_NULL(monitorItem(""));
  TEST_ASSERT_TRUE(levelFromName("fix_first") == Level::FixFirst);
  TEST_ASSERT_TRUE(levelFromName("anything else") == Level::Found);
}

void test_reader_turns_pages_then_moves_over_choices() {
  Reader reader;
  reader.pages = 3;
  reader.choices = 2;
  TEST_ASSERT_FALSE(reader.move(false));
  TEST_ASSERT_TRUE(reader.move(true));
  TEST_ASSERT_EQUAL_UINT8(1, reader.page());
  TEST_ASSERT_FALSE(reader.onLastPage());
  reader.move(true);
  TEST_ASSERT_EQUAL_UINT8(2, reader.page());
  TEST_ASSERT_EQUAL_UINT8(0, reader.choice());
  reader.move(true);
  TEST_ASSERT_EQUAL_UINT8(2, reader.page());
  TEST_ASSERT_EQUAL_UINT8(1, reader.choice());
  TEST_ASSERT_FALSE(reader.move(true));
}

void test_nothing_is_allowed_before_all_of_it_was_shown() {
  Reader reader;
  TEST_ASSERT_FALSE(mayAllow(reader, 1000, 1000 + kApprovalDelayMs - 1));
  TEST_ASSERT_TRUE(mayAllow(reader, 1000, 1000 + kApprovalDelayMs));
  TEST_ASSERT_TRUE(mayAllow(reader, 0xFFFFFF00u, kApprovalDelayMs));  // The clock wrapped
  reader.pages = 2;
  TEST_ASSERT_FALSE(mayAllow(reader, 1000, 90000));
  reader.move(true);
  TEST_ASSERT_TRUE(mayAllow(reader, 1000, 90000));
}

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_a_message_is_joined_from_its_parts);
  RUN_TEST(test_missing_and_mixed_parts_are_dropped);
  RUN_TEST(test_bad_parts_are_refused);
  RUN_TEST(test_an_oversized_message_never_leaves_the_buffer);
  RUN_TEST(test_text_wraps_at_words);
  RUN_TEST(test_long_words_are_cut);
  RUN_TEST(test_questions_find_tools);
  RUN_TEST(test_attacks_and_changes_are_never_suggested);
  RUN_TEST(test_a_long_question_stays_in_bounds);
  RUN_TEST(test_menu_ids_from_the_pi);
  RUN_TEST(test_reader_turns_pages_then_moves_over_choices);
  RUN_TEST(test_nothing_is_allowed_before_all_of_it_was_shown);
  return UNITY_END();
}
