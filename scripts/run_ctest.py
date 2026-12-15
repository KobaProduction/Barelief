"""Update and run the complete CTest suite in the existing desktop build for push."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from git_version import resolve, verify_build_identity
from project_environment import activate, git_child_environment
from quality_cpu import build_jobs
from sdk_consumer import stage_consumer_source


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


def build_tools(root: Path, preset: str = "release") -> tuple[str, str]:
    cache = read_cache(root / f"cmake-build-{preset}")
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


def configured_desktop(root: Path, preset: str) -> bool:
    build = root / f"cmake-build-{preset}"
    cache = read_cache(build)
    if not (build / "CTestTestfile.cmake").is_file():
        return False
    home = cache.get("CMAKE_HOME_DIRECTORY")
    flags = ("BUILD_GUI", "BUILD_TESTING")
    if preset == "dev":
        flags += ("BARELIEF_BUILD_CORE_FROM_SOURCE", "BARELIEF_BUILD_SDK_FOR_QUALITY", "BARELIEF_DEV_TELEMETRY")
    expected_configuration = "RelWithDebInfo" if preset == "dev" else "Release"
    return bool(home and Path(home).resolve() == root.resolve()
                and cache.get("CMAKE_BUILD_TYPE") == expected_configuration
                and all(cache.get(flag, "").upper() in {"1", "ON", "TRUE", "YES", "Y"} for flag in flags))


def current_application(root: Path, preset: str, identity: dict) -> bool:
    build = root / f"cmake-build-{preset}"
    recorded = build / "build-identity.json"
    app = build / "bin" / ("Barelief.exe" if os.name == "nt" else "Barelief")
    try:
        verify_build_identity(recorded, identity)
        return app.stat().st_mtime_ns >= recorded.stat().st_mtime_ns
    except (OSError, ValueError):
        return False


def select_preset(root: Path) -> str:
    if not configured_desktop(root, "dev"):
        return "release"
    if configured_desktop(root, "release"):
        identity = resolve(root, include_inputs=False)["identity"]
        if not current_application(root, "dev", identity) and current_application(root, "release", identity):
            return "release"
    return "dev"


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
                           cwd=root, env=git_child_environment())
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
    if release_is_current(root, cmake, cache, resolve(root, include_inputs=False)["identity"]):
        return

    print("CTest push gate: preparing SDK and Core for the current checkout", flush=True)
    tools = producer_options(cache)
    essentia = cache.get("BARELIEF_MIR_ESSENTIA_REFERENCES", "OFF")
    # A CMake build directory cannot be reused with a different compiler.
    key = hashlib.sha256("\0".join([*tools, essentia]).encode()).hexdigest()[:12]
    work = root / "cmake-build-sdk" / "push" / key
    sdk_build, sdk = work / "s", (work / "sdk").as_posix()
    core_build, core = work / "c", (work / "core").as_posix()
    environment = git_child_environment()
    subprocess.run([cmake, "--preset", "sdk-pc", "-B", str(sdk_build),
                    f"-DCMAKE_INSTALL_PREFIX={sdk}", "-DBUILD_TESTING=OFF", *tools],
                   cwd=root, env=environment, check=True)
    subprocess.run([cmake, "--build", str(sdk_build), "--target", "install", "--parallel", build_jobs(environment)],
                   cwd=root, env=environment, check=True)
    sdk_config = f"-DPortableDSP_DIR={package_directory(sdk_build, 'PortableDSP')}"
    subprocess.run([cmake, "--preset", "core-pc", "-B", str(core_build), "-U", "BDSP_DIR",
                    f"-DCMAKE_INSTALL_PREFIX={core}", f"-DCMAKE_PREFIX_PATH={sdk}", sdk_config,
                    "-DBUILD_TESTING=OFF", f"-DBARELIEF_MIR_ESSENTIA_REFERENCES={essentia}", *tools],
                   cwd=root, env=environment, check=True)
    subprocess.run([cmake, "--build", str(core_build), "--target", "install", "--parallel", build_jobs(environment)],
                   cwd=root, env=environment, check=True)
    core_config = f"-DBareliefCore_DIR={package_directory(core_build, 'BareliefCore')}"
    prefix = [f"-DCMAKE_PREFIX_PATH={cache['CMAKE_PREFIX_PATH']}"] if cache.get("CMAKE_PREFIX_PATH") else []
    subprocess.run([cmake, "--preset", "release", "-U", "BDSP_DIR", "-U", "BARELIEF_RHYTHM_SOURCE_ID",
                    sdk_config, core_config, *prefix],
                   cwd=root, env=environment, check=True)


def smoke_installed_sdk(root: Path, cmake: str, ctest: str) -> None:
    cache = read_cache(root / "cmake-build-release")
    prefix = cache.get("BARELIEF_LOCAL_SDK_PREFIX")
    if not prefix or not Path(prefix).is_dir():
        raise ValueError("Release does not reference an installed SDK")
    print("CTest push gate: checking an external consumer of the installed SDK", flush=True)
    sdk_work = root / "cmake-build-sdk"
    sdk_work.mkdir(exist_ok=True)
    environment = git_child_environment()
    options = [option for option in producer_options(cache) if not option.startswith("-DCMAKE_C_")]
    with tempfile.TemporaryDirectory(dir=sdk_work, prefix="consumer-") as temporary:
        workspace = Path(temporary)
        source = stage_consumer_source(root, workspace / "source")
        build = workspace / "build"
        subprocess.run([cmake, "-S", str(source), "-B", str(build), "-G", "Ninja",
                        "-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_PREFIX_PATH={prefix}", *options],
                       cwd=root, env=environment, check=True)
        subprocess.run([cmake, "--build", str(build), "--parallel", build_jobs(environment)], cwd=root, env=environment, check=True)
        subprocess.run([ctest, "--test-dir", str(build), "--output-on-failure", "--no-tests=error"],
                       cwd=root, env=environment, check=True)


def verify_checkout(root: Path, preset: str) -> None:
    identity = resolve(root, include_inputs=False)["identity"]
    verify_build_identity(root / f"cmake-build-{preset}" / "build-identity.json", identity)


def main(root: Path | None = None, preset: str = "release") -> int:
    root = root or Path(__file__).resolve().parent.parent
    try:
        activate(root)
        if preset == "auto":
            preset = select_preset(root)
        cmake, ctest = build_tools(root, preset)
        if preset == "release":
            prepare_release(root, cmake)
            smoke_installed_sdk(root, cmake, ctest)
        print(f"CTest push gate: updating test targets in cmake-build-{preset}", flush=True)
        environment = git_child_environment()
        subprocess.run([cmake, "--build", "--preset", preset, "--target", "barelief-all-tests", "--parallel", build_jobs(environment)],
                       cwd=root, env=environment, check=True)
        verify_checkout(root, preset)
    except subprocess.CalledProcessError as error:
        return error.returncode
    except (OSError, ValueError) as error:
        print(f"CTest push gate: {error}", file=sys.stderr)
        return 1
    return subprocess.run([ctest, "--preset", "dev-all" if preset == "dev" else "local-push", "--no-tests=error"],
                          cwd=root, env=environment).returncode


def refresh_dev(root: Path) -> int:
    """Let Ninja regenerate stale CMake rules before lint, without building any binaries."""
    activate(root)
    build = root / "cmake-build-dev"
    cache = read_cache(build)
    if not cache.get("CMAKE_HOME_DIRECTORY") or Path(cache["CMAKE_HOME_DIRECTORY"]).resolve() != root.resolve():
        raise ValueError("Configure this checkout with cmake --preset dev -DBUILD_QUALITY_HEADER_AUDIT=ON")
    ninja = executable(cache.get("CMAKE_MAKE_PROGRAM") or os.environ.get("NINJA_EXE"), "ninja")
    return subprocess.run([ninja, "-C", str(build), "build.ninja"], cwd=root, env=git_child_environment()).returncode


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--preset", choices=("auto", "dev", "release"), default="auto")
    parser.add_argument("--refresh-dev", action="store_true", help="Refresh Ninja rules for pre-push lint only")
    args = parser.parse_args()
    environment = git_child_environment()
    os.environ.clear()
    os.environ.update(environment)
    if args.refresh_dev:
        try:
            sys.exit(refresh_dev(Path(__file__).resolve().parents[1]))
        except (ValueError, OSError) as error:
            parser.exit(1, f"Dev compilation database: {error}\n")
    sys.exit(main(preset=args.preset))
