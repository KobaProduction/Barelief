import argparse
import contextlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
import run_clang_tidy
from quality_scope import ScopeSelection
from quality_compile_context import CompileContext


def options(**overrides):
    values = dict(executable=None, build_path="cmake-build-release", jobs=None, context_build_path=[], embedded_executable=None,
                  full=False, scope="auto", code_scope="all", from_ref=None, to_ref=None,
                  extra_arg=["-xc++"], extra_arg_before=["-std=c++23"], files=[])
    return argparse.Namespace(**(values | overrides))


class LocalProfileTests(unittest.TestCase):
    def test_explicit_local_profiles_are_validated_and_root_relative(self):
        with tempfile.TemporaryDirectory() as directory:
            root=Path(directory).resolve()
            self.assertEqual(run_clang_tidy.local_profiles(root),{})
            folder=root / '.agent-workspace';folder.mkdir()
            path=folder / 'quality-contexts.json'
            path.write_text(json.dumps({'context_build_paths':['build-sdk'], 'embedded_executable':'tools/clang-tidy.exe'}))
            config=run_clang_tidy.local_profiles(root)
            self.assertEqual(config['context_build_paths'],['build-sdk'])
            self.assertEqual(config['embedded_executable'],str(root / 'tools/clang-tidy.exe'))
            for invalid in ([], {'unexpected':1}, {'context_build_paths':'build'}, {'context_build_paths':['']}, {'embedded_executable':42}):
                path.write_text(json.dumps(invalid))
                with self.subTest(config=invalid),self.assertRaises(ValueError):
                    run_clang_tidy.local_profiles(root)

    def test_environment_and_cli_override_local_tool_selection(self):
        config={'context_build_paths':['local-build'],'embedded_executable':'local-tool'}
        with patch.object(run_clang_tidy,'local_profiles',return_value=config),patch.dict(
                os.environ,{'QUALITY_CONTEXT_BUILD_PATHS':'env-build','ESP_CLANG_TIDY':'env-tool'}):
            args=run_clang_tidy.arguments([])
            self.assertEqual(args.context_build_path,['env-build'])
            self.assertEqual(args.embedded_executable,'env-tool')
            args=run_clang_tidy.arguments(['--embedded-executable','cli-tool'])
            self.assertEqual(args.embedded_executable,'cli-tool')


class ScopeDispatchTests(unittest.TestCase):
    def setUp(self):
        self.environment = patch.dict(os.environ, {"QUALITY_FULL": "0"})
        self.environment.start()
        self.addCleanup(self.environment.stop)

    def selected(self, args):
        with contextlib.redirect_stdout(io.StringIO()):
            return run_clang_tidy.selected_files(args, Path.cwd())

    def test_explicit_focused_files_are_sorted_and_deduplicated(self):
        with patch.object(run_clang_tidy, "select_scope") as selector:
            result = self.selected(options(files=["b.hpp", "a.cpp", "b.hpp"]))
        self.assertEqual(result, tuple(str(Path(name).resolve()) for name in ["a.cpp", "b.hpp"]))
        selector.assert_not_called()

    def test_full_overrides_focused_files(self):
        for overrides in [{"full": True}, {"scope": "full"}]:
            with self.subTest(overrides=overrides), patch.object(
                run_clang_tidy, "select_scope", return_value=ScopeSelection(True, (str(Path("header.hpp").resolve()),), "full")
            ) as selector:
                self.assertEqual(self.selected(options(files=["ignored.cpp"], **overrides)), (str(Path("header.hpp").resolve()),))
                self.assertTrue(selector.call_args.kwargs["full"])

    def test_environment_full_overrides_focused_files(self):
        with patch.dict(os.environ, {"QUALITY_FULL": "1"}), patch.object(
            run_clang_tidy, "select_scope", return_value=ScopeSelection(True, (str(Path("header.hpp").resolve()),), "full")
        ) as selector:
            self.assertEqual(self.selected(options(files=["ignored.cpp"])), (str(Path("header.hpp").resolve()),))
            self.assertTrue(selector.call_args.kwargs["full"])

    def test_git_range_is_forwarded_before_file_filtering(self):
        with patch.object(run_clang_tidy, "select_scope", return_value=ScopeSelection(False, (), "range")) as selector:
            self.selected(options(from_ref="base", to_ref="head"))
        self.assertEqual(selector.call_args.kwargs["from_ref"], "base")
        self.assertEqual(selector.call_args.kwargs["to_ref"], "head")

    def test_default_production_and_explicit_test_category_are_separate(self):
        root = Path.cwd().resolve()
        production = str(root / "apps" / "sample.cpp")
        test = str(root / "tests" / "sample.cpp")
        scope = ScopeSelection(True, (production, test), "full")
        with patch.object(run_clang_tidy, "select_scope", return_value=scope):
            self.assertEqual(self.selected(options(code_scope="production")), (production,))
            self.assertEqual(self.selected(options(code_scope="tests")), (test,))
            self.assertEqual(self.selected(options(code_scope="all")), (production, test))
        self.assertEqual(run_clang_tidy.test_policy(root / "apps/sample.cpp", root), ([], "production 20/15"))
        scenario_options, scenario = run_clang_tidy.test_policy(root / "tests/sample_tests.cpp", root)
        self.assertEqual(scenario_options, ["--config-file=" + str(root / "tests/.clang-tidy")])
        self.assertEqual(scenario, "test scenario 60/25")
        for driver in run_clang_tidy.SCENARIO_DRIVERS:
            driver_options, driver_category = run_clang_tidy.test_policy(root / driver, root)
            self.assertEqual(driver_options, scenario_options)
            self.assertEqual(driver_category, scenario)
        for support in ("builder.hpp", "oracle.h", "fixture.cpp", "platform/sdk_consumer/main.cpp"):
            options_for_support, category = run_clang_tidy.test_policy(root / "tests" / support, root)
            self.assertEqual(options_for_support, ["--config-file=" + str(root / ".clang-tidy")])
            self.assertEqual(category, "test support 20/15")

    def test_explicit_cross_category_fails_even_with_force_full(self):
        for full in (False, True):
            with self.subTest(full=full), self.assertRaises(ValueError):
                self.selected(options(files=["tests/sample.cpp"], code_scope="production", full=full))

    def test_quality_full_does_not_change_test_category(self):
        root = Path.cwd().resolve()
        test = str(root / "tests" / "sample.hpp")
        scope = ScopeSelection(True, (str(root / "apps/sample.cpp"), test), "full")
        with patch.dict(os.environ, {"QUALITY_FULL": "1"}), patch.object(
            run_clang_tidy, "select_scope", return_value=scope
        ):
            self.assertEqual(self.selected(options(code_scope="tests")), (test,))


class CommandDispatchTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name).resolve()
        self.owner = self.root / "owner.cpp"
        self.owner.write_text('#include "inline.hpp"')
        entries = [{"directory": str(self.root), "file": str(self.owner),
                    "arguments": ["clang++", "-c", str(self.owner)]}]
        (self.root / "compile_commands.json").write_text(json.dumps(entries))
        self.header = self.root / "inline.hpp"
        self.header.write_text("inline int value() { return 1; }")
        self.context = CompileContext(self.header,self.root,("clang++", "-c", str(self.header)),
                                      self.root / "compile_commands.json")
        self.environment = patch.dict(os.environ, {
            "QUALITY_FULL": "0", "QUALITY_JOBS": "auto",
            "PRE_COMMIT_FROM_REF": "", "PRE_COMMIT_TO_REF": "",
            "QUALITY_PROGRESS_FILE": str(self.root / "progress.jsonl"),
        })
        self.environment.start()
        self.addCleanup(self.environment.stop)

    def test_direct_desktop_check_preserves_all_variants_without_external_profiles(self):
        database = self.root / "compile_commands.json"
        entry = json.loads(database.read_text())[0]
        variant = dict(entry, arguments=entry["arguments"] + ["-DFEATURE"])
        database.write_text(json.dumps([entry, variant]))
        args = options(build_path=str(self.root), files=[str(self.owner)], code_scope="production",
                       context_build_path=["missing-external-profile"])
        with patch.object(run_clang_tidy, "__file__", str(self.root / "scripts/run_clang_tidy.py")), patch.object(
            run_clang_tidy.shutil, "which", return_value="clang-tidy"
        ), patch.object(run_clang_tidy, "run_jobs", return_value=0) as scheduler:
            self.assertEqual(run_clang_tidy.run(args), 0)
            self.assertEqual(len(scheduler.call_args.args[0]), 2)
            args.files = [str(self.header)]
            with self.assertRaisesRegex(ValueError, "profile is missing"):
                run_clang_tidy.run(args)

    def test_ci_partitions_keep_every_profile_once_with_fallback_only_on_runner_zero(self):
        primary = self.root / "compile_commands.json"
        entries = json.loads(primary.read_text())
        entries.append(dict(entries[0], arguments=entries[0]["arguments"] + ["-DFEATURE"]))
        files = [self.owner, self.header]
        for index in range(12):
            source = self.root / f"unit{index}.cpp"
            source.write_text("int value;")
            files.append(source)
            entries.append(dict(entries[0], file=str(source), arguments=["clang++", "-c", str(source)]))
        primary.write_text(json.dumps(entries))
        fallback = self.root / "extra"
        fallback.mkdir()
        board = self.root / "board.cpp"
        header = self.root / "board.h"
        board.write_text('#include "board.h"')
        header.write_text("int board;")
        files.extend([board, header])
        (fallback / "compile_commands.json").write_text(json.dumps([
            dict(entries[0], file=str(board), arguments=["clang++", "-c", str(board)])]))
        selection = ScopeSelection(True, tuple(map(str, files)), "full")
        args = options(build_path=str(self.root), context_build_path=[str(fallback)], code_scope="production")
        with patch.object(run_clang_tidy, "__file__", str(self.root / "scripts/run_clang_tidy.py")), \
                patch.object(run_clang_tidy, "select_scope", return_value=selection), \
                patch.object(run_clang_tidy.shutil, "which", return_value="clang-tidy"), \
                patch.object(run_clang_tidy, "run_jobs", return_value=0) as scheduler:
            self.assertEqual(run_clang_tidy.run(args), 0)
            expected = [task.command for task in scheduler.call_args.args[0]]
            self.assertEqual(len(expected), len(files) + 2)
            combined = []
            for index in range(4):
                args.context_build_path = [str(fallback)] if index == 0 else []
                with patch.dict(os.environ, {"GITHUB_ACTIONS": "true", "QUALITY_SHARD_INDEX": str(index),
                        "QUALITY_SHARD_COUNT": "4", "GITHUB_STEP_SUMMARY": str(self.root / "summary")}):
                    scheduler.reset_mock()
                    self.assertEqual(run_clang_tidy.run(args), 0)
                    if scheduler.called:
                        combined.extend(task.command for task in scheduler.call_args.args[0])
            self.assertCountEqual(combined, expected)
        with self.assertRaisesRegex(ValueError, "partition"):
            run_clang_tidy.ci_partition((), self.root, (), 4, 4)

    def test_keeps_header_main_file_and_existing_policy_arguments(self):
        args = options(build_path=str(self.root), files=[str(self.header)], jobs=3)
        with patch.object(run_clang_tidy.shutil, "which", return_value="clang-tidy"), patch.object(
            run_clang_tidy, "run_jobs", return_value=1
        ) as scheduler, patch.object(run_clang_tidy, "load_contexts", return_value=(self.context,)), patch.object(
            run_clang_tidy, "contexts_for", return_value=(self.context,)
        ), patch.object(run_clang_tidy, "embedded_target", return_value=None), patch.object(run_clang_tidy, "materialize", return_value=self.root), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(run_clang_tidy.run(args), 1)
        tasks = scheduler.call_args.args[0]
        self.assertEqual(len(tasks), 1)
        self.assertEqual(tasks[0].command[-1], str(self.header))
        self.assertIn("--extra-arg=-xc++", tasks[0].command)
        self.assertIn("--extra-arg-before=-std=c++23", tasks[0].command)
        self.assertEqual(scheduler.call_args.kwargs["jobs"], 3)
        self.assertFalse(any("header-filter" in value for value in tasks[0].command))

    def test_official_clang_database_selects_pinned_embedded_tool(self):
        entry = {"directory": str(self.root), "file": str(self.owner),
                 "arguments": ["clang++", "--target=xtensa-esp-elf", "-mcpu=esp32s3", "-c", str(self.owner)]}
        (self.root / "compile_commands.json").write_text(json.dumps([entry]))
        args = options(build_path=str(self.root), files=[str(self.owner)], executable="host-tidy",
                       embedded_executable="esp-tidy", extra_arg=[], extra_arg_before=["-xc++", "-std=c++23"])
        tools = {"host-tidy": "host-tidy.exe", "esp-tidy": "official-esp-tidy.exe"}
        with patch.object(run_clang_tidy, "__file__", str(self.root / "scripts/run_clang_tidy.py")), patch.object(
            run_clang_tidy.shutil, "which", side_effect=tools.get
        ), patch.object(
            run_clang_tidy, "run_jobs", return_value=0
        ) as scheduler, patch.object(run_clang_tidy, "materialize", return_value=self.root), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(run_clang_tidy.run(args), 0)
        tasks = scheduler.call_args.args[0]
        self.assertEqual(len(tasks), 1)
        self.assertEqual(tasks[0].command[0], "official-esp-tidy.exe")
        self.assertIn("--extra-arg-before=-xc++", tasks[0].command)
        self.assertNotIn("--extra-arg=-xc++", tasks[0].command)

    def test_fragment_uses_real_owner_main_and_exact_header_filter(self):
        args = options(build_path=str(self.root), files=[str(self.header)])
        with patch.object(run_clang_tidy, "__file__", str(self.root / "scripts/run_clang_tidy.py")), patch.object(
            run_clang_tidy.shutil, "which", return_value="clang-tidy"
        ), patch.object(run_clang_tidy, "is_fragment", return_value=True), patch.object(
            run_clang_tidy, "run_jobs", return_value=0
        ) as scheduler, patch.object(run_clang_tidy, "materialize", return_value=self.root), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(run_clang_tidy.run(args), 0)
        task = scheduler.call_args.args[0][0]
        self.assertEqual(task.command[-1], str(self.owner.resolve()))
        self.assertIn("--header-filter=" + run_clang_tidy.exact_header_filter(self.header.resolve()), task.command)
        self.assertNotIn("-include", task.command)

    def test_missing_database_fails(self):
        with self.assertRaisesRegex(ValueError, "compile_commands"):
            run_clang_tidy.run(options(build_path=str(self.root / "missing")))

    def test_missing_tool_fails(self):
        with patch.object(run_clang_tidy.shutil, "which", return_value=None):
            with self.assertRaisesRegex(ValueError, "Install clang-tidy"):
                run_clang_tidy.run(options(build_path=str(self.root)))

    def test_missing_explicit_file_fails(self):
        args = options(build_path=str(self.root), files=[str(self.root / "missing.cpp")])
        with patch.object(run_clang_tidy.shutil, "which", return_value="clang-tidy"), contextlib.redirect_stdout(io.StringIO()):
            with self.assertRaisesRegex(ValueError, "source is missing"):
                run_clang_tidy.run(args)


if __name__ == "__main__":
    unittest.main()
