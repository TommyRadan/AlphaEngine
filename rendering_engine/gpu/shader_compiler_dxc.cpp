// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/shader_compiler_dxc.hpp>

#if defined(__EMSCRIPTEN__)

#include <string>

// The web build compiles no shader: it runs on the table its host
// alpha_shaderc precompiled (cmake/web.cmake), and has no DXC to load.
namespace rendering_engine::gpu::detail
{
    dxc_output compile_with_dxc(std::string_view /*source*/,
                                shader_stage /*stage*/,
                                const shader_defines& /*defines*/,
                                const std::string& name,
                                const std::string& /*entry_point*/,
                                shader_target /*target*/)
    {
        return dxc_output{.code = {},
                          .diagnostics = "the web build compiles no shader at run time; " + name +
                                         " is not in the precompiled shader table"};
    }

    const std::string& dxc_version()
    {
        static const std::string none = "none (web build)";
        return none;
    }
} // namespace rendering_engine::gpu::detail

#else

#include <atomic>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

// IUnknown, which dxcapi.h builds on; it needs <windows.h> first.
#include <unknwn.h>

#include <dxc/dxcapi.h>

// ID3D12ShaderReflection, the reflection of a DXIL container.
#include <d3d12shader.h>
#else
// Outside Windows dxcapi.h brings its own COM declarations (WinAdapter.h),
// with __uuidof emulated in standard C++. Older releases of the header (the
// Vulkan SDK's on macOS) emulate it for GCC alone and expect Clang to take
// __declspec(uuid), a Microsoft extension the build does not enable; the
// header's own switch asks for the emulation under every compiler.
#ifndef __EMULATE_UUID
// NOLINTNEXTLINE(bugprone-reserved-identifier,readability-identifier-naming): the switch WinAdapter.h reads
#define __EMULATE_UUID 1
#endif
#include <dxc/dxcapi.h>

#include <dlfcn.h>
#endif

#if defined(__APPLE__)
// The executable's path, from <mach-o/dyld.h>, whose headers clash with
// DXC's WinAdapter.h when both are included.
extern "C" int _NSGetExecutablePath(char* buffer, uint32_t* size);
#endif

#include <core/log.hpp>
#include <rendering_engine/gpu/shader_dxil_reflection.hpp>
#include <rendering_engine/gpu/shader_dxil_rewrite.hpp>
#include <rendering_engine/gpu/shader_library.hpp>

namespace rendering_engine::gpu::detail
{
    namespace
    {
        // -- text ---------------------------------------------------------

        // DXC takes its arguments and file names as wide strings: UTF-16
        // on Windows, UTF-32 elsewhere (wchar_t's width on each).
        std::wstring widen(std::string_view text)
        {
            std::wstring result;
            result.reserve(text.size());
            std::size_t i = 0;
            while (i < text.size())
            {
                const auto lead = static_cast<unsigned char>(text[i]);
                char32_t code = lead;
                std::size_t length = 1;
                if (lead >= 0xF0u && i + 3 < text.size())
                {
                    code = lead & 0x07u;
                    length = 4;
                }
                else if (lead >= 0xE0u && i + 2 < text.size())
                {
                    code = lead & 0x0Fu;
                    length = 3;
                }
                else if (lead >= 0xC0u && i + 1 < text.size())
                {
                    code = lead & 0x1Fu;
                    length = 2;
                }
                for (std::size_t k = 1; k < length; ++k)
                {
                    code = (code << 6u) | (static_cast<unsigned char>(text[i + k]) & 0x3Fu);
                }
                i += length;
                if constexpr (sizeof(wchar_t) == 2)
                {
                    if (code >= 0x10000u)
                    {
                        code -= 0x10000u;
                        result.push_back(static_cast<wchar_t>(0xD800u + (code >> 10u)));
                        result.push_back(static_cast<wchar_t>(0xDC00u + (code & 0x3FFu)));
                        continue;
                    }
                }
                result.push_back(static_cast<wchar_t>(code));
            }
            return result;
        }

        std::string narrow(const wchar_t* text)
        {
            std::string result;
            if (text == nullptr)
            {
                return result;
            }
            for (; *text != L'\0'; ++text)
            {
                auto code = static_cast<char32_t>(*text);
                if constexpr (sizeof(wchar_t) == 2)
                {
                    if (code >= 0xD800u && code < 0xDC00u && text[1] >= 0xDC00 && text[1] < 0xE000)
                    {
                        ++text;
                        code = 0x10000u + ((code - 0xD800u) << 10u) + (static_cast<char32_t>(*text) - 0xDC00u);
                    }
                }
                if (code < 0x80u)
                {
                    result.push_back(static_cast<char>(code));
                }
                else if (code < 0x800u)
                {
                    result.push_back(static_cast<char>(0xC0u | (code >> 6u)));
                    result.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
                }
                else if (code < 0x10000u)
                {
                    result.push_back(static_cast<char>(0xE0u | (code >> 12u)));
                    result.push_back(static_cast<char>(0x80u | ((code >> 6u) & 0x3Fu)));
                    result.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
                }
                else
                {
                    result.push_back(static_cast<char>(0xF0u | (code >> 18u)));
                    result.push_back(static_cast<char>(0x80u | ((code >> 12u) & 0x3Fu)));
                    result.push_back(static_cast<char>(0x80u | ((code >> 6u) & 0x3Fu)));
                    result.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
                }
            }
            return result;
        }

        // A library path from the name DXC asks an include for: DXC joins
        // the include directory (".") or the including file's directory
        // with the name, so "./include/fog.hlsli" or
        // "materials/./include/fog.hlsli" arrive here; "." and ".."
        // segments are folded and the separators made forward slashes.
        std::string library_path(const wchar_t* name)
        {
            std::string text = narrow(name);
            for (char& c : text)
            {
                if (c == '\\')
                {
                    c = '/';
                }
            }
            std::vector<std::string> segments;
            std::size_t start = 0;
            while (start <= text.size())
            {
                std::size_t end = text.find('/', start);
                if (end == std::string::npos)
                {
                    end = text.size();
                }
                std::string segment = text.substr(start, end - start);
                if (segment == "..")
                {
                    if (!segments.empty())
                    {
                        segments.pop_back();
                    }
                }
                else if (!segment.empty() && segment != ".")
                {
                    segments.push_back(std::move(segment));
                }
                start = end + 1;
            }
            std::string path;
            for (const std::string& segment : segments)
            {
                if (!path.empty())
                {
                    path += '/';
                }
                path += segment;
            }
            return path;
        }

        // -- COM pointers -------------------------------------------------

        /** @brief Owns one reference to a DXC object. */
        template<typename T>
        class com_ptr
        {
        public:
            com_ptr() = default;
            com_ptr(const com_ptr&) = delete;
            com_ptr& operator=(const com_ptr&) = delete;
            com_ptr(com_ptr&& other) noexcept : m_pointer{std::exchange(other.m_pointer, nullptr)} {}
            com_ptr& operator=(com_ptr&& other) noexcept
            {
                if (this != &other)
                {
                    reset();
                    m_pointer = std::exchange(other.m_pointer, nullptr);
                }
                return *this;
            }
            ~com_ptr()
            {
                reset();
            }

            void reset()
            {
                if (m_pointer != nullptr)
                {
                    m_pointer->Release();
                    m_pointer = nullptr;
                }
            }

            T* get() const
            {
                return m_pointer;
            }
            T* operator->() const
            {
                return m_pointer;
            }
            explicit operator bool() const
            {
                return m_pointer != nullptr;
            }

            /** @brief Releases what is held and hands out the slot a DXC call writes a new reference into. */
            void** put()
            {
                reset();
                return reinterpret_cast<void**>(&m_pointer);
            }

        private:
            T* m_pointer{nullptr};
        };

        // -- the library ----------------------------------------------------

        struct dxc_library
        {
            DxcCreateInstanceProc create_instance{nullptr};
            std::string loaded_from;
            std::string error;
        };

        std::filesystem::path executable_directory()
        {
#if defined(_WIN32)
            std::wstring buffer(32768, L'\0');
            const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
            if (length == 0 || length >= buffer.size())
            {
                return {};
            }
            buffer.resize(length);
            return std::filesystem::path{buffer}.parent_path();
#elif defined(__APPLE__)
            uint32_t size = 0;
            _NSGetExecutablePath(nullptr, &size);
            std::string buffer(size, '\0');
            if (_NSGetExecutablePath(buffer.data(), &size) != 0)
            {
                return {};
            }
            buffer.resize(std::strlen(buffer.c_str()));
            return std::filesystem::path{buffer}.parent_path();
#else
            std::error_code error;
            const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", error);
            return error ? std::filesystem::path{} : self.parent_path();
#endif
        }

        void* open_library(const std::filesystem::path& file)
        {
#if defined(_WIN32)
            return reinterpret_cast<void*>(LoadLibraryW(file.wstring().c_str()));
#else
            return dlopen(file.string().c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
        }

        DxcCreateInstanceProc find_create_instance(void* library)
        {
#if defined(_WIN32)
            const FARPROC symbol = GetProcAddress(static_cast<HMODULE>(library), "DxcCreateInstance");
            return reinterpret_cast<DxcCreateInstanceProc>(reinterpret_cast<void (*)()>(symbol));
#else
            return reinterpret_cast<DxcCreateInstanceProc>(dlsym(library, "DxcCreateInstance"));
#endif
        }

        // Loaded once and never unloaded: the objects a thread keeps (see
        // thread_compiler) are released by thread-exit destructors, which
        // may run after any static destructor would have closed it.
        const dxc_library& library()
        {
            static const dxc_library loaded = []
            {
                dxc_library result;
                std::vector<std::filesystem::path> candidates;
                if (const std::filesystem::path directory = executable_directory(); !directory.empty())
                {
                    candidates.push_back(directory / ALPHAENGINE_DXC_LIBRARY_NAME);
                }
                candidates.emplace_back(ALPHAENGINE_DXC_LIBRARY_PATH);
                candidates.emplace_back(ALPHAENGINE_DXC_LIBRARY_NAME);
                std::string tried;
                for (const std::filesystem::path& candidate : candidates)
                {
                    void* handle = open_library(candidate);
                    if (handle == nullptr)
                    {
                        tried += "\n  " + candidate.string();
                        continue;
                    }
                    result.create_instance = find_create_instance(handle);
                    if (result.create_instance == nullptr)
                    {
                        tried += "\n  " + candidate.string() + " (no DxcCreateInstance)";
                        continue;
                    }
                    result.loaded_from = candidate.string();
                    LOG_INF("Shader compiler: DXC from %s", result.loaded_from.c_str());
                    return result;
                }
                result.error = "cannot load the DXC library " ALPHAENGINE_DXC_LIBRARY_NAME "; tried:" + tried;
                LOG_ERR("Shader compiler: %s", result.error.c_str());
                return result;
            }();
            return loaded;
        }

        template<typename T>
        com_ptr<T> create(const CLSID& clsid)
        {
            const dxc_library& dxc = library();
            if (dxc.create_instance == nullptr)
            {
                throw std::runtime_error{dxc.error};
            }
            com_ptr<T> object;
            if (FAILED(dxc.create_instance(clsid, __uuidof(T), object.put())) || !object)
            {
                throw std::runtime_error{"DXC: cannot create a compiler object"};
            }
            return object;
        }

        // The compiler and utilities each thread compiles with: a DXC
        // compiler object is not to be shared by threads compiling at
        // once, and creating one per compile costs more than the compile
        // of a small shader.
        struct thread_compiler
        {
            com_ptr<IDxcUtils> utils;
            com_ptr<IDxcCompiler3> compiler;
        };

        thread_compiler& compiler_for_this_thread()
        {
            thread_local thread_compiler compiler;
            if (!compiler.compiler)
            {
                compiler.utils = create<IDxcUtils>(CLSID_DxcUtils);
                compiler.compiler = create<IDxcCompiler3>(CLSID_DxcCompiler);
            }
            return compiler;
        }

        // -- #include ---------------------------------------------------------

        // Serves #include "name" from the shader library by library path.
        // DXC first asks for the name next to the including file, then
        // next to each -I directory (the compile passes "."); a name the
        // library does not hold fails, and DXC moves on to the next
        // candidate or reports the include missing.
        //
        // IUnknown declares no virtual destructor outside Windows; the
        // handler is never destroyed through a base pointer.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wnon-virtual-dtor"
#endif
        class library_include_handler final : public IDxcIncludeHandler
        {
        public:
            explicit library_include_handler(IDxcUtils& utils) : m_utils{utils} {}

            library_include_handler(const library_include_handler&) = delete;
            library_include_handler& operator=(const library_include_handler&) = delete;
            library_include_handler(library_include_handler&&) = delete;
            library_include_handler& operator=(library_include_handler&&) = delete;
            virtual ~library_include_handler() = default;

            HRESULT STDMETHODCALLTYPE LoadSource(LPCWSTR filename, IDxcBlob** include_source) override
            {
                if (include_source == nullptr)
                {
                    return E_POINTER;
                }
                *include_source = nullptr;
                const std::string path = library_path(filename);
                // No exception may cross into the compiler: a source that
                // cannot be read (a generated one whose generator fails)
                // fails the include, and its reason leads the diagnostics.
                std::string_view text;
                try
                {
                    if (path.empty() || !shader_library::contains(path))
                    {
                        return E_FAIL;
                    }
                    text = shader_library::source(path);
                }
                catch (const std::exception& thrown)
                {
                    add_failure(thrown.what());
                    return E_FAIL;
                }
                catch (...)
                {
                    add_failure("'" + path + "' could not be read");
                    return E_FAIL;
                }
                IDxcBlobEncoding* blob = nullptr;
                const HRESULT result =
                    m_utils.CreateBlob(text.data(), static_cast<UINT32>(text.size()), DXC_CP_UTF8, &blob);
                if (FAILED(result))
                {
                    return result;
                }
                *include_source = blob;
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
            {
                if (object == nullptr)
                {
                    return E_POINTER;
                }
                const IID handler_iid = __uuidof(IDxcIncludeHandler);
                const IID unknown_iid = __uuidof(IUnknown);
                if (std::memcmp(&iid, &handler_iid, sizeof(IID)) == 0 ||
                    std::memcmp(&iid, &unknown_iid, sizeof(IID)) == 0)
                {
                    *object = static_cast<IDxcIncludeHandler*>(this);
                    AddRef();
                    return S_OK;
                }
                *object = nullptr;
                return E_NOINTERFACE;
            }

            // The handler lives on the compiling function's stack for the
            // length of one Compile call; DXC's references never outlive
            // it, so the count is kept for COM's contract alone.
            ULONG STDMETHODCALLTYPE AddRef() override
            {
                return ++m_references;
            }

            ULONG STDMETHODCALLTYPE Release() override
            {
                return --m_references;
            }

            // Why the includes that could not be read failed, a line each.
            const std::string& failures() const
            {
                return m_failures;
            }

        private:
            // The compiler may ask for one include more than once.
            void add_failure(const std::string& reason)
            {
                const std::string line = reason + "\n";
                if (m_failures.find(line) == std::string::npos)
                {
                    m_failures += line;
                }
            }

            IDxcUtils& m_utils;
            std::atomic<ULONG> m_references{1};
            std::string m_failures;
        };
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

        // -- arguments --------------------------------------------------------

        // The profile of @p stage at shader model 6.5, which inline ray
        // tracing needs in DXIL.
        const wchar_t* ray_query_profile(shader_stage stage)
        {
            switch (stage)
            {
            case shader_stage::vertex:
                return L"vs_6_5";
            case shader_stage::fragment:
                return L"ps_6_5";
            case shader_stage::geometry:
                return L"gs_6_5";
            case shader_stage::tessellation_control:
                return L"hs_6_5";
            case shader_stage::tessellation_evaluation:
                return L"ds_6_5";
            case shader_stage::compute:
                return L"cs_6_5";
            case shader_stage::task:
                return L"as_6_5";
            case shader_stage::mesh:
                return L"ms_6_5";
            }
            return L"vs_6_5";
        }

        const wchar_t* target_profile(shader_stage stage)
        {
            switch (stage)
            {
            case shader_stage::vertex:
                return L"vs_6_0";
            case shader_stage::fragment:
                return L"ps_6_0";
            case shader_stage::geometry:
                return L"gs_6_0";
            case shader_stage::tessellation_control:
                return L"hs_6_0";
            case shader_stage::tessellation_evaluation:
                return L"ds_6_0";
            case shader_stage::compute:
                return L"cs_6_0";
            case shader_stage::task:
                return L"as_6_5";
            case shader_stage::mesh:
                return L"ms_6_5";
            }
            return L"vs_6_0";
        }

        // The arguments every compile passes besides its name, profile,
        // entry point and definitions: SPIR-V for Vulkan 1.2, HLSL 2021,
        // buffers laid out by GLSL's std140 (constant buffers) and std430
        // (structured buffers) rules, the layouts the C++ side writes,
        // rather than DXC's relaxed packing, which may place a float3 after
        // a float at offset 4, and the module's entry point named "main",
        // whatever the HLSL function is called, as every SPIR-V module the
        // Vulkan backend creates a stage from is. A tools build (Debug,
        // Development) adds the source-level debug information a graphics
        // debugger maps the code back to HLSL with: the source embedded
        // (OpSource) and a line for every instruction (OpLine), beside the
        // optimised code. DXC's richer NonSemantic.Shader.DebugInfo.100
        // (-fspv-debug=vulkan-with-source) is left out: on this release it
        // emits invalid SPIR-V for some of the engine's compute kernels.
        constexpr const wchar_t* fixed_arguments[] = {
            L"-spirv",
            L"-fspv-target-env=vulkan1.2",
            L"-fvk-use-gl-layout",
            L"-fspv-entrypoint-name=main",
            L"-HV",
            L"2021",
#if defined(ALPHAENGINE_TOOLS)
            L"-Zi",
#endif
        };

        // The include directories every compile passes: the library's root,
        // then the vendored trees' roots (shader_include_roots), which DXC
        // looks a name up under after the including file's directory.
        void add_include_directories(std::vector<std::wstring>& arguments)
        {
            arguments.emplace_back(L"-I");
            arguments.emplace_back(L".");
            for (const std::string_view root : shader_include_roots)
            {
                arguments.emplace_back(L"-I");
                arguments.push_back(widen(root));
            }
        }

        // The arguments every DXIL compile passes besides its name, profile
        // and entry point. A tools build adds the debug information a
        // graphics debugger (PIX) maps the code back to HLSL with, embedded
        // in the container.
        constexpr const wchar_t* dxil_arguments[] = {
            L"-HV",
            L"2021",
#if defined(ALPHAENGINE_TOOLS)
            L"-Zi",
            L"-Qembed_debug",
#endif
        };

        std::string blob_text(IDxcBlobUtf8* blob)
        {
            if (blob == nullptr || blob->GetStringLength() == 0)
            {
                return {};
            }
            return std::string{blob->GetStringPointer(), blob->GetStringLength()};
        }
    } // namespace

    namespace
    {
        // What one run of the compiler gave: the output asked for, and the
        // diagnostics.
        struct dxc_run
        {
            bool succeeded{false};
            com_ptr<IDxcBlob> output;
            std::string diagnostics;
        };

        dxc_run run_dxc(std::string_view source, const std::vector<std::wstring>& owned, DXC_OUT_KIND kind)
        {
            thread_compiler& dxc = compiler_for_this_thread();
            std::vector<LPCWSTR> arguments;
            arguments.reserve(owned.size());
            for (const std::wstring& argument : owned)
            {
                arguments.push_back(argument.c_str());
            }

            DxcBuffer buffer{};
            buffer.Ptr = source.data();
            buffer.Size = source.size();
            buffer.Encoding = DXC_CP_UTF8;

            library_include_handler includes{*dxc.utils.get()};
            com_ptr<IDxcResult> result;
#if !defined(_WIN32)
            // DXC's port to Linux and macOS converts its arguments and
            // diagnostics between wide and narrow text through setlocale,
            // which is not thread-safe, so one compile runs at a time there.
            static std::mutex compile_mutex;
            const std::lock_guard compile_lock{compile_mutex};
#endif
            const HRESULT compiled = dxc.compiler->Compile(&buffer,
                                                           arguments.data(),
                                                           static_cast<UINT32>(arguments.size()),
                                                           &includes,
                                                           __uuidof(IDxcResult),
                                                           result.put());
            dxc_run run;
            if (FAILED(compiled) || !result)
            {
                run.diagnostics = includes.failures() + "DXC could not run the compile";
                return run;
            }
            com_ptr<IDxcBlobUtf8> errors;
            if (result->HasOutput(DXC_OUT_ERRORS))
            {
                result->GetOutput(DXC_OUT_ERRORS, __uuidof(IDxcBlobUtf8), errors.put(), nullptr);
            }
            run.diagnostics = includes.failures() + blob_text(errors.get());
            HRESULT status = S_OK;
            result->GetStatus(&status);
            if (FAILED(status))
            {
                return run;
            }
            if (FAILED(result->GetOutput(kind, __uuidof(IDxcBlob), run.output.put(), nullptr)) || !run.output ||
                run.output->GetBufferSize() == 0)
            {
                return run;
            }
            run.succeeded = true;
            return run;
        }

        void add_defines(std::vector<std::wstring>& owned, const shader_defines& defines)
        {
            for (const auto& [define, value] : defines)
            {
                owned.emplace_back(L"-D");
                std::string definition = define;
                if (!value.empty())
                {
                    definition += '=';
                    definition += value;
                }
                owned.push_back(widen(definition));
            }
        }

        dxc_output to_words(dxc_run run, const char* empty_message)
        {
            dxc_output output;
            output.diagnostics = std::move(run.diagnostics);
            if (!run.succeeded || run.output->GetBufferSize() % sizeof(uint32_t) != 0)
            {
                if (output.diagnostics.empty())
                {
                    output.diagnostics = empty_message;
                }
                return output;
            }
            output.code.resize(run.output->GetBufferSize() / sizeof(uint32_t));
            std::memcpy(output.code.data(), run.output->GetBufferPointer(), run.output->GetBufferSize());
            return output;
        }

        // A DXIL compile: the source preprocessed, with
        // dxil_vertex_index_define defined, its Vulkan attributes rewritten
        // into registers and semantics (rewrite_for_dxil), then compiled
        // with no definitions left to apply.
        dxc_output compile_dxil(std::string_view source,
                                shader_stage stage,
                                const shader_defines& defines,
                                const std::string& name,
                                const std::string& entry_point)
        {
            std::vector<std::wstring> preprocess;
            preprocess.push_back(widen(name));
            preprocess.emplace_back(L"-P");
            preprocess.emplace_back(L"-HV");
            preprocess.emplace_back(L"2021");
            add_include_directories(preprocess);
            preprocess.emplace_back(L"-D");
            preprocess.push_back(widen(std::string{dxil_vertex_index_define}));
            add_defines(preprocess, defines);
            dxc_run preprocessed = run_dxc(source, preprocess, DXC_OUT_HLSL);
            if (!preprocessed.succeeded)
            {
                dxc_output output;
                output.diagnostics =
                    preprocessed.diagnostics.empty() ? "DXC did not preprocess the source" : preprocessed.diagnostics;
                return output;
            }
            const std::string_view text{static_cast<const char*>(preprocessed.output->GetBufferPointer()),
                                        preprocessed.output->GetBufferSize()};
            dxil_rewrite_result rewritten = rewrite_for_dxil(text.substr(0, text.find('\0')), stage);
            if (!rewritten.error.empty())
            {
                dxc_output output;
                output.diagnostics = rewritten.error;
                return output;
            }

            std::vector<std::wstring> compile;
            compile.push_back(widen(name));
            for (const wchar_t* argument : dxil_arguments)
            {
                compile.emplace_back(argument);
            }
            compile.emplace_back(L"-T");
            compile.emplace_back(dxil_needs_ray_query(rewritten.source) ? ray_query_profile(stage)
                                                                        : target_profile(stage));
            compile.emplace_back(L"-E");
            compile.push_back(widen(entry_point));
            return to_words(run_dxc(rewritten.source, compile, DXC_OUT_OBJECT), "DXC produced no DXIL");
        }
    } // namespace

    dxc_output compile_with_dxc(std::string_view source,
                                shader_stage stage,
                                const shader_defines& defines,
                                const std::string& name,
                                const std::string& entry_point,
                                shader_target target)
    {
        if (target == shader_target::dxil)
        {
            return compile_dxil(source, stage, defines, name, entry_point);
        }
        std::vector<std::wstring> owned;
        owned.reserve(16 + defines.size());
        owned.push_back(widen(name));
        for (const wchar_t* argument : fixed_arguments)
        {
            owned.emplace_back(argument);
        }
        owned.emplace_back(L"-T");
        owned.emplace_back(target_profile(stage));
        owned.emplace_back(L"-E");
        owned.push_back(widen(entry_point));
        add_include_directories(owned);
        add_defines(owned, defines);
        return to_words(run_dxc(source, owned, DXC_OUT_OBJECT), "DXC produced no SPIR-V");
    }

#if defined(_WIN32)
    bool reflect_dxil(std::span<const uint32_t> container, dxil_reflection& out)
    {
        thread_compiler& dxc = compiler_for_this_thread();
        DxcBuffer buffer{};
        buffer.Ptr = container.data();
        buffer.Size = container.size_bytes();
        buffer.Encoding = 0;
        com_ptr<ID3D12ShaderReflection> reflection;
        if (FAILED(dxc.utils->CreateReflection(&buffer, __uuidof(ID3D12ShaderReflection), reflection.put())) ||
            !reflection)
        {
            return false;
        }
        D3D12_SHADER_DESC desc{};
        if (FAILED(reflection->GetDesc(&desc)))
        {
            return false;
        }
        out = {};
        for (UINT i = 0; i < desc.BoundResources; ++i)
        {
            D3D12_SHADER_INPUT_BIND_DESC bind{};
            if (FAILED(reflection->GetResourceBindingDesc(i, &bind)))
            {
                continue;
            }
            dxil_binding binding{};
            binding.space = bind.Space;
            binding.reg = bind.BindPoint;
            switch (bind.Type)
            {
            case D3D_SIT_CBUFFER:
                binding.kind = dxil_register_class::cbv;
                break;
            case D3D_SIT_SAMPLER:
                binding.kind = dxil_register_class::sampler;
                break;
            case D3D_SIT_STRUCTURED:
                binding.kind = dxil_register_class::srv;
                binding.structure_stride = bind.NumSamples;
                break;
            case D3D_SIT_BYTEADDRESS:
                binding.kind = dxil_register_class::srv;
                binding.raw = true;
                break;
            case D3D_SIT_UAV_RWSTRUCTURED:
            case D3D_SIT_UAV_APPEND_STRUCTURED:
            case D3D_SIT_UAV_CONSUME_STRUCTURED:
            case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                binding.kind = dxil_register_class::uav;
                binding.structure_stride = bind.NumSamples;
                break;
            case D3D_SIT_UAV_RWBYTEADDRESS:
                binding.kind = dxil_register_class::uav;
                binding.raw = true;
                break;
            case D3D_SIT_UAV_RWTYPED:
                binding.kind = dxil_register_class::uav;
                break;
            default:
                binding.kind = dxil_register_class::srv;
                break;
            }
            out.bindings.push_back(binding);
        }
        for (UINT i = 0; i < desc.InputParameters; ++i)
        {
            D3D12_SIGNATURE_PARAMETER_DESC parameter{};
            if (SUCCEEDED(reflection->GetInputParameterDesc(i, &parameter)) && parameter.SemanticName != nullptr &&
                dxil_instance_index_semantic == std::string_view{parameter.SemanticName})
            {
                out.instance_index = true;
            }
        }
        return true;
    }
#endif

    const std::string& dxc_version()
    {
        static std::mutex mutex;
        static std::string version;
        const std::lock_guard lock{mutex};
        if (!version.empty())
        {
            return version;
        }
        com_ptr<IDxcCompiler3> compiler = create<IDxcCompiler3>(CLSID_DxcCompiler);
        UINT32 major = 0;
        UINT32 minor = 0;
        com_ptr<IDxcVersionInfo> info;
        if (SUCCEEDED(compiler->QueryInterface(__uuidof(IDxcVersionInfo), info.put())) && info)
        {
            info->GetVersion(&major, &minor);
        }
        std::string text = "dxc " + std::to_string(major) + "." + std::to_string(minor);
        com_ptr<IDxcVersionInfo2> info2;
        if (SUCCEEDED(compiler->QueryInterface(__uuidof(IDxcVersionInfo2), info2.put())) && info2)
        {
            UINT32 commits = 0;
            char* hash = nullptr;
            if (SUCCEEDED(info2->GetCommitInfo(&commits, &hash)))
            {
                text += " (" + std::to_string(commits) + " commits";
                if (hash != nullptr)
                {
                    text += ", ";
                    text += hash;
                    CoTaskMemFree(hash);
                }
                text += ")";
            }
        }
        for (const wchar_t* argument : fixed_arguments)
        {
            text += ' ';
            text += narrow(argument);
        }
        for (const std::string_view root : shader_include_roots)
        {
            text += " -I ";
            text += root;
        }
        version = std::move(text);
        return version;
    }
} // namespace rendering_engine::gpu::detail

#endif
