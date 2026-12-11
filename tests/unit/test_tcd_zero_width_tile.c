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
 * Regression test for integer division by zero in
 * opj_tcd_get_decoded_tile_size() when a subsampled component has zero width
 * (w == 0) and positive height (h > 0).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "openjpeg.h"

typedef struct {
    const unsigned char *data;
    size_t len;
    size_t pos;
} mem_stream_t;

static OPJ_SIZE_T mem_read(void *buf, OPJ_SIZE_T n, void *ud)
{
    mem_stream_t *m = (mem_stream_t *)ud;
    size_t avail;
    if (!m || n == 0) {
        return (OPJ_SIZE_T) - 1;
    }
    avail = m->len - m->pos;
    if (avail == 0) {
        return (OPJ_SIZE_T) - 1;
    }
    if ((size_t)n > avail) {
        n = (OPJ_SIZE_T)avail;
    }
    memcpy(buf, m->data + m->pos, (size_t)n);
    m->pos += (size_t)n;
    return n;
}

static OPJ_OFF_T mem_skip(OPJ_OFF_T n, void *ud)
{
    mem_stream_t *m = (mem_stream_t *)ud;
    size_t k;
    if (!m || n < 0) {
        return (OPJ_OFF_T) - 1;
    }
    k = (size_t)n;
    if (k > m->len - m->pos) {
        k = m->len - m->pos;
    }
    m->pos += k;
    return (OPJ_OFF_T)k;
}

static OPJ_BOOL mem_seek(OPJ_OFF_T n, void *ud)
{
    mem_stream_t *m = (mem_stream_t *)ud;
    if (!m || n < 0 || (unsigned long long)n > (unsigned long long)m->len) {
        return OPJ_FALSE;
    }
    m->pos = (size_t)n;
    return OPJ_TRUE;
}

static void mem_free(void *ud)
{
    free(ud);
}

static void quiet_callback(const char *msg, void *ud)
{
    (void)msg;
    (void)ud;
}

static int run_tile_header_case(const char *label,
                                const unsigned char *j2k,
                                size_t j2k_len,
                                OPJ_UINT32 expected_data_size,
                                OPJ_UINT32 expected_comps)
{
    opj_dparameters_t dp;
    opj_codec_t *codec = NULL;
    opj_stream_t *stream = NULL;
    opj_image_t *img = NULL;
    mem_stream_t *m = NULL;
    OPJ_UINT32 ti = 0, ds = 0xdeadbeefU, nc = 0;
    OPJ_INT32 x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    OPJ_BOOL go = OPJ_FALSE;
    int rc = 1;

    m = (mem_stream_t *)calloc(1, sizeof(*m));
    if (!m) {
        fprintf(stderr, "%s: calloc failed\n", label);
        return 1;
    }
    m->data = j2k;
    m->len = j2k_len;
    m->pos = 0;

    codec = opj_create_decompress(OPJ_CODEC_J2K);
    if (!codec) {
        fprintf(stderr, "%s: opj_create_decompress failed\n", label);
        free(m);
        return 1;
    }
    opj_set_info_handler(codec, quiet_callback, NULL);
    opj_set_warning_handler(codec, quiet_callback, NULL);
    opj_set_error_handler(codec, quiet_callback, NULL);

    opj_set_default_decoder_parameters(&dp);
    if (!opj_setup_decoder(codec, &dp)) {
        fprintf(stderr, "%s: opj_setup_decoder failed\n", label);
        opj_destroy_codec(codec);
        free(m);
        return 1;
    }

    stream = opj_stream_create(4096, OPJ_TRUE);
    if (!stream) {
        fprintf(stderr, "%s: opj_stream_create failed\n", label);
        opj_destroy_codec(codec);
        free(m);
        return 1;
    }
    opj_stream_set_read_function(stream, mem_read);
    opj_stream_set_skip_function(stream, mem_skip);
    opj_stream_set_seek_function(stream, mem_seek);
    opj_stream_set_user_data(stream, m, mem_free);
    opj_stream_set_user_data_length(stream, (OPJ_UINT64)j2k_len);

    if (!opj_read_header(stream, codec, &img)) {
        fprintf(stderr, "%s: opj_read_header failed\n", label);
        goto cleanup;
    }

    if (!opj_read_tile_header(codec, stream, &ti, &ds, &x0, &y0, &x1, &y1,
                              &nc, &go)) {
        fprintf(stderr, "%s: opj_read_tile_header failed\n", label);
        goto cleanup;
    }

    if (ds != expected_data_size || nc != expected_comps || !go) {
        fprintf(stderr,
                "%s: unexpected tile header (ds=%u expected %u, nc=%u expected %u, go=%d)\n",
                label, (unsigned)ds, (unsigned)expected_data_size,
                (unsigned)nc, (unsigned)expected_comps, (int)go);
        goto cleanup;
    }

    rc = 0;

cleanup:
    if (img) {
        opj_image_destroy(img);
    }
    opj_stream_destroy(stream);
    opj_destroy_codec(codec);
    return rc;
}

int main(void)
{
    /* Case 1: 1-component image with Xsiz=2, XOsiz=1, XRsiz=2 -> w=0, h=16. */
    static const unsigned char j2k_zero_w[] = {
        0xFF, 0x4F,                         /* SOC */
        0xFF, 0x51,                         /* SIZ */
        0x00, 0x29,                         /* Lsiz = 41 */
        0x00, 0x00,                         /* Rsiz */
        0x00, 0x00, 0x00, 0x02,             /* Xsiz  = 2 */
        0x00, 0x00, 0x00, 0x10,             /* Ysiz  = 16 */
        0x00, 0x00, 0x00, 0x01,             /* XOsiz = 1 */
        0x00, 0x00, 0x00, 0x00,             /* YOsiz = 0 */
        0x00, 0x00, 0x00, 0x02,             /* XTsiz = 2 */
        0x00, 0x00, 0x00, 0x10,             /* YTsiz = 16 */
        0x00, 0x00, 0x00, 0x00,             /* XTOsiz = 0 */
        0x00, 0x00, 0x00, 0x00,             /* YTOsiz = 0 */
        0x00, 0x01,                         /* Csiz = 1 */
        0x07, 0x02, 0x01,                   /* Ssiz=7, XRsiz=2, YRsiz=1 */
        0xFF, 0x52,                         /* COD */
        0x00, 0x0C,                         /* Lcod = 12 */
        0x00, 0x00, 0x00, 0x01, 0x00,       /* Scod, LRCP, layers=1, MCT=0 */
        0x00, 0x04, 0x04, 0x00, 0x00,       /* decomp=0, cblk 64x64, 5/3 */
        0xFF, 0x5C, 0x00, 0x04, 0x40, 0x40, /* QCD */
        0xFF, 0x90, 0x00, 0x0A,             /* SOT */
        0x00, 0x00, 0x00, 0x00, 0x00, 0x0E, /* Isot=0, Psot=14 */
        0x00, 0x01,                         /* TPsot=0, TNsot=1 */
        0xFF, 0x93,                         /* SOD */
        0xFF, 0xD9                          /* EOC */
    };

    /* Case 2: 2-component subsampled image (4:2:2-style) at odd XOsiz=1:
     * comp 0 (XRsiz=1): w=1, h=16 (16 bytes)
     * comp 1 (XRsiz=2): w=0, h=16 (0 bytes) -> total data_size = 16. */
    static const unsigned char j2k_subsampled_2comp[] = {
        0xFF, 0x4F,                         /* SOC */
        0xFF, 0x51,                         /* SIZ */
        0x00, 0x2C,                         /* Lsiz = 44 */
        0x00, 0x00,                         /* Rsiz */
        0x00, 0x00, 0x00, 0x02,             /* Xsiz  = 2 */
        0x00, 0x00, 0x00, 0x10,             /* Ysiz  = 16 */
        0x00, 0x00, 0x00, 0x01,             /* XOsiz = 1 */
        0x00, 0x00, 0x00, 0x00,             /* YOsiz = 0 */
        0x00, 0x00, 0x00, 0x02,             /* XTsiz = 2 */
        0x00, 0x00, 0x00, 0x10,             /* YTsiz = 16 */
        0x00, 0x00, 0x00, 0x00,             /* XTOsiz = 0 */
        0x00, 0x00, 0x00, 0x00,             /* YTOsiz = 0 */
        0x00, 0x02,                         /* Csiz = 2 */
        0x07, 0x01, 0x01,                   /* comp 0: 8-bit, XRsiz=1, YRsiz=1 */
        0x07, 0x02, 0x01,                   /* comp 1: 8-bit, XRsiz=2, YRsiz=1 */
        0xFF, 0x52,                         /* COD */
        0x00, 0x0C,                         /* Lcod = 12 */
        0x00, 0x00, 0x00, 0x01, 0x00,       /* Scod, LRCP, layers=1, MCT=0 */
        0x00, 0x04, 0x04, 0x00, 0x00,       /* decomp=0, cblk 64x64, 5/3 */
        0xFF, 0x5C, 0x00, 0x04, 0x40, 0x40, /* QCD */
        0xFF, 0x90, 0x00, 0x0A,             /* SOT */
        0x00, 0x00, 0x00, 0x00, 0x00, 0x0E, /* Isot=0, Psot=14 */
        0x00, 0x01,                         /* TPsot=0, TNsot=1 */
        0xFF, 0x93,                         /* SOD */
        0xFF, 0xD9                          /* EOC */
    };

    /* Case 3: Symmetric zero-height component: Ysiz=2, YOsiz=1, YRsiz=2 -> w=16, h=0. */
    static const unsigned char j2k_zero_h[] = {
        0xFF, 0x4F,                         /* SOC */
        0xFF, 0x51,                         /* SIZ */
        0x00, 0x29,                         /* Lsiz = 41 */
        0x00, 0x00,                         /* Rsiz */
        0x00, 0x00, 0x00, 0x10,             /* Xsiz  = 16 */
        0x00, 0x00, 0x00, 0x02,             /* Ysiz  = 2 */
        0x00, 0x00, 0x00, 0x00,             /* XOsiz = 0 */
        0x00, 0x00, 0x00, 0x01,             /* YOsiz = 1 */
        0x00, 0x00, 0x00, 0x10,             /* XTsiz = 16 */
        0x00, 0x00, 0x00, 0x02,             /* YTsiz = 2 */
        0x00, 0x00, 0x00, 0x00,             /* XTOsiz = 0 */
        0x00, 0x00, 0x00, 0x00,             /* YTOsiz = 0 */
        0x00, 0x01,                         /* Csiz = 1 */
        0x07, 0x01, 0x02,                   /* Ssiz=7, XRsiz=1, YRsiz=2 */
        0xFF, 0x52,                         /* COD */
        0x00, 0x0C,                         /* Lcod = 12 */
        0x00, 0x00, 0x00, 0x01, 0x00,       /* Scod, LRCP, layers=1, MCT=0 */
        0x00, 0x04, 0x04, 0x00, 0x00,       /* decomp=0, cblk 64x64, 5/3 */
        0xFF, 0x5C, 0x00, 0x04, 0x40, 0x40, /* QCD */
        0xFF, 0x90, 0x00, 0x0A,             /* SOT */
        0x00, 0x00, 0x00, 0x00, 0x00, 0x0E, /* Isot=0, Psot=14 */
        0x00, 0x01,                         /* TPsot=0, TNsot=1 */
        0xFF, 0x93,                         /* SOD */
        0xFF, 0xD9                          /* EOC */
    };

    if (run_tile_header_case("zero_width", j2k_zero_w, sizeof(j2k_zero_w), 0, 1) != 0) {
        return 1;
    }
    if (run_tile_header_case("subsampled_2comp", j2k_subsampled_2comp,
                             sizeof(j2k_subsampled_2comp), 16, 2) != 0) {
        return 1;
    }
    if (run_tile_header_case("zero_height", j2k_zero_h, sizeof(j2k_zero_h), 0, 1) != 0) {
        return 1;
    }
    return 0;
}
