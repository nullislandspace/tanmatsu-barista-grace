import json, sys, unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
from common import parse_json_array, strip_fences, validate_fact
from answer_pieces import segment_answer

class Tests(unittest.TestCase):
    def test_parse(self):
        self.assertEqual(parse_json_array('```json\n[1,2]\n```'), [1, 2])
    def test_segment(self):
        self.assertEqual(segment_answer("tanmatsu uses an esp32-p4, 32mb."),
                         ["tanmatsu", "uses", "an", "esp32-p4", ",", "32mb", "."])
        self.assertEqual(segment_answer("800x480 display"), ["800x480", "display"])
    def test_validate_fact(self):
        ok = {"id": "soc_specs", "category": "hardware",
              "canonical_answer": "tanmatsu uses an esp32-p4 dual-core 360mhz."}
        self.assertEqual(validate_fact(ok, set()), ok)
        with self.assertRaises(SystemExit):
            validate_fact({"id": "Bad", "category": "hardware",
                           "canonical_answer": "x."}, set())

if __name__ == "__main__":
    unittest.main()
