"""Prepare web assets for ESPAsyncWebServer without modifying the source tree."""
import gzip
from pathlib import Path
import shutil

Import("env")


def pack_ui(source, target):
    target.mkdir(parents=True, exist_ok=True)
    expected = set()
    for path in source.rglob("*"):
        if not path.is_file():
            continue
        dest = target / path.relative_to(source)
        dest.parent.mkdir(parents=True, exist_ok=True)
        # Keep extensionless routes compatible with older firmware, which
        # checks LittleFS.exists("/page.html") before serving a page.
        if path.suffix in {".js", ".css", ".svg", ".json"} or path.name == "index.html":
            dest = dest.with_name(dest.name + ".gz")
            data = gzip.compress(path.read_text(encoding="utf-8").encode("utf-8"), compresslevel=9, mtime=0)
            if not dest.exists() or dest.read_bytes() != data:
                dest.write_bytes(data)
        else:
            shutil.copyfile(path, dest)
        expected.add(dest)
    for path in target.rglob("*"):
        if path.is_file() and path not in expected:
            path.unlink()
    print("LittleFS payload: %d bytes" % sum(p.stat().st_size for p in expected))


if {"buildfs", "uploadfs", "uploadfsota"}.intersection(COMMAND_LINE_TARGETS):
    output = Path(env.subst("$BUILD_DIR")) / "webui"
    pack_ui(Path(env.subst("$PROJECT_DATA_DIR")), output)
    env.Replace(PROJECT_DATA_DIR=str(output))
