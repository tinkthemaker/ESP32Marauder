#include <initializer_list>
#include <string.h>
#include <unity.h>

#include "CardputerMenu.h"

using namespace CardputerMenu;

namespace {

Section sectionAt(uint8_t index) { return static_cast<Section>(index); }

Key digit(uint8_t number) {
  return static_cast<Key>(static_cast<uint8_t>(Key::Digit1) + number - 1);
}

}  // namespace

void test_every_section_has_entries_and_can_be_reached() {
  for (uint8_t s = 0; s < kSectionCount; ++s) {
    TEST_ASSERT_TRUE_MESSAGE(itemCount(sectionAt(s)) > 0, sectionTitle(sectionAt(s)));
    if (sectionAt(s) == Section::Home) continue;

    // Its parent must hold the entry that opens it
    const Section parent = sectionParent(sectionAt(s));
    bool found = false;
    for (uint8_t i = 0; i < itemCount(parent); ++i) {
      const Item* item = itemAt(parent, i);
      found |= item->action == Action::Section && item->opens == sectionAt(s);
    }
    TEST_ASSERT_TRUE_MESSAGE(found, sectionTitle(sectionAt(s)));
  }
}

void test_home_fits_its_tiles() {
  TEST_ASSERT_EQUAL_UINT8(kHomeTiles, itemCount(Section::Home));
  TEST_ASSERT_NULL(itemAt(Section::Home, kHomeTiles));
}

void test_monitor_numbers_match_the_old_hotkeys() {
  const char* profiles[] = {"probe", "ble", "watchdog", "wardrive", "patrol", "stealth"};
  TEST_ASSERT_EQUAL_UINT8(6, itemCount(Section::Monitor));
  for (uint8_t i = 0; i < 6; ++i) {
    TEST_ASSERT_TRUE(itemAt(Section::Monitor, i)->action == Action::Profile);
    TEST_ASSERT_EQUAL_STRING(profiles[i], itemAt(Section::Monitor, i)->tool);
  }
}

void test_attack_tools_live_only_under_attacks() {
  for (uint8_t s = 0; s < kSectionCount; ++s) {
    for (uint8_t i = 0; i < itemCount(sectionAt(s)); ++i) {
      const Source source = itemAt(sectionAt(s), i)->source;
      if (source == Source::WifiAttack || source == Source::BtAttack)
        TEST_ASSERT_TRUE(isAttackSection(sectionAt(s)));
    }
  }
}

void test_names_match_without_trailing_space() {
  TEST_ASSERT_TRUE(sameName("Device Info ", "Device Info"));
  TEST_ASSERT_TRUE(sameName("Settings", "Settings "));
  TEST_ASSERT_FALSE(sameName("Settings", "Setting"));
}

void test_keys() {
  TEST_ASSERT_TRUE(keyFromChar(';') == Key::Up);
  TEST_ASSERT_TRUE(keyFromChar('.') == Key::Down);
  TEST_ASSERT_TRUE(keyFromChar(',') == Key::Left);
  TEST_ASSERT_TRUE(keyFromChar('/') == Key::Right);
  TEST_ASSERT_TRUE(keyFromChar('?') == Key::Help);
  TEST_ASSERT_TRUE(keyFromChar('(') == Key::Open);  // Enter
  TEST_ASSERT_TRUE(keyFromChar('*') == Key::Back);  // Del
  TEST_ASSERT_TRUE(keyFromChar('`') == Key::Back);
  TEST_ASSERT_TRUE(keyFromChar('h') == Key::Home);
  TEST_ASSERT_TRUE(keyFromChar('X') == Key::Stop);
  // W, A, S and D no longer move the selection
  TEST_ASSERT_TRUE(keyFromChar('w') == Key::Other);
  TEST_ASSERT_TRUE(keyFromChar('a') == Key::AutoStart);
  TEST_ASSERT_EQUAL_INT8(0, digitIndex(keyFromChar('1')));
  TEST_ASSERT_EQUAL_INT8(8, digitIndex(keyFromChar('9')));
  TEST_ASSERT_EQUAL_INT8(-1, digitIndex(Key::Home));
  // Every character that is looked for must mean something
  for (const char* c = kKeyChars; *c; ++c) TEST_ASSERT_TRUE(keyFromChar(*c) != Key::Other);
}

void test_held_arrows_repeat_and_other_keys_do_not() {
  KeyRepeat repeat;
  TEST_ASSERT_TRUE(repeat.update(Key::Down, 1000) == Key::Down);
  TEST_ASSERT_TRUE(repeat.update(Key::Down, 1000 + KeyRepeat::kHoldDelayMs - 1) == Key::None);
  TEST_ASSERT_TRUE(repeat.update(Key::Down, 1000 + KeyRepeat::kHoldDelayMs) == Key::Down);
  TEST_ASSERT_TRUE(repeat.update(Key::Down, 1001 + KeyRepeat::kHoldDelayMs) == Key::None);
  TEST_ASSERT_TRUE(repeat.update(Key::None, 2000) == Key::None);

  TEST_ASSERT_TRUE(repeat.update(Key::Open, 3000) == Key::Open);
  TEST_ASSERT_TRUE(repeat.update(Key::Open, 9000) == Key::None);
}

void test_letting_go_of_shift_first_does_not_turn_help_into_right() {
  KeyRepeat repeat;
  TEST_ASSERT_TRUE(repeat.update(Key::Help, 1000) == Key::Help);
  TEST_ASSERT_TRUE(repeat.update(Key::Right, 1010) == Key::None);
  TEST_ASSERT_TRUE(repeat.update(Key::None, 1020) == Key::None);
  TEST_ASSERT_TRUE(repeat.update(Key::Right, 1030) == Key::Right);
}

void test_moving_on_home() {
  TEST_ASSERT_EQUAL_UINT8(1, moveOnHome(0, Key::Right));
  TEST_ASSERT_EQUAL_UINT8(3, moveOnHome(0, Key::Down));
  TEST_ASSERT_EQUAL_UINT8(2, moveOnHome(5, Key::Up));
  for (uint8_t i = 0; i < kHomeTiles; ++i)
    for (Key key : {Key::Up, Key::Down, Key::Left, Key::Right})
      TEST_ASSERT_TRUE(moveOnHome(i, key) < kHomeTiles);
}

void test_moving_in_a_list() {
  TEST_ASSERT_EQUAL_UINT16(1, moveInList(0, 10, Key::Down));
  TEST_ASSERT_EQUAL_UINT16(9, moveInList(0, 10, Key::Up));
  TEST_ASSERT_EQUAL_UINT16(0, moveInList(9, 10, Key::Down));
  TEST_ASSERT_EQUAL_UINT16(0, moveInList(0, 0, Key::Down));
}

void test_selected_row_is_always_visible() {
  for (uint16_t count = 1; count < 30; ++count) {
    for (uint16_t selected = 0; selected < count; ++selected) {
      const uint16_t top = firstVisibleRow(selected, count);
      TEST_ASSERT_TRUE(selected >= top && selected < top + kListRows);
      TEST_ASSERT_TRUE(top == 0 || top + kListRows <= count);
    }
  }
}

void test_digits_are_in_order() {
  for (uint8_t i = 1; i <= 9; ++i) TEST_ASSERT_EQUAL_INT8(i - 1, digitIndex(digit(i)));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_every_section_has_entries_and_can_be_reached);
  RUN_TEST(test_home_fits_its_tiles);
  RUN_TEST(test_monitor_numbers_match_the_old_hotkeys);
  RUN_TEST(test_attack_tools_live_only_under_attacks);
  RUN_TEST(test_names_match_without_trailing_space);
  RUN_TEST(test_keys);
  RUN_TEST(test_held_arrows_repeat_and_other_keys_do_not);
  RUN_TEST(test_letting_go_of_shift_first_does_not_turn_help_into_right);
  RUN_TEST(test_moving_on_home);
  RUN_TEST(test_moving_in_a_list);
  RUN_TEST(test_selected_row_is_always_visible);
  RUN_TEST(test_digits_are_in_order);
  return UNITY_END();
}
