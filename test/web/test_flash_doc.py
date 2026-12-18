"""The 4 MB example in docs/flash-layout.md must be a valid partition table."""
import pathlib
import re
import sys
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / d)
                for d in ("e4x-modules/test/web", "e4x-modules/tools")]

import partition_table as pt  # noqa: E402
from test_partition_table import check_table  # noqa: E402


class Doc(unittest.TestCase):
    def test_4mb_example_is_a_valid_table(self):
        doc = (ROOT / "docs/flash-layout.md").read_text(encoding="utf-8")
        blocks = re.findall(r"```csv\n(.*?)```", doc, re.S)
        self.assertEqual(len(blocks), 1)
        parts = pt.parse("\n".join(
            line.strip() for line in blocks[0].splitlines()))
        self.assertEqual(pt.smallest_app_slot(parts), 0x1E0000)
        check_table(self, parts, 4 * 1024 * 1024)


if __name__ == "__main__":
    unittest.main()
