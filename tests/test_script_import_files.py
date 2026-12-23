import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parents[1] / "tools" / "modding"))
import script_xlsx


class ImportedFilesTests(unittest.TestCase):
    def test_next_import_deletes_only_its_own_unchanged_files(self):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory) / "work"
            first = script_xlsx.ImportedFiles(work)
            first.write(work / "zettai" / "a.gasm", b"a")
            first.write(work / "zettai" / "b.gasm", b"b")
            (work / "zettai" / "b.gasm").write_bytes(b"edited by hand")
            (work / "notes.xlsx").write_bytes(b"the translator's own")
            script_xlsx.ImportedFiles(work)
            self.assertFalse((work / "zettai" / "a.gasm").exists())
            self.assertEqual((work / "zettai" / "b.gasm").read_bytes(), b"edited by hand")
            self.assertTrue((work / "notes.xlsx").exists())


if __name__ == "__main__":
    unittest.main()
