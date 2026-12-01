#!/usr/bin/env python3

from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer

class Handler(SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        super().end_headers()

DIRECTORY = r"WASM-amd64/Release/mrv2/src/mrv2-build/wmrv2/"

handler = partial(Handler, directory=DIRECTORY)
print("Listening on ", DIRECTORY)
ThreadingHTTPServer(("localhost", 8000), handler).serve_forever()
