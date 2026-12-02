"""Extract non-template function bodies using libclang source extents."""
import ctypes as C
import json
from pathlib import Path
import os
import re

ROOT = Path(__file__).resolve().parents[1]
LLVM = Path(r"C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\Llvm\x64")
lib = C.CDLL(str(LLVM / "bin/libclang.dll"))

class Cursor(C.Structure):
    _fields_ = [("kind", C.c_uint), ("xdata", C.c_int), ("data", C.c_void_p * 3)]
class Location(C.Structure):
    _fields_ = [("ptr", C.c_void_p * 2), ("data", C.c_uint)]
class Range(C.Structure):
    _fields_ = [("ptr", C.c_void_p * 2), ("start", C.c_uint), ("end", C.c_uint)]
class String(C.Structure):
    _fields_ = [("data", C.c_void_p), ("flags", C.c_uint)]
class Type(C.Structure):
    _fields_ = [("kind", C.c_uint), ("data", C.c_void_p * 2)]

def api(name, ret, *args):
    f = getattr(lib, "clang_" + name)
    f.restype, f.argtypes = ret, args
    return f

text = api("getCString", C.c_char_p, String)
dispose = api("disposeString", None, String)
def string(s):
    value = text(s).decode("utf-8", "replace")
    dispose(s)
    return value

spelling = api("getCursorSpelling", String, Cursor)
extent = api("getCursorExtent", Range, Cursor)
start = api("getRangeStart", Location, Range)
end = api("getRangeEnd", Location, Range)
fileloc = api("getFileLocation", None, Location, C.POINTER(C.c_void_p), C.POINTER(C.c_uint), C.POINTER(C.c_uint), C.POINTER(C.c_uint))
filename = api("getFileName", String, C.c_void_p)
parent = api("getCursorSemanticParent", Cursor, Cursor)
definition = api("isCursorDefinition", C.c_uint, Cursor)
visitor = C.CFUNCTYPE(C.c_uint, Cursor, Cursor, C.c_void_p)
visit = api("visitChildren", C.c_uint, Cursor, visitor, C.c_void_p)

def position(loc):
    f, offset = C.c_void_p(), C.c_uint()
    fileloc(loc, C.byref(f), None, None, C.byref(offset))
    return (string(filename(f)) if f else "", offset.value)

def children(cursor):
    result = []
    @visitor
    def collect(c, p, d):
        result.append(c)
        return 1
    visit(cursor, collect, None)
    return result

def parse():
    legacy = [p for directory in ("src", "tests") for p in (ROOT / directory).rglob("*.hpp")]
    if legacy:
        raise RuntimeError("Project-owned headers must use .h:\n" + "\n".join(map(str, legacy)))
    headers = [p for directory in ("src", "tests") for p in (ROOT / directory).rglob("*.h") if p.stat().st_size > 1024]
    umbrella = ROOT / "out/header-audit.cpp"
    umbrella.write_text("\n".join('#include "' + str(p) + '"' for p in headers), encoding="utf-8")
    args = ["-x", "c++", "-std=c++2c", "-fms-extensions", "-fms-compatibility", "-DWIN32_LEAN_AND_MEAN", "-DNOMINMAX", "-Wno-everything", "-I" + str(ROOT / "src"), r"-ID:\project\vcpkg\installed\x64-windows\include", "-isystem", str(LLVM / "lib/clang/22/include")]
    for path in os.environ.get("INCLUDE", "").split(";"):
        if path:
            args += ["-isystem", path]
    encoded = (C.c_char_p * len(args))(*(a.encode() for a in args))
    index = api("createIndex", C.c_void_p, C.c_int, C.c_int)(0, 0)
    tu = api("parseTranslationUnit", C.c_void_p, C.c_void_p, C.c_char_p, C.POINTER(C.c_char_p), C.c_int, C.c_void_p, C.c_uint, C.c_uint)(index, str(umbrella).encode(), encoded, len(args), None, 0, 0)
    count = api("getNumDiagnostics", C.c_uint, C.c_void_p)(tu)
    errors = []
    for i in range(count):
        diag = api("getDiagnostic", C.c_void_p, C.c_void_p, C.c_uint)(tu, i)
        if api("getDiagnosticSeverity", C.c_uint, C.c_void_p)(diag) >= 3:
            errors.append(string(api("formatDiagnostic", String, C.c_void_p, C.c_uint)(diag, 0)))
    if errors:
        raise RuntimeError("\n".join(errors[:30]))
    return tu, headers

def main():
    tu, headers = parse()
    selected = {str(p).lower(): p for p in headers}
    functions = []
    def walk(c, template=False):
        path, lo = position(start(extent(c)))
        if c.kind != 350 and path and path.lower() not in selected:
            return
        template = template or c.kind in (30, 31, 32)
        if c.kind in (8, 21, 24, 25, 26) and definition(c) and not template:
            bodies = [b for b in children(c) if b.kind in (202, 224)]
            if bodies:
                _, hi = position(end(extent(c)))
                _, body = position(start(extent(bodies[0])))
                _, name_offset = position(api("getCursorLocation", Location, Cursor)(c))
                scopes = []
                p = parent(c)
                while p.kind != 350:
                    scopes.append((p.kind, string(spelling(p))))
                    p = parent(p)
                result_type = api("getCursorResultType", Type, Cursor)(c)
                result_type = api("getCanonicalType", Type, Type)(result_type)
                result = string(api("getTypeSpelling", String, Type)(result_type))
                params = []
                for child in children(c):
                    if child.kind == 10:
                        params.append((position(start(extent(child)))[1], position(end(extent(child)))[1]))
                functions.append(dict(path=path, start=lo, end=hi, body=body, name=string(spelling(c)), name_offset=name_offset, kind=c.kind, scopes=scopes[::-1], result=result, params=params))
            return
        for child in children(c):
            walk(child, template)
    walk(api("getTranslationUnitCursor", Cursor, C.c_void_p)(tu))
    (ROOT / "out/header-functions.json").write_text(json.dumps(functions, indent=2), encoding="utf-8")
    print(f"Audited {len(headers)} headers; {len(functions)} non-template definitions")
    if "--check" in os.sys.argv:
        failures = []
        for f in functions:
            data = Path(f["path"]).read_bytes()
            signature = data[f["start"]:f["body"]]
            if data[f["body"]:f["end"]].lstrip().startswith(b"{") and not re.search(rb"\b(constexpr|consteval)\b", signature):
                failures.append(f["path"] + ": " + f["name"])
        if failures:
            raise RuntimeError("Executable implementations in oversized headers:\n" + "\n".join(failures))
        print("PASS: no non-template runtime implementations in headers over 1024 bytes")

if __name__ == "__main__":
    main()
