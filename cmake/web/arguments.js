// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The command line of a web game, from its page's URL query: each parameter
// is an option and, when it has one, its value, in order, so
// <game>.html?--frames=60&--backend=null&--fail-on-error runs the game with
// `--frames 60 --backend null --fail-on-error`. Emscripten runs this before
// main (alpha_add_game()'s --pre-js, cmake/web.cmake).
Module['arguments'] = Module['arguments'] || [];
if (typeof location !== 'undefined' && location.search)
{
    for (const [option, value] of new URLSearchParams(location.search))
    {
        Module['arguments'].push(option);
        if (value !== '')
        {
            Module['arguments'].push(value);
        }
    }
}
