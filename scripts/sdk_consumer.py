"""Stage the installed SDK consumer and its build-time deployment helpers."""

from pathlib import Path
import shutil


def stage_consumer_source(root: Path, workspace: Path) -> Path:
    fixture = Path("tests/platform/sdk_consumer")
    source = workspace / fixture
    shutil.copytree(root / fixture, source, dirs_exist_ok=True)
    utilities = workspace / "cmake"
    utilities.mkdir(exist_ok=True)
    for name in ("deploy_desktop_runtime.cmake", "DeployDesktopRuntime.cmake"):
        shutil.copy2(root / "cmake" / name, utilities / name)
    return source
