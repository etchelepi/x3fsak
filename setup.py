"""Build step for x3fsak. The project metadata is in pyproject.toml.

x3fsak loads libx3fsak with ctypes, so the C library is a plain shared library, not a Python
extension module, and it does not depend on the Python version.

  Windows:  the package ships x3fsak/libx3fsak.dll, built with MinGW-w64 (make in csrc/).
            Nothing is compiled during pip install.
  Others:   pip install compiles csrc/*.c into x3fsak/libx3fsak.so with the system C compiler
            (gcc or clang). On Linux that needs gcc, e.g. apt install gcc.

Wheels are tagged py3-none-<platform>: one wheel per platform, for every Python 3 version.
"""
import os
import sys

from setuptools import Extension, setup
from setuptools.command.bdist_wheel import bdist_wheel
from setuptools.command.build_ext import build_ext
from setuptools.dist import Distribution

WINDOWS = sys.platform == "win32"
SRCS = ["csrc/x3fsak.c", "csrc/x3_camf.c", "csrc/x3_print.c"]
WIN_DLL = os.path.join("x3fsak", "libx3fsak.dll")


class BuildSharedLib(build_ext):
	"""Builds libx3fsak with the name the package loads: no Python ABI suffix, no PyInit_ export."""

	def get_ext_filename(self, ext_name):
		return os.path.join(*ext_name.split(".")) + (".dylib" if sys.platform == "darwin" else ".so")

	def get_export_symbols(self, ext):
		return ext.export_symbols


class PlatformWheel(bdist_wheel):
	"""The wheel holds a native library, so it is per platform, but any Python 3 can load it."""

	def finalize_options(self):
		super().finalize_options()
		self.root_is_pure = False

	def get_tag(self):
		return ("py3", "none", super().get_tag()[2])


class BinaryDistribution(Distribution):
	"""Marks the package as platform specific on Windows too, where nothing is compiled."""

	def has_ext_modules(self):
		return True


if WINDOWS:
	if not os.path.isfile(WIN_DLL) and "sdist" not in sys.argv:
		sys.exit("%s is missing: build it with MinGW-w64 (make in csrc/), then install again." % WIN_DLL)
	ext_modules = []
	package_data = {"x3fsak": ["libx3fsak.dll"]}
else:
	ext_modules = [Extension(
		"x3fsak.libx3fsak",
		sources=SRCS,
		include_dirs=["csrc"],
		extra_compile_args=["-std=c99", "-pthread"],
		extra_link_args=["-pthread"],
	)]
	package_data = {}

setup(
	ext_modules=ext_modules,
	package_data=package_data,
	cmdclass={"build_ext": BuildSharedLib, "bdist_wheel": PlatformWheel},
	distclass=BinaryDistribution,
)
