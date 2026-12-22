// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <core/vfs/vfs.hpp>
#include <rendering_engine/gpu/precompiled_shaders.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/shader_library.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;
    namespace shader_library = rendering_engine::gpu::shader_library;

    constexpr uint32_t spirv_magic = 0x07230203u;
    constexpr uint32_t op_entry_point = 15;
    constexpr uint32_t op_decorate = 71;
    constexpr uint32_t op_member_decorate = 72;
    constexpr uint32_t decoration_offset = 35;
    constexpr uint32_t decoration_binding = 33;
    constexpr uint32_t decoration_descriptor_set = 34;

    // Every value an OpDecorate of the given decoration carries in a module.
    std::vector<uint32_t> decorations(const std::vector<uint32_t>& spirv, uint32_t decoration)
    {
        std::vector<uint32_t> values;
        std::size_t word = 5;
        while (word < spirv.size())
        {
            const uint32_t count = spirv[word] >> 16u;
            const uint32_t opcode = spirv[word] & 0xFFFFu;
            if (count == 0)
            {
                break;
            }
            if (opcode == op_decorate && count >= 4 && spirv[word + 2] == decoration)
            {
                values.push_back(spirv[word + 3]);
            }
            word += count;
        }
        return values;
    }

    // Every member offset an OpMemberDecorate gives in a module, in the
    // order they appear.
    std::vector<uint32_t> member_offsets(const std::vector<uint32_t>& spirv)
    {
        std::vector<uint32_t> offsets;
        std::size_t word = 5;
        while (word < spirv.size())
        {
            const uint32_t count = spirv[word] >> 16u;
            const uint32_t opcode = spirv[word] & 0xFFFFu;
            if (count == 0)
            {
                break;
            }
            if (opcode == op_member_decorate && count >= 5 && spirv[word + 3] == decoration_offset)
            {
                offsets.push_back(spirv[word + 4]);
            }
            word += count;
        }
        return offsets;
    }

    // The name of the module's first OpEntryPoint, or empty.
    std::string entry_point_name(const std::vector<uint32_t>& spirv)
    {
        std::size_t word = 5;
        while (word < spirv.size())
        {
            const uint32_t count = spirv[word] >> 16u;
            const uint32_t opcode = spirv[word] & 0xFFFFu;
            if (count == 0)
            {
                break;
            }
            if (opcode == op_entry_point && count >= 4)
            {
                // The name's UTF-8 bytes follow the execution model and the
                // function's id, null-terminated, four to a word.
                std::string name;
                for (std::size_t i = word + 3; i < word + count; ++i)
                {
                    for (uint32_t shift = 0; shift < 32; shift += 8)
                    {
                        const auto c = static_cast<char>((spirv[i] >> shift) & 0xFFu);
                        if (c == '\0')
                        {
                            return name;
                        }
                        name += c;
                    }
                }
                return name;
            }
            word += count;
        }
        return {};
    }

    bool contains(const std::vector<uint32_t>& values, uint32_t value)
    {
        for (const uint32_t v : values)
        {
            if (v == value)
            {
                return true;
            }
        }
        return false;
    }

    // A content root mounted as the VFS root for the test's length, its
    // shaders dropped from the library on both ends.
    struct content_fixture
    {
        explicit content_fixture(std::vector<std::string> paths) : touched(std::move(paths))
        {
            REQUIRE(core::default_vfs().mount_count() == 0);
            core::default_vfs().mount_directory(directory.path());
            forget();
        }

        ~content_fixture()
        {
            core::default_vfs().unmount_all();
            forget();
        }

        content_fixture(const content_fixture&) = delete;
        content_fixture& operator=(const content_fixture&) = delete;

        void write_shader(std::string_view path, std::string_view text) const
        {
            directory.write_file(std::string{shader_library::asset_directory} + std::string{path}, text);
            shader_library::refresh(path);
        }

        void forget() const
        {
            for (const std::string& path : touched)
            {
                shader_library::refresh(path);
            }
            (void)shader_library::changed_asset_paths();
        }

        tests::temporary_directory directory;
        std::vector<std::string> touched;
    };

    constexpr std::string_view solid_pixel_shader = "float4 ps_main() : SV_Target0\n"
                                                    "{\n"
                                                    "    return float4(1.0, 0.5, 0.25, 1.0);\n"
                                                    "}\n";
} // namespace

TEST_CASE("shader compiler: a library shader that is not an .hlsl file fails, naming it")
{
    try
    {
        (void)gpu::compile_library_shader("game/water.frag.glsl", gpu::shader_stage::fragment);
        FAIL("a GLSL path compiled");
    }
    catch (const std::runtime_error& error)
    {
        const std::string message = error.what();
        CHECK(message.find("game/water.frag.glsl") != std::string::npos);
        CHECK(message.find("is not an HLSL shader") != std::string::npos);
    }
}

TEST_CASE("shader compiler: every stage has its HLSL entry point")
{
    CHECK(gpu::default_entry_point(gpu::shader_stage::vertex) == "vs_main");
    CHECK(gpu::default_entry_point(gpu::shader_stage::fragment) == "ps_main");
    CHECK(gpu::default_entry_point(gpu::shader_stage::compute) == "cs_main");
}

TEST_CASE("shader compiler: DXC compiles HLSL to SPIR-V from the stage's entry point" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    const std::vector<uint32_t> spirv =
        gpu::compile_hlsl_to_spirv(solid_pixel_shader, gpu::shader_stage::fragment, gpu::shader_compile_options{});
    REQUIRE(spirv.size() > 5);
    CHECK(spirv.front() == spirv_magic);
    // The backend creates every stage from the module's "main".
    CHECK(entry_point_name(spirv) == "main");

    gpu::shader_compile_options named{};
    named.entry_point = "ps_main";
    CHECK(gpu::compile_hlsl_to_spirv(solid_pixel_shader, gpu::shader_stage::fragment, named).front() == spirv_magic);
}

TEST_CASE("shader compiler: an HLSL compile takes its definitions" * doctest::skip(!gpu::has_shader_compiler))
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    const std::string_view source = "#ifndef TINT\n"
                                    "#error TINT is not defined\n"
                                    "#endif\n"
                                    "float4 ps_main() : SV_Target0\n"
                                    "{\n"
                                    "    return float4(TINT, TINT, TINT, 1.0);\n"
                                    "}\n";
    gpu::shader_compile_options options{};
    options.name = "tint.hlsl";
    CHECK_THROWS_AS(gpu::compile_hlsl_to_spirv(source, gpu::shader_stage::fragment, options), std::runtime_error);

    options.defines = {{"TINT", "0.5"}};
    CHECK(gpu::compile_hlsl_to_spirv(source, gpu::shader_stage::fragment, options).front() == spirv_magic);
}

TEST_CASE("shader compiler: a failed HLSL compile throws DXC's diagnostics with the shader's name and stage" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    gpu::shader_compile_options options{};
    options.name = "broken.hlsl";
    std::string message;
    try
    {
        (void)gpu::compile_hlsl_to_spirv(
            "float4 ps_main() : SV_Target0 { return undeclared_value; }\n", gpu::shader_stage::fragment, options);
    }
    catch (const std::runtime_error& error)
    {
        message = error.what();
    }
    CHECK(message.find("broken.hlsl") != std::string::npos);
    CHECK(message.find("fragment") != std::string::npos);
    CHECK(message.find("undeclared_value") != std::string::npos);
}

TEST_CASE("shader compiler: an HLSL library shader includes by library path and binds through bindings.hlsli" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    const content_fixture content{{"game/tint.hlsl", "game/include/tint_common.hlsli"}};
    content.write_shader("game/include/tint_common.hlsli",
                         "#include \"include/bindings.hlsli\"\n"
                         "struct tint_constants\n"
                         "{\n"
                         "    float4 color;\n"
                         "};\n"
                         "[[vk::binding(BINDING_PER_FRAME, 0)]] ConstantBuffer<tint_constants> u_tint;\n");
    content.write_shader("game/tint.hlsl",
                         "#include \"game/include/tint_common.hlsli\"\n"
                         "float4 ps_main() : SV_Target0\n"
                         "{\n"
                         "    return u_tint.color;\n"
                         "}\n");

    const std::vector<uint32_t> spirv = gpu::compile_library_shader("game/tint.hlsl", gpu::shader_stage::fragment);
    REQUIRE(spirv.size() > 5);
    CHECK(spirv.front() == spirv_magic);
    CHECK(contains(decorations(spirv, decoration_binding), gpu::shader_bindings::per_frame));
    CHECK(contains(decorations(spirv, decoration_descriptor_set), 0));

    const std::vector<std::string> files = gpu::shader_dependencies("game/tint.hlsl");
    CHECK(files ==
          std::vector<std::string>{"game/tint.hlsl", "game/include/tint_common.hlsli", "include/bindings.hlsli"});
}

TEST_CASE("shader compiler: an include the library does not hold fails the HLSL compile" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    gpu::shader_compile_options options{};
    options.name = "missing.hlsl";
    CHECK_THROWS_AS(gpu::compile_hlsl_to_spirv("#include \"include/not_there.hlsli\"\n"
                                               "float4 ps_main() : SV_Target0 { return 0; }\n",
                                               gpu::shader_stage::fragment,
                                               options),
                    std::runtime_error);
}

TEST_CASE("shader compiler: the disk cache serves a repeated HLSL compile and keys on the entry point" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const tests::temporary_directory cache_directory;
    gpu::set_shader_cache_directory(cache_directory.path());

    const std::string_view source = "float4 ps_main() : SV_Target0 { return 1.0; }\n"
                                    "float4 ps_other() : SV_Target0 { return 0.5; }\n";
    const gpu::shader_cache_stats before = gpu::shader_cache_statistics();
    const std::vector<uint32_t> first =
        gpu::compile_hlsl_to_spirv(source, gpu::shader_stage::fragment, gpu::shader_compile_options{});
    const std::vector<uint32_t> second =
        gpu::compile_hlsl_to_spirv(source, gpu::shader_stage::fragment, gpu::shader_compile_options{});
    gpu::shader_compile_options other{};
    other.entry_point = "ps_other";
    const std::vector<uint32_t> third = gpu::compile_hlsl_to_spirv(source, gpu::shader_stage::fragment, other);
    const gpu::shader_cache_stats after = gpu::shader_cache_statistics();

    gpu::set_shader_cache_directory({});

    CHECK(first == second);
    CHECK(first != third);
    CHECK(after.hits - before.hits == 1);
    CHECK(after.misses - before.misses == 2);
}

TEST_CASE("shader compiler: compiles on several threads at once give what one thread gives, each counted once" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const tests::temporary_directory cache_directory;
    gpu::set_shader_cache_directory(cache_directory.path());

    // Each compile includes a library header, so the threads share the shader library's lookups too.
    const std::string_view source = "#include \"include/constants.hlsli\"\n"
                                    "float4 ps_main() : SV_Target0 { return VALUE; }\n";
    constexpr std::size_t count = 16;
    constexpr std::size_t threads = 8;
    const auto compile = [source](std::size_t index)
    {
        gpu::shader_compile_options options{};
        options.defines = {{"VALUE", std::to_string(index)}};
        return gpu::compile_hlsl_to_spirv(source, gpu::shader_stage::fragment, options);
    };

    const gpu::shader_cache_stats before = gpu::shader_cache_statistics();
    std::vector<std::vector<uint32_t>> compiled(count);
    // Why each compile failed: an exception that leaves a thread ends the run.
    std::vector<std::string> errors(count);
    {
        std::vector<std::thread> workers;
        for (std::size_t thread = 0; thread < threads; ++thread)
        {
            workers.emplace_back(
                [&compiled, &errors, &compile, thread]
                {
                    for (std::size_t index = thread; index < count; index += threads)
                    {
                        try
                        {
                            compiled[index] = compile(index);
                        }
                        catch (const std::exception& error)
                        {
                            errors[index] = error.what();
                        }
                    }
                });
        }
        for (std::thread& worker : workers)
        {
            worker.join();
        }
    }
    CHECK(errors == std::vector<std::string>(count));
    const gpu::shader_cache_stats parallel = gpu::shader_cache_statistics();

    // Again on this thread, from the disk cache the threads wrote.
    std::vector<std::vector<uint32_t>> again;
    for (std::size_t index = 0; index < count; ++index)
    {
        again.push_back(compile(index));
    }
    const gpu::shader_cache_stats after = gpu::shader_cache_statistics();
    gpu::set_shader_cache_directory({});

    CHECK(parallel.misses - before.misses == count);
    CHECK(parallel.hits - before.hits == 0);
    CHECK(after.hits - parallel.hits == count);
    CHECK(after.misses - parallel.misses == 0);
    CHECK(again == compiled);
    REQUIRE(compiled[0].size() >= 5);
    CHECK(compiled[0].front() == spirv_magic);
    CHECK(compiled[0] != compiled[1]);
}

TEST_CASE("shader compiler: HLSL buffers follow the std140 layout the C++ side writes" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    // DXC's relaxed packing would put b at 4; std140 aligns a float3 to 16.
    const std::vector<uint32_t> spirv =
        gpu::compile_hlsl_to_spirv("struct block\n"
                                   "{\n"
                                   "    float a;\n"
                                   "    float3 b;\n"
                                   "    float2 c;\n"
                                   "};\n"
                                   "[[vk::binding(0, 0)]] ConstantBuffer<block> u_block;\n"
                                   "float4 ps_main() : SV_Target0\n"
                                   "{\n"
                                   "    return float4(u_block.b, u_block.a + u_block.c.x);\n"
                                   "}\n",
                                   gpu::shader_stage::fragment,
                                   gpu::shader_compile_options{});
    CHECK(member_offsets(spirv) == std::vector<uint32_t>{0, 16, 32});
}

TEST_CASE("precompiled shaders: a registered table serves a build that compiles no shader at run time")
{
    // A one-variant table, as the source alpha_shaderc generates hands the
    // engine as a game starts; its words stand in for the compiled code.
    const uint64_t key =
        gpu::precompiled_shader_key("passes/tonemap.hlsl", gpu::shader_stage::fragment, {}, gpu::shader_target::spirv);
    static constexpr uint32_t words[] = {spirv_magic, 1u, 2u, 3u};
    const gpu::detail::precompiled_shader table[] = {{key, words, 4}};
    gpu::detail::set_precompiled_shaders(table, 1);
    gpu::set_runtime_shader_compilation(false);

    std::size_t count = 0;
    CHECK(gpu::detail::precompiled_shaders(count) == table);
    CHECK(count == 1);
    const std::vector<uint32_t> served =
        gpu::compile_library_shader("passes/tonemap.hlsl", gpu::shader_stage::fragment, {}, gpu::shader_target::spirv);
    CHECK(served == std::vector<uint32_t>{spirv_magic, 1u, 2u, 3u});
    // A variant the table lacks fails, naming it, rather than compiling.
    CHECK_THROWS_AS(
        gpu::compile_library_shader(
            "passes/tonemap.hlsl", gpu::shader_stage::fragment, {{"MISSING", ""}}, gpu::shader_target::spirv),
        std::runtime_error);

    // The unit tests compile at run time, with no table.
    gpu::detail::set_precompiled_shaders(nullptr, 0);
    gpu::set_runtime_shader_compilation(true);
    CHECK(gpu::detail::precompiled_shaders(count) == nullptr);
    CHECK(count == 0);
}

namespace
{
    // A binary store in memory that says which of its entries another machine put.
    struct memory_store final : gpu::shader_binary_store
    {
        std::map<std::string, std::vector<std::byte>, std::less<>> entries;
        std::set<std::string, std::less<>> shared;
        int puts{0};

        // Taken out with the case that installed it, also when a compile throws: a later one would call into it.
        ~memory_store() override
        {
            gpu::set_shader_binary_store(nullptr);
        }

        std::optional<found> get(std::string_view key) override
        {
            const auto it = entries.find(key);
            if (it == entries.end())
            {
                return std::nullopt;
            }
            return found{it->second, shared.contains(key)};
        }

        void put(std::string_view key, std::span<const std::byte> bytes) override
        {
            entries[std::string{key}] = {bytes.begin(), bytes.end()};
            ++puts;
        }
    };
} // namespace

TEST_CASE("shader compiler: the binary store serves a compile the disk cache lacks, and a compile writes it" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    memory_store store;
    gpu::set_shader_binary_store(&store);

    const std::string_view source = "float4 ps_main() : SV_Target0 { return 1.0; }\n"
                                    "float4 ps_other() : SV_Target0 { return 0.5; }\n";
    const gpu::shader_cache_stats before = gpu::shader_cache_statistics();
    const std::vector<uint32_t> first =
        gpu::compile_hlsl_to_spirv(source, gpu::shader_stage::fragment, gpu::shader_compile_options{});
    CHECK(store.puts == 1);
    REQUIRE(store.entries.size() == 1);
    // The first compile's key; the map orders keys by their hash, so a later entry may come before it.
    const std::string first_key = store.entries.begin()->first;
    const std::vector<uint32_t> second =
        gpu::compile_hlsl_to_spirv(source, gpu::shader_stage::fragment, gpu::shader_compile_options{});
    // The entry, marked as another machine's: a shared hit.
    store.shared.insert(first_key);
    const std::vector<uint32_t> third =
        gpu::compile_hlsl_to_spirv(source, gpu::shader_stage::fragment, gpu::shader_compile_options{});
    gpu::shader_compile_options other{};
    other.entry_point = "ps_other";
    const std::vector<uint32_t> fourth = gpu::compile_hlsl_to_spirv(source, gpu::shader_stage::fragment, other);
    // A store entry that is no SPIR-V is a miss, compiled and written again.
    std::vector<std::byte>& entry = store.entries.at(first_key);
    entry.assign(entry.size(), std::byte{0});
    const std::vector<uint32_t> fifth =
        gpu::compile_hlsl_to_spirv(source, gpu::shader_stage::fragment, gpu::shader_compile_options{});
    const gpu::shader_cache_stats after = gpu::shader_cache_statistics();

    CHECK(first == second);
    CHECK(first == third);
    CHECK(first == fifth);
    CHECK(first != fourth);
    CHECK(store.entries.size() == 2);
    CHECK(store.puts == 3);
    CHECK(after.misses - before.misses == 3);
    CHECK(after.hits - before.hits == 2);
    CHECK(after.store_hits - before.store_hits == 2);
    CHECK(after.shared_hits - before.shared_hits == 1);
}

TEST_CASE("shader compiler: the binary key covers the source, the stage, the configuration and the target")
{
    const std::string source =
        "#include \"include/coordinates.hlsli\"\nfloat4 ps_main() : SV_Target0 { return 1.0; }\n";
    const std::string key =
        gpu::shader_binary_key(source, gpu::shader_stage::fragment, "spirv\nps_main\n", gpu::shader_target::spirv);
    CHECK(key.size() == 64);
    CHECK(key.find_first_not_of("0123456789abcdef") == std::string::npos);
    CHECK(key ==
          gpu::shader_binary_key(source, gpu::shader_stage::fragment, "spirv\nps_main\n", gpu::shader_target::spirv));
    CHECK(key != gpu::shader_binary_key(
                     source + " ", gpu::shader_stage::fragment, "spirv\nps_main\n", gpu::shader_target::spirv));
    CHECK(key !=
          gpu::shader_binary_key(source, gpu::shader_stage::vertex, "spirv\nps_main\n", gpu::shader_target::spirv));
    CHECK(key != gpu::shader_binary_key(
                     source, gpu::shader_stage::fragment, "spirv\nps_main\nA=1\n", gpu::shader_target::spirv));
    CHECK(key !=
          gpu::shader_binary_key(source, gpu::shader_stage::fragment, "spirv\nps_main\n", gpu::shader_target::dxil));
}
