import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).parent))
import winget_strings_gen as gen

TABLE = pathlib.Path(__file__).parent.parent / "src/agent/src/pkg/winget_strings_table.cpp"

RESW = """<?xml version="1.0" encoding="utf-8"?>
<root>
{}
</root>
"""


def resw(entries):
    return RESW.format("\n".join(f'  <data name="{k}"><value>{v}</value></data>' for k, v in entries.items()))


class Cut(unittest.TestCase):
    def test_prefix_stops_at_the_argument_or_the_dots(self):
        self.assertEqual(gen.cut("Installer failed with exit code: {0}", "prefix"), "Installer failed with exit code:")
        self.assertEqual(gen.cut("Programma non riuscito con codice di uscita: '{0}'", "prefix"),
                         "Programma non riuscito con codice di uscita:")
        self.assertEqual(gen.cut("Démarrage du package d’installation... Merci de patienter.", "prefix"),
                         "Démarrage du package d’installation")
        self.assertEqual(gen.cut("Starting package install...", "prefix"), "Starting package install")

    def test_label_loses_its_colon(self):
        self.assertEqual(gen.cut("Moniker :", "label"), "Moniker")
        self.assertEqual(gen.cut("安装程序类型：", "label"), "安装程序类型")
        self.assertEqual(gen.cut("Tags:", "label"), "Tags")

    def test_literal_escapes_every_non_ascii_byte(self):
        self.assertEqual(gen.cxx_literal('Download läuft "x"'), '"Download l\\303\\244uft \\"x\\""')


class Generate(unittest.TestCase):
    def test_english_first_and_duplicates_once(self):
        english = {key: f"{key} text:" for _, key, _ in gen.TEXTS}
        german = dict(english, Downloading="Download läuft", ShowLabelTags="Markierungen:")
        with tempfile.TemporaryDirectory() as d:
            for language, entries in (("en-US", english), ("de-DE", german)):
                (pathlib.Path(d) / language).mkdir()
                (pathlib.Path(d) / language / "winget.resw").write_text(resw(entries), encoding="utf-8")
            collected = dict(gen.collect(gen.read_dir(d)))
        self.assertEqual(collected["Downloading"], ["Downloading text:", "Download läuft"])
        self.assertEqual(collected["TagsLabel"], ["ShowLabelTags text", "Markierungen"])
        self.assertEqual(collected["MatchHeader"], ["SearchMatch text:"])

    def test_committed_table_names_every_text(self):
        table = TABLE.read_text(encoding="utf-8")
        for enumerator, _, _ in gen.TEXTS:
            self.assertIn(f"case Text::{enumerator}:", table)


if __name__ == "__main__":
    unittest.main()
