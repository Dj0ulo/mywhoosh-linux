"""Download a new MSIX package as a delta against the installed one.

    msixdelta.build(url, part, size, game, renames, progress, log)

This is the Microsoft Store's own differential update.  Every MSIX holds an
AppxBlockMap.xml: each file cut into 64 KiB blocks, each block's SHA-256 and,
when the file is deflated, its compressed size -- and every block is deflated
on its own, so any one of them can be fetched by a Range request and inflated
alone.  The installed game still has its block map.  So every block of the new
package whose hash is a block we already have is made here, and only the rest
comes over the network.

What this writes is not an unpacked game but the package itself, byte for byte
the file the Store serves: the caller checks it against the catalog's SHA-256
exactly as it checks a full download, and unpacks it the same way.  That rests
on three things, each checked before it is relied on:

- a local header and a data descriptor say nothing the central directory does
  not, so they are written from it -- once the package's first local header,
  fetched, is what we would have written;
- the block map's LfhSize says each local header has no extra field;
- makeappx deflates each block with zlib at level 6, the default, ending it
  in a full flush (and the file in an empty final block), so
  compressing a block we have gives the bytes the Store has -- once one such
  block, fetched, is what we would have written.  A zlib that compresses
  differently (zlib-ng) fails that check, and deflated blocks then all come
  over the network; stored blocks are still reused.

Anything else -- the signature, the block map itself, the central directory --
is fetched.  A wrong guess anywhere costs a digest mismatch and a full
download, never a broken game.

The file is written front to back, so a `.part` left by a killed run, or by an
interrupted full download, is a prefix of the package either way, and this
picks up where it ends.

Finding data that moved
-----------------------
Block hashes only find data that stayed at the same 64 KiB offset in its file.
MyWhoosh does not align its pak, so one change early in it shifts everything
after, and the Store's own update fetches nearly the whole pak again.  An
index of the new package fixes that (`msixdelta.py index PACKAGE`, made by
whoever has the package): every file cut into content-defined chunks, each
chunk's length and hash.  The installed file is cut the same way, and a block
whose every byte lies in a chunk we have is assembled from wherever those
chunks sit now, then checked against the block map's SHA-256 like any other.
6.3.2 -> 6.4.1: 757 MB fetched without the index, 140 MB and a 1.2 MB index
with it; HD 6.2.3 -> 6.4.0: 3566 MB, or 358 MB and 3.4 MB.  The index holds
hashes and lengths, nothing of the game.

The cut points are where a two-byte pattern occurs, found by `re` -- a rolling
hash in Python would take minutes per gigabyte, this takes seconds -- with a
minimum and a maximum chunk length.  Because a cut depends only on the bytes
since the last one, an insertion moves the cuts after it with the data, and the
chunks resynchronise.
"""

import base64
import bisect
import collections
import concurrent.futures
import hashlib
import http.client
import json
import os
import re
import ssl
import struct
import time
import urllib.parse
import urllib.request
import zipfile
import zlib
from xml.etree import ElementTree as ET

BLOCK = 65536
BLOCKMAP_NS = "{http://schemas.microsoft.com/appx/2010/blockmap}"
# Remote ranges closer than this are fetched as one: a request costs a round
# trip, and a few KB of what we could have made ourselves cost less.
MERGE_GAP = 64 * 1024
# Blocks compressed ahead of the writer.  Bounded, so memory stays a few MB.
LOOKAHEAD = 256
RETRIES = 4
TIMEOUT = 30
# The Windows Update CDN chains to a Microsoft root no Linux trust store has;
# what arrives is checked against the catalog's digest instead.
_SSL_CTX = ssl._create_unverified_context()

# Content-defined chunking: a cut before every b"\xa7" followed by one of
# `span` consecutive bytes from `lo` (1 in 65536/span positions in data that
# looks random, as compressed pak data does), at least `min` and at most `max`
# bytes from the last cut.  ~8 KiB chunks: 4 KiB found 1 MB more of 6.3.2 ->
# 6.4.1, for twice the index.  The index records these, so the client cuts
# the installed files as the index's maker cut the new ones.
CHUNKING = {"anchor": 0xA7, "lo": 0x10, "span": 8, "min": 2048, "max": 65536}
INDEX_MAGIC = b"MWDELTA1"
# Files smaller than this are one block or two; not worth indexing.
INDEX_MIN_SIZE = 2 * 65536
WINDOW = 8 << 20

LFH = struct.Struct("<IHHHHHIIIHH")
CDH = struct.Struct("<IHHHHHHIIIHHHHHII")
DD64 = struct.Struct("<IIQQ")


class DeltaError(Exception):
    pass


# ------------------------------------------------------------------ fetching
class HttpRange:
    """Range requests over one kept-alive connection, which a few hundred
    requests need: a fresh TCP connection each would cost more than the bytes."""

    def __init__(self, url):
        # Redirects are followed once, here; the connection then goes to
        # wherever they end.
        req = urllib.request.Request(url, headers={"Range": "bytes=0-0"})
        with urllib.request.urlopen(req, context=_SSL_CTX, timeout=TIMEOUT) as r:
            if r.status != 206:
                raise DeltaError("the server ignores Range requests (HTTP %d)" % r.status)
            cr = r.headers.get("Content-Range", "")
            try:
                self.size = int(cr.rsplit("/", 1)[1])
            except (IndexError, ValueError):
                raise DeltaError("no package size in Content-Range %r" % cr)
            self.url = r.geturl()
        u = urllib.parse.urlsplit(self.url)
        self.https = u.scheme == "https"
        self.host = u.netloc
        self.path = u.path + ("?" + u.query if u.query else "")
        self.conn = None
        self.fetched = 0

    def _connect(self):
        if self.https:
            return http.client.HTTPSConnection(self.host, timeout=TIMEOUT, context=_SSL_CTX)
        return http.client.HTTPConnection(self.host, timeout=TIMEOUT)

    def read(self, start, end, sink):
        """Bytes [start, end), handed to sink in pieces as they arrive.  A
        dropped connection resumes where it broke."""
        pos, tries = start, 0
        while pos < end:
            try:
                if self.conn is None:
                    self.conn = self._connect()
                self.conn.request("GET", self.path, headers={"Range": "bytes=%d-%d" % (pos, end - 1)})
                r = self.conn.getresponse()
                if r.status != 206:
                    r.read()
                    raise DeltaError("HTTP %d for a range of the package" % r.status)
                while pos < end:
                    chunk = r.read(min(1 << 20, end - pos))
                    if not chunk:
                        raise http.client.IncompleteRead(b"")
                    pos += len(chunk)
                    self.fetched += len(chunk)
                    sink(chunk)
                if r.read(1):
                    raise DeltaError("the server sent more than the range asked for")
                tries = 0
            except (OSError, http.client.HTTPException) as e:
                if self.conn is not None:
                    self.conn.close()
                    self.conn = None
                tries += 1
                if tries > RETRIES:
                    raise DeltaError("fetching bytes %d-%d failed: %s" % (pos, end - 1, e))
                time.sleep(min(2 ** tries, 10))

    def get(self, start, end):
        out = []
        self.read(start, end, out.append)
        return b"".join(out)

    def close(self):
        if self.conn is not None:
            self.conn.close()
            self.conn = None


# ------------------------------------------------------------ zip structure
Entry = collections.namedtuple("Entry", "name version flag method time date crc csize usize offset")


def read_central_directory(src):
    """(entries by offset, central directory offset, its bytes, and the bytes
    after it when the tail fetched to find it already holds them)."""
    tail_len = min(src.size, 65536 + 22)
    tail = src.get(src.size - tail_len, src.size)
    i = tail.rfind(b"PK\x05\x06")
    if i < 0:
        raise DeltaError("no end of central directory record")
    (_, _, _, _, count, cd_size, cd_off, _) = struct.unpack("<IHHHHIIH", tail[i:i + 22])
    if 0xFFFFFFFF in (cd_size, cd_off) or count == 0xFFFF:
        j = i - 20
        if j < 0 or tail[j:j + 4] != b"PK\x06\x07":
            raise DeltaError("no zip64 end of central directory locator")
        (rec_off,) = struct.unpack("<Q", tail[j + 8:j + 16])
        rec = src.get(rec_off, rec_off + 56)
        if rec[:4] != b"PK\x06\x06":
            raise DeltaError("no zip64 end of central directory record")
        count, cd_size, cd_off = struct.unpack("<QQQ", rec[32:56])
    cd = src.get(cd_off, cd_off + cd_size)
    # The zip64 records and the end record: kept when the tail holds them.
    trail = src.size - cd_off - cd_size
    trailer = tail[len(tail) - trail:] if 0 < trail <= len(tail) else b""
    entries, p = [], 0
    for _ in range(count):
        f = CDH.unpack_from(cd, p)
        if f[0] != 0x02014B50:
            raise DeltaError("bad central directory entry")
        (_, _made, version, flag, method, mtime, mdate, crc, csize, usize,
         n, m, k, _disk, _iattr, _eattr, offset) = f
        name = cd[p + 46:p + 46 + n].decode("utf-8")
        extra = cd[p + 46 + n:p + 46 + n + m]
        p += 46 + n + m + k
        # Zip64 extended information: the fields that overflowed, in order.
        q = 0
        while q + 4 <= len(extra):
            tag, ln = struct.unpack_from("<HH", extra, q)
            if tag == 1:
                vals = iter(struct.unpack_from("<%dQ" % (ln // 8), extra, q + 4))
                if usize == 0xFFFFFFFF:
                    usize = next(vals)
                if csize == 0xFFFFFFFF:
                    csize = next(vals)
                if offset == 0xFFFFFFFF:
                    offset = next(vals)
            q += 4 + ln
        entries.append(Entry(name, version, flag, method, mtime, mdate, crc, csize, usize, offset))
    entries.sort(key=lambda e: e.offset)
    return entries, cd_off, cd, trailer


def local_header(e):
    """The local header makeappx writes for an entry with a data descriptor."""
    name = e.name.encode("utf-8")
    return LFH.pack(0x04034B50, e.version, e.flag, e.method, e.time, e.date, 0, 0, 0, len(name), 0) + name


def data_descriptor(e):
    return DD64.pack(0x08074B50, e.crc, e.csize, e.usize)


def parse_blockmap(xml):
    """{name: (size, lfh_size, [(hash, compressed size or None)])}"""
    files = {}
    for f in ET.fromstring(xml).iter(BLOCKMAP_NS + "File"):
        blocks = [(b.get("Hash"), int(b.get("Size")) if b.get("Size") else None)
                  for b in f.iter(BLOCKMAP_NS + "Block")]
        files[f.get("Name")] = (int(f.get("Size")), int(f.get("LfhSize")), blocks)
    return files


def zip_name(blockmap_name):
    return blockmap_name.replace("\\", "/")


# --------------------------------------------------------------- local side
def local_index(game, renames):
    """{block hash: (path, offset, length)} for every block the installed
    package's block map lists in a file that is still there."""
    bm_path = os.path.join(game, "AppxBlockMap.xml")
    with open(bm_path, "rb") as f:
        files = parse_blockmap(f.read())
    index = {}
    for name, (size, _lfh, blocks) in files.items():
        rel = renames.get(zip_name(name), zip_name(name))
        path = os.path.join(game, rel)
        try:
            if os.path.getsize(path) != size:
                continue
        except OSError:
            continue
        for i, (h, _c) in enumerate(blocks):
            index.setdefault(h, (path, i * BLOCK, min(BLOCK, size - i * BLOCK)))
    return index


# makeappx ends each deflated file with an empty final block, after its last
# full flush.
DEFLATE_END = b"\x03\x00"


def deflate_block(data):
    """One block, as makeappx deflates it: on its own, zlib level 6, ending in
    a full flush."""
    c = zlib.compressobj(6, zlib.DEFLATED, -15)
    return c.compress(data) + c.flush(zlib.Z_FULL_FLUSH)


# ------------------------------------------------------------ chunk index
def chunks(f, chunking):
    """(offset, length, 8-byte hash) of each content-defined chunk of file f."""
    anchor = re.compile(re.escape(bytes([chunking["anchor"]])) + b"[" + re.escape(bytes([chunking["lo"]]))
                        + b"-" + re.escape(bytes([chunking["lo"] + chunking["span"] - 1])) + b"]")
    mn, mx = chunking["min"], chunking["max"]
    buf, base, start, eof = b"", 0, 0, False
    while True:
        while not eof and len(buf) - start < mx + 2:
            more = f.read(WINDOW)
            if not more:
                eof = True
            else:
                buf, base, start = buf[start:] + more, base + start, 0
        n = len(buf)
        if start >= n:
            return
        m = anchor.search(buf, start + mn, min(start + mx + 1, n))
        cut = m.start() if m else min(start + mx, n)
        yield base + start, cut - start, hashlib.blake2b(memoryview(buf)[start:cut], digest_size=8).digest()
        start = cut


def write_index(package, out):
    """The chunk index of a package file, written to out."""
    h = hashlib.sha256()
    with open(package, "rb") as f:
        for piece in iter(lambda: f.read(1 << 20), b""):
            h.update(piece)
    files, body = [], []
    with zipfile.ZipFile(package) as zf:
        for info in sorted(zf.infolist(), key=lambda i: i.header_offset):
            if info.file_size < INDEX_MIN_SIZE or info.filename.startswith("Appx"):
                continue
            with zf.open(info) as f:
                got = list(chunks(f, CHUNKING))
            files.append({"name": info.filename, "size": info.file_size, "chunks": len(got)})
            body.append(struct.pack("<%dI" % len(got), *(ln for _, ln, _ in got)))
            body.append(b"".join(d for _, _, d in got))
    header = json.dumps({"version": 1, "package": os.path.basename(package),
                         "size": os.path.getsize(package),
                         "sha256": base64.b64encode(h.digest()).decode(),
                         "chunking": CHUNKING, "files": files}).encode()
    with open(out, "wb") as f:
        f.write(INDEX_MAGIC + zlib.compress(struct.pack("<I", len(header)) + header + b"".join(body), 9))


def read_index(data):
    """A chunk index as {"sha256", "size", "chunking", "files": {name: (size,
    [(offset, length, hash)])}}.  Raises DeltaError on anything malformed."""
    try:
        if not data.startswith(INDEX_MAGIC):
            raise ValueError("not a chunk index")
        raw = zlib.decompress(data[len(INDEX_MAGIC):])
        (hlen,) = struct.unpack_from("<I", raw)
        header = json.loads(raw[4:4 + hlen])
        if header.get("version") != 1:
            raise ValueError("chunk index version %r" % header.get("version"))
        files, p = {}, 4 + hlen
        for f in header["files"]:
            n = f["chunks"]
            lengths = struct.unpack_from("<%dI" % n, raw, p)
            p += 4 * n
            hashes, p = raw[p:p + 8 * n], p + 8 * n
            if len(hashes) != 8 * n or sum(lengths) != f["size"]:
                raise ValueError("chunk index entry for %s is truncated" % f["name"])
            out, off = [], 0
            for i, ln in enumerate(lengths):
                out.append((off, ln, hashes[8 * i:8 * i + 8]))
                off += ln
            files[f["name"]] = (f["size"], out)
        header["files"] = files
        return header
    except (ValueError, KeyError, TypeError, struct.error, zlib.error) as e:
        raise DeltaError("bad chunk index: %s" % e)


def moved_blocks(path, size, blocks, wanted, index_file, chunking):
    """{block number: [(path, offset, length)]} for the blocks in wanted that
    the installed file at path holds, at any offset."""
    _, new_chunks = index_file
    with open(path, "rb") as f:
        old = {}
        for off, ln, digest in chunks(f, chunking):
            old.setdefault(digest, (off, ln))
    starts = [off for off, _, _ in new_chunks]
    out = {}
    for i in wanted:
        a, b = i * BLOCK, min((i + 1) * BLOCK, size)
        k = bisect.bisect_right(starts, a) - 1
        pieces = []
        while k < len(new_chunks) and new_chunks[k][0] < b:
            off, ln, digest = new_chunks[k]
            found = old.get(digest)
            if not found or found[1] != ln:
                pieces = None
                break
            lo, hi = max(a, off), min(b, off + ln)
            start = found[0] + lo - off
            if pieces and pieces[-1][1] + pieces[-1][2] == start:
                pieces[-1] = (path, pieces[-1][1], pieces[-1][2] + hi - lo)
            else:
                pieces.append((path, start, hi - lo))
            k += 1
        if pieces:
            out[i] = pieces
    return out


class Local:
    """Reads and recompresses blocks of the installed game, from any thread."""

    def __init__(self):
        self.fds = {}

    def fd(self, path):
        fd = self.fds.get(path)
        if fd is None:
            fd = self.fds[path] = os.open(path, os.O_RDONLY)
        return fd

    def make(self, job):
        """The bytes job describes, or None if the installed file no longer
        holds them, or they would not come out the same."""
        _, _start, _end, (pieces, digest, method, csize) = job
        data = b"".join(os.pread(self.fd(path), ln, off) for path, off, ln in pieces)
        if len(data) != sum(ln for _, _, ln in pieces) or base64.b64encode(hashlib.sha256(data).digest()).decode() != digest:
            return None
        if method == 0:
            return data
        out = deflate_block(data)
        return out if len(out) == csize else None

    def close(self):
        for fd in self.fds.values():
            os.close(fd)
        self.fds.clear()


# --------------------------------------------------------------------- plan
def plan(src, game, renames, log, index=None):
    """The package as a list of jobs, front to back, each one of
    ("remote", start, end, None), ("bytes", start, end, data) or
    ("local", start, end, ([(path, offset, length)], hash, method, csize))."""
    entries, cd_off, cd, after_cd = read_central_directory(src)
    by_name = {e.name: e for e in entries}
    bm_entry = by_name.get("AppxBlockMap.xml")
    if bm_entry is None or bm_entry.method not in (0, 8):
        raise DeltaError("the package has no AppxBlockMap.xml")
    head = src.get(bm_entry.offset, bm_entry.offset + LFH.size)
    n, m = struct.unpack_from("<HH", head, 26)
    start = bm_entry.offset + LFH.size + n + m
    raw = src.get(start, start + bm_entry.csize)
    new_map = parse_blockmap(raw if bm_entry.method == 0 else zlib.decompress(raw, -15))
    have = local_index(game, renames)
    if not have:
        raise DeltaError("the installed game has no usable block map")

    # The guesses this rests on, checked against the real thing.
    first = entries[0]
    headers_ok = first.flag & 8 and src.get(first.offset, first.offset + LFH.size + len(first.name.encode())) == local_header(first)
    if not headers_ok:
        log("local headers are not what makeappx writes; fetching them")
    deflate_ok = False
    for e in entries:
        info = new_map.get(e.name.replace("/", "\\"))
        if e.method != 8 or not info:
            continue
        size, lfh, blocks = info
        for i, (h, c) in enumerate(blocks):
            if h in have and c:
                path, off, ln = have[h]
                with open(path, "rb") as f:
                    f.seek(off)
                    data = f.read(ln)
                if base64.b64encode(hashlib.sha256(data).digest()).decode() != h:
                    continue
                at = e.offset + lfh + sum(x for _, x in blocks[:i])
                deflate_ok = src.get(at, at + c) == deflate_block(data)
                break
        else:
            continue
        break
    if not deflate_ok:
        log("this zlib does not compress as makeappx does (%s); deflated blocks all come over the network",
            zlib.ZLIB_RUNTIME_VERSION)

    if index is not None and index["size"] != src.size:
        log("the chunk index is for another package; not using it")
        index = None
    moved_total, t = 0, time.monotonic()

    jobs = []

    def remote(a, b):
        if b > a:
            jobs.append(("remote", a, b, None))

    pos = 0
    for k, e in enumerate(entries):
        nxt = entries[k + 1].offset if k + 1 < len(entries) else cd_off
        info = new_map.get(e.name.replace("/", "\\"))
        lfh_len = LFH.size + len(e.name.encode("utf-8"))
        if pos != e.offset or not info or not e.flag & 8 or e.method not in (0, 8):
            remote(pos, nxt)
            pos = nxt
            continue
        size, lfh, blocks = info
        sizes = [c if e.method == 8 else min(BLOCK, size - i * BLOCK) for i, (_, c) in enumerate(blocks)]
        end = DEFLATE_END if e.method == 8 else b""
        if (lfh != lfh_len or size != e.usize or None in sizes or sum(sizes) + len(end) != e.csize
                or e.offset + lfh + e.csize + DD64.size != nxt):
            remote(pos, nxt)
            pos = nxt
            continue
        if headers_ok:
            jobs.append(("bytes", pos, pos + lfh, local_header(e)))
        else:
            remote(pos, pos + lfh)
        pos += lfh
        usable = e.method == 0 or deflate_ok
        moved = {}
        wanted = [i for i, (h, _c) in enumerate(blocks) if h not in have]
        if index is not None and usable and wanted and e.name in index["files"]:
            old = os.path.join(game, renames.get(e.name, e.name))
            if os.path.isfile(old):
                moved = moved_blocks(old, size, blocks, wanted, index["files"][e.name], index["chunking"])
                moved_total += sum(sizes[i] for i in moved)
        for i, ((h, _c), c) in enumerate(zip(blocks, sizes)):
            src_block = have.get(h)
            if src_block and usable:
                jobs.append(("local", pos, pos + c, ([src_block], h, e.method, c)))
            elif i in moved:
                jobs.append(("local", pos, pos + c, (moved[i], h, e.method, c)))
            else:
                remote(pos, pos + c)
            pos += c
        if end:
            jobs.append(("bytes", pos, pos + len(end), end))
            pos += len(end)
        if headers_ok:
            jobs.append(("bytes", pos, pos + DD64.size, data_descriptor(e)))
        else:
            remote(pos, pos + DD64.size)
        pos += DD64.size
    if pos != cd_off:
        raise DeltaError("entries do not end where the central directory starts")
    if index is not None:
        log("the chunk index found %.0f MB that moved in the installed files (%.0f s)",
            moved_total / 1e6, time.monotonic() - t)
    jobs.append(("bytes", cd_off, cd_off + len(cd), cd))
    pos = cd_off + len(cd)
    if after_cd:
        jobs.append(("bytes", pos, src.size, after_cd))
    else:
        remote(pos, src.size)
    return coalesce(jobs)


def coalesce(jobs):
    """Neighbouring remote ranges as one request, and what little lies between
    two of them fetched too, rather than paying a round trip to skip it."""
    out = []
    for job in jobs:
        if job[0] == "remote" and out:
            # Walk back over the short stretch since the last remote range.
            j, gap = len(out), 0
            while j > 0 and out[j - 1][0] != "remote" and gap + out[j - 1][2] - out[j - 1][1] <= MERGE_GAP:
                gap += out[j - 1][2] - out[j - 1][1]
                j -= 1
            if j > 0 and out[j - 1][0] == "remote":
                start = out[j - 1][1]
                del out[j - 1:]
                out.append(("remote", start, job[2], None))
                continue
        out.append(job)
    return out


# -------------------------------------------------------------------- build
def build(url, part, game, renames=None, progress=None, log=print, src=None, index=None):
    """Write the package at url into part, reusing what game already has --
    and, given the package's chunk index (read_index), what moved in it.

    Returns (bytes fetched, package size, base64 SHA-256 of what part now
    holds) -- the digest is the caller's to check.
    progress(position, size, fetched, to_fetch) is called as it goes, and an
    exception it raises stops the build, keeping part for the next run.
    """
    renames = renames or {}
    src = src or HttpRange(url)
    try:
        jobs = plan(src, str(game), renames, log, index)
        to_fetch = sum(b - a for kind, a, b, _ in jobs if kind == "remote")
        log("differential download: %.0f of %.0f MB to fetch, the rest from the installed game",
            to_fetch / 1e6, src.size / 1e6)

        # What an earlier run left: a prefix of this very file, whichever way
        # it was written.  Cut back to a job boundary and carry on.
        have = os.path.getsize(part) if os.path.exists(part) else 0
        keep = max([a for _, a, _, _ in jobs if a <= min(have, src.size)] or [0])
        h = hashlib.sha256()
        with open(part, "ab") as f:
            f.truncate(keep)
        with open(part, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                h.update(chunk)
        jobs = [j for j in jobs if j[1] >= keep]
        if keep:
            log("resuming at %.0f MB", keep / 1e6)

        local = Local()
        fetched_before = src.fetched
        done = [keep]
        with open(part, "ab") as out, \
                concurrent.futures.ThreadPoolExecutor(max(1, min(8, os.cpu_count() or 1))) as pool:

            def write(data):
                out.write(data)
                h.update(data)
                done[0] += len(data)

            def emit(job, fut):
                kind, a, b, data = job
                if kind == "local":
                    data = fut.result()
                    if data is None:
                        src.read(a, b, write)
                        return
                if kind == "remote":
                    src.read(a, b, write)
                else:
                    write(data)
                if progress:
                    progress(done[0], src.size, src.fetched - fetched_before, to_fetch)

            pending = collections.deque()
            try:
                for job in jobs:
                    pending.append((job, pool.submit(local.make, job) if job[0] == "local" else None))
                    while len(pending) > LOOKAHEAD:
                        emit(*pending.popleft())
                while pending:
                    emit(*pending.popleft())
            finally:
                for _, fut in pending:
                    if fut:
                        fut.cancel()
                pool.shutdown(wait=True)
                local.close()
                out.flush()
                os.fsync(out.fileno())
        if done[0] != src.size:
            raise DeltaError("wrote %d bytes of a %d-byte package" % (done[0], src.size))
        return src.fetched, src.size, base64.b64encode(h.digest()).decode()
    finally:
        src.close()


if __name__ == "__main__":
    import sys
    if len(sys.argv) not in (3, 4) or sys.argv[1] != "index":
        sys.exit("usage: msixdelta.py index PACKAGE.msix [OUT]   (default OUT: PACKAGE.msix.idx)")
    write_index(sys.argv[2], sys.argv[3] if len(sys.argv) == 4 else sys.argv[2] + ".idx")
