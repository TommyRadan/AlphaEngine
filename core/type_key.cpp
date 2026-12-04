// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/type_key.hpp>

#include <cstdint>
#include <string_view>

#include <core/hash.hpp>

core::type_key core::type_key_of(std::type_index type) noexcept
{
#if defined(_MSC_VER)
    // MSVC hashes the decorated name, which is the same in every binary
    // and differs between anonymous namespaces.
    return type_key{static_cast<std::uint64_t>(type.hash_code())};
#else
    const std::string_view name{type.name()};
    fnv1a_64_hasher hasher;
    hasher.mix(name);
    // The Itanium ABI names every anonymous namespace _GLOBAL__N_1, so two
    // translation units' types of one name would share it. The address of
    // the name tells them apart: each translation unit holds its own (a
    // type with internal linkage), and libstdc++'s hash_code hashes the
    // name alone. Neither type leaves its binary.
    if (name.find("_GLOBAL__N") != std::string_view::npos)
    {
        hasher.mix_value(reinterpret_cast<std::uintptr_t>(name.data())); // NOLINT(*-reinterpret-cast)
    }
    return type_key{hasher.state == 0 ? 1 : hasher.state};
#endif
}
