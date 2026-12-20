#!/usr/bin/env python3
"""Regression checks for the README section boundary used by docs-sync.yml."""

from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[2]
README = (ROOT / "README.md").read_text(encoding="utf-8")
WORKFLOW = (ROOT / ".github/workflows/docs-sync.yml").read_text(encoding="utf-8")

EXTERNAL_TOOLS_PATTERN = re.compile(
    r"## External Tools & Services\n.*?"
    r"(?=\n(?:<details>\n<summary><strong>Acknowledgements</strong></summary>\n\n)?## |\Z)",
    re.DOTALL,
)


def replace_external_tools(text: str) -> str:
    return EXTERNAL_TOOLS_PATTERN.sub(
        "## External Tools & Services\n\nGENERATED EXTERNAL TOOLS",
        text,
        count=1,
    )


assert "external_tools_pattern" in WORKFLOW
assert "<summary><strong>Acknowledgements</strong></summary>" in WORKFLOW
assert README.count("<details>") == README.count("</details>")
assert "<details>\n<summary><strong>Acknowledgements</strong></summary>\n\n## Acknowledgements" in README

synced = replace_external_tools(README)
assert synced.count("<details>") == synced.count("</details>")
assert "<details>\n<summary><strong>Acknowledgements</strong></summary>\n\n## Acknowledgements" in synced

legacy = "## External Tools & Services\n\nold generated text\n## Acknowledgements\n\ncredits\n"
assert "## Acknowledgements" in replace_external_tools(legacy)

print("PASS: docs-sync preserves the Acknowledgements disclosure")
