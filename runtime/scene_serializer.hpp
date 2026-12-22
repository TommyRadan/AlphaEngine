// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file scene_serializer.hpp
 * @brief Saves a scene or a subtree to JSON and builds nodes back from it:
 *        scene files and prefabs.
 *
 * **Format.** A document is one JSON object:
 * @code
 * {
 *     "format": "alphaengine.scene",
 *     "version": 4,
 *     "nodes": [
 *         {
 *             "id": 1,
 *             "name": "sun",
 *             "parent": null,
 *             "active": true,
 *             "transform": {"position": [0, 0, 5], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
 *             "components": [
 *                 {"type": "light", "fields": {"kind": "directional", "intensity": 1.0}},
 *                 {"type": "orbiting_sun", "fields": {"speed": 0.25}}
 *             ]
 *         }
 *     ]
 * }
 * @endcode
 * Nodes are listed depth first, every parent before its children and
 * siblings in order. @c id is unique within the file and @c parent names
 * the parent's id, or is @c null for a top-level node (a child of the scene
 * root, or of the node a prefab is instantiated under). @c active is the
 * node's own flag; the transform is local, rotation as a quaternion
 * (w, x, y, z). Each component entry names a type registered in
 * @ref runtime::default_type_registry and its fields, encoded by kind
 * (runtime/reflection.hpp): numbers, booleans and strings as themselves,
 * vectors / colours / quaternions as arrays, a list of points as an array
 * of them, enumerations by name, objects (a material) as
 * @c {"type", "fields"}; a handle field (an animator's skeleton) has no
 * data form and is not written. A behaviour is an entry like any
 * other, named by its registered behaviour type. The fields one object
 * carries beyond its type's (@c type_info::instance_fields — a scripted
 * behaviour's properties) are written into the same @c "fields" object and
 * applied after the type's own on load.
 *
 * **Asset references.** A field that names an asset (an asset-reference
 * field, @c field_kind::asset_ref: a mesh, a texture map, an audio clip, a
 * script) holds a VFS path or an asset-cache key, which the asset cache
 * resolves on load. When the file it names is in the asset database
 * (assets/asset_database.hpp) of the scene being saved, the reference is
 * written with that file's GUID and the path it had then:
 * @code
 * {"type": "audio_source", "fields": {"clip": {"guid": "3f2b6c0e9d8a47f1b2c3d4e5f6a7b8c9", "path": "sfx/hum.wav"}}}
 * @endcode
 * and a load into a scene whose engine has an asset database that knows
 * the GUID retargets the reference to wherever the file is now (for a
 * model's mesh, @c "gltf:<file>#mesh0/prim0", the file part), so renaming
 * or moving an asset does not break the scenes that use it. Without a
 * database, or for a GUID it does not know (with a warning), the saved
 * path is used. A plain string — a procedural mesh's key, a file outside
 * the content root, a scene saved with no database — is a path reference.
 * The database is the one in the scene's @c engine_services
 * (@c engine_services::asset_database); a scene no engine made writes and
 * reads paths alone.
 *
 * **Prefab instances.** A node entry with a @c "prefab" key is an
 * instance of the prefab file it names (an asset reference, so by GUID
 * when the database knows it) rather than a node of its own:
 * @code
 * {
 *     "id": 4, "name": "crate (2)", "parent": 1, "active": true,
 *     "transform": {"position": [3, 0, 0], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
 *     "prefab": {"guid": "6ca1602902a7322edb2b85be293ae6a1", "path": "prefabs/crate.prefab.json"},
 *     "overrides": [
 *         {"node": [1], "property": "mesh.material", "value": {"type": "standard", "fields": {...}}},
 *         {"node": [3], "property": "light.intensity", "value": 2.5},
 *         {"node": [3], "property": "transform.position", "value": [0, 0, 2]}
 *     ]
 * }
 * @endcode
 * Loading reads the prefab as it is now, gives its root the instance's own
 * name, flag and pose, applies the overrides and builds the result, so a
 * change to the prefab reaches every instance that does not override the
 * changed property. An override names a node of the prefab by its path of
 * prefab-local ids, one per prefab level — a single id, as nested prefabs
 * are not supported yet; the form leaves room for them — and a property:
 * @c "name", @c "active", @c "transform.position" / @c "rotation" /
 * @c "scale" (on a node below the root), or @c "<component type>.<field>"
 * for a field of the node's first component (or behaviour) of that type,
 * its value in the field's data form. An override whose node or property
 * the prefab no longer has is warned about and skipped. The instance's
 * root carries a @c prefab_instance_component and every node from the
 * prefab a @c prefab_node_component (runtime/components/
 * prefab_instance_component.hpp); saving writes the root back as a prefab
 * entry, with an override for each property of a prefab node that differs
 * from the prefab as it was read, and a node added right under the root as
 * an ordinary child of the entry. What overrides cannot hold — a component
 * added to or removed from a prefab node, a node added deeper down, a
 * prefab inside a prefab — is warned about and not saved. Entries with an
 * @c id are children-of-able as usual: a later entry can name the
 * instance as its parent.
 *
 * **One file per object.** A scene file may instead be in the split form
 * (assets/scene_objects.hpp has its files): the scene file holds no nodes,
 * and each top-level node with its subtree is an object file of its own,
 * @c <scene>.objects/<guid>.object.json, its node ids local to the file,
 * placed among its siblings by a fractional @c "order", so adding,
 * changing or removing one object touches no other file and two people
 * editing different objects of a level never conflict. References between
 * nodes are by name, so they cross object files unchanged; a top-level
 * prefab instance is one object file holding its prefab entry. The GUID is
 * minted the first time the node is saved split and kept on the node
 * (@c node::object_id, @c node::object_order); a whole document carries a
 * top-level node's GUID as its entry's @c "guid" when the node has one, so
 * converting a scene to the whole form and back keeps its files' names.
 * @ref scene_document::read joins the object files into one document, each
 * object's own entry carrying its @c "guid" and @c "order";
 * @ref write_scene_file writes either form, rewriting an object file only
 * when its text changes and deleting the files of objects no longer there,
 * and @ref save_scene writes the form the scene was loaded in
 * (@c scene::source_split) unless told the other, which converts it.
 *
 * **Versions.** This build writes version 4 and reads 1 to 4. Version 2
 * added the GUID form of an asset reference, version 3 prefab entries,
 * version 4 the split form and a top-level entry's object keys; an older
 * document is migrated as it is parsed — every reference in it is a path,
 * which a later version reads the same way, and it has no prefab entries or
 * object keys — and saving it again writes version 4, with GUIDs.
 *
 * **Placeholders.** A component that cannot be written as data — no
 * registered name, a renderable built in code, a mesh from a private upload
 * — is saved as @c {"type": ..., "placeholder": "<why>"} with a warning
 * rather than failing the save. A load keeps a placeholder, and any entry
 * it cannot rebuild (an unknown type, an asset that does not resolve), in a
 * @ref runtime::placeholder_component on the node, so saving the loaded
 * scene writes the same entries back: save, load and save again yield the
 * same document.
 *
 * All file I/O goes through the VFS (@c core::default_vfs). Loading and
 * instantiating build nodes with @c scene::create_node and attach
 * components, so they must not run while the target scene is being updated.
 * Main-thread-only.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/guid.hpp>
#include <core/string_id.hpp>

namespace core
{
    struct guid;
} // namespace core

namespace runtime
{
    struct scene;
    struct node;
    struct scene_manager;
    struct scene_io;
    struct type_info;
    struct engine_services;

    /** @brief The form a scene file is written in (see the file comment). */
    enum class scene_layout : uint8_t
    {
        /** @brief One file holding every node. */
        whole,
        /** @brief A scene file and one object file per top-level node. */
        split,
    };

    /**
     * @brief A scene or prefab document in memory: parsed once, then
     *        instantiated as often as needed.
     *
     * Cheap to copy (the parsed document is shared and immutable). A
     * default-constructed document is valid and holds no nodes.
     */
    struct ALPHA_API scene_document
    {
        /** @brief The empty document. */
        scene_document();

        /**
         * @brief Parses @p text; @c std::nullopt (with @p error set when
         *        non-null) when it is not JSON, not a scene document, or of a
         *        newer version than this build reads.
         */
        static std::optional<scene_document> parse(std::string_view text, std::string* error = nullptr);

        /**
         * @brief Reads and parses the scene file @p path names through the
         *        VFS (see @ref parse), either form: a split scene's object
         *        files are joined into one document (an unfit object file is
         *        warned about and left out), which @ref is_split marks.
         *
         * @ref parse refuses a split scene file's own text, which holds no
         * nodes.
         */
        static std::optional<scene_document> read(const std::filesystem::path& path, std::string* error = nullptr);

        /**
         * @brief Reads the split scene file @p path as @ref read does, with
         *        only the objects @p objects names, by object GUID. The
         *        GUID of every other object of the scene is put in
         *        @p held_back when that is not null, one that @p objects
         *        names but whose file is unfit among them. A scene file of
         *        the whole form is refused, as an object of it cannot be
         *        left out.
         */
        static std::optional<scene_document> read_objects(const std::filesystem::path& path,
                                                          const std::set<core::guid>& objects,
                                                          std::set<core::guid>* held_back,
                                                          std::string* error = nullptr);

        /** @brief Whether @ref read joined it from a scene file of the split form. */
        bool is_split() const noexcept;

        /**
         * @brief The document as indented JSON text, ending in a newline.
         *
         * Deterministic: the same document always prints the same text, with
         * keys in the order the format lists them and short arrays of
         * numbers on one line.
         */
        std::string to_string() const;

        /** @brief Writes @ref to_string to @p path through the VFS; false (with @p error set) on failure. */
        bool write(const std::filesystem::path& path, std::string* error = nullptr) const;

        /** @brief Number of nodes in the document. */
        std::size_t node_count() const noexcept;

        /**
         * @brief The format version the text was written in (1 to 4): an
         *        older document was migrated as it was parsed, and the
         *        document itself is always the current version. A document
         *        a save made is the current version.
         */
        int64_t source_version() const noexcept;

    private:
        friend struct scene_io;

        struct contents;
        explicit scene_document(std::shared_ptr<const contents> data);

        // Joins the object files of the split scene @p path, whose own text is
        // @p text: those @p chosen names, or every one when it is null, the
        // GUIDs of the rest put in @p held_back when that is not null.
        static std::optional<scene_document> read_split_scene(const std::filesystem::path& path,
                                                              const std::string& text,
                                                              const std::set<core::guid>* chosen,
                                                              std::set<core::guid>* held_back,
                                                              std::string* error);

        std::shared_ptr<const contents> m_data;
    };

    /** @brief A prefab is a scene document holding one subtree (see @ref save_subtree). */
    using prefab_document = scene_document;

    /**
     * @brief Saves @p root and everything below it as a document whose one
     *        top-level node is @p root (with its local pose) — a prefab.
     *
     * Nodes queued for destruction are left out. Problems (placeholders,
     * lossy fields) are logged as warnings; the save itself cannot fail.
     */
    ALPHA_API prefab_document save_subtree(node& root);

    /**
     * @brief Saves every node under @p scene's root (the root itself is
     *        implicit), as a whole document; a top-level node with an object
     *        GUID carries it.
     */
    ALPHA_API scene_document save_scene(scene& scene);

    /**
     * @brief Saves @p scene into the scene file @p path (through the VFS) in
     *        the form it was loaded in (@c scene::source_split); false, with
     *        an error logged, on failure.
     */
    ALPHA_API bool save_scene(scene& scene, const std::filesystem::path& path);

    /**
     * @brief Saves @p scene into the scene file @p path in the form
     *        @p layout, which becomes the scene's (@c scene::set_source_split):
     *        how a scene is converted from one form to the other.
     *
     * A save deletes an object file only when it is the scene's own
     * (@c scene::own_files) and the object's node is gone, also where the
     * file was renamed since. Any other it does not write stays, with a
     * warning that names it: it could not be read, or another program added
     * it since the load. Only a scene that holds nothing back, saved for the
     * first time to a path it did not come from, replaces all that is there.
     *
     * A scene that holds objects back (@c scene::held_back_objects) is
     * refused the whole form, which would lose them. A split save keeps
     * their object files as they are, found by the GUID each file gives its
     * object whatever it is named. One that has no file any more was deleted
     * by another program, and the save goes on with a warning; it fails
     * before it writes or deletes anything when the directory lists no file
     * at all.
     *
     * Saved to another objects directory than its source's (a save as), a
     * scene that holds objects back takes along what a save to its source
     * would keep, copied there first, but for an object it has saved there
     * since it last saved it to its source. That fails when a held-back
     * object has no file, and, with nothing written, when there is a scene
     * at @p path that this one was neither loaded from nor saved to: the
     * two would be mixed. A save as that fails part way can be tried again.
     *
     * A split save gives each top-level node that lacks one (or shares one
     * with an earlier sibling, a copy's) an object GUID and keeps the orders
     * the nodes have where they still ascend, giving the others one beside
     * those of the objects held back: a new last node goes after them all.
     * See @ref write_scene_file for what is written.
     */
    ALPHA_API bool save_scene(scene& scene, const std::filesystem::path& path, scene_layout layout);

    /**
     * @brief Writes @p document as the scene file @p path in the form
     *        @p layout, through the VFS.
     *
     * Whole, the document goes to @p path; split, @p path gets the scene
     * file of the split form and each top-level entry with its subtree an
     * object file (named by its @c "guid", placed by its @c "order", both
     * given where the entry lacks them). Either way a file is written only
     * when its text differs from what it holds, and every object file in
     * the scene's object directory that the write does not keep — a removed
     * object's, or all of them when writing the whole form — is deleted. A
     * document does not say which files its @ref scene_document::read left
     * out, so those go too: @ref save_scene keeps them.
     * @return false, with @p error set, when a file cannot be written.
     */
    ALPHA_API bool write_scene_file(const scene_document& document,
                                    const std::filesystem::path& path,
                                    scene_layout layout,
                                    std::string* error = nullptr);

    /**
     * @brief Where saving @p scene writes when nothing else is named: the
     *        file it was loaded from (@c scene::source_path), otherwise
     *        @c "scenes/<name>.scene.json" under the content root, after the
     *        name @p name the scene manager knows it by (@c "scene" when
     *        that is empty).
     */
    ALPHA_API std::filesystem::path default_scene_path(const scene& scene, std::string_view name);

    /**
     * @brief Builds @p document's nodes and components under @p parent and
     *        returns the nodes created at the top level.
     *
     * Each node is created with @c scene::create_node in @p parent's
     * scene, posed, given its components — built by their registered
     * factories, their fields applied before they attach — and then its
     * active flag, so a disabled node's components start hidden. Problems
     * are logged as warnings and never stop the rest of the document: an
     * entry that cannot be rebuilt is kept as a placeholder. Nothing is
     * created, and an error is logged, when @p parent belongs to no scene.
     * Instantiating a prefab is this call.
     *
     * Callable from inside a scene walk (a behaviour's hook): the nodes and
     * their components are created at once, as @c scene::create_node and
     * @c node::add_component allow there, while linking each node under
     * its parent and clearing a disabled node's active flag wait for the
     * scene's next drain. Until then the new nodes are outside the walk and
     * their world matrices are their local poses.
     */
    ALPHA_API std::vector<node*> instantiate(const scene_document& document, node& parent);

    /**
     * @brief Instantiates the prefab @p reference names — a prefab file's
     *        GUID (32 hex digits), resolved through the asset database of
     *        @p parent's scene's engine, or its VFS path — under @p parent
     *        as a linked instance, and returns its root, or @c nullptr (with
     *        a warning) when it cannot be read.
     *
     * The instance keeps the prefab's root name and pose; it is saved with
     * the scene as a prefab entry (see the file comment) with the
     * overrides its nodes have picked up by then.
     * Callable from inside a scene walk, as @ref instantiate is.
     */
    ALPHA_API node* instantiate_prefab(std::string_view reference, node& parent);

    /**
     * @brief Loads the scene file @p path (through the VFS) as a scene of
     *        @p scenes and returns it, or @c nullptr (with an error logged).
     *
     * The scene is named after the file — its name up to the first dot, so
     * @c "levels/forest.scene.json" loads as @c "forest" — and loaded with
     * @c load_mode::additive when @p additive is set, @c load_mode::single
     * otherwise. A scene of that name that is already loaded is unloaded
     * first, so loading a file again replaces it; a tool scene of that name
     * stays (@c scene_manager::set_tool_scene). The scene remembers
     * @p path as its @c scene::source_path, its form
     * (@c scene::source_split), and what the level gave the
     * nodes marked for save games (@c mark_save_baseline,
     * runtime/save_game.hpp). Not callable while the scenes are updating.
     *
     * An object of a split scene that is an instance of a prefab that cannot
     * be read is left out with every node of its file, which a save keeps
     * (@c scene::own_files).
     */
    ALPHA_API scene* load_scene(scene_manager& scenes, const std::filesystem::path& path, bool additive = false);

    /**
     * @brief The name a scene file loads as (@ref load_scene): its file name
     *        up to the first dot, @c "forest" for @c "levels/forest.scene.json".
     */
    ALPHA_API core::string_id scene_name_of_file(const std::filesystem::path& path);

    /**
     * @brief Loads @p document, read from the scene file @p path, as
     *        @ref load_scene of @p path does once it has read and parsed
     *        it: the scene the asynchronous load (@c scene_manager::load_async)
     *        instantiates on the main thread.
     */
    ALPHA_API scene* load_scene(scene_manager& scenes,
                                const scene_document& document,
                                const std::filesystem::path& path,
                                bool additive = false);

    /**
     * @brief Loads the scene file whose GUID is @p id, looked up in the
     *        asset database of @p scenes' engine (@c engine_services::asset_database),
     *        as @ref load_scene of its path does; @c nullptr, with an error
     *        logged, when there is no database or it does not know @p id.
     */
    ALPHA_API scene* load_scene(scene_manager& scenes, const core::guid& id, bool additive = false);

    /**
     * @brief Loads the scene @p reference names: by GUID when it is one
     *        (32 hex digits, @c core::guid::parse), by path otherwise. What a
     *        project's @c startup_scene holds.
     */
    ALPHA_API scene* load_scene_reference(scene_manager& scenes, std::string_view reference, bool additive = false);

    /**
     * @brief Loads the split scene file @p path as @ref load_scene does,
     *        with only the objects @p objects names, by object GUID: the
     *        scene holds the rest back (@c scene::held_back_objects), and
     *        saving it leaves their object files as they are. What an editor
     *        loads a region of a large scene with (which objects a world's
     *        cells hold: @c assets::read_world_object_cells); @c nullptr,
     *        with an error logged, when the file cannot be read or is of the
     *        whole form.
     *
     * An object @p objects names that cannot be built — its file is unfit,
     * or it is an instance of a prefab that cannot be read — is held back
     * too, so a save does not take it for a removed one. A GUID no file of
     * the scene gives is ignored.
     */
    ALPHA_API scene* load_scene_objects(scene_manager& scenes,
                                        const std::filesystem::path& path,
                                        const std::set<core::guid>& objects,
                                        bool additive = false);

    /**
     * @brief Loads into @p target the objects of @p objects it holds back
     *        (@c scene::held_back_objects), read from the split scene file it
     *        came from (@c scene::source_path), each as a top-level node
     *        placed by its saved order; the rest, and one that cannot be
     *        built, stay held back. Returns how many it loaded.
     *
     * A GUID @p target does not hold back is ignored: its object is loaded,
     * or was removed since. The nodes get no save-game baseline
     * (@c mark_save_baseline). Not callable while the scenes are updating.
     */
    ALPHA_API std::size_t load_held_back_objects(scene& target, const std::set<core::guid>& objects);

    /**
     * @brief Unloads the top-level nodes of @p target whose object GUIDs
     *        @p objects names, destroying them (@c scene::destroy_node) and
     *        holding their objects back, so saving the scene leaves their
     *        object files as they are. Only a scene of the split form holds
     *        objects back; returns how many it unloaded.
     *
     * An object's edits since the last save go with its node, so save first
     * to keep them: a node moved out of the object since then would also be
     * in the scene twice once the object is loaded again. An object that
     * could not be loaded again from the scene's source
     * (@c scene::source_path) stays loaded, with a warning: it has no file
     * there, or the file or a prefab it needs cannot be read. An object moved
     * below an unloaded one since the last save is held back with it.
     */
    ALPHA_API std::size_t hold_back_objects(scene& target, const std::set<core::guid>& objects);

    /**
     * @brief Keeps @p resource alive until the @ref instantiate (or
     *        @ref load_scene) in progress returns; a no-op outside one.
     *
     * For asset resolvers: an imported model is held for the rest of the
     * load, so every mesh the document takes from it resolves from that one
     * import rather than importing the file again per mesh.
     */
    ALPHA_API void keep_alive_while_loading(std::shared_ptr<const void> resource);

    /**
     * @brief The fields of @p object, a @p type (a registered component or
     *        behaviour; its most-derived object), as the JSON text a scene
     *        file holds in an entry's @c "fields": the type's fields and the
     *        ones this object carries beyond them, asset references with
     *        their GUIDs from @p services' asset database. A field with no
     *        data form (a @c handle) is left out.
     */
    ALPHA_API std::string
    save_object_fields(const type_info& type, const void* object, const engine_services* services);

    /**
     * @brief Applies @p fields, JSON text in the form @ref save_object_fields
     *        writes, to @p object, a @p type, as a scene load does before
     *        the object attaches: each field present, in the type's order;
     *        one of the wrong shape, one that does not apply and one the
     *        type does not know are skipped with a warning that starts with
     *        @p where.
     * @return false when the text is no JSON object or a setter refused its
     *         value, which leaves the object unfit to attach.
     */
    ALPHA_API bool load_object_fields(const type_info& type,
                                      void* object,
                                      std::string_view fields,
                                      const engine_services* services,
                                      std::string_view where);
} // namespace runtime
