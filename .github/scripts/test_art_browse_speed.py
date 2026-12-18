"""Pin the #835 fixes: art that keeps up while browsing.

#835 (USB): covers arrive late while scrolling, and the last game's background stays on screen for a
moment after every switch. This file pins the parts of the fix that are source rules rather than
timings.

1. An ART folder listing finishes once started. The listing (artindex) is what answers a missing
   picture from RAM instead of a walk over the whole folder, and on a big USB folder it costs a few
   seconds once. It used to share the request's abortRequested flag, which every focus change sets,
   so each game change threw away a half-done listing and the next background began it again from the
   first entry. Only a launch and a cleared list, theme switch or remount may stop it (a removed
   device bumps the index generation). MX4SIO keeps the request's flag: its listing shares the pad's
   bus, so scrolling must still stop it.
"""
from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[2]
failures = []


def read(rel):
    return (root / rel).read_text(encoding='utf-8').replace('\r\n', '\n')


def function_text(source, where, signature):
    match = re.search(r'^' + re.escape(signature) + r'[^;{]*\)\s*\{', source, re.M)
    if match is None:
        failures.append('%s: %s...) not found' % (where, signature))
        return ''
    end = source.index('\n}', match.start())
    return source[match.start():end] + '\n}\n'


artload = read('src/gfx/artload.cpp')

# --- 1. The ART listing's own stop flag ---------------------------------------------------------
if 'artIndexSetAbortFlag(req->sio2 ? &req->abortRequested : &sArtSweepStop);' not in artload:
    failures.append('artload.cpp: the ART listing must stop on sArtSweepStop (on SIO2, on the request flag), '
                    'not on every focus change')
if re.search(r'artIndexSetAbortFlag\(&req->abortRequested\)', artload):
    failures.append('artload.cpp: the ART listing is tied to the request flag again -- a focus change throws '
                    'a half-done listing away (#835)')

for signature in ('void cacheShutdownArtLoads(', 'int cacheCancelPendingImageLoadsTimed('):
    body = function_text(artload, 'artload.cpp', signature)
    if body and 'sArtSweepStop = 1;' not in body:
        failures.append('artload.cpp: %s...) must stop an ART listing in progress (sArtSweepStop = 1)' % signature)

# A focus change must not stop a listing: neither stale-focus path may touch the flag.
for signature in ('static void artAbortStaleInFlight(', 'void cachePruneStaleFocusArt('):
    body = function_text(artload, 'artload.cpp', signature)
    if body and 'sArtSweepStop' in body:
        failures.append('artload.cpp: %s...) must not stop an ART listing -- a focus change is not a reason' % signature)
texcache = read('src/gfx/texcache.cpp')
if 'sArtSweepStop' in texcache:
    failures.append('texcache.cpp: "latest background wins" must not stop an ART listing')

# The reset comes before every early-out, so a cancel after it is never lost.
load = function_text(artload, 'artload.cpp', 'static void cacheLoadImage(')
if load:
    reset = load.find('sArtSweepStop = 0;')
    latch = load.find('if (gArtW.loadsCancelled)')
    abort = load.find('if (req->abortRequested)')
    if reset < 0 or latch < 0 or abort < 0 or not reset < latch < abort:
        failures.append('artload.cpp: cacheLoadImage must reset sArtSweepStop before its early-outs '
                        '(the launch latch and the abortRequested check)')

if failures:
    for failure in failures:
        print('FAIL', failure)
    sys.exit(1)
print('art browse speed: the ART listing runs to the end unless a launch, a cleared list or a removed device stops it')
