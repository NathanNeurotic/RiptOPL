"""Guard: the HTTP page must start out NOT enabled.

initSupport() (src/app/opl.cpp) calls a source's init() when it is Auto-start and `!enabled`, and the
menu offers "Start device" only while `!enabled`. HttpSource's constructor once set `enabled` to
MODE_FLAG_NO_UPDATE (4), so the page looked started from the first frame: init() never ran, the
endpoint stayed 0.0.0.0:0 and the list stayed empty while Test connection (which reads the typed
values) passed (#621). `enabled` must become 1 only inside init().
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[4]


def body(text, header):
    start = text.index(header)
    depth, i = 0, text.index("{", start)
    begin = i
    while True:
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[begin:i + 1]
        i += 1


def main():
    text = (ROOT / "src/sources/httpsupport.cpp").read_text()
    ctor = body(text, "HttpSource()")
    init = body(text, "void HttpSource::init(")
    failures = []
    if re.search(r"\benabled\s*=", ctor):
        failures.append("HttpSource() assigns `enabled`; the page must start disabled")
    if not re.search(r"\benabled\s*=\s*1\s*;", init):
        failures.append("HttpSource::init() no longer sets enabled = 1")
    if "httpSyncEndpoint()" not in init:
        failures.append("HttpSource::init() no longer sets the endpoint")
    for failure in failures:
        print("FAIL:", failure)
    if failures:
        return 1
    print("HTTP source starts disabled and init() enables it: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
