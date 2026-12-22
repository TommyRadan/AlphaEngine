// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/scene_objects.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>

#include <nlohmann/json.hpp>

#include <core/guid.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>

namespace assets
{
    namespace
    {
        using json = nlohmann::ordered_json;

        constexpr std::string_view k_scene_format = "alphaengine.scene";

        // One object file read and checked, ready to join.
        struct parsed_object
        {
            core::guid id;
            double order{0.0};
            json nodes;
        };

        bool fail(std::string* error, std::string reason)
        {
            if (error != nullptr)
            {
                *error = std::move(reason);
            }
            return false;
        }

        // @p text as an object file named @p name, or std::nullopt with @p problem set.
        std::optional<parsed_object>
        parse_object(const std::string& name, const std::string& text, std::string& problem)
        {
            json document = json::parse(text, nullptr, false);
            if (document.is_discarded() || !document.is_object())
            {
                problem = name + " is not a JSON object";
                return std::nullopt;
            }
            const auto format = document.find("format");
            if (format == document.end() || !format->is_string() || format->get<std::string>() != scene_object_format)
            {
                problem = name + ": \"format\" is not \"" + std::string{scene_object_format} + "\"";
                return std::nullopt;
            }
            const auto guid = document.find("guid");
            std::optional<core::guid> id = guid != document.end() && guid->is_string()
                                               ? core::guid::parse(guid->get<std::string>())
                                               : std::nullopt;
            if (!id.has_value() || id->is_nil())
            {
                problem = name + ": \"guid\" is not 32 hex digits";
                return std::nullopt;
            }
            const auto order = document.find("order");
            if (order == document.end() || !order->is_number())
            {
                problem = name + ": \"order\" is missing or not a number";
                return std::nullopt;
            }
            const auto nodes = document.find("nodes");
            if (nodes == document.end() || !nodes->is_array() || nodes->empty() || !(*nodes)[0].is_object())
            {
                problem = name + ": \"nodes\" is missing, empty or not an array of node entries";
                return std::nullopt;
            }
            parsed_object out;
            out.id = *id;
            out.order = order->get<double>();
            out.nodes = std::move(*nodes);
            return out;
        }

        // Takes an object file's top-level "guid", "order" and "cut_from", stopping at its nodes once it has the
        // first two, so a large object's nodes are not parsed; a partition writes "cut_from" above them.
        struct header_reader final : json::json_sax_t
        {
            scene_object_header header;
            // Whether it stopped at the nodes with nothing left to find, rather than at the end of the text or an
            // error in it.
            bool complete{false};

            std::optional<scene_object_header> result() const
            {
                return header.id.is_nil() ? std::nullopt : std::optional<scene_object_header>{header};
            }

            bool null() override
            {
                return true;
            }
            bool boolean(bool /*unused*/) override
            {
                return true;
            }
            bool number_integer(json::number_integer_t number) override
            {
                return take_number(static_cast<double>(number));
            }
            bool number_unsigned(json::number_unsigned_t number) override
            {
                return take_number(static_cast<double>(number));
            }
            bool number_float(json::number_float_t number, const json::string_t& /*unused*/) override
            {
                return take_number(number);
            }
            bool string(json::string_t& text) override
            {
                if (m_depth == 1 && m_key == "guid")
                {
                    header.id = core::guid::parse(text).value_or(core::guid{});
                }
                else if (m_depth == 1 && m_key == "cut_from")
                {
                    header.cut_from = core::guid::parse(text).value_or(core::guid{});
                }
                return true;
            }
            bool binary(json::binary_t& /*unused*/) override
            {
                return true;
            }
            bool start_object(std::size_t /*unused*/) override
            {
                ++m_depth;
                return true;
            }
            bool key(json::string_t& name) override
            {
                if (m_depth == 1)
                {
                    m_key = name;
                    complete = name == "nodes" && !header.id.is_nil() && std::isfinite(header.order);
                }
                return !complete;
            }
            bool end_object() override
            {
                --m_depth;
                return true;
            }
            bool start_array(std::size_t /*unused*/) override
            {
                ++m_depth;
                return true;
            }
            bool end_array() override
            {
                --m_depth;
                return true;
            }
            bool parse_error(std::size_t /*unused*/,
                             const std::string& /*unused*/,
                             const nlohmann::detail::exception& /*unused*/) override
            {
                return false;
            }

        private:
            bool take_number(double number)
            {
                if (m_depth == 1 && m_key == "order")
                {
                    header.order = number;
                }
                return true;
            }

            int m_depth{0};
            std::string m_key;
        };

        header_reader read_header(std::string_view text)
        {
            header_reader reader;
            json::sax_parse(text.begin(), text.end(), &reader);
            return reader;
        }
    } // namespace

    std::filesystem::path scene_objects_directory(const std::filesystem::path& scene)
    {
        const std::string file = core::os::path_to_utf8(scene.filename());
        const std::size_t dot = file.find('.');
        const std::string name = dot == std::string::npos || dot == 0 ? file : file.substr(0, dot);
        return scene.parent_path() / core::os::utf8_path(name + ".objects");
    }

    bool is_split_scene(std::string_view scene_text)
    {
        // A cheap look before a full parse: only a split scene file names a layout.
        if (scene_text.find("\"layout\"") == std::string_view::npos)
        {
            return false;
        }
        const json document = json::parse(scene_text, nullptr, false);
        if (document.is_discarded() || !document.is_object())
        {
            return false;
        }
        const auto layout = document.find("layout");
        return layout != document.end() && layout->is_string() && layout->get<std::string>() == "split";
    }

    std::optional<scene_object_header> read_scene_object_header(const std::filesystem::path& file)
    {
        // The header of a file a save wrote ends well within this, its nodes after it.
        constexpr std::uint64_t k_start_size = 512;
        const core::vfs& files = core::default_vfs();
        const std::optional<std::uint64_t> size = files.file_size(file);
        std::vector<std::byte> start;
        if (size.has_value() && *size > k_start_size && files.read_file_range(file, 0, k_start_size, start))
        {
            const header_reader reader =
                read_header(std::string_view{reinterpret_cast<const char*>(start.data()), start.size()});
            if (reader.complete)
            {
                return reader.result();
            }
        }
        std::string text;
        if (!files.read_text_file(file, text))
        {
            return std::nullopt;
        }
        return read_header(text).result();
    }

    std::optional<std::string> join_scene_objects(std::string_view scene_text,
                                                  const std::vector<scene_object_source>& objects,
                                                  bool keep_object_keys,
                                                  std::vector<std::string>& problems,
                                                  std::string* error,
                                                  std::map<std::string, core::guid>* joined)
    {
        json scene = json::parse(scene_text, nullptr, false);
        if (scene.is_discarded() || !scene.is_object())
        {
            fail(error, "not a JSON object");
            return std::nullopt;
        }
        const auto format = scene.find("format");
        if (format == scene.end() || !format->is_string() || format->get<std::string>() != k_scene_format)
        {
            fail(error, "\"format\" is not \"" + std::string{k_scene_format} + "\"");
            return std::nullopt;
        }
        const auto layout = scene.find("layout");
        if (layout == scene.end() || !layout->is_string() || layout->get<std::string>() != "split")
        {
            fail(error, "not a split scene file (its \"layout\" is not \"split\")");
            return std::nullopt;
        }

        std::vector<parsed_object> parsed;
        // Where in parsed each object is, and the file that gave it.
        std::map<core::guid, std::pair<std::size_t, const scene_object_source*>> taken;
        // By name, so which of two files claiming one GUID is kept does not
        // depend on the order the caller listed them in.
        std::vector<const scene_object_source*> sorted;
        for (const scene_object_source& object : objects)
        {
            if (object.name.ends_with(scene_object_extension))
            {
                sorted.push_back(&object);
            }
        }
        std::sort(sorted.begin(),
                  sorted.end(),
                  [](const scene_object_source* a, const scene_object_source* b) { return a->name < b->name; });
        for (const scene_object_source* object : sorted)
        {
            std::string problem;
            std::optional<parsed_object> read = parse_object(object->name, object->text, problem);
            if (!read.has_value())
            {
                problems.push_back(std::move(problem));
                continue;
            }
            const std::string expected = read->id.to_string() + std::string{scene_object_extension};
            if (object->name != expected)
            {
                problems.push_back(object->name + " holds the object " + read->id.to_string() +
                                   ", whose file is named " + expected);
            }
            const auto [first, added] = taken.try_emplace(read->id, parsed.size(), object);
            if (added)
            {
                parsed.push_back(std::move(*read));
                continue;
            }
            // A save writes the object to the file named after it, so any other is a copy or was left by a rename.
            auto& [index, kept] = first->second;
            const scene_object_source* left_out = object->name == expected ? std::exchange(kept, object) : object;
            problems.push_back(left_out->name + ": the object " + read->id.to_string() +
                               " is in another file as well; left out");
            if (kept == object)
            {
                parsed[index] = std::move(*read);
            }
        }
        if (joined != nullptr)
        {
            for (const auto& [id, place] : taken)
            {
                joined->emplace(place.second->name, id);
            }
        }
        std::sort(parsed.begin(),
                  parsed.end(),
                  [](const parsed_object& a, const parsed_object& b)
                  { return a.order != b.order ? a.order < b.order : a.id < b.id; });

        json nodes = json::array();
        int64_t next_id = 1;
        for (parsed_object& object : parsed)
        {
            const std::string label = object.id.to_string() + std::string{scene_object_extension};
            std::map<int64_t, int64_t> renumbered;
            bool first = true;
            for (json& entry : object.nodes)
            {
                if (!entry.is_object())
                {
                    problems.push_back(label + ": a node entry is not an object; skipped");
                    continue;
                }
                json joined = json::object();
                const int64_t id = next_id++;
                const auto local = entry.find("id");
                if (local != entry.end() && local->is_number_integer())
                {
                    renumbered.emplace(local->get<int64_t>(), id);
                }
                joined["id"] = id;
                if (first && keep_object_keys)
                {
                    joined["guid"] = object.id.to_string();
                    joined["order"] = object.order;
                }
                for (auto it = entry.begin(); it != entry.end(); ++it)
                {
                    if (it.key() == "id" || it.key() == "guid" || it.key() == "order")
                    {
                        continue;
                    }
                    if (it.key() == "parent")
                    {
                        const json& parent = it.value();
                        const auto found =
                            parent.is_number_integer() ? renumbered.find(parent.get<int64_t>()) : renumbered.end();
                        if (first || parent.is_null())
                        {
                            if (!parent.is_null())
                            {
                                problems.push_back(label + ": the object's own node names a parent; placed at the "
                                                           "top level");
                            }
                            joined["parent"] = nullptr;
                        }
                        else if (found != renumbered.end())
                        {
                            joined["parent"] = found->second;
                        }
                        else
                        {
                            problems.push_back(label + ": a node names a parent not listed before it in the file; "
                                                       "placed under the object's own node");
                            joined["parent"] = renumbered.begin()->second;
                        }
                        continue;
                    }
                    joined[it.key()] = std::move(it.value());
                }
                if (!joined.contains("parent"))
                {
                    joined["parent"] = nullptr;
                }
                nodes.push_back(std::move(joined));
                first = false;
            }
        }

        json out = json::object();
        for (auto it = scene.begin(); it != scene.end(); ++it)
        {
            if (it.key() != "layout")
            {
                out[it.key()] = std::move(it.value());
            }
        }
        out["nodes"] = std::move(nodes);
        return out.dump(4) + "\n";
    }

    std::optional<std::string> read_scene_source(const std::filesystem::path& scene, std::string* error)
    {
        std::string text;
        if (!core::os::read_text_file(scene, text, error))
        {
            return std::nullopt;
        }
        if (!is_split_scene(text))
        {
            return text;
        }
        const std::filesystem::path directory = scene_objects_directory(scene);
        std::vector<std::string> names;
        core::os::list_files(directory, names);
        std::vector<scene_object_source> objects;
        for (std::string& name : names)
        {
            if (!name.ends_with(scene_object_extension))
            {
                continue;
            }
            scene_object_source object{std::move(name), {}};
            if (!core::os::read_text_file(directory / core::os::utf8_path(object.name), object.text, error))
            {
                return std::nullopt;
            }
            objects.push_back(std::move(object));
        }
        std::vector<std::string> problems;
        std::optional<std::string> joined = join_scene_objects(text, objects, false, problems, error);
        if (joined.has_value() && !problems.empty())
        {
            std::string reason = problems.front();
            for (std::size_t i = 1; i < problems.size(); ++i)
            {
                reason += "; " + problems[i];
            }
            fail(error, std::move(reason));
            return std::nullopt;
        }
        return joined;
    }
} // namespace assets
