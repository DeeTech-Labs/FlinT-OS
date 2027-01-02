"""Check repository and pinned SDK documentation links without network access."""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path
from urllib.parse import unquote, urlsplit

ROOT = Path(__file__).resolve().parents[1]
SDK_BLOB = "https://github.com/DeeTech-Labs/Flint-IgniteSDK/blob/"
FENCE = re.compile(r" {0,3}(`{3,}|~{3,})(.*)")
LINK = re.compile(r'\]\(([^\s)]+)(?:\s+"[^"]*")?\)|\b(?:href|src)=["\']([^"\']+)["\']')


def outside_fences(text: str) -> str:
    """Mask fenced blocks without shifting link offsets or joining adjacent lines."""
    lines = text.splitlines(keepends=True)
    opening = ""
    for index, line in enumerate(lines):
        body = line.rstrip("\r\n")
        match = FENCE.fullmatch(body)
        if not opening:
            if not match or (match[1][0] == "`" and "`" in match[2]):
                continue
            opening = match[1]
        elif match and match[1].startswith(opening) and not match[2].strip(" \t"):
            opening = ""
        lines[index] = " " * len(body) + line[len(body):]
    return "".join(lines)


def anchors(text: str) -> set[str]:
    text = outside_fences(text)
    result = set(re.findall(r'\b(?:id|name)=["\']([^"\']+)["\']', text))
    counts: dict[str, int] = {}
    for heading in re.findall(r"^#{1,6}\s+(.+)$", text, re.MULTILINE):
        slug = re.sub(r"[^\w\- ]", "", heading.lower()).replace(" ", "-")
        count = counts.get(slug, 0)
        counts[slug] = count + 1
        result.add(f"{slug}-{count}" if count else slug)
    return result


def sdk_revision() -> str:
    # Use the staged gitlink when checking a proposed SDK update.
    pin = subprocess.check_output(["git", "rev-parse", ":platform"], cwd=ROOT, text=True).strip()
    checked = subprocess.check_output(
        ["git", "rev-parse", "HEAD"], cwd=ROOT / "platform", text=True).strip()
    if pin != checked:
        raise ValueError("Initialize or stage the pinned SDK before checking the guides.")
    return pin


def sync_links(text: str, pin: str) -> str:
    # Preserve fenced examples, release history and links outside the SDK.
    edits = []
    for match in LINK.finditer(outside_fences(text)):
        group = 1 if match[1] else 2
        url = match[group]
        if url.startswith(SDK_BLOB):
            ref, sep, path = url[len(SDK_BLOB):].partition("/")
            if sep and re.fullmatch(r"[0-9a-f]{40}", ref):
                edits.append((*match.span(group), SDK_BLOB + pin + "/" + path))
    for start, end, url in reversed(edits):
        text = text[:start] + url + text[end:]
    return text


def check(root: Path, pin: str, *, sync: bool = False) -> list[str]:
    errors = []
    sdk = root / "platform"
    documents = sorted(root.glob("*.md")) + sorted((root / "docs").rglob("*.md"))
    for source in documents:
        name = source.relative_to(root)
        # A pin refresh must preserve original line endings, including mixed CRLF/LF.
        text = source.read_bytes().decode("utf-8")
        if sync and (name == Path("README.md") or name.parts[0] == "docs"):
            updated = sync_links(text, pin)
            if updated != text:
                source.write_bytes(updated.encode("utf-8"))
                text = updated
        for match in LINK.finditer(outside_fences(text)):
            url = next(value for value in match.groups() if value is not None)
            parts = urlsplit(url)
            if url.startswith(SDK_BLOB):
                prefix = SDK_BLOB + pin + "/"
                if not url.startswith(prefix):
                    errors.append(f"{name}: expected SDK revision {pin} in {url}")
                    continue
                target = (sdk / unquote(urlsplit(url[len(prefix):]).path)).resolve()
                if not target.is_relative_to(sdk) or not target.is_file():
                    errors.append(f"{name}: missing SDK file {url}")
                    continue
            elif parts.scheme or parts.netloc:
                continue
            else:
                target = (source.parent / unquote(parts.path)).resolve() if parts.path else source
                if target.is_relative_to(sdk):
                    errors.append(f"{name}: link through Git submodule {url}, use {SDK_BLOB}{pin}/")
                    continue
            if not target.exists():
                errors.append(f"{name}: missing {url}")
            elif parts.fragment and target.suffix == ".md":
                if unquote(parts.fragment) not in anchors(target.read_text(encoding="utf-8")):
                    errors.append(f"{name}: missing anchor {url}")
    return errors


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sync-sdk-links", action="store_true",
                        help="refresh pinned SDK links in README.md and docs before checking")
    args = parser.parse_args()
    try:
        errors = check(ROOT, sdk_revision(), sync=args.sync_sdk_links)
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        parser.error(str(error))
    if errors:
        print("\n".join(errors))
        sys.exit(1)
    print("Repository Markdown links and images: OK")
