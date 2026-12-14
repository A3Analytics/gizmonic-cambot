#include "cambot_keyframe.h"
#include "cambot_motion.h"

#include <stdio.h>

int main(void) {
    const uint8_t same[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    const uint8_t moved[8] = {255, 255, 255, 255, 255, 255, 255, 255};
    if (cambot_motion_milli(NULL, same, 8) != 0) {
        return 1;
    }
    if (cambot_motion_milli(same, same, 8) != 0) {
        return 1;
    }
    if (cambot_motion_milli(same, moved, 8) != 986) {
        fprintf(stderr, "motion %u\n", cambot_motion_milli(same, moved, 8));
        return 2;
    }
    if (!cambot_keyframe_due(false, 0, 0, false)) {
        return 3;
    }
    if (cambot_keyframe_due(true, 1000, 900, false)) {
        return 4;
    }
    if (!cambot_keyframe_due(true, 1500, 900, false)) {
        return 5;
    }
    if (cambot_keyframe_due(true, 1000, 0, false)) {
        return 6;
    }
    if (!cambot_keyframe_due(true, 1500, 0, false)) {
        return 7;
    }
    if (!cambot_keyframe_due(true, 0, 0, true)) {
        return 8;
    }
    /* The settings rule (I-1): 3 s with motion, 60 s without, motion >= 10. */
    const cambot_keyframe_rule_t rule = {.active_ms = 3000, .idle_ms = 60000, .motion_min = 10};
    if (!cambot_keyframe_due_rule(&rule, false, 0, 0, false) || !cambot_keyframe_due_rule(&rule, true, 0, 0, true)) {
        return 9;
    }
    if (cambot_keyframe_due_rule(&rule, true, 2999, 500, false) || !cambot_keyframe_due_rule(&rule, true, 3000, 10, false)) {
        return 10;
    }
    if (cambot_keyframe_due_rule(&rule, true, 59999, 9, false) || !cambot_keyframe_due_rule(&rule, true, 60000, 0, false)) {
        return 11;
    }
    const cambot_keyframe_rule_t never_idle = {.active_ms = 1000, .idle_ms = 0, .motion_min = 1};
    if (cambot_keyframe_due_rule(&never_idle, true, 86400000, 0, false) ||
        !cambot_keyframe_due_rule(&never_idle, true, 1000, 1, false)) {
        return 12;
    }
    /* No rule: the old fixed 1.5 s. */
    if (cambot_keyframe_due_rule(NULL, true, 1499, 0, false) || !cambot_keyframe_due_rule(NULL, true, 1500, 0, false)) {
        return 13;
    }
    return 0;
}
