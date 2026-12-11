#ifndef __GUIWAIT_H
#define __GUIWAIT_H

struct UIItem;

// Whether the worker accepted the request. Completion is tracked separately by the caller.
enum class DeferredIoStart { Submitted,
                             ArtworkBusy,
                             Rejected,
                             Cancelled };

// Hands a request to the I/O thread and keeps the GUI drawing until it clears `*flag`. The flag is a file-static int owned by the
// caller and `data` a file-static handler, so a late write by a still-blocked I/O thread after a timeout is harmless.
// A wait screen shows a progress bar while the total is above zero; the I/O worker updates the done count.
extern volatile int guiWaitBarTotal;
extern volatile int guiWaitBarDone;

class DeferredIoWait
{
public:
    // Wait behind a text screen showing `message`; timeoutMs > 0 bounds the wait (sets gLastDeferredTimedOut on expiry).
    DeferredIoWait(volatile int *flag, const char *message, int type, void *data, int timeoutMs,
                   bool (*updateStatus)(char *, int), bool updaterWait)
        : flag_(flag)
        , message_(message)
        , ui_(nullptr)
        , type_(type)
        , data_(data)
        , timeoutMs_(timeoutMs)
        , updateStatus_(updateStatus)
        , updaterWait_(updaterWait)
    {
    }
    // Wait behind a dialog (or the current screen when `ui` is NULL); unbounded.
    DeferredIoWait(int *flag, struct UIItem *ui, int type, void *data)
        : flag_(flag)
        , message_(nullptr)
        , ui_(ui)
        , type_(type)
        , data_(data)
        , timeoutMs_(0)
    {
    }
    DeferredIoStart run();
    // Queue the request right behind the running one (ioPutRequestFront) instead of at the tail.
    void putFront() { front_ = true; }

private:
    DeferredIoStart runWithMessage();
    DeferredIoStart runWithDialog();

    volatile int *flag_;
    const char *message_;
    struct UIItem *ui_;
    int type_;
    void *data_;
    int timeoutMs_;
    bool (*updateStatus_)(char *, int) = nullptr;
    bool updaterWait_ = false;
    bool front_ = false;
};

#endif
