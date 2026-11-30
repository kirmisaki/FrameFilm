"""Focused blu-ink app/flash-to-release-manifest contracts; no device access."""
import json
import struct
import tempfile
import unittest
from pathlib import Path

import bluink_firmware_manifest as m


def app_image(version=b'0.1.0\0', project=b'blu_ink\0'):
    value = bytearray(512)
    value[0] = 0xe9
    struct.pack_into('<H', value, 12, 9)
    struct.pack_into('<I', value, 32, 0xabcd5432)
    value[48:48 + len(version)] = version
    value[80:80 + len(project)] = project
    value[176:208] = bytes(range(1, 33))
    return value


def flash_image(app):
    value = bytearray(m.APP_OFFSET + len(app))
    value[0:len(app)] = app
    value[0x8000:0x8002] = b'\xaa\x50'
    value[m.APP_OFFSET:] = app
    return value


def build_tree(root):
    root.mkdir(parents=True)
    app = app_image()
    (root / 'blu_ink.bin').write_bytes(app)
    (root / 'blu_ink-flash.bin').write_bytes(flash_image(app))
    return root


class ManifestTest(unittest.TestCase):
    def test_metadata_assets_and_idempotence(self):
        with tempfile.TemporaryDirectory() as folder:
            root = build_tree(Path(folder) / 'input')
            out = Path(folder) / 'release'
            first = m.generate(root / 'blu_ink.bin', root / 'blu_ink-flash.bin', out, '0.1.0')
            self.assertEqual(first, m.generate(root / 'blu_ink.bin', root / 'blu_ink-flash.bin', out, '0.1.0'))
            self.assertEqual(first['project'], 'blu_ink')
            self.assertEqual(first['model'], 'blu_ink')
            self.assertEqual(len(first['firmwares']), 1)
            item = first['firmwares'][0]
            self.assertEqual(item['variant'], 'n4r2')
            self.assertEqual(item['flashBytes'], 4 * 1024 * 1024)
            self.assertEqual(item['psramBytes'], 2 * 1024 * 1024)
            self.assertEqual(item['psramBus'], 'quad')
            self.assertEqual((item['panelId'], item['width'], item['height']), (2, 720, 480))
            self.assertEqual(m.inspect_app((out / 'blu_ink-ota.bin').read_bytes()),
                             {k: item['ota'][k] for k in ('version', 'elfSha256', 'size', 'sha256')})
            self.assertEqual((out / 'blu_ink-flash.bin').read_bytes()[m.APP_OFFSET:],
                             (out / 'blu_ink-ota.bin').read_bytes())
            self.assertEqual(json.loads((out / m.MANIFEST).read_text()), first)

    def test_invalid_inputs_fail_before_publishing(self):
        with tempfile.TemporaryDirectory() as folder:
            root = build_tree(Path(folder) / 'input')
            out = Path(folder) / 'release'
            with self.assertRaises(ValueError):
                m.generate(root / 'blu_ink.bin', root / 'blu_ink-flash.bin', out, 'not-a-version')
            self.assertFalse(out.exists())

            wrong = root / 'blu_ink.bin'
            wrong.write_bytes(app_image(project=b'frame_film\0'))
            with self.assertRaises(ValueError):
                m.generate(wrong, root / 'blu_ink-flash.bin', out, '0.1.0')
            self.assertFalse(out.exists())

    def test_mismatched_flash_and_oversized_app_are_rejected(self):
        with tempfile.TemporaryDirectory() as folder:
            root = build_tree(Path(folder) / 'input')
            flash = root / 'blu_ink-flash.bin'
            value = bytearray(flash.read_bytes())
            value[0x8000:0x8002] = b'\x00\x00'
            flash.write_bytes(value)
            with self.assertRaises(ValueError):
                m.generate(root / 'blu_ink.bin', flash, Path(folder) / 'out', '0.1.0')

            root = build_tree(Path(folder) / 'input2')
            app = root / 'blu_ink.bin'
            oversized = bytearray(app.read_bytes()) + bytes(m.OTA_MAX)
            self.assertGreater(len(oversized), m.OTA_MAX)
            app.write_bytes(oversized)
            with self.assertRaises(ValueError):
                m.generate(app, root / 'blu_ink-flash.bin', Path(folder) / 'out2', '0.1.0')

    def test_app_descriptor_contract(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'app.bin'
            mutations = [(0, 0), (12, 0), (32, 0), (80, ord('x'))]
            for offset, value in mutations:
                with self.subTest(offset=offset):
                    data = app_image()
                    data[offset] = value
                    path.write_bytes(data)
                    with self.assertRaises(ValueError):
                        m.inspect_app(path.read_bytes())
            with self.subTest(offset=176):
                data = app_image()
                data[176:208] = bytes(32)
                path.write_bytes(data)
                with self.assertRaises(ValueError):
                    m.inspect_app(path.read_bytes())


if __name__ == '__main__':
    unittest.main()
