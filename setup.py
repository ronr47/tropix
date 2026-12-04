import os
import sys
from setuptools import Extension, setup

if sys.platform == "win32":
    extra_compile_args = ["/O2", "/std:c11"]
else:
    extra_compile_args = ["-O3", "-Wall", "-Wextra", "-std=c11"]

if os.environ.get("TROPIX_NATIVE") == "1" and sys.platform != "win32":
    extra_compile_args.append("-march=native")

ext_modules = [
    Extension(
        name="tropix._tropical_engine",
        sources=["src/tropical_engine.c"],
        include_dirs=["include"],
        extra_compile_args=extra_compile_args,
    )
]

setup(ext_modules=ext_modules)
