// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <platform/dynamic_library.hpp>

#include <cstdint>
#include <utility>

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_loadso.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif !defined(__EMSCRIPTEN__)
#include <dlfcn.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <link.h>
#endif
#endif

#include <core/os/os.hpp>

namespace platform
{
    namespace
    {
        SDL_SharedObject* as_sdl(void* handle)
        {
            return static_cast<SDL_SharedObject*>(handle);
        }

        // The base address of the loaded image that holds @p address, or
        // null when no loaded image holds it.
        const void* image_base_of(const void* address) noexcept
        {
            if (address == nullptr)
            {
                return nullptr;
            }
#if defined(_WIN32)
            HMODULE module = nullptr;
            const DWORD flags = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
            if (GetModuleHandleExW(flags, static_cast<LPCWSTR>(address), &module) == 0)
            {
                return nullptr;
            }
            return module;
#elif defined(__EMSCRIPTEN__)
            // A web build loads no image at run time.
            return nullptr;
#else
            Dl_info info{};
            if (dladdr(address, &info) == 0)
            {
                return nullptr;
            }
            return info.dli_fbase;
#endif
        }

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
        // The base address of the image @p handle (a dlopen handle) names:
        // what dladdr reports as dli_fbase for every address in it.
        const void* base_of_handle(void* handle) noexcept
        {
#if defined(__APPLE__)
            // dyld lists the loaded images; the one dlopen hands this handle
            // back for, without loading anything, is the library.
            const uint32_t count = _dyld_image_count();
            for (uint32_t i = 0; i < count; ++i)
            {
                const char* name = _dyld_get_image_name(i);
                void* found = name != nullptr ? dlopen(name, RTLD_NOLOAD | RTLD_LAZY) : nullptr;
                if (found == nullptr)
                {
                    continue;
                }
                dlclose(found);
                if (found == handle)
                {
                    return _dyld_get_image_header(i);
                }
            }
            return nullptr;
#else
            // A shared object's load bias is its base: its first segment is
            // linked at address 0.
            link_map* map = nullptr;
            // NOLINTNEXTLINE(bugprone-multi-level-implicit-pointer-conversion): dlinfo's out parameter is a void*.
            if (dlinfo(handle, RTLD_DI_LINKMAP, &map) != 0 || map == nullptr)
            {
                return nullptr;
            }
            return reinterpret_cast<const void*>(map->l_addr); // NOLINT(performance-no-int-to-ptr)
#endif
        }
#endif
    } // namespace

    dynamic_library::dynamic_library(const std::filesystem::path& path)
    {
        open(path);
    }

    dynamic_library::~dynamic_library()
    {
        close();
    }

    dynamic_library::dynamic_library(dynamic_library&& other) noexcept
        : m_handle{std::exchange(other.m_handle, nullptr)}, m_base{std::exchange(other.m_base, nullptr)},
          m_last_error{std::move(other.m_last_error)}
    {
    }

    dynamic_library& dynamic_library::operator=(dynamic_library&& other) noexcept
    {
        if (this != &other)
        {
            close();
            m_handle = std::exchange(other.m_handle, nullptr);
            m_base = std::exchange(other.m_base, nullptr);
            m_last_error = std::move(other.m_last_error);
        }
        return *this;
    }

    bool dynamic_library::open(const std::filesystem::path& path)
    {
        close();
        m_last_error.clear();
#if defined(__EMSCRIPTEN__)
        // A web build links every game module library into the executable
        // (app/linked_module_libraries.hpp) and loads none at run time.
        static_cast<void>(path);
        m_last_error = "a web build loads no library at run time";
        return false;
#else
        m_handle = SDL_LoadObject(core::os::path_to_utf8(path).c_str());
        if (m_handle == nullptr)
        {
            const char* reason = SDL_GetError();
            m_last_error = reason != nullptr && *reason != '\0' ? reason : "could not load the library";
            return false;
        }
#if defined(_WIN32)
        // A module's handle is its base address.
        m_base = m_handle;
#else
        // The handle names no address; the image's base is looked up from it.
        m_base = base_of_handle(m_handle);
#endif
        return true;
#endif
    }

    void dynamic_library::close() noexcept
    {
        if (m_handle != nullptr)
        {
            SDL_UnloadObject(as_sdl(m_handle));
            m_handle = nullptr;
            m_base = nullptr;
        }
    }

    bool dynamic_library::is_open() const noexcept
    {
        return m_handle != nullptr;
    }

    void* dynamic_library::symbol(const char* name)
    {
        if (m_handle == nullptr || name == nullptr)
        {
            m_last_error = "library is not open";
            return nullptr;
        }
        // SDL_FunctionPointer is a function pointer type; the symbol may be a
        // data object too, so it is handed back as a plain address.
        const SDL_FunctionPointer function = SDL_LoadFunction(as_sdl(m_handle), name);
        if (function == nullptr)
        {
            const char* reason = SDL_GetError();
            m_last_error = reason != nullptr && *reason != '\0' ? reason : "no such symbol";
            return nullptr;
        }
        m_last_error.clear();
        return reinterpret_cast<void*>(function);
    }

    bool dynamic_library::contains(const void* address) const noexcept
    {
        return m_base != nullptr && image_base_of(address) == m_base;
    }

    const std::string& dynamic_library::last_error() const noexcept
    {
        return m_last_error;
    }
} // namespace platform
