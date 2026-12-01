#!/usr/bin/env python3

from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer

class Handler(SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        super().end_headers()

DIRECTORY = r"BUILD-Linux-amd64/Release/player/src/player-build/wmrv2/"

handler = partial(Handler, directory=DIRECTORY)
print("Listening on ", DIRECTORY)
ThreadingHTTPServer(("localhost", 8000), handler).serve_forever()
