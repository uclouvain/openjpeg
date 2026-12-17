#!/bin/bash

set -e

if [ "$OUT" == "" ]; then
    echo "OUT env var not defined"
    exit 1
fi

# Emit one seed corpus zip per fuzz target. OSS-Fuzz unpacks
# $OUT/<fuzzer_name>_seed_corpus.zip only for the fuzzer whose name matches
# exactly, so a single shared zip serves none of the targets.

SRC_DIR=$(dirname $0)/../..

# opj_decompress_fuzzer_JP2 accepts JP2 containers ('jP  ' box at offset 4).
cd $SRC_DIR/data/input/conformance
rm -f $OUT/opj_decompress_fuzzer_JP2_seed_corpus.zip
zip $OUT/opj_decompress_fuzzer_JP2_seed_corpus.zip *.jp2

# opj_decompress_fuzzer_J2K accepts raw codestreams (SOC marker FF 4F).
rm -f $OUT/opj_decompress_fuzzer_J2K_seed_corpus.zip
zip $OUT/opj_decompress_fuzzer_J2K_seed_corpus.zip *.j2k
cd $OLDPWD
cd $SRC_DIR/data/input/nonregression/htj2k
zip $OUT/opj_decompress_fuzzer_J2K_seed_corpus.zip *.j2k *.jhc *.jph
rm -f $OUT/opj_tile_fuzzer_seed_corpus.zip
zip $OUT/opj_tile_fuzzer_seed_corpus.zip *.j2k *.jhc *.jph
cd $OLDPWD
cd $SRC_DIR/data/input/conformance
zip $OUT/opj_tile_fuzzer_seed_corpus.zip *.jp2 *.j2k
cd $OLDPWD
