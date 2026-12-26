"""Build the release zips in dist/, one for each MPC generation, in Open MPC's format for controller scripts with a program.

  python tools/make_release.py 1.5.0 --packager ../mpc-vst-plugins

--packager is a checkout of https://github.com/open-mpc/mpc-vst-plugins. Its tools/release_devices.py adds the installer, checks the
files and writes the zip.
"""
import argparse
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
FOLDER = "Komplete-Kontrol-M32"
FILES = ["kompleteKontrolM32.ini", "kompleteKontrolM32.lua", "kompleteKontrolM32Controls.ini", "kompleteKontrolM32Controls.lua", "LICENSE"]
GENERATIONS = [["libm32launch.so", "m32helper"], ["libm32launch64.so", "m32helper64"]]

ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument("version")
ap.add_argument("--packager", required=True, type=pathlib.Path)
args = ap.parse_args()

for programs in GENERATIONS:
    with tempfile.TemporaryDirectory() as tmp:
        folder = pathlib.Path(tmp) / FOLDER
        folder.mkdir()
        for name in FILES:
            shutil.copy(ROOT / name, folder)
        for name in programs:
            shutil.copy(ROOT / "helper" / "out" / name, folder)
        subprocess.run([
            sys.executable, str(args.packager / "tools" / "release_devices.py"), "--dir", str(folder),
            "--id", "komplete-kontrol-m32", "--name", "Komplete Kontrol M32", "--version", args.version,
            "--repo", "anthonytheinventor/m32-mpc", "--license", "MIT",
            "--about", "Use a Native Instruments Komplete Kontrol M32 as a full controller, with its own screen.",
            "--requires", "A Native Instruments Komplete Kontrol M32, connected by USB.",
            "-o", str(ROOT / "dist"),
        ], check=True)
