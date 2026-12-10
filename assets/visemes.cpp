// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/visemes.hpp>

#include <algorithm>
#include <cctype>
#include <initializer_list>
#include <iterator>

namespace assets
{
    namespace
    {
        constexpr std::array<std::string_view, viseme_count> k_viseme_names{
            "sil",
            "PP",
            "FF",
            "TH",
            "DD",
            "kk",
            "CH",
            "SS",
            "nn",
            "RR",
            "aa",
            "E",
            "ih",
            "oh",
            "ou",
        };

        constexpr std::array<std::string_view, phoneme_count> k_phoneme_names{
            "AA", "AE", "AH", "AO", "AW", "AY", "B",  "CH", "D", "DH", "EH", "ER", "EY",
            "F",  "G",  "HH", "IH", "IY", "JH", "K",  "L",  "M", "N",  "NG", "OW", "OY",
            "P",  "R",  "S",  "SH", "T",  "TH", "UH", "UW", "V", "W",  "Y",  "Z",  "ZH",
        };

        // One letter-to-sound rule: the context on the left of the match, the
        // letters it matches, the context on its right, and its phonemes.
        struct letter_rule
        {
            std::string_view left;
            std::string_view match;
            std::string_view right;
            std::string_view phonemes;
        };

        // The rules, in the order they are tried; every letter ends with a
        // rule of no context, so every letter reads as something.
        constexpr letter_rule k_rules[] = {
            // A
            {"", "A", " ", "AH"},
            {" ", "ARE", " ", "AA R"},
            {" ", "AR", "O", "AH R"},
            {"", "AR", "#", "EH R"},
            {" ^", "AS", "#", "EY S"},
            {"", "A", "WA", "AH"},
            {"", "AW", "", "AO"},
            {" :", "ANY", "", "EH N IY"},
            {"", "A", "^+#", "EY"},
            {"#:", "ALLY", "", "AH L IY"},
            {" ", "AL", "#", "AH L"},
            {"", "AGAIN", "", "AH G EH N"},
            {"#:", "AG", "E", "IH JH"},
            {"", "A", "^+:#", "AE"},
            {" :", "A", "^+ ", "EY"},
            {"", "A", "^%", "EY"},
            {" ", "ARR", "", "AH R"},
            {"", "ARR", "", "AE R"},
            {" :", "AR", " ", "AA R"},
            {"", "AR", " ", "ER"},
            {"", "AR", "", "AA R"},
            {"", "AIR", "", "EH R"},
            {"", "AI", "", "EY"},
            {"", "AY", "", "EY"},
            {"", "AU", "", "AO"},
            {"#:", "AL", " ", "AH L"},
            {"#:", "ALS", " ", "AH L Z"},
            {"", "ALK", "", "AO K"},
            {"", "AL", "^", "AO L"},
            {" :", "ABLE", "", "EY B AH L"},
            {"", "ABLE", "", "AH B AH L"},
            {"", "ANG", "+", "EY N JH"},
            {"", "A", "", "AE"},
            // B
            {" ", "BE", "^#", "B IH"},
            {"", "BEING", "", "B IY IH NG"},
            {" ", "BOTH", " ", "B OW TH"},
            {" ", "BUS", "#", "B IH Z"},
            {"", "BUIL", "", "B IH L"},
            {"", "B", "", "B"},
            // C
            {" ", "CH", "^", "K"},
            {"^E", "CH", "", "K"},
            {"", "CH", "", "CH"},
            {" S", "CI", "#", "S AY"},
            {"", "CI", "A", "SH"},
            {"", "CI", "O", "SH"},
            {"", "CI", "EN", "SH"},
            {"", "C", "+", "S"},
            {"", "CK", "", "K"},
            {"", "COM", "%", "K AH M"},
            {"", "C", "", "K"},
            // D
            {"#:", "DED", " ", "D IH D"},
            {".E", "D", " ", "D"},
            {"#^:E", "D", " ", "T"},
            {" ", "DE", "^#", "D IH"},
            {" ", "DO", " ", "D UW"},
            {" ", "DOES", "", "D AH Z"},
            {" ", "DOING", "", "D UW IH NG"},
            {" ", "DOW", "", "D AW"},
            {"", "DU", "A", "JH UW"},
            {"", "D", "", "D"},
            // E
            {"#:", "E", " ", ""},
            {"'^:", "E", " ", ""},
            {" :", "E", " ", "IY"},
            {"#", "ED", " ", "D"},
            {"#:", "E", "D ", ""},
            {"", "EV", "ER", "EH V"},
            {"", "E", "^%", "IY"},
            {"", "ERI", "#", "IY R IY"},
            {"", "ERI", "", "EH R IH"},
            {"#:", "ER", "#", "ER"},
            {"", "ER", "#", "EH R"},
            {"", "ER", "", "ER"},
            {" ", "EVEN", "", "IY V EH N"},
            {"#:", "E", "W", ""},
            {"@", "EW", "", "UW"},
            {"", "EW", "", "Y UW"},
            {"", "E", "O", "IY"},
            {"#:&", "E", "S ", "IH"},
            {"#:", "E", "S ", ""},
            {"#:", "ELY", " ", "L IY"},
            {"#:", "EMENT", "", "M EH N T"},
            {"", "EFUL", "", "F UH L"},
            {"", "EE", "", "IY"},
            {"", "EARN", "", "ER N"},
            {" ", "EAR", "^", "ER"},
            {"", "EAD", "", "EH D"},
            {"#:", "EA", " ", "IY AH"},
            {"", "EA", "SU", "EH"},
            {"", "EA", "", "IY"},
            {"", "EIGH", "", "EY"},
            {"", "EI", "", "IY"},
            {" ", "EYE", "", "AY"},
            {"", "EY", "", "IY"},
            {"", "EU", "", "Y UW"},
            {"", "E", "", "EH"},
            // F
            {"", "FUL", "", "F UH L"},
            {"", "F", "", "F"},
            // G
            {"", "GIV", "", "G IH V"},
            {" ", "G", "I^", "G"},
            {"", "GE", "T", "G EH"},
            {"SU", "GGES", "", "G JH EH S"},
            {"", "GG", "", "G"},
            {" B#", "G", "", "G"},
            {"", "G", "+", "JH"},
            {"", "GREAT", "", "G R EY T"},
            {"#", "GH", "", ""},
            {"", "G", "", "G"},
            // H
            {" ", "HAV", "", "HH AE V"},
            {" ", "HERE", "", "HH IY R"},
            {" ", "HOUR", "", "AW ER"},
            {"", "HOW", "", "HH AW"},
            {"", "H", "#", "HH"},
            {"", "H", "", ""},
            // I
            {" ", "IN", "", "IH N"},
            {" ", "I", " ", "AY"},
            {"", "IN", "D", "AY N"},
            {"", "IER", "", "IY ER"},
            {"#:R", "IED", "", "IY D"},
            {"", "IED", " ", "AY D"},
            {"", "IEN", "", "IY EH N"},
            {"", "IE", "T", "AY EH"},
            {" :", "I", "%", "AY"},
            {"", "I", "%", "IY"},
            {"", "IE", "", "IY"},
            {"", "I", "^+:#", "IH"},
            {"", "IR", "#", "AY R"},
            {"", "IZ", "%", "AY Z"},
            {"", "IS", "%", "AY Z"},
            {"", "I", "D%", "AY"},
            {"+^", "I", "^+", "IH"},
            {"", "I", "T%", "AY"},
            {"#^:", "I", "^+", "IH"},
            {"", "I", "^+", "AY"},
            {"", "IR", "", "ER"},
            {"", "IGH", "", "AY"},
            {"", "ILD", "", "AY L D"},
            {"", "IGN", " ", "AY N"},
            {"", "IGN", "^", "AY N"},
            {"", "IGN", "%", "AY N"},
            {"", "IQUE", "", "IY K"},
            {"", "I", "", "IH"},
            // J
            {"", "J", "", "JH"},
            // K
            {" ", "K", "N", ""},
            {"", "K", "", "K"},
            // L
            {"", "LO", "C#", "L OW"},
            {"L", "L", "", ""},
            {"#^:", "L", "%", "AH L"},
            {"", "LEAD", "", "L IY D"},
            {"", "L", "", "L"},
            // M
            {"", "MOV", "", "M UW V"},
            {"", "M", "", "M"},
            // N
            {"E", "NG", "+", "N JH"},
            {"", "NG", "R", "NG G"},
            {"", "NG", "#", "NG G"},
            {"", "NGL", "%", "NG G AH L"},
            {"", "NG", "", "NG"},
            {"", "NK", "", "NG K"},
            {" ", "NOW", " ", "N AW"},
            {"", "N", "", "N"},
            // O
            {"", "OF", " ", "AH V"},
            {"", "OROUGH", "", "ER OW"},
            {"#:", "OR", " ", "ER"},
            {"#:", "ORS", " ", "ER Z"},
            {"", "OR", "", "AO R"},
            {" ", "ONE", "", "W AH N"},
            {"", "OW", "", "OW"},
            {" ", "OVER", "", "OW V ER"},
            {"", "OV", "", "AH V"},
            {"", "O", "^%", "OW"},
            {"", "O", "^EN", "OW"},
            {"", "O", "^I#", "OW"},
            {"", "OL", "D", "OW L"},
            {"", "OUGHT", "", "AO T"},
            {"", "OUGH", "", "AH F"},
            {" ", "OU", "", "AW"},
            {"H", "OU", "S#", "AW"},
            {"", "OUS", "", "AH S"},
            {"", "OUR", "", "AO R"},
            {"", "OULD", "", "UH D"},
            {"^", "OU", "^L", "AH"},
            {"", "OUP", "", "UW P"},
            {"", "OU", "", "AW"},
            {"", "OY", "", "OY"},
            {"", "OING", "", "OW IH NG"},
            {"", "OI", "", "OY"},
            {"", "OOR", "", "AO R"},
            {"", "OOK", "", "UH K"},
            {"", "OOD", "", "UH D"},
            {"", "OO", "", "UW"},
            {"", "O", "E", "OW"},
            {"", "O", " ", "OW"},
            {"", "OA", "", "OW"},
            {" ", "ONLY", "", "OW N L IY"},
            {" ", "ONCE", "", "W AH N S"},
            {"", "ON'T", "", "OW N T"},
            {"C", "O", "N", "AA"},
            {"", "O", "NG", "AO"},
            {" :^", "O", "N", "AH"},
            {"I", "ON", "", "AH N"},
            {"#:", "ON", " ", "AH N"},
            {"#^", "ON", "", "AH N"},
            {"", "O", "ST ", "OW"},
            {"", "OF", "^", "AO F"},
            {"", "OTHER", "", "AH DH ER"},
            {"", "OSS", " ", "AO S"},
            {"#^:", "OM", "", "AH M"},
            {"", "O", "", "AA"},
            // P
            {"", "PH", "", "F"},
            {"", "PEOP", "", "P IY P"},
            {"", "POW", "", "P AW"},
            {"", "PUT", " ", "P UH T"},
            {"", "P", "", "P"},
            // Q
            {"", "QUAR", "", "K W AO R"},
            {"", "QU", "", "K W"},
            {"", "Q", "", "K"},
            // R
            {" ", "RE", "^#", "R IY"},
            {"", "R", "", "R"},
            // S
            {"", "SH", "", "SH"},
            {"#", "SION", "", "ZH AH N"},
            {"", "SOME", "", "S AH M"},
            {"#", "SUR", "#", "ZH ER"},
            {"", "SUR", "#", "SH ER"},
            {"#", "SU", "#", "ZH UW"},
            {"#", "SSU", "#", "SH UW"},
            {"#", "SED", " ", "Z D"},
            {"#", "S", "#", "Z"},
            {"", "SAID", "", "S EH D"},
            {"^", "SION", "", "SH AH N"},
            {"", "S", "S", ""},
            {".", "S", " ", "Z"},
            {"#:.E", "S", " ", "Z"},
            {"#^:#", "S", " ", "S"},
            {"U", "S", " ", "S"},
            {" :#", "S", " ", "Z"},
            {" ", "SCH", "", "S K"},
            {"", "S", "C+", ""},
            {"#", "SM", "", "Z M"},
            {"#", "SN", "'", "Z AH N"},
            {"", "S", "", "S"},
            // T
            {" ", "THE", " ", "DH AH"},
            {"", "TO", " ", "T UW"},
            {"", "THAT", " ", "DH AE T"},
            {" ", "THIS", " ", "DH IH S"},
            {" ", "THEY", "", "DH EY"},
            {" ", "THERE", "", "DH EH R"},
            {"", "THER", "", "DH ER"},
            {"", "THEIR", "", "DH EH R"},
            {" ", "THAN", " ", "DH AE N"},
            {" ", "THEM", " ", "DH EH M"},
            {"", "THESE", " ", "DH IY Z"},
            {" ", "THEN", "", "DH EH N"},
            {"", "THROUGH", "", "TH R UW"},
            {"", "THOSE", "", "DH OW Z"},
            {"", "THOUGH", " ", "DH OW"},
            {" ", "THUS", "", "DH AH S"},
            {"", "TH", "", "TH"},
            {"#:", "TED", " ", "T IH D"},
            {"S", "TI", "#N", "CH"},
            {"", "TI", "O", "SH"},
            {"", "TI", "A", "SH"},
            {"", "TIEN", "", "SH AH N"},
            {"", "TUR", "#", "CH ER"},
            {"", "TU", "A", "CH UW"},
            {" ", "TWO", "", "T UW"},
            {"", "T", "", "T"},
            // U
            {" ", "UN", "I", "Y UW N"},
            {" ", "UN", "", "AH N"},
            {" ", "UPON", "", "AH P AO N"},
            {"@", "UR", "#", "UH R"},
            {"", "UR", "#", "Y UH R"},
            {"", "UR", "", "ER"},
            {"", "U", "^ ", "AH"},
            {"", "U", "^^", "AH"},
            {"", "UY", "", "AY"},
            {" G", "U", "#", ""},
            {"G", "U", "%", ""},
            {"G", "U", "#", "W"},
            {"#N", "U", "", "Y UW"},
            {"@", "U", "", "UW"},
            {"", "U", "", "Y UW"},
            // V
            {"", "VIEW", "", "V Y UW"},
            {"", "V", "", "V"},
            // W
            {" ", "WERE", "", "W ER"},
            {"", "WA", "S", "W AA"},
            {"", "WA", "T", "W AA"},
            {"", "WHERE", "", "W EH R"},
            {"", "WHAT", "", "W AA T"},
            {"", "WHOL", "", "HH OW L"},
            {"", "WHO", "", "HH UW"},
            {"", "WH", "", "W"},
            {"", "WAR", "", "W AO R"},
            {"", "WOR", "^", "W ER"},
            {"", "WR", "", "R"},
            {"", "W", "", "W"},
            // X
            {"", "X", "", "K S"},
            // Y
            {"", "YOUNG", "", "Y AH NG"},
            {" ", "YOU", "", "Y UW"},
            {" ", "YES", "", "Y EH S"},
            {" ", "Y", "", "Y"},
            {"#^:", "Y", " ", "IY"},
            {"#^:", "Y", "I", "IY"},
            {" :", "Y", " ", "AY"},
            {" :", "Y", "#", "AY"},
            {" :", "Y", "^+:#", "IH"},
            {" :", "Y", "^#", "AY"},
            {"", "Y", "", "IH"},
            // Z
            {"", "Z", "", "Z"},
            // '
            {"", "'", "", ""},
        };

        // The words the rules read wrongly, in upper case, sorted.
        constexpr std::pair<std::string_view, std::string_view> k_pronunciations[] = {
            {"A", "AH"},
            {"ABOUT", "AH B AW T"},
            {"ACROSS", "AH K R AO S"},
            {"AFTER", "AE F T ER"},
            {"AGAINST", "AH G EH N S T"},
            {"ALWAYS", "AO L W EY Z"},
            {"AN", "AE N"},
            {"AND", "AE N D"},
            {"ANY", "EH N IY"},
            {"ARE", "AA R"},
            {"AS", "AE Z"},
            {"BE", "B IY"},
            {"BECAUSE", "B IH K AO Z"},
            {"BEEN", "B IH N"},
            {"BEFORE", "B IH F AO R"},
            {"BOTH", "B OW TH"},
            {"BY", "B AY"},
            {"CAN'T", "K AE N T"},
            {"COME", "K AH M"},
            {"COULD", "K UH D"},
            {"DO", "D UW"},
            {"DOES", "D AH Z"},
            {"DON'T", "D OW N T"},
            {"DONE", "D AH N"},
            {"EVERY", "EH V R IY"},
            {"EYE", "AY"},
            {"FOR", "F AO R"},
            {"FRIEND", "F R EH N D"},
            {"FROM", "F R AH M"},
            {"GIVE", "G IH V"},
            {"GONE", "G AO N"},
            {"GOOD", "G UH D"},
            {"HAVE", "HH AE V"},
            {"HE", "HH IY"},
            {"HELLO", "HH AH L OW"},
            {"HERE", "HH IY R"},
            {"I", "AY"},
            {"I'M", "AY M"},
            {"IS", "IH Z"},
            {"IT'S", "IH T S"},
            {"KNOW", "N OW"},
            {"LIVE", "L IH V"},
            {"LOVE", "L AH V"},
            {"ME", "M IY"},
            {"MOVE", "M UW V"},
            {"MY", "M AY"},
            {"NO", "N OW"},
            {"NONE", "N AH N"},
            {"OF", "AH V"},
            {"OK", "OW K EY"},
            {"OKAY", "OW K EY"},
            {"ONE", "W AH N"},
            {"ONLY", "OW N L IY"},
            {"OUR", "AW ER"},
            {"PEOPLE", "P IY P AH L"},
            {"PUT", "P UH T"},
            {"SAID", "S EH D"},
            {"SAYS", "S EH Z"},
            {"SHE", "SH IY"},
            {"SHOULD", "SH UH D"},
            {"SO", "S OW"},
            {"SOME", "S AH M"},
            {"SURE", "SH UH R"},
            {"THE", "DH AH"},
            {"THERE", "DH EH R"},
            {"THEY", "DH EY"},
            {"TO", "T UW"},
            {"TWO", "T UW"},
            {"VERY", "V EH R IY"},
            {"WANT", "W AA N T"},
            {"WAS", "W AA Z"},
            {"WE", "W IY"},
            {"WERE", "W ER"},
            {"WHAT", "W AH T"},
            {"WHERE", "W EH R"},
            {"WHO", "HH UW"},
            {"WOMAN", "W UH M AH N"},
            {"WOMEN", "W IH M AH N"},
            {"WORLD", "W ER L D"},
            {"WOULD", "W UH D"},
            {"YOU", "Y UW"},
            {"YOUR", "Y AO R"},
        };

        static_assert(std::is_sorted(std::begin(k_pronunciations),
                                     std::end(k_pronunciations),
                                     [](const auto& a, const auto& b) { return a.first < b.first; }),
                      "the pronunciation list is looked up by bisection");

        bool is_vowel_letter(char c) noexcept
        {
            return c == 'A' || c == 'E' || c == 'I' || c == 'O' || c == 'U' || c == 'Y';
        }

        bool is_consonant_letter(char c) noexcept
        {
            return c >= 'A' && c <= 'Z' && !is_vowel_letter(c);
        }

        bool is_voiced_letter(char c) noexcept
        {
            return std::string_view{"BDVGJLMNRWZ"}.find(c) != std::string_view::npos;
        }

        bool is_front_vowel_letter(char c) noexcept
        {
            return c == 'E' || c == 'I' || c == 'Y';
        }

        // Whether the right context @p pattern fits the word from @p at on.
        bool right_fits(std::string_view pattern, std::string_view word, std::size_t at)
        {
            const auto letter = [&word](std::size_t i) { return i < word.size() ? word[i] : ' '; };
            for (std::size_t p = 0; p < pattern.size(); ++p)
            {
                const char c = pattern[p];
                switch (c)
                {
                case '#':
                    if (!is_vowel_letter(letter(at)))
                    {
                        return false;
                    }
                    while (is_vowel_letter(letter(at)))
                    {
                        ++at;
                    }
                    break;
                case ':':
                    while (is_consonant_letter(letter(at)))
                    {
                        ++at;
                    }
                    break;
                case '^':
                    if (!is_consonant_letter(letter(at)))
                    {
                        return false;
                    }
                    ++at;
                    break;
                case '.':
                    if (!is_voiced_letter(letter(at)))
                    {
                        return false;
                    }
                    ++at;
                    break;
                case '+':
                    if (!is_front_vowel_letter(letter(at)))
                    {
                        return false;
                    }
                    ++at;
                    break;
                case '%':
                {
                    // A suffix: ER, ES, ED, ING, ELY or E, the longest first.
                    const std::string_view rest = at < word.size() ? word.substr(at) : std::string_view{};
                    bool found = false;
                    for (const std::string_view suffix : {"ING", "ELY", "ER", "ES", "ED", "E"})
                    {
                        if (rest.substr(0, suffix.size()) == suffix)
                        {
                            at += suffix.size();
                            found = true;
                            break;
                        }
                    }
                    if (!found)
                    {
                        return false;
                    }
                    break;
                }
                case ' ':
                    if (letter(at) != ' ')
                    {
                        return false;
                    }
                    ++at;
                    break;
                default:
                    if (letter(at) != c)
                    {
                        return false;
                    }
                    ++at;
                    break;
                }
            }
            return true;
        }

        // Whether the left context @p pattern fits the word before @p at,
        // read from the match leftwards.
        bool left_fits(std::string_view pattern, std::string_view word, std::size_t at)
        {
            // `at` is the index of the match's first letter; i the next letter to the left, as a signed index.
            auto i = static_cast<std::ptrdiff_t>(at) - 1;
            const auto letter = [&word](std::ptrdiff_t index)
            { return index >= 0 && static_cast<std::size_t>(index) < word.size() ? word[index] : ' '; };
            for (std::size_t p = pattern.size(); p-- > 0;)
            {
                const char c = pattern[p];
                switch (c)
                {
                case '#':
                    if (!is_vowel_letter(letter(i)))
                    {
                        return false;
                    }
                    while (is_vowel_letter(letter(i)))
                    {
                        --i;
                    }
                    break;
                case ':':
                    while (is_consonant_letter(letter(i)))
                    {
                        --i;
                    }
                    break;
                case '^':
                    if (!is_consonant_letter(letter(i)))
                    {
                        return false;
                    }
                    --i;
                    break;
                case '.':
                    if (!is_voiced_letter(letter(i)))
                    {
                        return false;
                    }
                    --i;
                    break;
                case '+':
                    if (!is_front_vowel_letter(letter(i)))
                    {
                        return false;
                    }
                    --i;
                    break;
                case '&':
                    if (letter(i) == 'H' && (letter(i - 1) == 'C' || letter(i - 1) == 'S'))
                    {
                        i -= 2;
                    }
                    else if (std::string_view{"SCGZXJ"}.find(letter(i)) != std::string_view::npos)
                    {
                        --i;
                    }
                    else
                    {
                        return false;
                    }
                    break;
                case '@':
                    if (letter(i) == 'H' && (letter(i - 1) == 'T' || letter(i - 1) == 'C' || letter(i - 1) == 'S'))
                    {
                        i -= 2;
                    }
                    else if (std::string_view{"TSRDLZNJ"}.find(letter(i)) != std::string_view::npos)
                    {
                        --i;
                    }
                    else
                    {
                        return false;
                    }
                    break;
                case ' ':
                    if (letter(i) != ' ')
                    {
                        return false;
                    }
                    --i;
                    break;
                default:
                    if (letter(i) != c)
                    {
                        return false;
                    }
                    --i;
                    break;
                }
            }
            return true;
        }

        void append_phonemes(std::string_view text, std::vector<phoneme>& out)
        {
            while (!text.empty())
            {
                const std::size_t space = text.find(' ');
                const std::string_view name = text.substr(0, space);
                if (const std::optional<phoneme> p = find_phoneme(name); p.has_value())
                {
                    out.push_back(*p);
                }
                text = space == std::string_view::npos ? std::string_view{} : text.substr(space + 1);
            }
        }

        face_pose pose(std::initializer_list<std::pair<face_shape, float>> weights)
        {
            return face_pose{weights};
        }
    } // namespace

    std::string_view viseme_name(viseme v) noexcept
    {
        const auto index = static_cast<std::size_t>(v);
        return index < k_viseme_names.size() ? k_viseme_names[index] : std::string_view{};
    }

    std::optional<viseme> find_viseme(std::string_view name) noexcept
    {
        for (std::size_t v = 0; v < k_viseme_names.size(); ++v)
        {
            if (k_viseme_names[v] == name)
            {
                return static_cast<viseme>(v);
            }
        }
        return std::nullopt;
    }

    const face_pose& default_viseme_pose(viseme v)
    {
        using s = face_shape;
        static const std::array<face_pose, viseme_count> poses{
            pose({}),
            pose({{s::mouth_close, 0.4f}, {s::mouth_press_left, 0.5f}, {s::mouth_press_right, 0.5f}}),
            pose({{s::jaw_open, 0.1f},
                  {s::mouth_roll_lower, 0.5f},
                  {s::mouth_upper_up_left, 0.2f},
                  {s::mouth_upper_up_right, 0.2f}}),
            pose({{s::jaw_open, 0.15f}, {s::tongue_out, 0.4f}}),
            pose({{s::jaw_open, 0.2f}, {s::mouth_stretch_left, 0.2f}, {s::mouth_stretch_right, 0.2f}}),
            pose({{s::jaw_open, 0.25f}, {s::mouth_stretch_left, 0.15f}, {s::mouth_stretch_right, 0.15f}}),
            pose({{s::jaw_open, 0.15f}, {s::mouth_funnel, 0.5f}, {s::mouth_pucker, 0.2f}}),
            pose({{s::jaw_open, 0.1f}, {s::mouth_stretch_left, 0.4f}, {s::mouth_stretch_right, 0.4f}}),
            pose({{s::jaw_open, 0.2f}, {s::mouth_close, 0.1f}}),
            pose({{s::jaw_open, 0.2f}, {s::mouth_funnel, 0.3f}, {s::mouth_pucker, 0.3f}}),
            pose({{s::jaw_open, 0.7f}, {s::mouth_stretch_left, 0.1f}, {s::mouth_stretch_right, 0.1f}}),
            pose({{s::jaw_open, 0.4f}, {s::mouth_stretch_left, 0.4f}, {s::mouth_stretch_right, 0.4f}}),
            pose({{s::jaw_open, 0.3f}, {s::mouth_smile_left, 0.3f}, {s::mouth_smile_right, 0.3f}}),
            pose({{s::jaw_open, 0.5f}, {s::mouth_funnel, 0.6f}}),
            pose({{s::jaw_open, 0.25f}, {s::mouth_pucker, 0.8f}}),
        };
        return poses[std::min(static_cast<std::size_t>(v), viseme_count - 1)];
    }

    std::string_view phoneme_name(phoneme p) noexcept
    {
        const auto index = static_cast<std::size_t>(p);
        return index < k_phoneme_names.size() ? k_phoneme_names[index] : std::string_view{};
    }

    std::optional<phoneme> find_phoneme(std::string_view name) noexcept
    {
        if (!name.empty() && name.back() >= '0' && name.back() <= '2')
        {
            name.remove_suffix(1);
        }
        for (std::size_t p = 0; p < k_phoneme_names.size(); ++p)
        {
            const std::string_view known = k_phoneme_names[p];
            if (known.size() == name.size() &&
                std::equal(known.begin(),
                           known.end(),
                           name.begin(),
                           [](char a, char b) { return a == std::toupper(static_cast<unsigned char>(b)); }))
            {
                return static_cast<phoneme>(p);
            }
        }
        return std::nullopt;
    }

    bool is_vowel(phoneme p) noexcept
    {
        switch (p)
        {
        case phoneme::aa:
        case phoneme::ae:
        case phoneme::ah:
        case phoneme::ao:
        case phoneme::aw:
        case phoneme::ay:
        case phoneme::eh:
        case phoneme::er:
        case phoneme::ey:
        case phoneme::ih:
        case phoneme::iy:
        case phoneme::ow:
        case phoneme::oy:
        case phoneme::uh:
        case phoneme::uw:
            return true;
        default:
            return false;
        }
    }

    viseme phoneme_viseme(phoneme p) noexcept
    {
        switch (p)
        {
        case phoneme::p:
        case phoneme::b:
        case phoneme::m:
            return viseme::pp;
        case phoneme::f:
        case phoneme::v:
            return viseme::ff;
        case phoneme::th:
        case phoneme::dh:
            return viseme::th;
        case phoneme::t:
        case phoneme::d:
            return viseme::dd;
        case phoneme::k:
        case phoneme::g:
        case phoneme::ng:
            return viseme::kk;
        case phoneme::ch:
        case phoneme::jh:
        case phoneme::sh:
        case phoneme::zh:
            return viseme::ch;
        case phoneme::s:
        case phoneme::z:
            return viseme::ss;
        case phoneme::n:
        case phoneme::l:
            return viseme::nn;
        case phoneme::r:
        case phoneme::er:
            return viseme::rr;
        case phoneme::eh:
        case phoneme::ey:
            return viseme::e;
        case phoneme::ih:
        case phoneme::iy:
        case phoneme::y:
            return viseme::ih;
        case phoneme::ao:
        case phoneme::ow:
        case phoneme::oy:
            return viseme::oh;
        case phoneme::uw:
        case phoneme::uh:
        case phoneme::w:
            return viseme::ou;
        default:
            return viseme::aa;
        }
    }

    float phoneme_weight(phoneme p) noexcept
    {
        switch (p)
        {
        case phoneme::aw:
        case phoneme::ay:
        case phoneme::ey:
        case phoneme::ow:
        case phoneme::oy:
            return 1.6f;
        case phoneme::p:
        case phoneme::b:
        case phoneme::t:
        case phoneme::d:
        case phoneme::k:
        case phoneme::g:
            return 0.8f;
        default:
            return is_vowel(p) ? 1.3f : 1.0f;
        }
    }

    std::vector<phoneme> word_phonemes(std::string_view word)
    {
        std::string upper;
        upper.reserve(word.size());
        for (const char c : word)
        {
            if (std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '\'')
            {
                upper.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
            }
        }
        std::vector<phoneme> out;
        if (std::none_of(upper.begin(), upper.end(), [](char c) { return c != '\''; }))
        {
            return out;
        }
        const auto listed =
            std::lower_bound(std::begin(k_pronunciations),
                             std::end(k_pronunciations),
                             upper,
                             [](const auto& entry, const std::string& key) { return entry.first < key; });
        if (listed != std::end(k_pronunciations) && listed->first == upper)
        {
            append_phonemes(listed->second, out);
            return out;
        }
        const std::string_view text{upper};
        std::size_t at = 0;
        while (at < text.size())
        {
            bool matched = false;
            for (const letter_rule& rule : k_rules)
            {
                if (rule.match.front() != text[at] || text.substr(at, rule.match.size()) != rule.match ||
                    !left_fits(rule.left, text, at) || !right_fits(rule.right, text, at + rule.match.size()))
                {
                    continue;
                }
                append_phonemes(rule.phonemes, out);
                at += rule.match.size();
                matched = true;
                break;
            }
            if (!matched)
            {
                ++at;
            }
        }
        return out;
    }

    std::vector<std::string> transcript_words(std::string_view text)
    {
        std::vector<std::string> words;
        std::string word;
        for (const char c : text)
        {
            const auto byte = static_cast<unsigned char>(c);
            if (byte < 0x80 && (std::isalpha(byte) != 0 || c == '\''))
            {
                word.push_back(c);
                continue;
            }
            if (!word.empty())
            {
                words.push_back(std::move(word));
                word.clear();
            }
        }
        if (!word.empty())
        {
            words.push_back(std::move(word));
        }
        return words;
    }
} // namespace assets
