import json
import re
import unittest
from pathlib import Path

PLASMOID_ROOT = Path(__file__).resolve().parents[1]


class PlasmoidTest(unittest.TestCase):
    def test_metadata_uses_renamed_id_and_title(self):
        metadata = json.loads((PLASMOID_ROOT / "metadata.json").read_text(encoding="utf-8"))
        self.assertEqual(metadata["KPlugin"]["Id"], "com.user.devices-bottlenecks-alerts")
        self.assertEqual(metadata["KPlugin"]["Name"], "Devices, Bottlenecks & Alerts")

    def test_battery_asset_is_vertical(self):
        svg = (PLASMOID_ROOT / "contents/images/bottleneck.svg").read_text(encoding="utf-8")
        rect = re.search(r'<rect\b[^>]*\bwidth="([^"]+)"[^>]*\bheight="([^"]+)"', svg)
        self.assertIsNotNone(rect, "battery asset should draw a battery body")
        self.assertGreater(float(rect.group(2)), float(rect.group(1)),
                           "battery body should be taller than it is wide")


if __name__ == "__main__":
    unittest.main()
