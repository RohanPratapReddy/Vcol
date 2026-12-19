"""Media files: exact keeping of the original bytes, decoding through the libraries, refusal of outside references."""
import base64
import importlib.util
import os
import sys
import tempfile
import unittest

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from vcol import gsrvq, media  # noqa: E402

from vcol import _native  # noqa: E402

BUILT = _native.find("_gsrvq", "_v4") is not None


def have(*mods):
    return all(importlib.util.find_spec(m) for m in mods)


def picture(c=3):
    y, x = np.mgrid[0:48, 0:64]
    return np.stack([(x * 4) % 256, (y * 5) % 256, (x + y) % 256, x % 256][:c], axis=-1).astype(np.uint8)


def svg(body="", head='width="20" height="10"'):
    return ('<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" %s>%s</svg>' % (head, body)).encode()


@unittest.skipUnless(BUILT, "codec library not built (make gs)")
class Container(unittest.TestCase):
    def test_exact_bytes_and_detection(self):
        for name, data in (("raw", b""), ("raw", os.urandom(5000)), ("svg", svg("<rect/>" * 500)), ("png", b"\x89PNG\r\n\x1a\n" + bytes(99))):
            box = media.pack(data)
            self.assertEqual(media.unpack(box), (data, name))
            self.assertEqual(media.info(box)["format"], name)
        self.assertLess(len(media.pack(svg("<rect/>" * 500))), 200)

    def test_damage(self):
        box = media.pack(svg("<rect/>" * 100))
        for bad in (b"", box[:20], box[:-1], box[:13] + bytes([box[13] ^ 1]) + box[14:]):
            with self.assertRaises(ValueError):
                media.unpack(bad)
        with self.assertRaises(ValueError):
            media.unpack(box, limit=10)


@unittest.skipUnless(have("PIL"), "Pillow not installed")
class Images(unittest.TestCase):
    def test_lossless_formats(self):
        for fmt in ("png", "bmp", "tiff", "webp"):
            a = picture()
            data = media.encode(a, fmt, lossless=fmt == "webp")
            self.assertEqual(media.detect(data), fmt)
            np.testing.assert_array_equal(media.decode(data)["array"], a)

    def test_lossy_formats(self):
        for fmt in ("jpeg", "webp", "avif"):
            data = media.encode(picture(), fmt, quality=90)
            got = media.decode(data)
            self.assertEqual((got["format"], got["array"].shape), (fmt, (48, 64, 3)))

    def test_bad_image(self):
        with self.assertRaises(ValueError):
            media.decode(media.encode(picture(), "png")[:60])
        with self.assertRaises(ValueError):
            media.decode(media.encode(picture(), "png"), max_bytes=100)


@unittest.skipUnless(have("PIL", "resvg_py"), "resvg-py not installed")
class Svg(unittest.TestCase):
    def test_render(self):
        got = media.decode(svg('<rect width="20" height="10" fill="#ff0000"/>'))
        self.assertEqual(got["array"].shape[:2], (10, 20))
        self.assertEqual(tuple(got["array"][5, 5][:3]), (255, 0, 0))

    def test_inside_references_pass(self):
        png = base64.b64encode(media.encode(picture(), "png")).decode()
        media.decode(svg('<defs><linearGradient id="g"/></defs><rect fill="url(#g)" width="5" height="5"/>'
                         '<image width="5" height="5" href="data:image/png;base64,%s"/>' % png))

    def test_outside_references_are_refused(self):
        with tempfile.TemporaryDirectory(dir=os.environ.get("TMPDIR")) as d:
            secret = os.path.join(d, "s.png")
            with open(secret, "wb") as f:
                f.write(media.encode(picture(), "png"))
            bad = [svg('<image width="8" height="8" %s="%s"/>' % (attr, ref))
                   for attr in ("href", "xlink:href") for ref in (secret, "file://" + secret, "s.png", "&#47;etc/x.png",
                                                                  "data:image/svg+xml;base64,AAAA", "http://example.invalid/x.png")]
            bad += [svg('<style>@import "x.css";</style>'), svg('<rect style="fill:url(x.svg#a)"/>'), svg('<rect fill="url(/x#a)"/>'),
                    b'<!DOCTYPE svg [<!ENTITY a "b">]>' + svg(), svg().decode().encode("utf-16"), svg(head='width="100000" height="100000"')]
            for data in bad:
                with self.subTest(data=data[:120]), self.assertRaises(ValueError):
                    media.decode(data, "svg")


@unittest.skipUnless(have("soundfile"), "soundfile not installed")
class Audio(unittest.TestCase):
    def test_formats(self):
        a = (8000 * np.sin(np.arange(48000) / 9.0)).astype(np.int16)
        for fmt in ("wav", "flac", "aiff"):
            data = media.encode(a, fmt, rate=48000)
            got = media.decode(data)
            self.assertEqual((media.detect(data), got["rate"]), (fmt, 48000))
            np.testing.assert_array_equal(got["array"], a)
        for fmt in ("mp3", "ogg", "opus"):
            data = media.encode(a, fmt, rate=48000)
            self.assertEqual(media.detect(data), fmt)
            self.assertGreater(len(media.decode(data)["array"]), 40000)


@unittest.skipUnless(have("av"), "PyAV not installed")
class Video(unittest.TestCase):
    def test_containers(self):
        frames = np.stack([np.roll(picture(), i, axis=1) for i in range(6)])
        for fmt in ("mp4", "mkv", "webm", "mov", "avi"):
            data = media.encode(frames, fmt)
            with self.subTest(fmt=fmt):
                self.assertEqual(media.detect(data), fmt)
                self.assertEqual(media.decode(data)["frames"].shape, frames.shape)

    def test_lossless_and_limits(self):
        frames = np.stack([np.roll(picture(), i, axis=1) for i in range(6)])
        data = media.encode(frames, "mkv", lossless=True)
        np.testing.assert_array_equal(media.decode(data)["frames"], frames)
        with self.assertRaises(ValueError):
            media.decode(data, max_bytes=1000)
        with self.assertRaises(ValueError):
            media.decode(b"\x1a\x45\xdf\xa3" + bytes(100), "mkv")


if __name__ == "__main__":
    unittest.main()
