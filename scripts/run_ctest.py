"""Prepare the current Release dependencies, then run the local-push tests."""

import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

from git_version import resolve
from project_environment import activate


def child_environment() -> dict[str, str]:
    # A Git hook can export the current worktree's Git paths. CMake clones
    # dependencies and must let Git resolve each repository from its own cwd.
    repository_paths = {
        "GIT_DIR", "GIT_WORK_TREE", "GIT_IMPLICIT_WORK_TREE", "GIT_COMMON_DIR",
        "GIT_INDEX_FILE", "GIT_OBJECT_DIRECTORY", "GIT_ALTERNATE_OBJECT_DIRECTORIES",
        "GIT_GRAFT_FILE", "GIT_SHALLOW_FILE", "GIT_PREFIX", "GIT_QUARANTINE_PATH",
    }
    return {key: value for key, value in os.environ.items() if key not in repository_paths}


def read_cache(build: Path) -> dict[str, str]:
    path = build / "CMakeCache.txt"
    if not path.is_file():
        return {}
    entries = {}
    for line in path.read_text(encoding="utf-8-sig").splitlines():
        if line.startswith(("//", "#")):
            continue
        declaration, separator, value = line.partition("=")
        key, type_separator, _ = declaration.partition(":")
        if separator and type_separator:
            entries[key.strip('"')] = value
    return entries


def release_tools(root: Path) -> tuple[str, str]:
    cache = read_cache(root / "cmake-build-release")
    cmake = executable(cache.get("CMAKE_COMMAND") or os.environ.get("CMAKE_EXE"), "cmake")
    ctest = cache.get("CMAKE_CTEST_COMMAND") or str(Path(cmake).with_name("ctest" + Path(cmake).suffix))
    return cmake, executable(ctest, "ctest")


def executable(configured: str | None, command: str) -> str:
    if configured and Path(configured).is_file():
        return configured
    candidate = shutil.which(command)
    if candidate:
        return candidate
    raise ValueError(f"{command} was not found in the local toolchain or PATH")


def release_is_current(root: Path, cmake: str, cache: dict[str, str], source: dict) -> bool:
    build = root / "cmake-build-release"
    if cache.get("BUILD_TESTING", "").upper() not in {"1", "ON", "TRUE", "YES", "Y"} or not (build / "CTestTestfile.cmake").is_file():
        return False
    try:
        identity = json.loads((build / "build-identity.json").read_text(encoding="utf-8"))
    except (FileNotFoundError, json.JSONDecodeError):
        return False
    if not isinstance(identity, dict) or any(identity.get(key) != source[key] for key in ("build", "version")):
        return False
    options = []
    for package in ("SDK", "CORE"):
        values = {"PREFIX": cache.get(f"BARELIEF_LOCAL_{package}_PREFIX"),
                  "INVENTORY": cache.get(f"BARELIEF_LOCAL_{package}_INVENTORY"),
                  "SHA256": identity.get(package.lower() + "ArtifactSha256")}
        if not all(values.values()):
            return False
        options.extend(f"-D{package}_{key}={value}" for key, value in values.items())
    check = subprocess.run([cmake, *options, "-P", str(root / "cmake/CheckArtifactInventory.cmake")],
                           cwd=root, env=child_environment())
    return check.returncode == 0


def producer_options(cache: dict[str, str]) -> list[str]:
    keys = ("CMAKE_MAKE_PROGRAM", "CMAKE_TOOLCHAIN_FILE", "CMAKE_SYSROOT", "CMAKE_MSVC_RUNTIME_LIBRARY",
            "CMAKE_C_COMPILER", "CMAKE_C_COMPILER_ARG1", "CMAKE_C_COMPILER_TARGET",
            "CMAKE_C_FLAGS", "CMAKE_C_FLAGS_RELEASE", "CMAKE_CXX_COMPILER", "CMAKE_CXX_COMPILER_ARG1",
            "CMAKE_CXX_COMPILER_TARGET", "CMAKE_CXX_FLAGS", "CMAKE_CXX_FLAGS_RELEASE")
    cache = {**{key: os.environ[var] for key, var in (("CMAKE_C_COMPILER", "CC"), ("CMAKE_CXX_COMPILER", "CXX"))
                if var in os.environ and Path(os.environ[var]).is_file()}, **cache}
    return [f"-D{key}={cache[key]}" for key in keys if key in cache and not cache[key].endswith("-NOTFOUND")]


def package_directory(build: Path, package: str) -> str:
    manifest = (build / "install_manifest.txt").read_text(encoding="utf-8").splitlines()
    configs = {path.parent for line in manifest if (path := Path(line)).name == f"{package}Config.cmake"
               and path.is_file()}
    if len(configs) != 1:
        raise ValueError(f"Expected one installed {package} configuration in {build}")
    return configs.pop().as_posix()


def prepare_release(root: Path, cmake: str) -> None:
    build = root / "cmake-build-release"
    cache = read_cache(build)
    if release_is_current(root, cmake, cache, resolve(root)["identity"]):
        return

    print("CTest quick gate: preparing SDK and Core for the current checkout", flush=True)
    tools = producer_options(cache)
    essentia = cache.get("BARELIEF_MIR_ESSENTIA_REFERENCES", "OFF")
    # A CMake build directory cannot be reused with a different compiler.
    key = hashlib.sha256("\0".join([*tools, essentia]).encode()).hexdigest()[:12]
    work = root / "cmake-build-sdk" / "push" / key
    sdk_build, sdk = work / "s", (work / "sdk").as_posix()
    core_build, core = work / "c", (work / "core").as_posix()
    environment = child_environment()
    subprocess.run([cmake, "--preset", "sdk-pc", "-B", str(sdk_build),
                    f"-DCMAKE_INSTALL_PREFIX={sdk}", "-DBUILD_TESTING=OFF", *tools],
                   cwd=root, env=environment, check=True)
    subprocess.run([cmake, "--build", str(sdk_build), "--target", "install", "--parallel", "4"],
                   cwd=root, env=environment, check=True)
    sdk_config = f"-DPortableDSP_DIR={package_directory(sdk_build, 'PortableDSP')}"
    subprocess.run([cmake, "--preset", "core-pc", "-B", str(core_build), "-U", "BDSP_DIR",
                    f"-DCMAKE_INSTALL_PREFIX={core}", f"-DCMAKE_PREFIX_PATH={sdk}", sdk_config,
                    "-DBUILD_TESTING=OFF", f"-DBARELIEF_MIR_ESSENTIA_REFERENCES={essentia}", *tools],
                   cwd=root, env=environment, check=True)
    subprocess.run([cmake, "--build", str(core_build), "--target", "install", "--parallel", "4"],
                   cwd=root, env=environment, check=True)
    core_config = f"-DBareliefCore_DIR={package_directory(core_build, 'BareliefCore')}"
    prefix = [f"-DCMAKE_PREFIX_PATH={cache['CMAKE_PREFIX_PATH']}"] if cache.get("CMAKE_PREFIX_PATH") else []
    subprocess.run([cmake, "--preset", "release", "-U", "BDSP_DIR", "-U", "BARELIEF_RHYTHM_SOURCE_ID",
                    sdk_config, core_config, *prefix],
                   cwd=root, env=environment, check=True)


def main(root: Path | None = None) -> int:
    root = root or Path(__file__).resolve().parent.parent
    try:
        activate(root)
        cmake, ctest = release_tools(root)
        prepare_release(root, cmake)
    except subprocess.CalledProcessError as error:
        return error.returncode
    except (OSError, ValueError) as error:
        print(f"CTest quick gate: {error}", file=sys.stderr)
        return 1
    print("CTest quick gate: updating the Release quick-test binaries", flush=True)
    environment = child_environment()
    build = subprocess.run([cmake, "--build", "--preset", "release",
                            "--target", "barelief-quick-tests", "--parallel", "4"],
                           cwd=root, env=environment)
    if build.returncode:
        return build.returncode
    print("CTest quick gate: local-push preset", flush=True)
    return subprocess.run([ctest, "--preset", "local-push", "--no-tests=error"],
                          cwd=root, env=environment).returncode


if __name__ == "__main__":
    sys.exit(main())
