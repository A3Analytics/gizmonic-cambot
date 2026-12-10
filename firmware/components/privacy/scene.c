#include "scene.h"

#include <string.h>

void cambot_scene_grid(const uint8_t *rgb, int w, int h, cambot_scene_grid_t *out) {
    memset(out, 0, sizeof *out);
    if (!rgb || w < CAMBOT_SCENE_COLS || h < CAMBOT_SCENE_ROWS) {
        return;
    }
    for (int r = 0; r < CAMBOT_SCENE_ROWS; r++) {
        int y0 = r * h / CAMBOT_SCENE_ROWS, y1 = (r + 1) * h / CAMBOT_SCENE_ROWS;
        for (int c = 0; c < CAMBOT_SCENE_COLS; c++) {
            int x0 = c * w / CAMBOT_SCENE_COLS, x1 = (c + 1) * w / CAMBOT_SCENE_COLS;
            uint32_t sum = 0, n = 0;
            /* Every second pixel each way: plenty for an average, a quarter of the reads. */
            for (int y = y0; y < y1; y += 2) {
                const uint8_t *p = rgb + ((size_t)y * (size_t)w + (size_t)x0) * 3;
                for (int x = x0; x < x1; x += 2, p += 6) {
                    sum += (77u * p[0] + 150u * p[1] + 29u * p[2]) >> 8;
                    n++;
                }
            }
            out->cell[r][c] = (uint8_t)(n ? sum / n : 0);
        }
    }
}

int cambot_scene_max_diff(const cambot_scene_grid_t *a, const cambot_scene_grid_t *b) {
    int worst = 0;
    for (int r = 0; r < CAMBOT_SCENE_ROWS; r++) {
        for (int c = 0; c < CAMBOT_SCENE_COLS; c++) {
            int d = (int)a->cell[r][c] - (int)b->cell[r][c];
            d = d < 0 ? -d : d;
            worst = d > worst ? d : worst;
        }
    }
    return worst;
}

bool cambot_scene_can_skip(bool have_ref, uint32_t since_ref_ms, int diff, int cell_max, uint32_t recheck_ms) {
    return have_ref && since_ref_ms < recheck_ms && diff <= cell_max;
}
