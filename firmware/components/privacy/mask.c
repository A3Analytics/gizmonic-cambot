#include "privacy_internal.h"

#include <stdbool.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_jpeg_common.h"
#include "esp_jpeg_dec.h"
#include "esp_jpeg_enc.h"

/* Whole-frame fallback: 32 px cells leave the layout of the bench readable
 * and no face recognisable at VGA. */
#define WHOLE_CELL 32
/* A masked face is at most this many cells across. */
#define FACE_CELLS 4
#define FACE_CELL_MIN 8

static void *psram_aligned(size_t size) {
    return heap_caps_aligned_alloc(16, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

void cambot_mask_free(void *buf) {
    heap_caps_free(buf);
}

esp_err_t cambot_mask_decode(const uint8_t *jpeg, size_t len, int turn, uint8_t **rgb, int *w, int *h) {
    *rgb = NULL;
    jpeg_dec_config_t cfg = {
        .output_type = JPEG_PIXEL_FORMAT_RGB888,
        .rotate = turn == 90    ? JPEG_ROTATE_90D
                  : turn == 180 ? JPEG_ROTATE_180D
                  : turn == 270 ? JPEG_ROTATE_270D
                                : JPEG_ROTATE_0D,
    };
    jpeg_dec_handle_t dec = NULL;
    if (jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK) {
        return ESP_ERR_NO_MEM;
    }
    jpeg_dec_io_t io = {.inbuf = (uint8_t *)jpeg, .inbuf_len = (int)len};
    jpeg_dec_header_info_t info = {0};
    esp_err_t err = ESP_FAIL;
    if (jpeg_dec_parse_header(dec, &io, &info) == JPEG_ERR_OK && info.width > 0 && info.height > 0 &&
        info.width <= 2048 && info.height <= 2048) {
        size_t size = (size_t)info.width * info.height * 3;
        uint8_t *out = psram_aligned(size);
        if (!out) {
            err = ESP_ERR_NO_MEM;
        } else {
            io.outbuf = out;
            if (jpeg_dec_process(dec, &io) == JPEG_ERR_OK) {
                *rgb = out;
                bool side = turn == 90 || turn == 270;
                *w = side ? info.height : info.width;
                *h = side ? info.width : info.height;
                err = ESP_OK;
            } else {
                heap_caps_free(out);
            }
        }
    }
    jpeg_dec_close(dec);
    return err;
}

static int clampi(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Replace every cell of the rectangle with its mean colour. */
void cambot_mask_rect(uint8_t *rgb, int w, int h, int x0, int y0, int x1, int y1, int cell) {
    x0 = clampi(x0, 0, w - 1);
    x1 = clampi(x1, 0, w - 1);
    y0 = clampi(y0, 0, h - 1);
    y1 = clampi(y1, 0, h - 1);
    if (x1 < x0 || y1 < y0 || cell < 1) {
        return;
    }
    for (int cy = y0; cy <= y1; cy += cell) {
        int ey = cy + cell - 1 > y1 ? y1 : cy + cell - 1;
        for (int cx = x0; cx <= x1; cx += cell) {
            int ex = cx + cell - 1 > x1 ? x1 : cx + cell - 1;
            uint32_t sum[3] = {0, 0, 0};
            uint32_t n = 0;
            for (int y = cy; y <= ey; y++) {
                const uint8_t *p = rgb + ((size_t)y * w + cx) * 3;
                for (int x = cx; x <= ex; x++, p += 3) {
                    sum[0] += p[0];
                    sum[1] += p[1];
                    sum[2] += p[2];
                    n++;
                }
            }
            uint8_t mean[3] = {(uint8_t)(sum[0] / n), (uint8_t)(sum[1] / n), (uint8_t)(sum[2] / n)};
            for (int y = cy; y <= ey; y++) {
                uint8_t *p = rgb + ((size_t)y * w + cx) * 3;
                for (int x = cx; x <= ex; x++, p += 3) {
                    p[0] = mean[0];
                    p[1] = mean[1];
                    p[2] = mean[2];
                }
            }
        }
    }
}

void cambot_mask_face(uint8_t *rgb, int w, int h, const cambot_face_box_t *box, int pad_pct) {
    int bw = box->x1 - box->x0 + 1;
    int bh = box->y1 - box->y0 + 1;
    int px = bw * pad_pct / 100;
    int py = bh * pad_pct / 100;
    int x0 = box->x0 - px;
    int x1 = box->x1 + px;
    /* Hair and forehead sit above the detector's box more than chin below. */
    int y0 = box->y0 - py - py / 2;
    int y1 = box->y1 + py;
    int span = x1 - x0 + 1 > y1 - y0 + 1 ? x1 - x0 + 1 : y1 - y0 + 1;
    int cell = (span + FACE_CELLS - 1) / FACE_CELLS;
    if (cell < FACE_CELL_MIN) {
        cell = FACE_CELL_MIN;
    }
    cambot_mask_rect(rgb, w, h, x0, y0, x1, y1, cell);
}

void cambot_mask_whole(uint8_t *rgb, int w, int h) {
    cambot_mask_rect(rgb, w, h, 0, 0, w - 1, h - 1, WHOLE_CELL);
}

esp_err_t cambot_mask_encode(const uint8_t *rgb, int w, int h, int quality, uint8_t **jpeg, size_t *len) {
    *jpeg = NULL;
    *len = 0;
    jpeg_enc_config_t cfg = {
        .width = w,
        .height = h,
        .src_type = JPEG_PIXEL_FORMAT_RGB888,
        .subsampling = JPEG_SUBSAMPLE_420,
        .quality = (uint8_t)quality,
        .rotate = JPEG_ROTATE_0D,
        .task_enable = false,
    };
    jpeg_enc_handle_t enc = NULL;
    if (jpeg_enc_open(&cfg, &enc) != JPEG_ERR_OK) {
        return ESP_ERR_NO_MEM;
    }
    /* 4:2:0 is 1.5 bytes per pixel before compression; the output is far smaller. */
    int cap = w * h * 3 / 2;
    uint8_t *out = heap_caps_malloc((size_t)cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    esp_err_t err = ESP_ERR_NO_MEM;
    if (out) {
        int got = 0;
        if (jpeg_enc_process(enc, rgb, w * h * 3, out, cap, &got) == JPEG_ERR_OK && got > 0) {
            /* Shrink so a slow client does not hold 450 KB of PSRAM. */
            uint8_t *fit = heap_caps_realloc(out, (size_t)got, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            *jpeg = fit ? fit : out;
            *len = (size_t)got;
            err = ESP_OK;
        } else {
            heap_caps_free(out);
            err = ESP_FAIL;
        }
    }
    jpeg_enc_close(enc);
    return err;
}
