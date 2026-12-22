#!/usr/bin/env python3
"""Regression checks for the README section boundary used by docs-sync.yml."""

from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[2]
README = (ROOT / "README.md").read_text(encoding="utf-8")
WORKFLOW = (ROOT / ".github/workflows/docs-sync.yml").read_text(encoding="utf-8")

pattern_match = re.search(
    r"external_tools_pattern = \(\s*((?:r'[^']*'\s*)+)"
    r"\)",
    WORKFLOW,
    re.DOTALL,
)
assert pattern_match, "external_tools_pattern block missing from docs-sync.yml"
EXTERNAL_TOOLS_PATTERN = re.compile(
    "".join(re.findall(r"r'([^']*)'", pattern_match.group(1))),
    re.DOTALL,
)


def replace_external_tools(text: str) -> str:
    return EXTERNAL_TOOLS_PATTERN.sub(
        "## External Tools & Services\n\nGENERATED EXTERNAL TOOLS",
        text,
        count=1,
    )


assert "external_tools_pattern" in WORKFLOW
assert "<summary" in WORKFLOW and "Acknowledgements" in WORKFLOW
assert README.count("<details>") == README.count("</details>")
assert "<details>\n<summary><strong>Acknowledgements</strong></summary>\n\n## Acknowledgements" in README

synced = replace_external_tools(README)
assert synced.count("GENERATED EXTERNAL TOOLS") == 1
assert synced.count("<details>") == synced.count("</details>")
assert "<details>\n<summary><strong>Acknowledgements</strong></summary>\n\n## Acknowledgements" in synced

fixtures = {
    "legacy": "## External Tools & Services\n\nold generated text\n## Acknowledgements\n\ncredits\n",
    "details attributes": "## External Tools & Services\n\nold generated text\n<details open> \n\n<summary> <strong>Acknowledgements</strong> </summary>\n\n## Acknowledgements\n\ncredits\n</details>\n",
}
for name, fixture in fixtures.items():
    result = replace_external_tools(fixture)
    assert result.count("GENERATED EXTERNAL TOOLS") == 1, name
    assert "## Acknowledgements" in result, name
    if name == "details attributes":
        assert "<details open>" in result and "</details>" in result, name

print("PASS: docs-sync preserves the Acknowledgements disclosure")
