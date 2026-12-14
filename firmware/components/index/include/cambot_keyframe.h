#pragma once

#include <stdbool.h>
#include <stdint.h>

/* First frame, a robot mark, otherwise every 1.5 s. Kept for the host
 * mirror in host/cambot_index/keyframes.py. */
bool cambot_keyframe_due(bool have_last, int64_t elapsed_ms, uint16_t motion_milli, bool mark);

/* The indexing settings (I-1): a keyframe every active_ms while the scene
 * moves, every idle_ms while it does not (0: never), where "moves" means a
 * motion score of at least motion_min per mille. */
typedef struct {
    int64_t active_ms;
    int64_t idle_ms;
    uint16_t motion_min;
} cambot_keyframe_rule_t;

/* First frame and robot marks always; then motion_milli >= motion_min and
 * elapsed_ms >= active_ms, or elapsed_ms >= idle_ms when idle_ms > 0. */
bool cambot_keyframe_due_rule(const cambot_keyframe_rule_t *rule, bool have_last, int64_t elapsed_ms,
                              uint16_t motion_milli, bool mark);
