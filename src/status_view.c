/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "status_view.h"

static uint64_t remaining(uint64_t threshold, uint64_t observed)
{
    return observed >= threshold ? 0 : threshold - observed;
}

bool ngc_status_project(const struct ngc_group *s, uint64_t now_ms,
                        struct ngc_status_view *out)
{
    if (s == NULL || out == NULL || !s->initialised ||
        !ngc_policy_valid(&s->policy) || (s->seen && now_ms < s->last_ms))
        return false;
    bool group_valid = s->current == 0;
    for (size_t i = 0; i < s->policy.count; ++i)
        if (s->policy.rules[i].group == s->current) group_valid = true;
    if (!group_valid ||
        (!s->active && (s->current != 0 || s->battery_ms != 0 || s->online_ms != 0)) ||
        (!s->known && s->active) ||
        (s->active && s->online_ms >= s->policy.reset_ms))
        return false;

    struct ngc_status_view v = {
        .state_known = s->known,
        .event_active = s->active,
        .current_group = s->current,
        .battery_ms = s->battery_ms,
        .online_ms = s->online_ms,
        .reset_ms = s->policy.reset_ms,
        .reset_remaining_ms = remaining(s->policy.reset_ms, s->online_ms),
        .age_known = s->seen
    };
    if (s->seen)
        v.age_ms = now_ms - s->last_ms;

    if (s->blocked)
        v.observation = NGC_STATUS_BLOCKED;
    else if (!s->seen)
        v.observation = NGC_STATUS_UNOBSERVED;
    else if (v.age_ms > s->policy.max_gap_ms)
        v.observation = NGC_STATUS_STALE;
    else if (s->last_power == NGC_POWER_ONLINE || s->last_power == NGC_POWER_BATTERY) {
        v.observation = NGC_STATUS_FRESH;
        v.power = s->last_power;
    } else
        v.observation = NGC_STATUS_UNKNOWN;

    v.battery_advancing = s->active && v.power == NGC_POWER_BATTERY;
    v.recovery_advancing = s->active && v.power == NGC_POWER_ONLINE;
    /* Do not offer a next rule inferred from an unknown starting group. */
    if (s->known) {
        for (size_t i = 0; i < s->policy.count; ++i) {
            const struct ngc_rule *r = &s->policy.rules[i];
            if (r->group <= s->current) continue;
            if (v.next_group == 0)
                v.next_group = r->group;
            if (r->use_time && v.next_time_group == 0) {
                v.next_time_group = r->group;
                v.next_time_ms = r->time_ms;
                v.time_remaining_ms = remaining(r->time_ms, s->battery_ms);
            }
            if (r->use_charge && v.next_charge_group == 0) {
                v.next_charge_group = r->group;
                v.next_charge_centi = r->charge_centi;
            }
        }
    }

    *out = v;
    return true;
}


bool ngc_status_policy_matches(const struct ngc_status_view *v,
                               const struct ngc_policy *policy)
{
    if (!v) return false;
    struct ngc_group g;
    struct ngc_status_view p;
    if (!ngc_group_init(&g, policy)) return false;
    g.known = v->state_known;
    g.active = v->event_active;
    g.current = v->current_group;
    g.battery_ms = v->battery_ms;
    g.online_ms = v->online_ms;
    if (!ngc_status_project(&g, 0, &p)) return false;
    return v->reset_ms == p.reset_ms && v->reset_remaining_ms == p.reset_remaining_ms &&
           v->next_group == p.next_group && v->next_time_group == p.next_time_group &&
           v->next_time_ms == p.next_time_ms && v->time_remaining_ms == p.time_remaining_ms &&
           v->next_charge_group == p.next_charge_group &&
           v->next_charge_centi == p.next_charge_centi;
}
