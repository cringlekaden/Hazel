"""Verify the line oracle and rejection path without a GPU."""
from pathlib import Path
import sys
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
from macos.metal_m3_lines import qualify


class LineOracle(unittest.TestCase):
    def test_frozen_and_corrupt(self):
        with tempfile.TemporaryDirectory() as tmp:
            metal = Path(tmp) / "metal"
            with zipfile.ZipFile(ROOT / "tests/fixtures/renderer2d-lines-v1.zip") as reference:
                reference.extractall(metal)
            (metal / "cases.json").rename(metal / "line-cases.json")
            self.assertEqual(qualify(metal)["verdict"], "PASS")
            with (metal / "line-0.bin").open("r+b") as frame:
                frame.seek(16)  # Signed picking ID after four float channels.
                frame.write((12345678).to_bytes(4, "little"))
            self.assertEqual(qualify(metal)["verdict"], "FAIL")


if __name__ == "__main__":
    unittest.main()
