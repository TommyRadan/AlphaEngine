// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <core/math/math.hpp>
#include <runtime/reflection.hpp>
#include <runtime/replication/replicated_component.hpp>
#include <runtime/replication/replication_codec.hpp>

// The wire form of replication: values and deltas written and read back.

namespace
{
    namespace rep = runtime::replication;
    using core::math::quat;
    using core::math::vec2;
    using core::math::vec3;
    using core::math::vec4;

    std::optional<runtime::field_value> round_trip(const runtime::field_value& value)
    {
        rep::byte_writer out;
        rep::encode_value(out, value);
        rep::byte_reader in{out.data()};
        std::optional<runtime::field_value> back = rep::decode_value(in);
        CHECK(in.done());
        return back;
    }
} // namespace

TEST_CASE("replication codec: integers round-trip, small ones short")
{
    rep::byte_writer out;
    out.varint(0);
    out.varint(127);
    out.varint(128);
    out.varint(std::numeric_limits<std::uint64_t>::max());
    out.svarint(-1);
    out.svarint(std::numeric_limits<std::int64_t>::min());
    out.u16(0xBEEF);
    out.u32(0xDEADBEEF);
    out.f32(-2.5f);
    out.text("hello");

    rep::byte_reader in{out.data()};
    std::uint64_t u = 1;
    CHECK((in.varint(u) && u == 0));
    CHECK((in.varint(u) && u == 127));
    CHECK((in.varint(u) && u == 128));
    CHECK((in.varint(u) && u == std::numeric_limits<std::uint64_t>::max()));
    std::int64_t s = 0;
    CHECK((in.svarint(s) && s == -1));
    CHECK((in.svarint(s) && s == std::numeric_limits<std::int64_t>::min()));
    std::uint16_t a = 0;
    CHECK((in.u16(a) && a == 0xBEEF));
    std::uint32_t b = 0;
    CHECK((in.u32(b) && b == 0xDEADBEEF));
    float f = 0.0f;
    CHECK((in.f32(f) && f == -2.5f));
    std::string text;
    CHECK((in.text(text) && text == "hello"));
    CHECK(in.done());
    CHECK(in.good());

    rep::byte_writer small;
    small.svarint(-3);
    CHECK(small.size() == 1);
}

TEST_CASE("replication codec: a read past the end fails and leaves the reader failed")
{
    rep::byte_writer out;
    out.u32(7);
    out.truncate(2);
    rep::byte_reader in{out.data()};
    std::uint32_t value = 0;
    CHECK_FALSE(in.u32(value));
    CHECK_FALSE(in.good());
    std::uint8_t byte = 0;
    CHECK_FALSE(in.u8(byte));
}

TEST_CASE("replication codec: every kind of value round-trips")
{
    runtime::object_value object;
    object.type = "physics_material";
    object.fields.push_back({"friction", 0.25f});
    object.fields.push_back({"name", std::string{"ice"}});

    const std::vector<runtime::field_value> values{
        true,
        false,
        std::int64_t{-123456789},
        3.25f,
        vec2{1.0f, -2.0f},
        vec3{1.0f, 2.0f, 3.0f},
        vec4{4.0f, 3.0f, 2.0f, 1.0f},
        quat{0.5f, 0.5f, -0.5f, 0.5f},
        std::string{"a string"},
        object,
        std::vector<vec3>{{0.0f, 1.0f, 2.0f}, {3.0f, 4.0f, 5.0f}},
    };
    for (const runtime::field_value& value : values)
    {
        const std::optional<runtime::field_value> back = round_trip(value);
        REQUIRE(back.has_value());
        CHECK(rep::same_value(*back, value));
    }
}

TEST_CASE("replication codec: values of another kind or a float of other bits differ")
{
    CHECK_FALSE(rep::same_value(runtime::field_value{1.0f}, runtime::field_value{std::int64_t{1}}));
    CHECK_FALSE(rep::same_value(runtime::field_value{0.0f}, runtime::field_value{-0.0f}));
    CHECK(rep::same_value(runtime::field_value{vec3{1.0f, 2.0f, 3.0f}}, runtime::field_value{vec3{1.0f, 2.0f, 3.0f}}));
}

TEST_CASE("replication codec: bytes that are not a value decode to nothing")
{
    rep::byte_writer out;
    out.u8(200);
    rep::byte_reader in{out.data()};
    CHECK_FALSE(rep::decode_value(in).has_value());

    rep::byte_writer cut;
    rep::encode_value(cut, runtime::field_value{vec3{1.0f, 2.0f, 3.0f}});
    cut.truncate(cut.size() - 1);
    rep::byte_reader cut_in{cut.data()};
    CHECK_FALSE(rep::decode_value(cut_in).has_value());
}

TEST_CASE("replication codec: a delta carries only the values that changed")
{
    const rep::entity_state baseline{vec3{0.0f, 0.0f, 0.0f}, quat{1.0f, 0.0f, 0.0f, 0.0f}, true, std::int64_t{5}};
    rep::entity_state current = baseline;
    current[0] = vec3{1.0f, 0.0f, 0.0f};
    current[3] = std::int64_t{6};

    rep::byte_writer full;
    CHECK(rep::encode_delta(full, nullptr, current) == 4);
    rep::byte_writer delta;
    CHECK(rep::encode_delta(delta, &baseline, current) == 2);
    CHECK(delta.size() < full.size());

    rep::byte_reader in{delta.data()};
    const std::optional<rep::entity_state> back = rep::decode_delta(in, &baseline);
    REQUIRE(back.has_value());
    REQUIRE(back->size() == current.size());
    for (std::size_t i = 0; i < current.size(); ++i)
    {
        CHECK(rep::same_value((*back)[i], current[i]));
    }
    CHECK(in.done());

    rep::byte_writer unchanged;
    CHECK(rep::encode_delta(unchanged, &baseline, baseline) == 0);
    CHECK(unchanged.size() <= 2);
}

TEST_CASE("replication codec: a full state decodes without a baseline, a delta does not")
{
    const rep::entity_state baseline{vec3{0.0f, 0.0f, 0.0f}, std::int64_t{1}};
    rep::entity_state current = baseline;
    current[1] = std::int64_t{2};

    rep::byte_writer full;
    rep::encode_delta(full, nullptr, current);
    rep::byte_reader full_in{full.data()};
    const std::optional<rep::entity_state> whole = rep::decode_delta(full_in, nullptr);
    REQUIRE(whole.has_value());
    CHECK(whole->size() == 2);

    rep::byte_writer delta;
    rep::encode_delta(delta, &baseline, current);
    rep::byte_reader delta_in{delta.data()};
    CHECK_FALSE(rep::decode_delta(delta_in, nullptr).has_value());

    // A baseline of another count is replaced by the full state.
    const rep::entity_state shorter{vec3{0.0f, 0.0f, 0.0f}};
    rep::byte_writer resized;
    CHECK(rep::encode_delta(resized, &shorter, current) == 2);
}

TEST_CASE("replication codec: sequence numbers compare across the wrap")
{
    CHECK(rep::sequence_difference(5, 3) == 2);
    CHECK(rep::sequence_difference(3, 5) == -2);
    CHECK(rep::sequence_difference(1, 65535) == 2);
    CHECK(rep::sequence_difference(65535, 1) == -2);
}

TEST_CASE("replicated component: its properties split on commas and spaces, position and rotation by default")
{
    runtime::replicated_component component;
    CHECK(component.property_names() == std::vector<std::string>{"position", "rotation"});
    component.properties = "position, rigidbody.linear_velocity  script.health,active";
    CHECK(component.property_names() ==
          std::vector<std::string>{"position", "rigidbody.linear_velocity", "script.health", "active"});
    CHECK(runtime::replication_authority_name(runtime::replication_authority::owner) == "owner");
}
