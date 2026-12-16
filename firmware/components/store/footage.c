#define _POSIX_C_SOURCE 200809L /* gmtime_r under -std=c11 on the host */

#include "cambot_footage.h"

#pragma GCC diagnostic ignored "-Wpragmas"
#pragma GCC diagnostic ignored "-Wformat-truncation"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "cambot_idx.h"

#define MINUTE_MS 60000ULL
#define HOUR_MS 3600000ULL
/* Frame times are whole seconds, several frames a second: a frame this close
 * is the one wanted, and no other file needs opening. */
#define CLOSE_MS 2000ULL
/* Re-dated files taken from one range. One per boot without a clock. */
#define REDATED_MAX 16
#define READ_RECORDS 56

/* A file pair: its path follows from its start and kind. */
typedef struct {
    uint64_t start_ms;
    bool redated;
} segment_t;

typedef struct {
    uint64_t t_ms;
    uint32_t offset;
    uint32_t length;
    uint16_t motion_milli;
} record_t;

/* Return false to stop reading the file. */
typedef bool (*record_fn)(const record_t *record, void *ctx);

static void note_error(cambot_footage_report_t *report, const char *path, int err) {
    if (report->errors++ == 0) {
        report->err = err ? err : EIO;
        snprintf(report->path, sizeof report->path, "%s", path);
    }
}

static bool absent(int err) {
    return err == ENOENT || err == ENOTDIR;
}

static void utc_of(uint64_t t_ms, struct tm *utc) {
    time_t sec = (time_t)(t_ms / 1000);
    gmtime_r(&sec, utc);
}

static void hour_path(char *dst, size_t cap, const char *rec, uint64_t t_ms) {
    struct tm utc;
    char tail[24];
    utc_of(t_ms, &utc);
    strftime(tail, sizeof tail, "%Y-%m-%d/%H", &utc);
    snprintf(dst, cap, "%s/%s", rec, tail);
}

static void segment_path(char *dst, size_t cap, const char *rec, segment_t seg, const char *ext) {
    struct tm utc;
    char tail[48];
    utc_of(seg.start_ms, &utc);
    strftime(tail, sizeof tail, "%Y-%m-%d/%H/%Y-%m-%dT%H-%M-%SZ", &utc);
    snprintf(dst, cap, "%s/%s%s.%s", rec, tail, seg.redated ? "-redated" : "", ext);
}

static bool read_at(FILE *idx, long record, record_t *out) {
    uint8_t raw[CAMBOT_IDX_SIZE];
    if (fseek(idx, record * CAMBOT_IDX_SIZE, SEEK_SET) != 0 || fread(raw, 1, sizeof raw, idx) != sizeof raw) {
        return false;
    }
    memcpy(&out->t_ms, raw, 8);
    memcpy(&out->offset, raw + 8, 4);
    memcpy(&out->length, raw + 12, 4);
    memcpy(&out->motion_milli, raw + 16, 2);
    return true;
}

static long record_count(FILE *idx) {
    if (fseek(idx, 0, SEEK_END) != 0) {
        return -1;
    }
    long size = ftell(idx);
    return size < 0 ? -1 : size / CAMBOT_IDX_SIZE;
}

/* NULL when the file is absent or cannot be opened (noted in the report). */
static FILE *open_idx(const char *rec, segment_t seg, char *path, size_t cap, cambot_footage_report_t *report) {
    segment_path(path, cap, rec, seg, "idx");
    errno = 0;
    FILE *idx = fopen(path, "rb");
    if (idx) {
        report->opened++;
    } else if (!absent(errno)) {
        note_error(report, path, errno);
    }
    return idx;
}

/* The records of one index file from since_ms on; all of them for a minute
 * file. Returns false when fn stopped it. */
static bool read_segment(const char *rec, segment_t seg, uint64_t since_ms, record_fn fn, void *ctx,
                         cambot_footage_report_t *report) {
    char path[CAMBOT_FOOTAGE_PATH];
    FILE *idx = open_idx(rec, seg, path, sizeof path, report);
    if (!idx) {
        return true;
    }
    long at = 0;
    if (seg.redated) {
        /* Can hold hours. One boot, one offset, so times only go up. */
        long low = 0, high = record_count(idx);
        bool ok = high >= 0;
        while (ok && low < high) {
            long mid = low + (high - low) / 2;
            record_t record = {0};
            ok = read_at(idx, mid, &record);
            if (record.t_ms < since_ms) {
                low = mid + 1;
            } else {
                high = mid;
            }
        }
        if (!ok) {
            note_error(report, path, errno);
            fclose(idx);
            return true;
        }
        at = low > 0 ? low - 1 : 0; /* the one before may be the nearest */
    }
    bool more = true;
    errno = 0;
    if (fseek(idx, at * CAMBOT_IDX_SIZE, SEEK_SET) != 0) {
        note_error(report, path, errno);
        fclose(idx);
        return true;
    }
    uint8_t raw[CAMBOT_IDX_SIZE * READ_RECORDS];
    while (more) {
        size_t got = fread(raw, 1, sizeof raw, idx);
        if (got < sizeof raw && ferror(idx)) {
            note_error(report, path, errno);
            fclose(idx);
            return true;
        }
        for (size_t i = 0; more && i + CAMBOT_IDX_SIZE <= got; i += CAMBOT_IDX_SIZE) {
            record_t record;
            memcpy(&record.t_ms, raw + i, 8);
            memcpy(&record.offset, raw + i + 8, 4);
            memcpy(&record.length, raw + i + 12, 4);
            memcpy(&record.motion_milli, raw + i + 16, 2);
            if (cambot_idx_dated(record.t_ms)) { /* else recorded before the clock was set */
                more = fn(&record, ctx);
            }
        }
        if (got < sizeof raw) {
            break;
        }
    }
    fclose(idx);
    return more;
}

/* Days since 1970-01-01 (proleptic Gregorian); timegm is not in newlib. */
static int64_t days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    int era = y / 400;
    int yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + doe - 719468;
}

/* The start of a re-dated index file, from its name; 0 for any other name. */
static uint64_t redated_start(const char *name) {
    int y, mo, d, h, mi, s, end = 0;
    if (sscanf(name, "%4d-%2d-%2dT%2d-%2d-%2dZ-redated.idx%n", &y, &mo, &d, &h, &mi, &s, &end) != 6 || end == 0 ||
        name[end] != '\0' || y < 1970 || mo < 1 || mo > 12 || d < 1) {
        return 0;
    }
    return (uint64_t)(days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s) * 1000;
}

static bool ends_before(const char *rec, segment_t seg, uint64_t t_ms, cambot_footage_report_t *report) {
    char path[CAMBOT_FOOTAGE_PATH];
    FILE *idx = open_idx(rec, seg, path, sizeof path, report);
    if (!idx) {
        return true;
    }
    record_t last = {0};
    long count = record_count(idx);
    bool ok = count == 0 || (count > 0 && read_at(idx, count - 1, &last));
    if (!ok) {
        note_error(report, path, errno);
    }
    fclose(idx);
    return !ok || count == 0 || last.t_ms < t_ms;
}

/* Re-dated files with frames between from_ms and to_ms, oldest first. */
static int find_redated(const char *rec, uint64_t from_ms, uint64_t to_ms, segment_t *out, int cap,
                        cambot_footage_report_t *report) {
    int count = 0;
    uint64_t back = CAMBOT_FOOTAGE_REDATED_HOURS * HOUR_MS;
    uint64_t hour = from_ms > back ? from_ms - back : 0;
    hour -= hour % HOUR_MS;
    for (; hour <= to_ms && count < cap; hour += HOUR_MS) {
        char path[CAMBOT_FOOTAGE_PATH];
        hour_path(path, sizeof path, rec, hour);
        errno = 0;
        DIR *dir = opendir(path);
        if (!dir) {
            if (!absent(errno)) {
                note_error(report, path, errno);
            }
            continue;
        }
        while (count < cap) {
            errno = 0;
            struct dirent *entry = readdir(dir);
            if (!entry) {
                if (errno != 0) {
                    note_error(report, path, errno);
                }
                break;
            }
            segment_t seg = {.start_ms = redated_start(entry->d_name), .redated = true};
            if (seg.start_ms == 0 || seg.start_ms > to_ms || ends_before(rec, seg, from_ms, report)) {
                continue;
            }
            int at = count++;
            while (at > 0 && out[at - 1].start_ms > seg.start_ms) {
                out[at] = out[at - 1];
                at--;
            }
            out[at] = seg;
        }
        closedir(dir);
    }
    return count;
}

/* ---- nearest ---- */

typedef struct {
    uint64_t when_ms;
    uint64_t gap;
    bool found;
    segment_t from;
    segment_t seg; /* being read */
    record_t record;
} nearest_t;

static bool consider(const record_t *record, void *ctx) {
    nearest_t *best = ctx;
    uint64_t gap =
        record->t_ms > best->when_ms ? record->t_ms - best->when_ms : best->when_ms - record->t_ms;
    if (record->length > 0 && (!best->found || gap < best->gap)) {
        best->found = true;
        best->gap = gap;
        best->from = best->seg;
        best->record = *record;
    }
    /* A re-dated file only goes up; past the time there is nothing nearer. */
    return !(best->seg.redated && record->t_ms > best->when_ms);
}

cambot_footage_result_t cambot_footage_nearest(const char *rec, uint64_t when_ms, uint64_t max_ms,
                                               cambot_footage_frame_t *frame, cambot_footage_report_t *report) {
    nearest_t best = {.when_ms = when_ms, .gap = max_ms};
    uint64_t minute = when_ms - when_ms % MINUTE_MS;
    memset(report, 0, sizeof *report);
    best.seg = (segment_t){.start_ms = minute};
    read_segment(rec, best.seg, 0, consider, &best, report);
    /* Then outward, while a file there could still hold a nearer frame. */
    for (uint64_t step = MINUTE_MS;; step += MINUTE_MS) {
        uint64_t before = when_ms - minute + (step - MINUTE_MS); /* to the end of that earlier file */
        uint64_t after = minute + step - when_ms;                /* to the start of that later file */
        bool done = true;
        if (before < best.gap && best.gap > CLOSE_MS && minute >= step) {
            best.seg = (segment_t){.start_ms = minute - step};
            read_segment(rec, best.seg, 0, consider, &best, report);
            done = false;
        }
        if (after <= best.gap && best.gap > CLOSE_MS) {
            best.seg = (segment_t){.start_ms = minute + step};
            read_segment(rec, best.seg, 0, consider, &best, report);
            done = false;
        }
        if (done) {
            break;
        }
    }
    if (best.gap > CLOSE_MS) {
        segment_t redated[REDATED_MAX];
        uint64_t from = when_ms > best.gap ? when_ms - best.gap : 0;
        int count = find_redated(rec, from, when_ms + best.gap, redated, REDATED_MAX, report);
        for (int i = 0; i < count; i++) {
            best.seg = redated[i];
            read_segment(rec, best.seg, when_ms, consider, &best, report);
        }
    }
    if (report->errors > 0 && !(best.found && best.gap <= CLOSE_MS)) {
        return CAMBOT_FOOTAGE_FAILED;
    }
    if (!best.found || best.gap > max_ms) {
        return CAMBOT_FOOTAGE_NONE;
    }
    segment_path(frame->mjpg, sizeof frame->mjpg, rec, best.from, "mjpg");
    frame->t_ms = best.record.t_ms;
    frame->offset = best.record.offset;
    frame->length = best.record.length;
    return CAMBOT_FOOTAGE_FOUND;
}

/* ---- ranges ---- */

typedef struct {
    uint64_t from_ms;
    uint64_t to_ms;
    cambot_footage_fn fn;
    void *ctx;
    cambot_footage_frame_t frame;
} range_t;

static bool in_range(const record_t *record, void *ctx) {
    range_t *range = ctx;
    if (record->t_ms < range->from_ms || record->t_ms > range->to_ms || record->length == 0) {
        return true;
    }
    range->frame.t_ms = record->t_ms;
    range->frame.offset = record->offset;
    range->frame.length = record->length;
    return range->fn(&range->frame, range->ctx);
}

static bool range_segment(const char *rec, segment_t seg, range_t *range, cambot_footage_report_t *report) {
    segment_path(range->frame.mjpg, sizeof range->frame.mjpg, rec, seg, "mjpg");
    return read_segment(rec, seg, range->from_ms, in_range, range, report);
}

void cambot_footage_each(const char *rec, uint64_t from_ms, uint64_t to_ms, cambot_footage_fn fn, void *ctx,
                         cambot_footage_report_t *report) {
    memset(report, 0, sizeof *report);
    if (to_ms < from_ms) {
        return;
    }
    range_t range = {.from_ms = from_ms, .to_ms = to_ms, .fn = fn, .ctx = ctx};
    segment_t redated[REDATED_MAX];
    int count = find_redated(rec, from_ms, to_ms, redated, REDATED_MAX, report);
    int next = 0;
    uint64_t minute = from_ms - from_ms % MINUTE_MS;
    uint64_t checked = UINT64_MAX; /* hour whose folder is known to exist */
    while (minute <= to_ms) {
        uint64_t hour = minute - minute % HOUR_MS;
        for (; next < count && redated[next].start_ms < minute + MINUTE_MS; next++) {
            if (!range_segment(rec, redated[next], &range, report)) {
                return;
            }
        }
        if (hour != checked) {
            char path[CAMBOT_FOOTAGE_PATH];
            struct stat st;
            hour_path(path, sizeof path, rec, hour);
            errno = 0;
            if (stat(path, &st) != 0 && absent(errno)) {
                minute = hour + HOUR_MS; /* nothing recorded that hour */
                continue;
            }
            checked = hour;
        }
        if (!range_segment(rec, (segment_t){.start_ms = minute}, &range, report)) {
            return;
        }
        minute += MINUTE_MS;
    }
    for (; next < count; next++) {
        if (!range_segment(rec, redated[next], &range, report)) {
            return;
        }
    }
}

/* ---- what is on the card ---- */

/* The start of a minute's index file, from its name; 0 for any other name. */
static uint64_t minute_start(const char *name) {
    int y, mo, d, h, mi, end = 0;
    if (sscanf(name, "%4d-%2d-%2dT%2d-%2d-00Z.idx%n", &y, &mo, &d, &h, &mi, &end) != 5 || end == 0 ||
        name[end] != '\0' || y < 1970 || mo < 1 || mo > 12 || d < 1) {
        return 0;
    }
    return (uint64_t)(days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60) * 1000;
}

/* Calls fn with each name in a folder. An absent folder is empty, not an error. */
static void each_name(const char *path, void (*fn)(const char *name, void *ctx), void *ctx,
                      cambot_footage_report_t *report) {
    errno = 0;
    DIR *dir = opendir(path);
    if (!dir) {
        if (!absent(errno)) {
            note_error(report, path, errno);
        }
        return;
    }
    while (true) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            if (errno != 0) {
                note_error(report, path, errno);
            }
            break;
        }
        fn(entry->d_name, ctx);
    }
    closedir(dir);
}

typedef struct {
    uint64_t hour_ms;
    uint64_t seen; /* bit n: minute n of the hour has video */
} hour_minutes_t;

static void mark_minute(const char *name, void *ctx) {
    hour_minutes_t *hour = ctx;
    uint64_t start = minute_start(name);
    if (start >= hour->hour_ms && start < hour->hour_ms + HOUR_MS) {
        hour->seen |= 1ULL << ((start - hour->hour_ms) / MINUTE_MS);
    }
}

/* The last frame's time in a re-dated file; its start when that fails. */
static uint64_t redated_end(const char *rec, segment_t seg, cambot_footage_report_t *report) {
    char path[CAMBOT_FOOTAGE_PATH];
    record_t last = {0};
    FILE *idx = open_idx(rec, seg, path, sizeof path, report);
    if (!idx) {
        return seg.start_ms;
    }
    long count = record_count(idx);
    bool ok = count > 0 && read_at(idx, count - 1, &last);
    fclose(idx);
    return ok && last.t_ms > seg.start_ms ? last.t_ms : seg.start_ms;
}

int cambot_footage_minutes(const char *rec, uint64_t from_ms, uint64_t to_ms, uint64_t *minutes, int cap,
                           cambot_footage_report_t *report) {
    memset(report, 0, sizeof *report);
    if (to_ms < from_ms) {
        return 0;
    }
    segment_t redated[REDATED_MAX];
    uint64_t ends[REDATED_MAX];
    int extra = find_redated(rec, from_ms, to_ms, redated, REDATED_MAX, report);
    for (int i = 0; i < extra; i++) {
        ends[i] = redated_end(rec, redated[i], report);
    }
    int count = 0;
    uint64_t first = from_ms - from_ms % MINUTE_MS;
    for (uint64_t hour = from_ms - from_ms % HOUR_MS; hour <= to_ms && count < cap; hour += HOUR_MS) {
        char path[CAMBOT_FOOTAGE_PATH];
        hour_minutes_t found = {.hour_ms = hour};
        hour_path(path, sizeof path, rec, hour);
        each_name(path, mark_minute, &found, report);
        for (int m = 0; m < 60 && count < cap; m++) {
            uint64_t minute = hour + (uint64_t)m * MINUTE_MS;
            bool have = (found.seen >> m) & 1;
            for (int i = 0; !have && i < extra; i++) {
                have = redated[i].start_ms < minute + MINUTE_MS && ends[i] >= minute;
            }
            if (have && minute >= first && minute <= to_ms) {
                minutes[count++] = minute;
            }
        }
    }
    return count;
}

typedef struct {
    uint64_t first_ms; /* start of out[0] */
    int count;         /* minutes in out */
    cambot_footage_minute_t *out;
} motion_t;

static bool add_motion(const record_t *record, void *ctx) {
    motion_t *motion = ctx;
    if (record->t_ms < motion->first_ms) {
        return true;
    }
    uint64_t at = (record->t_ms - motion->first_ms) / MINUTE_MS;
    if (at >= (uint64_t)motion->count) {
        return false; /* times only go up */
    }
    if (record->length > 0) {
        cambot_footage_minute_t *minute = &motion->out[at];
        minute->frames++;
        if (record->motion_milli > minute->motion_max) {
            minute->motion_max = record->motion_milli;
        }
    }
    return true;
}

int cambot_footage_motion(const char *rec, uint64_t from_ms, uint64_t to_ms, cambot_footage_minute_t *out, int cap,
                          void (*between)(void), cambot_footage_report_t *report) {
    memset(report, 0, sizeof *report);
    if (to_ms < from_ms || cap <= 0) {
        return 0;
    }
    uint64_t first = from_ms - from_ms % MINUTE_MS;
    uint64_t span = (to_ms - first) / MINUTE_MS + 1;
    motion_t motion = {.first_ms = first, .count = span < (uint64_t)cap ? (int)span : cap, .out = out};
    uint64_t end = first + (uint64_t)motion.count * MINUTE_MS - 1;
    for (int i = 0; i < motion.count; i++) {
        out[i] = (cambot_footage_minute_t){.minute_ms = first + (uint64_t)i * MINUTE_MS};
    }
    segment_t redated[REDATED_MAX];
    int extra = find_redated(rec, first, end, redated, REDATED_MAX, report);
    for (int i = 0; i < extra; i++) {
        read_segment(rec, redated[i], first, add_motion, &motion, report);
        if (between) {
            between();
        }
    }
    for (uint64_t hour = first - first % HOUR_MS; hour <= end; hour += HOUR_MS) {
        /* The listing says which files exist: opening an absent one makes
         * FATFS read the whole folder for nothing. */
        char path[CAMBOT_FOOTAGE_PATH];
        hour_minutes_t found = {.hour_ms = hour};
        hour_path(path, sizeof path, rec, hour);
        each_name(path, mark_minute, &found, report);
        for (int m = 0; m < 60; m++) {
            uint64_t minute = hour + (uint64_t)m * MINUTE_MS;
            if (((found.seen >> m) & 1) && minute >= first && minute <= end) {
                read_segment(rec, (segment_t){.start_ms = minute}, 0, add_motion, &motion, report);
                if (between) {
                    between();
                }
            }
        }
    }
    int count = 0;
    for (int i = 0; i < motion.count; i++) {
        if (out[i].frames > 0) {
            out[count++] = out[i];
        }
    }
    return count;
}

int cambot_footage_minute_json(char *dst, size_t cap, const cambot_footage_minute_t *minute) {
    struct tm utc;
    char stamp[32];
    unsigned milli = minute->motion_max > 1000 ? 1000 : minute->motion_max;
    utc_of(minute->minute_ms, &utc);
    strftime(stamp, sizeof stamp, "%Y-%m-%dT%H:%M:00.000Z", &utc);
    char motion[24] = "";
    if (minute->motion_max != CAMBOT_FOOTAGE_MOTION_UNKNOWN) {
        snprintf(motion, sizeof motion, ",\"motion_max\":%u.%03u", milli / 1000, milli % 1000);
    }
    int n = snprintf(dst, cap, "{\"minute\":\"%s\",\"frames\":%lu%s}", stamp, (unsigned long)minute->frames, motion);
    return n < 0 || (size_t)n >= cap ? -1 : n;
}

/* The smallest name of a fixed shape: a digit first and exactly len long. */
typedef struct {
    size_t len;
    char name[16];
} smallest_t;

static void keep_smallest(const char *name, void *ctx) {
    smallest_t *best = ctx;
    if (strlen(name) == best->len && name[0] >= '0' && name[0] <= '9' &&
        (best->name[0] == '\0' || strcmp(name, best->name) < 0)) {
        snprintf(best->name, sizeof best->name, "%s", name);
    }
}

static void keep_earliest(const char *name, void *ctx) {
    uint64_t *best = ctx;
    uint64_t start = minute_start(name);
    start = start ? start : redated_start(name);
    if (start && (*best == 0 || start < *best)) {
        *best = start;
    }
}

uint64_t cambot_footage_oldest(const char *rec, cambot_footage_report_t *report) {
    char path[CAMBOT_FOOTAGE_PATH];
    smallest_t day = {.len = 10}, hour = {.len = 2};
    uint64_t start = 0;
    memset(report, 0, sizeof *report);
    each_name(rec, keep_smallest, &day, report);
    if (day.name[0] == '\0') {
        return 0;
    }
    snprintf(path, sizeof path, "%s/%s", rec, day.name);
    each_name(path, keep_smallest, &hour, report);
    if (hour.name[0] == '\0') {
        return 0;
    }
    snprintf(path, sizeof path, "%s/%s/%s", rec, day.name, hour.name);
    each_name(path, keep_earliest, &start, report);
    return start;
}
