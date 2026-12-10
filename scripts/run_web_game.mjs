// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Runs a web game (the <game>.html alpha_add_game() writes in a web build,
// cmake/web.cmake) in headless Chromium and exits with the game's exit code.
//
//   node scripts/run_web_game.mjs <game.html> [--isolated] [--timeout <seconds>] [-- <game options>...]
//
// It serves the page's directory over HTTP on a free local port, with the
// cross-origin-isolation headers (COOP and COEP) when --isolated is given,
// opens <game>.html with the game's options as its URL query
// (cmake/web/arguments.js turns them back into the command line),
// prints the page's console, and waits for the engine to stop: the page's
// shell sets window.alpha_exit_code. A page that does not stop within the
// timeout (120 s by default) fails the run. Chromium runs with WebGPU on
// its SwiftShader adapter, the software one a machine without a GPU has.
//
// It needs Playwright (require('playwright') or `npm install playwright`) and
// a Chromium it can launch: PLAYWRIGHT_CHROMIUM_EXECUTABLE names one, else
// Playwright's own.

import { createServer } from 'node:http';
import { readFile, stat } from 'node:fs/promises';
import { basename, dirname, extname, join, normalize, resolve, sep } from 'node:path';
import { createRequire } from 'node:module';

const require = createRequire(import.meta.url);

function usage(message)
{
    console.error(`run_web_game: ${message}`);
    console.error('usage: node run_web_game.mjs <game.html> [--isolated] [--timeout <seconds>] [-- <game options>...]');
    process.exit(2);
}

const argv = process.argv.slice(2);
let page_file = null;
let isolated = false;
let timeout_seconds = 120;
let game_options = [];
for (let i = 0; i < argv.length; ++i)
{
    const argument = argv[i];
    if (argument === '--')
    {
        game_options = argv.slice(i + 1);
        break;
    }
    if (argument === '--isolated')
    {
        isolated = true;
    }
    else if (argument === '--timeout')
    {
        timeout_seconds = Number(argv[++i]);
    }
    else if (page_file === null)
    {
        page_file = argument;
    }
    else
    {
        usage(`unexpected argument '${argument}'`);
    }
}
if (page_file === null)
{
    usage('no page given');
}

const root = resolve(dirname(page_file));
const page_name = basename(page_file);
const content_types = {
    '.html': 'text/html',
    '.js': 'text/javascript',
    '.mjs': 'text/javascript',
    '.wasm': 'application/wasm',
    '.data': 'application/octet-stream',
    '.json': 'application/json',
};

// The page's directory, over HTTP; nothing outside it.
const server = createServer(async (request, response) =>
{
    const path = decodeURIComponent(new URL(request.url, 'http://localhost').pathname);
    const file = normalize(join(root, path));
    if (file !== root && !file.startsWith(root + sep))
    {
        response.writeHead(403).end();
        return;
    }
    try
    {
        if (!(await stat(file)).isFile())
        {
            throw new Error('not a file');
        }
        const headers = { 'Content-Type': content_types[extname(file)] ?? 'application/octet-stream' };
        if (isolated)
        {
            headers['Cross-Origin-Opener-Policy'] = 'same-origin';
            headers['Cross-Origin-Embedder-Policy'] = 'require-corp';
        }
        // A Range request, as the engine reads the content archive (platform/web_content.hpp), is answered
        // with the bytes it names.
        const bytes = await readFile(file);
        headers['Accept-Ranges'] = 'bytes';
        const range = /^bytes=(\d+)-(\d*)$/.exec(request.headers.range ?? '');
        if (range)
        {
            const first = Number(range[1]);
            const last = range[2] === '' ? bytes.length - 1 : Math.min(Number(range[2]), bytes.length - 1);
            if (first > last || first >= bytes.length)
            {
                response.writeHead(416, { 'Content-Range': `bytes */${bytes.length}` }).end();
                return;
            }
            headers['Content-Range'] = `bytes ${first}-${last}/${bytes.length}`;
            response.writeHead(206, headers).end(bytes.subarray(first, last + 1));
            return;
        }
        response.writeHead(200, headers).end(bytes);
    }
    catch
    {
        response.writeHead(404).end();
    }
});
await new Promise((ready) => server.listen(0, '127.0.0.1', ready));
const port = server.address().port;

// --name value pairs and --flag alone, as the page's URL query.
const query = new URLSearchParams();
for (let i = 0; i < game_options.length; ++i)
{
    const option = game_options[i];
    const next = game_options[i + 1];
    if (next !== undefined && !next.startsWith('--'))
    {
        query.append(option, next);
        ++i;
    }
    else
    {
        query.append(option, '');
    }
}
const url = `http://127.0.0.1:${port}/${page_name}${query.size > 0 ? '?' + query.toString() : ''}`;

const { chromium } = require('playwright');
const launch_options = {
    args: ['--enable-unsafe-swiftshader', '--enable-unsafe-webgpu', '--use-webgpu-adapter=swiftshader'],
};
if (process.env.PLAYWRIGHT_CHROMIUM_EXECUTABLE)
{
    launch_options.executablePath = process.env.PLAYWRIGHT_CHROMIUM_EXECUTABLE;
}
const browser = await chromium.launch(launch_options);
let code = 1;
try
{
    const page = await browser.newPage();
    page.on('console', (message) => console.log(message.text()));
    page.on('pageerror', (error) => console.log(`page error: ${error.message}`));
    console.log(`run_web_game: ${url}${isolated ? ' (cross-origin isolated)' : ''}`);
    await page.goto(url);
    await page.waitForFunction(() => window.alpha_exit_code !== undefined, null, {
        timeout: timeout_seconds * 1000,
        polling: 250,
    });
    code = await page.evaluate(() => window.alpha_exit_code);
    console.log(`run_web_game: the game exited with ${code}`);
}
catch (error)
{
    console.log(`run_web_game: ${error.message}`);
    code = 1;
}
finally
{
    await browser.close();
    server.close();
}
process.exit(code === 0 ? 0 : 1);
