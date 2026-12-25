#!/usr/bin/env python3
"""Keep the Ask screen and the Pi hub in step: names, sizes and limits both sides must share."""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]


def read(path: str) -> str:
    return (ROOT / path).read_text(encoding="utf-8")


SCREEN = read("esp32_marauder/AskScreen.cpp")
HEADER = read("esp32_marauder/AskScreen.h")
LOGIC = read("esp32_marauder/CardputerAsk.cpp")
PROTOCOL = read("hub/PROTOCOL.md")


def number(text: str, name: str) -> int:
    return int(re.search(rf"\b{name}\s*=\s*([\d_]+)", text).group(1).replace("_", ""))


class AskContractTests(unittest.TestCase):
    def test_every_message_from_the_pi_is_handled(self):
        table = PROTOCOL[PROTOCOL.index("| `t` |") :]
        kinds = re.findall(r"^\| `(\w+)` \|", table[: table.index("\n\n")], re.M)
        self.assertIn("approve", kinds)
        for kind in kinds:
            if kind != "t":
                self.assertIn(f'strcmp(type, "{kind}") == 0', SCREEN)

    def test_only_known_operations_are_sent(self):
        table = PROTOCOL[PROTOCOL.index("| `op` |") : PROTOCOL.index("## Pi to Cardputer")]
        known = set(re.findall(r"`(\w+)`", " ".join(line.split("|")[1] for line in table.splitlines() if "|" in line)))
        sent = set(re.findall(r'sendOp\("(\w+)"', SCREEN))
        self.assertEqual(sent, known - {"op"})

    def test_menu_ids_match(self):
        menu = re.search(r"^MENU = \[(.*?)\]", read("hub/neural_hub/tools.py"), re.M).group(1)
        for name in re.findall(r'"(\w+)"', menu):
            self.assertIn(f'"{name}"', LOGIC + SCREEN)

    def test_the_largest_message_fits(self):
        largest = number(read("hub/neural_hub/protocol.py"), "MESSAGE_LIMIT") * 3 // 4
        self.assertLessEqual(largest, number(read("esp32_marauder/CardputerAsk.h"), "kMessageMax"))
        self.assertLessEqual(number(read("hub/neural_hub/report.py"), "MAX_FINDINGS"), number(HEADER, "kFindings"))
        self.assertLessEqual(number(SCREEN, "kQuestionMax"), number(read("hub/neural_hub/service.py"), "QUESTION_LIMIT"))

    def test_only_enter_on_a_shown_request_approves(self):
        sends = [m.start() for m in re.finditer(r'sendOp\("approve"', SCREEN)]
        self.assertEqual(len(sends), 1)
        self.assertIn("approval_id_ && CardputerAsk::mayAllow(reader_, shown_at_, now)", SCREEN[sends[0] - 200 : sends[0]])


if __name__ == "__main__":
    unittest.main()
