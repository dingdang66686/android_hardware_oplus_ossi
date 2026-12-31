"""Use a high-compression gzip encoder within the stock boot size limit."""
import ctypes as ct
import gzip
from pathlib import Path
import sys

data = gzip.decompress(Path(sys.argv[1]).read_bytes())
lib = ct.CDLL("libdeflate.so.0")
lib.libdeflate_alloc_compressor.restype = ct.c_void_p
ctx = ct.c_void_p(lib.libdeflate_alloc_compressor(12))
if not ctx:
    raise MemoryError
buf = ct.create_string_buffer(len(data))
lib.libdeflate_gzip_compress.restype = ct.c_size_t
n = lib.libdeflate_gzip_compress(ctx, data, len(data), buf, len(buf))
lib.libdeflate_free_compressor(ctx)
if not n or gzip.decompress(buf.raw[:n]) != data:
    raise ValueError("kernel compression mismatch")
Path(sys.argv[2]).write_bytes(buf.raw[:n])
