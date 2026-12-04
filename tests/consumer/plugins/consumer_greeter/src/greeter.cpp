// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file greeter.cpp
 * @brief The consumer greeter plugin's code (see ../CMakeLists.txt): its settings section, consumer_greeter, and its
 *        game module, consumer_greeter, which loads the plugin's scene from its content and logs the section's
 *        message, both offered by the plugin's registration function, which the games that name the plugin call.
 */

#include <alpha/alpha.hpp>

#include <string>

namespace
{
    /** @brief The plugin's settings section: what the greeter says, and how many times. */
    struct greeter_settings
    {
        std::string message{"hello from the plugin"};
        unsigned int repeat{1};
    };

    greeter_settings g_settings;
} // namespace

GAME_MODULE(consumer_greeter)
{
    // The plugin's content, read under the prefix of its name: mounted from the plugin's directory in a build,
    // cooked into the game's content in a package.
    runtime::scene* greeting =
        runtime::load_scene_reference(*services.scenes, "consumer_greeter:/scenes/greeting.scene.json", true);
    if (greeting == nullptr || greeting->find(core::string_id{"greeting"}) == nullptr)
    {
        LOG_ERR("Consumer greeter: the plugin's scene consumer_greeter:/scenes/greeting.scene.json did not load");
        return;
    }
    for (unsigned int count = 0; count < g_settings.repeat; ++count)
    {
        LOG_INF("Consumer greeter: %s", g_settings.message.c_str());
    }
}

namespace consumer_greeter
{
    /** @brief The plugin's registration function (alpha_add_plugin(... REGISTER)): its module and settings section. */
    void register_plugin(alpha::application& application)
    {
        register_consumer_greeter_module(application.modules());
        alpha::settings_section& section = application.add_settings("consumer_greeter");
        section.add_text("message", g_settings.message)
            .with_env("ALPHAENGINE_CONSUMER_GREETER_MESSAGE")
            .with_cli("--consumer-greeter-message")
            .with_help("what the consumer greeter plugin says");
        section.add_count("repeat", g_settings.repeat, 1, 10);
    }
} // namespace consumer_greeter
