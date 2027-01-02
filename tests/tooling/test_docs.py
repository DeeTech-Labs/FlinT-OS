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

    def test_sync_preserves_literal_fences_byte_for_byte(self):
        old = f"{REPO}{'b' * 40}/docs/ru/SYSTEM-CALENDAR.md#события"
        real = f"[События]({old})"
        for marker in ("`", "~"):
            for indent in range(4):
                with self.subTest(marker=marker, indent=indent):
                    fence = " " * indent + marker * 3
                    example = (f"{fence}md\r\n{real}\r\n<img src=\"{old}\">\r\n"
                               f"[literal](missing.md)\r\n{fence}\r\n")
                    self.guide.write_bytes((example + real).encode())
                    self.assertEqual(len(docs.check(self.root, PIN)), 1)
                    self.assertEqual(docs.check(self.root, PIN, sync=True), [])
                    expected = example + real.replace("b" * 40, PIN)
                    self.assertEqual(self.guide.read_bytes(), expected.encode())
                    self.assertEqual(docs.check(self.root, PIN), [])

    def test_quoted_fences_preserve_examples_and_sync_only_visible_links(self):
        old = f"{REPO}{'b' * 40}/docs/ru/SYSTEM-CALENDAR.md#события"
        new = old.replace("b" * 40, PIN)
        for marker in ("`", "~"):
            fence = marker * 3
            for opening, continuation in (("> ", "> "), ("> > - ", "> >   "), ("- > ", "  > ")):
                for newline in ("\n", "\r\n"):
                    with self.subTest(marker=marker, opening=opening, newline=newline):
                        example = newline.join((
                            f"{opening}{fence}md",
                            f"{continuation}[Пример]({old})",
                            f'{continuation}<img src="{old}">',
                            f"{continuation}[literal](missing.md)",
                            f"{continuation}{fence}",
                        ))
                        document = f"[До]({old})\r\n\n{example}{newline}\n[После]({old})"
                        self.guide.write_bytes(document.encode())
                        errors = docs.check(self.root, PIN)
                        self.assertEqual(len(errors), 2)
                        self.assertTrue(all(old in error for error in errors))
                        self.assertEqual(self.guide.read_bytes(), document.encode())
                        expected = f"[До]({new})\r\n\n{example}{newline}\n[После]({new})"
                        for _ in range(2):
                            self.assertEqual(docs.check(self.root, PIN, sync=True), [])
                            self.assertEqual(self.guide.read_bytes(), expected.encode())

    def test_source_offsets_follow_commonmark_lines(self):
        old = f"{REPO}{'b' * 40}/docs/ru/SYSTEM-CALENDAR.md#события"
        # A Unicode line separator does not advance a CommonMark source line.
        prefix = (f"Заголовок\u2028текст\r\r>     [Пример]({old})\r\n\n"
                  f"> ~~~\r> [Код]({old})\r> ~~~\r")
        self.guide.write_bytes((prefix + f"> [Ссылка]({old})").encode())
        self.assertEqual(docs.check(self.root, PIN, sync=True), [])
        self.assertEqual(self.guide.read_bytes(),
                         (prefix + f"> [Ссылка]({old.replace('b' * 40, PIN)})").encode())

    def test_unclosed_fence_ends_with_its_container(self):
        for opening, continuation, following in (
            ("> ```md", "> ", ""),
            ("> > ~~~md", "> > ", "> "),
            ("> - ```md", ">   ", "> - "),
        ):
            with self.subTest(opening=opening):
                document = (f"{opening}\n{continuation}[literal](hidden.md)\n"
                            f"{following}[visible](missing.md)\n")
                self.guide.write_bytes(document.encode())
                errors = docs.check(self.root, PIN, sync=True)
                self.assertEqual(len(errors), 1)
                self.assertIn("missing.md", errors[0])
                self.assertEqual(self.guide.read_bytes(), document.encode())

    def test_only_a_matching_fence_closes_the_example(self):
        for marker, other in (("`", "~"), ("~", "`")):
            with self.subTest(marker=marker):
                example = f" {marker * 4}md\n"
                for invalid in (marker * 3, other * 5, marker * 4 + "txt", "    " + marker * 4):
                    example += f"{invalid}\n[literal](missing.md)\n"
                example += f"   {marker * 5}\t \n"
                self.guide.write_bytes((example + "[visible](missing.md)\n").encode())
                self.assertEqual(len(docs.check(self.root, PIN)), 1)

    def test_unclosed_fence_and_invalid_backtick_info(self):
        self.guide.write_bytes(b"```md`code\n[visible](real.md)\n~~~md\n[literal](fake.md)")
        errors = docs.check(self.root, PIN)
        self.assertEqual(len(errors), 1)
        self.assertIn("real.md", errors[0])

    def test_fenced_headings_and_html_ids_are_not_anchors(self):
        self.sdk.write_bytes(b"~~~md\n# Hidden\n<div id=\"sample\">\n~~~\n# Public\n")
        url = f"{REPO}{PIN}/docs/ru/SYSTEM-CALENDAR.md"
        self.assertTrue(self.verify(url + "#hidden"))
        self.assertTrue(self.verify(url + "#sample"))
        self.assertEqual(self.verify(url + "#public"), [])

    def test_pinned_events_link_in_both_languages(self):
        pin = docs.sdk_revision()
        for locale in ("ru", "en"):
            guide = ROOT / "docs" / locale / "getting-started/device-use.md"
            self.assertIn(f"]({REPO}{pin}/docs/{locale}/SYSTEM-CALENDAR.md)",
                          guide.read_text(encoding="utf-8"))
