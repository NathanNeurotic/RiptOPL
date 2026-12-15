"""The drain before a launch or an exit goes ahead soon after the last I/O request is done.

IoQueue::blockOps waited in steps of delay(1), a NOP spin of about a quarter second: a launch whose
queue emptied just after a step began still waited out the rest of it, and the waiting thread kept
the CPU busy all the while (perf audit #803, SYS-05). The budgets callers pass stay in those steps
(LAUNCH_IO_DRAIN_TICKS and the rest), so a tick must still last about a quarter second.

This compiles IoQueue::blockOps (src/platform/ioman.cpp) on the host with a fake clock: delay(n)
costs n quarter seconds, as the spin did, and DelayThread costs what it asks for.
"""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
src = (root / 'src/platform/ioman.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')
start = src.index('int IoQueue::blockOps(int block, int timeoutTicks)\n{\n')
function = src[start:src.index('\n}\n', start) + 3]

with tempfile.TemporaryDirectory(prefix='io-drain-') as tmp:
    cpp = Path(tmp) / 'drain.cpp'
    cpp.write_text(r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#define IO_OK 0
typedef struct { int current_priority; } ee_thread_status_t;
static long long nowUs, idleAtUs; /* the queue holds requests until idleAtUs */
static int priority = 30, spins, sleeps;
static int GetThreadId(void) { return 7; }
static int ReferThreadStatus(int, ee_thread_status_t *status) { status->current_priority = priority; return 1; }
static int ChangeThreadPriority(int, int to) { priority = to; return 30; }
static void waited(void)
{
    assert(priority == 90); /* the I/O worker and everyone else go first meanwhile */
    if (nowUs > 3600LL * 1000 * 1000) {
        fprintf(stderr, "the drain never ended\n");
        abort();
    }
}
[[maybe_unused]] static void delay(int count) { spins += count; nowUs += 250000LL * count; waited(); }
[[maybe_unused]] static int DelayThread(int us) { ++sleeps; nowUs += us; waited(); return 0; }
class IoQueue
{
public:
    int blockOps(int block, int timeoutTicks);
    bool hasPending() const { return nowUs < idleAtUs; }
    int blocked_ = 0;
};
''' + function + r'''
static long long drain(long long idleAfterUs, int ticks)
{
    static IoQueue queue;
    nowUs = 0;
    idleAtUs = idleAfterUs;
    spins = sleeps = 0;
    queue.blocked_ = 0;
    queue.blockOps(1, ticks);
    assert(priority == 30 && queue.blocked_ == 1);
    return nowUs;
}
int main()
{
    /* The last request finishes 30 ms in: the launch goes ahead within a few ms of that, not a quarter second
       later, and the thread sleeps rather than spins. */
    long long took = drain(30 * 1000, 40);
    printf("idle after 30 ms: the drain took %lld ms (%d spins, %d sleeps)\n", took / 1000, spins, sleeps);
    assert(took >= 30 * 1000 && took <= 50 * 1000);
    assert(spins == 0);

    /* Nothing queued: no wait at all. */
    assert(drain(0, 40) == 0 && spins == 0 && sleeps == 0);

    /* A tick still lasts about a quarter second: an exit's 4 ticks give up after about 1 s, a launch's 40 after
       about 10 s, the HDD actions' 40 too. */
    took = drain(1LL << 40, 4);
    assert(took >= 1000 * 1000 && took <= 1100 * 1000);
    took = drain(1LL << 40, 40);
    assert(took >= 10 * 1000 * 1000 && took <= 11 * 1000 * 1000);

    /* 0 ticks: block new requests and do not wait (the menu's own frame-pumping wait follows). */
    assert(drain(1LL << 40, 0) == 0 && sleeps == 0);
    return 0;
}
''')
    exe = Path(tmp) / 'drain'
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-o', str(exe), str(cpp)], check=True)
    subprocess.run([str(exe)], check=True)
print('PASS: the I/O drain sleeps in short steps and keeps its quarter-second ticks')
