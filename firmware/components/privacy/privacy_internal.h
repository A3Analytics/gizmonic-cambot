#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int x0, y0, x1, y1; /* pixels in the decoded frame, inclusive */
    int score_pct;
} cambot_face_box_t;

/* mask.c: RGB888 buffers are 16-byte aligned and live in PSRAM. */
/* turn: clockwise degrees (0, 90, 180 or 270) to turn the picture; w and h are
 * the turned size. Turning needs a width and height divisible by 8. */
esp_err_t cambot_mask_decode(const uint8_t *jpeg, size_t len, int turn, uint8_t **rgb, int *w, int *h);
void cambot_mask_rect(uint8_t *rgb, int w, int h, int x0, int y0, int x1, int y1, int cell);
void cambot_mask_face(uint8_t *rgb, int w, int h, const cambot_face_box_t *box, int pad_pct);
void cambot_mask_whole(uint8_t *rgb, int w, int h);
esp_err_t cambot_mask_encode(const uint8_t *rgb, int w, int h, int quality, uint8_t **jpeg, size_t *len);
void cambot_mask_free(void *buf);

/* face_detect.cpp */
esp_err_t cambot_face_load(void);
/* Returns the number of faces written (0..max), or -1 on failure. */
int cambot_face_detect(uint8_t *rgb, int w, int h, cambot_face_box_t *boxes, int max);
const char *cambot_face_model_name(void);
/* Before cambot_face_load(): "fast" (msr+mnp) or "accurate" (espdet 416).
 * A model not built into this image keeps the build default. Returns the
 * model name that will load. */
const char *cambot_face_choose(const char *choice);

#ifdef __cplusplus
}
#endif
