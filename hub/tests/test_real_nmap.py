"""Real nmap against a private network built from Linux namespaces. Needs root; skips otherwise."""

import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

NEEDED = ("nmap", "ip")
PI, SERVER, LEFT_ALONE = "hubtest-pi", "hubtest-srv", "hubtest-skip"

SCAN = """
import json, sys
from neural_hub.permission import CurrentNetwork, new_record
from neural_hub.scanner import Scanner
from neural_hub.store import Store
here = CurrentNetwork("TestNet", "02:00:00:00:00:02", "10.77.0.0/28", "10.77.0.1", "eth0")
store = Store(":memory:")
record = store.add_network(new_record(here, mine=True, now=0, exclude=("10.77.0.3",)))
print(json.dumps(store.scan(Scanner(store, lambda: here).run(record.id, "services"))))
"""


def sh(command):
    return subprocess.run(command, shell=True, capture_output=True, text=True)


def usable():
    if os.geteuid() != 0 or not all(shutil.which(n) for n in NEEDED):
        return False
    made = sh("ip netns add hubtest-try").returncode == 0
    sh("ip netns del hubtest-try")
    return made


@unittest.skipUnless(hasattr(os, "geteuid") and usable(), "needs root, nmap and network namespaces")
class RealNmapTests(unittest.TestCase):
    def setUp(self):
        self.addCleanup(self.tear_down_network)
        self.tear_down_network()
        steps = [f"ip netns add {n}" for n in (PI, SERVER, LEFT_ALONE)]
        steps += [f"ip netns exec {PI} ip link add br0 type bridge",
                  f"ip netns exec {PI} ip addr add 10.77.0.1/28 dev br0",
                  f"ip netns exec {PI} ip link set br0 up", f"ip netns exec {PI} ip link set lo up"]
        for index, name in ((2, SERVER), (3, LEFT_ALONE)):
            steps += [f"ip netns exec {PI} ip link add v{index} type veth peer name eth0 netns {name}",
                      f"ip netns exec {PI} ip link set v{index} master br0 up",
                      f"ip netns exec {name} ip addr add 10.77.0.{index}/28 dev eth0",
                      f"ip netns exec {name} ip link set eth0 up", f"ip netns exec {name} ip link set lo up"]
        for step in steps:
            done = sh(step)
            if done.returncode:
                self.skipTest(f"{step}: {done.stderr}")

    @staticmethod
    def tear_down_network():
        for name in (PI, SERVER, LEFT_ALONE):
            sh(f"ip netns pids {name} | xargs -r kill")
            sh(f"ip netns del {name}")

    @staticmethod
    def seen_by_excluded_device(act):
        watcher = subprocess.Popen(
            ["ip", "netns", "exec", LEFT_ALONE, sys.executable, "-c", WATCH], stdout=subprocess.PIPE, text=True)
        time.sleep(0.7)
        act()
        time.sleep(0.3)
        watcher.kill()
        return watcher.communicate()[0]

    def test_finds_the_server_and_leaves_the_excluded_device_alone(self):
        with tempfile.TemporaryDirectory() as folder:
            server = subprocess.Popen(
                ["ip", "netns", "exec", SERVER, sys.executable, "-m", "http.server", "80", "-d", folder],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            self.addCleanup(server.wait)
            self.addCleanup(server.kill)
            time.sleep(1)
            self.assertNotEqual(self.seen_by_excluded_device(
                lambda: sh(f"ip netns exec {PI} nmap -sn 10.77.0.3")), "", "the watcher sees nothing")
            sh(f"ip netns exec {PI} ip neigh flush all")
            runs = []
            seen = self.seen_by_excluded_device(lambda: runs.append(subprocess.run(
                ["ip", "netns", "exec", PI, sys.executable, "-c", SCAN], capture_output=True, text=True,
                cwd=Path(__file__).parents[1], timeout=180)))
        run = runs[0]
        self.assertEqual(run.returncode, 0, run.stderr)
        scan = json.loads(run.stdout)
        self.assertEqual(scan["outcome"], "complete")
        self.assertEqual([h["ip"] for h in scan["hosts"]], ["10.77.0.2"])
        self.assertEqual([(p["port"], p["service"]) for p in scan["hosts"][0]["ports"]], [(80, "http")])
        self.assertIn("SimpleHTTPServer", scan["hosts"][0]["ports"][0]["product"])
        self.assertEqual(seen, "", "the excluded device was contacted")


# Prints every ARP request for, or IP packet to, the excluded device
WATCH = """
import socket
s = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(3))
me = socket.inet_aton("10.77.0.3")
while True:
    frame = s.recv(2048)
    kind = frame[12:14]
    if (kind == b"\\x08\\x06" and frame[38:42] == me) or (kind == b"\\x08\\x00" and frame[30:34] == me):
        print(frame.hex(), flush=True)
"""


if __name__ == "__main__":
    unittest.main()
