# x3fsak: the X3F Swiss Army Knife

x3fsak reads Sigma Foveon X3F raw files from Python. It decodes the three raw sensor layers to
numpy arrays and decodes the CAMF section, the camera's metadata (white balance gains, exposure,
calibration tables and so on), which can then be looked up by name.

Decoding is done by `libx3fsak`, a small C library written in plain C99 with no dependencies
other than the C standard library and pthreads. The Python side uses `ctypes` and numpy, so
there is nothing else to install.

```python
import numpy as np
import x3fsak

lib = x3fsak.ImgSet()
buf = np.fromfile("photo.X3F", dtype=np.uint8)

bottom, middle, top, camf = lib.extract_raw_data(buf)
print(top.shape, bottom.shape)          # e.g. (4480, 6656) (2240, 3328) on an sd Quattro H
wb = lib.get_camf_matrix(camf, "SunlightWBGain")
print(wb)                               # e.g. [1.03 1.05 1.07]
```

x3fsak gives you the raw data as the camera stored it. It does no demosaicing, colour
conversion, flat-field or defect correction; that is left to the program using it.

## Supported cameras

| Camera | Status |
|---|---|
| Sigma sd Quattro | tested |
| Sigma sd Quattro H | tested |
| Sigma dp0 / dp1 / dp2 / dp3 Quattro | same file format, not tested |
| Merrill and older cameras | not supported |

Files from unsupported cameras, and truncated or corrupt files, raise `ValueError`. The C
library checks every section against the size of the file, so a bad file cannot make it read
past the end of the buffer.

## Performance

Time to decode all three layers of one file with `extract_raw_data`, including reading the file
from the operating system's file cache. Medians of 5 runs on an AMD Ryzen 9 7950X, Windows 11:

| Camera | File size | 1 thread | 2 threads |
|---|---|---|---|
| sd Quattro | about 50 MB | 103–108 ms | 67–71 ms |
| sd Quattro H | 63–68 MB | 136–149 ms | 91–99 ms |

Decoding only the CAMF metadata with `extract_camf_data` takes 6–8 ms.

The decoder reads each Huffman code in one step from a 4096-entry lookup table. With 2 threads,
one thread decodes the full-resolution top layer while the other decodes the bottom and middle
layers and the CAMF. 4 threads are no faster than 2 for a single image. To convert many files,
use `threads=1` and decode one file per CPU core.

## Install

```
pip install git+https://github.com/etchelepi/x3fsak
```

- **Windows (64-bit):** the package includes a prebuilt `libx3fsak.dll`, so no compiler is needed.
- **Linux:** pip compiles the library during the install, so a C compiler is needed
  (for example `sudo apt install gcc`).
- **macOS:** pip compiles the library during the install, so Apple's command line tools are
  needed (`xcode-select --install`). It is built and tested on Apple Silicon by GitHub Actions.

Wheels for Windows, Linux and macOS (Apple Silicon and Intel) are attached to each
[GitHub release](https://github.com/etchelepi/x3fsak/releases); install one with
`pip install <wheel URL>`, which needs no compiler.

The example script also needs OpenCV: `pip install "x3fsak[examples] @ git+https://github.com/etchelepi/x3fsak"`.

## Usage

### `x3fsak.ImgSet(lib_path=None)`

Loads `libx3fsak`. It is searched for in this order:

1. the `lib_path` argument;
2. the `X3FSAK_LIB` environment variable, the full path of the library;
3. the `x3fsak` package folder.

The library reports an API version, and loading one built from older sources raises
`ImportError` instead of calling it with the wrong arguments.

### `extract_raw_data(file_buffer, threads=2)`

Decodes a whole X3F. `file_buffer` is the file as a uint8 numpy array, for example from
`np.fromfile`, or a memory-mapped or read-only view of one. Returns `(bottom, middle, top, camf)`:

- `bottom`, `middle`: uint16 arrays at half resolution;
- `top`: uint16 array at full resolution;
- `camf`: the decoded CAMF metadata as a uint8 array, for `get_camf_matrix`.

`threads` is how many threads the decoder uses for one file. 2 (the default) is about as fast
as 4 for a single image. Use 1 when converting many files, and run one file per CPU core in
parallel instead: `ctypes` releases the GIL during the call, so ordinary Python threads work.

### `extract_camf_data(file_buffer)`

Decodes only the CAMF metadata, without the image layers. This takes a few milliseconds.

### `get_camf_matrix(camf, name)`

Returns the CAMF matrix called `name` as a numpy array, or `None` if the file has no record
with that name. Raises `ValueError` if the record is text or a property list instead of a matrix.

```python
lib.get_camf_matrix(camf, "CaptureISO")       # array([100.], dtype=float32)
lib.get_camf_matrix(camf, "CaptureShutter")   # exposure time in microseconds
```

The names differ between camera models and firmware versions.

## Example

`examples/x3f_preview.py` makes a quick colour preview of an X3F. It is a rough preview, not a
correct raw conversion.

```
python examples/x3f_preview.py -f photo.X3F -s preview.png
```

## Building the C library

The library sources are in `csrc/`. The makefile builds the library into the package folder:

```
cd csrc
make            # Windows DLL with MinGW-w64 (x86_64-w64-mingw32-gcc)
make linux      # Linux shared library with gcc
make DEBUG=1    # either, with debug info; errors and warnings are printed to stderr
```

The release library prints nothing. The `print_*` functions print the file structure and
metadata, for debugging and for exploring files.

## Tests

```
pip install pytest
pytest tests
```

The tests need no camera files. To also decode real files, set `X3FSAK_TEST_DIR` to a folder
of Quattro X3Fs. The C test programs in `tests/` take an X3F on the command line; build them
with `make test` or `make camf_test` in `csrc/`.

## Background

x3fsak was written from the published X3F file format description and from reverse
engineering of Quattro files.

Sigma, Foveon and X3F are trademarks of Sigma Corporation. This project is not affiliated with
or endorsed by Sigma.

## License

BSD 3-Clause. See [LICENSE](LICENSE).
