#ifndef __IOQUEUE_H
#define __IOQUEUE_H

// The IO worker: one thread draining a FIFO of typed requests through registered handlers.
// C++ only; C and legacy callers use the ioPutRequest()/ioBlockOps()/... functions in ioman.h, which
// forward to the single instance in src/ioman.cpp.

#include <kernel.h>
#include <time.h>
#include "ioman.h"
#include "opl.h" // IO_REQ_TYPE_COUNT

class IoQueue
{
public:
    static constexpr int kMaxHandlers = 64;

    constexpr IoQueue() = default;
    IoQueue(const IoQueue &) = delete;
    IoQueue &operator=(const IoQueue &) = delete;

    // Start (or restart after a refused autolaunch) the worker thread with an empty, open queue.
    void start();
    // Ask the worker to stop; it deletes its semaphores and pending requests on the way out.
    void stop();

    int registerHandler(int type, io_request_handler_t handler);
    // background: work nobody is waiting on (the PS1 disc-id slices). It runs like any other request, but it does not
    // raise the busy overlay or hold back Auto Start (hasForeground).
    int put(int type, void *data, const char *name = NULL, bool background = false);
    // As put(), but does nothing (and returns IO_OK) when an identical type+data request is waiting.
    int putUnlessWaiting(int type, void *data);
    // As put(), but right behind the request at the head (which may be running), ahead of every other queued one.
    int putFront(int type, void *data);
    // Launch/exit: refuse new requests, drop the queued ones that have not started, ask the running one to stop
    // (abortRequested) and wait up to timeoutMs for the worker to be idle. 1 = idle, 0 = still busy.
    int quiesce(int timeoutMs, void (*waitFrame)(const char *status));
    bool abortRequested() const { return abort_ != 0; }
    // What the worker runs now, for the HUD and DIAG.TXT. Returns its age in ms, -1 when idle.
    int describeCurrent(char *out, int size);
    // Names request types and data for describeCurrent (the app knows what a mode or an action is).
    void setDescriber(int (*describer)(int type, void *data, char *out, int size)) { describer_ = describer; }
    int pendingCount();
    bool hasPending() const { return head_ != NULL; }
    // Any queued or running request that is not background work. Two unsynchronised reads: display only.
    bool hasForeground() const { return queued_ > queuedBackground_; }
    int pending(int type) const;
    unsigned int total(int type) const;
    // Drain and block (or unblock) new requests; timeoutTicks < 0 waits unbounded.
    int blockOps(int block, int timeoutTicks);

    // ioPrintf serialisation, only while the worker runs.
    bool running() const { return workerRunning_ != 0; }
    void lockPrint() { WaitSema(printSema_); }
    void unlockPrint() { SignalSema(printSema_); }

    // Thread entry (the kernel wants a plain function pointer).
    static void workerEntry(void *arg);

private:
    struct Request
    {
        int type;
        void *data;
        const char *name; // a string literal or NULL (describer_ then names it)
        bool background;  // put(..., background): counted in queuedBackground_
        Request *next;
    };

    struct Handler
    {
        int type;
        io_request_handler_t handler;
    };

    io_request_handler_t findHandler(int type) const;
    void process(Request *req);
    void workerLoop();
    // Link a request at the tail. Caller holds endSema_ and has checked blocked_ and the handler.
    int appendLocked(int type, void *data, const char *name = NULL, bool background = false);
    // Caller holds endSema_: req is leaving the queue (done or dropped); keep the counters true.
    void unlinkedLocked(const Request *req);
    // Names a request: its own name, else describer_ (only when useDescriber: it reads the menu's pages), else generic.
    void describe(int type, void *data, const char *name, char *out, int size, bool useDescriber = true);

    // Circular request queue.
    Request *head_ = NULL;
    Request *tail_ = NULL;
    // The request the worker is executing (still linked at the head until it returns), or NULL.
    Request *volatile current_ = NULL;
    // What current_ is, copied when it starts so the GUI thread never reads a freed node.
    volatile int currentType_ = 0;
    void *volatile currentData_ = NULL;
    const char *volatile currentName_ = NULL;
    volatile clock_t currentSince_ = 0;
    int (*describer_)(int type, void *data, char *out, int size) = NULL;

    Handler handlers_[kMaxHandlers] = {};
    int handlerCount_ = 0;

    s32 threadId_ = 0;
    s32 procSema_ = 0;   // lock for tip processing
    s32 endSema_ = 0;    // lock for queue end
    s32 printSema_ = -1; // kept until the next start(): ioPrintf may still be inside it when the worker exits

    int terminate_ = 0;
    int blocked_ = 0;
    volatile int abort_ = 0; // a launch or exit asked the running request to stop (quiesce)
    // Requests linked in the queue (running one included), and how many of them are background work.
    volatile int queued_ = 0;
    volatile int queuedBackground_ = 0;
    int workerRunning_ = 0;

    // DIAGNOSTIC ONLY: per-type counters for the debug HUD; read unsynchronised from the GUI thread.
    int pendingByType_[IO_REQ_TYPE_COUNT] = {};
    unsigned int totalByType_[IO_REQ_TYPE_COUNT] = {};
};

#endif
