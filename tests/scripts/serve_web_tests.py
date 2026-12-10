#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""The web package server, scripts/serve_web.py: its headers, ranges and
folder boundary, against a package folder laid out as
cmake/package_web.cmake leaves it, over a real socket.

  python3 tests/scripts/serve_web_tests.py

Needs nothing but Python 3.
"""

import http.client
import importlib.util
import os
import tempfile
import threading
import unittest
from http.server import ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(HERE, "..", "..", "scripts", "serve_web.py")

spec = importlib.util.spec_from_file_location("serve_web", SCRIPT)
serve_web = importlib.util.module_from_spec(spec)
spec.loader.exec_module(serve_web)

HEADERS = """# The headers a host sends with this web package (cmake/package_web.cmake).
/*
  Accept-Ranges: bytes
  Cross-Origin-Opener-Policy: same-origin
  Cross-Origin-Embedder-Policy: require-corp
/*.wasm
  Content-Type: application/wasm
"""

ARCHIVE = bytes(range(256)) * 16


class serve_web_tests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.folder = os.path.join(self.directory.name, "package")
        os.makedirs(self.folder)
        for name, data in (("index.html", b"<html>page</html>"), ("game.wasm", b"\0asm"),
                           ("content.apak", ARCHIVE), ("_headers", HEADERS.encode())):
            with open(os.path.join(self.folder, name), "wb") as stream:
                stream.write(data)
        with open(os.path.join(self.directory.name, "secret.txt"), "w") as stream:
            stream.write("outside the package")
        self.servers = []

    def tearDown(self):
        for server in self.servers:
            server.shutdown()
            server.server_close()
        self.directory.cleanup()

    def serve(self, isolation=True):
        server = ThreadingHTTPServer(("127.0.0.1", 0),
                                     serve_web.make_handler(os.path.realpath(self.folder), isolation))
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.servers.append(server)
        return server.server_address[1]

    def request(self, port, path, headers=None, method="GET"):
        connection = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
        connection.request(method, path, headers=headers or {})
        response = connection.getresponse()
        body = response.read()
        connection.close()
        return response, body

    def test_the_page_carries_the_isolation_headers_and_the_folder_opens_it(self):
        port = self.serve()
        response, body = self.request(port, "/")
        self.assertEqual(response.status, 200)
        self.assertEqual(body, b"<html>page</html>")
        self.assertEqual(response.getheader("Cross-Origin-Opener-Policy"), "same-origin")
        self.assertEqual(response.getheader("Cross-Origin-Embedder-Policy"), "require-corp")
        self.assertEqual(response.getheader("Accept-Ranges"), "bytes")
        self.assertTrue(response.getheader("Content-Type").startswith("text/html"))

    def test_without_isolation_the_isolation_headers_are_left_out(self):
        port = self.serve(isolation=False)
        response, _ = self.request(port, "/index.html")
        self.assertEqual(response.status, 200)
        self.assertIsNone(response.getheader("Cross-Origin-Opener-Policy"))
        self.assertIsNone(response.getheader("Cross-Origin-Embedder-Policy"))
        self.assertEqual(response.getheader("Accept-Ranges"), "bytes")

    def test_the_module_has_the_webassembly_type(self):
        response, body = self.request(self.serve(), "/game.wasm")
        self.assertEqual(response.status, 200)
        self.assertEqual(response.getheader("Content-Type"), "application/wasm")
        self.assertEqual(body, b"\0asm")

    def test_a_range_gets_its_bytes(self):
        port = self.serve()
        response, body = self.request(port, "/content.apak", {"Range": "bytes=100-299"})
        self.assertEqual(response.status, 206)
        self.assertEqual(body, ARCHIVE[100:300])
        self.assertEqual(response.getheader("Content-Range"), f"bytes 100-299/{len(ARCHIVE)}")
        self.assertEqual(response.getheader("Content-Length"), "200")

        # Open-ended, past the end and a suffix.
        response, body = self.request(port, "/content.apak", {"Range": "bytes=4000-"})
        self.assertEqual((response.status, body), (206, ARCHIVE[4000:]))
        response, body = self.request(port, "/content.apak", {"Range": "bytes=4090-9999"})
        self.assertEqual((response.status, body), (206, ARCHIVE[4090:]))
        response, body = self.request(port, "/content.apak", {"Range": "bytes=-16"})
        self.assertEqual((response.status, body), (206, ARCHIVE[-16:]))

    def test_a_range_past_the_file_is_unsatisfiable(self):
        response, body = self.request(self.serve(), "/content.apak", {"Range": f"bytes={len(ARCHIVE)}-"})
        self.assertEqual(response.status, 416)
        self.assertEqual(response.getheader("Content-Range"), f"bytes */{len(ARCHIVE)}")
        self.assertEqual(body, b"")

    def test_a_header_of_several_ranges_gets_the_whole_file(self):
        response, body = self.request(self.serve(), "/content.apak", {"Range": "bytes=0-1,5-6"})
        self.assertEqual((response.status, body), (200, ARCHIVE))

    def test_head_sends_the_headers_alone(self):
        response, body = self.request(self.serve(), "/content.apak", method="HEAD")
        self.assertEqual(response.status, 200)
        self.assertEqual(response.getheader("Content-Length"), str(len(ARCHIVE)))
        self.assertEqual(body, b"")

    def test_nothing_outside_the_folder_is_served(self):
        port = self.serve()
        for path in ("/../secret.txt", "/%2e%2e/secret.txt", "/missing.js"):
            response, _ = self.request(port, path)
            self.assertEqual(response.status, 404, path)

    def test_the_headers_file_rules_match_by_path(self):
        rules = serve_web.read_headers_file(os.path.join(self.folder, "_headers"))
        self.assertEqual([pattern for pattern, _ in rules], ["/*", "/*.wasm"])
        wasm = dict(serve_web.headers_for(rules, "/game.wasm", True))
        self.assertEqual(wasm["Content-Type"], "application/wasm")
        self.assertNotIn("Content-Type", dict(serve_web.headers_for(rules, "/game.js", True)))


if __name__ == "__main__":
    unittest.main()
