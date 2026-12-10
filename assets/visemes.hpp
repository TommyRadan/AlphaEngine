// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file visemes.hpp
 * @brief Visemes, the mouth shapes of speech, and the phonemes of English
 *        that make them: the 15 visemes a face poses (assets/face_rig.hpp,
 *        assets/face_asset.hpp), the 39 phonemes of ARPAbet, which viseme
 *        each phoneme shows, and English text read as phonemes by letter-to-
 *        sound rules and a pronunciation list. Device-free.
 *
 * The visemes are the set many lip-sync tools share: @c sil (silence),
 * @c PP (p, b, m), @c FF (f, v), @c TH (th), @c DD (t, d), @c kk (k, g,
 * ng), @c CH (ch, j, sh, zh), @c SS (s, z), @c nn (n, l), @c RR (r, er),
 * @c aa, @c E, @c ih, @c oh and @c ou (the vowels by how open and how
 * rounded the mouth is).
 *
 * The letter-to-sound rules are in the manner of the Naval Research
 * Laboratory's (Elovitz et al., 1976): each a run of letters to match, with
 * the context it needs on its left and right, and the phonemes it reads as;
 * a word is read left to right, each step taking the first rule for the
 * letter there whose match and contexts fit. A context names letters, a
 * word's boundary (a space), @c # one or more vowels, @c : any consonants,
 * @c ^ one consonant, @c . a voiced consonant, @c + a front vowel (e, i,
 * y), @c & a sibilant, @c \@ a consonant after which u reads as oo, and,
 * on the right, @c % a suffix (er, e, es, ed, ing, ely). The pronunciation
 * list holds the words the rules read wrongly, the common short words of
 * English first among them, and is looked up before them.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <assets/face_rig.hpp>
#include <core/export.hpp>

namespace assets
{
    /** @brief The 15 visemes. */
    enum class viseme : uint8_t
    {
        sil,
        pp,
        ff,
        th,
        dd,
        kk,
        ch,
        ss,
        nn,
        rr,
        aa,
        e,
        ih,
        oh,
        ou,
    };

    /** @brief How many visemes there are. */
    inline constexpr std::size_t viseme_count = 15;

    /** @brief The viseme's name in data: @c "sil", @c "PP", @c "FF", ..., @c "aa", @c "E", @c "ih", @c "oh", @c "ou".
     */
    ALPHA_API std::string_view viseme_name(viseme v) noexcept;

    /** @brief The viseme named @p name (@ref viseme_name), or @c std::nullopt. */
    ALPHA_API std::optional<viseme> find_viseme(std::string_view name) noexcept;

    /** @brief A pose over the face rig: the weight it gives each shape it names. */
    using face_pose = std::vector<std::pair<face_shape, float>>;

    /**
     * @brief The pose viseme @p v takes on a face whose asset gives it none:
     *        the jaw open as wide as the sound opens it and the lips as the
     *        sound shapes them, over ARKit's shapes. @c sil is the rest pose,
     *        an empty one.
     */
    ALPHA_API const face_pose& default_viseme_pose(viseme v);

    /** @brief The 39 phonemes of ARPAbet, without stress. */
    enum class phoneme : uint8_t
    {
        aa,
        ae,
        ah,
        ao,
        aw,
        ay,
        b,
        ch,
        d,
        dh,
        eh,
        er,
        ey,
        f,
        g,
        hh,
        ih,
        iy,
        jh,
        k,
        l,
        m,
        n,
        ng,
        ow,
        oy,
        p,
        r,
        s,
        sh,
        t,
        th,
        uh,
        uw,
        v,
        w,
        y,
        z,
        zh,
    };

    /** @brief How many phonemes there are. */
    inline constexpr std::size_t phoneme_count = 39;

    /** @brief The phoneme's ARPAbet name, upper case: @c "AA", @c "CH". */
    ALPHA_API std::string_view phoneme_name(phoneme p) noexcept;

    /** @brief The phoneme named @p name (ARPAbet, either case, a stress digit allowed), or @c std::nullopt. */
    ALPHA_API std::optional<phoneme> find_phoneme(std::string_view name) noexcept;

    /** @brief Whether @p p is a vowel (a diphthong and ER among them). */
    ALPHA_API bool is_vowel(phoneme p) noexcept;

    /** @brief The viseme @p p shows; @c HH shows the open @c aa its breath passes through. */
    ALPHA_API viseme phoneme_viseme(phoneme p) noexcept;

    /**
     * @brief How long @p p lasts in ordinary speech, in seconds, relative to
     *        the others: what aligning a line to its audio spreads its words'
     *        time by.
     */
    ALPHA_API float phoneme_weight(phoneme p) noexcept;

    /**
     * @brief The phonemes of the English word @p word (letters and
     *        apostrophes, in any case): the pronunciation list's, else the
     *        letter-to-sound rules' (see the file comment). Empty for a word
     *        of no letters.
     */
    ALPHA_API std::vector<phoneme> word_phonemes(std::string_view word);

    /**
     * @brief The words of @p text (UTF-8): each run of ASCII letters and
     *        apostrophes between other characters, in order. Characters
     *        outside ASCII separate words and are left out.
     */
    ALPHA_API std::vector<std::string> transcript_words(std::string_view text);
} // namespace assets
