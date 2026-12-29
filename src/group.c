/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "group.h"

bool ngc_policy_valid(const struct ngc_policy *p)
{
    if (p == NULL || p->count == 0 || p->count > NGC_MAX_GROUP ||
        p->reset_ms == 0 || p->max_gap_ms == 0)
        return false;

    unsigned last_group = 0;
    bool have_time = false;
    bool have_charge = false;
    uint64_t last_time = 0;
    unsigned last_charge = NGC_CHARGE_FULL;

    for (size_t i = 0; i < p->count; ++i) {
        const struct ngc_rule *r = &p->rules[i];
        if (r->group <= last_group || r->group > NGC_MAX_GROUP ||
            (!r->use_time && !r->use_charge))
            return false;
        if (r->use_time) {
            if (have_time && r->time_ms < last_time)
                return false;
            last_time = r->time_ms;
            have_time = true;
        }
        if (r->use_charge) {
            if (r->charge_centi > NGC_CHARGE_FULL ||
                (have_charge && r->charge_centi > last_charge))
                return false;
            last_charge = r->charge_centi;
            have_charge = true;
        }
        last_group = r->group;
    }
    return true;
}

bool ngc_group_init(struct ngc_group *state, const struct ngc_policy *policy)
{
    if (state == NULL || !ngc_policy_valid(policy))
        return false;
    /* Copy the policy; the caller can release its copy. */
    const struct ngc_group initial = { .policy = *policy, .initialised = true };
    *state = initial;
    return true;
}

static uint64_t add_saturating(uint64_t a, uint64_t b)
{
    return b > UINT64_MAX - a ? UINT64_MAX : a + b;
}

enum ngc_step ngc_group_step(struct ngc_group *s, uint64_t now_ms,
                            struct ngc_sample sample)
{
    if (s == NULL || !s->initialised || s->blocked)
        return NGC_STEP_ERROR;
    if (s->seen && now_ms < s->last_ms) {
        s->blocked = true;
        return NGC_STEP_ERROR;
    }
    if (sample.power != NGC_POWER_ONLINE && sample.power != NGC_POWER_BATTERY)
        sample.power = NGC_POWER_UNKNOWN;

    uint64_t delta = s->seen ? now_ms - s->last_ms : 0;
    bool adjacent = s->seen && delta <= s->policy.max_gap_ms &&
                    sample.power == s->last_power;
    s->seen = true;
    s->last_ms = now_ms;
    s->last_power = sample.power;

    if (sample.power == NGC_POWER_UNKNOWN) {
        s->online_ms = 0;
        return NGC_STEP_UNCHANGED;
    }

    s->known = true;
    if (sample.power == NGC_POWER_ONLINE) {
        if (!s->active)
            return NGC_STEP_UNCHANGED;
        s->online_ms = adjacent ? add_saturating(s->online_ms, delta) : 0;
        if (s->online_ms < s->policy.reset_ms)
            return NGC_STEP_UNCHANGED;
        s->current = 0;
        s->active = false;
        s->battery_ms = 0;
        s->online_ms = 0;
        return NGC_STEP_RESET;
    }

    /* A new or resumed battery observation invalidates the reset streak.
     * Credit only intervals bounded by consecutive fresh battery samples.
     * Do not infer the transition instant or the status of an unknown gap.
     */
    s->active = true;
    s->online_ms = 0;
    if (adjacent)
        s->battery_ms = add_saturating(s->battery_ms, delta);

    unsigned highest = s->current;
    bool valid_charge = sample.charge_valid &&
                        sample.charge_centi <= NGC_CHARGE_FULL;
    for (size_t i = 0; i < s->policy.count; ++i) {
        const struct ngc_rule *r = &s->policy.rules[i];
        if (r->group > highest &&
            ((r->use_time && s->battery_ms >= r->time_ms) ||
             (r->use_charge && valid_charge &&
              sample.charge_centi <= r->charge_centi)))
            highest = r->group;
    }
    if (highest == s->current)
        return NGC_STEP_UNCHANGED;
    s->current = highest;
    return NGC_STEP_RAISED;
}
