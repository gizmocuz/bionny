"""Build the sketch with the Arduino IDE's tools and upload it.

usage:
    python upload.py                         build only
    python upload.py --usb COM3              upload by cable (hold BOOT)
    python upload.py --ota                   upload over WiFi
    python upload.py --ota 192.168.1.50      ... to a given address

The OTA password is taken from secrets.h and is never printed; values from that
file are masked in all captured output.
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

FQBN = "esp32:esp32:esp32:PartitionScheme=min_spiffs"
HOSTNAME = "bionny-poller"  # unless secrets.h sets DEVICE_HOSTNAME

SKETCH = Path(__file__).resolve().parent
BUILD = Path(tempfile.gettempdir()) / "bionny-build"  # binaries contain secrets
LOCAL = Path(os.environ["LOCALAPPDATA"])
CLI = LOCAL / "Programs/Arduino IDE/resources/app/lib/backend/resources/arduino-cli.exe"
CLI_CONFIG = Path.home() / ".arduinoIDE/arduino-cli.yaml"
ESP32 = LOCAL / "Arduino15/packages/esp32"
DEFINE = re.compile(r'^\s*#define\s+(\w+)\s+"((?:\\.|[^"\\])*)"', re.M)


def newest(folder: Path) -> Path:
    def version(path: Path) -> list[int]:
        return [int(n) for n in re.findall(r"\d+", path.name)]

    found = sorted((p for p in folder.glob("*") if p.is_dir()), key=version)
    if not found:
        sys.exit(f"nothing installed in {folder}")
    return found[-1]


def secrets() -> dict[str, str]:
    path = SKETCH / "secrets.h"
    if not path.exists():
        return {}
    text = path.read_text(encoding="utf-8", errors="replace")
    return {name: re.sub(r"\\(.)", r"\1", value) for name, value in DEFINE.findall(text)}


def masked(text: str, values: dict[str, str]) -> str:
    private = {v for n, v in values.items() if re.search("SSID|PASSWORD|USER", n)}
    for value in sorted(private, key=len, reverse=True):
        if len(value) >= 3:
            text = text.replace(value, "***")
    return text


def run_masked(command: list[str], values: dict[str, str]) -> None:
    result = subprocess.run(command, capture_output=True, text=True, errors="replace")
    output = result.stdout + result.stderr
    if result.returncode and "secrets.h" in output:
        # compiler messages quote the offending line: show only where it is
        places = sorted(set(re.findall(r"secrets\.h:(\d+)", output)))
        sys.exit(f"error in secrets.h, line {', '.join(places) or 'unknown'} (details hidden)")
    print(masked(output, values).rstrip())
    if result.returncode:
        sys.exit(result.returncode)


def build(values: dict[str, str]) -> None:
    command = [str(CLI)]
    if CLI_CONFIG.exists():
        command += ["--config-file", str(CLI_CONFIG)]
    command += ["compile", "--fqbn", FQBN, "--build-path", str(BUILD), str(SKETCH)]
    run_masked(command, values)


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


def upload_ota(host: str, values: dict[str, str]) -> None:
    password = values.get("OTA_PASSWORD", "")
    if not password:
        sys.exit("OTA_PASSWORD is not set in secrets.h")
    espota = newest(ESP32 / "hardware/esp32") / "tools/espota.py"
    run_masked(
        [sys.executable, str(espota), "-i", host, "-p", "3232", f"--auth={password}",
         "-f", str(BUILD / "Bionny.ino.bin")],
        values,
    )
    print("OTA upload finished")


def main() -> None:
    sys.stdout.reconfigure(errors="backslashreplace")
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    target = parser.add_mutually_exclusive_group()
    target.add_argument("--usb", metavar="PORT")
    target.add_argument("--ota", metavar="HOST", nargs="?", const="")
    args = parser.parse_args()

    values = secrets()
    build(values)
    if args.usb:
        upload_usb(args.usb)
    elif args.ota is not None:
        name = values.get("DEVICE_HOSTNAME", HOSTNAME)
        upload_ota(args.ota or f"{name}.local", values)


if __name__ == "__main__":
    main()
