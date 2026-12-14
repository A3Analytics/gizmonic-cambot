#include "cambot_keyframe.h"

bool cambot_keyframe_due(bool have_last, int64_t elapsed_ms, uint16_t motion_milli, bool mark) {
    (void)motion_milli;
    if (mark || !have_last) {
        return true;
    }
    return elapsed_ms >= 1500;
}

bool cambot_keyframe_due_rule(const cambot_keyframe_rule_t *rule, bool have_last, int64_t elapsed_ms,
                              uint16_t motion_milli, bool mark) {
    if (mark || !have_last) {
        return true;
    }
    if (!rule) {
        return cambot_keyframe_due(have_last, elapsed_ms, motion_milli, mark);
    }
    if (motion_milli >= rule->motion_min && elapsed_ms >= rule->active_ms) {
        return true;
    }
    return rule->idle_ms > 0 && elapsed_ms >= rule->idle_ms;
}
