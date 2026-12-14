/*
 * Copyright (c) 2026, OpenJPEG contributors
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS `AS IS'
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * Non-regression test for pgxtoimage() with an image offset (-d) and
 * subsampling (-s): same reference grid and component size as the other
 * input formats.
 */

#include <stdio.h>
#include <stdlib.h>

#include "openjpeg.h"
#include "convert.h"

#define PGX_FILENAME "test_pgx_image_offset.pgx"
#define PGX_W 4
#define PGX_H 3

typedef struct {
    int x0, y0, dx, dy;
} test_case_t;

static int write_pgx(void)
{
    unsigned char data[PGX_W * PGX_H];
    FILE *f;
    int i;

    for (i = 0; i < PGX_W * PGX_H; i++) {
        data[i] = (unsigned char)(10 * (i + 1));
    }
    f = fopen(PGX_FILENAME, "wb");
    if (!f) {
        fprintf(stderr, "cannot create %s\n", PGX_FILENAME);
        return 0;
    }
    fprintf(f, "PG ML + 8 %d %d\n", PGX_W, PGX_H);
    if (fwrite(data, 1, sizeof(data), f) != sizeof(data)) {
        fclose(f);
        return 0;
    }
    fclose(f);
    return 1;
}

static int check_case(const test_case_t *tc)
{
    opj_cparameters_t parameters;
    opj_image_t *image;
    OPJ_UINT32 x1, y1;
    int i, ok = 1;

    opj_set_default_encoder_parameters(&parameters);
    parameters.image_offset_x0 = tc->x0;
    parameters.image_offset_y0 = tc->y0;
    parameters.subsampling_dx = tc->dx;
    parameters.subsampling_dy = tc->dy;

    image = pgxtoimage(PGX_FILENAME, &parameters);
    if (!image) {
        fprintf(stderr, "pgxtoimage() failed for -d %d,%d -s %d,%d\n",
                tc->x0, tc->y0, tc->dx, tc->dy);
        return 0;
    }

    x1 = (OPJ_UINT32)(tc->x0 + (PGX_W - 1) * tc->dx + 1);
    y1 = (OPJ_UINT32)(tc->y0 + (PGX_H - 1) * tc->dy + 1);
    if (image->x0 != (OPJ_UINT32)tc->x0 || image->y0 != (OPJ_UINT32)tc->y0 ||
            image->x1 != x1 || image->y1 != y1) {
        fprintf(stderr, "-d %d,%d -s %d,%d: got grid (%u,%u)-(%u,%u), "
                "expected (%d,%d)-(%u,%u)\n",
                tc->x0, tc->y0, tc->dx, tc->dy,
                image->x0, image->y0, image->x1, image->y1,
                tc->x0, tc->y0, x1, y1);
        ok = 0;
    }
    if (image->comps[0].w != PGX_W || image->comps[0].h != PGX_H) {
        fprintf(stderr, "-d %d,%d -s %d,%d: got component %ux%u, "
                "expected %dx%d\n",
                tc->x0, tc->y0, tc->dx, tc->dy,
                image->comps[0].w, image->comps[0].h, PGX_W, PGX_H);
        ok = 0;
    }
    for (i = 0; ok && i < PGX_W * PGX_H; i++) {
        if (image->comps[0].data[i] != 10 * (i + 1)) {
            fprintf(stderr, "-d %d,%d -s %d,%d: sample %d is %d, "
                    "expected %d\n",
                    tc->x0, tc->y0, tc->dx, tc->dy,
                    i, image->comps[0].data[i], 10 * (i + 1));
            ok = 0;
        }
    }

    opj_image_destroy(image);
    return ok;
}

int main(void)
{
    static const test_case_t test_cases[] = {
        { 0, 0, 1, 1 },
        { 0, 5, 1, 1 },
        { 5, 0, 1, 1 },
        { 4, 6, 2, 2 },
    };
    size_t i;
    int ok = 1;

    if (!write_pgx()) {
        return 1;
    }
    for (i = 0; i < sizeof(test_cases) / sizeof(test_cases[0]); i++) {
        if (!check_case(&test_cases[i])) {
            ok = 0;
        }
    }
    remove(PGX_FILENAME);

    if (!ok) {
        return 1;
    }
    printf("test_pgx_image_offset OK\n");
    return 0;
}
