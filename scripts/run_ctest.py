"""Build and run the tests selected by the local-push CTest preset."""

from pathlib import Path
import shutil
import subprocess
import sys


def release_tools(root: Path) -> tuple[str, str]:
    build = root / "cmake-build-release"
    cache = build / "CMakeCache.txt"
    if not cache.is_file() or not (build / "CTestTestfile.cmake").is_file():
        raise ValueError("Configure the Release tests first with cmake --preset release")
    lines = cache.read_text(encoding="utf-8-sig").splitlines()
    return executable(lines, "CMAKE_COMMAND", "cmake"), executable(lines, "CMAKE_CTEST_COMMAND", "ctest")


def executable(lines: list[str], cache_key: str, command: str) -> str:
    for line in lines:
        if line.startswith(f"{cache_key}:INTERNAL="):
            candidate = Path(line.split("=", 1)[1])
            if candidate.is_file():
                return str(candidate)
            break
    candidate = shutil.which(command)
    if candidate:
        return candidate
    raise ValueError(f"{command} was not found in the configured Release build or PATH")


def main(root: Path | None = None) -> int:
    root = root or Path(__file__).resolve().parent.parent
    try:
        cmake, ctest = release_tools(root)
    except ValueError as error:
        print(f"CTest quick gate: {error}", file=sys.stderr)
        return 1
    print("CTest quick gate: updating the Release quick-test binaries", flush=True)
    build = subprocess.run([cmake, "--build", "--preset", "release",
                            "--target", "barelief-quick-tests", "--parallel", "4"], cwd=root)
    if build.returncode:
        return build.returncode
    print("CTest quick gate: local-push preset", flush=True)
    return subprocess.run([ctest, "--preset", "local-push", "--no-tests=error"], cwd=root).returncode


if __name__ == "__main__":
    sys.exit(main())
