"""Read struct field offsets from a PDB with the system dbghelp.dll (offline, no target process needed)."""
import ctypes
import ctypes.wintypes as wt

dbghelp = ctypes.WinDLL('dbghelp', use_last_error=True)


class SYMBOL_INFOW(ctypes.Structure):
    _fields_ = [('SizeOfStruct', wt.ULONG), ('TypeIndex', wt.ULONG), ('Reserved', ctypes.c_uint64 * 2), ('Index', wt.ULONG),
                ('Size', wt.ULONG), ('ModBase', ctypes.c_uint64), ('Flags', wt.ULONG), ('Value', ctypes.c_uint64),
                ('Address', ctypes.c_uint64), ('Register', wt.ULONG), ('Scope', wt.ULONG), ('Tag', wt.ULONG),
                ('NameLen', wt.ULONG), ('MaxNameLen', wt.ULONG), ('Name', wt.WCHAR * 1024)]


dbghelp.SymInitializeW.argtypes = [wt.HANDLE, wt.LPCWSTR, wt.BOOL]
dbghelp.SymLoadModuleExW.argtypes = [wt.HANDLE, wt.HANDLE, wt.LPCWSTR, wt.LPCWSTR, ctypes.c_uint64, wt.DWORD, ctypes.c_void_p, wt.DWORD]
dbghelp.SymLoadModuleExW.restype = ctypes.c_uint64
dbghelp.SymGetTypeFromNameW.argtypes = [wt.HANDLE, ctypes.c_uint64, wt.LPCWSTR, ctypes.POINTER(SYMBOL_INFOW)]
dbghelp.SymGetTypeInfo.argtypes = [wt.HANDLE, ctypes.c_uint64, wt.ULONG, ctypes.c_int, ctypes.c_void_p]
dbghelp.SymCleanup.argtypes = [wt.HANDLE]
TI_GET_SYMNAME, TI_GET_LENGTH, TI_GET_TYPEID, TI_FINDCHILDREN, TI_GET_OFFSET, TI_GET_CHILDRENCOUNT = 1, 2, 4, 7, 10, 13


def struct_fields(exe_path, type_name, pseudo_handle=0x4C0FFEE):
    h = wt.HANDLE(pseudo_handle)
    if not dbghelp.SymInitializeW(h, None, False):
        raise OSError(f'SymInitialize {ctypes.get_last_error()}')
    try:
        base = dbghelp.SymLoadModuleExW(h, None, exe_path, None, 0x140000000, 0x10000000, None, 0)
        if not base:
            raise OSError(f'SymLoadModuleEx {ctypes.get_last_error()}')
        si = SYMBOL_INFOW()
        si.SizeOfStruct = ctypes.sizeof(SYMBOL_INFOW) - ctypes.sizeof(wt.WCHAR) * 1023
        si.MaxNameLen = 1024
        if not dbghelp.SymGetTypeFromNameW(h, base, type_name, ctypes.byref(si)):
            raise OSError(f'type {type_name} not found ({ctypes.get_last_error()})')
        count = wt.DWORD()
        dbghelp.SymGetTypeInfo(h, base, si.TypeIndex, TI_GET_CHILDRENCOUNT, ctypes.byref(count))

        class FINDCHILDREN(ctypes.Structure):
            _fields_ = [('Count', wt.ULONG), ('Start', wt.ULONG), ('ChildId', wt.ULONG * count.value)]
        fc = FINDCHILDREN(count.value, 0)
        dbghelp.SymGetTypeInfo(h, base, si.TypeIndex, TI_FINDCHILDREN, ctypes.byref(fc))
        out = {}
        for cid in fc.ChildId:
            name = ctypes.c_wchar_p()
            if not dbghelp.SymGetTypeInfo(h, base, cid, TI_GET_SYMNAME, ctypes.byref(name)):
                continue
            off = wt.DWORD()
            if dbghelp.SymGetTypeInfo(h, base, cid, TI_GET_OFFSET, ctypes.byref(off)):
                tid = wt.DWORD(); ln = ctypes.c_uint64()
                dbghelp.SymGetTypeInfo(h, base, cid, TI_GET_TYPEID, ctypes.byref(tid))
                dbghelp.SymGetTypeInfo(h, base, tid.value, TI_GET_LENGTH, ctypes.byref(ln))
                out[name.value] = (off.value, ln.value)
        length = ctypes.c_uint64()
        dbghelp.SymGetTypeInfo(h, base, si.TypeIndex, TI_GET_LENGTH, ctypes.byref(length))
        return out, length.value
    finally:
        dbghelp.SymCleanup(h)


if __name__ == '__main__':
    import sys
    f, n = struct_fields(sys.argv[1], sys.argv[2])
    print(n, {k: v for k, v in f.items() if 'Frame' in k})
