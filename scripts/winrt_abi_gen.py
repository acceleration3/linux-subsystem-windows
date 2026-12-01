#!/usr/bin/env python3
"""Generates a C++ ABI header for the WinRT types of one .winmd, for compilers without a projection (MinGW GCC).

The header holds, for every interface and delegate of the metadata, a struct with its exact vtable (IInspectable or
IUnknown first, then the methods in metadata order, parameters lowered to the WinRT ABI), its IID, the enums and structs,
and one alias per instantiation of a Windows.Foundation generic interface the methods use, with its IID computed by the
WinRT parameterised-interface rule (UUID v5 over the type signature). Runtime classes appear as their default interface.

    winrt_abi_gen.py --winmd Microsoft.Management.Deployment.winmd --namespace lsw::winget::abi --out abi.hpp
    winrt_abi_gen.py --selftest          checks the IID rule against IIDs Windows itself publishes

Needs the dnfile package (pip install dnfile) only to read the metadata; the generated header has no dependency.

src/agent/winget/include/lsw/winget/abi.hpp comes from the winmd in lib/uap10.0 of the MIT-licensed NuGet package
Microsoft.WindowsPackageManager.ComInterop 1.29.380
(https://api.nuget.org/v3-flatcontainer/microsoft.windowspackagemanager.cominterop/1.29.380/
microsoft.windowspackagemanager.cominterop.1.29.380.nupkg, sha256 09656d66cf4f5d101ea4ed3fedb0733ca76fa224dfe6ad758be247903e9de696;
the winmd's sha256 is b101a7a50b4698af369a57ec4cfbcd2df934333e2b4b8fe4ba27968f3faf7d69):

    winrt_abi_gen.py --winmd lib/uap10.0/Microsoft.Management.Deployment.winmd --namespace lsw::winget::abi \
        --source-note "Microsoft.Management.Deployment.winmd from NuGet Microsoft.WindowsPackageManager.ComInterop 1.29.380 (MIT)" \
        --out src/agent/winget/include/lsw/winget/abi.hpp

A newer winmd only adds interfaces (IFoo8 beside IFoo7): an older App Installer answers E_NOINTERFACE for them.
"""

import argparse
import hashlib
import struct
import sys
import uuid

# Windows.Foundation generic interfaces: their pinterface IIDs, as Windows.Foundation.idl declares them.
PINTERFACES = {
    "Windows.Foundation.Collections.IIterable`1": "faa585ea-6214-4217-afda-7f46de5869b3",
    "Windows.Foundation.Collections.IIterator`1": "6a79e863-4300-459a-9966-cbb660963ee1",
    "Windows.Foundation.Collections.IVectorView`1": "bbe1fa4c-b0e3-4583-baef-1f1b2e483e56",
    "Windows.Foundation.Collections.IVector`1": "913337e9-11a1-4345-a3a2-4e7f956e222d",
    "Windows.Foundation.Collections.IMapView`2": "e480ce40-a338-4ada-adcf-272272e48cb9",
    "Windows.Foundation.Collections.IKeyValuePair`2": "02b51929-c1c4-4a7e-8940-0312b5c18500",
    "Windows.Foundation.IReference`1": "61c17706-2d65-11e0-9ae8-d48564015472",
    "Windows.Foundation.IAsyncOperation`1": "9fc2b0bb-e446-44e2-aa61-9cab8f636af2",
    "Windows.Foundation.AsyncOperationCompletedHandler`1": "fcdcf02c-e5d8-4478-915a-4d90b74b83a5",
    "Windows.Foundation.IAsyncOperationWithProgress`2": "b5d036d7-e297-498f-ba60-0289e76e23dd",
    "Windows.Foundation.AsyncOperationProgressHandler`2": "55690902-0aab-421a-8778-f8ce5026d758",
    "Windows.Foundation.AsyncOperationWithProgressCompletedHandler`2": "e85df41d-6aa7-46e3-a8e2-f009d840c627",
}

# Generic interfaces whose instantiations bring in others: an IAsyncOperation's handlers are part of its vtable.
GENERIC_DEPENDENTS = {
    "Windows.Foundation.IAsyncOperation`1": ["Windows.Foundation.AsyncOperationCompletedHandler`1"],
    "Windows.Foundation.IAsyncOperationWithProgress`2": [
        "Windows.Foundation.AsyncOperationProgressHandler`2",
        "Windows.Foundation.AsyncOperationWithProgressCompletedHandler`2",
    ],
    "Windows.Foundation.Collections.IVector`1": ["Windows.Foundation.Collections.IVectorView`1"],
}

# C++ template names (declared in the header's prologue) for each generic.
GENERIC_TEMPLATES = {
    "Windows.Foundation.Collections.IVectorView`1": "wf::IVectorView",
    "Windows.Foundation.Collections.IVector`1": "wf::IVector",
    "Windows.Foundation.IReference`1": "wf::IReference",
    "Windows.Foundation.IAsyncOperation`1": "wf::IAsyncOperation",
    "Windows.Foundation.AsyncOperationCompletedHandler`1": "wf::AsyncOperationCompletedHandler",
    "Windows.Foundation.IAsyncOperationWithProgress`2": "wf::IAsyncOperationWithProgress",
    "Windows.Foundation.AsyncOperationProgressHandler`2": "wf::AsyncOperationProgressHandler",
    "Windows.Foundation.AsyncOperationWithProgressCompletedHandler`2": "wf::AsyncOperationWithProgressCompletedHandler",
}

# Types from other metadata the generated code may name: (C++ ABI type, signature or None when it may not be a
# generic argument).
EXTERNAL_TYPES = {
    "Windows.Foundation.HResult": ("HRESULT", "struct(Windows.Foundation.HResult;i4)"),
    "Windows.Foundation.DateTime": ("wf::DateTime", "struct(Windows.Foundation.DateTime;i8)"),
    "Windows.Foundation.TimeSpan": ("wf::TimeSpan", "struct(Windows.Foundation.TimeSpan;i8)"),
    "Windows.Foundation.Uri": ("IInspectable*", "rc(Windows.Foundation.Uri;{9e365e57-48b2-4160-956f-c7385120bbfc})"),
    "Windows.System.ProcessorArchitecture": ("int32_t", "enum(Windows.System.ProcessorArchitecture;i4)"),
    "Windows.Security.Cryptography.Certificates.Certificate": ("IInspectable*", None),
    "System.Guid": ("GUID", "g16"),
}

PRIMITIVES = {
    0x02: ("boolean", "b1"),
    0x03: ("wchar_t", "c2"),
    0x04: ("int8_t", "i1"),
    0x05: ("uint8_t", "u1"),
    0x06: ("int16_t", "i2"),
    0x07: ("uint16_t", "u2"),
    0x08: ("int32_t", "i4"),
    0x09: ("uint32_t", "u4"),
    0x0A: ("int64_t", "i8"),
    0x0B: ("uint64_t", "u8"),
    0x0C: ("float", "f4"),
    0x0D: ("double", "f8"),
    0x0E: ("HSTRING", "string"),
    0x1C: ("IInspectable*", "cinterface(IInspectable)"),
}

WINRT_PINTERFACE_NAMESPACE = uuid.UUID("11f47ad5-7b73-42c0-abae-878b1e16adee")


def pinterface_iid(signature: str) -> uuid.UUID:
    """The WinRT rule for a parameterised instance: SHA-1 of namespace + signature, shaped as UUID version 5."""
    digest = bytearray(hashlib.sha1(WINRT_PINTERFACE_NAMESPACE.bytes + signature.encode("utf-8")).digest()[:16])
    digest[6] = (digest[6] & 0x0F) | 0x50
    digest[8] = (digest[8] & 0x3F) | 0x80
    return uuid.UUID(bytes=bytes(digest))


def selftest() -> int:
    """Known IIDs from the Windows SDK headers."""
    vector = PINTERFACES["Windows.Foundation.Collections.IVector`1"]
    vview = PINTERFACES["Windows.Foundation.Collections.IVectorView`1"]
    iterable = PINTERFACES["Windows.Foundation.Collections.IIterable`1"]
    asyncop = PINTERFACES["Windows.Foundation.IAsyncOperation`1"]
    ref = PINTERFACES["Windows.Foundation.IReference`1"]
    mapview = PINTERFACES["Windows.Foundation.Collections.IMapView`2"]
    cases = [
        (f"pinterface({{{vector}}};string)", "98b9acc1-4b56-532e-ac73-03d5291cca90"),
        (f"pinterface({{{vview}}};string)", "2f13c006-a03a-5f69-b090-75a43e33423e"),
        (f"pinterface({{{iterable}}};string)", "e2fcc7c1-3bfc-5a0b-b2b0-72e769d1cb7e"),
        (f"pinterface({{{asyncop}}};b1)", "cdb5efb3-5788-509d-9be1-71ccb8a3362a"),
        (f"pinterface({{{ref}}};i4)", "548cefbd-bc8a-5fa0-8df2-957440fc8bf4"),
        (f"pinterface({{{mapview}}};string;string)", "ac7f26f2-feb7-5b2a-8ac4-345bc62caede"),
    ]
    failed = 0
    for signature, expected in cases:
        got = str(pinterface_iid(signature))
        mark = "ok" if got == expected else "MISMATCH"
        failed += got != expected
        print(f"{mark:8} {got} {signature}")
    return 1 if failed else 0


def guid_literal(value: uuid.UUID) -> str:
    b = value.bytes
    d1, d2, d3 = struct.unpack(">IHH", b[:8])
    tail = ", ".join(f"0x{x:02x}" for x in b[8:])
    return f"GUID{{0x{d1:08x}, 0x{d2:04x}, 0x{d3:04x}, {{{tail}}}}}"


class Blob:
    def __init__(self, data: bytes):
        self.data = data
        self.pos = 0

    def byte(self) -> int:
        b = self.data[self.pos]
        self.pos += 1
        return b

    def peek(self) -> int:
        return self.data[self.pos]

    def compressed(self) -> int:
        b = self.byte()
        if b & 0x80 == 0:
            return b
        if b & 0xC0 == 0x80:
            return ((b & 0x3F) << 8) | self.byte()
        return ((b & 0x1F) << 24) | (self.byte() << 16) | (self.byte() << 8) | self.byte()


class TypeSig:
    """One type out of a signature blob."""

    def __init__(self, kind, name=None, args=None, element=None, prim=None):
        self.kind = kind  # prim, named, generic, szarray, var
        self.name = name
        self.args = args or []
        self.element = element
        self.prim = prim

    def key(self) -> str:
        if self.kind == "prim":
            return PRIMITIVES[self.prim][1]
        if self.kind == "named":
            return self.name
        if self.kind == "generic":
            return self.name + "<" + ",".join(a.key() for a in self.args) + ">"
        if self.kind == "szarray":
            return self.element.key() + "[]"
        return f"!{self.prim}"


class Metadata:
    def __init__(self, path: str):
        import dnfile  # noqa: PLC0415 - only the generator needs it

        self.pe = dnfile.dnPE(path)
        self.md = self.pe.net.mdtables
        self.types = {}  # full name -> info dict
        self._load()

    @staticmethod
    def _full(ns, name):
        return f"{ns}.{name}" if ns else name

    def _typedef_or_ref_name(self, coded) -> str:
        table = coded.table.name
        row = coded.row
        if table in ("TypeDef", "TypeRef"):
            return self._full(str(row.TypeNamespace), str(row.TypeName))
        raise ValueError(f"unexpected {table}")

    def _coded_from_blob(self, value: int) -> str:
        tag, index = value & 3, value >> 2
        table = [self.md.TypeDef, self.md.TypeRef][tag]
        row = table.rows[index - 1]
        return self._full(str(row.TypeNamespace), str(row.TypeName))

    def read_type(self, blob: Blob) -> TypeSig:
        b = blob.byte()
        while b in (0x1F, 0x20):  # custom modifiers (const, IsConst) carry no layout
            blob.compressed()
            b = blob.byte()
        if b in PRIMITIVES:
            return TypeSig("prim", prim=b)
        if b in (0x11, 0x12):
            return TypeSig("named", name=self._coded_from_blob(blob.compressed()))
        if b == 0x15:
            blob.byte()  # CLASS or VALUETYPE
            name = self._coded_from_blob(blob.compressed())
            count = blob.compressed()
            return TypeSig("generic", name=name, args=[self.read_type(blob) for _ in range(count)])
        if b == 0x1D:
            return TypeSig("szarray", element=self.read_type(blob))
        if b == 0x10:
            inner = self.read_type(blob)
            inner.byref = True
            return inner
        if b == 0x13:
            return TypeSig("var", prim=blob.compressed())
        if b == 0x01:
            return TypeSig("void")
        if b in (0x18, 0x19):  # native int: only a delegate's .ctor, which the ABI leaves out
            return TypeSig("native")
        raise ValueError(f"unsupported element type 0x{b:02x}")

    def _attributes(self):
        """(parent table, parent row index) -> list of (attribute name, value bytes)."""
        out = {}
        for ca in self.md.CustomAttribute.rows:
            ctor = ca.Type
            if ctor.table.name == "MemberRef":
                cls = ctor.row.Class
                attr = str(cls.row.TypeName) if cls.table.name in ("TypeRef", "TypeDef") else "?"
            else:
                attr = "?"
            value = bytes(ca.Value.value) if ca.Value is not None else b""
            out.setdefault((ca.Parent.table.name, ca.Parent.row_index), []).append((attr, value))
        return out

    def _load(self):
        attrs = self._attributes()
        md = self.md
        consts = {}
        for c in md.Constant.rows:
            if c.Parent.table.name == "Field":
                consts[c.Parent.row_index] = bytes(c.Value.value)
        impls = {}
        for i, ii in enumerate(md.InterfaceImpl.rows, start=1):
            cls = ii.Class.row_index
            name = self._typedef_or_ref_name(ii.Interface) if ii.Interface.table else None
            is_default = any(a == "DefaultAttribute" for a, _ in attrs.get(("InterfaceImpl", i), []))
            impls.setdefault(cls, []).append((name, is_default))

        for index, td in enumerate(md.TypeDef.rows, start=1):
            ns, name = str(td.TypeNamespace), str(td.TypeName)
            if not ns:
                continue
            full = self._full(ns, name)
            extends = self._typedef_or_ref_name(td.Extends) if td.Extends and td.Extends.table else None
            info = {"name": name, "namespace": ns, "full": full, "index": index}
            type_attrs = attrs.get(("TypeDef", index), [])
            guid = next((v for a, v in type_attrs if a == "GuidAttribute"), None)
            if guid:
                d1, d2, d3 = struct.unpack("<IHH", guid[2:10])
                info["guid"] = uuid.UUID(f"{d1:08x}-{d2:04x}-{d3:04x}-{guid[10:12].hex()}-{guid[12:18].hex()}")
            info["flags_enum"] = any(a == "FlagsAttribute" for a, _ in type_attrs)
            if td.Flags.tdInterface:
                info["kind"] = "interface"
            elif extends == "System.Enum":
                info["kind"] = "enum"
            elif extends == "System.ValueType":
                info["kind"] = "struct"
            elif extends == "System.MulticastDelegate":
                info["kind"] = "delegate"
            else:
                info["kind"] = "class"
            info["fields"] = []
            for f in td.FieldList or []:
                frow = f.row
                blob = Blob(bytes(frow.Signature.value))
                blob.byte()  # FIELD
                ftype = self.read_type(blob)
                entry = {"name": str(frow.Name), "type": ftype, "static": bool(frow.Flags.fdStatic)}
                if f.row_index in consts:
                    entry["value"] = consts[f.row_index]
                info["fields"].append(entry)
            info["methods"] = []
            for m in td.MethodList or []:
                mrow = m.row
                mname = str(mrow.Name)
                overload = next(
                    (v for a, v in attrs.get(("MethodDef", m.row_index), []) if a == "OverloadAttribute"), None
                )
                if overload:
                    length = overload[2]
                    mname = overload[3 : 3 + length].decode("utf-8")
                blob = Blob(bytes(mrow.Signature.value))
                blob.byte()  # calling convention
                count = blob.compressed()
                ret = self.read_type(blob)
                params = [self.read_type(blob) for _ in range(count)]
                pinfo = {}
                for p in mrow.ParamList or []:
                    prow = p.row
                    pinfo[int(prow.Sequence)] = (str(prow.Name), bool(prow.Flags.pdOut))
                info["methods"].append(
                    {"name": mname, "ret": ret, "params": params, "pinfo": pinfo, "ctor": mname == ".ctor"}
                )
            info["interfaces"] = impls.get(index, [])
            self.types[full] = info


class Generator:
    def __init__(self, meta: Metadata, namespace: str, source_note: str):
        self.meta = meta
        self.namespace = namespace
        self.source_note = source_note
        self.instances = {}  # key -> (alias, cxx template expression, iid, TypeSig)

    # Names --------------------------------------------------------------------------------------------------
    def local(self, full: str) -> bool:
        return full in self.meta.types

    def short(self, full: str) -> str:
        return full.rsplit(".", 1)[1].split("`")[0]

    def default_interface(self, full: str) -> str:
        info = self.meta.types[full]
        for name, is_default in info["interfaces"]:
            if is_default:
                return name
        raise ValueError(f"{full} has no default interface")

    # Signatures for parameterised IIDs ----------------------------------------------------------------------
    def signature(self, t: TypeSig) -> str:
        if t.kind == "prim":
            return PRIMITIVES[t.prim][1]
        if t.kind == "generic":
            piid = PINTERFACES[t.name]
            return f"pinterface({{{piid}}};" + ";".join(self.signature(a) for a in t.args) + ")"
        if t.kind != "named":
            raise ValueError(f"no signature for {t.key()}")
        if not self.local(t.name):
            sig = EXTERNAL_TYPES[t.name][1]
            if sig is None:
                raise ValueError(f"{t.name} as a generic argument needs its signature")
            return sig
        info = self.meta.types[t.name]
        kind = info["kind"]
        if kind == "enum":
            return f"enum({t.name};{'u4' if info['flags_enum'] else 'i4'})"
        if kind == "struct":
            fields = ";".join(self.signature(f["type"]) for f in info["fields"] if not f["static"])
            return f"struct({t.name};{fields})"
        if kind == "interface":
            return f"{{{info['guid']}}}"
        if kind == "delegate":
            return f"delegate({{{info['guid']}}})"
        default = self.meta.types[self.default_interface(t.name)]
        return f"rc({t.name};{{{default['guid']}}})"

    # C++ ABI types ------------------------------------------------------------------------------------------
    def instance_alias(self, t: TypeSig) -> str:
        def part(a: TypeSig) -> str:
            if a.kind == "prim":
                return {"string": "String", "b1": "Boolean"}.get(PRIMITIVES[a.prim][1], PRIMITIVES[a.prim][1])
            if a.kind == "generic":
                return self.instance_alias(a)
            return self.short(a.name)

        return self.short(t.name) + "_" + "_".join(part(a) for a in t.args)

    def register_instance(self, t: TypeSig) -> str:
        key = t.key()
        if key in self.instances:
            return self.instances[key][0]
        for a in t.args:
            self.cxx(a)
        alias = self.instance_alias(t)
        template = GENERIC_TEMPLATES[t.name]
        expr = f"{template}<{', '.join(self.cxx(a) for a in t.args)}>"
        iid = pinterface_iid(self.signature(t))
        self.instances[key] = (alias, expr, iid, t)
        for dependent in GENERIC_DEPENDENTS.get(t.name, []):
            self.register_instance(TypeSig("generic", name=dependent, args=t.args))
        return alias

    def cxx(self, t: TypeSig) -> str:
        if t.kind == "prim":
            return PRIMITIVES[t.prim][0]
        if t.kind == "generic":
            return self.register_instance(t) + "*"
        if t.kind == "named":
            if not self.local(t.name):
                return EXTERNAL_TYPES[t.name][0]
            info = self.meta.types[t.name]
            kind = info["kind"]
            if kind in ("enum", "struct"):
                return info["name"]
            if kind in ("interface", "delegate"):
                return info["name"] + "*"
            return self.short(self.default_interface(t.name)) + "*"
        raise ValueError(f"no C++ type for {t.key()}")

    def abi_params(self, method) -> list:
        out = []
        for i, p in enumerate(method["params"], start=1):
            name, is_out = method["pinfo"].get(i, (f"p{i}", False))
            byref = getattr(p, "byref", False)
            if p.kind == "szarray":
                elem = self.cxx(p.element)
                if byref:
                    out.append(f"uint32_t* {name}Size, {elem}** {name}")
                else:
                    out.append(f"uint32_t {name}Size, {elem}* {name}")
            elif byref or is_out:
                out.append(f"{self.cxx(p)}* {name}")
            else:
                out.append(f"{self.cxx(p)} {name}")
        ret = method["ret"]
        if ret.kind != "void":
            name = method["pinfo"].get(0, ("result", False))[0]
            if ret.kind == "szarray":
                out.append(f"uint32_t* {name}Size, {self.cxx(ret.element)}** {name}")
            else:
                out.append(f"{self.cxx(ret)}* {name}")
        return out

    # Emission -----------------------------------------------------------------------------------------------
    def enum_value(self, raw: bytes, unsigned: bool) -> str:
        value = struct.unpack("<I" if unsigned else "<i", raw[:4])[0]
        return f"{value}u" if unsigned else str(value)

    def generate(self) -> str:
        types = sorted(self.meta.types.values(), key=lambda t: t["index"])
        enums = [t for t in types if t["kind"] == "enum"]
        structs = [t for t in types if t["kind"] == "struct"]
        interfaces = [t for t in types if t["kind"] in ("interface", "delegate")]

        bodies = []
        for t in interfaces:
            methods = [m for m in t["methods"] if not m["ctor"]]
            if t["kind"] == "delegate":
                methods = [m for m in methods if m["name"] == "Invoke"]
            base = "IUnknown" if t["kind"] == "delegate" else "IInspectable"
            lines = [f"struct {t['name']} : {base} {{"]
            for m in methods:
                lines.append(f"    virtual HRESULT STDMETHODCALLTYPE {m['name']}({', '.join(self.abi_params(m))}) = 0;")
            lines.append("};")
            bodies.append("\n".join(lines))

        out = []
        out.append("// Generated by scripts/winrt_abi_gen.py; do not edit.")
        out.append(f"// Source: {self.source_note}")
        out.append("#pragma once\n")
        out.append("#include <cstdint>\n\n#include <inspectable.h>\n#include <winstring.h>\n")
        out.append(f"namespace {self.namespace} {{\n")
        out.append(PROLOGUE)
        for t in interfaces:
            out.append(f"struct {t['name']};")
        out.append("")
        for t in enums:
            unsigned = t["flags_enum"]
            values = [f for f in t["fields"] if f["static"]]
            out.append(f"enum class {t['name']} : {'uint32_t' if unsigned else 'int32_t'} {{")
            for f in values:
                out.append(f"    {f['name']} = {self.enum_value(f['value'], unsigned)},")
            out.append("};\n")
        for t in structs:
            out.append(f"struct {t['name']} {{")
            for f in t["fields"]:
                if not f["static"]:
                    out.append(f"    {self.cxx(f['type'])} {f['name']};")
            out.append("};\n")
        # Instances are registered while the bodies are lowered, so their aliases come after the forward
        # declarations and before the bodies that name them.
        for _, (alias, expr, _, _) in sorted(self.instances.items(), key=lambda kv: kv[1][0]):
            out.append(f"using {alias} = {expr};")
        out.append("")
        out.extend(b + "\n" for b in bodies)
        out.append("template <class I> struct Iid;")
        out.append("template <class I> inline constexpr GUID iid_of = Iid<I>::value;\n")
        for t in interfaces:
            out.append(f"template <> struct Iid<{t['name']}> {{ static constexpr GUID value = {guid_literal(t['guid'])}; }};")
        seen = set()
        for _, (alias, expr, iid, t) in sorted(self.instances.items(), key=lambda kv: kv[1][0]):
            if expr in seen:
                raise ValueError(f"two instances lower to {expr}")
            seen.add(expr)
            out.append(f"// {self.signature(t)}")
            out.append(f"template <> struct Iid<{alias}> {{ static constexpr GUID value = {guid_literal(iid)}; }};")
        out.append("")
        classes = [t for t in types if t["kind"] == "class"]
        out.append("// Runtime classes and their default interfaces.")
        for t in classes:
            try:
                default = self.short(self.default_interface(t["full"]))
            except ValueError:
                continue
            out.append(f"inline constexpr const wchar_t {t['name']}_ClassName[] = L\"{t['full']}\";  // {default}")
        out.append(f"\n}}  // namespace {self.namespace}\n")
        return "\n".join(out)


PROLOGUE = r"""namespace wf {

struct DateTime {
    int64_t UniversalTime;
};
struct TimeSpan {
    int64_t Duration;
};

enum class AsyncStatus : int32_t {
    Started = 0,
    Completed = 1,
    Canceled = 2,
    Error = 3,
};

template <class T> struct IVectorView : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetAt(uint32_t index, T* item) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(uint32_t* size) = 0;
    virtual HRESULT STDMETHODCALLTYPE IndexOf(T value, uint32_t* index, boolean* found) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMany(uint32_t start, uint32_t capacity, T* items, uint32_t* actual) = 0;
};

template <class T> struct IVector : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetAt(uint32_t index, T* item) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(uint32_t* size) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetView(IVectorView<T>** view) = 0;
    virtual HRESULT STDMETHODCALLTYPE IndexOf(T value, uint32_t* index, boolean* found) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetAt(uint32_t index, T item) = 0;
    virtual HRESULT STDMETHODCALLTYPE InsertAt(uint32_t index, T item) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveAt(uint32_t index) = 0;
    virtual HRESULT STDMETHODCALLTYPE Append(T item) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveAtEnd() = 0;
    virtual HRESULT STDMETHODCALLTYPE Clear() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMany(uint32_t start, uint32_t capacity, T* items, uint32_t* actual) = 0;
    virtual HRESULT STDMETHODCALLTYPE ReplaceAll(uint32_t count, T* items) = 0;
};

template <class T> struct IReference : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Value(T* value) = 0;
};

template <class R> struct IAsyncOperation;
template <class R> struct AsyncOperationCompletedHandler : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(IAsyncOperation<R>* operation, AsyncStatus status) = 0;
};
template <class R> struct IAsyncOperation : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(AsyncOperationCompletedHandler<R>* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(AsyncOperationCompletedHandler<R>** handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(R* results) = 0;
};

template <class R, class P> struct IAsyncOperationWithProgress;
template <class R, class P> struct AsyncOperationProgressHandler : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(IAsyncOperationWithProgress<R, P>* operation, P progress) = 0;
};
template <class R, class P> struct AsyncOperationWithProgressCompletedHandler : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(IAsyncOperationWithProgress<R, P>* operation, AsyncStatus status) = 0;
};
template <class R, class P> struct IAsyncOperationWithProgress : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Progress(AsyncOperationProgressHandler<R, P>* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Progress(AsyncOperationProgressHandler<R, P>** handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Completed(AsyncOperationWithProgressCompletedHandler<R, P>* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(AsyncOperationWithProgressCompletedHandler<R, P>** handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(R* results) = 0;
};

}  // namespace wf
"""


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--winmd")
    ap.add_argument("--namespace", default="winrt_abi")
    ap.add_argument("--source-note", default="")
    ap.add_argument("--out")
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args()
    if args.selftest:
        return selftest()
    if not args.winmd or not args.out:
        ap.error("--winmd and --out are required")
    text = Generator(Metadata(args.winmd), args.namespace, args.source_note or args.winmd).generate()
    with open(args.out, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
