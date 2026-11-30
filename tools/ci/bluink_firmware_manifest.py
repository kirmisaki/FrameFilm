"""Publish blu-ink serial/OTA assets from a single built firmware image."""
import argparse
import hashlib
import json
import re
import shutil
import struct
from pathlib import Path

PROJECT = 'blu_ink'
MODEL = 'blu_ink'
VARIANT = 'n4r2'
MIB = 1024 * 1024
FLASH_BYTES = 4 * MIB
PSRAM_BYTES = 2 * MIB
PSRAM_BUS = 'quad'
OTA_MAX = 1536 * 1024
SCREEN = 'e6-3.70-720x480'
PANEL_ID = 2
WIDTH = 720
HEIGHT = 480
APP_OFFSET = 0x30000
OTA_ASSET = 'blu_ink-ota.bin'
FLASH_ASSET = 'blu_ink-flash.bin'
MANIFEST = 'framefilm-bluink-firmware.json'


def text(raw):
    end = raw.find(b'\0')
    if end < 1:
        raise ValueError('Firmware descriptor string is missing or unterminated')
    return raw[:end].decode('ascii')


def inspect_app(image):
    if len(image) < 352:
        raise ValueError('Truncated app image')
    if image[0] != 0xe9 or struct.unpack_from('<H', image, 12)[0] != 9:
        raise ValueError('Expected an ESP32-S3 app image')
    if struct.unpack_from('<I', image, 32)[0] != 0xabcd5432:
        raise ValueError('Missing ESP app descriptor; merged images are not OTA inputs')
    if text(image[80:112]) != PROJECT:
        raise ValueError('Firmware project is not blu-ink')
    elf = image[176:208]
    if not any(elf):
        raise ValueError('ELF fingerprint is missing')
    version = text(image[48:80])
    return {'version': version, 'elfSha256': elf.hex(),
            'size': len(image), 'sha256': hashlib.sha256(image).hexdigest()}


def inspect_flash(image, app):
    if len(image) > FLASH_BYTES:
        raise ValueError('Flash image exceeds the 4 MB hardware capacity')
    if len(image) < APP_OFFSET + len(app) or image[APP_OFFSET:APP_OFFSET + len(app)] != app:
        raise ValueError('Flash image does not contain the matching app image at 0x30000')
    if image[0x8000:0x8002] != b'\xaa\x50':
        raise ValueError('Flash image has no partition table at 0x8000')
    return {'size': len(image), 'sha256': hashlib.sha256(image).hexdigest()}


def generate(app_path, flash_path, output, version):
    if not re.fullmatch(r'\d+\.\d+\.\d+(?:\.\d+)?', version):
        raise ValueError('Release version must look like 2026.11.30.1')

    app_path, flash_path, output = Path(app_path), Path(flash_path), Path(output)
    if not app_path.is_file() or not flash_path.is_file():
        raise ValueError('Both the OTA app image and the merged flash image are required')

    app = app_path.read_bytes()
    app_item = inspect_app(app)
    if app_item['size'] > OTA_MAX:
        raise ValueError('App image exceeds the 1536K OTA slot')
    flash_item = inspect_flash(flash_path.read_bytes(), app)

    entry = {
        'variant': VARIANT,
        'flashBytes': FLASH_BYTES,
        'psramBytes': PSRAM_BYTES,
        'psramBus': PSRAM_BUS,
        'screen': SCREEN,
        'panelId': PANEL_ID,
        'width': WIDTH,
        'height': HEIGHT,
        'ota': {'asset': OTA_ASSET, **app_item},
        'flash': {'asset': FLASH_ASSET, **flash_item},
    }

    output.mkdir(parents=True, exist_ok=True)
    for name, source in ((OTA_ASSET, app_path), (FLASH_ASSET, flash_path)):
        destination = output / name
        if source.resolve() != destination.resolve():
            shutil.copyfile(source, destination)

    manifest = {'schemaVersion': 1, 'project': PROJECT, 'model': MODEL,
                'release': version, 'firmwares': [entry]}
    path = output / MANIFEST
    temporary = path.with_suffix('.json.tmp')
    temporary.write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    temporary.replace(path)
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--app', type=Path, required=True)
    parser.add_argument('--flash', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--version', required=True)
    args = parser.parse_args()
    result = generate(args.app, args.flash, args.output, args.version)
    print(json.dumps(result, ensure_ascii=False, indent=2))


if __name__ == '__main__':
    main()
