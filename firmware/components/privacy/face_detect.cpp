#include "privacy_internal.h"

#include "human_face_detect.hpp"
#include "esp_heap_caps.h"
#include "sdkconfig.h"

#include <stdio.h>
#include <string.h>

/* Only the privacy worker calls these, so no lock is needed. */
static HumanFaceDetect *detector;
static int model_type = CONFIG_DEFAULT_HUMAN_FACE_DETECT_MODEL;
/* While a model loads, only plain mallocs this small may use internal RAM. */
#define LOAD_ALWAYS_INTERNAL 64

/* Index is HumanFaceDetect::model_type_t. */
static const struct {
    const char *name;
    bool flashed;
} MODELS[] = {
#if CONFIG_FLASH_HUMAN_FACE_DETECT_MSRMNP_S8_V1
    {"msr_s8_v1+mnp_s8_v1", true},
#else
    {"msr_s8_v1+mnp_s8_v1", false},
#endif
#if CONFIG_FLASH_ESPDET_PICO_224_224_FACE
    {"espdet_pico_224_224_face", true},
#else
    {"espdet_pico_224_224_face", false},
#endif
#if CONFIG_FLASH_ESPDET_PICO_416_416_FACE
    {"espdet_pico_416_416_face", true},
#else
    {"espdet_pico_416_416_face", false},
#endif
};

extern "C" const char *cambot_face_choose(const char *choice) {
    int want = -1;
    if (choice && strcmp(choice, "fast") == 0) {
        want = HumanFaceDetect::MSRMNP_S8_V1;
    } else if (choice && strcmp(choice, "accurate") == 0) {
        want = HumanFaceDetect::ESPDET_PICO_416_416_FACE;
    }
    if (!detector && want >= 0 && MODELS[want].flashed) {
        model_type = want;
    }
    return MODELS[model_type].name;
}

extern "C" esp_err_t cambot_face_load(void) {
    if (detector) {
        return ESP_OK;
    }
    /* lazy_load=false: load now, in the worker, so the first outbound frame
     * does not pay for it. Without C++ exceptions an allocation failure in
     * esp-dl aborts; the worker checks free PSRAM first.
     *
     * esp-dl's aligned allocations go to PSRAM (espdl_alloc.c). Its graph
     * also makes many small plain mallocs (C++ containers), which by default
     * land in internal RAM when 16 KB or less; send those to PSRAM too while
     * the model loads, then restore the build setting. Load only at boot:
     * a load while Wi-Fi and the recorder are busy can still briefly use up
     * internal RAM. */
    heap_caps_malloc_extmem_enable(LOAD_ALWAYS_INTERNAL);
    detector = new HumanFaceDetect(static_cast<HumanFaceDetect::model_type_t>(model_type), false);
    heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL);
    if (!detector) {
        return ESP_ERR_NO_MEM;
    }
    float thr = CONFIG_CAMBOT_PRIVACY_SCORE_PCT / 100.0f;
    detector->set_score_thr(thr, 0);
    if (model_type == HumanFaceDetect::MSRMNP_S8_V1) {
        detector->set_score_thr(thr, 1);
    }
    return ESP_OK;
}

extern "C" const char *cambot_face_model_name(void) {
    return MODELS[model_type].name;
}

extern "C" int cambot_face_detect(uint8_t *rgb, int w, int h, cambot_face_box_t *boxes, int max) {
    if (!detector || !rgb || w <= 0 || h <= 0) {
        return -1;
    }
    dl::image::img_t img = {};
    img.data = rgb;
    img.width = (uint16_t)w;
    img.height = (uint16_t)h;
    img.pix_type = dl::image::DL_IMAGE_PIX_TYPE_RGB888;
    std::list<dl::detect::result_t> &found = detector->run(img);
    int n = 0;
    for (auto &r : found) {
        if (r.box.size() < 4) {
            continue;
        }
        if (n >= max) {
            /* More faces than slots: the caller masks the whole frame. */
            return max + 1;
        }
        r.limit_box(w, h);
        boxes[n].x0 = r.box[0];
        boxes[n].y0 = r.box[1];
        boxes[n].x1 = r.box[2];
        boxes[n].y1 = r.box[3];
        boxes[n].score_pct = (int)(r.score * 100.0f);
        n++;
    }
    return n;
}
