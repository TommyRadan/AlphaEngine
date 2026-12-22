// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// The content a web game reads at once, fetched before main runs. The game's
// content is one archive the page serves beside itself, content.apak (core/
// vfs/archive.hpp), which the engine reads by range over HTTP (platform/
// web_content.hpp). The browser's main thread cannot wait for a read, so the
// page fetches what the engine reads there before it can fetch ahead:
//   - project.json, served beside the page, for its content root and its
//     startup scene;
//   - the archive's header and table, and its size;
//   - the asset manifest, and the startup scene, named by path or GUID;
//   - every entry the startup scene's text names, by the manifest's paths and
//     GUIDs, as the cooked file that stands in for each;
//   - every entry of at most 256 KiB (scripts, documents, tables, fonts),
//     neighbours fetched together.
// It holds main back with a run dependency until they are in, shows its
// progress (Module.setStatus), and hands them over as Module.alphaContent,
// which the engine's source takes as it is made. A page without an archive
// (a game whose content is preloaded) fetches nothing. Emscripten runs this
// before main (alpha_add_game()'s --pre-js, cmake/web.cmake).
(function ()
{
    // The page fetches; the workers of a threaded build and its AudioWorklet, which has no TextDecoder, run this too.
    if ((typeof ENVIRONMENT_IS_PTHREAD !== 'undefined' && ENVIRONMENT_IS_PTHREAD) ||
        typeof AudioWorkletGlobalScope !== 'undefined')
    {
        return;
    }
    const small_entry = 256 * 1024;
    // Neighbouring entries are fetched as one range while the gap between
    // them stays under this, up to a range of the size after it.
    const joined_gap = 64 * 1024;
    const joined_size = 4 * 1024 * 1024;
    const parallel = 6;
    const decoder = new TextDecoder();

    function status(text)
    {
        if (typeof Module['setStatus'] === 'function')
        {
            Module['setStatus'](text);
        }
    }

    async function fetch_range(url, offset, size)
    {
        const response = await fetch(url, { headers: { Range: 'bytes=' + offset + '-' + (offset + size - 1) } });
        if (response.status !== 206 && response.status !== 200)
        {
            throw new Error(url + ': HTTP ' + response.status + ' for bytes ' + offset + '-' + (offset + size));
        }
        let bytes = new Uint8Array(await response.arrayBuffer());
        if (response.status === 200)
        {
            bytes = bytes.subarray(offset, offset + size);
        }
        if (bytes.length !== size)
        {
            throw new Error(url + ': ' + bytes.length + ' bytes for a range of ' + size);
        }
        const range = response.headers.get('Content-Range');
        const total = range ? Number(range.split('/')[1]) : (response.status === 200 ? bytes.byteLength : NaN);
        return { bytes: bytes, total: total };
    }

    function u32(bytes, at)
    {
        return (bytes[at] | (bytes[at + 1] << 8) | (bytes[at + 2] << 16) | (bytes[at + 3] << 24)) >>> 0;
    }

    function u64(bytes, at)
    {
        return u32(bytes, at) + u32(bytes, at + 4) * 4294967296;
    }

    // The archive's entries, by path, from its header and table (core/vfs/archive.hpp's layout).
    function read_table(header, table)
    {
        if (decoder.decode(header.subarray(0, 4)) !== 'APAK')
        {
            throw new Error('content.apak is not an archive');
        }
        const count = u32(header, 8);
        const entries = new Map();
        let cursor = 0;
        for (let index = 0; index < count; ++index)
        {
            const length = u32(table, cursor);
            const path = decoder.decode(table.subarray(cursor + 4, cursor + 4 + length));
            entries.set(path, { offset: u64(table, cursor + 4 + length), size: u64(table, cursor + 12 + length) });
            cursor += 20 + length;
        }
        return entries;
    }

    async function preload()
    {
        const project = await fetch('project.json');
        if (!project.ok)
        {
            return;
        }
        const settings = await project.json();
        const root = typeof settings.content_root === 'string' ? settings.content_root : '';
        if (!root.endsWith('.apak'))
        {
            return;
        }
        const url = root.replace(/^\/+/, '');
        status('Fetching ' + url + '...');
        const header = await fetch_range(url, 0, 40);
        const table_offset = u64(header.bytes, 16);
        const table_size = u64(header.bytes, 24);
        const ranges = [{ offset: 0, bytes: header.bytes }];
        let table_bytes = new Uint8Array(0);
        if (table_size > 0)
        {
            // The table runs to the end of the file, with the removed paths after it.
            const tail = await fetch_range(url, table_offset, header.total - table_offset);
            ranges.push({ offset: table_offset, bytes: tail.bytes });
            table_bytes = tail.bytes.subarray(0, table_size);
        }
        const entries = read_table(header.bytes, table_bytes);

        const wanted = new Map();
        const want = function (path)
        {
            const entry = entries.get(path);
            if (entry && entry.size > 0)
            {
                wanted.set(path, entry);
            }
        };
        const read_entry = async function (path)
        {
            const entry = entries.get(path);
            if (!entry)
            {
                return null;
            }
            const read = await fetch_range(url, entry.offset, entry.size);
            ranges.push({ offset: entry.offset, bytes: read.bytes });
            return decoder.decode(read.bytes);
        };

        const manifest_text = await read_entry('asset_manifest.json');
        const records = manifest_text ? (JSON.parse(manifest_text).assets || []) : [];
        let scene = typeof settings.startup_scene === 'string' ? settings.startup_scene : '';
        for (const record of records)
        {
            if (record.guid === scene)
            {
                scene = record.path;
            }
        }
        for (const record of records)
        {
            if (record.path === scene && record.cooked)
            {
                scene = record.cooked;
            }
        }
        const scene_text = scene ? await read_entry(scene) : null;
        if (scene_text)
        {
            for (const record of records)
            {
                if (scene_text.includes(record.path) || (record.guid && scene_text.includes(record.guid)))
                {
                    want(record.cooked || record.path);
                }
            }
        }
        for (const [path, entry] of entries)
        {
            if (entry.size <= small_entry)
            {
                want(path);
            }
        }

        // The entries wanted, in the archive's order, joined into ranges.
        const sorted = Array.from(wanted.values()).sort((a, b) => a.offset - b.offset);
        const groups = [];
        for (const entry of sorted)
        {
            const last = groups[groups.length - 1];
            if (last && entry.offset - last.end <= joined_gap && entry.offset + entry.size - last.offset <= joined_size)
            {
                last.end = Math.max(last.end, entry.offset + entry.size);
            }
            else
            {
                groups.push({ offset: entry.offset, end: entry.offset + entry.size });
            }
        }
        let done = 0;
        let next = 0;
        const worker = async function ()
        {
            while (next < groups.length)
            {
                const group = groups[next++];
                const read = await fetch_range(url, group.offset, group.end - group.offset);
                ranges.push({ offset: group.offset, bytes: read.bytes });
                status('Fetching ' + url + ': ' + (++done) + ' of ' + groups.length);
            }
        };
        await Promise.all(Array.from({ length: Math.min(parallel, groups.length) }, worker));
        Module['alphaContent'] = { url: url, size: header.total, ranges: ranges };
        status('');
    }

    Module['preRun'] = [].concat(Module['preRun'] || [], [function ()
    {
        addRunDependency('alpha_content');
        preload()
            .catch(function (error)
            {
                // The engine reports what it then cannot read.
                console.error('content: ' + error);
                status('Could not fetch the content: ' + error);
            })
            .finally(function ()
            {
                removeRunDependency('alpha_content');
            });
    }]);
})();
