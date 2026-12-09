"""Exercise the actual launch-wait helper with a scripted EE bus timer and worker."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
helper = (root / 'include/handoffwait.h').read_text()
helper = '\n'.join(line for line in helper.splitlines() if not line.startswith('#include'))
program = r'''
#include <cassert>
using u64 = unsigned long long;
constexpr u64 kBUSCLK = 147456000;
static u64 now, done;
static unsigned sleeps, frames;
static u64 GetTimerSystemTime() { return now; }
static void DelayThread(int us) {
    assert(us == 1000);
    now += kBUSCLK / 1000;
    ++sleeps;
}
static bool pending() { return now < done; }
static void pump() { ++frames; }
static void slowPump() { ++frames; now += 20 * (kBUSCLK / 1000); }
@HELPER@
int main() {
    now = done = sleeps = frames = 0;
    handoffWaitWhile(pending, 10000, pump);
    assert(!sleeps && !frames);
    done = 7 * (kBUSCLK / 1000);
    handoffWaitWhile(pending, 10000, pump);
    assert(sleeps == 7 && frames == 7 && !pending());
    now = sleeps = frames = 0;
    done = 20000ull * (kBUSCLK / 1000);
    handoffWaitWhile(pending, 1000, pump);
    assert(sleeps == 1000 && frames == 1000 && pending());
    now = sleeps = frames = 0;
    handoffWaitWhile(pending, 6000, slowPump);
    assert(now >= 6000 * (kBUSCLK / 1000) && now < 6021 * (kBUSCLK / 1000));
    assert(sleeps == frames);
    now = sleeps = frames = 0;
    handoffWaitWhile(pending, 1500, nullptr);
    assert(sleeps == 1500 && !frames);
}
'''.replace('@HELPER@', helper)

with tempfile.TemporaryDirectory() as tmp:
    source = Path(tmp) / 'handoff.cpp'
    exe = Path(tmp) / 'handoff'
    source.write_text(program)
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', str(source), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

opl = (root / 'src/app/opl.cpp').read_text()
for start in ('void deinitEx(', 'static void deinitWithTransition('):
    body = opl[opl.index(start):]
    body = body[:body.index('\n}\n')]
    ordered = ('cacheShutdownArtLoads();', 'bgmQuiesce();', 'drainHandoffIo();',
               'cacheEnd(gDeinitTerminal, guiPumpHandoffFrame)', 'guiRenderHandoffStep(3, 2);',
               'guiEnd();', 'thmEnd();', 'rmEnd();')
    assert [body.index(s) for s in ordered] == sorted(body.index(s) for s in ordered)
assert 'ioBlockOpsTimed(1, 0);' in opl
gui = (root / 'src/ui/gui.cpp').read_text()
assert 'PollSema(lockSema_) < 0' in gui
print('PASS: bounded, cooperative launch waits; both teardown paths retain their order')
