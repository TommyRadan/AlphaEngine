// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The preference directory of a web game (platform::pref_path, SDL's
// /libsdl/<organization>/<application>), which holds the save games, the
// settings and the input bindings, kept in the browser's IndexedDB through
// Emscripten's IDBFS, since the page's file system is in memory and gone when
// it reloads. Before main runs the page mounts IDBFS at /libsdl and reads what
// IndexedDB holds into it (a run dependency holds main back until it has);
// then it writes the directory back every second, when the page is hidden or
// left (pagehide), and when the engine asks (platform::sync_preferences, after
// a save game is written and as the engine quits). A sync asked for while one
// runs follows it. Emscripten runs this before main (alpha_add_game()'s
// --pre-js, cmake/web.cmake).
(function ()
{
    // The main thread keeps the preferences; a worker of a threaded build
    // reaches the same file system through it, and its AudioWorklet needs none.
    if ((typeof ENVIRONMENT_IS_PTHREAD !== 'undefined' && ENVIRONMENT_IS_PTHREAD) ||
        typeof AudioWorkletGlobalScope !== 'undefined')
    {
        return;
    }
    const root = '/libsdl';
    let syncing = false;
    let again = false;
    let mounted = false;

    function sync()
    {
        if (!mounted)
        {
            return;
        }
        if (syncing)
        {
            again = true;
            return;
        }
        syncing = true;
        FS.syncfs(false, function (error)
        {
            syncing = false;
            if (error)
            {
                console.error('preferences: could not write to IndexedDB: ' + error);
            }
            if (again)
            {
                again = false;
                sync();
            }
        });
    }

    Module['alphaSyncPreferences'] = sync;
    Module['preRun'] = [].concat(Module['preRun'] || [], [function ()
    {
        FS.mkdirTree(root);
        FS.mount(IDBFS, {}, root);
        addRunDependency('alpha_preferences');
        FS.syncfs(true, function (error)
        {
            if (error)
            {
                console.error('preferences: could not read IndexedDB: ' + error);
            }
            mounted = true;
            removeRunDependency('alpha_preferences');
        });
        setInterval(sync, 1000);
        addEventListener('pagehide', sync);
        addEventListener('visibilitychange', function ()
        {
            if (document.visibilityState === 'hidden')
            {
                sync();
            }
        });
    }]);
})();
