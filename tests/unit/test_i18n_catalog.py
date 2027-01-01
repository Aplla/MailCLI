#!/usr/bin/env python3
"""Check that literal UI messages have complete translations."""

import ast
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
CATALOG = (ROOT / "src/i18n.c").read_text(encoding="utf-8")
STRING = r'"(?:\\.|[^"\\])*"'


def table(name, columns):
    body = CATALOG.split(f" {name}[] = {{", 1)[1].split("\n};", 1)[0]
    fields = r"\s*,\s*".join(f"({STRING})" for _ in range(columns))
    return [tuple(ast.literal_eval(value) for value in row)
            for row in re.findall(r"\{\s*" + fields + r"\s*\}", body, re.S)]


translations = table("translations", 3)
portuguese = dict(table("portuguese_translations", 2))
sources = {source for source, _, _ in translations}
format_specifier = re.compile(r"%(?:[-+ #0]*\d*(?:\.\d+)?(?:hh|h|ll|l|j|z|t|L)?[diuoxXfFeEgGaAcspn%])")


def arguments(text):
    return [item for item in format_specifier.findall(text) if item != "%%"]


seen = {}
for source, english, spanish in translations:
    if source in seen:
        assert seen[source] == (english, spanish), f"Conflicting translation: {source}"
    seen[source] = (english, spanish)
    assert arguments(source) == arguments(english) == arguments(spanish), source
for source, translated in portuguese.items():
    assert source in sources, f"Orphaned Portuguese translation: {source}"
    assert arguments(source) == arguments(translated), source

missing = set()
for path in (ROOT / "src").glob("*.c"):
    if path.name == "i18n.c":
        continue
    code = path.read_text(encoding="utf-8")
    for match in re.finditer(r"\b_\s*\(\s*(" + STRING + r")", code):
        source = ast.literal_eval(match.group(1))
        if source != "%s" and source not in sources:
            missing.add((path.name, source))
assert not missing, f"Untranslated messages: {sorted(missing)}"

for filename, function in (
    ("oauth.c", "set_error"),
    ("application.c", "set_error"),
    ("backup.c", "backup_error"),
    ("storage.c", "set_storage_failure"),
    ("storage.c", "record_storage_error"),
):
    code = (ROOT / "src" / filename).read_text(encoding="utf-8")
    pattern = rf"\b{function}\s*\([^;]*?({STRING})\s*\)"
    for match in re.finditer(pattern, code, re.S):
        source = ast.literal_eval(match.group(1))
        assert source in sources, (filename, source)

english_without_portuguese = {
    source for source, english, spanish in translations
    if source == english and source != spanish and source not in portuguese
}
assert not english_without_portuguese, (
    f"English messages without Portuguese translation: {sorted(english_without_portuguese)}")

with tempfile.TemporaryDirectory(prefix="mailcli-i18n-") as temporary:
    env = os.environ.copy()
    env.update(XDG_CONFIG_HOME=temporary, XDG_DATA_HOME=temporary, MAILCLI_UI="plain")
    binary = ROOT / "build/mailcli"
    for locale, expected, framed, diagnostic in (
        ("en_US", "GETTING STARTED", "JSON output for scripts", "JSON is available"),
        ("pt_BR", "INÍCIO", "Saída JSON para scripts", "JSON está disponível"),
        ("es_ES", "INICIO", "Salida JSON para scripts", "JSON está disponible"),
    ):
        subprocess.run([binary, "-l", locale], env=env, check=True,
                       capture_output=True, text=True)
        result = subprocess.run([binary, "--help"], env=env, check=True,
                                capture_output=True, text=True)
        assert expected in result.stdout, (locale, result.stdout)
        assert "╭" in result.stdout, (locale, result.stdout)
        unicode_env = dict(env, MAILCLI_UI="unicode")
        result = subprocess.run([binary, "--help"], env=unicode_env, check=True,
                                capture_output=True, text=True)
        assert framed in result.stdout, (locale, result.stdout)
        result = subprocess.run([binary, "--json", "--tui"], env=env,
                                capture_output=True, text=True)
        assert result.returncode == 2
        assert diagnostic in json.loads(result.stdout)["diagnostics"]

print("i18n catalog and CLI language tests passed")
