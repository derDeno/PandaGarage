"""Collect the license documents from a clean PlatformIO HW-2 build."""
import argparse
import json
from pathlib import Path
import shutil
from zipfile import ZIP_DEFLATED, ZipFile

PROJECT = Path(__file__).resolve().parent


def read(path):
    return path.read_text(encoding="utf-8").strip()


def library_sources(output, framework, libraries):
    # Only third-party package sources go here. The application and relinkable
    # Core archive are distributed in the corresponding release tag.
    with ZipFile(output / "LGPL-SOURCES.zip", "w", ZIP_DEFLATED) as archive:
        def include(root, path):
            if path.is_symlink() or not path.is_file() or not path.resolve().is_relative_to(root.resolve()):
                raise ValueError(f"Unexpected library source: {path}")
            archive.write(path, path.relative_to(root.parent).as_posix())

        def sources(root, folder):
            if not folder.is_dir():
                raise ValueError(f"Missing library sources: {folder}")
            for path in sorted(folder.rglob("*")):
                if not path.is_dir():
                    include(root, path)

        for name in ("AsyncTCP", "ESPAsyncWebServer"):
            root = libraries / name
            sources(root, root / "src")
            for file in ("LICENSE", "library.json", "library.properties"):
                include(root, root / file)
        for file in ("package.json", "CMakeLists.txt", "Kconfig.projbuild", "boards.txt"):
            include(framework, framework / file)
        sources(framework, framework / "cores/esp32")
        sources(framework, framework / "variants/esp32s3")
        used = {p.stem[3:] for p in (PROJECT / ".pio/build/HW-2").glob("lib*/lib*.a")}
        if not {"Preferences", "WiFi", "LittleFS"}.issubset(used):
            raise ValueError("Build the HW-2 firmware before collecting library sources")
        for library in sorted((framework / "libraries").iterdir()):
            if library.name in used:
                sources(framework, library / "src")
                include(framework, library / "library.properties")
        archive.write(output / "THIRD-PARTY-NOTICES.txt", "THIRD-PARTY-NOTICES.txt")


def package(output, gpl, lgpl, packages):
    framework = packages / "framework-arduinoespressif32/package.json"
    version = json.loads(read(framework))["version"]
    sections = [
        "PandaGarage HW-2 | PlatformIO dependency notices",
        "Arduino-ESP32 " + version + " (LGPL 2.1 or later)\n"
        "https://github.com/espressif/arduino-esp32\n"
        "AsyncTCP and ESPAsyncWebServer are used under LGPL 3.0.\n"
        "https://github.com/ESP32Async/AsyncTCP\n"
        "https://github.com/ESP32Async/ESPAsyncWebServer",
        "To relink, start with the source from the matching PandaGarage release "
        "tag, including lib/PandaHCP. Use PlatformIO Core 6.2.0 in a separate "
        "workspace and run pio run -e HW-2 to install dependencies. "
        "LGPL-SOURCES.zip contains the library sources. Apply your edits to "
        "AsyncTCP or ESPAsyncWebServer under .pio/libdeps/HW-2, or to the "
        "Arduino sources under the PlatformIO packages/framework-arduinoespressif32 "
        "directory. Rebuild with pio run -e HW-2 and install the resulting "
        ".pio/build/HW-2/firmware.bin using Settings > Update.",
    ]
    for path, title, number in [(gpl, "GNU GENERAL PUBLIC LICENSE", "Version 3,"),
                                (lgpl, "GNU LESSER GENERAL PUBLIC LICENSE", "Version 2.1,")]:
        terms = read(path)
        if title not in terms[:120] or number not in terms[:120]:
            raise ValueError(f"Check license text in {path}")
        sections.append(terms)
    libraries = PROJECT / ".pio/libdeps/HW-2"
    for folder in sorted(libraries.iterdir()):
        if not folder.is_dir():
            continue
        meta = json.loads(read(folder / ".piopm"))
        files = sorted(f for f in folder.iterdir() if f.is_file() and
                       f.stem.lower() in {"license", "licence", "copying", "notice"})
        if not files:
            raise ValueError(f"Review missing license in {folder.name}")
        sections.append(f"{meta['spec']['owner']}/{meta['name']} {meta['version']}")
        sections.extend(read(f) for f in files)
    output.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(PROJECT / "LICENSE", output / "PandaGarage-LICENSE.txt")
    shutil.copyfile(PROJECT / "lib/PandaHCP/LICENSE", output / "PandaHCP-LICENSE.txt")
    (output / "THIRD-PARTY-NOTICES.txt").write_text(
        "\n\n".join(sections) + "\n", encoding="utf-8", newline="\n")
    library_sources(output, framework.parent, libraries)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--gpl3", type=Path, default=Path("/usr/share/common-licenses/GPL-3"))
    parser.add_argument("--lgpl21", type=Path, default=Path("/usr/share/common-licenses/LGPL-2.1"))
    parser.add_argument("--packages", type=Path, default=Path.home() / ".platformio/packages")
    args = parser.parse_args()
    package(args.output, args.gpl3, args.lgpl21, args.packages)
