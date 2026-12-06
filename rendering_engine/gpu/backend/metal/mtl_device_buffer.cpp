// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mtl_device_buffer.cpp
 * @brief Buffers, the transfer batch and the per-frame upload ring of the Metal device.
 *
 * A @c stream_data buffer, which the host writes in place and reads
 * back, is in shared memory. Every other buffer is in private memory and
 * is written through a staging copy that a blit in the open transfer
 * batch moves into it; the batch is committed ahead of the next command
 * buffer, and the queue runs it after the work committed before it, with
 * Metal ordering the blit against every read of the buffer. So a write
 * lands before every later read and after every earlier one, which is
 * what @c device::write_buffer promises for both @c static_data and
 * @c dynamic_data buffers, without a copy per frame slot.
 *
 * A small uniform buffer (@c mtl_device::sub_allocated) is a block of a
 * private uniform page rather than a buffer of its own, since a Metal
 * buffer costs one to two milliseconds to make with shader validation on and
 * a material makes one; every use of a buffer adds its @c offset, and a
 * destroyed buffer's block is freed once the frame that last used it has
 * completed.
 */

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/metal/mtl_device.hpp>

#include <cstring>
#include <optional>

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <core/log.hpp>
#include <core/profiler.hpp>

namespace rendering_engine::gpu::backend::metal
{
    namespace
    {
        // Offsets a buffer binding takes: Metal needs 256 bytes for a
        // constant buffer offset on every Mac GPU family.
        constexpr size_t k_upload_alignment = 256;
    } // namespace

    buffer mtl_device::create_buffer(const buffer_descriptor& descriptor)
    {
        PROFILE_SCOPE("metal: create_buffer");
        if (descriptor.size == 0)
        {
            LOG_ERR("metal: create_buffer with a zero size");
            return {};
        }
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        mtl_buffer record{};
        record.size = descriptor.size;
        record.usage = descriptor.usage;
        record.hint = descriptor.hint;
        const bool shared = descriptor.hint == buffer_usage_hint::stream_data;
        if (sub_allocated(descriptor))
        {
            if (record.block = m_uniform_slabs.allocate(descriptor.size); record.block)
            {
                if (record.block->new_page)
                {
                    // Kept at the page's index even when it could not be made, so the indices stay the pages'.
                    m_uniform_pages.push_back(
                        m_device->newBuffer(k_argument_page_size, MTL::ResourceStorageModePrivate));
                }
                record.buffer = m_uniform_pages[record.block->page];
                record.offset = record.block->offset;
                if (record.buffer == nullptr)
                {
                    m_uniform_slabs.free(*record.block);
                    record.block.reset();
                }
            }
        }
        if (record.buffer == nullptr)
        {
            record.offset = 0;
            record.buffer = m_device->newBuffer(
                descriptor.size, shared ? MTL::ResourceStorageModeShared : MTL::ResourceStorageModePrivate);
        }
        if (record.buffer == nullptr)
        {
            pool->release();
            LOG_ERR("metal: a buffer of %zu bytes could not be created", descriptor.size);
            return {};
        }
        if (shared)
        {
            if (descriptor.initial_data != nullptr)
            {
                std::memcpy(record.buffer->contents(), descriptor.initial_data, descriptor.size);
            }
            else
            {
                std::memset(record.buffer->contents(), 0, descriptor.size);
            }
        }
        else if (descriptor.initial_data != nullptr)
        {
            if (const staging_slice staging = staging_buffer(descriptor.initial_data, descriptor.size);
                staging.buffer != nullptr)
            {
                transfer_encoder()->copyFromBuffer(
                    staging.buffer, staging.offset, record.buffer, record.offset, descriptor.size);
            }
        }
        else
        {
            transfer_encoder()->fillBuffer(record.buffer, NS::Range::Make(record.offset, descriptor.size), 0);
        }
        pool->release();
        (categorize_buffer(record.usage) == buffer_memory_category::mesh ? m_mesh_bytes : m_buffer_bytes) +=
            record.size;
        return buffer{m_buffers.insert(record)};
    }

    void mtl_device::destroy(buffer handle)
    {
        if (mtl_buffer* record = m_buffers.lookup(handle.id); record != nullptr)
        {
            (categorize_buffer(record->usage) == buffer_memory_category::mesh ? m_mesh_bytes : m_buffer_bytes) -=
                record->size;
            if (record->block)
            {
                m_slab_garbage.push_back({m_frame_number, &m_uniform_slabs, *record->block});
            }
            else
            {
                release_deferred(record->buffer);
            }
            m_buffers.remove(handle.id);
        }
    }

    void mtl_device::set_debug_name(buffer handle, const char* name)
    {
        const mtl_buffer* record = m_buffers.lookup(handle.id);
        // A buffer in a uniform page shares the page's label.
        if (record == nullptr || record->buffer == nullptr || record->block || name == nullptr)
        {
            return;
        }
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        record->buffer->setLabel(NS::String::string(name, NS::UTF8StringEncoding));
        pool->release();
    }

    void mtl_device::write_buffer(buffer buffer_handle, const void* data, size_t size, size_t offset)
    {
        PROFILE_SCOPE("metal: write_buffer");
        const mtl_buffer* record = m_buffers.lookup(buffer_handle.id);
        if (record == nullptr || record->buffer == nullptr || data == nullptr || size == 0)
        {
            return;
        }
        if (offset > record->size || size > record->size - offset)
        {
            LOG_ERR("metal: write_buffer of %zu bytes at %zu past the end of a %zu-byte buffer",
                    size,
                    offset,
                    record->size);
            return;
        }
        if (record->hint == buffer_usage_hint::stream_data)
        {
            std::memcpy(static_cast<std::byte*>(record->buffer->contents()) + offset, data, size);
            return;
        }
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        if (const staging_slice staging = staging_buffer(data, size); staging.buffer != nullptr)
        {
            transfer_encoder()->copyFromBuffer(
                staging.buffer, staging.offset, record->buffer, record->offset + offset, size);
        }
        pool->release();
    }

    bool mtl_device::read_buffer(buffer buffer_handle, void* out, size_t size, size_t offset)
    {
        const mtl_buffer* record = m_buffers.lookup(buffer_handle.id);
        if (record == nullptr || record->buffer == nullptr || record->hint != buffer_usage_hint::stream_data ||
            offset > record->size || size > record->size - offset)
        {
            return false;
        }
        std::memcpy(out, static_cast<const std::byte*>(record->buffer->contents()) + offset, size);
        return true;
    }

    bool mtl_device::sub_allocated(const buffer_descriptor& descriptor) noexcept
    {
        constexpr buffer_usage k_allowed = buffer_usage_uniform | buffer_usage_copy_dst;
        return descriptor.hint != buffer_usage_hint::stream_data && (descriptor.usage & buffer_usage_uniform) != 0 &&
               (descriptor.usage & ~k_allowed) == 0 && descriptor.size <= k_argument_max_block;
    }

    upload_allocation mtl_device::allocate_upload(size_t size)
    {
        if (m_upload_mapped == nullptr)
        {
            return {};
        }
        const std::lock_guard lock{m_upload_mutex};
        const std::optional<size_t> offset = m_upload_ring.allocate(size, k_upload_alignment);
        if (!offset.has_value())
        {
            static bool logged = false;
            if (!logged)
            {
                logged = true;
                LOG_ERR("metal: the upload ring (%zu bytes) is full", m_upload_ring.capacity());
            }
            return {};
        }
        return upload_allocation{m_upload_buffer, *offset, size, m_upload_mapped + *offset};
    }

    buffer mtl_device::upload_buffer() const noexcept
    {
        return m_upload_buffer;
    }

    // -- Transfer batch --------------------------------------------------------

    MTL::BlitCommandEncoder* mtl_device::transfer_encoder()
    {
        if (m_transfer_blit == nullptr)
        {
            NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
            if (m_transfer_commands == nullptr)
            {
                m_transfer_commands = m_queue->commandBuffer();
                m_transfer_commands->retain();
                m_transfer_commands->setLabel(NS::String::string("transfers", NS::UTF8StringEncoding));
            }
            m_transfer_blit = m_transfer_commands->blitCommandEncoder();
            m_transfer_blit->retain();
            pool->release();
        }
        return m_transfer_blit;
    }

    mtl_device::staging_slice mtl_device::staging_buffer(const void* data, size_t size)
    {
        PROFILE_SCOPE("metal: staging_buffer");
        if (const std::optional<staging_pages::slice> slice =
                m_staging.allocate(size, m_transfer_completed.load(std::memory_order_acquire)))
        {
            if (slice->new_page)
            {
                // Kept at the page's index even when it could not be made, so the indices stay the pages'.
                m_staging_buffers.push_back(m_device->newBuffer(k_staging_page_size, MTL::ResourceStorageModeShared));
            }
            MTL::Buffer* const page = m_staging_buffers[slice->page];
            if (page == nullptr)
            {
                LOG_ERR("metal: no staging page for an upload of %zu bytes", size);
                return {};
            }
            std::memcpy(static_cast<std::byte*>(page->contents()) + slice->offset, data, size);
            return {page, slice->offset};
        }
        MTL::Buffer* const staging = m_device->newBuffer(data, size, MTL::ResourceStorageModeShared);
        if (staging == nullptr)
        {
            LOG_ERR("metal: no staging buffer for an upload of %zu bytes", size);
            return {};
        }
        release_deferred(staging);
        return {staging, 0};
    }

    void mtl_device::flush_transfers()
    {
        if (m_transfer_commands == nullptr)
        {
            return;
        }
        if (m_transfer_blit != nullptr)
        {
            m_transfer_blit->endEncoding();
            m_transfer_blit->release();
            m_transfer_blit = nullptr;
        }
        MTL::CommandBuffer* const commands = m_transfer_commands;
        m_transfer_commands = nullptr;
        // The staging pages written since the last batch are this batch's until it completes.
        const uint64_t serial = ++m_transfer_serial;
        m_staging.close(serial);
        commands->addCompletedHandler(
            [completed = &m_transfer_completed, serial](MTL::CommandBuffer*)
            {
                uint64_t seen = completed->load(std::memory_order_acquire);
                while (seen < serial && !completed->compare_exchange_weak(seen, serial, std::memory_order_acq_rel))
                {
                }
            });
        commit(commands);
        commands->release();
    }
} // namespace rendering_engine::gpu::backend::metal
