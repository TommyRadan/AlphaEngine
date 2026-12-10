// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "vfs"

#include <platform/web_content.hpp>

#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include <emscripten/emscripten.h>
#include <emscripten/fetch.h>
#include <emscripten/threading.h>

#include <core/log.hpp>

// What the page fetched before main ran (cmake/web/content.js, Module.alphaContent): the archive's size and its
// ranges, each an offset and its bytes, which the source copies in and the page then lets go.
EM_JS(double, alpha_content_size, (), {
    const content = Module['alphaContent'];
    return content ? content.size : -1;
});
EM_JS(int, alpha_content_range_count, (), {
    const content = Module['alphaContent'];
    return content ? content.ranges.length : 0;
});
EM_JS(double, alpha_content_range_offset, (int index), { return Module['alphaContent'].ranges[index].offset; });
EM_JS(double, alpha_content_range_length, (int index), { return Module['alphaContent'].ranges[index].bytes.length; });
EM_JS(void, alpha_content_range_copy, (int index, void* out), {
    HEAPU8.set(Module['alphaContent'].ranges[index].bytes, out);
});
EM_JS(void, alpha_content_release, (), {
    if (Module['alphaContent'])
    {
        Module['alphaContent'].ranges = [];
    }
});

namespace
{
    // The Range header of the @p size bytes from @p offset.
    std::string range_of(std::uint64_t offset, std::uint64_t size)
    {
        return "bytes=" + std::to_string(offset) + "-" + std::to_string(offset + size - 1);
    }

    // The @p size bytes from @p offset of a response @p fetch holds: all of it for a range answered (206), the
    // range of it for a server that sent the whole file (200).
    bool take_response(const emscripten_fetch_t& fetch,
                       std::uint64_t offset,
                       std::uint64_t size,
                       std::vector<std::byte>& out,
                       std::string& error)
    {
        const auto* data = reinterpret_cast<const std::byte*>(fetch.data);
        const auto received = static_cast<std::uint64_t>(fetch.numBytes);
        if (fetch.status == 206 && received == size)
        {
            out.assign(data, data + size);
            return true;
        }
        if (fetch.status == 200 && received >= offset + size)
        {
            out.assign(data + offset, data + offset + size);
            return true;
        }
        error = "HTTP " + std::to_string(fetch.status) + " for " + range_of(offset, size) + " (" +
                std::to_string(received) + " bytes)";
        return false;
    }

    struct http_source final : core::byte_source, std::enable_shared_from_this<http_source>
    {
        explicit http_source(std::string url) : m_url{std::move(url)}
        {
            // Taken over from the page, which fetched them before main ran; kept for the run.
            if (const double size = alpha_content_size(); size >= 0.0)
            {
                m_size = static_cast<std::uint64_t>(size);
            }
            const int count = alpha_content_range_count();
            for (int index = 0; index < count; ++index)
            {
                chunk taken;
                taken.pinned = true;
                taken.bytes.resize(static_cast<std::size_t>(alpha_content_range_length(index)));
                alpha_content_range_copy(index, taken.bytes.data());
                m_chunks.emplace(static_cast<std::uint64_t>(alpha_content_range_offset(index)), std::move(taken));
            }
            alpha_content_release();
            LOG_INF("content: %s over HTTP, %d ranges fetched by the page", m_url.c_str(), count);
        }

        std::string describe() const override
        {
            return m_url;
        }

        std::optional<std::uint64_t> size() const override
        {
            return m_size;
        }

        bool ready(std::uint64_t offset, std::uint64_t size) const override
        {
            const std::lock_guard lock{m_mutex};
            return find(offset, size) != m_chunks.end();
        }

        bool
        read(std::uint64_t offset, std::uint64_t size, std::vector<std::byte>& out, std::string& error) const override
        {
            out.clear();
            if (size == 0)
            {
                return true;
            }
            {
                const std::lock_guard lock{m_mutex};
                if (const auto held = find(offset, size); held != m_chunks.end())
                {
                    const std::byte* first = held->second.bytes.data() + (offset - held->first);
                    out.assign(first, first + size);
                    // A range fetched ahead is read once.
                    if (!held->second.pinned)
                    {
                        m_chunks.erase(held);
                    }
                    return true;
                }
            }
            if (emscripten_is_main_browser_thread())
            {
                error = "bytes " + std::to_string(offset) + "-" + std::to_string(offset + size) + " of " + m_url +
                        " have not been fetched, and the browser's main thread cannot wait for them";
                return false;
            }
            return fetch_now(offset, size, out, error);
        }

        bool fetch(std::uint64_t offset, std::uint64_t size, const fetched& done) const override
        {
            if (size == 0 || ready(offset, size))
            {
                return false;
            }
            auto* pending = new pending_fetch{shared_from_this(), offset, size, done, range_of(offset, size)};
            emscripten_fetch_attr_t attributes;
            emscripten_fetch_attr_init(&attributes);
            std::strcpy(attributes.requestMethod, "GET");
            attributes.attributes = EMSCRIPTEN_FETCH_LOAD_TO_MEMORY;
            pending->headers[0] = "Range";
            pending->headers[1] = pending->range.c_str();
            pending->headers[2] = nullptr;
            attributes.requestHeaders = pending->headers;
            attributes.userData = pending;
            attributes.onsuccess = &landed;
            attributes.onerror = &landed;
            emscripten_fetch(&attributes, m_url.c_str());
            return true;
        }

    private:
        struct chunk
        {
            std::vector<std::byte> bytes;
            // Fetched by the page before main ran: kept for the run.
            bool pinned{false};
        };

        // A fetch ahead in flight, which its callback ends.
        struct pending_fetch
        {
            std::shared_ptr<const http_source> source;
            std::uint64_t offset{0};
            std::uint64_t size{0};
            fetched done;
            std::string range;
            const char* headers[3]{};
        };

        static void landed(emscripten_fetch_t* response)
        {
            auto* pending = static_cast<pending_fetch*>(response->userData);
            std::vector<std::byte> bytes;
            std::string error;
            const bool ok = take_response(*response, pending->offset, pending->size, bytes, error);
            emscripten_fetch_close(response);
            if (ok)
            {
                const std::lock_guard lock{pending->source->m_mutex};
                pending->source->m_chunks.emplace(pending->offset, chunk{std::move(bytes), false});
            }
            else
            {
                error = pending->source->m_url + ": " + error;
                LOG_ERR("content: %s", error.c_str());
            }
            const fetched done = std::move(pending->done);
            delete pending;
            done(ok, error);
        }

        // The chunk that holds the @p size bytes from @p offset; m_mutex held.
        std::multimap<std::uint64_t, chunk>::iterator find(std::uint64_t offset, std::uint64_t size) const
        {
            for (auto it = m_chunks.begin(); it != m_chunks.end() && it->first <= offset; ++it)
            {
                if (offset + size <= it->first + it->second.bytes.size())
                {
                    return it;
                }
            }
            return m_chunks.end();
        }

        // Fetches the range on a worker, which may wait for it.
        bool fetch_now(std::uint64_t offset, std::uint64_t size, std::vector<std::byte>& out, std::string& error) const
        {
            emscripten_fetch_attr_t attributes;
            emscripten_fetch_attr_init(&attributes);
            std::strcpy(attributes.requestMethod, "GET");
            attributes.attributes = EMSCRIPTEN_FETCH_LOAD_TO_MEMORY | EMSCRIPTEN_FETCH_SYNCHRONOUS;
            const std::string range = range_of(offset, size);
            const char* headers[] = {"Range", range.c_str(), nullptr};
            attributes.requestHeaders = headers;
            emscripten_fetch_t* response = emscripten_fetch(&attributes, m_url.c_str());
            if (response == nullptr)
            {
                error = m_url + ": the fetch could not start";
                return false;
            }
            const bool ok = take_response(*response, offset, size, out, error);
            emscripten_fetch_close(response);
            if (!ok)
            {
                error = m_url + ": " + error;
            }
            return ok;
        }

        std::string m_url;
        std::optional<std::uint64_t> m_size;
        mutable std::mutex m_mutex;
        mutable std::multimap<std::uint64_t, chunk> m_chunks;
    };
} // namespace

namespace platform
{
    std::shared_ptr<core::byte_source> http_byte_source(std::string url)
    {
        return std::make_shared<http_source>(std::move(url));
    }
} // namespace platform
