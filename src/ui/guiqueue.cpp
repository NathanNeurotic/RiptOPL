// Deferred GUI operation queue. Split out of gui.cpp.

#include "include/opl.h"
#include "include/guiqueue.h"
#include "include/sema_lock.h"

#include <stdlib.h>

void DeferredOpQueue::init()
{
    head_ = NULL;
    tail_ = NULL;
    scheduled_ = 0;

    ee_sema_t sema;
    sema.init_count = 1;
    sema.max_count = 1;
    sema.option = 0;
    sema_ = CreateSema(&sema);
}

void DeferredOpQueue::shutdown()
{
    DeleteSema(sema_);
    sema_ = -1;
}

int DeferredOpQueue::enqueue(struct gui_update_t *op)
{
    if (!op)
        return -1;

    raii::SemaLock lock(sema_);
    op->next = NULL;
    if (tail_)
        tail_->next = op;
    else
        head_ = op;
    tail_ = op;
    return scheduled_++;
}

void DeferredOpQueue::drain(void (*apply)(struct gui_update_t *))
{
    raii::SemaLock lock(sema_);
    while (head_) {
        gui_update_t *op = head_;
        head_ = op->next;
        apply(op);
        free(op);
    }
    tail_ = NULL;
}

void DeferredOpQueue::cancel(gui_op_type_t type)
{
    raii::SemaLock lock(sema_);
    gui_update_t *prev = NULL;
    gui_update_t *cur = head_;
    while (cur) {
        gui_update_t *next = cur->next;
        if (cur->type == type) {
            if (prev)
                prev->next = next;
            else
                head_ = next;
            if (tail_ == cur)
                tail_ = prev;
            free(cur);
        } else {
            prev = cur;
        }
        cur = next;
    }
}
