// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <vector>

#include <rendering_engine/gpu/resource_state.hpp>

using rendering_engine::gpu::buffer_read_states;
using rendering_engine::gpu::queue_kind;
using rendering_engine::gpu::resource_state;
using rendering_engine::gpu::resource_state_tracker;
using rendering_engine::gpu::single_subresource;
using rendering_engine::gpu::subresource_range;
using rendering_engine::gpu::texture_track_desc;
using rendering_engine::gpu::texture_transition;
using rendering_engine::gpu::transition_batch;

namespace
{
    // A sampled texture of @p mips levels and @p layers layers, resting in the shader-read state it starts in.
    texture_track_desc sampled(uint32_t mips = 1, uint32_t layers = 1)
    {
        return texture_track_desc{mips, layers, resource_state::shader_read, resource_state::shader_read};
    }

    constexpr uint64_t k_texture = 1;
    constexpr uint64_t k_other_texture = 2;
    constexpr uint64_t k_buffer = 100;

    // The texture transitions of a single batch; fails the test when there is not exactly one batch.
    std::vector<texture_transition> single_batch(const std::vector<transition_batch>& batches)
    {
        REQUIRE(batches.size() == 1);
        return batches.front().textures;
    }
} // namespace

TEST_CASE("resource state: a read in the state a texture rests in records nothing")
{
    resource_state_tracker tracker;
    CHECK(tracker.use_texture(k_texture, sampled(), {}, resource_state::shader_read));
    CHECK_FALSE(tracker.has_pending());
    CHECK(tracker.take().empty());
}

TEST_CASE("resource state: a render target moves into the attachment state and back to rest")
{
    resource_state_tracker tracker;
    REQUIRE(tracker.use_texture(k_texture, sampled(), {}, resource_state::render_target, true));
    auto transitions = single_batch(tracker.take());
    REQUIRE(transitions.size() == 1);
    CHECK(transitions[0].before == resource_state::shader_read);
    CHECK(transitions[0].after == resource_state::render_target);
    CHECK(transitions[0].discard);
    CHECK(tracker.texture_state(k_texture, 0, 0) == resource_state::render_target);

    tracker.rest_all();
    transitions = single_batch(tracker.take());
    REQUIRE(transitions.size() == 1);
    CHECK(transitions[0].before == resource_state::render_target);
    CHECK(transitions[0].after == resource_state::shader_read);
    CHECK_FALSE(transitions[0].discard);
    CHECK(tracker.texture_state(k_texture, 0, 0) == resource_state::shader_read);

    // Nothing is left out of rest.
    tracker.rest_all();
    CHECK(tracker.take().empty());
}

TEST_CASE("resource state: a write in the state it is already in still orders against the previous write")
{
    resource_state_tracker tracker;
    tracker.use_texture(k_texture, sampled(), {}, resource_state::render_target);
    tracker.take();
    tracker.use_texture(k_texture, sampled(), {}, resource_state::render_target);
    const auto transitions = single_batch(tracker.take());
    REQUIRE(transitions.size() == 1);
    CHECK(transitions[0].before == resource_state::render_target);
    CHECK(transitions[0].after == resource_state::render_target);
}

TEST_CASE("resource state: uses between two takes coalesce into one transition per subresource")
{
    resource_state_tracker tracker;
    tracker.use_texture(k_texture, sampled(), {}, resource_state::render_target);
    tracker.take();

    // The next pass loads the same target: returning it to rest and
    // opening it again is one attachment-to-attachment dependency.
    tracker.rest_all();
    tracker.use_texture(k_texture, sampled(), {}, resource_state::render_target);
    auto transitions = single_batch(tracker.take());
    REQUIRE(transitions.size() == 1);
    CHECK(transitions[0].before == resource_state::render_target);
    CHECK(transitions[0].after == resource_state::render_target);

    // A read that ends where it started is dropped.
    tracker.rest_all();
    tracker.take();
    tracker.use_texture(k_texture, sampled(), {}, resource_state::copy_src);
    tracker.use_texture(k_texture, sampled(), {}, resource_state::shader_read);
    CHECK_FALSE(tracker.has_pending());
    CHECK(tracker.take().empty());
}

TEST_CASE("resource state: each mip of a chain is tracked on its own")
{
    resource_state_tracker tracker;
    const texture_track_desc chain = sampled(4);

    // Down a bloom chain: mip 0 is rendered, then sampled while mip 1 is rendered.
    tracker.use_texture(k_texture, chain, single_subresource(0, 0), resource_state::render_target, true);
    tracker.take();
    tracker.rest_all();
    tracker.use_texture(k_texture, chain, single_subresource(1, 0), resource_state::render_target, true);
    const auto transitions = single_batch(tracker.take());
    REQUIRE(transitions.size() == 2);
    CHECK(transitions[0].range == single_subresource(0, 0));
    CHECK(transitions[0].before == resource_state::render_target);
    CHECK(transitions[0].after == resource_state::shader_read);
    CHECK(transitions[1].range == single_subresource(1, 0));
    CHECK(transitions[1].before == resource_state::shader_read);
    CHECK(transitions[1].after == resource_state::render_target);

    CHECK(tracker.texture_state(k_texture, 0, 0) == resource_state::shader_read);
    CHECK(tracker.texture_state(k_texture, 1, 0) == resource_state::render_target);
    CHECK(tracker.texture_state(k_texture, 2, 0) == resource_state::shader_read);
}

TEST_CASE("resource state: adjacent subresources with equal transitions merge into one range")
{
    resource_state_tracker tracker;
    const texture_track_desc cube = sampled(3, 6);
    tracker.use_texture(k_texture, cube, {}, resource_state::copy_dst, true);
    auto transitions = single_batch(tracker.take());
    REQUIRE(transitions.size() == 1);
    CHECK(transitions[0].range == subresource_range{0, 3, 0, 6});

    // Two faces' second mip: the same mip run on adjacent layers merges.
    tracker.use_texture(k_texture, cube, subresource_range{1, 1, 2, 2}, resource_state::copy_src);
    transitions = single_batch(tracker.take());
    REQUIRE(transitions.size() == 1);
    CHECK(transitions[0].range == subresource_range{1, 1, 2, 2});
    CHECK(transitions[0].before == resource_state::copy_dst);
    CHECK(transitions[0].after == resource_state::copy_src);

    // The rest rests as the remaining runs: per layer, mips 0 and 2 differ from mip 1.
    tracker.rest_all();
    transitions = single_batch(tracker.take());
    for (const texture_transition& t : transitions)
    {
        CHECK(t.after == resource_state::shader_read);
    }
    CHECK(tracker.texture_state(k_texture, 1, 3) == resource_state::shader_read);
}

TEST_CASE("resource state: a range outside the texture is refused")
{
    resource_state_tracker tracker;
    CHECK_FALSE(tracker.use_texture(k_texture, sampled(2), single_subresource(2, 0), resource_state::copy_dst));
    CHECK_FALSE(tracker.use_texture(k_texture, sampled(2), subresource_range{0, 3, 0, 1}, resource_state::copy_dst));
    CHECK_FALSE(tracker.use_texture(k_texture, sampled(2), subresource_range{0, 0, 0, 1}, resource_state::copy_dst));
    CHECK(tracker.take().empty());
}

TEST_CASE("resource state: a texture with undefined contents is transitioned from undefined")
{
    resource_state_tracker tracker;
    const texture_track_desc swapchain{1, 1, resource_state::undefined, resource_state::present};
    tracker.use_texture(k_texture, swapchain, {}, resource_state::render_target, true);
    tracker.rest_all();
    // With no command recorded between them, the two uses coalesce into one
    // transition; a backend takes the transitions before every command it
    // records, which keeps the uses of the second tracker below apart.
    auto transitions = single_batch(tracker.take());
    REQUIRE(transitions.size() == 1);
    CHECK(transitions[0].before == resource_state::undefined);
    CHECK(transitions[0].after == resource_state::present);

    resource_state_tracker second;
    second.use_texture(k_other_texture, swapchain, {}, resource_state::render_target, true);
    transitions = single_batch(second.take());
    REQUIRE(transitions.size() == 1);
    CHECK(transitions[0].before == resource_state::undefined);
    CHECK(transitions[0].after == resource_state::render_target);
    second.rest_all();
    transitions = single_batch(second.take());
    REQUIRE(transitions.size() == 1);
    CHECK(transitions[0].before == resource_state::render_target);
    CHECK(transitions[0].after == resource_state::present);
}

TEST_CASE("resource state: buffer reads the current read states cover are free")
{
    resource_state_tracker tracker;
    CHECK(tracker.use_buffer(k_buffer, buffer_read_states, buffer_read_states, resource_state::vertex_buffer));
    CHECK(tracker.use_buffer(k_buffer, buffer_read_states, buffer_read_states, resource_state::uniform_buffer));
    CHECK(tracker.take().empty());
    CHECK(tracker.buffer_state(k_buffer) == buffer_read_states);
}

TEST_CASE("resource state: a buffer read after a write makes every read state visible at once")
{
    resource_state_tracker tracker;
    tracker.use_buffer(k_buffer, buffer_read_states, buffer_read_states, resource_state::storage);
    auto batches = tracker.take();
    REQUIRE(batches.size() == 1);
    REQUIRE(batches[0].buffers.size() == 1);
    CHECK(batches[0].buffers[0].before == buffer_read_states);
    CHECK(batches[0].buffers[0].after == resource_state::storage);

    tracker.use_buffer(k_buffer, buffer_read_states, buffer_read_states, resource_state::indirect_buffer);
    batches = tracker.take();
    REQUIRE(batches.size() == 1);
    REQUIRE(batches[0].buffers.size() == 1);
    CHECK(batches[0].buffers[0].before == resource_state::storage);
    CHECK(batches[0].buffers[0].after == buffer_read_states);

    // The vertex read that follows is already covered.
    tracker.use_buffer(k_buffer, buffer_read_states, buffer_read_states, resource_state::vertex_buffer);
    CHECK(tracker.take().empty());

    // Two writes in a row still order.
    tracker.use_buffer(k_buffer, buffer_read_states, buffer_read_states, resource_state::copy_dst);
    tracker.take();
    tracker.use_buffer(k_buffer, buffer_read_states, buffer_read_states, resource_state::copy_dst);
    batches = tracker.take();
    REQUIRE(batches.size() == 1);
    CHECK(batches[0].buffers[0].before == resource_state::copy_dst);
    CHECK(batches[0].buffers[0].after == resource_state::copy_dst);
}

TEST_CASE("resource state: an ownership transfer is released by one queue and acquired by the other")
{
    resource_state_tracker graphics{queue_kind::graphics};
    resource_state_tracker compute{queue_kind::compute};
    const texture_track_desc desc = sampled(2);

    graphics.use_texture(k_texture, desc, {}, resource_state::render_target);
    CHECK(graphics.release_texture(k_texture, desc, {}, queue_kind::compute));
    auto batches = graphics.take();
    // The attachment write comes first, the release in a barrier of its own after it.
    REQUIRE(batches.size() == 2);
    REQUIRE(batches[1].textures.size() == 1);
    const texture_transition release = batches[1].textures[0];
    CHECK(release.src_queue == queue_kind::graphics);
    CHECK(release.dst_queue == queue_kind::compute);
    CHECK(release.before == resource_state::render_target);
    CHECK(release.after == resource_state::render_target);
    CHECK(release.range == subresource_range{0, 2, 0, 1});

    // Released subresources are no longer the graphics queue's to use or rest.
    CHECK_FALSE(graphics.use_texture(k_texture, desc, {}, resource_state::shader_read));
    graphics.rest_all();
    CHECK(graphics.take().empty());

    CHECK(compute.acquire_texture(k_texture, desc, {}, queue_kind::graphics, resource_state::render_target));
    CHECK(compute.use_texture(k_texture, desc, {}, resource_state::shader_read));
    batches = compute.take();
    REQUIRE(batches.size() == 2);
    REQUIRE(batches[0].textures.size() == 1);
    CHECK(batches[0].textures[0].src_queue == queue_kind::graphics);
    CHECK(batches[0].textures[0].dst_queue == queue_kind::compute);
    CHECK(batches[0].textures[0].before == release.before);
    CHECK(batches[0].textures[0].after == release.after);
    REQUIRE(batches[1].textures.size() == 1);
    CHECK(batches[1].textures[0].before == resource_state::render_target);
    CHECK(batches[1].textures[0].after == resource_state::shader_read);

    // Acquiring what the queue already owns is refused.
    CHECK_FALSE(compute.acquire_texture(k_texture, desc, {}, queue_kind::graphics, resource_state::shader_read));
}

TEST_CASE("resource state: a buffer changes queue the same way")
{
    resource_state_tracker graphics{queue_kind::graphics};
    resource_state_tracker transfer{queue_kind::transfer};

    CHECK(transfer.acquire_buffer(
        k_buffer, buffer_read_states, buffer_read_states, queue_kind::graphics, buffer_read_states));
    CHECK(transfer.use_buffer(k_buffer, buffer_read_states, buffer_read_states, resource_state::copy_dst));
    CHECK(transfer.release_buffer(k_buffer, buffer_read_states, buffer_read_states, queue_kind::graphics));
    const auto batches = transfer.take();
    REQUIRE(batches.size() == 3);
    CHECK(batches[0].buffers[0].src_queue == queue_kind::graphics);
    CHECK(batches[1].buffers[0].after == resource_state::copy_dst);
    CHECK(batches[2].buffers[0].dst_queue == queue_kind::graphics);
    CHECK_FALSE(transfer.use_buffer(k_buffer, buffer_read_states, buffer_read_states, resource_state::copy_dst));

    CHECK(graphics.release_buffer(k_buffer, buffer_read_states, buffer_read_states, queue_kind::transfer));
    CHECK(graphics.acquire_buffer(
        k_buffer, buffer_read_states, buffer_read_states, queue_kind::transfer, resource_state::copy_dst));
    CHECK(graphics.buffer_state(k_buffer) == resource_state::copy_dst);
}

TEST_CASE("resource state: reset forgets every resource")
{
    resource_state_tracker tracker;
    tracker.use_texture(k_texture, sampled(), {}, resource_state::render_target);
    tracker.reset();
    CHECK_FALSE(tracker.has_pending());
    CHECK(tracker.texture_state(k_texture, 0, 0) == resource_state::undefined);
}

TEST_CASE("resource state: a held texture stays in its state through a rest until the next take")
{
    resource_state_tracker tracker;
    tracker.use_texture(k_texture, sampled(), {}, resource_state::render_target);
    tracker.use_texture(k_other_texture, sampled(), {}, resource_state::render_target);
    tracker.take();

    // The held texture moves into its new state; the rest that follows
    // returns only the other one, in the same batch.
    tracker.use_texture(k_texture, sampled(), {}, resource_state::storage);
    REQUIRE(tracker.hold_texture(k_texture, sampled(), {}));
    tracker.rest_all();
    const auto transitions = single_batch(tracker.take());
    REQUIRE(transitions.size() == 2);
    CHECK(tracker.texture_state(k_texture, 0, 0) == resource_state::storage);
    CHECK(tracker.texture_state(k_other_texture, 0, 0) == resource_state::shader_read);

    // The take released the hold: the next rest returns it too.
    tracker.rest_all();
    const auto rested = single_batch(tracker.take());
    REQUIRE(rested.size() == 1);
    CHECK(rested[0].key == k_texture);
    CHECK(rested[0].before == resource_state::storage);
    CHECK(rested[0].after == resource_state::shader_read);
}

TEST_CASE("resource state: releasing the holds lets a rest return what was held")
{
    resource_state_tracker tracker;
    tracker.use_texture(k_texture, sampled(), {}, resource_state::render_target);
    tracker.hold_texture(k_texture, sampled(), {});
    tracker.release_holds();
    tracker.rest_all();
    // Moved out and back within one batch: nothing to issue.
    CHECK(tracker.take().empty());
    CHECK(tracker.texture_state(k_texture, 0, 0) == resource_state::shader_read);
}

TEST_CASE("resource state: holding a range outside the texture holds nothing")
{
    resource_state_tracker tracker;
    CHECK_FALSE(tracker.hold_texture(k_texture, sampled(), single_subresource(1, 0)));
}
