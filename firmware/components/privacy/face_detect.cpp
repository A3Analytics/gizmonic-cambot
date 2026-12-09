#include "privacy_internal.h"

#include "human_face_detect.hpp"
#include "sdkconfig.h"

/* Only the privacy worker calls these, so no lock is needed. */
static HumanFaceDetect *detector;

extern "C" esp_err_t cambot_face_load(void) {
    if (detector) {
        return ESP_OK;
    }
    /* lazy_load=false: load now, in the worker, so the first outbound frame
     * does not pay for it. Without C++ exceptions an allocation failure in
     * esp-dl aborts; the worker checks free PSRAM first. */
    detector = new HumanFaceDetect(static_cast<HumanFaceDetect::model_type_t>(CONFIG_DEFAULT_HUMAN_FACE_DETECT_MODEL),
                                   false);
    if (!detector) {
        return ESP_ERR_NO_MEM;
    }
    float thr = CONFIG_CAMBOT_PRIVACY_SCORE_PCT / 100.0f;
    detector->set_score_thr(thr, 0);
#if CONFIG_HUMAN_FACE_DETECT_MSRMNP_S8_V1
    detector->set_score_thr(thr, 1);
#endif
    return ESP_OK;
}

extern "C" const char *cambot_face_model_name(void) {
#if CONFIG_HUMAN_FACE_DETECT_MSRMNP_S8_V1
    return "msr_s8_v1+mnp_s8_v1";
#elif CONFIG_ESPDET_PICO_224_224_FACE
    return "espdet_pico_224_224_face";
#elif CONFIG_ESPDET_PICO_416_416_FACE
    return "espdet_pico_416_416_face";
#else
    return "unknown";
#endif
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
