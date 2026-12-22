// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file particle_effect.hpp
 * @brief Particle effect assets: the emitters of an effect (a fire, a
 *        puff of smoke, a shower of sparks) as plain data read from a
 *        @c .particles.json file.
 *
 * A particle effect file is a JSON object of an effect's parameters and
 * its emitters:
 * @code
 * {
 *     "parameters": { "intensity": 1.0, "tint": [1, 1, 1, 1], "target": [0, 0, 2] },
 *     "emitters": [
 *         {
 *             "name": "flames",
 *             "max_particles": 40000,
 *             "duration": 2.0, "looping": true, "start_delay": 0.0,
 *             "rate": 12000,
 *             "bursts": [ { "time": 0.0, "count": 400, "cycles": 1, "interval": 0.0 } ],
 *             "shape": { "type": "disc", "radius": 0.4, "spread": 12 },
 *             "lifetime": [0.6, 1.2], "speed": [1.0, 2.5], "size": [0.15, 0.3],
 *             "rotation": [0, 360], "angular_velocity": [-90, 90],
 *             "color": [[4.0, 1.6, 0.4, 1.0], [5.0, 2.4, 0.6, 1.0]],
 *             "color_over_life": [ { "time": 0.0, "value": [1, 1, 1, 0] },
 *                                  { "time": 0.1, "value": [1, 1, 1, 1] },
 *                                  { "time": 1.0, "value": [0.3, 0.1, 0.05, 0] } ],
 *             "size_over_life": [ { "time": 0.0, "value": 0.6 }, { "time": 1.0, "value": 1.4 } ],
 *             "forces": { "gravity": [0, 0, 1.5], "drag": 0.8, "wind": 0.5,
 *                         "noise": { "strength": 2.0, "frequency": 0.9, "scroll": 0.6 },
 *                         "attractors": [ { "position": [0, 0, 2], "strength": 3, "radius": 4 } ] },
 *             "collision": { "enabled": true, "bounce": 0.4, "friction": 0.2, "radius_scale": 1.0 },
 *             "space": "world",
 *             "render": { "mode": "billboard", "texture": "textures/particles/flame.png",
 *                         "flipbook": { "columns": 4, "rows": 4, "fps": 0, "over_life": true },
 *                         "blend": "additive", "lit": false, "softness": 0.3, "sort": false },
 *             "bindings": { "rate": "intensity", "color": "tint", "attractor_position": "target" },
 *             "seed": 17
 *         }
 *     ]
 * }
 * @endcode
 *
 * Every key is optional and takes the default of the field it fills when
 * it is left out; an effect needs one emitter, and holds at most
 * @ref max_particle_emitters. Distances are in world units, times in
 * seconds, angles in degrees, and the effect's frame is the node it plays
 * from: its +Z is an emitter's up, the axis a @c shape emits along.
 *
 * - @c max_particles caps the emitter's live particles (1 to
 *   @ref max_particles_per_emitter); a spawn past it replaces the oldest.
 * - @c duration is the length of one cycle of emission (more than 0);
 *   @c looping repeats it, otherwise the emitter stops after one;
 *   @c start_delay waits before the first.
 * - @c rate is particles a second over the cycle; each of up to
 *   @ref max_particle_bursts @c bursts spawns @c count at once at @c time
 *   into the cycle, @c cycles times, @c interval apart.
 * - @c shape places a new particle and aims it: @c type @c point,
 *   @c sphere, @c hemisphere (the upper half), @c box (@c extents, the
 *   half sizes) or @c disc (in the XY plane), of @c radius, filled or, with
 *   @c surface, on its shell or rim; it moves off within @c spread degrees
 *   of +Z (0 straight up, 180 every way), or away from the shape's centre
 *   with @c radial.
 * - @c lifetime, @c speed, @c size (the quad's width, or the mesh's scale),
 *   @c rotation and @c angular_velocity (about the view axis, or a mesh's
 *   own axis) are each a number or a [min, max] range a particle draws its
 *   start value from; @c color is one linear RGBA colour or two to draw
 *   between (RGB past 1 glows).
 * - @c color_over_life and @c size_over_life multiply the start colour and
 *   size over a particle's life (time 0 to 1), each up to
 *   @ref max_particle_curve_keys keys in time order, linear between them.
 * - @c forces: @c gravity (an acceleration), @c drag (the share of its
 *   velocity a particle loses a second), @c wind (the emitter's share of
 *   the scene's wind: the share of the difference between the wind's
 *   velocity and its own a particle takes on a second, 0, the default, for
 *   none; nothing while the scene has no wind), @c noise (a curl-noise flow of
 *   @c strength, cells @c frequency a unit across, scrolling @c scroll a
 *   second) and up to @ref max_particle_attractors @c attractors, each
 *   pulling with @c strength toward its @c position, out to @c radius
 *   (0: everywhere).
 * - @c collision bounces particles off the scene: they lose all but
 *   @c bounce of the velocity into the surface and @c friction of the
 *   velocity along it, colliding at @c radius_scale times their size;
 *   @c mode @c depth (the default) collides with the depth the camera saw
 *   the frame before, @c distance_field with the global distance field
 *   (what the camera does not see too), and with the depth while the
 *   renderer keeps no field.
 * - @c space @c world leaves particles where they spawned as the node
 *   moves; @c local carries them with it, and the forces are then the
 *   node's.
 * - @c render: @c mode @c billboard (camera-facing quads), @c stretched
 *   (quads stretched along their screen velocity by @c stretch seconds),
 *   @c mesh (the asset at @c mesh per particle) or @c ribbon (a strip
 *   through the particles in the order they spawned); @c texture tints
 *   the quads (a soft dot without one), a @c flipbook of @c columns x
 *   @c rows frames played at @c fps or over the particle's life, from a
 *   random frame with @c random_start; @c blend @c additive, @c alpha or
 *   @c premultiplied; @c lit shades with the scene's lights; @c softness
 *   fades a particle out over that distance in front of the scene's
 *   depth; @c sort draws back to front.
 * - @c bindings names, per property, the effect parameter that scales it
 *   (see @ref particle_property); a parameter is a number, a vector (three
 *   numbers) or a colour (four), and binds to properties of its kind.
 * - @c seed varies the emitter's random draws.
 *
 * A key the format does not list is a warning, a value of the wrong kind
 * or out of range an error. The asset database claims the file by its
 * @c .particles.json extension (the @c particle_effect importer,
 * assets/asset_database.hpp), and the cook step checks it with
 * @ref parse_particle_effect and copies it as it is (assets/cook.hpp).
 */

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>

namespace assets
{
    /** @brief The most emitters an effect holds. */
    inline constexpr uint32_t max_particle_emitters = 16;

    /** @brief The most live particles one emitter keeps. */
    inline constexpr uint32_t max_particles_per_emitter = 1u << 20;

    /** @brief The most bursts an emitter fires a cycle. */
    inline constexpr uint32_t max_particle_bursts = 8;

    /** @brief The most attractors an emitter's forces hold. */
    inline constexpr uint32_t max_particle_attractors = 4;

    /** @brief The most keys a curve over life holds. */
    inline constexpr uint32_t max_particle_curve_keys = 16;

    /** @brief The most parameters an effect declares. */
    inline constexpr uint32_t max_particle_parameters = 32;

    /** @brief A range a particle draws a start value from, uniformly. */
    struct particle_range
    {
        float min{0.0f};
        float max{0.0f};

        bool operator==(const particle_range&) const = default;
    };

    /** @brief A key of a colour curve over a particle's life. */
    struct particle_color_key
    {
        /** @brief The point of the particle's life, 0 (born) to 1 (dead). */
        float time{0.0f};
        /** @brief The linear RGBA multiplier there. */
        core::math::vec4 value{1.0f};

        bool operator==(const particle_color_key&) const = default;
    };

    /** @brief A key of a scalar curve over a particle's life. */
    struct particle_scalar_key
    {
        /** @brief The point of the particle's life, 0 (born) to 1 (dead). */
        float time{0.0f};
        /** @brief The multiplier there. */
        float value{1.0f};

        bool operator==(const particle_scalar_key&) const = default;
    };

    /** @brief Particles spawned at once, at a point of an emitter's cycle. */
    struct particle_burst
    {
        /** @brief Seconds into the cycle of the first. */
        float time{0.0f};
        /** @brief Particles each spawns. */
        uint32_t count{0};
        /** @brief How many it fires a cycle, 1 or more. */
        uint32_t cycles{1};
        /** @brief Seconds between them. */
        float interval{0.0f};

        bool operator==(const particle_burst&) const = default;
    };

    /** @brief The volume a new particle is placed in. */
    enum class particle_shape : uint8_t
    {
        point,
        sphere,
        hemisphere,
        box,
        disc,
    };

    /** @brief Where an emitter places its new particles and which way it sends them. */
    struct particle_emission_shape
    {
        particle_shape type{particle_shape::point};
        /** @brief The sphere's, hemisphere's or disc's radius. */
        float radius{0.0f};
        /** @brief The box's half sizes. */
        core::math::vec3 extents{0.0f, 0.0f, 0.0f};
        /** @brief Places particles on the shape's shell or rim instead of inside it. */
        bool surface{false};
        /** @brief Degrees off +Z a particle may move, 0 to 180. */
        float spread{0.0f};
        /** @brief Sends a particle away from the shape's centre instead. */
        bool radial{false};

        bool operator==(const particle_emission_shape&) const = default;
    };

    /** @brief A curl-noise flow particles drift in. */
    struct particle_noise
    {
        /** @brief The flow's acceleration; 0 turns it off. */
        float strength{0.0f};
        /** @brief Noise cells a world unit. */
        float frequency{1.0f};
        /** @brief How far the noise moves a second. */
        float scroll{0.0f};

        bool operator==(const particle_noise&) const = default;
    };

    /** @brief A point particles are pulled toward. */
    struct particle_attractor
    {
        /** @brief In the effect's frame. */
        core::math::vec3 position{0.0f, 0.0f, 0.0f};
        /** @brief The pull's acceleration at the point (negative pushes away). */
        float strength{0.0f};
        /** @brief How far it reaches, fading to nothing there; 0 for everywhere. */
        float radius{0.0f};

        bool operator==(const particle_attractor&) const = default;
    };

    /** @brief What particles collide with. */
    enum class particle_collision_mode : uint8_t
    {
        /** @brief The depth the primary view saw the frame before. */
        depth,
        /**
         * @brief The global distance field, which holds the placed meshes
         *        out of view too; the depth while the renderer keeps none.
         */
        distance_field,
    };

    /** @brief How particles bounce off the scene. */
    struct particle_collision
    {
        bool enabled{false};
        /** @brief The share of the velocity into the surface kept, reversed. */
        float bounce{0.3f};
        /** @brief The share of the velocity along the surface lost at a bounce. */
        float friction{0.1f};
        /** @brief The radius a particle collides at, times its size. */
        float radius_scale{1.0f};
        /** @brief What they collide with. */
        particle_collision_mode mode{particle_collision_mode::depth};

        bool operator==(const particle_collision&) const = default;
    };

    /** @brief The frame particles live in. */
    enum class particle_space : uint8_t
    {
        /** @brief Left where they spawned as the effect moves. */
        world,
        /** @brief Carried with the effect. */
        local,
    };

    /** @brief What a particle draws as. */
    enum class particle_render_mode : uint8_t
    {
        /** @brief A quad facing the camera. */
        billboard,
        /** @brief A quad stretched along the particle's screen velocity. */
        stretched,
        /** @brief A mesh asset. */
        mesh,
        /** @brief A strip through the emitter's particles in spawn order. */
        ribbon,
    };

    /** @brief How a particle's colour meets the scene behind it. */
    enum class particle_blend : uint8_t
    {
        /** @brief Adds its colour times its alpha. */
        additive,
        /** @brief Covers the scene by its alpha. */
        alpha,
        /** @brief Adds its colour and covers the scene by its alpha. */
        premultiplied,
    };

    /** @brief A grid of frames a particle's texture plays through. */
    struct particle_flipbook
    {
        uint32_t columns{1};
        uint32_t rows{1};
        /** @brief Frames a second; ignored with @ref over_life. */
        float fps{0.0f};
        /** @brief Plays every frame once over the particle's life. */
        bool over_life{false};
        /** @brief Starts each particle on a random frame. */
        bool random_start{false};

        bool operator==(const particle_flipbook&) const = default;
    };

    /** @brief How an emitter's particles are drawn. */
    struct particle_render_settings
    {
        particle_render_mode mode{particle_render_mode::billboard};
        /** @brief The quads' texture, as an asset path; empty for a soft dot. */
        std::string texture;
        /** @brief The mesh of @c particle_render_mode::mesh, as an asset path. */
        std::string mesh;
        particle_flipbook flipbook{};
        particle_blend blend{particle_blend::additive};
        /** @brief Shades the particles with the scene's lights. */
        bool lit{false};
        /** @brief The distance a particle fades out over in front of the scene. */
        float softness{0.2f};
        /** @brief Draws the particles back to front. */
        bool sort{false};
        /** @brief Seconds of screen velocity a stretched quad grows by. */
        float stretch{0.1f};

        bool operator==(const particle_render_settings&) const = default;
    };

    /** @brief The kind of value an effect parameter holds. */
    enum class particle_parameter_kind : uint8_t
    {
        number,
        vector,
        color,
    };

    /**
     * @brief A property of an emitter an effect parameter drives: a number
     *        parameter scales one of the number properties, a colour
     *        parameter multiplies the colour and a vector parameter places
     *        the attractors.
     *
     * The rate, the bursts, the lifetime, the speed and the size apply to
     * the particles spawned after a change; the colour and the forces to
     * every live particle.
     */
    enum class particle_property : uint8_t
    {
        rate,
        burst,
        lifetime,
        speed,
        size,
        gravity,
        drag,
        wind,
        noise,
        attractor,
        color,
        attractor_position,
    };

    /** @brief How many @ref particle_property values there are. */
    inline constexpr uint32_t particle_property_count = 12;

    /** @brief A value a game sets on a playing effect, with its default. */
    struct particle_parameter
    {
        std::string name;
        particle_parameter_kind kind{particle_parameter_kind::number};
        /** @brief The default: a number in x, a vector in xyz, a colour in xyzw. */
        core::math::vec4 value{0.0f};

        bool operator==(const particle_parameter&) const = default;
    };

    /** @brief A property of an emitter and the effect parameter, by index, that drives it. */
    struct particle_binding
    {
        particle_property property{particle_property::rate};
        uint32_t parameter{0};

        bool operator==(const particle_binding&) const = default;
    };

    /** @brief One stream of particles of an effect (see the file comment). */
    struct particle_emitter
    {
        std::string name;
        uint32_t max_particles{1000};
        float duration{1.0f};
        bool looping{true};
        float start_delay{0.0f};
        float rate{10.0f};
        std::vector<particle_burst> bursts;
        particle_emission_shape shape{};
        particle_range lifetime{1.0f, 1.0f};
        particle_range speed{1.0f, 1.0f};
        particle_range size{0.1f, 0.1f};
        particle_range rotation{0.0f, 0.0f};
        particle_range angular_velocity{0.0f, 0.0f};
        core::math::vec4 color_min{1.0f};
        core::math::vec4 color_max{1.0f};
        std::vector<particle_color_key> color_over_life;
        std::vector<particle_scalar_key> size_over_life;
        core::math::vec3 gravity{0.0f, 0.0f, 0.0f};
        float drag{0.0f};
        /** @brief How fast a particle takes on the velocity of the scene's wind, per second; 0 for not at all. */
        float wind{0.0f};
        particle_noise noise{};
        std::vector<particle_attractor> attractors;
        particle_collision collision{};
        particle_space space{particle_space::world};
        particle_render_settings render{};
        std::vector<particle_binding> bindings;
        uint32_t seed{0};

        bool operator==(const particle_emitter&) const = default;
    };

    /** @brief A particle effect: its parameters and its emitters. */
    struct particle_effect
    {
        std::vector<particle_parameter> parameters;
        std::vector<particle_emitter> emitters;

        bool operator==(const particle_effect&) const = default;
    };

    /** @brief The name a file gives @p property (@c "attractor_position", ...). */
    ALPHA_API std::string_view particle_property_name(particle_property property) noexcept;

    /** @brief The property a file names @p name, or @c std::nullopt for none. */
    ALPHA_API std::optional<particle_property> particle_property_from_name(std::string_view name) noexcept;

    /** @brief The kind of parameter that drives @p property. */
    ALPHA_API particle_parameter_kind particle_property_kind(particle_property property) noexcept;

    /** @brief The index of the parameter of @p effect named @p name, or @c std::nullopt for none. */
    ALPHA_API std::optional<uint32_t> find_particle_parameter(const particle_effect& effect,
                                                              std::string_view name) noexcept;

    /**
     * @brief The value of @p curve at @p time (clamped to 0 to 1), linear
     *        between its keys and held past its ends; white for an empty one.
     */
    ALPHA_API core::math::vec4 sample_particle_curve(std::span<const particle_color_key> curve, float time) noexcept;

    /** @copydoc sample_particle_curve(std::span<const particle_color_key>, float) */
    ALPHA_API float sample_particle_curve(std::span<const particle_scalar_key> curve, float time) noexcept;

    /**
     * @brief The effect the text of a particle effect file describes (see
     *        the file comment), or @c std::nullopt, with the reason in
     *        @p error when it is given, for text that is not one.
     * @param label Names the file in the warnings about unknown keys.
     */
    ALPHA_API std::optional<particle_effect>
    parse_particle_effect(std::string_view text, std::string_view label = {}, std::string* error = nullptr);
} // namespace assets
