"""Build the sketch with the Arduino IDE's tools and upload it.

usage:
    python upload.py                         build only
    python upload.py --usb COM3              upload by cable (hold BOOT)
    python upload.py --ota                   upload over WiFi to bionny-poller.local
    python upload.py --ota 192.168.1.50      ... to another name or address

Uploading over WiFi needs the poller's device password. Put it in a file
ota_password.txt next to this script (git ignores it): one line, either just the
password or  #define OTA_PASSWORD "password"  as older versions had it. It is
never printed.
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

FQBN = "esp32:esp32:esp32:PartitionScheme=min_spiffs"
HOST = "bionny-poller.local"

SKETCH = Path(__file__).resolve().parent
PASSWORD_FILE = SKETCH / "ota_password.txt"
BUILD = Path(tempfile.gettempdir()) / "bionny-build"
LOCAL = Path(os.environ["LOCALAPPDATA"])
CLI = LOCAL / "Programs/Arduino IDE/resources/app/lib/backend/resources/arduino-cli.exe"
CLI_CONFIG = Path.home() / ".arduinoIDE/arduino-cli.yaml"
ESP32 = LOCAL / "Arduino15/packages/esp32"


def newest(folder: Path) -> Path:
    def version(path: Path) -> list[int]:
        return [int(n) for n in re.findall(r"\d+", path.name)]

    found = sorted((p for p in folder.glob("*") if p.is_dir()), key=version)
    if not found:
        sys.exit(f"nothing installed in {folder}")
    return found[-1]


def device_password() -> str:
    if not PASSWORD_FILE.exists():
        sys.exit(f"{PASSWORD_FILE.name} is missing: put the device password in it")
    # Notepad may add a byte order mark and a line end.
    password = PASSWORD_FILE.read_text(encoding="utf-8-sig", errors="replace").strip("\r\n")
    if "\n" not in password and password.lstrip().startswith("#define"):
        line = re.fullmatch(r'\s*#define\s+OTA_PASSWORD\s+"((?:[^"\\]|\\["\\])*)"\s*(?://.*)?',
                            password)
        if not line:
            sys.exit(f'{PASSWORD_FILE.name}: expected  #define OTA_PASSWORD "password"')
        password = re.sub(r"\\(.)", r"\1", line.group(1))
    if not password or "\n" in password:
        sys.exit(f"{PASSWORD_FILE.name} must hold the password on a single line")
    return password


def build() -> None:
    command = [str(CLI)]
    if CLI_CONFIG.exists():
        command += ["--config-file", str(CLI_CONFIG)]
    command += ["compile", "--fqbn", FQBN, "--build-path", str(BUILD), str(SKETCH)]
    if subprocess.run(command).returncode:
        sys.exit("build failed")


def upload_usb(port: str) -> None:
    core = newest(ESP32 / "hardware/esp32")
    esptool = newest(ESP32 / "tools/esptool_py") / "esptool.exe"
    parts = [
        ("0x1000", BUILD / "Bionny.ino.bootloader.bin"),
        ("0x8000", BUILD / "Bionny.ino.partitions.bin"),
        ("0xe000", core / "tools/partitions/boot_app0.bin"),
        ("0x10000", BUILD / "Bionny.ino.bin"),
    ]
    command = [str(esptool), "--chip", "esp32", "--port", port, "--baud", "460800",
               "--connect-attempts", "40", "write-flash", "-z"]
    for offset, path in parts:
        command += [offset, str(path)]
    print("Hold BOOT until it says 'Connected'.", flush=True)
    sys.exit(subprocess.run(command).returncode)


def upload_ota(host: str) -> None:
    password = device_password()
    espota = newest(ESP32 / "hardware/esp32") / "tools/espota.py"
    result = subprocess.run(
        [sys.executable, str(espota), "-i", host, "-p", "3232", f"--auth={password}",
         "-f", str(BUILD / "Bionny.ino.bin")],
        capture_output=True, text=True, errors="replace",
    )
    print((result.stdout + result.stderr).replace(password, "***").rstrip())
    if result.returncode:
        sys.exit("upload failed: is the poller on, and the password in "
                 f"{PASSWORD_FILE.name} the one it has?")
    print("OTA upload finished")


def main() -> None:
    sys.stdout.reconfigure(errors="backslashreplace")
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    target = parser.add_mutually_exclusive_group()
    target.add_argument("--usb", metavar="PORT")
    target.add_argument("--ota", metavar="HOST", nargs="?", const=HOST)
    args = parser.parse_args()

    if args.ota:
        device_password()  # fail before the long build
    build()
    if args.usb:
        upload_usb(args.usb)
    elif args.ota:
        upload_ota(args.ota)


if __name__ == "__main__":
    main()
