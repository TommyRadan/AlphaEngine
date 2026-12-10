// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ogg_audio.hpp
 * @brief Ogg Vorbis and Ogg Opus: what a file holds, read from its first
 *        and last bytes, and an incremental decoder fed with the file's
 *        bytes as they arrive, which a whole-clip load and an audio stream
 *        both decode through.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include <core/export.hpp>

namespace core
{
    /** @brief The codec of an Ogg audio stream. */
    enum class ogg_codec : std::uint8_t
    {
        vorbis,
        opus,
    };

    /** @brief What an Ogg audio file holds, as @ref read_ogg_audio_info finds it. */
    struct ogg_audio_info
    {
        ogg_codec codec{ogg_codec::vorbis};
        /** @brief The rate the decoder outputs: Vorbis's own, 48000 for Opus. */
        std::uint32_t sample_rate{0};
        /** @brief 1 to 8: Vorbis of any of those, Opus of mapping 0 (1 or 2), 1 or 2 (ambisonics). */
        std::uint32_t channels{0};
        /** @brief The decoded frames at @ref sample_rate: the end granule position, less Opus's pre-skip. */
        std::uint64_t frames{0};
    };

    /** @brief An Ogg page @ref find_ogg_page found: where it starts in the bytes searched, and its granule position. */
    struct ogg_page_position
    {
        std::size_t offset{0};
        std::int64_t granule{-1};
    };

    /**
     * @brief The first whole page of logical stream @p serial in @p bytes, its
     *        checksum checked, that finishes a packet (its granule position
     *        is not -1); @c std::nullopt when they hold none.
     */
    ALPHA_API std::optional<ogg_page_position>
    find_ogg_page(const std::byte* bytes, std::size_t size, std::uint32_t serial) noexcept;

    /** @brief Whether @p bytes start with an Ogg page. */
    ALPHA_API bool is_ogg(const std::byte* bytes, std::size_t size) noexcept;

    /**
     * @brief What the Ogg audio file starting with @p head and ending with
     *        @p tail holds: the codec, rate and channels from the
     *        identification header in the first page, and the length from
     *        the granule position of the last page of that stream within
     *        @p tail (a file's last 64 KiB hold its last page). The two may
     *        overlap or be the same bytes.
     * @param error Receives a one-line reason on failure, when not null.
     * @return @c std::nullopt for anything but a Vorbis stream of one to
     *         eight channels, or an Opus stream of channel mapping 0 (mono or
     *         stereo), 1 or 2 (up to eight channels).
     */
    ALPHA_API std::optional<ogg_audio_info> read_ogg_audio_info(const std::byte* head,
                                                                std::size_t head_size,
                                                                const std::byte* tail,
                                                                std::size_t tail_size,
                                                                std::string* error = nullptr);

    /**
     * @brief Decodes one Ogg Vorbis or Ogg Opus stream to float frames of
     *        the channels asked for at construction (stereo by default), from
     *        bytes handed over in pieces of any size.
     *
     * @ref feed appends the file's next bytes; @ref decode returns as many
     * frames as the bytes fed so far make, up to the count asked, and 0
     * when it needs more (or the stream is done). The codec comes from the
     * stream's first packet. Output is interleaved at the stream's rate
     * (@ref sample_rate): in stereo, a mono stream on both channels and a
     * stream of more channels failing; or in the stream's own channels, in
     * its order (an ambisonic stream's four), a stream of another count
     * failing. Opus's
     * pre-skip is dropped and the last page's granule position trims the
     * end, so a whole stream decodes to exactly @ref ogg_audio_info::frames
     * frames. Only the first logical stream is decoded; a chained stream
     * after it is ignored. Holds no more than the bytes fed and not yet
     * decoded plus one packet's output.
     */
    class ALPHA_API ogg_audio_decoder
    {
    public:
        /** @brief A decoder whose output frames hold @p output_channels channels (2, the default, up to 8). */
        explicit ogg_audio_decoder(std::uint32_t output_channels = 2);
        ~ogg_audio_decoder();

        ogg_audio_decoder(const ogg_audio_decoder&) = delete;
        ogg_audio_decoder& operator=(const ogg_audio_decoder&) = delete;

        /** @brief Appends the stream's next @p size bytes. */
        void feed(const std::byte* bytes, std::size_t size);

        /**
         * @brief Writes up to @p max_frames frames (as many floats each as the
         *        output's channels) to @p out.
         * @return The frames written: fewer than asked when the bytes fed so
         *         far make no more, at the end of the stream or at a packet
         *         that fails to decode (@ref failed).
         */
        std::size_t decode(float* out, std::size_t max_frames);

        /** @brief The stream's last packet is decoded and every frame returned. */
        bool finished() const noexcept;

        /** @brief The stream could not be decoded; @ref error says why and @ref decode returns no more. */
        bool failed() const noexcept;
        const std::string& error() const noexcept;

        /** @brief The bytes fed and not yet decoded, in the decoder's buffer. */
        std::size_t buffered_bytes() const noexcept;

        /** @brief The output rate, once the stream's identification header is decoded; 0 before. */
        std::uint32_t sample_rate() const noexcept;

        /**
         * @brief Where the stream's first audio page starts, from its first
         *        byte, once its headers are decoded; @c std::nullopt before.
         */
        std::optional<std::uint64_t> audio_offset() const noexcept;

        /**
         * @brief Goes back to the stream's first audio page, keeping its
         *        headers: forgets the bytes fed and the frames decoded, so the
         *        next byte fed is the one at @ref audio_offset, and decodes
         *        from there exactly as the first time. False, changing
         *        nothing, before the headers are decoded or after a failure.
         */
        bool restart();

        /** @brief Forgets everything fed and decoded: the next byte fed starts a stream again. */
        void reset();

        /**
         * @brief Decodes the headers from the bytes fed so far, and no audio.
         * @return Whether every header is decoded (@ref audio_offset is set).
         */
        bool read_headers();

        /** @brief The serial number of the stream decoded, once its first page is in; @c std::nullopt before. */
        std::optional<std::uint32_t> serial() const noexcept;

        /** @brief The frames an Opus stream drops at its start (its pre-skip): 0 for Vorbis. */
        std::uint32_t pre_skip() const noexcept;

        /**
         * @brief Goes to frame @p frame of the stream (as @ref decode counts
         *        them from its start), keeping the headers: the next byte fed
         *        is the one at @p byte_offset, the start of a page of the
         *        stream whose granule position is at most where @p frame lies
         *        (@ref find_ogg_page). The decoder decodes from there, learns
         *        where it is from the first page whose packets it finishes,
         *        and drops what comes before @p frame, so @ref decode returns
         *        frames from @p frame on; from the first audio page
         *        (@ref audio_offset) it knows where it is from the start. False, changing nothing, before the
         *        headers are decoded or after a failure.
         */
        bool seek(std::uint64_t byte_offset, std::uint64_t frame);

        /** @brief The channels each output frame holds. */
        std::uint32_t output_channels() const noexcept
        {
            return m_output_channels;
        }

    private:
        struct state;
        std::uint32_t m_output_channels{2};
        std::unique_ptr<state> m_state;
    };
} // namespace core
