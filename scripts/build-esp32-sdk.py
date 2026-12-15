"""Build the library with caller-provided ESP-IDF and compiler; no PlatformIO."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from quality_cpu import build_jobs
from quality_compile_context import command_arguments, expand_responses


def validate_allocation_profile(build_dir):
    entries = json.loads((Path(build_dir) / "compile_commands.json").read_text(encoding="utf-8"))
    cpp_count = c_count = 0
    for entry in entries:
        suffix = Path(entry["file"]).suffix
        cpp = suffix == ".C" or suffix.lower() in {".cpp", ".cc", ".cxx", ".c++"}
        if not cpp and suffix.lower() != ".c":
            continue
        arguments, _ = expand_responses(command_arguments(entry), Path(entry["directory"]))
        alignment = [value for value in arguments if value.startswith("-faligned-new") or value == "-fno-aligned-new"]
        guard = any(value == "-include" and index + 1 < len(arguments) and
                    Path(arguments[index + 1]).name == "cxx_allocation_profile.h"
                    for index, value in enumerate(arguments))
        if cpp:
            cpp_count += 1
            if not alignment or any(value != "-faligned-new=4" for value in alignment) or not guard:
                raise RuntimeError("Native C++ allocation profile mismatch: " + entry["file"])
        else:
            c_count += 1
            if alignment or guard:
                raise RuntimeError("C compilation received the C++ allocation profile: " + entry["file"])
    if not cpp_count:
        raise RuntimeError("No native C++ allocation profile commands were found")
    print(f"Native allocation profile verified: {cpp_count} C++ commands, {c_count} C commands", flush=True)
    return cpp_count, c_count


def build_environment(original, idf, toolchain, tools_cache):
    env = dict(original)
    env.pop("PYTHONPATH", None)
    env.pop("PYTHONHOME", None)
    env["IDF_PATH"] = str(idf.resolve())
    env["ESP32_TOOLCHAIN_DIR"] = str(toolchain.resolve())
    env["IDF_COMPONENT_MANAGER"] = "0"
    if tools_cache:
        env.setdefault("IDF_TOOLS_PATH", str(tools_cache.resolve() / "idf-tools"))
        env["IDF_PYTHON_ENV_PATH"] = str(tools_cache.resolve() / "python")
    env["PATH"] = str(toolchain.resolve() / "bin") + os.pathsep + env.get("PATH", "")
    return env


def run(command, env):
    print("+ " + subprocess.list2cmdline([str(arg) for arg in command]), flush=True)
    subprocess.run([str(arg) for arg in command], env=env, check=True)


def stock_firmware_source(prefix, source):
    installed = prefix / "share/PortableDSP/esp32/stock"
    shutil.copytree(ROOT / "tests/platform/esp32_installed_link", source, dirs_exist_ok=True)
    for name in ("main.cpp", "host_hooks.h", "ready_worker.h", "Kconfig.projbuild", "Kconfig"):
        shutil.copyfile(installed / name, source / "main" / name)


def link_installed_firmware(args, env, python, prefix, source, name, transport=None):
    link_dir = args.build_dir.resolve() / name
    elf = "barelief_installed_link.elf"
    link_dir.mkdir(parents=True, exist_ok=True)
    command = [args.cmake, "-S", source, "-B", link_dir, "-G", "Ninja",
               "-DIDF_TARGET=esp32", f"-DPYTHON={Path(python).as_posix()}",
               f"-DSDKCONFIG={link_dir / 'sdkconfig'}", f"-DBARELIEF_ESP32_PREFIX={prefix}",
               f"-DBARELIEF_ESP32_LINK_ESP_DSP={'ON' if args.backend == 'esp-dsp' else 'OFF'}"]
    if transport:
        defaults = link_dir / "sdkconfig.defaults"
        defaults.write_text(f"CONFIG_STREAMER_{transport}=y\n"
                            f"CONFIG_PORTABLE_SDK_FFT_CAPACITY_{args.fft_capacity}=y\n"
                            "CONFIG_ESP_MAIN_TASK_STACK_SIZE=16384\n", encoding="ascii")
        command.append(f"-DSDKCONFIG_DEFAULTS={defaults}")
    if args.fresh:
        command.append("--fresh")
    run(command, env)
    validate_allocation_profile(link_dir)
    run([args.cmake, "--build", link_dir, "--target", elf, "--parallel", build_jobs(env)], env)
    if not (link_dir / elf).is_file():
        raise RuntimeError(f"The installed ESP32 libraries did not produce the {name} ELF")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--idf-path", type=Path, default=os.getenv("IDF_PATH"))
    parser.add_argument("--toolchain-dir", type=Path, default=os.getenv("ESP32_TOOLCHAIN_DIR"))
    parser.add_argument("--prepare-python", action="store_true", help="Prepare only isolated ESP-IDF Python dependencies")
    parser.add_argument("--tools-cache", type=Path)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build-sdk-esp32")
    parser.add_argument("--fresh", action="store_true", help="Reset CMake configuration after changing compiler or SDK")
    parser.add_argument("--fft-capacity", choices=[512, 1024, 2048, 4096], type=int, default=4096)
    parser.add_argument("--backend", choices=["esp-dsp", "ansi"], default="esp-dsp")
    parser.add_argument("--cmake", default=shutil.which("cmake"))
    parser.add_argument("--ninja", default=shutil.which("ninja"))
    parser.add_argument("--bdsp-source", type=Path)
    parser.add_argument("--link-smoke", action="store_true",
                        help="Link archive smoke and stock TCP/UART firmware against the installed archives")
    args = parser.parse_args()
    if not args.idf_path or not args.toolchain_dir:
        parser.error("Set IDF_PATH and ESP32_TOOLCHAIN_DIR or supply --idf-path and --toolchain-dir")
    if not (args.idf_path / "tools/idf_tools.py").is_file() or not (args.toolchain_dir / "bin").is_dir():
        parser.error("Existing IDF source tree and compiler root containing bin are required")
    if not args.cmake or not args.ninja:
        parser.error("CMake >=3.30 and Ninja are required")
    env = build_environment(os.environ, args.idf_path, args.toolchain_dir, args.tools_cache)
    if args.prepare_python:
        if not args.tools_cache:
            parser.error("--prepare-python requires --tools-cache for isolation")
        Path(env["IDF_PYTHON_ENV_PATH"]).mkdir(parents=True, exist_ok=True)
        run([sys.executable, args.idf_path / "tools/idf_tools.py", "install-python-env"], env)
    python = sys.executable
    if env.get("IDF_PYTHON_ENV_PATH"):
        python = str(Path(env["IDF_PYTHON_ENV_PATH"]) / ("Scripts/python.exe" if os.name == "nt" else "bin/python"))
    command = [args.cmake, "-S", ROOT / "adapters/esp_idf/library", "-B", args.build_dir.resolve(), "-G", "Ninja",
               f"-DCMAKE_MAKE_PROGRAM={Path(args.ninja).resolve().as_posix()}",
               f"-DESP_IDF_SOURCE_DIR={args.idf_path.resolve().as_posix()}",
               f"-DESP32_TOOLCHAIN_DIR={args.toolchain_dir.resolve().as_posix()}",
               f"-DPYTHON={Path(python).as_posix()}",
               f"-DPORTABLE_SDK_MAX_FFT_SIZE={args.fft_capacity}",
               f"-DPORTABLE_SDK_ESP_DSP={'ON' if args.backend == 'esp-dsp' else 'OFF'}"]
    if args.bdsp_source:
        command.append(f"-DBDSP_SOURCE_DIR={args.bdsp_source.resolve().as_posix()}")
    if args.fresh:
        command.append("--fresh")
    run(command, env)
    validate_allocation_profile(args.build_dir)
    run([args.cmake, "--build", args.build_dir.resolve(), "--target", "esp32_sdk", "--parallel", build_jobs(env)], env)
    prefix = args.build_dir.resolve() / "prefix"
    run([args.cmake, "--install", args.build_dir.resolve(), "--prefix", prefix], env)
    if args.link_smoke:
        link_installed_firmware(args, env, python, prefix, ROOT / "tests/platform/esp32_installed_link", "installed-link")
        stock_source = args.build_dir.resolve() / "installed-stock-source"
        stock_firmware_source(prefix, stock_source)
        for transport in ("TCP", "UART"):
            link_installed_firmware(args, env, python, prefix, stock_source,
                                    f"installed-stock-{transport.lower()}", transport)


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as error:
        sys.exit(error.returncode)
