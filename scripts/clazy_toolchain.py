"""Use the same official Windows Clazy distribution in Git hooks and CI."""

import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from urllib.request import urlopen


VERSION = "21.0.0-0-202611201111"
ARCHIVE = f"{VERSION}qtcreator_windows_x86_64.7z"
URL = ("https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/"
       f"tools_qtcreator_gui/qt.tools.qtcreator_gui/{ARCHIVE}")
SHA256 = "f5a6592ea059f2c36c0282dc52f7d9c413381c443ffea22acd3c64ba2548b5ed"
BINARY_SHA256 = "790feeea8f01399153538d7cdf93e149296c1419ac753c6ca1d62f28391b8455"
EXECUTABLE = Path("bin/clang/bin/clazy-standalone.exe")
HEADERS = Path("bin/clang/lib/clang/23/include")
ROOT = Path(__file__).resolve().parents[1]


def installed(directory: Path) -> bool:
    executable = directory / EXECUTABLE
    return (executable.is_file() and (directory / HEADERS / "stddef.h").is_file()
            and sha256(executable) == BINARY_SHA256)


def download(archive: Path) -> None:
    print(f"Downloading Qt Creator {VERSION} Clazy for Windows", flush=True)
    with urlopen(URL, timeout=60) as response, archive.open("wb") as target:
        shutil.copyfileobj(response, target)


def sha256(path: Path) -> str:
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()


def verify_archive(archive: Path) -> None:
    if sha256(archive) != SHA256:
        raise ValueError(f"Clazy archive checksum mismatch: {archive}")


def install(cache: Path) -> Path:
    destination = cache / VERSION
    if installed(destination):
        return destination / EXECUTABLE
    if destination.exists():
        raise ValueError(f"Incomplete Clazy cache: {destination}")
    cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=cache, prefix="install-") as temporary:
        work = Path(temporary)
        archive = cache / ARCHIVE
        if not archive.is_file():
            archive = work / ARCHIVE
            download(archive)
        verify_archive(archive)
        extracted = work / "toolchain"
        extracted.mkdir()
        # Windows Server's system tar can lack LZMA. Use the project's CMake
        # distribution and extract only the pinned executable and resource dir.
        cmake = os.environ.get("CMAKE_EXE") or shutil.which("cmake")
        if not cmake:
            raise ValueError("Clazy extraction requires CMake on PATH or CMAKE_EXE")
        subprocess.run([cmake, "-E", "tar", "xf", archive.resolve(), "--",
                        EXECUTABLE.as_posix(), HEADERS.as_posix()], cwd=extracted, check=True)
        if not installed(extracted):
            raise ValueError("Qt Creator archive does not contain Clazy and its compiler headers")
        try:
            extracted.rename(destination)
        except OSError:
            if not installed(destination):
                raise
    return destination / EXECUTABLE


def pinned_clazy() -> Path:
    if os.name != "nt":
        raise ValueError("The pinned Barelief Clazy bundle targets Windows x64")
    return install(ROOT / ".tools/quality-clazy")


if __name__ == "__main__":
    print(pinned_clazy())
