// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file web_content.hpp
 * @brief The web build's content archive over HTTP: a @c core::byte_source
 *        that reads the archive the page serves beside itself by range
 *        requests (web build only).
 *
 * The page fetches what the engine reads at once before @c main runs
 * (cmake/web/content.js): the archive's header and table, the asset
 * manifest, the startup scene and every entry it names, and every small
 * entry (scripts, documents, tables), each as one range, which the source
 * takes over as it is made. After that:
 * - a read of bytes the page fetched, or a fetch ahead brought, is served
 *   at once, on any thread; a range a fetch ahead brought is let go once
 *   read;
 * - on a worker (the I/O thread and the job pool's workers of the threaded
 *   build) a read of anything else fetches its range synchronously;
 * - on the browser's main thread, which cannot wait, a read of anything
 *   else fails, naming the range and the archive, and @c core::async_io
 *   without an I/O thread fetches a read's bytes ahead (@ref
 *   core::byte_source::fetch) and serves it once they have arrived.
 *
 * Every range is fetched as it is stored (the archive's entries are not
 * compressed), with a @c Range header, which the server honours (@c 206).
 */

#pragma once

#include <memory>
#include <string>

#include <core/vfs/byte_source.hpp>

namespace platform
{
    /** @brief The archive at @p url, relative to the page or absolute, read over HTTP (see the file comment). */
    std::shared_ptr<core::byte_source> http_byte_source(std::string url);
} // namespace platform
