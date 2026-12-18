/* Capture predicates for the A/V trace: a reference capture must carry at
   least two distinct 4-bit pen values, and the fraction of PCM samples at the
   documented mixer endpoints must stay under the software clip bound.
   Pure predicates only; the recorder prints the named assertion and refuses. */
#ifndef LYNX_CAPTURE_ASSERT_H
#define LYNX_CAPTURE_ASSERT_H

#include <stddef.h>
#include <stdint.h>

#include "lynxplosion.h"

typedef enum {
    CAPTURE_OK = 0,
    CAPTURE_FRAME_DEGENERATE = 1,
    CAPTURE_PCM_CLIPPED = 2,
    CAPTURE_FRAME_OVERSIZE = 3
} capture_problem;

enum {
    /* The documented S16 mixer interval: four +127 outputs reach +32512 and
       four -128 outputs reach -32768 (docs/audio.md). */
    CAPTURE_MIXER_MAX = 32512,
    CAPTURE_MIXER_MIN = -32768,
    /* Software policy: refuse when more than 1 in 1000 samples is clipped. */
    CAPTURE_CLIP_PERMILLE = 1
};

static inline const char *capture_problem_assertion(capture_problem problem)
{
    switch (problem) {
    case CAPTURE_FRAME_DEGENERATE:
        return "capture.frame.nondegenerate";
    case CAPTURE_FRAME_OVERSIZE:
        return "capture.frame.oversize";
    case CAPTURE_PCM_CLIPPED:
        return "capture.pcm.clip-bound";
    default:
        return "";
    }
}

/* Counts distinct pen nibbles across a complete frame. An empty frame
   (row_count 0) is a legitimate budget artifact and always passes. A row count
   that would read past capacity_bytes is refused rather than read. */
static inline capture_problem capture_frame_check(const uint8_t *pens, size_t row_count,
                                                  size_t capacity_bytes)
{
    unsigned seen = 0u;
    size_t bytes;
    if (pens == NULL || row_count == 0u) {
        return CAPTURE_OK;
    }
    if (row_count > capacity_bytes / (size_t)LYNX_FRAME_ROW_BYTES) {
        return CAPTURE_FRAME_OVERSIZE;
    }
    bytes = row_count * (size_t)LYNX_FRAME_ROW_BYTES;
    for (size_t i = 0u; i < bytes; i++) {
        seen |= 1u << (unsigned)(pens[i] & 0x0Fu);
        seen |= 1u << (unsigned)(pens[i] >> 4);
    }
    return (seen & (seen - 1u)) != 0u ? CAPTURE_OK : CAPTURE_FRAME_DEGENERATE;
}

/* Evaluates the clip bound over the accumulated capture plus the candidate
   batch, never per step: the scratch PCM span holds one frame. */
static inline capture_problem capture_pcm_check(const lynx_pcm_frame *accumulated,
                                                size_t accumulated_count,
                                                const lynx_pcm_frame *batch,
                                                size_t batch_count)
{
    const size_t total = accumulated_count + batch_count;
    size_t clipped = 0u;
    for (size_t i = 0u; i < accumulated_count; i++) {
        if (accumulated[i].left == CAPTURE_MIXER_MAX || accumulated[i].left == CAPTURE_MIXER_MIN ||
            accumulated[i].right == CAPTURE_MIXER_MAX ||
            accumulated[i].right == CAPTURE_MIXER_MIN) {
            clipped++;
        }
    }
    for (size_t i = 0u; i < batch_count; i++) {
        if (batch[i].left == CAPTURE_MIXER_MAX || batch[i].left == CAPTURE_MIXER_MIN ||
            batch[i].right == CAPTURE_MIXER_MAX || batch[i].right == CAPTURE_MIXER_MIN) {
            clipped++;
        }
    }
    if (total != 0u && clipped * (size_t)1000u > total * (size_t)CAPTURE_CLIP_PERMILLE) {
        return CAPTURE_PCM_CLIPPED;
    }
    return CAPTURE_OK;
}

#endif /* LYNX_CAPTURE_ASSERT_H */
