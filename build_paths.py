"""Use relative source locations in compiler-generated log messages."""
from pathlib import Path
import re
import sys


def check_image(path):
    if re.search(rb"(?:[a-z]:[\\/](?:users|documents and settings)[\\/]|/(?:home|Users)/)",
                 path.read_bytes(), re.I):
        raise ValueError(f"Local user directory in {path.name}")


if __name__ == "__main__":
    check_image(Path(sys.argv[1]))
else:
    Import("env")
    framework = Path(env.PioPlatform().get_package_dir("framework-arduinoespressif32"))
    project = Path(env.subst("$PROJECT_DIR"))
    for folder, label in ((framework, "esp32"), (project, ".")):
        for prefix in sorted({str(folder), folder.as_posix()}):
            env.Append(CCFLAGS=[f"-fmacro-prefix-map={prefix}={label}"])
