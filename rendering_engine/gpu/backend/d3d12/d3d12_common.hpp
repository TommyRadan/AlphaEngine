// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_common.hpp
 * @brief The Windows, Direct3D 12 and DXGI headers every file of the
 *        Direct3D 12 backend includes, the COM pointer it holds objects in,
 *        and the HRESULT check every call goes through.
 *
 * Internal to the backend. The headers are the Windows SDK's (MSVC) or
 * mingw-w64's (the MSYS2 toolchain), so the backend keeps to the API both
 * declare: the legacy resource barriers, @c ID3D12GraphicsCommandList, and
 * a polled @c ID3D12InfoQueue.
 */

#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <dxgidebug.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>

namespace rendering_engine::gpu::backend::d3d12
{
    /** @brief A reference-counted COM pointer. */
    template<typename T>
    using com_ptr = Microsoft::WRL::ComPtr<T>;

    /** @brief The name of a Direct3D / DXGI result code, or its hexadecimal value. */
    std::string hresult_name(HRESULT result);

    /** @brief Whether @p result means the device was removed, reset or hung. */
    bool is_device_removed(HRESULT result) noexcept;

    /**
     * @brief Logs @p what with @p result's name as an error when the call failed.
     * @return Whether it succeeded.
     */
    bool d3d12_check(HRESULT result, const char* what);

    /** @brief @p text, UTF-8, as a UTF-16 string for the API's wide-string calls. */
    std::wstring widen(const char* text);

    /** @brief @p text, UTF-16, as UTF-8. */
    std::string narrow(const wchar_t* text);
} // namespace rendering_engine::gpu::backend::d3d12
