#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Serves a web game's package folder over HTTP, for trying it locally and
for the headless runs of scripts/run_web_game.mjs.

  serve_web.py <folder> [--port <port>] [--bind <address>] [--no-isolation]

The folder is what alpha_package_game() stages for the web
(cmake/package_web.cmake): the page, its script, module and data, the
project and the content archive, content.apak, and a _headers file naming
the headers to send, in the _headers format of Netlify and Cloudflare Pages
(a path pattern, then its headers indented under it). Every response
carries the headers of each pattern its path matches; with --no-isolation
the cross-origin-isolation headers are left out, so a threaded build's page
is not isolated and a single-threaded one runs as a host without them
serves it. A request with a Range header gets the bytes it names (206), as
the engine reads content.apak (platform/web_content.hpp); Python's own
http.server sends the whole file instead.

It serves on 127.0.0.1 by default and on a free port with --port 0, and
prints the address it serves on as its first line:
"serving http://<address>:<port>/".

The engine's source tree has it in scripts/, and an installed package in
lib/cmake/AlphaEngine/scripts/; a game's build names the directory in
ALPHAENGINE_SCRIPTS_DIR.

Stability: unstable. The command line and the output may change in a
minor release of the engine.
"""

import argparse
import fnmatch
import http.server
import os
import posixpath
import re
import sys
import urllib.parse

CONTENT_TYPES = {
    ".html": "text/html; charset=utf-8",
    ".js": "text/javascript",
    ".mjs": "text/javascript",
    ".wasm": "application/wasm",
    ".json": "application/json",
    ".data": "application/octet-stream",
    ".apak": "application/octet-stream",
}

ISOLATION_HEADERS = ("cross-origin-opener-policy", "cross-origin-embedder-policy")


def read_headers_file(path):
    """The rules of a _headers file: a list of (path pattern, [(name, value)])."""
    rules = []
    if not os.path.isfile(path):
        return rules
    with open(path, encoding="utf-8") as stream:
        for line in stream:
            text = line.rstrip("\n")
            if not text.strip() or text.lstrip().startswith("#"):
                continue
            if not text[0].isspace():
                rules.append((text.strip(), []))
            elif rules and ":" in text:
                name, value = text.strip().split(":", 1)
                rules[-1][1].append((name.strip(), value.strip()))
    return rules


def headers_for(rules, url_path, isolation):
    """The headers every rule whose pattern matches url_path names, in the file's order."""
    headers = []
    for pattern, rule_headers in rules:
        if fnmatch.fnmatchcase(url_path, pattern):
            for name, value in rule_headers:
                if not isolation and name.lower() in ISOLATION_HEADERS:
                    continue
                headers.append((name, value))
    return headers


def parse_range(header, size):
    """The (first, last) bytes a single-range Range header names in a file of size bytes, or None when it names
    none of them. Raises ValueError for a header that is no single byte range."""
    match = re.fullmatch(r"bytes=(\d*)-(\d*)", header.strip())
    if not match or (match.group(1) == "" and match.group(2) == ""):
        raise ValueError(header)
    if match.group(1) == "":
        # A suffix: the last N bytes.
        length = int(match.group(2))
        if length == 0 or size == 0:
            return None
        return max(0, size - length), size - 1
    first = int(match.group(1))
    last = size - 1 if match.group(2) == "" else min(int(match.group(2)), size - 1)
    if first >= size or first > last:
        return None
    return first, last


def make_handler(root, isolation):
    rules = read_headers_file(os.path.join(root, "_headers"))

    class handler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, format, *args):  # noqa: A002 - BaseHTTPRequestHandler's own signature
            pass

        def resolve(self):
            url_path = urllib.parse.unquote(urllib.parse.urlsplit(self.path).path)
            normal = posixpath.normpath(url_path)
            if url_path.endswith("/"):
                normal = posixpath.join(normal, "index.html")
            relative = normal.lstrip("/")
            file = os.path.realpath(os.path.join(root, relative))
            if file != root and not file.startswith(root + os.sep):
                return url_path, None
            return url_path, file

        def send_file(self, head_only):
            url_path, file = self.resolve()
            if file is None or not os.path.isfile(file):
                self.send_error(404)
                return
            size = os.path.getsize(file)
            headers = headers_for(rules, url_path, isolation)
            extension = os.path.splitext(file)[1]
            if not any(name.lower() == "content-type" for name, _ in headers):
                headers.append(("Content-Type", CONTENT_TYPES.get(extension, "application/octet-stream")))
            if not any(name.lower() == "accept-ranges" for name, _ in headers):
                headers.append(("Accept-Ranges", "bytes"))
            first, last, status = 0, size - 1, 200
            requested = self.headers.get("Range")
            if requested is not None:
                try:
                    span = parse_range(requested, size)
                except ValueError:
                    # No single byte range (several, or another unit): the whole file, as a server that ignores it.
                    requested = None
            if requested is not None:
                if span is None:
                    self.send_response(416)
                    self.send_header("Content-Range", f"bytes */{size}")
                    self.send_header("Content-Length", "0")
                    for name, value in headers:
                        self.send_header(name, value)
                    self.end_headers()
                    return
                first, last = span
                status = 206
            length = last - first + 1 if size > 0 else 0
            self.send_response(status)
            for name, value in headers:
                self.send_header(name, value)
            if status == 206:
                self.send_header("Content-Range", f"bytes {first}-{last}/{size}")
            self.send_header("Content-Length", str(length))
            self.end_headers()
            if head_only or length == 0:
                return
            with open(file, "rb") as stream:
                stream.seek(first)
                left = length
                while left > 0:
                    block = stream.read(min(left, 1 << 20))
                    if not block:
                        break
                    self.wfile.write(block)
                    left -= len(block)

        def do_GET(self):  # noqa: N802 - BaseHTTPRequestHandler's own name
            self.send_file(False)

        def do_HEAD(self):  # noqa: N802 - BaseHTTPRequestHandler's own name
            self.send_file(True)

    return handler


def main():
    parser = argparse.ArgumentParser(description="Serves a web game's package folder with its headers and ranges.")
    parser.add_argument("folder", help="the package folder (holds index.html and _headers)")
    parser.add_argument("--port", type=int, default=8000, help="the port, 0 for a free one (default 8000)")
    parser.add_argument("--bind", default="127.0.0.1", help="the address to serve on (default 127.0.0.1)")
    parser.add_argument("--no-isolation", action="store_true",
                        help="leave out the cross-origin-isolation headers the _headers file names")
    options = parser.parse_args()
    root = os.path.realpath(options.folder)
    if not os.path.isdir(root):
        parser.error(f"{options.folder} is no directory")
    server = http.server.ThreadingHTTPServer((options.bind, options.port),
                                             make_handler(root, not options.no_isolation))
    host, port = server.server_address[:2]
    print(f"serving http://{host}:{port}/", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
