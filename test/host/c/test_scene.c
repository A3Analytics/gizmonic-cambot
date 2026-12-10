#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scene.h"

static int failures;
#define CHECK(x)                                                    \
    do {                                                            \
        if (!(x)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
            failures++;                                             \
        }                                                           \
    } while (0)

#define W 640
#define H 480

static void square(uint8_t *rgb, int x0, int y0, int size, uint8_t v) {
    for (int y = y0; y < y0 + size && y < H; y++) {
        for (int x = x0; x < x0 + size && x < W; x++) {
            uint8_t *p = rgb + ((size_t)y * W + x) * 3;
            p[0] = p[1] = p[2] = v;
        }
    }
}

int main(void) {
    cambot_scene_grid_t a, b;
    uint8_t *img = malloc(W * H * 3);
    memset(img, 100, W * H * 3);

    cambot_scene_grid(img, W, H, &a);
    CHECK(a.cell[0][0] == 99 || a.cell[0][0] == 100);
    cambot_scene_grid(img, W, H, &b);
    CHECK(cambot_scene_max_diff(&a, &b) == 0);

    /* Sensor noise of +-2 everywhere stays well under the default threshold of 12. */
    for (int i = 0; i < W * H * 3; i++) {
        img[i] = (uint8_t)(100 + (i % 5) - 2);
    }
    cambot_scene_grid(img, W, H, &b);
    CHECK(cambot_scene_max_diff(&a, &b) <= 3);

    /* A small dark face-sized patch far away (24 px, about one cell) is seen. */
    square(img, 500, 60, 24, 20);
    cambot_scene_grid(img, W, H, &b);
    CHECK(cambot_scene_max_diff(&a, &b) > 24);

    /* Skip rules. */
    CHECK(cambot_scene_can_skip(true, 100, 5, 12, 10000));
    CHECK(!cambot_scene_can_skip(false, 100, 0, 12, 10000)); /* no checked frame yet */
    CHECK(!cambot_scene_can_skip(true, 100, 13, 12, 10000)); /* changed */
    CHECK(!cambot_scene_can_skip(true, 10000, 0, 12, 10000)); /* time to recheck */

    /* Too small an image gives an empty grid instead of reading past it. */
    cambot_scene_grid(img, 8, 8, &b);
    CHECK(b.cell[0][0] == 0);

    free(img);
    if (failures) {
        fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    return 0;
}
