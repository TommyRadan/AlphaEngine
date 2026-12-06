// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/slab_allocator.hpp>

namespace rendering_engine::gpu
{
    slab_allocator::slab_allocator(size_t page_size, size_t min_block, size_t max_block) : m_page_size{page_size}
    {
        for (size_t size = min_block; size <= max_block && size <= page_size; size *= 2)
        {
            m_classes.push_back(size_class{.size = size});
        }
    }

    slab_allocator::size_class* slab_allocator::class_for(size_t size)
    {
        for (size_class& candidate : m_classes)
        {
            if (size <= candidate.size)
            {
                return &candidate;
            }
        }
        return nullptr;
    }

    std::optional<slab_allocator::block> slab_allocator::allocate(size_t size)
    {
        size_class* const owner = size == 0 ? nullptr : class_for(size);
        if (owner == nullptr)
        {
            return std::nullopt;
        }
        if (!owner->free.empty())
        {
            block reused = owner->free.back();
            owner->free.pop_back();
            reused.new_page = false;
            return reused;
        }
        bool new_page = false;
        if (!owner->page || m_page_size - owner->carved < owner->size)
        {
            owner->page = m_page_count++;
            owner->carved = 0;
            new_page = true;
        }
        const block carved{*owner->page, owner->carved, owner->size, new_page};
        owner->carved += owner->size;
        return carved;
    }

    void slab_allocator::free(const block& freed)
    {
        if (size_class* const owner = class_for(freed.size); owner != nullptr && owner->size == freed.size)
        {
            owner->free.push_back(block{freed.page, freed.offset, freed.size, false});
        }
    }

    void slab_allocator::reset()
    {
        for (size_class& each : m_classes)
        {
            each.free.clear();
            each.page.reset();
            each.carved = 0;
        }
        m_page_count = 0;
    }
} // namespace rendering_engine::gpu
