"""Tests for the x3fsak package.

    python tests/test_x3fsak.py        (or: pytest tests)

Most tests need no camera files: they check that the library loads and that files which are not
X3Fs, or are truncated or corrupt, raise ValueError instead of crashing.

To also decode real files, point X3FSAK_TEST_DIR at a folder of Quattro X3Fs (X3FSAK_TEST_MAX
limits how many are read, default 5):

    X3FSAK_TEST_DIR=/path/to/x3fs python tests/test_x3fsak.py
"""
import glob
import os
import struct
import sys

import numpy as np

import x3fsak

LIB = x3fsak.ImgSet()


class Skip(Exception):
	pass


def _skip(msg):
	try:
		import pytest
	except ImportError:
		raise Skip(msg)
	pytest.skip(msg)


def _raises_value_error(fn, *args):
	try:
		fn(*args)
	except ValueError as e:
		return str(e)
	raise AssertionError("%s did not raise ValueError" % fn.__name__)


def synthetic_x3f(sections, dir_offset=None, num_entries=None):
	"""A minimal X3F: header, the given (type, payload) sections, then the directory.
	dir_offset / num_entries override the real values, to make corrupt files."""
	data = bytearray(b"FOVb" + struct.pack("<I", 0x00040000) + bytes(56))
	entries = []
	for kind, payload in sections:
		entries.append((len(data), len(payload), kind))
		data += payload
		data += bytes(-len(data) % 4)
	directory = len(data)
	data += b"SECd" + struct.pack("<II", 0x00020000, len(entries) if num_entries is None else num_entries)
	for offset, size, kind in entries:
		data += struct.pack("<II", offset, size) + kind
	data += struct.pack("<I", directory if dir_offset is None else dir_offset)
	return np.frombuffer(bytes(data), dtype=np.uint8)


PROP = (b"PROP", b"SECp" + struct.pack("<I", 0x00020000) + bytes(24))


def test_library_loads():
	assert os.path.basename(LIB.lib_path) == x3fsak.LIB_NAME
	assert os.path.isfile(LIB.lib_path)


def test_lib_env_var_wrong_path():
	old = os.environ.get(x3fsak.LIB_ENV_VAR)
	os.environ[x3fsak.LIB_ENV_VAR] = os.path.join(os.path.dirname(__file__), "no_such_library")
	try:
		try:
			x3fsak.ImgSet()
		except FileNotFoundError:
			pass
		else:
			raise AssertionError("a wrong %s path was accepted" % x3fsak.LIB_ENV_VAR)
	finally:
		if old is None:
			del os.environ[x3fsak.LIB_ENV_VAR]
		else:
			os.environ[x3fsak.LIB_ENV_VAR] = old


def test_rejects_non_x3f():
	rng = np.random.default_rng(1234)
	buffers = [np.zeros(0, np.uint8), np.zeros(15, np.uint8), np.zeros(4096, np.uint8)]
	buffers += [rng.integers(0, 256, 65536, dtype=np.uint8) for _ in range(20)]
	for buf in buffers:
		_raises_value_error(LIB.extract_raw_data, buf)
		_raises_value_error(LIB.extract_raw_data_fast, buf, 8)
		_raises_value_error(LIB.extract_camf_data, buf)


def test_no_raw_or_camf_section():
	buf = synthetic_x3f([PROP])
	assert "RAW" in _raises_value_error(LIB.extract_raw_data, buf)
	assert "CAMF" in _raises_value_error(LIB.extract_camf_data, buf)


def test_corrupt_directory():
	good = synthetic_x3f([PROP])
	cases = {
		"directory offset past the end": synthetic_x3f([PROP], dir_offset=len(good)),
		"too many directory entries": synthetic_x3f([PROP], num_entries=11),
		"entries past the end": synthetic_x3f([PROP], num_entries=5),
		"truncated file": good[:-20],
	}
	big = bytearray(good.tobytes())
	struct.pack_into("<I", big, len(big) - 4 - 12 + 4, 1 << 30)	# the section's size
	cases["section past the end"] = np.frombuffer(bytes(big), dtype=np.uint8)
	for name, buf in cases.items():
		msg = _raises_value_error(LIB.extract_raw_data, buf)
		assert "truncated or corrupt" in msg, (name, msg)
		msg = _raises_value_error(LIB.extract_raw_data_fast, buf, 8)
		assert "truncated or corrupt" in msg, (name, msg)


def test_real_files():
	folder = os.environ.get("X3FSAK_TEST_DIR")
	if not folder:
		_skip("set X3FSAK_TEST_DIR to a folder of Quattro X3Fs to decode real files")
	files = sorted(set(glob.glob(os.path.join(folder, "*.X3F")) + glob.glob(os.path.join(folder, "*.x3f"))))
	if not files:
		_skip("no .X3F files in %s" % folder)
	for path in files[:int(os.environ.get("X3FSAK_TEST_MAX", "5"))]:
		buf = np.fromfile(path, dtype=np.uint8)
		bottom, middle, top, camf = LIB.extract_raw_data(buf)
		assert bottom.shape == middle.shape, path
		assert top.shape == (2 * bottom.shape[0], 2 * bottom.shape[1]), path
		assert bottom.dtype == np.uint16 and 0 < top.max() < 65536, path
		assert np.array_equal(LIB.extract_camf_data(buf), camf), path
		one = LIB.extract_raw_data(buf, threads=1)
		assert all(np.array_equal(a, b) for a, b in zip(one, (bottom, middle, top, camf))), path
		for threads in (None, 3, 4, 7, 16):
			fast = LIB.extract_raw_data_fast(buf, threads)
			assert all(np.array_equal(a, b) for a, b in zip(fast, one)), (path, threads)
		wb = LIB.get_camf_matrix(camf, "SunlightWBGain")
		assert wb is not None and wb.shape == (3,), path
		assert LIB.get_camf_matrix(camf, "NoSuchCamfName") is None
		_raises_value_error(LIB.get_camf_matrix, camf, "IncludeBlocks")	# a property list, not a matrix
		print("  decoded %s: top %s, bottom %s" % (os.path.basename(path), top.shape, bottom.shape))


def _decode_or_error(fn, buf, *args):
	try:
		return fn(buf, *args)
	except ValueError:
		return "error"


def test_split_on_corrupt_layers():
	"""Damaged layer data: extract_raw_data_fast gives exactly what the 1 thread decode gives (the same
	garbage, or the same error), however the damage lands relative to its pieces."""
	folder = os.environ.get("X3FSAK_TEST_DIR")
	files = sorted(glob.glob(os.path.join(folder, "*.X3F"))) if folder else []
	if not files:
		_skip("set X3FSAK_TEST_DIR to a folder of Quattro X3Fs to test damaged layers")
	good = np.fromfile(files[0], dtype=np.uint8)
	rng = np.random.default_rng(99)
	# The RAW section is most of the file: damage its middle 80%
	lo, hi = len(good) // 10, len(good) * 9 // 10
	cases = []
	for n in (1, 16, 4096):
		buf = good.copy()
		for start in rng.integers(lo, hi - n, 3):
			buf[start:start + n] = rng.integers(0, 256, n, dtype=np.uint8)
		cases.append(("%d random bytes x3" % n, buf))
	buf = good.copy()
	buf[lo:hi] = 0xFF
	cases.append(("all ones", buf))
	buf = good.copy()
	buf[lo:hi] = 0
	cases.append(("all zeros", buf))
	for name, buf in cases:
		ref = _decode_or_error(LIB.extract_raw_data, buf, 1)
		for threads in (3, 8, 16):
			fast = _decode_or_error(LIB.extract_raw_data_fast, buf, threads)
			if isinstance(ref, str) or isinstance(fast, str):
				assert isinstance(ref, str) and isinstance(fast, str), (name, threads, ref if isinstance(ref, str) else fast)
			else:
				assert all(np.array_equal(a, b) for a, b in zip(fast, ref)), (name, threads)
		print("  %s: %s" % (name, "error in both" if isinstance(ref, str) else "same output"))


def run_all():
	tests = [(name, fn) for name, fn in sorted(globals().items()) if name.startswith("test_") and callable(fn)]
	failed = 0
	for name, fn in tests:
		try:
			fn()
			print("PASS", name)
		except Skip as e:
			print("SKIP", name, "-", e)
		except Exception as e:
			failed += 1
			print("FAIL", name, "-", type(e).__name__, e)
	print("%d failed" % failed)
	return 1 if failed else 0


if __name__ == "__main__":
	sys.exit(run_all())
