// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// Runs a web game (the <game>.html alpha_add_game() writes in a web build,
// cmake/web.cmake, or the folder of its package, cmake/package_web.cmake) in
// headless Chromium and exits with the game's exit code.
//
//   node scripts/run_web_game.mjs <game.html> [--isolated] [--timeout <seconds>] [--input <steps.json>] [-- <game options>...]
//   node scripts/run_web_game.mjs <package folder> [--no-isolation] [--timeout <seconds>] [--input <steps.json>] [-- ...]
//
// A package folder is served by scripts/serve_web.py (python3, or the PYTHON
// environment variable), with the headers its _headers file names, without
// the cross-origin-isolation ones when --no-isolation is given, and its
// index.html is opened.
// It serves the page's directory over HTTP on a free local port, with the
// cross-origin-isolation headers (COOP and COEP) when --isolated is given,
// opens <game>.html with the game's options as its URL query
// (cmake/web/arguments.js turns them back into the command line),
// prints the page's console, and waits for the engine to stop: the page's
// shell sets window.alpha_exit_code. A page that does not stop within the
// timeout (600 s by default) fails the run. Chromium runs with WebGPU on
// its SwiftShader adapter, the software one a machine without a GPU has.
// It compiles the shaders on one thread as the first frames draw, which
// takes the native consumer game a minute and a half or more.
//
// With --input <steps.json> it drives the game instead (tests/consumer/web_input/input.json): once the page logs
// the file's "ready" line it runs each step, then waits until every line of "expect" has been logged and the run
// passes, or fails it at the timeout naming the lines missing; the game is not waited for to stop. A step is one of
//   { "click": [x, y] }          a left click at the page point
//   { "key": "KeyA" }            a key pressed and released (Playwright's key names)
//   { "tap": [x, y] }            a touch (the page is made with touch support)
//   { "exit_pointer_lock": true } the pointer lock let go, as Escape does
//   { "visibility": "hidden" }   the tab hidden ("visible": shown again), as switching tabs does
//   { "wait": milliseconds }
//   { "wait_for": "text" }       until a line containing the text has been logged
//   { "reload": true }           the page loaded again, in the same browser profile (its IndexedDB kept), and its
//                                "ready" line waited for; only lines logged after the last reload count for "expect"
//
// Either way an [ERR] or [FTL] line in the page's console fails the run, and so does a --expect-log <text> (which
// may be given several times) that no line contains.
//
// It needs Playwright (require('playwright') or `npm install playwright`) and
// a Chromium it can launch: PLAYWRIGHT_CHROMIUM_EXECUTABLE names one, else
// Playwright's own.
//
// Stability: unstable. The command line and the output may change in a
// minor release of the engine.

import { spawn } from 'node:child_process';
import { createServer } from 'node:http';
import { fileURLToPath } from 'node:url';
import { readFile, stat } from 'node:fs/promises';
import { basename, dirname, extname, join, normalize, resolve, sep } from 'node:path';
import { createRequire } from 'node:module';

const require = createRequire(import.meta.url);

function usage(message)
{
    console.error(`run_web_game: ${message}`);
    console.error(
        'usage: node run_web_game.mjs <game.html | package folder> [--isolated | --no-isolation] [--timeout <seconds>] ' +
        '[--input <steps.json>] [--expect-log <text>]... [-- <game options>...]');
    process.exit(2);
}

const argv = process.argv.slice(2);
let page_file = null;
let isolated = false;
let timeout_seconds = 600;
let game_options = [];
let input_file = null;
let no_isolation = false;
const expected_logs = [];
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
    else if (argument === '--no-isolation')
    {
        no_isolation = true;
    }
    else if (argument === '--expect-log')
    {
        expected_logs.push(argv[++i]);
    }
    else if (argument === '--timeout')
    {
        timeout_seconds = Number(argv[++i]);
    }
    else if (argument === '--input')
    {
        input_file = argv[++i];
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
const input = input_file === null ? null : JSON.parse(await readFile(input_file, 'utf8'));
if (input !== null && (typeof input.ready !== 'string' || !Array.isArray(input.steps) || !Array.isArray(input.expect)))
{
    usage(`${input_file} needs "ready", "steps" and "expect"`);
}

const package_folder = (await stat(page_file).catch(() => null))?.isDirectory() ?? false;
const root = package_folder ? resolve(page_file) : resolve(dirname(page_file));
const page_name = package_folder ? 'index.html' : basename(page_file);
const content_types = {
    '.html': 'text/html',
    '.js': 'text/javascript',
    '.mjs': 'text/javascript',
    '.wasm': 'application/wasm',
    '.data': 'application/octet-stream',
    '.json': 'application/json',
};

// A package folder, served by serve_web.py with its own headers; the port is the first line it prints.
async function serve_package()
{
    const script = join(dirname(fileURLToPath(import.meta.url)), 'serve_web.py');
    const options = [script, root, '--port', '0'];
    if (no_isolation)
    {
        options.push('--no-isolation');
    }
    const child = spawn(process.env.PYTHON ?? 'python3', options, { stdio: ['ignore', 'pipe', 'inherit'] });
    const serving = await new Promise((done, failed) =>
    {
        let text = '';
        child.stdout.on('data', (chunk) =>
        {
            text += chunk;
            const match = /serving http:\/\/[^:]+:(\d+)\//.exec(text);
            if (match)
            {
                done(Number(match[1]));
            }
        });
        child.on('exit', (code) => failed(new Error(`serve_web.py exited with ${code}`)));
    });
    return { port: serving, close: () => child.kill() };
}

// The page's directory, over HTTP; nothing outside it.
const server = package_folder ? null : createServer(async (request, response) =>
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
let port;
let stop_serving;
if (package_folder)
{
    ({ port, close: stop_serving } = await serve_package());
}
else
{
    await new Promise((ready) => server.listen(0, '127.0.0.1', ready));
    port = server.address().port;
    stop_serving = () => server.close();
}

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

// Resolves once some logged line contains each of @p lines, or rejects at the deadline naming those missing.
function wait_for_lines(logged, lines, deadline, set_wake)
{
    const missing = () => lines.filter((line) => !logged.some((text) => text.includes(line)));
    return new Promise((done, failed) =>
    {
        const check = () =>
        {
            const left = missing();
            if (left.length === 0)
            {
                clearTimeout(timer);
                set_wake(() => {});
                done();
            }
        };
        const timer = setTimeout(() =>
        {
            set_wake(() => {});
            failed(new Error(`never logged: ${missing().join(', ')}`));
        }, Math.max(0, deadline - Date.now()));
        set_wake(check);
        check();
    });
}

// Runs the steps of --input once the game is ready, then checks the log; returns the run's exit code.
async function drive(page, logged, set_wake)
{
    const deadline = Date.now() + timeout_seconds * 1000;
    await wait_for_lines(logged, [input.ready], deadline, set_wake);
    for (const step of input.steps)
    {
        console.log(`run_web_game: step ${JSON.stringify(step)}`);
        if (step.click)
        {
            await page.mouse.click(step.click[0], step.click[1]);
        }
        else if (step.key)
        {
            await page.keyboard.press(step.key);
        }
        else if (step.tap)
        {
            await page.touchscreen.tap(step.tap[0], step.tap[1]);
        }
        else if (step.exit_pointer_lock)
        {
            await page.evaluate(() => document.exitPointerLock());
        }
        else if (step.visibility)
        {
            // A headless page is never hidden: the document reads as the step says and hears the change.
            await page.evaluate((state) =>
            {
                Object.defineProperty(document, 'visibilityState', { configurable: true, get: () => state });
                Object.defineProperty(document, 'hidden', { configurable: true, get: () => state === 'hidden' });
                document.dispatchEvent(new Event('visibilitychange'));
            }, step.visibility);
        }
        else if (step.wait !== undefined)
        {
            await page.waitForTimeout(step.wait);
        }
        else if (step.wait_for !== undefined)
        {
            await wait_for_lines(logged, [step.wait_for], deadline, set_wake);
        }
        else if (step.reload)
        {
            logged.length = 0;
            await page.reload();
            await wait_for_lines(logged, [input.ready], deadline, set_wake);
        }
        else
        {
            throw new Error(`unknown step ${JSON.stringify(step)}`);
        }
    }
    await wait_for_lines(logged, input.expect, deadline, set_wake);
    console.log(`run_web_game: every expected line was logged (${input.expect.length})`);
    return 0;
}

const { chromium } = require('playwright');
// Skia Graphite draws the browser's own surfaces with WebGPU, on SwiftShader here. With it off the games run faster,
// and a fault in it cannot cost the page its device.
const launch_options = {
    args: ['--enable-unsafe-swiftshader', '--enable-unsafe-webgpu', '--use-webgpu-adapter=swiftshader',
           '--disable-skia-graphite'],
};
// On Linux Chromium gives a page no WebGPU adapter, SwiftShader's included, unless it draws with Vulkan itself: the
// feature turns that on, and the switch takes SwiftShader's Vulkan, as the machine may have no driver. The headless
// shell, which Playwright starts, asks for its OpenGL on SwiftShader too: it turns the GPU off without one.
if (process.platform === 'linux')
{
    launch_options.args.push(
        '--enable-features=Vulkan', '--use-vulkan=swiftshader', '--use-gl=angle', '--use-angle=swiftshader');
}
if (process.env.PLAYWRIGHT_CHROMIUM_EXECUTABLE)
{
    launch_options.executablePath = process.env.PLAYWRIGHT_CHROMIUM_EXECUTABLE;
}
const browser = await chromium.launch(launch_options);
let code = 1;
try
{
    const context = await browser.newContext({ hasTouch: input !== null });
    const page = await context.newPage();
    const logged = [];
    const log_errors = [];
    let on_logged = () => {};
    page.on('console', (message) =>
    {
        const text = message.text();
        console.log(text);
        logged.push(text);
        if (/\[(ERR|FTL)\]/.test(text))
        {
            log_errors.push(text);
        }
        on_logged();
    });
    page.on('pageerror', (error) => console.log(`page error: ${error.message}`));
    console.log(`run_web_game: ${url}`);
    await page.goto(url);
    console.log(`run_web_game: the page is ${await page.evaluate(() => window.crossOriginIsolated) ? '' : 'not '}` +
                'cross-origin isolated');
    if (input === null)
    {
        await page.waitForFunction(() => window.alpha_exit_code !== undefined, null, {
            timeout: timeout_seconds * 1000,
            polling: 250,
        });
        code = await page.evaluate(() => window.alpha_exit_code);
        console.log(`run_web_game: the game exited with ${code}`);
    }
    else
    {
        code = await drive(page, logged, (wake) => { on_logged = wake; });
    }
    const unlogged = expected_logs.filter((line) => !logged.some((text) => text.includes(line)));
    if (code === 0 && unlogged.length > 0)
    {
        console.log(`run_web_game: never logged: ${unlogged.join(', ')}`);
        code = 1;
    }
    if (code === 0 && log_errors.length > 0)
    {
        console.log(`run_web_game: the page logged ${log_errors.length} error line(s), the first: ${log_errors[0]}`);
        code = 1;
    }
}
catch (error)
{
    console.log(`run_web_game: ${error.message}`);
    code = 1;
}
finally
{
    await browser.close();
    stop_serving();
}
process.exit(code === 0 ? 0 : 1);
