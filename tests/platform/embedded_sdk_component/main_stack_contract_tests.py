"""Compile the stock entrypoint with refused and supported main-stack sizes."""

import json
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "scripts"))
from quality_compile_context import command_arguments


def syntax_command(database: Path, source: Path) -> tuple[list[str], Path]:
    entries = json.loads(database.read_text(encoding="utf-8"))
    entry = next(value for value in entries
                 if Path(value["file"]).resolve() == source.resolve()
                 and "main_uart" in value.get("output", value.get("command", "")))
    arguments = iter(command_arguments(entry))
    result = []
    for argument in arguments:
        if argument == "-o":
            next(arguments)
        elif argument != "-c":
            result.append(argument)
    return result + ["-fsyntax-only", "-UCONFIG_ESP_MAIN_TASK_STACK_SIZE"], Path(entry["directory"])


def check(command: list[str], directory: Path, stack: int, accepted: bool) -> None:
    result = subprocess.run(command + [f"-DCONFIG_ESP_MAIN_TASK_STACK_SIZE={stack}"],
                            cwd=directory, text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, timeout=60)
    if accepted:
        passed = result.returncode == 0
    else:
        passed = (result.returncode != 0 and
                  "CONFIG_ESP_MAIN_TASK_STACK_SIZE must be at least 16384 bytes for stock bootstrap" in result.stdout)
    if not passed:
        raise AssertionError(f"main stack {stack}: expected accepted={accepted}, "
                             f"exit={result.returncode}\n{result.stdout}")
    print(f"PASS stock entrypoint main stack {stack}: accepted={accepted}")


if __name__ == "__main__":
    command, directory = syntax_command(Path(sys.argv[1]), Path(sys.argv[2]))
    check(command, directory, 3584, False)
    check(command, directory, 8192, False)
    check(command, directory, int(sys.argv[3]), True)
