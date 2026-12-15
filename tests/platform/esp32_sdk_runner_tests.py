"""Cross-build environment checks without installation or compilation."""
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location("runner", Path(__file__).resolve().parents[2] / "scripts/build-esp32-sdk.py")
runner = importlib.util.module_from_spec(spec)
spec.loader.exec_module(runner)


class EnvironmentTests(unittest.TestCase):
    def test_native_allocation_commands_include_response_files_and_exclude_c(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            response = root / "cxx.flags"
            response.write_text('-faligned-new=4 -include cxx_allocation_profile.h', encoding="ascii")
            cpp = {"directory": str(root), "file": str(root / "owner.cpp"),
                   "arguments": ["compiler", "@cxx.flags", "-c", "owner.cpp"]}
            c = {"directory": str(root), "file": str(root / "codec.c"),
                 "arguments": ["compiler", "-c", "codec.c"]}
            database = root / "compile_commands.json"
            database.write_text(json.dumps([cpp, c]), encoding="utf-8")
            self.assertEqual(runner.validate_allocation_profile(root), (1, 1))
            wrong = root / "wrong.flags"
            wrong.write_text('-faligned-new=8 -include cxx_allocation_profile.h', encoding="ascii")
            cpp["arguments"][1] = "@wrong.flags"
            database.write_text(json.dumps([cpp, c]), encoding="utf-8")
            with self.assertRaisesRegex(RuntimeError, r"C\+\+ allocation profile mismatch"):
                runner.validate_allocation_profile(root)
            cpp["arguments"][1] = "@cxx.flags"
            c["arguments"].extend(["-faligned-new=4", "-include", "cxx_allocation_profile.h"])
            database.write_text(json.dumps([cpp, c]), encoding="utf-8")
            with self.assertRaisesRegex(RuntimeError, "C compilation received"):
                runner.validate_allocation_profile(root)

    def allocation_profile_configuration(self, content):
        cmake = os.environ.get("BARELIEF_TEST_CMAKE") or shutil.which("cmake")
        self.assertIsNotNone(cmake, "CMake is required to verify the imported allocation profile")
        helper = Path(__file__).resolve().parents[2] / "adapters/esp_idf/cxx_allocation_profile.cmake"
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            prefix = root / "prefix"
            profile = prefix / "share/PortableDSP/esp32/build-profile.txt"
            if content is not None:
                profile.parent.mkdir(parents=True)
                profile.write_text(content, encoding="ascii")
            source = """cmake_minimum_required(VERSION 3.30)
project(allocation_profile NONE)
function(idf_build_get_property output name)
    get_property(value GLOBAL PROPERTY "${name}")
    set(${output} "${value}" PARENT_SCOPE)
endfunction()
function(idf_build_set_property name value)
    set_property(GLOBAL ${ARGN} PROPERTY "${name}" "${value}")
endfunction()
set_property(GLOBAL PROPERTY CXX_COMPILE_OPTIONS "-std=gnu++20")
include("@HELPER@")
barelief_esp_idf_require_allocation_profile("@PREFIX@")
barelief_esp_idf_allocation_profile()
get_property(options GLOBAL PROPERTY CXX_COMPILE_OPTIONS)
set(expected [[-std=gnu++20;-faligned-new=4;SHELL:-include "@HEADER@"]])
if(NOT options STREQUAL expected)
    message(FATAL_ERROR "Unexpected allocation profile options: ${options}")
endif()
"""
            source = source.replace("@HELPER@", helper.as_posix()).replace("@PREFIX@", prefix.as_posix())
            source = source.replace("@HEADER@", helper.with_suffix(".h").as_posix())
            (root / "CMakeLists.txt").write_text(source, encoding="utf-8")
            return subprocess.run([cmake, "-S", root, "-B", root / "build", "-G", "Ninja"],
                                  text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=10)

    def test_imported_allocation_profile_is_required_and_idempotent(self):
        accepted = self.allocation_profile_configuration("cxx_default_new_alignment=4\n")
        self.assertEqual(accepted.returncode, 0, accepted.stdout)
        mismatched = self.allocation_profile_configuration("cxx_default_new_alignment=8\n")
        self.assertNotEqual(mismatched.returncode, 0)
        self.assertIn("must declare cxx_default_new_alignment=4", mismatched.stdout)
        missing = self.allocation_profile_configuration(None)
        self.assertNotEqual(missing.returncode, 0)
        self.assertIn("allocation profile is missing", missing.stdout)

    def test_caller_paths_and_no_platform_dependency(self):
        original = {"PATH": "existing", "IDF_PATH": "old", "PYTHONPATH": "foreign", "PYTHONHOME": "foreign-home"}
        env = runner.build_environment(original, Path("idf"), Path("compiler"), None)
        self.assertEqual(original["IDF_PATH"], "old")
        self.assertEqual(env["IDF_PATH"], str(Path("idf").resolve()))
        self.assertEqual(env["ESP32_TOOLCHAIN_DIR"], str(Path("compiler").resolve()))
        self.assertEqual(env["PATH"], str(Path("compiler/bin").resolve()) + os.pathsep + "existing")
        self.assertNotIn("PYTHONPATH", env)
        self.assertNotIn("PYTHONHOME", env)
        self.assertEqual(original["PYTHONHOME"], "foreign-home")
        self.assertEqual(env["IDF_COMPONENT_MANAGER"], "0")
        self.assertNotIn("IDF_TOOLS_PATH", env)

    def test_python_cache_only_when_requested(self):
        env = runner.build_environment({}, Path("idf"), Path("compiler"), Path("cache"))
        self.assertEqual(env["IDF_PYTHON_ENV_PATH"], str(Path("cache/python").resolve()))
        self.assertEqual(env["IDF_TOOLS_PATH"], str(Path("cache/idf-tools").resolve()))

    def test_installed_smoke_requests_elf_target(self):
        with tempfile.TemporaryDirectory() as directory:
            build_dir = Path(directory)
            root = build_dir.resolve()
            args = SimpleNamespace(build_dir=build_dir, cmake="cmake", backend="ansi", fft_capacity=512, fresh=False)
            link = root / "installed-stock-tcp"
            link.mkdir()
            cached = link / "sdkconfig"
            cached.write_text("CONFIG_ESP_MAIN_TASK_STACK_SIZE=3584\n", encoding="ascii")

            def build(command, env):
                if command[1] == "--build":
                    self.assertEqual(command[3:5], ["--target", "barelief_installed_link.elf"])
                    self.assertEqual(command[-2:], ["--parallel", "5"])
                    (link / command[4]).touch()

            with patch.object(runner, "run", side_effect=build) as run, \
                    patch.object(runner, "validate_allocation_profile") as validate:
                runner.link_installed_firmware(args, {"CMAKE_BUILD_PARALLEL_LEVEL": "5"}, "python", root / "prefix", root / "source",
                                               link.name, "TCP")
            self.assertEqual(run.call_count, 2)
            validate.assert_called_once_with(link)
            self.assertIn("CONFIG_ESP_MAIN_TASK_STACK_SIZE=16384\n",
                          (link / "sdkconfig.defaults").read_text(encoding="ascii"))
            self.assertEqual(cached.read_text(encoding="ascii"), "CONFIG_ESP_MAIN_TASK_STACK_SIZE=3584\n")


if __name__ == "__main__":
    unittest.main()
