import os
import subprocess
import sys
from pathlib import Path
from setuptools import setup
from setuptools.command.build_py import build_py


def _build_shared_lib(out_dir: Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    if sys.platform == "win32":
        target = out_dir / "tropical_engine.dll"
        cmd = ["cl", "/nologo", "/LD", "/O2", "/std:c11", "/Iinclude", "src/tropical_engine.c", f"/Fe{target}"]
    else:
        ext = ".dylib" if sys.platform == "darwin" else ".so"
        target = out_dir / f"libtropical_engine{ext}"
        cflags = ["-O3", "-Wall", "-Wextra", "-std=c11", "-fPIC", "-shared", "-Iinclude"]
        if os.environ.get("TROPIX_NATIVE") == "1" and sys.platform != "win32":
            cflags.append("-march=native")
        cmd = ["cc", *cflags, "src/tropical_engine.c", "-o", str(target)]
    subprocess.run(cmd, check=True)


class BuildPyWithSharedLib(build_py):
    def run(self) -> None:
        super().run()
        pkg_build_dir = Path(self.build_lib) / "tropix"
        _build_shared_lib(pkg_build_dir)


setup(cmdclass={"build_py": BuildPyWithSharedLib})
