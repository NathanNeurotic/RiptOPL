#ifndef __GUIQUEUE_H
#define __GUIQUEUE_H

#include <kernel.h>
#include "gui.h"

// FIFO of GUI updates posted by other threads (the IO worker) and applied on the GUI thread.
// Guarded by a binary semaphore; sema_ < 0 means "not created yet".
class DeferredOpQueue
{
public:
    void init();
    void shutdown();

    // The operation is its own queue link. Enqueue takes ownership and returns its serial.
    int enqueue(struct gui_update_t *op);
    void drain(void (*apply)(struct gui_update_t *));
    void cancel(gui_op_type_t type);

private:
    struct gui_update_t *head_ = NULL;
    struct gui_update_t *tail_ = NULL;
    s32 sema_ = -1;
    int scheduled_ = 0;
};

#endif
