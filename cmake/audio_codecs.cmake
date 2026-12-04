# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The Ogg Vorbis and Opus codecs behind the engine's audio
# (ALPHAENGINE_WITH_AUDIO): libogg (the Ogg container), libvorbis (with
# its encoder, vorbisenc) and libopus, all BSD-3-Clause, fetched from
# Xiph's repositories and pinned by release tag. core/audio decodes with
# them and the cook step (assets/audio_encode) encodes with them.
#
# Like Lua, each is only populated (SOURCE_SUBDIR names a directory with
# no CMakeLists) and built here as a small static C library from an
# explicit file list: their own builds install their libraries and
# headers into whatever prefix a game installs to, and libvorbis's needs
# a CMake older than the engine's minimum. libopus is the floating-point
# build with its portable C code alone (no run-time CPU dispatch), and
# stack arrays come from alloca, which every supported compiler has.
# The targets carry the names an installed package of each gives
# (Ogg::ogg, Vorbis::vorbis, Vorbis::vorbisenc, Opus::opus), so a game
# that supplies its own through FetchContent's FIND_PACKAGE_ARGS links
# the same names, and an offline build points FETCHCONTENT_SOURCE_DIR_OGG,
# _VORBIS or _OPUS at a checkout.

FetchContent_Declare(
    ogg
    GIT_REPOSITORY https://github.com/xiph/ogg.git
    GIT_TAG v1.3.5
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR alpha-no-cmake
    SYSTEM
)
FetchContent_Declare(
    vorbis
    GIT_REPOSITORY https://github.com/xiph/vorbis.git
    GIT_TAG v1.3.7
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR alpha-no-cmake
    SYSTEM
)
FetchContent_Declare(
    opus
    GIT_REPOSITORY https://github.com/xiph/opus.git
    GIT_TAG v1.5.2
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR alpha-no-cmake
    SYSTEM
)
FetchContent_MakeAvailable(ogg vorbis opus)

if(NOT TARGET Ogg::ogg)
    add_library(ogg STATIC ${ogg_SOURCE_DIR}/src/bitwise.c ${ogg_SOURCE_DIR}/src/framing.c)
    # The sized integer types libogg's own configure writes, from <stdint.h>.
    file(CONFIGURE
        OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/ogg/include/ogg/config_types.h
        CONTENT [[#ifndef __CONFIG_TYPES_H__
#define __CONFIG_TYPES_H__
#include <stdint.h>
typedef int16_t ogg_int16_t;
typedef uint16_t ogg_uint16_t;
typedef int32_t ogg_int32_t;
typedef uint32_t ogg_uint32_t;
typedef int64_t ogg_int64_t;
typedef uint64_t ogg_uint64_t;
#endif
]])
    target_include_directories(ogg SYSTEM PUBLIC
        $<BUILD_INTERFACE:${ogg_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/ogg/include>)
    add_library(Ogg::ogg ALIAS ogg)
endif()

if(NOT TARGET Vorbis::vorbis)
    # The decoder and the encoder (vorbisenc.c) in one library;
    # vorbisfile, the stdio-based reader, is left out.
    add_library(vorbis STATIC
        ${vorbis_SOURCE_DIR}/lib/analysis.c
        ${vorbis_SOURCE_DIR}/lib/bitrate.c
        ${vorbis_SOURCE_DIR}/lib/block.c
        ${vorbis_SOURCE_DIR}/lib/codebook.c
        ${vorbis_SOURCE_DIR}/lib/envelope.c
        ${vorbis_SOURCE_DIR}/lib/floor0.c
        ${vorbis_SOURCE_DIR}/lib/floor1.c
        ${vorbis_SOURCE_DIR}/lib/info.c
        ${vorbis_SOURCE_DIR}/lib/lookup.c
        ${vorbis_SOURCE_DIR}/lib/lpc.c
        ${vorbis_SOURCE_DIR}/lib/lsp.c
        ${vorbis_SOURCE_DIR}/lib/mapping0.c
        ${vorbis_SOURCE_DIR}/lib/mdct.c
        ${vorbis_SOURCE_DIR}/lib/psy.c
        ${vorbis_SOURCE_DIR}/lib/registry.c
        ${vorbis_SOURCE_DIR}/lib/res0.c
        ${vorbis_SOURCE_DIR}/lib/sharedbook.c
        ${vorbis_SOURCE_DIR}/lib/smallft.c
        ${vorbis_SOURCE_DIR}/lib/synthesis.c
        ${vorbis_SOURCE_DIR}/lib/vorbisenc.c
        ${vorbis_SOURCE_DIR}/lib/window.c)
    target_include_directories(vorbis SYSTEM PUBLIC $<BUILD_INTERFACE:${vorbis_SOURCE_DIR}/include>)
    target_include_directories(vorbis PRIVATE ${vorbis_SOURCE_DIR}/lib)
    target_compile_definitions(vorbis PRIVATE $<$<C_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>)
    target_link_libraries(vorbis PUBLIC Ogg::ogg)
    if(NOT WIN32)
        target_link_libraries(vorbis PUBLIC m)
    endif()
    add_library(Vorbis::vorbis ALIAS vorbis)
    add_library(Vorbis::vorbisenc ALIAS vorbis)
endif()

if(NOT TARGET Opus::opus)
    add_library(opus STATIC
        ${opus_SOURCE_DIR}/celt/bands.c
        ${opus_SOURCE_DIR}/celt/celt.c
        ${opus_SOURCE_DIR}/celt/celt_encoder.c
        ${opus_SOURCE_DIR}/celt/celt_decoder.c
        ${opus_SOURCE_DIR}/celt/cwrs.c
        ${opus_SOURCE_DIR}/celt/entcode.c
        ${opus_SOURCE_DIR}/celt/entdec.c
        ${opus_SOURCE_DIR}/celt/entenc.c
        ${opus_SOURCE_DIR}/celt/kiss_fft.c
        ${opus_SOURCE_DIR}/celt/laplace.c
        ${opus_SOURCE_DIR}/celt/mathops.c
        ${opus_SOURCE_DIR}/celt/mdct.c
        ${opus_SOURCE_DIR}/celt/modes.c
        ${opus_SOURCE_DIR}/celt/pitch.c
        ${opus_SOURCE_DIR}/celt/celt_lpc.c
        ${opus_SOURCE_DIR}/celt/quant_bands.c
        ${opus_SOURCE_DIR}/celt/rate.c
        ${opus_SOURCE_DIR}/celt/vq.c
        ${opus_SOURCE_DIR}/silk/CNG.c
        ${opus_SOURCE_DIR}/silk/code_signs.c
        ${opus_SOURCE_DIR}/silk/init_decoder.c
        ${opus_SOURCE_DIR}/silk/decode_core.c
        ${opus_SOURCE_DIR}/silk/decode_frame.c
        ${opus_SOURCE_DIR}/silk/decode_parameters.c
        ${opus_SOURCE_DIR}/silk/decode_indices.c
        ${opus_SOURCE_DIR}/silk/decode_pulses.c
        ${opus_SOURCE_DIR}/silk/decoder_set_fs.c
        ${opus_SOURCE_DIR}/silk/dec_API.c
        ${opus_SOURCE_DIR}/silk/enc_API.c
        ${opus_SOURCE_DIR}/silk/encode_indices.c
        ${opus_SOURCE_DIR}/silk/encode_pulses.c
        ${opus_SOURCE_DIR}/silk/gain_quant.c
        ${opus_SOURCE_DIR}/silk/interpolate.c
        ${opus_SOURCE_DIR}/silk/LP_variable_cutoff.c
        ${opus_SOURCE_DIR}/silk/NLSF_decode.c
        ${opus_SOURCE_DIR}/silk/NSQ.c
        ${opus_SOURCE_DIR}/silk/NSQ_del_dec.c
        ${opus_SOURCE_DIR}/silk/PLC.c
        ${opus_SOURCE_DIR}/silk/shell_coder.c
        ${opus_SOURCE_DIR}/silk/tables_gain.c
        ${opus_SOURCE_DIR}/silk/tables_LTP.c
        ${opus_SOURCE_DIR}/silk/tables_NLSF_CB_NB_MB.c
        ${opus_SOURCE_DIR}/silk/tables_NLSF_CB_WB.c
        ${opus_SOURCE_DIR}/silk/tables_other.c
        ${opus_SOURCE_DIR}/silk/tables_pitch_lag.c
        ${opus_SOURCE_DIR}/silk/tables_pulses_per_block.c
        ${opus_SOURCE_DIR}/silk/VAD.c
        ${opus_SOURCE_DIR}/silk/control_audio_bandwidth.c
        ${opus_SOURCE_DIR}/silk/quant_LTP_gains.c
        ${opus_SOURCE_DIR}/silk/VQ_WMat_EC.c
        ${opus_SOURCE_DIR}/silk/HP_variable_cutoff.c
        ${opus_SOURCE_DIR}/silk/NLSF_encode.c
        ${opus_SOURCE_DIR}/silk/NLSF_VQ.c
        ${opus_SOURCE_DIR}/silk/NLSF_unpack.c
        ${opus_SOURCE_DIR}/silk/NLSF_del_dec_quant.c
        ${opus_SOURCE_DIR}/silk/process_NLSFs.c
        ${opus_SOURCE_DIR}/silk/stereo_LR_to_MS.c
        ${opus_SOURCE_DIR}/silk/stereo_MS_to_LR.c
        ${opus_SOURCE_DIR}/silk/check_control_input.c
        ${opus_SOURCE_DIR}/silk/control_SNR.c
        ${opus_SOURCE_DIR}/silk/init_encoder.c
        ${opus_SOURCE_DIR}/silk/control_codec.c
        ${opus_SOURCE_DIR}/silk/A2NLSF.c
        ${opus_SOURCE_DIR}/silk/ana_filt_bank_1.c
        ${opus_SOURCE_DIR}/silk/biquad_alt.c
        ${opus_SOURCE_DIR}/silk/bwexpander_32.c
        ${opus_SOURCE_DIR}/silk/bwexpander.c
        ${opus_SOURCE_DIR}/silk/debug.c
        ${opus_SOURCE_DIR}/silk/decode_pitch.c
        ${opus_SOURCE_DIR}/silk/inner_prod_aligned.c
        ${opus_SOURCE_DIR}/silk/lin2log.c
        ${opus_SOURCE_DIR}/silk/log2lin.c
        ${opus_SOURCE_DIR}/silk/LPC_analysis_filter.c
        ${opus_SOURCE_DIR}/silk/LPC_inv_pred_gain.c
        ${opus_SOURCE_DIR}/silk/table_LSF_cos.c
        ${opus_SOURCE_DIR}/silk/NLSF2A.c
        ${opus_SOURCE_DIR}/silk/NLSF_stabilize.c
        ${opus_SOURCE_DIR}/silk/NLSF_VQ_weights_laroia.c
        ${opus_SOURCE_DIR}/silk/pitch_est_tables.c
        ${opus_SOURCE_DIR}/silk/resampler.c
        ${opus_SOURCE_DIR}/silk/resampler_down2_3.c
        ${opus_SOURCE_DIR}/silk/resampler_down2.c
        ${opus_SOURCE_DIR}/silk/resampler_private_AR2.c
        ${opus_SOURCE_DIR}/silk/resampler_private_down_FIR.c
        ${opus_SOURCE_DIR}/silk/resampler_private_IIR_FIR.c
        ${opus_SOURCE_DIR}/silk/resampler_private_up2_HQ.c
        ${opus_SOURCE_DIR}/silk/resampler_rom.c
        ${opus_SOURCE_DIR}/silk/sigm_Q15.c
        ${opus_SOURCE_DIR}/silk/sort.c
        ${opus_SOURCE_DIR}/silk/sum_sqr_shift.c
        ${opus_SOURCE_DIR}/silk/stereo_decode_pred.c
        ${opus_SOURCE_DIR}/silk/stereo_encode_pred.c
        ${opus_SOURCE_DIR}/silk/stereo_find_predictor.c
        ${opus_SOURCE_DIR}/silk/stereo_quant_pred.c
        ${opus_SOURCE_DIR}/silk/LPC_fit.c
        ${opus_SOURCE_DIR}/silk/float/apply_sine_window_FLP.c
        ${opus_SOURCE_DIR}/silk/float/corrMatrix_FLP.c
        ${opus_SOURCE_DIR}/silk/float/encode_frame_FLP.c
        ${opus_SOURCE_DIR}/silk/float/find_LPC_FLP.c
        ${opus_SOURCE_DIR}/silk/float/find_LTP_FLP.c
        ${opus_SOURCE_DIR}/silk/float/find_pitch_lags_FLP.c
        ${opus_SOURCE_DIR}/silk/float/find_pred_coefs_FLP.c
        ${opus_SOURCE_DIR}/silk/float/LPC_analysis_filter_FLP.c
        ${opus_SOURCE_DIR}/silk/float/LTP_analysis_filter_FLP.c
        ${opus_SOURCE_DIR}/silk/float/LTP_scale_ctrl_FLP.c
        ${opus_SOURCE_DIR}/silk/float/noise_shape_analysis_FLP.c
        ${opus_SOURCE_DIR}/silk/float/process_gains_FLP.c
        ${opus_SOURCE_DIR}/silk/float/regularize_correlations_FLP.c
        ${opus_SOURCE_DIR}/silk/float/residual_energy_FLP.c
        ${opus_SOURCE_DIR}/silk/float/warped_autocorrelation_FLP.c
        ${opus_SOURCE_DIR}/silk/float/wrappers_FLP.c
        ${opus_SOURCE_DIR}/silk/float/autocorrelation_FLP.c
        ${opus_SOURCE_DIR}/silk/float/burg_modified_FLP.c
        ${opus_SOURCE_DIR}/silk/float/bwexpander_FLP.c
        ${opus_SOURCE_DIR}/silk/float/energy_FLP.c
        ${opus_SOURCE_DIR}/silk/float/inner_product_FLP.c
        ${opus_SOURCE_DIR}/silk/float/k2a_FLP.c
        ${opus_SOURCE_DIR}/silk/float/LPC_inv_pred_gain_FLP.c
        ${opus_SOURCE_DIR}/silk/float/pitch_analysis_core_FLP.c
        ${opus_SOURCE_DIR}/silk/float/scale_copy_vector_FLP.c
        ${opus_SOURCE_DIR}/silk/float/scale_vector_FLP.c
        ${opus_SOURCE_DIR}/silk/float/schur_FLP.c
        ${opus_SOURCE_DIR}/silk/float/sort_FLP.c
        ${opus_SOURCE_DIR}/src/opus.c
        ${opus_SOURCE_DIR}/src/opus_decoder.c
        ${opus_SOURCE_DIR}/src/opus_encoder.c
        ${opus_SOURCE_DIR}/src/extensions.c
        ${opus_SOURCE_DIR}/src/opus_multistream.c
        ${opus_SOURCE_DIR}/src/opus_multistream_encoder.c
        ${opus_SOURCE_DIR}/src/opus_multistream_decoder.c
        ${opus_SOURCE_DIR}/src/repacketizer.c
        ${opus_SOURCE_DIR}/src/opus_projection_encoder.c
        ${opus_SOURCE_DIR}/src/opus_projection_decoder.c
        ${opus_SOURCE_DIR}/src/mapping_matrix.c
        ${opus_SOURCE_DIR}/src/analysis.c
        ${opus_SOURCE_DIR}/src/mlp.c
        ${opus_SOURCE_DIR}/src/mlp_data.c)
    target_include_directories(opus SYSTEM PUBLIC $<BUILD_INTERFACE:${opus_SOURCE_DIR}/include>)
    target_include_directories(opus PRIVATE
        ${opus_SOURCE_DIR}
        ${opus_SOURCE_DIR}/celt
        ${opus_SOURCE_DIR}/silk
        ${opus_SOURCE_DIR}/silk/float)
    # OPUS_EXPORT empty: with OPUS_BUILD its headers would give the API
    # default visibility, which the shared engine would export.
    target_compile_definitions(opus PRIVATE OPUS_BUILD USE_ALLOCA "OPUS_EXPORT="
        $<$<C_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>)
    if(NOT WIN32)
        target_link_libraries(opus PUBLIC m)
    endif()
    add_library(Opus::opus ALIAS opus)
endif()

# libogg and libvorbis shift signed values past their range and read one
# past a table's row with a weight of 0, which UBSan reports though every
# supported compiler gives the intended result: under the engine's
# sanitizers (ALPHAENGINE_SANITIZE) the copies built here build without
# UBSan, keeping AddressSanitizer. libopus keeps both.
if(ALPHAENGINE_SANITIZE MATCHES "undefined")
    foreach(codec IN ITEMS ogg vorbis)
        if(TARGET ${codec})
            get_target_property(codec_imported ${codec} IMPORTED)
            if(NOT codec_imported)
                target_compile_options(${codec} PRIVATE -fno-sanitize=undefined)
            endif()
        endif()
    endforeach()
endif()

target_link_libraries(alpha_core PRIVATE Ogg::ogg Vorbis::vorbis Opus::opus)
target_link_libraries(alpha_assets PRIVATE Ogg::ogg Vorbis::vorbisenc Opus::opus)
