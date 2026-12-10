// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <string>

#include <core/sha256.hpp>

TEST_CASE("sha256: digests match the published test vectors")
{
    CHECK(core::sha256::to_hex(core::sha256::of("")) ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(core::sha256::to_hex(core::sha256::of("abc")) ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(core::sha256::to_hex(core::sha256::of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")) ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    const std::string million(1000000, 'a');
    CHECK(core::sha256::to_hex(core::sha256::of(million)) ==
          "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST_CASE("sha256: hashing in pieces of any size gives the digest of the whole")
{
    std::string text;
    for (int i = 0; i < 300; ++i)
    {
        text += static_cast<char>('a' + i % 26);
    }
    const core::sha256_digest whole = core::sha256::of(text);
    for (const std::size_t piece : {1u, 3u, 55u, 56u, 63u, 64u, 65u, 200u})
    {
        CAPTURE(piece);
        core::sha256 hasher;
        for (std::size_t at = 0; at < text.size(); at += piece)
        {
            hasher.update(std::string_view{text}.substr(at, piece));
        }
        CHECK(hasher.finish() == whole);
    }
}
