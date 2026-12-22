// The list of art requests waiting for the worker. Split out of texcache.cpp.
#include "include/opl.h"
#include "include/artqueue.h"

#include <kernel.h>

void ArtQueue::push(load_image_request_t *req)
{
    DIntr();
    req->next = head_;
    head_ = req;
    queued_++;
    EIntr();
}

load_image_request_t *ArtQueue::pop()
{
    load_image_request_t **best = NULL, *req = NULL;

    DIntr();
    for (load_image_request_t **at = &head_; !holdStarts_ && *at != NULL; at = &(*at)->next) {
        // A cover on an MMCE card is not started while a direction is held: it would keep the pad's bus (#340).
        if ((*at)->sio2 == ART_BUS_MMCE && navActive_)
            continue;
        if (best == NULL || (*at)->entry->rank <= (*best)->entry->rank)
            best = at;
    }
    if (best != NULL) {
        req = *best;
        *best = req->next;
        req->next = NULL;
        queued_--;
        current_ = req;
    }
    EIntr();

    return req;
}

load_image_request_t *ArtQueue::detach(bool (*drop)(const load_image_request_t *))
{
    load_image_request_t *out = NULL;

    DIntr();
    for (load_image_request_t **at = &head_; *at != NULL;) {
        load_image_request_t *req = *at;
        if (drop == NULL || drop(req)) {
            *at = req->next;
            req->next = out;
            out = req;
            queued_--;
        } else {
            at = &req->next;
        }
    }
    EIntr();

    return out;
}

void ArtQueue::release()
{
    current_ = NULL;
}

void ArtQueue::reset()
{
    head_ = NULL;
    current_ = NULL;
    queued_ = 0;
    navActive_ = 0;
    holdStarts_ = 0;
}
