/*
 * The copyright in this software is being made available under the 2-clauses
 * BSD License, included below. This software may be subject to other third
 * party and contributor rights, including patent rights, and no such rights
 * are granted under this license.
 *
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
 * opj_tile_fuzzer: drive decode paths the whole-image harnesses
 * (opj_decompress_fuzzer_J2K/JP2 with default parameters) never reach:
 * - the public tile-by-tile API loop (opj_read_tile_header /
 *   opj_decode_tile_data) with its distinct state machine and lifetime,
 * - decoder options never fuzzed: opj_decoder_set_strict_mode,
 *   opj_set_decoded_resolution_factor, cp_reduce > 0,
 *   opj_set_decoded_components (whole-image mode only; it must not be
 *   combined with opj_decode_tile_data),
 * - the worker-thread pool (opj_codec_set_threads > 0), which switches
 *   tcd/t1/dwt into their job-submitting paths in thread.c.
 *
 * Threat model: same as the existing decompress fuzzers — attacker
 * controlled codestream bytes cross the trust boundary at
 * opj_read_header / tile reading; the trailing 8 input bytes are harness
 * options and are stripped before the bytes are handed to the codec.
 * Expected bug classes: memory safety in tile-state transitions and
 * multi-threaded tile decode, integer overflows in reduced-resolution
 * setups, strict-mode rejection paths.
 *
 * Fuzzer-side bounds (not product behaviour): tile buffers are capped at
 * 64 MiB and the tile loop at 4096 iterations so pathological codestreams
 * cannot OOM/hang the harness; allocation beyond the cap stops the loop
 * instead of changing library behaviour.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "openjpeg.h"

typedef struct {
    const uint8_t* pabyData;
    size_t nCurPos;
    size_t nLength;
} MemFile;

static void ErrorCallback(const char * msg, void *)
{
    (void)msg;
}

static void WarningCallback(const char *, void *)
{
}

static void InfoCallback(const char *, void *)
{
}

static OPJ_SIZE_T ReadCallback(void* pBuffer, OPJ_SIZE_T nBytes,
                               void *pUserData)
{
    MemFile* memFile = (MemFile*)pUserData;
    if (memFile->nCurPos >= memFile->nLength) {
        return (OPJ_SIZE_T) - 1;
    }
    if (memFile->nCurPos + nBytes >= memFile->nLength ||
            memFile->nCurPos + nBytes < memFile->nCurPos) {
        size_t nToRead = memFile->nLength - memFile->nCurPos;
        memcpy(pBuffer, memFile->pabyData + memFile->nCurPos, nToRead);
        memFile->nCurPos = memFile->nLength;
        return nToRead;
    }
    if (nBytes == 0) {
        return (OPJ_SIZE_T) - 1;
    }
    memcpy(pBuffer, memFile->pabyData + memFile->nCurPos, nBytes);
    memFile->nCurPos += nBytes;
    return nBytes;
}

static OPJ_BOOL SeekCallback(OPJ_OFF_T nBytes, void * pUserData)
{
    MemFile* memFile = (MemFile*)pUserData;
    if (nBytes < 0 || (OPJ_SIZE_T)nBytes > memFile->nLength) {
        /* openjpeg probes beyond EOF; clamp instead of failing hard */
        memFile->nCurPos = memFile->nLength;
        return OPJ_TRUE;
    }
    memFile->nCurPos = (size_t)nBytes;
    return OPJ_TRUE;
}

static OPJ_OFF_T SkipCallback(OPJ_OFF_T nBytes, void * pUserData)
{
    MemFile* memFile = (MemFile*)pUserData;
    if ((OPJ_OFF_T)memFile->nCurPos + nBytes < 0) {
        return -1;
    }
    memFile->nCurPos += (size_t)nBytes;
    if (memFile->nCurPos > memFile->nLength) {
        memFile->nCurPos = memFile->nLength;
    }
    return nBytes;
}

/* Maximum harness-side allocation for one tile of decoded data. */
#define TILE_BUF_CAP ((OPJ_UINT32)(64u * 1024u * 1024u))
/* Maximum number of tiles decoded per input. */
#define TILE_LOOP_MAX 4096u

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *buf, size_t len)
{
    static const unsigned char jpc_header[] = {0xff, 0x4f};
    static const unsigned char jp2_box_jp[] = {0x6a, 0x50, 0x20, 0x20}; /* 'jP  ' */

    if (len < 16 + sizeof(jp2_box_jp) + 8) {
        return 0;
    }

    /* harness options live in the trailing 8 bytes; the codestream is
     * everything before them */
    const size_t cslen = len - 8;
    const uint8_t* opts = buf + cslen;
    const int threads    = opts[0] % 3;         /* 0..2 workers */
    const int strict     = opts[1] & 1;
    const int res_factor = opts[2] % 3;         /* 0..2 */
    const int reduce     = opts[3] % 3;         /* 0..2 */
    const int whole      = opts[4] & 1;         /* 1: opj_decode, 0: tile loop */
    const int sel_comp   = opts[5] & 1;         /* whole mode: restrict comps */
    (void)opts[6];
    (void)opts[7];

    OPJ_CODEC_FORMAT eCodecFormat;
    if (cslen >= sizeof(jpc_header) &&
            memcmp(buf, jpc_header, sizeof(jpc_header)) == 0) {
        eCodecFormat = OPJ_CODEC_J2K;
    } else if (cslen >= 4 + sizeof(jp2_box_jp) &&
               memcmp(buf + 4, jp2_box_jp, sizeof(jp2_box_jp)) == 0) {
        eCodecFormat = OPJ_CODEC_JP2;
    } else {
        return 0;
    }

    opj_codec_t* pCodec = opj_create_decompress(eCodecFormat);
    if (pCodec == NULL) {
        return 0;
    }
    opj_set_info_handler(pCodec, InfoCallback, NULL);
    opj_set_warning_handler(pCodec, WarningCallback, NULL);
    opj_set_error_handler(pCodec, ErrorCallback, NULL);

    opj_dparameters_t parameters;
    opj_set_default_decoder_parameters(&parameters);
    parameters.cp_reduce = (OPJ_UINT32)reduce;

    if (!opj_setup_decoder(pCodec, &parameters)) {
        opj_destroy_codec(pCodec);
        return 0;
    }
    if (threads > 0) {
        opj_codec_set_threads(pCodec, threads);
    }
    if (strict) {
        opj_decoder_set_strict_mode(pCodec, OPJ_TRUE);
    }

    MemFile memFile;
    memFile.pabyData = buf;
    memFile.nLength = cslen;
    memFile.nCurPos = 0;

    opj_stream_t *pStream = opj_stream_create(1024, OPJ_TRUE);
    if (pStream == NULL) {
        opj_destroy_codec(pCodec);
        return 0;
    }
    opj_stream_set_user_data_length(pStream, memFile.nLength);
    opj_stream_set_read_function(pStream, ReadCallback);
    opj_stream_set_seek_function(pStream, SeekCallback);
    opj_stream_set_skip_function(pStream, SkipCallback);
    opj_stream_set_user_data(pStream, &memFile, NULL);

    opj_image_t * psImage = NULL;
    if (!opj_read_header(pStream, pCodec, &psImage)) {
        opj_stream_destroy(pStream);
        opj_destroy_codec(pCodec);
        opj_image_destroy(psImage);
        return 0;
    }

    if (res_factor > 0) {
        opj_set_decoded_resolution_factor(pCodec, (OPJ_UINT32)res_factor);
    }

    if (whole) {
        /* whole-image path with the non-default decoder configuration */
        if (sel_comp && psImage->numcomps > 1) {
            OPJ_UINT32 idx = 1u % psImage->numcomps;
            opj_set_decoded_components(pCodec, 1u, &idx, OPJ_FALSE);
        }
        const OPJ_UINT32 width = psImage->x1 - psImage->x0;
        const OPJ_UINT32 height = psImage->y1 - psImage->y0;
        const OPJ_UINT32 wread = width > 512u ? 512u : width;
        const OPJ_UINT32 hread = height > 512u ? 512u : height;
        if (opj_set_decode_area(pCodec, psImage,
                                (OPJ_INT32)psImage->x0,
                                (OPJ_INT32)psImage->y0,
                                (OPJ_INT32)(psImage->x0 + wread),
                                (OPJ_INT32)(psImage->y0 + hread))) {
            opj_decode(pCodec, pStream, psImage);
        }
        opj_end_decompress(pCodec, pStream);
    } else {
        /* tile-by-tile state machine */
        for (OPJ_UINT32 i = 0; i < TILE_LOOP_MAX; ++i) {
            OPJ_UINT32 tile_index = 0;
            OPJ_UINT32 data_size = 0;
            OPJ_UINT32 nb_comps = 0;
            OPJ_INT32 tx0 = 0, ty0 = 0, tx1 = 0, ty1 = 0;
            OPJ_BOOL should_go_on = OPJ_FALSE;
            if (!opj_read_tile_header(pCodec, pStream, &tile_index,
                                      &data_size, &tx0, &ty0, &tx1, &ty1,
                                      &nb_comps, &should_go_on)) {
                break;
            }
            if (!should_go_on || data_size == 0) {
                break;
            }
            if (data_size > TILE_BUF_CAP) {
                /* harness bound: refuse absurd tile allocations */
                break;
            }
            OPJ_BYTE* tile_data = (OPJ_BYTE*)malloc(data_size);
            if (tile_data == NULL) {
                break;
            }
            opj_decode_tile_data(pCodec, tile_index, tile_data, data_size,
                                 pStream);
            free(tile_data);
        }
        opj_end_decompress(pCodec, pStream);
    }

    opj_image_destroy(psImage);
    opj_stream_destroy(pStream);
    opj_destroy_codec(pCodec);

    return 0;
}
