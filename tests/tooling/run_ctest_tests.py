"""Regression checks for push-test selection and the release packaging gate."""

import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import call, patch
from types import SimpleNamespace

import yaml

import run_ctest


ROOT = Path(__file__).resolve().parents[2]


class CTestGateTests(unittest.TestCase):
    def prepared_build(self, root, cmake, ctest):
        build = root / "cmake-build-release"
        build.mkdir()
        (build / "CTestTestfile.cmake").touch()
        entries = f"CMAKE_COMMAND:INTERNAL={cmake}\nCMAKE_CTEST_COMMAND:INTERNAL={ctest}\nBUILD_TESTING:BOOL=ON\n"
        (build / "CMakeCache.txt").write_text(entries, encoding="utf-8")

    def test_configured_tools_with_spaces_precede_path(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            directory = root / "CMake tools"
            directory.mkdir()
            cmake, ctest = directory / "cmake.exe", directory / "ctest.exe"
            cmake.touch()
            ctest.touch()
            self.prepared_build(root, cmake, ctest)
            with patch("run_ctest.shutil.which") as lookup:
                self.assertEqual(run_ctest.release_tools(root), (str(cmake), str(ctest)))
                lookup.assert_not_called()

    def test_missing_tools_cannot_report_a_successful_push(self):
        with tempfile.TemporaryDirectory() as directory, patch("run_ctest.activate"), \
                patch.dict("run_ctest.os.environ", clear=True), patch("run_ctest.shutil.which", return_value=None), \
                patch("run_ctest.subprocess.run") as execute:
            self.assertEqual(run_ctest.main(Path(directory)), 1)
            execute.assert_not_called()

    def test_stale_tool_locations_fall_back_to_path(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.prepared_build(root, root / "removed" / "cmake", root / "removed" / "ctest")
            with patch("run_ctest.shutil.which", side_effect=["installed-cmake", "installed-ctest"]):
                self.assertEqual(run_ctest.release_tools(root), ("installed-cmake", "installed-ctest"))

    def test_build_failure_stops_the_gate_before_testing(self):
        with patch("run_ctest.activate"), patch("run_ctest.prepare_release"), \
                patch("run_ctest.release_tools", return_value=("cmake", "ctest")), \
                patch("run_ctest.subprocess.run", return_value=SimpleNamespace(returncode=1)) as execute:
            self.assertEqual(run_ctest.main(ROOT), 1)
            execute.assert_called_once_with(
                ["cmake", "--build", "--preset", "release", "--target", "barelief-quick-tests",
                 "--parallel", "4"], cwd=ROOT, env=run_ctest.git_child_environment())

    def test_test_failure_is_returned_to_the_hook(self):
        results = [SimpleNamespace(returncode=0), SimpleNamespace(returncode=8)]
        with patch("run_ctest.activate"), patch("run_ctest.prepare_release"), \
                patch("run_ctest.release_tools", return_value=("cmake", "ctest")), \
                patch("run_ctest.subprocess.run", side_effect=results) as execute:
            self.assertEqual(run_ctest.main(ROOT), 8)
            environment = run_ctest.git_child_environment()
            self.assertEqual(execute.call_args_list, [
                call(["cmake", "--build", "--preset", "release", "--target", "barelief-quick-tests",
                      "--parallel", "4"], cwd=ROOT, env=environment),
                call(["ctest", "--preset", "local-push", "--no-tests=error"], cwd=ROOT, env=environment),
            ])

    def test_current_release_reuses_its_installed_packages(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            identity, _ = self.installed_packages(root)
            with patch("run_ctest.resolve", return_value={"identity": identity}), \
                    patch("run_ctest.subprocess.run", return_value=SimpleNamespace(returncode=0)) as execute:
                run_ctest.prepare_release(root, "cmake")
            execute.assert_called_once()
            self.assertEqual(execute.call_args.args[0][-2:], ["-P", str(root / "cmake/CheckArtifactInventory.cmake")])

    def installed_packages(self, root):
        self.prepared_build(root, "cmake", "ctest")
        build = root / "cmake-build-release"
        identity = {"build": "current-build", "version": "version-from-git"}
        with (build / "CMakeCache.txt").open("a", encoding="utf-8") as cache:
            for package in ("SDK", "CORE"):
                prefix = root / f"installed {package}"
                prefix.mkdir()
                lib = prefix / "archive.a"
                lib.write_bytes(package.encode())
                data = f"{hashlib.sha256(lib.read_bytes()).hexdigest()}  {lib.name}\n".encode()
                inventory = prefix / "inventory.sha256"
                inventory.write_bytes(data)
                identity[f"{package.lower()}ArtifactSha256"] = hashlib.sha256(data).hexdigest()
                cache.write(f"BARELIEF_LOCAL_{package}_PREFIX:INTERNAL={prefix}\n")
                cache.write(f"BARELIEF_LOCAL_{package}_INVENTORY:INTERNAL={inventory}\n")
        (build / "build-identity.json").write_text(json.dumps(identity), encoding="utf-8")
        return identity, lib

    def test_current_identity_cannot_hide_missing_archive_or_new_version(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            identity, artifact = self.installed_packages(root)
            script = Path("cmake/CheckArtifactInventory.cmake")
            (root / script.parent).mkdir()
            shutil.copyfile(ROOT / script, root / script)
            cmake, _ = run_ctest.release_tools(root)
            cache = run_ctest.read_cache(root / "cmake-build-release")
            self.assertTrue(run_ctest.release_is_current(root, cmake, cache, identity))
            self.assertFalse(run_ctest.release_is_current(root, cmake, {**cache, "BUILD_TESTING": "OFF"}, identity))
            self.assertFalse(run_ctest.release_is_current(root, cmake, cache, {**identity, "version": "new-git-tag"}))
            artifact.unlink()
            self.assertFalse(run_ctest.release_is_current(root, cmake, cache, identity))

    def test_stale_release_builds_current_packages_before_configuring_desktop(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.prepared_build(root, "cmake", "ctest")
            build = root / "cmake-build-release"
            (build / "build-identity.json").write_text(json.dumps({
                "build": "previous-checkout", "version": "old-version",
            }), encoding="utf-8")
            (build / "CMakeCache.txt").write_text(
                "CMAKE_CXX_COMPILER:FILEPATH=compiler with spaces\nCMAKE_PREFIX_PATH:STRING=/qt;/prior-sdk\n"
                "CMAKE_MSVC_RUNTIME_LIBRARY:STRING=MultiThreaded\nBARELIEF_MIR_ESSENTIA_REFERENCES:BOOL=ON\n",
                encoding="utf-8")
            hook_environment = {"GIT_DIR": "parent/.git/worktrees/topic", "GIT_WORK_TREE": "parent/topic",
                                "GIT_INDEX_FILE": "parent/.git/index", "GIT_CONFIG_COUNT": "1",
                                "GIT_CONFIG_KEY_0": "safe.directory", "GIT_CONFIG_VALUE_0": str(root)}
            with patch.dict("run_ctest.os.environ", hook_environment), \
                    patch("run_ctest.resolve", return_value={"identity": {"build": "current-checkout", "version": "latest"}}), \
                    patch("run_ctest.package_directory", side_effect=["/installed SDK/config", "/installed Core/config"]), \
                    patch("run_ctest.subprocess.run") as execute:
                run_ctest.prepare_release(root, "cmake")
            for record in execute.call_args_list:
                environment = record.kwargs["env"]
                for key in ("GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE"):
                    self.assertNotIn(key, environment)
                self.assertEqual(environment["GIT_CONFIG_VALUE_0"], str(root))
            commands = [record.args[0] for record in execute.call_args_list]
            self.assertEqual([command[2] for command in commands[::2]], ["sdk-pc", "core-pc", "release"])
            for command in commands[0], commands[2]:
                self.assertIn("-DBUILD_TESTING=OFF", command)
                self.assertIn("-DCMAKE_CXX_COMPILER=compiler with spaces", command)
                self.assertIn("-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded", command)
            for build_command, configure_command in zip(commands[1::2], commands[::2]):
                self.assertEqual(build_command[1:5], ["--build", configure_command[4], "--target", "install"])
            self.assertIn("-DBARELIEF_MIR_ESSENTIA_REFERENCES=ON", commands[2])
            self.assertIn("-DPortableDSP_DIR=/installed SDK/config", commands[2])
            self.assertEqual(commands[-1][3:], ["-U", "BDSP_DIR", "-U", "BARELIEF_RHYTHM_SOURCE_ID",
                                               "-DPortableDSP_DIR=/installed SDK/config",
                                               "-DBareliefCore_DIR=/installed Core/config", "-DCMAKE_PREFIX_PATH=/qt;/prior-sdk"])

    def test_dependency_failure_stops_before_desktop_build_and_tests(self):
        with patch("run_ctest.activate"), patch("run_ctest.release_tools", return_value=("cmake", "ctest")), \
                patch("run_ctest.release_is_current", return_value=False), \
                patch("run_ctest.resolve", return_value={"identity": {"build": "current-checkout"}}), \
                patch("run_ctest.subprocess.run", side_effect=subprocess.CalledProcessError(7, "cmake")) as execute:
            self.assertEqual(run_ctest.main(ROOT), 7)
            self.assertEqual(execute.call_count, 1)
            self.assertEqual(execute.call_args.args[0][:3], ["cmake", "--preset", "sdk-pc"])

    def test_push_and_release_presets_have_separate_selection(self):
        presets = {preset["name"]: preset for preset in json.loads((ROOT / "CMakePresets.json").read_text())["testPresets"]}
        self.assertEqual(presets["local-push"]["inherits"], "release")
        self.assertEqual(presets["release"]["inherits"], "quick-tests")
        self.assertEqual(presets["quick-tests"]["filter"], {"include": {"label": "^quick$"}})
        self.assertEqual(presets["unit-tests"]["filter"], {"include": {"label": "^unit$"}})
        self.assertEqual(presets["release-smoke"]["filter"], {"include": {"label": "^smoke$"}})
        self.assertEqual(presets["release-ui"]["filter"]["include"]["label"], "^ui$")
        self.assertEqual(presets["parallel-tests"]["execution"]["noTestsAction"], "error")
        self.assertEqual(presets["release-validation"]["inherits"], "release-all")
        for name in ("release-validation", "release-all", "parallel-tests"):
            self.assertNotIn("filter", presets[name])

    def test_release_promotion_and_manual_validation_require_full_gate(self):
        workflow = yaml.load((ROOT / ".github/workflows/release-validation.yml").read_text(), Loader=yaml.BaseLoader)
        self.assertEqual(workflow["on"]["push"]["branches"], ["release"])
        self.assertIn("workflow_dispatch", workflow["on"])
        job = workflow["jobs"]["validate-and-package"]
        self.assertEqual(job["needs"], "version")
        self.assertEqual(job["uses"], "./.github/workflows/windows.yml")
        self.assertEqual(job["with"]["release_validation"], "true")
        publish = workflow["jobs"]["publish"]
        self.assertEqual(set(publish["needs"]), {"version", "validate-and-package", "quality", "esp32-sdk"})
        for name, filename in (("quality", "code-quality.yml"), ("esp32-sdk", "esp32-sdk.yml")):
            dependency = workflow["jobs"][name]
            self.assertEqual(dependency["uses"], f"./.github/workflows/{filename}")
            self.assertNotIn("if", dependency)
            required = yaml.load((ROOT / ".github/workflows" / filename).read_text(), Loader=yaml.BaseLoader)
            self.assertIn("workflow_call", required["on"])
            self.assertIn("release", required["on"]["push"]["branches-ignore"])
        self.assertEqual(publish["permissions"]["contents"], "write")
        self.assertIn("inputs.publish", publish["if"])
        self.assertEqual(workflow["on"]["workflow_dispatch"]["inputs"]["publish"]["default"], "false")
        self.assertEqual(workflow["concurrency"]["cancel-in-progress"], "false")

    def test_packaging_follows_full_tests_and_is_release_only(self):
        workflow = yaml.load((ROOT / ".github/workflows/windows.yml").read_text(), Loader=yaml.BaseLoader)
        self.assertNotIn("tags", workflow["on"]["push"])
        self.assertIn("release", workflow["on"]["push"]["branches-ignore"])
        self.assertIn("workflow_call", workflow["on"])
        windows = workflow["jobs"]["build"]["steps"]
        full = next(i for i, step in enumerate(windows) if step.get("name") == "Full release validation")
        package = next(i for i, step in enumerate(windows) if step.get("name") == "Package Windows release")
        self.assertLess(full, package)
        self.assertNotIn(" -L", windows[full]["run"])
        self.assertIn("inputs.release_validation", windows[package]["if"])
        self.assertNotIn("always()", windows[package]["if"])
        linux = workflow["jobs"]["linux"]["steps"]
        tests = next(i for i, step in enumerate(linux) if step.get("name") == "Test GUI using virtual X11 display")
        package = next(i for i, step in enumerate(linux) if step.get("name") == "Package Linux installer")
        self.assertLess(tests, package)
        self.assertIn("inputs.release_validation", linux[package]["if"])


if __name__ == "__main__":
    unittest.main()
