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
 * opj_compress_fuzzer: exercise the encode direction of OpenJPEG, which the
 * decode-only harnesses (opj_decompress_fuzzer_J2K/JP2) never reach.
 *
 * Threat model:
 * - Untrusted input: the fuzzer bytes stand in for attacker-influenced image
 *   content and encoder options, the same way application-controlled pixels,
 *   dimensions, precision and compression settings reach OpenJPEG's encoder
 *   in image pipelines and file-converters.
 * - Trust boundary: the public encoder API (opj_create_compress ->
 *   opj_setup_encoder -> opj_encoder_set_extra_options -> opj_codec_set_threads
 *   -> opj_start_compress -> opj_encode / opj_write_tile -> opj_end_compress).
 * - Attacker control: pixel values, component count/precision/signedness/
 *   subsampling, and the full opj_cparameters_t option matrix.
 * - Expected bug classes: heap overflows and integer overflows in the packet
 *   iterator (pi.c), tier-2 packet/marker writers (t2.c, j2k.c write_*),
 *   MCT (mct.c), ROI shift math, rate allocation (t1.c); leaks on encoder
 *   error paths; UB on float casts. The produced codestream is fed back
 *   through the decoder, which also reaches decode-side paths only found in
 *   MCT-marker streams (invert.c) and validates encoder output.
 *
 * No seed corpus or dictionary: every byte of the input maps directly to a
 * harness decision (no magic gates), so plain mutation reaches all entry
 * points within seconds; seeds/dictionaries add nothing by construction.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#include "openjpeg.h"

/* ---- in-memory output stream ------------------------------------- */

typedef struct {
    std::vector<uint8_t>* buf;
} OutMemFile;

static void ErrorCallback(const char* msg, void*)
{
    (void)msg;
}
static void WarningCallback(const char* msg, void*)
{
    (void)msg;
}
static void InfoCallback(const char* msg, void*)
{
    (void)msg;
}

static OPJ_SIZE_T WriteCallback(void* pOutBuffer, OPJ_SIZE_T nBytes,
                                void* pUserData)
{
    OutMemFile* f = (OutMemFile*)pUserData;
    const uint8_t* src = (const uint8_t*)pOutBuffer;
    f->buf->insert(f->buf->end(), src, src + nBytes);
    return nBytes;
}

static OPJ_OFF_T SkipOutCallback(OPJ_OFF_T nBytes, void* pUserData)
{
    OutMemFile* f = (OutMemFile*)pUserData;
    if (nBytes < 0 || f->buf->size() + (size_t)nBytes > (size_t)INT32_MAX) {
        return -1;
    }
    f->buf->resize(f->buf->size() + (size_t)nBytes, 0);
    return nBytes;
}

static OPJ_BOOL SeekOutCallback(OPJ_OFF_T nBytes, void* pUserData)
{
    OutMemFile* f = (OutMemFile*)pUserData;
    if (nBytes < 0 || (size_t)nBytes > (size_t)INT32_MAX) {
        return OPJ_FALSE;
    }
    if ((size_t)nBytes > f->buf->size()) {
        f->buf->resize((size_t)nBytes, 0);
    }
    return OPJ_TRUE;
}

/* ---- in-memory input stream (for the round-trip decode) ---------- */

typedef struct {
    const uint8_t* pabyData;
    size_t nCurPos;
    size_t nLength;
} MemFile;

static OPJ_SIZE_T ReadCallback(void* pBuffer, OPJ_SIZE_T nBytes,
                               void* pUserData)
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

static OPJ_BOOL SeekCallback(OPJ_OFF_T nBytes, void* pUserData)
{
    MemFile* memFile = (MemFile*)pUserData;
    if (nBytes < 0 || (size_t)nBytes > memFile->nLength) {
        /* openjpeg probes beyond EOF; clamp instead of failing hard */
        memFile->nCurPos = memFile->nLength;
        return OPJ_TRUE;
    }
    memFile->nCurPos = (size_t)nBytes;
    return OPJ_TRUE;
}

static OPJ_OFF_T SkipCallback(OPJ_OFF_T nBytes, void* pUserData)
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

/* ---- pixel pattern generator (deterministic from input bytes) ----- */

static OPJ_INT32 sample_value(const uint8_t* buf, size_t len, size_t off,
                              OPJ_UINT32 comp, OPJ_UINT32 prec, OPJ_UINT32 sgnd)
{
    if (len <= off) {
        off = 0;
    }
    OPJ_UINT32 v = buf[(off + comp * 37u) % (len - off)];
    v ^= (OPJ_UINT32)(comp * 0x5au);
    if (prec < 32u) {
        v &= (1u << prec) - 1u;
    }
    if (sgnd && prec >= 1u && (v & (1u << (prec - 1u)))) {
        v -= (1u << prec); /* two's complement */
    }
    return (OPJ_INT32) v;
}

static void fill_component(OPJ_INT32* data, OPJ_UINT32 w, OPJ_UINT32 h,
                           OPJ_UINT32 comp, const uint8_t* buf, size_t len,
                           OPJ_UINT32 prec, OPJ_UINT32 sgnd)
{
    for (OPJ_UINT32 j = 0; j < w * h; ++j) {
        data[j] = sample_value(buf, len, 16 + (size_t)(j % 251u), comp, prec,
                               sgnd);
    }
}

/* floor(log2(v)) */
static OPJ_UINT32 floor_log2(OPJ_UINT32 v)
{
    OPJ_UINT32 r = 0;
    while ((v >> 1u) != 0) {
        v >>= 1u;
        ++r;
    }
    return r;
}

/* ---- harness ------------------------------------------------------ */

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *buf, size_t len)
{
    if (len < 20) {
        return 0;
    }

    /* ---- option matrix (all fields bounded to cheap values) ---- */
    const int is_jp2 = buf[0] & 1;
    const OPJ_CODEC_FORMAT eCodecFormat =
        is_jp2 ? OPJ_CODEC_JP2 : OPJ_CODEC_J2K;
    OPJ_UINT32 numcomps = 1u + (OPJ_UINT32)(buf[1] & 3u);        /* 1..4 */
    OPJ_UINT32 w = 1u + (OPJ_UINT32)(buf[2] & 63u);              /* 1..64 */
    OPJ_UINT32 h = 1u + (OPJ_UINT32)(buf[3] & 63u);              /* 1..64 */
    OPJ_UINT32 prec = 8u + (OPJ_UINT32)(buf[4] & 7u);            /* 8..15 */
    OPJ_UINT32 sgnd = (OPJ_UINT32)(buf[4] >> 7) & 1u;
    OPJ_UINT32 numres_req = 1u + (OPJ_UINT32)(buf[5] & 7u);      /* 1..8 */
    int cblkw = 4 + (buf[6] % 3);                                 /* 4..6 */
    int cblkh = 4 + (buf[7] % 3);                                 /* 4..6 */
    int prog = buf[8] % 5;                                        /* LRCP..CPRL */
    int mct_req = (buf[9] >> 0) & 1;
    int irreversible = (buf[9] >> 1) & 1;
    int tiles = (buf[9] >> 2) & 1;
    int tile_entry = (buf[9] >> 3) & 1;
    int roundtrip = (buf[9] >> 4) & 1;
    int plt = (buf[9] >> 5) & 1;
    int tlm = (buf[9] >> 6) & 1;
    int tp_on = (buf[9] >> 7) & 1;
    int subsample = (buf[10] >> 0) & 1;
    int roi = (buf[10] >> 1) & 1;
    int roi_shift = 1 + (buf[10] >> 2) % 8;                       /* 1..8 */
    int use_rate = (buf[10] >> 5) & 1;
    int rate = 1 + buf[11] % 16;                                  /* 1..16 */
    int use_max_cs = (buf[10] >> 6) & 1;
    int reduce = buf[12] % 3;
    int threads = (buf[10] >> 7) & 1;
    /* buf[13..15] spare; pixel data starts at 16 */

    if (tile_entry) {
        subsample = 0; /* keep the tile buffer size formula simple */
    }

    const int dx = subsample ? 2 : 1;
    const int dy = dx;

    OPJ_UINT32 tdx = tiles ? ((w + 1u) / 2u) : w;
    OPJ_UINT32 tdy = tiles ? ((h + 1u) / 2u) : h;
    if (tdx == 0u) {
        tdx = 1u;
    }
    if (tdy == 0u) {
        tdy = 1u;
    }

    /* keep numresolution within the lib's minimum-size constraints */
    const OPJ_UINT32 max_dim = tiles ? (tdx > tdy ? tdx : tdy)
                                      : (w > h ? w : h);
    OPJ_UINT32 numres = numres_req;
    const OPJ_UINT32 numres_max = floor_log2(max_dim) + 1u;
    if (numres > numres_max) {
        numres = numres_max;
    }
    if (numres > 6u) {
        numres = 6u;
    }
    if (numres < 1u) {
        numres = 1u;
    }

    /* ---- image ---- */
    opj_image_cmptparm_t cmptparm[4];
    memset(&cmptparm, 0, sizeof(cmptparm));
    for (OPJ_UINT32 c = 0; c < numcomps; ++c) {
        cmptparm[c].dx = (OPJ_UINT32)dx;
        cmptparm[c].dy = (OPJ_UINT32)dy;
        cmptparm[c].w = w;
        cmptparm[c].h = h;
        cmptparm[c].x0 = 0;
        cmptparm[c].y0 = 0;
        cmptparm[c].prec = prec;
        cmptparm[c].bpp = prec;
        cmptparm[c].sgnd = sgnd;
    }
    const OPJ_COLOR_SPACE cs =
        (is_jp2 && numcomps >= 3u && mct_req) ? OPJ_CLRSPC_SRGB : OPJ_CLRSPC_GRAY;
    opj_image_t* image = opj_image_create(numcomps, cmptparm, cs);
    if (image == NULL) {
        return 0;
    }
    for (OPJ_UINT32 c = 0; c < numcomps; ++c) {
        fill_component(image->comps[c].data, image->comps[c].w,
                       image->comps[c].h, c, buf, len, prec, sgnd);
    }
    /* opj_image_create() does not set the image-level geometry; callers
     * must (as opj_compress does for raw input), otherwise a zero-size
     * image is an API violation */
    image->x0 = 0;
    image->y0 = 0;
    image->x1 = (OPJ_UINT32)dx * w;
    image->y1 = (OPJ_UINT32)dy * h;

    /* ---- encoder parameters ---- */
    opj_cparameters_t parameters;
    opj_set_default_encoder_parameters(&parameters);
    parameters.numresolution = (int)numres;
    parameters.cblockw_init = cblkw;
    parameters.cblockh_init = cblkh;
    parameters.prog_order = (OPJ_PROG_ORDER)prog;
    parameters.irreversible = irreversible;
    parameters.tcp_numlayers = 1;
    parameters.cp_disto_alloc = 1;
    parameters.tcp_rates[0] = use_rate ? (float)rate : 0.0f;
    parameters.tcp_mct = (char)((numcomps >= 3u && mct_req) ? 1 : 0);
    parameters.roi_compno = roi ? 0 : -1;
    parameters.roi_shift = roi ? roi_shift : 0;
    parameters.tile_size_on = (OPJ_BOOL)tiles;
    parameters.cp_tx0 = 0;
    parameters.cp_ty0 = 0;
    parameters.cp_tdx = (int)tdx;
    parameters.cp_tdy = (int)tdy;
    parameters.tp_on = (char)tp_on;
    parameters.tp_flag = 'C';
    parameters.max_cs_size = use_max_cs ? (1024 + 512 * (buf[13] % 8)) : 0;

    /* ---- encode ---- */
    std::vector<uint8_t> out;
    OutMemFile outMem;
    outMem.buf = &out;

    opj_codec_t* codec = opj_create_compress(eCodecFormat);
    if (codec == NULL) {
        opj_image_destroy(image);
        return 0;
    }
    opj_set_info_handler(codec, InfoCallback, NULL);
    opj_set_warning_handler(codec, WarningCallback, NULL);
    opj_set_error_handler(codec, ErrorCallback, NULL);

    if (!opj_setup_encoder(codec, &parameters, image)) {
        opj_destroy_codec(codec);
        opj_image_destroy(image);
        return 0;
    }
    if (threads) {
        opj_codec_set_threads(codec, 2);
    }
    {
        const char* opts[3];
        int n = 0;
        if (plt) {
            opts[n++] = "PLT=YES";
        }
        if (tlm) {
            opts[n++] = "TLM=YES";
        }
        opts[n] = NULL;
        if (n > 0) {
            opj_encoder_set_extra_options(codec, opts);
        }
    }

    opj_stream_t* stream = opj_stream_create(1024, OPJ_FALSE);
    if (stream == NULL) {
        opj_destroy_codec(codec);
        opj_image_destroy(image);
        return 0;
    }
    opj_stream_set_write_function(stream, WriteCallback);
    opj_stream_set_skip_function(stream, SkipOutCallback);
    opj_stream_set_seek_function(stream, SeekOutCallback);
    opj_stream_set_user_data(stream, &outMem, NULL);

    if (opj_start_compress(codec, image, stream)) {
        if (tiles && tile_entry) {
            const OPJ_UINT32 ntcx = (w + tdx - 1u) / tdx;
            const OPJ_UINT32 ntcy = (h + tdy - 1u) / tdy;
            /* per-component byte size exactly as the library computes it
             * (opj_tcd_get_encoder_input_buffer_size): ceil(prec/8), 3->4 */
            OPJ_UINT32 comp_size = (prec >> 3u) + ((prec & 7u) ? 1u : 0u);
            if (comp_size == 3u) {
                comp_size = 4u;
            }
            const size_t tile_data_size =
                (size_t)tdx * tdy * numcomps * comp_size;
            OPJ_BYTE* tile_data = (OPJ_BYTE*)malloc(tile_data_size);
            if (tile_data != NULL) {
                for (OPJ_UINT32 tiy = 0; tiy < ntcy; ++tiy) {
                    for (OPJ_UINT32 tix = 0; tix < ntcx; ++tix) {
                        const OPJ_UINT32 tile_idx = tiy * ntcx + tix;
                        size_t k = 0;
                        for (OPJ_UINT32 c = 0; c < numcomps; ++c) {
                            for (OPJ_UINT32 j = 0; j < tdy; ++j) {
                                for (OPJ_UINT32 i = 0; i < tdx; ++i) {
                                    const OPJ_UINT32 v =
                                        (OPJ_UINT32)sample_value(buf, len,
                                                                 16 + (size_t)((j * tdx + i) % 251u),
                                                                 c, prec, sgnd);
                                    for (OPJ_UINT32 b = 0; b < comp_size; ++b) {
                                        tile_data[k++] =
                                            (OPJ_BYTE)((v >> (8u * b)) & 0xffu);
                                    }
                                }
                            }
                        }
                        opj_write_tile(codec, tile_idx, tile_data,
                                       (OPJ_UINT32)tile_data_size, stream);
                    }
                }
                free(tile_data);
            }
        } else {
            opj_encode(codec, stream);
        }
        opj_end_compress(codec, stream);
    }

    opj_stream_destroy(stream);
    opj_destroy_codec(codec);
    opj_image_destroy(image);

    /* ---- round-trip decode of the produced codestream ---- */
    if (roundtrip && out.size() > 8) {
        MemFile memFile;
        memFile.pabyData = out.data();
        memFile.nLength = out.size();
        memFile.nCurPos = 0;

        opj_codec_t* dcodec = opj_create_decompress(eCodecFormat);
        if (dcodec == NULL) {
            return 0;
        }
        opj_set_info_handler(dcodec, InfoCallback, NULL);
        opj_set_warning_handler(dcodec, WarningCallback, NULL);
        opj_set_error_handler(dcodec, ErrorCallback, NULL);

        opj_dparameters_t dparams;
        opj_set_default_decoder_parameters(&dparams);
        if ((OPJ_UINT32)reduce < numres) {
            dparams.cp_reduce = (OPJ_UINT32)reduce;
        }

        if (opj_setup_decoder(dcodec, &dparams)) {
            opj_stream_t* dstream = opj_stream_create(1024, OPJ_TRUE);
            if (dstream != NULL) {
                opj_stream_set_user_data_length(dstream, memFile.nLength);
                opj_stream_set_read_function(dstream, ReadCallback);
                opj_stream_set_seek_function(dstream, SeekCallback);
                opj_stream_set_skip_function(dstream, SkipCallback);
                opj_stream_set_user_data(dstream, &memFile, NULL);

                opj_image_t* dimage = NULL;
                if (opj_read_header(dstream, dcodec, &dimage) && dimage) {
                    const OPJ_UINT32 dw = dimage->x1 - dimage->x0;
                    const OPJ_UINT32 dh = dimage->y1 - dimage->y0;
                    const OPJ_UINT32 ww = dw > 32u ? 32u : dw;
                    const OPJ_UINT32 hh = dh > 32u ? 32u : dh;
                    if (opj_set_decode_area(dcodec, dimage,
                                            (OPJ_INT32)dimage->x0,
                                            (OPJ_INT32)dimage->y0,
                                            (OPJ_INT32)(dimage->x0 + ww),
                                            (OPJ_INT32)(dimage->y0 + hh))) {
                        opj_decode(dcodec, dstream, dimage);
                    }
                    opj_end_decompress(dcodec, dstream);
                }
                opj_image_destroy(dimage);
                opj_stream_destroy(dstream);
            }
        }
        opj_destroy_codec(dcodec);
    }

    return 0;
}
