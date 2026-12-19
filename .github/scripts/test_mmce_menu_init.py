#!/usr/bin/env python3
"""Keep Manual MMCE activation off the GUI thread.

Starting mmceman is a whole-module operation. Its IOP ``__start`` takes the shared sio2man lock
before probing both card ports, and the EE-side loader holds its own semaphore through that start.
The menu must only enqueue this work when a disabled MMCE page is entered. This structural test
keeps the queue handoff, the worker body, and the duplicate-request latch together.
"""
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
MMCE = (ROOT / "src/sources/mmcesupport.cpp").read_text(encoding="utf-8")
MENU = (ROOT / "src/ui/menuitems.cpp").read_text(encoding="utf-8")
HEADER = (ROOT / "include/mmceint.h").read_text(encoding="utf-8")


def function(source: str, signature: str) -> str:
    start = source.index(signature)
    brace = source.index("{", start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


queue = function(MMCE, "int mmceQueueManualInit(")
deferred = function(MMCE, "static void mmceInitDeferredSlot(")
select = function(MENU, "static void itemExecSelect(")

# The blocking operations stay in the worker-only body.
init = function(MMCE, "void MmceSource::init(")
assert "gMmceSupport.loadModules();" in init
assert "slot->probePresence();" in init
assert "MMCESUPPORT Init (slot %d): mmceman load begin" in init
assert "MMCESUPPORT Init (slot %d): mmceman load end" in init

# The deferred action is the only menu-triggered caller, and it invokes the source callback on the
# IO worker. The callback remains the normal source init so automatic and manual initialization
# share exactly one state-reset/probe implementation.
assert "gsOf(itemList)->init(itemList);" in deferred
assert "gMmceSupport.loadModules();" not in deferred

# Manual activation queues a plain IO action, latches duplicates, and releases the latch on a queue error.
assert "manualInitPending[slot]" in queue
assert "ioPutRequest(IO_CUSTOM_SIMPLEACTION" in queue
assert "if (result != IO_OK)" in queue
assert "manualInitPending[slot] = 0;" in queue

# The GUI branch routes MMCE through the queue before it updates the visible menu. It must not contain
# the direct virtual init used by the other sources.
branch_start = select.index("} else if (isMmceMode(support->mode))")
branch_end = select.index("} else {", branch_start)
manual_branch = select[branch_start:branch_end]
assert "mmceQueueManualInit(support)" in manual_branch
assert "gsOf(support)->init(support);" not in manual_branch
assert manual_branch.index("mmceQueueManualInit(support)") < manual_branch.index("moduleUpdateMenuInternal")
assert "ioPutRequest(IO_MENU_UPDATE_DEFFERED, &support->mode);" in manual_branch

# The latch is part of the shared MMCE state and is reset after an IOP reset.
assert "manualInitPending[MMCE_MODE_COUNT] = {};" in HEADER
assert "gMmceSupport.manualInitPending[0] = 0;" in MMCE
assert "gMmceSupport.manualInitPending[1] = 0;" in MMCE

print("PASS: Manual MMCE startup queues loader/probe work and de-duplicates pending actions")
