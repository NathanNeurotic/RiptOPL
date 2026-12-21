// The art request FIFO. Split out of texcache.cpp.
#include "include/opl.h"
#include "include/artqueue.h"

#include <kernel.h>

void ArtQueue::push(load_image_request_t *req)
{
    int lane = req->tier < ART_QUEUE_LANES ? (int)req->tier : ART_QUEUE_LANES - 1;
    DIntr();
    req->tier = (unsigned char)lane;
    req->next = NULL;
    req->prev = tails_[lane];
    req->queueEpoch = epoch_;
    if (tails_[lane])
        tails_[lane]->next = req;
    else
        heads_[lane] = req;
    tails_[lane] = req;
    queued_++;
    EIntr();
}

void ArtQueue::pushFront(load_image_request_t *req)
{
    DIntr();
    req->tier = ART_TIER_PRIORITY;
    req->prev = NULL;
    req->next = heads_[ART_TIER_PRIORITY];
    req->queueEpoch = epoch_;
    if (heads_[ART_TIER_PRIORITY])
        heads_[ART_TIER_PRIORITY]->prev = req;
    else
        tails_[ART_TIER_PRIORITY] = req;
    heads_[ART_TIER_PRIORITY] = req;
    queued_++;
    EIntr();
}

void ArtQueue::promote(load_image_request_t *req)
{
    if (req == NULL)
        return;

    DIntr();
    // Guard against promoting the request the worker is already executing, or one already at lane 0 head.
    if (current_ != req && req->queueEpoch == epoch_ && (req->prev != NULL || req->tier != ART_TIER_PRIORITY)) {
        int oldLane = req->tier < ART_QUEUE_LANES ? (int)req->tier : ART_QUEUE_LANES - 1;
        load_image_request_t *prev = req->prev;
        load_image_request_t *next = req->next;

        if (prev)
            prev->next = next;
        else
            heads_[oldLane] = next;
        if (next)
            next->prev = prev;
        else
            tails_[oldLane] = prev;

        req->tier = ART_TIER_PRIORITY;
        req->prev = NULL;
        req->next = heads_[ART_TIER_PRIORITY];
        if (heads_[ART_TIER_PRIORITY])
            heads_[ART_TIER_PRIORITY]->prev = req;
        else
            tails_[ART_TIER_PRIORITY] = req;
        heads_[ART_TIER_PRIORITY] = req;
    }
    EIntr();
}

void ArtQueue::promoteVisible(load_image_request_t *req)
{
    if (req == NULL)
        return;
    DIntr();
    if (current_ != req && req->queueEpoch == epoch_) {
        int oldLane = req->tier < ART_QUEUE_LANES ? (int)req->tier : ART_QUEUE_LANES - 1;
        if (oldLane > ART_TIER_VISIBLE) {
            if (req->prev)
                req->prev->next = req->next;
            else
                heads_[oldLane] = req->next;
            if (req->next)
                req->next->prev = req->prev;
            else
                tails_[oldLane] = req->prev;
            req->tier = ART_TIER_VISIBLE;
            req->prev = NULL;
            req->next = heads_[ART_TIER_VISIBLE];
            if (heads_[ART_TIER_VISIBLE])
                heads_[ART_TIER_VISIBLE]->prev = req;
            else
                tails_[ART_TIER_VISIBLE] = req;
            heads_[ART_TIER_VISIBLE] = req;
        }
    }
    EIntr();
}


// Called ONLY by the worker.
load_image_request_t *ArtQueue::pop()
{
    load_image_request_t *req = NULL;

    DIntr();
    if (holdStarts_) {
        EIntr();
        return NULL;
    }

    int lane = 0;
    for (; lane < ART_QUEUE_LANES; lane++) {
        if (heads_[lane] != NULL) {
            req = heads_[lane];
            break;
        }
    }

    if (req) {
        // SIO2 DEFER. The head of the queue is a cover on the controller's own bus and the user is
        // holding a direction RIGHT NOW. Leave it queued so the next idle frame runs it.
        if (req->sio2 && navActive_) {
            EIntr();
            return NULL;
        }

        heads_[lane] = req->next;
        if (heads_[lane])
            heads_[lane]->prev = NULL;
        else
            tails_[lane] = NULL;
        req->next = NULL;
        req->prev = NULL;
        req->queueEpoch = 0;

        if (queued_ > 0)
            queued_--;
        // ACTIVE now means "owned by the worker", not "reading the device" -- a deliberate
        // widening. cacheHasPendingArt() gates background rescans and the per-game background
        // request, and it must stay true across a cancellation too, or a rescan slips in exactly
        // while the art lane is churning.
        active_++;
        current_ = req;
    }
    EIntr();

    return req;
}

// Take the WHOLE queue in one O(1) swap. The caller then walks and frees it with interrupts
// ENABLED -- which is why no canceller ever holds a bracket across a free().
load_image_request_t *ArtQueue::detachAll()
{
    load_image_request_t *list = NULL;
    load_image_request_t *tail = NULL;

    DIntr();
    for (int lane = 0; lane < ART_QUEUE_LANES; lane++) {
        if (heads_[lane] != NULL) {
            if (tail) {
                tail->next = heads_[lane];
                heads_[lane]->prev = tail;
            } else {
                list = heads_[lane];
            }
            tail = tails_[lane];
            heads_[lane] = NULL;
            tails_[lane] = NULL;
        }
    }
    queued_ = 0;
    if (++epoch_ == 0)
        epoch_ = 1;
    EIntr();

    return list;
}

void ArtQueue::release(load_image_request_t *req)
{
    DIntr();
    if (current_ == req)
        current_ = NULL;
    if (active_ > 0)
        active_--;
    EIntr();
}

void ArtQueue::reset()
{
    for (int lane = 0; lane < ART_QUEUE_LANES; lane++) {
        heads_[lane] = NULL;
        tails_[lane] = NULL;
    }
    current_ = NULL;
    if (++epoch_ == 0)
        epoch_ = 1;
    queued_ = 0;
    active_ = 0;
    navActive_ = 0;
    holdStarts_ = 0;
}

bool ArtQueue::hasForegroundPending() const
{
    bool pending = false;

    DIntr();
    load_image_request_t *cur = current_;
    if (cur != NULL && cur->tier < ART_TIER_SECONDARY) {
        pending = true;
    } else {
        for (int lane = 0; lane < ART_TIER_SECONDARY; lane++) {
            if (heads_[lane] != NULL) {
                pending = true;
                break;
            }
        }
    }
    EIntr();
    return pending;
}
