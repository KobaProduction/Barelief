"""Regression checks for push-test selection and the release packaging gate."""

import hashlib
import json
import os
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
                self.assertEqual(run_ctest.build_tools(root), (str(cmake), str(ctest)))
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
                self.assertEqual(run_ctest.build_tools(root), ("installed-cmake", "installed-ctest"))

    def test_build_failure_stops_the_gate_before_testing(self):
        with patch("quality_cpu.available_core_count", return_value=16), patch.dict(os.environ, {"CMAKE_BUILD_PARALLEL_LEVEL": ""}), \
                patch("run_ctest.activate"), patch("run_ctest.prepare_release"), patch("run_ctest.smoke_installed_sdk"), \
                patch("run_ctest.build_tools", return_value=("cmake", "ctest")), \
                patch("run_ctest.subprocess.run", side_effect=subprocess.CalledProcessError(1, "cmake")) as execute:
            self.assertEqual(run_ctest.main(ROOT), 1)
            execute.assert_called_once_with(
                ["cmake", "--build", "--preset", "release", "--target", "barelief-all-tests",
                 "--parallel", "8"], cwd=ROOT, env=run_ctest.git_child_environment(), check=True)

    def test_test_failure_is_returned_to_the_hook(self):
        results = [SimpleNamespace(returncode=0), SimpleNamespace(returncode=8)]
        with patch.dict(os.environ, {"CMAKE_BUILD_PARALLEL_LEVEL": "3"}), \
                patch("run_ctest.activate"), patch("run_ctest.prepare_release"), patch("run_ctest.smoke_installed_sdk"), \
                patch("run_ctest.build_tools", return_value=("cmake", "ctest")), patch("run_ctest.verify_checkout"), \
                patch("run_ctest.subprocess.run", side_effect=results) as execute:
            self.assertEqual(run_ctest.main(ROOT), 8)
            environment = run_ctest.git_child_environment()
            self.assertEqual(execute.call_args_list, [
                call(["cmake", "--build", "--preset", "release", "--target", "barelief-all-tests",
                      "--parallel", "3"], cwd=ROOT, env=environment, check=True),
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
            cmake, _ = run_ctest.build_tools(root)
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
        with patch("run_ctest.activate"), patch("run_ctest.build_tools", return_value=("cmake", "ctest")), \
                patch("run_ctest.release_is_current", return_value=False), \
                patch("run_ctest.resolve", return_value={"identity": {"build": "current-checkout"}}), \
                patch("run_ctest.subprocess.run", side_effect=subprocess.CalledProcessError(7, "cmake")) as execute:
            self.assertEqual(run_ctest.main(ROOT), 7)
            self.assertEqual(execute.call_count, 1)
            self.assertEqual(execute.call_args.args[0][:3], ["cmake", "--preset", "sdk-pc"])

    def test_installed_sdk_consumer_failure_blocks_the_desktop_gate(self):
        failure = subprocess.CalledProcessError(9, "ctest")
        with (
            patch("run_ctest.activate"), patch("run_ctest.prepare_release") as prepare,
            patch("run_ctest.build_tools", return_value=("cmake", "ctest")),
            patch("run_ctest.smoke_installed_sdk", side_effect=failure) as consumer,
            patch("run_ctest.subprocess.run") as execute,
        ):
            self.assertEqual(run_ctest.main(ROOT), 9)
            prepare.assert_called_once_with(ROOT, "cmake")
            consumer.assert_called_once_with(ROOT, "cmake", "ctest")
            execute.assert_not_called()

    def test_auto_push_updates_only_the_existing_dev_test_targets(self):
        with tempfile.TemporaryDirectory() as temporary, patch.dict(os.environ, {"CMAKE_BUILD_PARALLEL_LEVEL": ""}), \
                patch("quality_cpu.available_core_count", return_value=7):
            root = Path(temporary)
            build = root / "cmake-build-dev"
            build.mkdir()
            (build / "CTestTestfile.cmake").touch()
            (build / "CMakeCache.txt").write_text(
                f"CMAKE_HOME_DIRECTORY:INTERNAL={root}\nBUILD_GUI:BOOL=ON\nBUILD_TESTING:BOOL=ON\n"
                "CMAKE_BUILD_TYPE:STRING=RelWithDebInfo\n"
                "BARELIEF_BUILD_CORE_FROM_SOURCE:BOOL=ON\nBARELIEF_BUILD_SDK_FOR_QUALITY:BOOL=ON\n"
                "BARELIEF_DEV_TELEMETRY:BOOL=ON\n", encoding="utf-8")
            environment = run_ctest.git_child_environment()
            with (
                patch("run_ctest.activate"), patch("run_ctest.build_tools", return_value=("cmake", "ctest")),
                patch("run_ctest.prepare_release") as prepare, patch("run_ctest.smoke_installed_sdk") as consumer,
                patch("run_ctest.verify_checkout") as verify,
                patch("run_ctest.subprocess.run", return_value=SimpleNamespace(returncode=0)) as run,
            ):
                self.assertEqual(run_ctest.main(root, "auto"), 0)
            prepare.assert_not_called()
            consumer.assert_not_called()
            verify.assert_called_once_with(root, "dev")
            self.assertEqual(run.call_args_list, [
                call(["cmake", "--build", "--preset", "dev", "--target", "barelief-all-tests", "--parallel", "3"],
                     cwd=root, env=environment, check=True),
                call(["ctest", "--preset", "dev-all", "--no-tests=error"], cwd=root, env=environment),
            ])

    def test_auto_push_prefers_current_release_application_over_configure_only_dev(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            identity = {"build": "current-checkout", "version": "current-version"}
            for preset, configuration in (("dev", "RelWithDebInfo"), ("release", "Release")):
                build = root / f"cmake-build-{preset}"
                build.mkdir()
                (build / "CTestTestfile.cmake").touch()
                (build / "CMakeCache.txt").write_text(
                    f"CMAKE_HOME_DIRECTORY:INTERNAL={root}\nCMAKE_BUILD_TYPE:STRING={configuration}\n"
                    "BUILD_GUI:BOOL=ON\nBUILD_TESTING:BOOL=ON\nBARELIEF_BUILD_CORE_FROM_SOURCE:BOOL=ON\n"
                    "BARELIEF_BUILD_SDK_FOR_QUALITY:BOOL=ON\nBARELIEF_DEV_TELEMETRY:BOOL=ON\n", encoding="utf-8")
                (build / "build-identity.json").write_text(json.dumps(identity), encoding="utf-8")
            binary = root / "cmake-build-release" / "bin"
            binary.mkdir()
            (binary / ("Barelief.exe" if os.name == "nt" else "Barelief")).touch()
            with patch("run_ctest.resolve", return_value={"identity": identity}):
                self.assertEqual(run_ctest.select_preset(root), "release")
            with patch("run_ctest.resolve", return_value={"identity": {**identity, "build": "new-checkout"}}):
                self.assertEqual(run_ctest.select_preset(root), "dev")

    def test_source_change_after_build_stops_before_ctest(self):
        with (
            patch("run_ctest.activate"), patch("run_ctest.build_tools", return_value=("cmake", "ctest")),
            patch("run_ctest.verify_checkout", side_effect=ValueError("Build identity does not match")),
            patch("run_ctest.subprocess.run", return_value=SimpleNamespace(returncode=0)) as run,
        ):
            self.assertEqual(run_ctest.main(ROOT, "dev"), 1)
        run.assert_called_once()
        self.assertEqual(run.call_args.args[0][:4], ["cmake", "--build", "--preset", "dev"])

    def test_push_and_release_presets_have_separate_selection(self):
        data = json.loads((ROOT / "CMakePresets.json").read_text())
        presets = {preset["name"]: preset for preset in data["testPresets"]}
        self.assertEqual(presets["local-push"]["inherits"], "release-all")
        self.assertEqual(presets["release"]["inherits"], "quick-tests")
        self.assertEqual(presets["quick-tests"]["filter"], {"include": {"label": "^quick$"}})
        self.assertEqual(presets["unit-tests"]["filter"], {"include": {"label": "^unit$"}})
        self.assertEqual(presets["release-smoke"]["filter"], {"include": {"label": "^smoke$"}})
        self.assertEqual(presets["release-ui"]["filter"]["include"]["label"], "^ui$")
        self.assertEqual(presets["parallel-tests"]["execution"]["noTestsAction"], "error")
        self.assertEqual(presets["release-validation"]["inherits"], "release-all")
        for name in ("release-validation", "release-all", "parallel-tests"):
            self.assertNotIn("filter", presets[name])
        builds = {preset["name"]: preset for preset in data["buildPresets"]}
        for preset in builds.values():
            if not preset.get("hidden"):
                self.assertNotIn("jobs", preset)
        for profile in ("dev", "release"):
            for selection in ("quick", "all"):
                bundle = builds[f"{profile}-{selection}"]
                self.assertEqual(bundle["configurePreset"], profile)
                self.assertEqual(bundle["targets"], ["all", f"barelief-{selection}-tests"])

    def test_dev_stages_partition_tests_in_one_build_directory(self):
        data = json.loads((ROOT / "CMakePresets.json").read_text())
        presets = {preset["name"]: preset for preset in data["testPresets"]}
        for name in ("dev", "dev-extended", "dev-deep", "dev-all"):
            self.assertEqual(presets[name]["configurePreset"], "dev")
        self.assertEqual(presets["dev"]["inherits"], "quick-tests")
        self.assertEqual(presets["dev-extended"]["filter"], {
            "exclude": {"label": "^(quick|research|measurement|audit|native|long)$"},
        })
        self.assertEqual(presets["dev-deep"]["inherits"], "deep-tests")
        self.assertEqual(presets["release-long"]["inherits"], "deep-tests")
        self.assertEqual(presets["deep-tests"]["filter"], {
            "include": {"label": "^(research|measurement|audit|native|long)$"},
            "exclude": {"label": "^quick$"},
        })
        self.assertNotIn("filter", presets["dev-all"])
        self.assertEqual(presets["dev-all"]["inherits"], "parallel-tests")

    def test_push_stops_before_build_on_lint_failure(self):
        config = yaml.load((ROOT / ".pre-commit-config.yaml").read_text(), Loader=yaml.BaseLoader)
        automatic = [hook["id"] for repo in config["repos"] for hook in repo["hooks"]
                     if "pre-push" in hook.get("stages", config["default_stages"])]
        self.assertEqual(config["fail_fast"], "true")
        self.assertEqual(automatic, ["quality-tools", "checkdeps", "quality-database",
                                     "clang-tidy", "clazy", "ctest-push"])

    def test_refresh_only_regenerates_ninja_rules_and_propagates_errors(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            build = root / "cmake-build-dev"
            build.mkdir()
            (build / "CMakeCache.txt").write_text(f"CMAKE_HOME_DIRECTORY:INTERNAL={root}\n", encoding="utf-8")
            with patch("run_ctest.executable", return_value="ninja"), patch("run_ctest.subprocess.run") as execute:
                execute.return_value.returncode = 9
                self.assertEqual(run_ctest.refresh_dev(root), 9)
                self.assertEqual(execute.call_args.args[0], ["ninja", "-C", str(build), "build.ninja"])
                with self.assertRaises(ValueError):
                    run_ctest.refresh_dev(root / "different-checkout")
                execute.assert_called_once()

    def test_ci_requires_quality_once_before_all_platform_builds(self):
        def workflow(name):
            return yaml.load((ROOT / ".github/workflows" / name).read_text(), Loader=yaml.BaseLoader)

        ci = workflow("ci.yml")
        self.assertEqual(ci["on"]["push"], {"branches-ignore": ["release"]})
        self.assertIn("pull_request", ci["on"])
        self.assertEqual(ci["concurrency"]["cancel-in-progress"], "true")
        jobs = ci["jobs"]
        self.assertEqual(jobs["quality"]["uses"], "./.github/workflows/code-quality.yml")
        self.assertIn("github.event.before", jobs["quality"]["with"]["base_sha"])
        self.assertIn("github.event.pull_request.base.sha", jobs["quality"]["with"]["base_sha"])
        for name, file in (("desktop", "windows.yml"), ("esp32-sdk", "esp32-sdk.yml")):
            self.assertEqual(jobs[name]["uses"], "./.github/workflows/" + file)
            self.assertEqual(jobs[name]["needs"], "quality")
            self.assertNotIn("always()", jobs[name].get("if", ""))
        for file in ("windows.yml", "esp32-sdk.yml", "code-quality.yml"):
            self.assertEqual(workflow(file)["env"]["CMAKE_BUILD_PARALLEL_LEVEL"], "${{ vars.CMAKE_BUILD_PARALLEL_LEVEL }}")
            events = workflow(file)["on"]
            self.assertIn("workflow_call", events)
            self.assertNotIn("push", events)
            self.assertNotIn("pull_request", events)
        quality = workflow("code-quality.yml")["jobs"]
        analysis = quality["function-quality"]
        self.assertEqual(analysis["needs"], "plan")
        self.assertEqual(analysis["strategy"]["matrix"]["shard"], "${{ fromJSON(needs.plan.outputs.shards) }}")
        self.assertIn("Quality-tool regression tests", [s.get("name") for s in quality["plan"]["steps"]])
        steps = analysis["steps"]
        by_name = {s["name"]: s for s in steps if "name" in s}
        self.assertNotIn("Quality-tool regression tests", by_name)
        self.assertEqual(by_name["Select verified Git range and compiler profiles"]["env"]["QUALITY_VERIFIED_BASE"],
                         "${{ needs.plan.outputs.base }}")
        self.assertEqual(by_name["clang-tidy"]["env"], {
            "QUALITY_SHARD_INDEX": "${{ matrix.shard }}", "QUALITY_SHARD_COUNT": "${{ strategy.job-total }}"})
        self.assertLess(steps.index(by_name["Prepare pinned Clazy"]), steps.index(by_name["clang-tidy"]))
        for name in ("Cache pinned Clazy", "Prepare pinned Clazy", "Clazy"):
            self.assertEqual(by_name[name]["if"], "strategy.job-total == 1 || matrix.shard == 1")
        self.assertNotIn("cmake --build", by_name["Prepare C++ compilation database"]["run"])
        self.assertLess(steps.index(by_name["clang-tidy"]), steps.index(by_name["Clazy"]))
        self.assertNotIn("always()", by_name["Clazy"].get("if", ""))

    def test_desktop_ci_builds_apps_and_selected_tests_together(self):
        workflow = yaml.load((ROOT / ".github/workflows/windows.yml").read_text(encoding="utf-8"), Loader=yaml.BaseLoader)
        self.assertEqual(workflow["env"]["CMAKE_CXX_COMPILER_LAUNCHER"], "sccache")
        self.assertEqual(workflow["env"]["CMAKE_C_COMPILER_LAUNCHER"], "sccache")
        windows = workflow["jobs"]["build"]
        self.assertNotIn("strategy", windows)
        self.assertEqual(windows["name"], "build (Release)")
        configure = next(step["run"] for step in windows["steps"] if step.get("name") == "Configure")
        self.assertIn("-DCMAKE_BUILD_TYPE=Release", configure)
        self.assertIn("'--configuration', 'Release'", configure)
        self.assertNotIn("matrix.configuration", str(windows))
        for job in ("build", "linux"):
            steps = workflow["jobs"][job]["steps"]
            builds = [step["run"] for step in steps if "cmake --build build" in step.get("run", "")]
            self.assertEqual(len(builds), 1)
            self.assertNotIn("--parallel", builds[0])
            self.assertIn("--target all", builds[0])
            self.assertIn("barelief-quick-tests", builds[0])
            self.assertIn("barelief-all-tests", builds[0])
            self.assertIn("--require-clean --verify-build build/build-identity.json", builds[0])
            self.assertTrue(any(step.get("uses", "").startswith("mozilla-actions/sccache-action@") for step in steps))
        steps = {step.get("name"): step for step in windows["steps"]}
        restore = steps["Restore Windows compiler cache"]
        save = steps["Save Windows compiler cache before testing"]
        self.assertEqual(windows["env"]["SCCACHE_GHA_ENABLED"], "false")
        self.assertEqual(restore["with"]["path"], save["with"]["path"])
        self.assertTrue(restore["with"]["key"].startswith(restore["with"]["restore-keys"]))
        self.assertIn(restore["id"] + ".outputs.cache-primary-key", save["with"]["key"])
        order = windows["steps"]
        self.assertLess(order.index(restore), order.index(steps["Configure"]))
        self.assertLess(order.index(steps["Build"]), order.index(save))
        self.assertLess(order.index(save), order.index(steps["Full desktop validation"]))
        full = "${{ github.event_name == 'push' || inputs.release_validation }}"
        self.assertEqual(steps["Build"]["env"]["FULL_TESTS"], full)
        self.assertEqual(steps["Full desktop validation"]["if"], full)
        self.assertEqual(steps["Quick tests"]["if"], "${{ github.event_name != 'push' && !inputs.release_validation }}")
        self.assertIn("-L '^quick$'", steps["Quick tests"]["run"])
        self.assertNotIn(" -L ", steps["Full desktop validation"]["run"])

    def test_portable_ci_builds_only_the_selected_suite(self):
        workflow = yaml.load((ROOT / ".github/workflows/windows.yml").read_text(encoding="utf-8"), Loader=yaml.BaseLoader)
        steps = workflow["jobs"]["portable"]["steps"]
        builds = [step for step in steps if step.get("run", "").startswith("cmake --build build")]
        self.assertEqual(len(builds), 2)
        quick_build, full_build = builds
        quick_test = next(step for step in steps if step.get("name") == "Quick portable tests")
        full_test = next(step for step in steps if step.get("name") == "Full portable release validation")
        self.assertEqual(quick_build["if"], quick_test["if"])
        self.assertEqual(full_build["if"], full_test["if"])
        self.assertEqual(quick_test["if"], "${{ !inputs.release_validation }}")
        self.assertEqual(full_test["if"], "${{ inputs.release_validation }}")
        self.assertLess(steps.index(quick_build), steps.index(quick_test))
        self.assertLess(steps.index(full_build), steps.index(full_test))
        self.assertTrue(quick_build["run"].endswith("--target barelief-quick-tests"))
        self.assertTrue(full_build["run"].endswith("--target all"))
        self.assertIn("-L '^quick$'", quick_test["run"])
        self.assertEqual(full_test["run"], "ctest --test-dir build --output-on-failure --no-tests=error")

    def test_release_promotion_and_manual_validation_require_full_gate(self):
        workflow = yaml.load((ROOT / ".github/workflows/release-validation.yml").read_text(), Loader=yaml.BaseLoader)
        self.assertEqual(workflow["on"]["push"]["branches"], ["release"])
        self.assertIn("workflow_dispatch", workflow["on"])
        job = workflow["jobs"]["validate-and-package"]
        self.assertEqual(set(job["needs"]), {"version", "quality"})
        self.assertEqual(workflow["jobs"]["esp32-sdk"]["needs"], "quality")
        self.assertNotIn("with", workflow["jobs"]["quality"])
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
            self.assertNotIn("push", required["on"])
        self.assertEqual(publish["permissions"]["contents"], "write")
        self.assertIn("inputs.publish", publish["if"])
        self.assertEqual(workflow["on"]["workflow_dispatch"]["inputs"]["publish"]["default"], "false")
        self.assertEqual(workflow["concurrency"]["cancel-in-progress"], "false")

    def test_linux_desktop_profiles_reuse_the_same_verified_dependencies(self):
        def workflow(name):
            path = ROOT / ".github/workflows" / name
            return yaml.load(path.read_text(encoding="utf-8"), Loader=yaml.BaseLoader)["jobs"]

        jobs = workflow("windows.yml")
        producer = jobs["linux-dependencies"]
        linux = jobs["linux"]
        self.assertEqual(linux["needs"], "linux-dependencies")
        self.assertEqual(producer["runs-on"], linux["runs-on"])
        self.assertEqual(linux["strategy"]["matrix"]["gui"], ["ON", "OFF"])
        steps = {step.get("name"): step for step in producer["steps"]}
        build = steps["Build and verify Linux PC dependencies"]
        self.assertIn("scripts/build-pc-dependencies.py", build["run"])
        self.assertIn('--full-tests', build['run'])
        self.assertIn("inputs.release_validation", build["env"]["RELEASE_VALIDATION"])
        published = steps["Upload installed Linux PC dependencies"]["with"]
        self.assertEqual(published["name"], "pc-dependencies-linux")
        self.assertEqual({Path(line).name for line in published["path"].splitlines()}, {"sdk", "core"})
        fetched = next(step for step in linux["steps"]
                       if step.get("name") == "Download installed Linux PC dependencies")["with"]
        self.assertEqual(fetched["name"], published["name"])
        self.assertTrue(fetched["path"].endswith("/pc-dependencies"))
        configure = next(step for step in linux["steps"] if step.get("name") == "Configure")
        self.assertIn('$dependencies/sdk;$dependencies/core', configure["run"])
        self.assertFalse(any("scripts/build-pc-dependencies.py" in step.get("run", "") for step in linux["steps"]))
        release = workflow("release-validation.yml")
        self.assertTrue(any(step.get("with", {}).get("name") == published["name"]
                            for step in release["publish"]["steps"]))

    def test_packaging_follows_full_tests_and_is_release_only(self):
        workflow = yaml.load((ROOT / ".github/workflows/windows.yml").read_text(), Loader=yaml.BaseLoader)
        self.assertNotIn("push", workflow["on"])
        self.assertIn("workflow_call", workflow["on"])
        windows = workflow["jobs"]["build"]["steps"]
        full = next(i for i, step in enumerate(windows) if step.get("name") == "Full desktop validation")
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
