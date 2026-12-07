"""Read named files from an installed StarCraft CASC archive using the project's CascLib."""
import ctypes as c
import os
from pathlib import Path


class GameAssets:
    def __init__(self, install=Path('/Applications/StarCraft')):
        library = Path(__file__).resolve().parents[2] / 'external/CascLib/build/casc.framework/casc'
        self.lib = c.CDLL(str(library))
        ptr = c.c_void_p
        signatures = {
            'CascOpenStorage': [c.c_char_p, c.c_uint32, c.POINTER(ptr)],
            'CascCloseStorage': [ptr],
            'CascOpenFile': [ptr, c.c_char_p, c.c_uint32, c.c_uint32, c.POINTER(ptr)],
            'CascCloseFile': [ptr],
            'CascGetFileSize64': [ptr, c.POINTER(c.c_uint64)],
            'CascReadFile': [ptr, ptr, c.c_uint32, c.POINTER(c.c_uint32)],
        }
        for name, args in signatures.items():
            fn = getattr(self.lib, name)
            fn.argtypes = args
            fn.restype = c.c_bool
        self.storage = ptr()
        if not self.lib.CascOpenStorage(os.fsencode(install), 0, c.byref(self.storage)):
            raise OSError(f'Cannot open StarCraft data at {install}')

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.lib.CascCloseStorage(self.storage)

    def read(self, path):
        file = c.c_void_p()
        if not self.lib.CascOpenFile(self.storage, path.replace('/', '\\').encode('ascii'), 0, 0, c.byref(file)):
            raise FileNotFoundError(path)
        try:
            size = c.c_uint64()
            if not self.lib.CascGetFileSize64(file, c.byref(size)) or size.value > 0xffffffff:
                raise OSError(f'Cannot read size of {path}')
            buf = c.create_string_buffer(size.value)
            count = c.c_uint32()
            if not self.lib.CascReadFile(file, buf, size.value, c.byref(count)) or count.value != size.value:
                raise OSError(f'Incomplete game asset: {path}')
            return buf.raw
        finally:
            self.lib.CascCloseFile(file)
