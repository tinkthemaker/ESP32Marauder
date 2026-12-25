#!/usr/bin/env python3
"""Keep the Cardputer's sections in step with the shared menus they launch from."""

from pathlib import Path
import re
import unittest


FIRMWARE = Path(__file__).resolve().parents[1] / "esp32_marauder"


def read(name: str) -> str:
    return (FIRMWARE / name).read_text(encoding="utf-8")


ITEMS = read("CardputerMenu.cpp")
MENUS = read("MenuFunctions.cpp")
WORDS = read("lang_var.h")

# Back is the Del key, Wardrive is in Monitor, and Brightness is for touch screens
NOT_LISTED = {"Back", "Wardrive", "Brightness"}
# Where each shared menu is built
BLOCKS = {
    "WifiSniffer": "case MenuBuildKind::WIFI_SNIFFER:",
    "WifiAttack": "case MenuBuildKind::WIFI_ATTACK:",
    "WifiScanner": "case MenuBuildKind::WIFI_SCANNER:",
    "WifiGeneral": "void MenuFunctions::buildWiFiGeneralMenu()",
    "BtSniffer": "case MenuBuildKind::BLUETOOTH_SNIFFER:",
    "BtAttack": "void MenuFunctions::buildBluetoothAttackMenu()",
    "Device": "case MenuBuildKind::DEVICE_ROOT:",
    "Gps": "case MenuBuildKind::GPS_ROOT:",
}


def listed_tools() -> dict[str, set[str]]:
    """Tool names per shared menu, from the kItems table."""
    tools: dict[str, set[str]] = {}
    for call in re.findall(r"^  tool\((.*?)\),$", ITEMS, re.S | re.M):
        source = re.search(r"Source::(\w+)", call).group(1)
        tools.setdefault(source, set()).add(re.findall(r'"([^"]*)"', call)[-1].strip())
    return tools


def words() -> dict[str, str]:
    """text_table1[3] and text1_12 style names, resolved to their English text."""
    found = dict(re.findall(r'\b(text\w+)\[?\]?\s*(?:PROGMEM)?\s*=\s*"([^"]*)"', WORDS))
    for table, body in re.findall(r"\b(text_table\d+)\[\]\s*=\s*\{(.*?)\};", WORDS, re.S):
        for index, entry in enumerate(re.findall(r'"[^"]*"|\b\w+\b', body)):
            found[f"{table}[{index}]"] = entry[1:-1] if entry[0] == '"' else found.get(entry, entry)
    return found


class CardputerMenuTests(unittest.TestCase):
    def test_every_listed_tool_exists(self):
        known = {text.strip() for text in re.findall(r'"([^"\n]*)"', MENUS + WORDS)}
        for source, tools in listed_tools().items():
            for tool in tools:
                self.assertIn(tool, known, f"{source} has no {tool!r}")

    def test_no_shared_tool_is_left_out(self):
        names = words()
        listed = listed_tools()
        for source, opening in BLOCKS.items():
            after = MENUS.index("void MenuFunctions::buildLazyMenu") if "case" in opening else 0
            start = MENUS.index(opening, after)
            stop = "case MenuBuildKind::" if "case" in opening else "\nvoid MenuFunctions::"
            block = MENUS[start : MENUS.index(stop, start + 1)]
            menu = re.search(r"addNodes\((&?\w+)", block).group(1)
            nodes = re.findall(rf"addNodes\({menu},\s*(\"[^\"]*\"|[\w\[\]]+)", block)
            self.assertGreater(len(nodes), 3, source)
            for node in nodes:
                name = (node[1:-1] if node[0] == '"' else names[node]).strip()
                if name not in NOT_LISTED:
                    self.assertIn(name, listed[source], f"{source}: not in kItems")

    def test_the_text_page_reads_the_keyboard_itself(self):
        page = read("MenuFunctionsCardputer.cpp")
        body = page[page.index("bool MenuFunctions::typeText") :]
        loop = body[body.index("while (true)") : body.index("\n}\n")]
        self.assertIn("updateKeyboard()", loop)
        mini = MENUS[MENUS.index("String MenuFunctions::miniKeyboard") :][:400]
        self.assertIn("enterPassword", mini)


if __name__ == "__main__":
    unittest.main()
