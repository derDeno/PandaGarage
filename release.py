"""Verify an HW-2 build and package a single OTA and a full USB installation."""
import gzip
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys

if __package__:
    from .embed_ui import assets, shared_assets
else:
    from embed_ui import assets, shared_assets

TARGET = "HW-2-IDF"
SLOT = 0x370000
PARTS = [(0, "bootloader.bin"), (0x8000, "partitions.bin"),
         (0xe000, "ota_data_initial.bin"), (0x10000, "firmware.bin")]


def validate_layout(table):
    expected = [(1, 2, 0x9000, 0x5000, b"nvs"), (1, 0, 0xe000, 0x2000, b"otadata"),
                (0, 16, 0x10000, SLOT, b"app0"), (0, 17, 0x380000, SLOT, b"app1"),
                (1, 0x83, 0x6f0000, 0x100000, b"logs"), (1, 3, 0x7f0000, 0x10000, b"coredump")]
    for index, row in enumerate(expected):
        magic, kind, subtype, offset, size, label, flags = struct.unpack_from("<HBBII16sI", table, index * 32)
        if magic != 0x50aa or flags or (kind, subtype, offset, size, label.rstrip(b"\0")) != row:
            raise ValueError(f"Unexpected partition at index {index}")
    if table[len(expected)*32:len(expected)*32+2] != b"\xeb\xeb":
        raise ValueError("Unexpected partition count")


def validate_image(app, version):
    if (not 2048 < len(app) <= SLOT or app[0] != 0xe9 or
            app[48:80].rstrip(b"\0") != version.encode("ascii") or
            app[80:112].rstrip(b"\0") != b"pandagarage_hw2"):
        raise ValueError("Wrong firmware version, project or slot size")


def validate_build(out, data, webroot=None):
    validate_layout((out / "partitions.bin").read_bytes())
    version = json.loads((out / "project_description.json").read_text(encoding="utf-8"))["project_version"]
    if not re.fullmatch(r"\d+\.\d+\.\d+(?:-[a-zA-Z0-9.-]+)?", version):
        raise ValueError("Invalid firmware version")
    app = (out / "firmware.bin").read_bytes()
    validate_image(app, version)
    link = (out / "pandagarage_hw2.map").read_text(encoding="utf-8").replace("\\", "/")
    if "prebuilt/libPandaHCP.a(core.o)" not in link:
        raise ValueError("Unexpected controller library")
    if "libderdeno__pandacore.a(" not in link:
        raise ValueError("Expected the PandaCore ESP-IDF component")
    files = [*assets(data), *shared_assets(out.parents[2])]
    if not files:
        raise ValueError("Missing embedded WebUI")
    for url, _, blob in files:
        if blob not in app:
            raise ValueError(f"Missing or stale WebUI asset: {url}")
        if webroot:
            target = webroot / (url[1:] + ".gz")
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(blob)
    return version


def application_from_factory(image):
    # Each ESP image segment has an eight-byte header. The checksum closes
    # the next 16-byte boundary and is followed by the image digest.
    app = memoryview(image)[0x10000:0x10000 + SLOT]
    if len(app) != SLOT or not 1 <= app[1] <= 16 or app[23] != 1:
        raise ValueError("Invalid HW-2 image header")
    pos = 24
    for _ in range(app[1]):
        if pos + 8 > SLOT:
            raise ValueError("Invalid HW-2 image segment")
        pos += 8 + struct.unpack_from("<I", app, pos + 4)[0]
    end = (pos + 16) & ~15
    if end + 32 > SLOT or hashlib.sha256(app[:end]).digest() != app[end:end+32]:
        raise ValueError("Invalid embedded firmware digest")
    return bytes(app[:end+32])


def validate_factory(image, app, version):
    validate_image(app, version)
    if (len(image) != 0x800000 or image[0] != 0xe9 or application_from_factory(image) != app
            or image[0x9000:0x10000].strip(b"\xff") or image[0x10000 + len(app):].strip(b"\xff")):
        raise ValueError("Unexpected factory image or nonempty device data")
    validate_layout(image[0x8000:0x9000])


def image_names(version):
    return f"pandagarage-v{version}-ota.bin", f"pandagarage-v{version}-full.bin"


def package(project, result):
    out = project / ".pio/build" / TARGET
    version = validate_build(out, project / "data")
    for image in ("bootloader.bin", "firmware.bin"):
        subprocess.run([sys.executable, project / "build_paths.py", out / image], check=True)
    result.mkdir(parents=True, exist_ok=False)
    ota_name, full_name = image_names(version)
    ota, full = result / ota_name, result / full_name
    shutil.copyfile(out / "firmware.bin", ota)
    parts = [arg for offset, name in PARTS for arg in (hex(offset), out / name)]
    subprocess.run([sys.executable, "-m", "esptool", "--chip", "esp32s3", "merge_bin",
                    "--fill-flash-size", "8MB", "-o", full, *parts], check=True)
    image = full.read_bytes()
    validate_factory(image, ota.read_bytes(), version)
    for offset, name in PARTS:
        if not image.startswith((out / name).read_bytes(), offset):
            raise ValueError(f"Factory image mismatch: {name}")
    for name, src in (("PandaGarage", "LICENSE"), ("PandaHCP", "lib/PandaHCP/LICENSE")):
        shutil.copyfile(project / src, result / (name + "-LICENSE.txt"))
    sdk = Path(json.loads((out / "project_description.json").read_text(encoding="utf-8"))["idf_path"])
    libs = project / ".pio/libdeps" / TARGET
    licenses = {"ESP-IDF": sdk / "LICENSE", "ArduinoJson": libs / "ArduinoJson/LICENSE.txt",
                "Bosch BME280": libs / "BME280_SensorAPI/LICENSE"}
    components = project / "managed_components"
    for component in ("derdeno__pandacore", "espressif__cjson", "espressif__mqtt",
                      "espressif__mdns", "joltwallet__littlefs"):
        licenses[component] = components / component / "LICENSE"
    licenses["cJSON"] = components / "espressif__cjson/cJSON/LICENSE"
    worker = (project / "data/assets/js/backup-worker.js").read_text(encoding="utf-8")
    notice, end, _ = worker.partition("*/")
    if not end or not notice.startswith("/*! @noble/hashes") or "node-forge" not in notice:
        raise ValueError("Missing WebUI crypto notices")
    texts = [name + "\n" + path.read_text(encoding="utf-8") for name, path in licenses.items()]
    texts.append(notice[3:].strip() + "\n")
    renderer = components / "derdeno__pandacore/web/shared/release-notes.js"
    markdown, end, _ = renderer.read_text(encoding="utf-8").partition("*/")
    if not end or not markdown.startswith("/*! markdown-it"):
        raise ValueError("Missing Markdown renderer notice")
    texts.append(markdown[3:].strip() + "\n")
    (result / "THIRD-PARTY-NOTICES.txt").write_text("\n".join(texts), encoding="utf-8", newline="\n")
    sums = "".join(f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n"
                   for p in sorted(result.iterdir()))
    # Keep DOS carriage returns out of filenames when checked with sha256sum.
    (result / "SHA256SUMS.txt").write_text(sums, encoding="utf-8", newline="\n")
    print(f"Verified HW-2 {version} release files in {result}")


if __name__ == "__main__":
    package(Path(__file__).resolve().parent, Path("release-assets"))
