"""Media files in their own formats: kept byte for byte, decoded or encoded only with established libraries.

    pack / unpack    the original file in a small container with its format and SHA-256 (no media library needed)
    decode / encode  file bytes <-> arrays: Pillow (images), resvg (SVG), libsndfile (audio), FFmpeg through PyAV (video, AAC)

Container: "VFL1" | u8 format id | u64 size | 32 byte SHA-256 | entropy blob (vcol.entropy). Format ids follow the layout document.
The decoders are third party code reading untrusted bytes; nothing here decodes unless decode() is called."""
from __future__ import annotations

import hashlib
import io
import re
import struct
import xml.etree.ElementTree as ET

import numpy as np

from . import entropy

FORMATS = {"raw": 255, "png": 1, "jpeg": 2, "webp": 3, "jxl": 4, "avif": 5, "bmp": 6, "gif": 7, "svg": 8, "heic": 9, "tiff": 10,
           "mp4": 16, "mkv": 17, "webm": 18, "mov": 19, "avi": 20,
           "wav": 32, "flac": 33, "opus": 34, "mp3": 35, "aac": 36, "ogg": 37, "aiff": 38}
_NAMES = {v: k for k, v in FORMATS.items()}
IMAGE = {"png", "jpeg", "webp", "jxl", "avif", "bmp", "gif", "heic", "tiff", "svg"}
AUDIO = {"wav", "flac", "opus", "mp3", "aac", "ogg", "aiff"}
VIDEO = {"mp4", "mkv", "webm", "mov", "avi"}
_PACKED = {"png", "jpeg", "webp", "jxl", "avif", "gif", "heic", "mp4", "mkv", "webm", "mov", "flac", "opus", "mp3", "aac", "ogg"}
_HEAD = struct.Struct("<4sBQ32s")
MAX_PIXELS = 1 << 26              # per image or frame
MAX_BYTES = 1 << 30               # any decoded result or unpacked file


def detect(data):
    """the format name from the first bytes; "raw" when unknown."""
    d = bytes(data[:512])
    if d.startswith(b"\x89PNG\r\n\x1a\n"): return "png"
    if d.startswith(b"\xff\xd8\xff"): return "jpeg"
    if d.startswith((b"GIF87a", b"GIF89a")): return "gif"
    if d.startswith(b"BM"): return "bmp"
    if d.startswith((b"II*\0", b"MM\0*")): return "tiff"
    if d.startswith((b"\xff\x0a", b"\0\0\0\x0cJXL \r\n")): return "jxl"
    if d.startswith(b"RIFF"): return {b"WEBP": "webp", b"WAVE": "wav", b"AVI ": "avi"}.get(d[8:12], "raw")
    if d.startswith(b"FORM") and d[8:12] in (b"AIFF", b"AIFC"): return "aiff"
    if d[4:8] == b"ftyp":
        brand = d[8:12]
        if brand in (b"avif", b"avis"): return "avif"
        if brand in (b"heic", b"heix", b"mif1", b"msf1"): return "heic"
        return "mov" if brand == b"qt  " else "mp4"
    if d.startswith(b"\x1a\x45\xdf\xa3"): return "webm" if b"webm" in d[:64] else "mkv"
    if d.startswith(b"fLaC"): return "flac"
    if d.startswith(b"OggS"): return "opus" if b"OpusHead" in d[:64] else "ogg"
    if d.startswith((b"\xff\xf1", b"\xff\xf9")): return "aac"
    if d.startswith(b"ID3") or (len(d) > 1 and d[0] == 0xFF and d[1] in (0xFB, 0xFA, 0xF3, 0xF2)): return "mp3"
    text = d.lstrip(b"\xef\xbb\xbf \t\r\n")
    if text.startswith(b"<svg") or (text.startswith((b"<?xml", b"<!--")) and b"<svg" in bytes(data[:65536])): return "svg"
    return "raw"


def pack(data, format=None, *, method=None, level=19):
    """the file's bytes -> a container. Compression is used only when it makes the file smaller."""
    data = bytes(data)
    format = format or detect(data)
    if method is None:
        method = "stored" if format in _PACKED else "zstd"
    return _HEAD.pack(b"VFL1", FORMATS[format], len(data), hashlib.sha256(data).digest()) + entropy.compress(data, method, level=level)


def info(container):
    if len(container) < _HEAD.size:
        raise ValueError("not a media container")
    magic, fid, size, digest = _HEAD.unpack_from(container)
    if magic != b"VFL1" or fid not in _NAMES:
        raise ValueError("not a media container")
    return {"format": _NAMES[fid], "size": size, "sha256": digest}


def unpack(container, *, limit=MAX_BYTES):
    """-> (the original bytes, format name); the SHA-256 is checked."""
    meta = info(container)
    data = entropy.decompress(bytes(container[_HEAD.size:]), limit=min(limit, meta["size"]))
    if len(data) != meta["size"] or hashlib.sha256(data).digest() != meta["sha256"]:
        raise ValueError("media container is damaged")
    return data, meta["format"]


def _need(module, extra):
    try:
        return __import__(module, fromlist=["_"])
    except ImportError:
        raise RuntimeError("this needs the %s package: pip install vcol[media]" % extra) from None


def _checked_svg(data):
    """the SVG re-serialised from the checked tree. resvg reads local files named by <image href>, so only references inside
    the document and embedded raster images pass."""
    if b"<!DOCTYPE" in data or b"<!ENTITY" in data or b"\0" in data:
        raise ValueError("SVG with a DOCTYPE, entities or a non UTF-8 encoding is refused")
    try:
        root = ET.fromstring(data.decode("utf-8-sig"))
    except (ET.ParseError, UnicodeDecodeError) as exc:
        raise ValueError("bad SVG: %s" % exc) from None

    def css(text):
        if text and ("\\" in text or "@import" in text.lower() or re.search(r"url\(\s*(?![\s'\"]*#)", text, re.I)):
            raise ValueError("SVG style with an outside reference is refused")

    for el in root.iter():
        if el.tag.rsplit("}", 1)[-1].lower() == "style":
            css("".join(el.itertext()))
        for name, value in el.attrib.items():
            local = name.rsplit("}", 1)[-1].lower()
            if local == "href" and not re.match(r"\s*(#|data:image/(png|jpeg|gif|webp);base64,)", value):
                raise ValueError("SVG with an outside reference is refused: %r" % value[:60])
            if local != "href":
                css(value)
    size = [root.get("width"), root.get("height")]
    box = (root.get("viewBox") or "").replace(",", " ").split()
    for i in range(2):
        match = re.match(r"\s*([0-9.]+(e[0-9]+)?)\s*(px)?\s*$", size[i] or "")
        size[i] = float(match.group(1)) if match else float(box[2 + i]) if len(box) == 4 else None
    return ET.tostring(root, encoding="unicode"), size


def decode(data, format=None, *, max_bytes=MAX_BYTES):
    """file bytes -> {"format", ...}: images "array" (h, w[, c]) or "frames" (n, h, w, c); audio "array" (samples[, channels]) and
    "rate"; video "frames" and "fps", plus "audio"/"rate" when the file has a sound track."""
    data = bytes(data)
    format = format or detect(data)
    if format == "svg":
        resvg = _need("resvg_py", "resvg-py")
        text, (w, h) = _checked_svg(data)
        if not w or not h or not 0 < w * h <= MAX_PIXELS:
            raise ValueError("SVG needs a width and height (or viewBox) of at most %d pixels" % MAX_PIXELS)
        out = decode(bytes(resvg.svg_to_bytes(svg_string=text)), "png", max_bytes=max_bytes)
        out["format"] = "svg"
        return out
    if format in IMAGE:
        Image = _need("PIL.Image", "Pillow")
        try:
            with Image.open(io.BytesIO(data), formats=[format.upper()]) as im:
                n = getattr(im, "n_frames", 1)
                if im.width * im.height > MAX_PIXELS or im.width * im.height * 4 * n > max_bytes:
                    raise ValueError("image is over the size limit")
                frames = []
                for i in range(n):
                    im.seek(i)
                    mode = im.mode
                    f = im if mode in ("L", "RGB", "RGBA", "I;16") else im.convert("RGBA" if "A" in mode or "transparency" in im.info else "RGB")
                    frames.append(np.asarray(f).copy())
        except (OSError, SyntaxError, KeyError) as exc:
            raise ValueError("cannot decode %s: %s" % (format, exc)) from None
        return {"format": format, "array": frames[0]} if n == 1 else {"format": format, "frames": np.stack(frames)}
    if format in AUDIO and format != "aac":
        sf = _need("soundfile", "soundfile")
        try:
            with sf.SoundFile(io.BytesIO(data)) as f:
                dtype = {"PCM_16": "int16", "PCM_S8": "int16", "PCM_U8": "int16", "PCM_24": "int32", "PCM_32": "int32",
                         "DOUBLE": "float64"}.get(f.subtype, "float32")
                if f.frames * f.channels * np.dtype(dtype).itemsize > max_bytes:
                    raise ValueError("audio is over the size limit")
                return {"format": format, "array": f.read(dtype=dtype), "rate": f.samplerate}
        except sf.LibsndfileError as exc:
            raise ValueError("cannot decode %s: %s" % (format, exc)) from None
    if format in VIDEO or format == "aac":
        return _decode_av(data, format, max_bytes)
    raise ValueError("no decoder for format %r" % format)


def _decode_av(data, format, max_bytes):
    av = _need("av", "av (PyAV)")
    demuxer = {"mp4": "mov", "mov": "mov", "mkv": "matroska", "webm": "matroska", "avi": "avi", "aac": "aac"}[format]  # no sniffing: no playlists
    out, used = {"format": format}, 0

    def take(a):
        nonlocal used
        used += a.nbytes
        if used > max_bytes:
            raise ValueError("decoded %s is over the size limit" % format)
        return a

    try:
        with av.open(io.BytesIO(data), format=demuxer) as box:
            if box.streams.video:
                v = box.streams.video[0]
                if v.width * v.height > MAX_PIXELS:
                    raise ValueError("video frame is over the size limit")
                out["fps"] = float(v.average_rate or 0)
                out["frames"] = np.stack([take(f.to_ndarray(format="rgb24")) for f in box.decode(v)])
                box.seek(0)
            if box.streams.audio:
                a = box.streams.audio[0]
                convert = av.AudioResampler(format="flt", layout=a.layout, rate=a.rate)
                parts = [take(g.to_ndarray().reshape(-1, a.channels)) for f in box.decode(a) for g in convert.resample(f)]
                if parts:
                    out["audio" if "frames" in out else "array"] = np.concatenate(parts)
                    out["rate"] = a.rate
    except (av.FFmpegError, IndexError) as exc:
        raise ValueError("cannot decode %s: %s" % (format, exc)) from None
    if not {"frames", "array"} & set(out):
        raise ValueError("no video or audio in this %s" % format)
    return out


def encode(array, format, *, quality=None, rate=None, fps=25, lossless=False):
    """array -> file bytes in `format`. Images (h, w[, 3|4]) uint8; audio (samples[, channels]) with rate=; video (n, h, w, 3) uint8."""
    a = np.asarray(array)
    buf = io.BytesIO()
    if format == "svg":
        raise ValueError("pixels cannot be turned back into SVG: keep the original SVG with pack()")
    if format in IMAGE:
        Image = _need("PIL.Image", "Pillow")
        kw = {}
        if quality is not None: kw["quality"] = quality
        if lossless and format in ("webp", "avif"): kw.update(lossless=True, quality=100)
        if lossless and format == "jpeg": raise ValueError("JPEG has no lossless mode")
        Image.fromarray(a).save(buf, format.upper(), **kw)
    elif format in AUDIO:
        if format == "aac" or rate is None:
            raise ValueError("audio needs rate= (AAC encoding is not supported)")
        sf = _need("soundfile", "soundfile")
        kind, sub = {"wav": ("WAV", None), "flac": ("FLAC", None), "aiff": ("AIFF", None), "ogg": ("OGG", "VORBIS"),
                     "opus": ("OGG", "OPUS"), "mp3": ("MP3", None)}[format]
        if sub is None and format in ("wav", "aiff"):
            sub = {"int16": "PCM_16", "int32": "PCM_32", "float32": "FLOAT", "float64": "DOUBLE"}.get(a.dtype.name)
        sf.write(buf, a, rate, format=kind, subtype=sub)
    elif format in VIDEO:
        av = _need("av", "av (PyAV)")
        if a.ndim != 4 or a.shape[3] != 3 or a.dtype != np.uint8:
            raise ValueError("video needs uint8 frames (n, h, w, 3)")
        codec, pix, muxer = {"mp4": ("libx264", "yuv420p", "mp4"), "mov": ("libx264", "yuv420p", "mov"), "avi": ("mpeg4", "yuv420p", "avi"),
                             "webm": ("libvpx-vp9", "yuv420p", "webm"), "mkv": ("libx264", "yuv420p", "matroska")}[format]
        if lossless:
            if format != "mkv":
                raise ValueError("lossless video is written as mkv (FFV1)")
            codec, pix = "ffv1", "bgr0"
        with av.open(buf, "w", format=muxer) as box:
            s = box.add_stream(codec, rate=int(fps))
            s.width, s.height, s.pix_fmt = a.shape[2], a.shape[1], pix
            if quality is not None and not lossless:
                s.options = {"crf": str(quality)}
            for frame in a:
                box.mux(s.encode(av.VideoFrame.from_ndarray(np.ascontiguousarray(frame), format="rgb24")))
            box.mux(s.encode())
    else:
        raise ValueError("no encoder for format %r" % format)
    return buf.getvalue()
