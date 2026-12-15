"""Build, test, relocate and consume the PC SDK, then build and install Core."""

import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from quality_cpu import build_jobs
from sdk_consumer import stage_consumer_source


ROOT = Path(__file__).resolve().parents[1]


def run(*command: str | Path) -> None:
    print("+", subprocess.list2cmdline([str(value) for value in command]), flush=True)
    subprocess.run([str(value) for value in command], cwd=ROOT, check=True)


def test_build(build: Path, tests: list[str]) -> None:
    run("ctest", "--test-dir", build, "--output-on-failure", "--no-tests=error", *tests)


def build_and_test(build: Path, tests: list[str]) -> None:
    run("cmake", "--build", build, "--parallel", build_jobs())
    test_build(build, tests)


def check_consumer(work: Path, variant: str, options: list[str], profile: str) -> None:
    source = stage_consumer_source(ROOT, work / "consumer-source")
    build = work / variant
    run("cmake", "-S", source, "-B", build, "-G", "Ninja", f"-DCMAKE_BUILD_TYPE={profile}", *options)
    build_and_test(build, [])

def bdsp_configuration_directory(sdk_prefix: Path) -> Path:
    configs = list(sdk_prefix.glob("**/cmake/BDSP"))
    if len(configs) != 1:
        raise RuntimeError("Expected exactly one bundled BDSP configuration directory")
    return configs[0]

def require_failed_configure(command: list[str | Path], variant: str, diagnostic: str) -> None:
    result = subprocess.run([str(value) for value in command], cwd=ROOT,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if result.returncode == 0 or diagnostic not in result.stdout:
        raise RuntimeError(f"{variant} did not reject the expected incompatible input\n{result.stdout}")

def require_rejected_core_configure(work: Path, variant: str, profile: str,
                                    options: list[str], diagnostic: str) -> None:
    command = ["cmake", "-S", ROOT, "-B", work / variant, "-G", "Ninja",
               "-DBUILD_BARELIEF_CORE=ON", "-DBUILD_TESTING=OFF",
               f"-DCMAKE_BUILD_TYPE={profile}", *options]
    require_failed_configure(command, variant, diagnostic)


def opposite_abi_flag(sdk_prefix: Path) -> str:
    metadata = bdsp_configuration_directory(sdk_prefix).parent / "PortableDSP" / "PortableDSPProfile.cmake"
    profile = metadata.read_text(encoding="utf-8")
    if match := re.search(r"-cxx11-([01])-", profile):
        return f"-D_GLIBCXX_USE_CXX11_ABI={1 - int(match[1])}"
    if match := re.search(r"-iterator-([012])/", profile):
        return f"-D_ITERATOR_DEBUG_LEVEL={0 if match[1] != '0' else 1}"
    if match := re.search(r"/libcxx-[0-9]+-abi-([0-9]+)/", profile):
        return f"-D_LIBCPP_ABI_VERSION={2 if match[1] == '1' else 1}"
    raise RuntimeError("Installed SDK did not report a supported ABI discriminator")


def require_same_compiler_abi_refusal(work: Path, variant: str, sdk_prefix: Path,
                                      profile: str, options: list[str]) -> None:
    source = stage_consumer_source(ROOT, work / "consumer-source")
    command = ["cmake", "-S", source, "-B", work / variant, "-G", "Ninja",
               f"-DCMAKE_BUILD_TYPE={profile}", f"-DCMAKE_CXX_FLAGS={opposite_abi_flag(sdk_prefix)}", *options]
    require_failed_configure(command, variant, "PortableDSP CXX_ABI mismatch")


def verify_core_mir_cases(build: Path, *, essentia: bool) -> None:
    listing = subprocess.check_output(["ctest", "--test-dir", str(build), "--show-only=json-v1"], text=True)
    cases = {item["name"] for item in json.loads(listing)["tests"]}
    required = {"mir_pffft_soxr_named_graph_route", "mir_source_component_silvet_registered_stream"}
    essentia_case = "mir_source_component_essentia_tool_admission"
    if required - cases or (essentia_case in cases) != essentia:
        raise RuntimeError(f"Unexpected Core MIR CTest cases in {build}: missing {required - cases}, "
                           f"Essentia present={essentia_case in cases}")


def check_opt_in_essentia(work: Path, profile: str, sdk_prefix: Path) -> None:
    build, prefix = work / "core-essentia-build", work / "core-essentia"
    run("cmake", "-S", ROOT, "-B", build, "-G", "Ninja", f"-DCMAKE_BUILD_TYPE={profile}",
        "-DBUILD_BARELIEF_CORE=ON", "-DBUILD_GUI=OFF", "-DBARELIEF_MIR_NATIVE_REFERENCES=ON",
        "-DBARELIEF_MIR_ESSENTIA_REFERENCES=ON", f"-DCMAKE_PREFIX_PATH={sdk_prefix}")
    verify_core_mir_cases(build, essentia=True)
    run("cmake", "--build", build, "--parallel", build_jobs())
    run("ctest", "--test-dir", build, "--output-on-failure", "--no-tests=error",
        "-R", "^mir_source_component_essentia_tool_admission$")
    run("cmake", "--install", build, "--prefix", prefix)
    check_consumer(work, "core-installed-essentia-consumer",
                   [f"-DCMAKE_PREFIX_PATH={prefix.as_posix()};{sdk_prefix.as_posix()}",
                    "-DBARELIEF_CORE_MIR_CONSUMER=ON", "-DBARELIEF_CORE_CONSUMER_EXPECT_ESSENTIA=ON"], profile)


def build_dependencies(work: Path, profile: str, full_tests: bool, mir: bool) -> None:
    tests = [] if full_tests else ["-L", "^quick$"]
    profile_option = f"-DCMAKE_BUILD_TYPE={profile}"
    sdk_build = work / "sdk-build"
    sdk_prefix = work / "sdk"
    core_build = work / "core-build"
    core_prefix = work / "core"
    run("cmake", "-S", ROOT, "-B", sdk_build, "-G", "Ninja", profile_option,
        "-DBUILD_PORTABLE_SDK=ON", "-DBUILD_GUI=OFF", "-DPORTABLE_DSP_MAX_FFT_SIZE=16384",
        f"-DPORTABLE_SDK_MIR_REFERENCES={'ON' if mir else 'OFF'}")
    run("cmake", "--build", sdk_build, "--parallel", build_jobs())
    with tempfile.TemporaryDirectory(dir=work, prefix="sdk-install-") as temporary:
        first_prefix = Path(temporary) / "prefix"
        run("cmake", "--install", sdk_build, "--prefix", first_prefix)
        check_consumer(work, "sdk-fresh-consumer", [f"-DCMAKE_PREFIX_PATH={first_prefix}"], profile)
        first_prefix.rename(sdk_prefix)
    test_build(sdk_build, tests)
    sdk_option = f"-DCMAKE_PREFIX_PATH={sdk_prefix}"
    check_consumer(work, "sdk-relocated-consumer", [sdk_option], profile)
    require_same_compiler_abi_refusal(work, "sdk-same-compiler-wrong-abi", sdk_prefix, profile, [sdk_option])
    require_rejected_core_configure(work, "core-missing-sdk", profile,
                                    ["-DCMAKE_DISABLE_FIND_PACKAGE_PortableDSP=TRUE"], "PortableDSP")
    require_rejected_core_configure(work, "core-wrong-fft", profile,
                                    [sdk_option, "-DPORTABLE_DSP_MAX_FFT_SIZE=4096"],
                                    "requested 4096")
    if full_tests:
        foreign_sdk = work / "foreign-sdk"
        shutil.copytree(sdk_prefix, foreign_sdk)
        foreign_bdsp = bdsp_configuration_directory(foreign_sdk)
        require_rejected_core_configure(work, "core-foreign-bdsp", profile,
                                        [sdk_option, f"-DBDSP_DIR={foreign_bdsp}"],
                                        "BDSP resolved outside")
    if not mir:
        require_rejected_core_configure(work, "core-missing-mir", profile,
                                        [sdk_option, "-DBARELIEF_MIR_NATIVE_REFERENCES=ON"],
                                        "MIRReferences")
    if mir:
        check_consumer(work, "sdk-mir-consumer", [sdk_option, "-DPORTABLE_SDK_CONSUMER_MIR_REFERENCES=ON"], profile)
    run("cmake", "-S", ROOT, "-B", core_build, "-G", "Ninja", profile_option,
        "-DBUILD_BARELIEF_CORE=ON", "-DBUILD_GUI=OFF", "-DPORTABLE_DSP_MAX_FFT_SIZE=16384",
        f"-DBARELIEF_MIR_NATIVE_REFERENCES={'ON' if mir else 'OFF'}",
        "-DBARELIEF_MIR_ESSENTIA_REFERENCES=OFF", sdk_option)
    if mir:
        verify_core_mir_cases(core_build, essentia=False)
    build_and_test(core_build, tests)
    run("cmake", "--install", core_build, "--prefix", core_prefix)
    core_option = f"-DCMAKE_PREFIX_PATH={core_prefix.as_posix()};{sdk_prefix.as_posix()}"
    check_consumer(work, "core-installed-consumer",
                   [core_option, "-DBARELIEF_CORE_INSTALLED_CONSUMER=ON"], profile)
    require_same_compiler_abi_refusal(work, "core-same-compiler-wrong-abi", sdk_prefix, profile,
                                    [core_option, "-DBARELIEF_CORE_INSTALLED_CONSUMER=ON"])
    if mir:
        check_consumer(work, "core-installed-mir-consumer", [core_option, "-DBARELIEF_CORE_MIR_CONSUMER=ON"], profile)
        if full_tests:
            check_opt_in_essentia(work, profile, sdk_prefix)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path,
                        help="Keep the validation builds and installed packages here; defaults to a temporary directory")
    parser.add_argument("--configuration", choices=["Release", "Debug"], default="Release")
    parser.add_argument("--full-tests", action="store_true")
    parser.add_argument("--mir", action="store_true")
    args = parser.parse_args()
    if args.output is None:
        validation_root = ROOT / "cmake-build-sdk"
        validation_root.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=validation_root, prefix="pc-check-") as directory:
            build_dependencies(Path(directory), args.configuration, args.full_tests, args.mir)
        return
    work = args.output.resolve()
    work.mkdir(parents=True, exist_ok=True)
    if (work / "sdk").exists() or (work / "core").exists():
        parser.error("Choose a fresh dependency output directory")
    build_dependencies(work, args.configuration, args.full_tests, args.mir)


if __name__ == "__main__":
    main()
