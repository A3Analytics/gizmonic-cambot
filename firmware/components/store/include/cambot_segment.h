#pragma once

/* Making a minute's files safe to append to after a restart.
 *
 * The recorder syncs the pictures and then the index every few seconds, so a
 * restart or a power cut normally leaves both readable. Appending trusts two
 * things about them that a cut can break: the index is whole 18-byte records
 * (a torn one shifts every record after it), and no record points past the
 * picture data (it would point into the next picture appended).
 *
 * Plain C on stdio, so host tests run it on real files. */

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t records;    /* whole, usable records left in the index */
    uint32_t dropped;    /* records that pointed past the picture data */
    uint32_t torn_bytes; /* bytes of a torn last record */
} cambot_segment_repair_t;

/* Cut a torn last record, and the records at the end that point past the
 * picture data, off the index file. Picture data without a record is left;
 * readers never look at it. Absent files are fine. Returns false on a card
 * error; the files must then not be appended to. */
bool cambot_segment_repair(const char *mjpg, const char *idx, cambot_segment_repair_t *report);
