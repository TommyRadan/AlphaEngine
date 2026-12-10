// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_debug.hpp
 * @brief The Direct3D 12 debug layer: turning it on before the device
 *        exists, and routing its messages, and DXGI's, to the engine log.
 *
 * Internal to the backend. The debug layer is part of the Direct3D 12
 * runtime's optional Graphics Tools; when they are not installed the
 * layer cannot be turned on and the device comes up without it, with a
 * warning. Its messages go to the log as the layer raises them, through a
 * message callback where the runtime offers one (@c ID3D12InfoQueue1), so
 * a message the layer follows with an exception (it raises one for
 * corruption) is in the log before the crash handler reports the
 * exception; where it offers none they are queued by the runtime and
 * drained into the log by @ref d3d12_message_pump::drain, which the device
 * calls after every submission and at the end of every frame. Corruption
 * and errors go as @c LOG_ERR (so a smoke run with @c --fail-on-error fails
 * on them), warnings as @c LOG_WRN and the rest at debug level. DXGI's
 * messages are always drained.
 */

#pragma once

#include <atomic>
#include <cstdint>

#include <rendering_engine/gpu/backend/d3d12/d3d12_common.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    /** @brief Whether @p mode asks for the debug layer in this build. */
    bool debug_layer_requested(debug_layer_mode mode) noexcept;

    /**
     * @brief Turns the debug layer on, and with @p gpu_validation GPU-based
     *        validation too, ahead of device creation.
     * @return Whether the layer is on; false, after a warning, when the
     *         runtime's Graphics Tools are not installed.
     */
    bool enable_debug_layer(bool gpu_validation);

    /**
     * @brief Turns on Device Removed Extended Data (automatic breadcrumbs
     *        with the debug groups they ran in, and page-fault reporting) for
     *        the device created next, which @ref report_device_removal reads;
     *        false where the runtime has none.
     */
    bool enable_removal_reporting();

    /**
     * @brief Logs, as fatal lines, what Device Removed Extended Data saw on
     *        a removed @p device: the state it was removed in, every command
     *        list the GPU stopped part way through, with the pass (debug
     *        group) and the operation it stopped at, or, when none stopped
     *        part way, a line saying so, and the allocations near a page
     *        fault. With @p recorded false (@ref enable_removal_reporting was
     *        not called) it says only how to have them recorded.
     */
    void report_device_removal(ID3D12Device* device, bool recorded);

    /**
     * @brief Routes the debug layer's messages, and DXGI's, to the log: the
     *        layer's through a message callback where the runtime offers
     *        one, from whichever thread made the call that raised them, and
     *        otherwise drained from its queue.
     */
    class d3d12_message_pump
    {
    public:
        d3d12_message_pump() = default;
        d3d12_message_pump(const d3d12_message_pump&) = delete;
        d3d12_message_pump& operator=(const d3d12_message_pump&) = delete;

        /**
         * @brief Starts logging @p device's messages, and DXGI's, when the
         *        debug layer is on; does nothing otherwise.
         */
        void attach(ID3D12Device* device);

        /** @brief Stops logging, after a last @ref drain. */
        void detach();

        /** @brief Logs and clears every queued message the callback has not logged as it was raised. */
        void drain();

        /** @brief Errors and corruption messages logged since @ref attach. */
        uint64_t error_count() const noexcept
        {
            return m_errors.load(std::memory_order_relaxed);
        }

    private:
        void log_message(D3D12_MESSAGE_CATEGORY category,
                         D3D12_MESSAGE_SEVERITY severity,
                         D3D12_MESSAGE_ID id,
                         const char* description);

        static void __stdcall on_message(D3D12_MESSAGE_CATEGORY category,
                                         D3D12_MESSAGE_SEVERITY severity,
                                         D3D12_MESSAGE_ID id,
                                         LPCSTR description,
                                         void* context);

        com_ptr<ID3D12InfoQueue> m_queue;
        com_ptr<IDXGIInfoQueue> m_dxgi_queue;
        // The interface the callback was registered with and its cookie;
        // null while the messages are drained instead.
        com_ptr<IUnknown> m_callback_queue;
        DWORD m_callback_cookie{0};
        std::atomic<uint64_t> m_errors{0};
    };
} // namespace rendering_engine::gpu::backend::d3d12
