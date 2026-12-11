#pragma once

/* Has the scene changed since a frame the detector found clear?
 *
 * Faces are rare in a lab, and most frames barely differ from the one before.
 * A 32x24 grid of average brightness is enough to tell "nothing moved" from
 * "something entered": a person, even far away, changes several cells by far
 * more than sensor noise. The comparison is always against the last frame the
 * detector actually checked, not the previous frame, so slow drift (someone
 * edging into view) accumulates until it trips the threshold.
 *
 * Plain C with no ESP-IDF calls; tested on the host by test/host/c/test_scene.c. */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CAMBOT_SCENE_COLS 32
#define CAMBOT_SCENE_ROWS 24

typedef struct {
    uint8_t cell[CAMBOT_SCENE_ROWS][CAMBOT_SCENE_COLS];
} cambot_scene_grid_t;

/* Average luma of each cell of an RGB888 image. w and h must be at least the
 * grid size. */
void cambot_scene_grid(const uint8_t *rgb, int w, int h, cambot_scene_grid_t *out);

/* Largest difference between matching cells, 0..255. */
int cambot_scene_max_diff(const cambot_scene_grid_t *a, const cambot_scene_grid_t *b);

/* Decide whether a frame needs the detector.
 *   have_ref       a clear frame has been checked and stored as reference
 *   since_ref_ms   time since that reference was checked
 *   diff           cambot_scene_max_diff(reference, this frame)
 *   cell_max       largest cell change still counted as "unchanged"
 *   recheck_ms     run the detector at least this often even with no change */
bool cambot_scene_can_skip(bool have_ref, uint32_t since_ref_ms, int diff, int cell_max, uint32_t recheck_ms);

#ifdef __cplusplus
}
#endif
