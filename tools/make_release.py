"""Build dist/Komplete-Kontrol-M32.zip: one folder holding everything the MPC needs, plus the license."""
import pathlib
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
FOLDER = "Komplete Kontrol M32"
FILES = [
    ("kompleteKontrolM32.ini", 0o644),
    ("kompleteKontrolM32.lua", 0o644),
    ("kompleteKontrolM32Controls.ini", 0o644),
    ("kompleteKontrolM32Controls.lua", 0o644),
    ("helper/out/libm32launch.so", 0o644),
    ("helper/out/m32helper", 0o755),
    ("helper/out/libm32launch64.so", 0o644),
    ("helper/out/m32helper64", 0o755),
    ("LICENSE", 0o644),
]

out = ROOT / "dist" / "Komplete-Kontrol-M32.zip"
out.parent.mkdir(exist_ok=True)
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as zf:
    for rel, mode in FILES:
        src = ROOT / rel
        info = zipfile.ZipInfo(f"{FOLDER}/{src.name}", date_time=(2026, 1, 1, 0, 0, 0))
        info.external_attr = (0o100000 | mode) << 16
        info.compress_type = zipfile.ZIP_DEFLATED
        zf.writestr(info, src.read_bytes())
print(out)
