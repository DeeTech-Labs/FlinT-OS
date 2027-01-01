import importlib.util
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("check_docs", ROOT / "tools/check_docs.py")
docs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(docs)
PIN = "a" * 40
REPO = "https://github.com/DeeTech-Labs/Flint-IgniteSDK/blob/"


class SdkGuideLinks(unittest.TestCase):
    def setUp(self):
        (ROOT / "temp").mkdir(exist_ok=True)
        directory = tempfile.TemporaryDirectory(dir=ROOT / "temp")
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.guide = self.root / "docs/ru/getting-started/device-use.md"
        self.guide.parent.mkdir(parents=True)
        self.sdk = self.root / "platform/docs/ru/SYSTEM-CALENDAR.md"
        self.sdk.parent.mkdir(parents=True)
        self.sdk.write_text("# События\n", encoding="utf-8")

    def verify(self, link):
        self.guide.write_text(f"[События]({link})\n", encoding="utf-8")
        return docs.check(self.root, PIN)

    def test_initialized_submodule_cannot_hide_a_github_404(self):
        self.assertTrue(self.verify("../../../platform/docs/ru/SYSTEM-CALENDAR.md"))
        self.assertTrue(self.verify("../../../%70latform/docs/ru/SYSTEM-CALENDAR.md"))

    def test_revision_file_and_anchor(self):
        url = f"{REPO}{PIN}/docs/ru/SYSTEM-CALENDAR.md"
        self.assertEqual(self.verify(url + "#события"), [])
        self.assertTrue(self.verify(url + "#неверно"))
        self.assertTrue(self.verify(url.replace(PIN, "b" * 40)))
        self.assertTrue(self.verify(url.replace(PIN, "main")))
        self.assertTrue(self.verify(url.replace("/ru/", "/en/")))
        self.assertTrue(self.verify(f"{REPO}{PIN}/../docs/ru/getting-started/device-use.md"))

    def test_sync_preserves_examples_and_only_updates_existing_pins(self):
        old = f"{REPO}{'b' * 40}/docs/ru/SYSTEM-CALENDAR.md#события"
        new = old.replace("b" * 40, PIN)
        example = f"\n```md\n[Example]({old})\n```\n"
        before = f"[RU]({old})\n[Local](device-use.md)" + example
        self.guide.write_text(before, encoding="utf-8")
        self.assertTrue(docs.check(self.root, PIN))
        self.assertEqual(self.guide.read_text(encoding="utf-8"), before)
        self.assertEqual(docs.check(self.root, PIN, sync=True), [])
        self.assertEqual(self.guide.read_text(encoding="utf-8"), before.replace(old, new, 1))

    def test_pinned_events_link_in_both_languages(self):
        pin = docs.sdk_revision()
        for locale in ("ru", "en"):
            guide = ROOT / "docs" / locale / "getting-started/device-use.md"
            self.assertIn(f"]({REPO}{pin}/docs/{locale}/SYSTEM-CALENDAR.md)",
                          guide.read_text(encoding="utf-8"))
