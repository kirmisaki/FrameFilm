import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

import forfilm_firmware_mirror as mirror


def release(tag, published, files, prerelease=False):
    return {
        'tag_name': tag, 'published_at': published, 'draft': False, 'prerelease': prerelease,
        'assets': [
            {'id': index, 'name': name, 'size': len(name),
             'digest': 'sha256:' + hashlib.sha256(name.encode()).hexdigest()}
            for index, name in enumerate(sorted(files), start=1)
        ],
    }


class FirmwareMirrorTest(unittest.TestCase):
    def test_catalog_contains_the_matching_downloads_for_each_channel(self):
        ark = release('ark-2026.11.09.1', '2026-11-09T00:00:00Z',
                      mirror.ARK_FILES | mirror.INK_FILES | {'app.apk'})
        ci = release(mirror.ARK_CI_TAG, '2026-11-10T00:00:00Z',
                     mirror.ARK_FILES | mirror.INK_FILES, prerelease=True)
        flash = 'frame_film_pro_n4r2_e6-3.70-720x480-flash.bin'
        ota = flash.replace('-flash.bin', '-ota.bin')
        still_manifest = 'framefilm-classic-firmware-still.json'
        still_flash = 'frame_film_still_n16r8_e6-7.09-1200x1600-flash.bin'
        still_ota = still_flash.replace('-flash.bin', '-ota.bin')
        classic = release('frame-film-v2026.11.07.1', '2026-11-07T00:00:00Z',
                          {mirror.CLASSIC_MANIFEST, still_manifest, flash, ota, still_flash, still_ota})
        bluink = release('blu-ink-v0.1.0', '2026-11-30T00:00:00Z',
                         {mirror.BLUINK_MANIFEST, mirror.BLUINK_FLASH, mirror.BLUINK_OTA})
        classic_ci = release(mirror.CLASSIC_CI_TAG, '2026-12-01T00:00:00Z',
                             {mirror.CLASSIC_MANIFEST, still_manifest, flash, ota, still_flash, still_ota},
                             prerelease=True)
        bluink_ci = release(mirror.BLUINK_CI_TAG, '2026-12-01T00:00:00Z',
                            {mirror.BLUINK_MANIFEST, mirror.BLUINK_FLASH, mirror.BLUINK_OTA},
                            prerelease=True)
        with TemporaryDirectory() as temporary, \
                patch.object(mirror, 'get_release_json',
                             side_effect=[[ci, classic, ark, bluink], ci, classic_ci, bluink_ci]), \
                patch.object(mirror, 'download_asset', side_effect=lambda tag, asset: asset['name'].encode()):
            output = Path(temporary)
            mirror.build_mirror(output)
            catalog = json.loads((output / 'catalog.json').read_text(encoding='utf-8'))
            self.assertEqual(catalog['inkFormal']['tag_name'], ark['tag_name'])
            self.assertEqual(catalog['inkCi']['tag_name'], ci['tag_name'])
            for key, expected in [('arkFormal', ark), ('arkCi', ci),
                                  ('classicFormal', classic), ('classicCi', classic_ci),
                                  ('bluinkFormal', bluink), ('bluinkCi', bluink_ci)]:
                self.assertEqual(catalog[key]['tag_name'], expected['tag_name'])
                for asset in catalog[key]['assets']:
                    file = output / expected['tag_name'] / asset['name']
                    if key in ('classicFormal', 'classicCi', 'bluinkFormal', 'bluinkCi') and asset['name'].endswith('-ota.bin'):
                        self.assertFalse(file.exists())
                    else:
                        self.assertEqual(file.read_bytes(), asset['name'].encode())
            self.assertTrue((output / classic['tag_name'] / still_manifest).exists())
            self.assertTrue((output / classic['tag_name'] / still_flash).exists())
            self.assertFalse((output / classic['tag_name'] / still_ota).exists())
            self.assertFalse((output / ark['tag_name'] / 'app.apk').exists())
            for name in mirror.INK_FILES:
                self.assertEqual((output / ark['tag_name'] / name).read_bytes(), name.encode())

    def test_channels_without_ink_assets_are_skipped(self):
        ark = release('ark-2026.11.09.1', '2026-11-09T00:00:00Z', mirror.ARK_FILES)
        ci = release(mirror.ARK_CI_TAG, '2026-11-10T00:00:00Z', mirror.ARK_FILES, prerelease=True)
        with TemporaryDirectory() as temporary, \
                patch.object(mirror, 'get_release_json', side_effect=[[ci, ark], ci]), \
                patch.object(mirror, 'get_release_by_tag', return_value=None), \
                patch.object(mirror, 'download_asset', side_effect=lambda tag, asset: asset['name'].encode()):
            output = Path(temporary)
            mirror.build_mirror(output)
            catalog = json.loads((output / 'catalog.json').read_text(encoding='utf-8'))
            self.assertEqual(catalog['arkFormal']['tag_name'], ark['tag_name'])
            self.assertIsNone(catalog['inkFormal'])
            self.assertIsNone(catalog['inkCi'])

    def test_bad_bytes_prevent_new_catalog(self):
        ark = release('ark-2026.11.09.1', '2026-11-09T00:00:00Z', mirror.ARK_FILES)
        with TemporaryDirectory() as temporary, \
                patch.object(mirror, 'get_release_json', return_value=[ark]), \
                patch.object(mirror, 'download_asset', side_effect=lambda tag, asset: b'X' * asset['size']):
            output = Path(temporary)
            with self.assertRaisesRegex(ValueError, 'failed size or SHA-256 verification'):
                mirror.build_mirror(output)
            self.assertFalse((output / 'catalog.json').exists())


if __name__ == '__main__':
    unittest.main()
