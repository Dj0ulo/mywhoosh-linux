"""msixdelta against packages laid out the way makeappx lays them out.

    python3 -m unittest discover -s lutris/tests -v

The real thing was checked against Store packages (6.3.2 -> 6.4.1, and HD
6.2.3 -> 6.4.0, zip64): byte-identical, and the catalog's SHA-256.  These pin
the same rules on packages small enough to build here: every entry with a data
descriptor, every block deflated on its own, the block map beside them.
"""

import base64
import hashlib
import http.server
import importlib.util
import os
import pathlib
import random
import struct
import tempfile
import threading
import unittest
import zlib

HERE = pathlib.Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("msixdelta", str(HERE.parent / "msixdelta.py"))
md = importlib.util.module_from_spec(spec)
spec.loader.exec_module(md)

BLOCK = md.BLOCK
EXE_FROM = "MyWhoosh/Binaries/Win64/MyWhoosh.exe"
EXE_TO = "MyWhoosh/Binaries/Win64/MyWhoosh-Win64-Shipping.exe"


def b64sha(data):
    return base64.b64encode(hashlib.sha256(data).digest()).decode()


def make_package(files, zip64=False):
    """An MSIX as makeappx writes one: files is [(name, data, method)]."""
    out = bytearray()
    central = []
    blockmap = ['<?xml version="1.0" encoding="UTF-8"?>'
                '<BlockMap xmlns="http://schemas.microsoft.com/appx/2010/blockmap" '
                'HashMethod="http://www.w3.org/2001/04/xmlenc#sha256">']

    def add(name, data, method, descriptor=True, in_map=True):
        raw = name.encode()
        if method == 8:
            pieces = [md.deflate_block(data[i:i + BLOCK]) for i in range(0, len(data), BLOCK)]
            body = b"".join(pieces) + md.DEFLATE_END
        else:
            pieces, body = None, data
        crc = zlib.crc32(data)
        flag = 8 if descriptor else 0
        offset = len(out)
        out.extend(struct.pack("<IHHHHHIIIHH", 0x04034B50, 45, flag, method, 0x5D88, 0x33DB,
                               0 if descriptor else crc, 0 if descriptor else len(body),
                               0 if descriptor else len(data), len(raw), 0) + raw)
        out.extend(body)
        if descriptor:
            out.extend(struct.pack("<IIQQ", 0x08074B50, crc, len(body), len(data)))
        central.append((raw, flag, method, crc, len(body), len(data), offset))
        if in_map:
            blocks = "".join(
                '<Block Hash="%s"%s/>' % (b64sha(data[i:i + BLOCK]),
                                          ' Size="%d"' % len(pieces[k]) if pieces else "")
                for k, i in enumerate(range(0, len(data), BLOCK)))
            blockmap.append('<File Name="%s" Size="%d" LfhSize="%d">%s</File>'
                            % (name.replace("/", "\\"), len(data), 30 + len(raw), blocks))

    for name, data, method in files:
        add(name, data, method)
    blockmap.append("</BlockMap>")
    bm = "".join(blockmap).encode()
    add("AppxBlockMap.xml", bm, 8, in_map=False)
    add("AppxSignature.p7x", os.urandom(3000), 8, descriptor=False, in_map=False)

    cd_off = len(out)
    for raw, flag, method, crc, csize, usize, offset in central:
        extra = b""
        if zip64:
            extra = struct.pack("<HHQQQ", 1, 24, usize, csize, offset)
            usize = csize = offset = 0xFFFFFFFF
        out.extend(struct.pack("<IHHHHHHIIIHHHHHII", 0x02014B50, 45, 45, flag, method, 0x5D88,
                               0x33DB, crc, csize, usize, len(raw), len(extra), 0, 0, 0, 0, offset)
                   + raw + extra)
    cd_size = len(out) - cd_off
    if zip64:
        rec = len(out)
        out.extend(struct.pack("<IQHHIIQQQQ", 0x06064B50, 44, 45, 45, 0, 0,
                               len(central), len(central), cd_size, cd_off))
        out.extend(struct.pack("<IIQI", 0x07064B50, 0, rec, 1))
        out.extend(struct.pack("<IHHHHIIH", 0x06054B50, 0, 0, 0xFFFF, 0xFFFF,
                               0xFFFFFFFF, 0xFFFFFFFF, 0))
    else:
        out.extend(struct.pack("<IHHHHIIH", 0x06054B50, 0, 0, len(central), len(central),
                               cd_size, cd_off, 0))
    return bytes(out), bm


def install(root, files, blockmap):
    """A game directory as the updater leaves one: unpacked flat, exe renamed."""
    for name, data, _method in files:
        p = root / (EXE_TO if name == EXE_FROM else name)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
    (root / "AppxBlockMap.xml").write_bytes(blockmap)


class FileRange:
    def __init__(self, data):
        self.data, self.size, self.fetched, self.requests = data, len(data), 0, 0

    def read(self, a, b, sink):
        self.requests += 1
        self.fetched += b - a
        sink(self.data[a:b])

    def get(self, a, b):
        out = []
        self.read(a, b, out.append)
        return b"".join(out)

    def close(self):
        pass


def rnd(n, seed):
    return random.Random(seed).randbytes(n)


def text(n, seed):
    """Compressible, unlike rnd(): deflate has something to do."""
    r = random.Random(seed)
    words = [bytes(r.choice(b"abcdefghij") for _ in range(r.randint(2, 9))) for _ in range(300)]
    out = bytearray()
    while len(out) < n:
        out += r.choice(words) + b" "
    return bytes(out[:n])


class Delta(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.tmp.name)
        self.game = self.root / "game"
        self.part = self.root / "new.msix.part"
        pak = rnd(40 * BLOCK + 123, 1)
        self.old = [
            ("Assets/logo.png", rnd(5000, 2), 0),
            ("MyWhoosh/Content/Paks/pakchunk0-Windows.pak", pak, 0),
            (EXE_FROM, text(9 * BLOCK + 77, 3), 8),
            ("Engine/notes.txt", text(3 * BLOCK, 4), 8),
            ("AppxManifest.xml", b"<Package>old</Package>", 8),
        ]
        changed = bytearray(pak)
        changed[5 * BLOCK:5 * BLOCK + 10] = b"0123456789"
        changed[30 * BLOCK + 7] ^= 0xFF
        exe = bytearray(self.old[2][1])
        exe[2 * BLOCK:2 * BLOCK + 4] = b"exe!"
        self.new = [
            ("Assets/logo.png", self.old[0][1], 0),
            ("MyWhoosh/Content/Paks/pakchunk0-Windows.pak", bytes(changed), 0),
            (EXE_FROM, bytes(exe), 8),
            ("Engine/notes.txt", self.old[3][1], 8),
            ("Engine/empty.ini", b"", 8),
            ("New/file.bin", rnd(2 * BLOCK, 5), 0),
            ("AppxManifest.xml", b"<Package>new</Package>", 8),
        ]
        _, old_bm = make_package(self.old)
        install(self.game, self.old, old_bm)
        self.logs = []

    def tearDown(self):
        self.tmp.cleanup()

    def build(self, package, src=None):
        src = src or FileRange(package)
        fetched, size, digest = md.build(None, str(self.part), str(self.game), {EXE_FROM: EXE_TO},
                                         None, lambda *a: self.logs.append(a), src)
        self.assertEqual(self.part.read_bytes(), package)
        self.assertEqual(digest, b64sha(package))
        self.assertEqual(size, len(package))
        return src

    def test_reuses_what_the_game_has(self):
        package, _ = make_package(self.new)
        src = self.build(package)
        # Changed: two pak blocks, one exe block, the new file, the manifest,
        # the footprint files and the central directory -- not the rest.
        self.assertLess(src.fetched, 8 * BLOCK)
        self.assertLess(src.fetched, len(package) / 5)

    def test_zip64(self):
        package, _ = make_package(self.new, zip64=True)
        src = self.build(package)
        self.assertLess(src.fetched, len(package) / 5)

    def test_a_zlib_that_compresses_differently(self):
        package, _ = make_package(self.new)
        real = md.deflate_block
        md.deflate_block = lambda data: real(data) + b"\x00"
        try:
            src = self.build(package)
        finally:
            md.deflate_block = real
        self.assertTrue(any("zlib" in a[0] for a in self.logs))
        # Deflated blocks come over the network; stored ones are still made here.
        self.assertLess(src.fetched, len(package) * 2 / 3)

    def test_an_installed_file_changed_since(self):
        exe = self.game / EXE_TO
        data = bytearray(exe.read_bytes())
        data[7 * BLOCK] ^= 1
        exe.write_bytes(bytes(data))
        package, _ = make_package(self.new)
        self.build(package)

    def test_an_installed_file_missing(self):
        (self.game / "MyWhoosh/Content/Paks/pakchunk0-Windows.pak").unlink()
        package, _ = make_package(self.new)
        src = self.build(package)
        self.assertGreater(src.fetched, 40 * BLOCK)

    def test_resumes_a_part_left_behind(self):
        package, _ = make_package(self.new)
        for cut in (1, 30 * BLOCK + 5, len(package) - 10):
            self.part.write_bytes(package[:cut])
            self.build(package)

    def test_a_game_with_no_block_map(self):
        (self.game / "AppxBlockMap.xml").unlink()
        package, _ = make_package(self.new)
        with self.assertRaises(OSError):
            md.build(None, str(self.part), str(self.game), {}, None, lambda *a: None, FileRange(package))

    def test_progress_can_stop_it(self):
        package, _ = make_package(self.new)

        class Stop(Exception):
            pass

        def progress(pos, size, fetched, to_fetch):
            if pos > len(package) / 2:
                raise Stop()
        with self.assertRaises(Stop):
            md.build(None, str(self.part), str(self.game), {EXE_FROM: EXE_TO}, progress,
                     lambda *a: None, FileRange(package))
        self.assertEqual(package[:self.part.stat().st_size], self.part.read_bytes())
        self.build(package)


class Http(unittest.TestCase):
    """HttpRange against a server that redirects and honours Range."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.tmp.name)
        files = [("a.bin", rnd(10 * BLOCK, 7), 0), ("b.txt", text(4 * BLOCK, 8), 8)]
        _, old_bm = make_package(files)
        install(self.root / "game", files, old_bm)
        files[0] = ("a.bin", files[0][1][:BLOCK] + b"x" * BLOCK + files[0][1][2 * BLOCK:], 0)
        self.package, _ = make_package(files)
        package = self.package

        class Handler(http.server.BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def do_GET(self):
                if self.path == "/start":
                    self.send_response(302)
                    self.send_header("Location", "/pkg.msix")
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    return
                a, b = self.headers["Range"].split("=")[1].split("-")
                a, b = int(a), min(int(b), len(package) - 1)
                self.send_response(206)
                self.send_header("Content-Range", "bytes %d-%d/%d" % (a, b, len(package)))
                self.send_header("Content-Length", str(b - a + 1))
                self.end_headers()
                self.wfile.write(package[a:b + 1])

            def log_message(self, *a):
                pass

        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join()
        self.tmp.cleanup()

    def test_build_over_http(self):
        url = "http://127.0.0.1:%d/start" % self.server.server_address[1]
        part = self.root / "p.part"
        fetched, size, digest = md.build(url, str(part), str(self.root / "game"), {}, None, lambda *a: None)
        self.assertEqual(part.read_bytes(), self.package)
        self.assertEqual(digest, b64sha(self.package))
        self.assertLess(fetched, len(self.package) / 2)


if __name__ == "__main__":
    unittest.main()
