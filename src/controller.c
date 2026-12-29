/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "controller.h"

static enum ngc_controller_result block(struct ngc_controller *c,
                                        enum ngc_controller_fault reason)
{
    c->phase = NGC_CTRL_BLOCKED;
    c->fault = reason;
    return NGC_CTRL_ERROR;
}

void ngc_controller_close(struct ngc_controller *c)
{
    if (c == NULL) return;
    ngc_publish_close(&c->publisher);
    ngc_store_close(&c->store);
    *c = (struct ngc_controller)NGC_CONTROLLER_INITIALIZER;
}

static bool open_failed(struct ngc_controller *c, enum ngc_controller_fault reason)
{
    ngc_controller_close(c);
    (void)block(c, reason);
    return false;
}

bool ngc_controller_open(struct ngc_controller *c, const struct ngc_config *config,
                         int state_dir, int publish_dir, gid_t reader_gid,
                         bool allow_initialise, uint64_t readback_timeout_ms)
{
    if (c == NULL || c->phase != NGC_CTRL_CLOSED)
        return false;
    if (!ngc_state_config_valid(config) ||
        readback_timeout_ms == 0)
        return open_failed(c, NGC_CTRL_BAD_CONFIG);
    if (!ngc_store_open(&c->store, state_dir, config))
        return open_failed(c, NGC_CTRL_STORAGE);
    enum ngc_store_status loaded = ngc_store_load(&c->store, &c->state);
    if (loaded != NGC_STORE_OK && loaded != NGC_STORE_MISSING)
        return open_failed(c, NGC_CTRL_STORAGE);
    unsigned file_group;
    if (!ngc_publish_open(&c->publisher, publish_dir, reader_gid,
                          config->mode, &file_group))
        return open_failed(c, NGC_CTRL_PUBLICATION);
    if (loaded == NGC_STORE_MISSING) {
        if (!allow_initialise || file_group != 0 ||
            !ngc_group_init(&c->state, &config->policy))
            return open_failed(c, NGC_CTRL_RECONCILE);
    } else if (file_group != c->state.current) {
        return open_failed(c, NGC_CTRL_RECONCILE);
    }
    c->readback_timeout_ms = readback_timeout_ms;
    c->phase = NGC_CTRL_STARTUP;
    return true;
}

bool ngc_controller_tick(struct ngc_controller *c, uint64_t now_ms)
{
    if (c == NULL || c->phase == NGC_CTRL_CLOSED || c->phase == NGC_CTRL_BLOCKED)
        return false;
    if (c->seen_clock && now_ms < c->last_ms) {
        (void)block(c, NGC_CTRL_CLOCK);
        return false;
    }
    c->seen_clock = true;
    c->last_ms = now_ms;
    if (c->phase == NGC_CTRL_READBACK && now_ms >= c->deadline_ms) {
        (void)block(c, NGC_CTRL_TIMEOUT);
        return false;
    }
    return true;
}

static bool file_intact(struct ngc_controller *c)
{
    unsigned current = c->publisher.current;
    return ngc_publish_set(&c->publisher, current, current) == NGC_PUBLISH_UNCHANGED;
}

static bool persisted_changed(const struct ngc_group *a, const struct ngc_group *b)
{
    return a->active != b->active || a->current != b->current ||
           a->battery_ms != b->battery_ms;
}

enum ngc_controller_result ngc_controller_observe(struct ngc_controller *c,
                                                   uint64_t now_ms,
                                                   const struct ngc_nut_snapshot *snapshot)
{
    if (!ngc_controller_tick(c, now_ms))
        return NGC_CTRL_ERROR;
    if (!file_intact(c))
        return block(c, NGC_CTRL_PUBLICATION);
    if (snapshot != NULL && snapshot->published_group > NGC_MAX_GROUP)
        snapshot = NULL; /* not a valid complete observation */

    const struct ngc_sample unknown = {0};
    struct ngc_sample sample = snapshot == NULL ? unknown : snapshot->sample;
    const unsigned file_group = c->publisher.current;
    bool confirmed = false;

    if (c->phase == NGC_CTRL_STARTUP) {
        if (snapshot == NULL)
            return NGC_CTRL_WAIT_STARTUP;
        if (snapshot->published_group != file_group)
            return block(c, NGC_CTRL_RECONCILE);
        if (c->store.phase == NGC_STORE_EMPTY) {
            if (sample.power != NGC_POWER_ONLINE)
                return NGC_CTRL_WAIT_STARTUP;
            if (ngc_group_step(&c->state, now_ms, sample) != NGC_STEP_UNCHANGED ||
                !ngc_store_create_initial(&c->store, &c->state))
                return block(c, NGC_CTRL_STORAGE);
            c->confirmed_group = 0;
            c->phase = NGC_CTRL_READY;
            return NGC_CTRL_CHECKPOINTED;
        }
        /* Matching persisted state, file and server permits evaluation
         * from the first new observation; old timing is never restored. */
        c->confirmed_group = file_group;
        c->phase = NGC_CTRL_READY;
    } else if (c->phase == NGC_CTRL_READBACK) {
        if (snapshot == NULL || snapshot->published_group == c->previous_group) {
            (void)ngc_group_step(&c->state, now_ms, unknown);
            return NGC_CTRL_WAIT_READBACK;
        }
        if (snapshot->published_group != file_group)
            return block(c, NGC_CTRL_RECONCILE);
        c->confirmed_group = file_group;
        c->phase = NGC_CTRL_READY;
        confirmed = true;
    } else if (snapshot != NULL && snapshot->published_group != file_group) {
        return block(c, NGC_CTRL_RECONCILE);
    }

    struct ngc_group candidate = c->state;
    if (ngc_group_step(&candidate, now_ms, sample) == NGC_STEP_ERROR)
        return block(c, NGC_CTRL_CLOCK);
    bool changed = persisted_changed(&candidate, &c->state);
    bool publish = candidate.current != file_group;
    if (publish && now_ms > UINT64_MAX - c->readback_timeout_ms)
        return block(c, NGC_CTRL_CLOCK);
    if (changed && !ngc_store_save(&c->store, &candidate))
        return block(c, NGC_CTRL_STORAGE);
    c->state = candidate;
    if (publish) {
        /* No file mutation before durable acknowledgement. A failed
         * publication may leave state ahead of file, requiring reconciliation. */
        if (ngc_publish_set(&c->publisher, file_group, candidate.current) !=
            NGC_PUBLISH_WRITTEN)
            return block(c, NGC_CTRL_PUBLICATION);
        c->previous_group = file_group;
        c->deadline_ms = now_ms + c->readback_timeout_ms;
        c->phase = NGC_CTRL_READBACK;
        return NGC_CTRL_PUBLISHED;
    }
    if (confirmed)
        return NGC_CTRL_CONFIRMED;
    return changed ? NGC_CTRL_CHECKPOINTED : NGC_CTRL_UNCHANGED;
}
