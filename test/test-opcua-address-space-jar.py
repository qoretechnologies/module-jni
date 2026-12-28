#!/usr/bin/env python3
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Checks the classes in the jar of the OpcUaAddressSpace module and the classes that they refer to (qore#10252).

Sandboxed code can use the module, so no class of its jar may refer to a class that connects, opens files or starts
processes: every class outside of the package has to be in ALLOWED.

usage: test-opcua-address-space-jar.py <jar> | --self-test
"""

import struct
import sys
import unittest
import zipfile

PACKAGE = "org/qore/opcua/addressspace/"

# packages whose classes only work on data; a name that ends with "/" covers the classes of this package only
ALLOWED = {
    "java/lang/", "java/lang/invoke/", "java/math/", "java/time/", "java/util/", "java/util/function/",
    "java/util/regex/", "java/util/stream/", "java/nio/charset/",
    "java/io/StringReader", "java/io/Reader", "java/io/IOException", "java/io/Serializable",
    "java/security/MessageDigest", "java/security/NoSuchAlgorithmException",
    "javax/xml/XMLConstants", "javax/xml/parsers/", "org/w3c/dom/", "org/xml/sax/", "org/xml/sax/helpers/",
    "org/qore/jni/Hash",
}

# classes of allowed packages that reach further
REFUSED = {
    "java/lang/Class", "java/lang/ClassLoader", "java/lang/Process", "java/lang/ProcessBuilder", "java/lang/Runtime",
    "java/lang/System", "java/lang/Thread", "java/util/ServiceLoader", "java/util/Scanner", "java/util/Formatter",
}

# methods of allowed classes that have a form which opens an address or a file: only the named descriptors are allowed
MEMBERS = {
    ("javax/xml/parsers/DocumentBuilder", "parse"): {"(Lorg/xml/sax/InputSource;)Lorg/w3c/dom/Document;"},
    ("javax/xml/parsers/SAXParser", "parse"): {"(Lorg/xml/sax/InputSource;Lorg/xml/sax/helpers/DefaultHandler;)V"},
    ("org/xml/sax/InputSource", "<init>"): {"(Ljava/io/Reader;)V"},
    ("org/xml/sax/InputSource", "setSystemId"): set(),
    ("org/xml/sax/InputSource", "setByteStream"): set(),
    ("org/xml/sax/XMLReader", "parse"): {"(Lorg/xml/sax/InputSource;)V"},
}


def references(data):
    """Returns the names of the classes and the (class, name, descriptor) of the methods in a class file's constants."""
    magic, _, _, count = struct.unpack_from(">IHHH", data)
    if magic != 0xCAFEBABE:
        raise ValueError("not a class file")
    sizes = {3: 4, 4: 4, 5: 8, 6: 8, 7: 2, 8: 2, 9: 4, 10: 4, 11: 4, 12: 4, 15: 3, 16: 2, 17: 4, 18: 4, 19: 2, 20: 2}
    texts, classes, pairs, methods = {}, {}, {}, []
    pos, index = 10, 1
    while index < count:
        tag = data[pos]
        pos += 1
        if tag == 1:
            size = struct.unpack_from(">H", data, pos)[0]
            texts[index] = data[pos + 2:pos + 2 + size].decode("utf-8", "replace")
            pos += 2 + size
        else:
            if tag == 7:
                classes[index] = struct.unpack_from(">H", data, pos)[0]
            elif tag == 12:
                pairs[index] = struct.unpack_from(">HH", data, pos)
            elif tag in (10, 11):
                methods.append(struct.unpack_from(">HH", data, pos))
            pos += sizes[tag]
        index += 2 if tag in (5, 6) else 1
    names = set()
    for i in classes.values():
        name = texts[i]
        if name.startswith("["):
            name = name.lstrip("[")
            if not name.startswith("L"):
                continue
            name = name[1:-1]
        names.add(name)
    return names, {(texts[classes[c]], *(texts[i] for i in pairs[p])) for c, p in methods}


def is_allowed(name):
    outer = name.split("$")[0]
    if name.startswith(PACKAGE):
        return True
    return outer not in REFUSED and (outer in ALLOWED or outer[:outer.rfind("/") + 1] in ALLOWED)


def is_allowed_method(method):
    allowed = MEMBERS.get(method[:2])
    return allowed is None or method[2] in allowed


def check(entries):
    """Returns the errors of a jar given as (name, data) pairs."""
    errors, classes = [], 0
    for name, data in entries:
        if name.endswith("/") or name == "META-INF/MANIFEST.MF":
            continue
        if not name.startswith(PACKAGE) or not name.endswith(".class"):
            errors.append(f"unexpected entry {name}")
            continue
        classes += 1
        refs, methods = references(data)
        errors += [f"{name} refers to {ref}" for ref in sorted(refs) if not is_allowed(ref)]
        errors += [f"{name} calls {'.'.join(m[:2])}{m[2]}" for m in sorted(methods) if not is_allowed_method(m)]
    if PACKAGE + "AddressSpaceSchema.class" not in [name for name, _ in entries]:
        errors.append("the jar has no AddressSpaceSchema class")
    return errors


def make_class(*names):
    """Returns the start of a class file whose constant pool names the given classes."""
    pool = b""
    for i, name in enumerate(names):
        text = name.encode()
        pool += b"\x01" + struct.pack(">H", len(text)) + text + b"\x07" + struct.pack(">H", 2 * i + 1)
    # a long constant takes two entries
    pool += b"\x05" + bytes(8)
    return struct.pack(">IHHH", 0xCAFEBABE, 0, 65, 2 * len(names) + 3) + pool


def make_call(owner, name, descriptor):
    """Returns the start of a class file whose constant pool has one method reference."""
    pool = b"".join(b"\x01" + struct.pack(">H", len(t)) + t for t in (i.encode() for i in (owner, name, descriptor)))
    pool += b"\x07" + struct.pack(">H", 1) + b"\x0c" + struct.pack(">HH", 2, 3) + b"\x0a" + struct.pack(">HH", 4, 5)
    return struct.pack(">IHHH", 0xCAFEBABE, 0, 65, 7) + pool


class SelfTest(unittest.TestCase):
    MAIN = PACKAGE + "AddressSpaceSchema.class"

    def test_allowed(self):
        names = ("java/lang/String", "java/util/Map$Entry", "[Ljava/lang/String;", "[[I", PACKAGE + "OpcUaNodeId")
        self.assertEqual([], check([(self.MAIN, make_class(*names)), ("META-INF/MANIFEST.MF", b""), ("org/", b"")]))

    def test_refused(self):
        for name in ("java/net/Socket", "java/net/URL", "java/io/File", "java/nio/file/Files", "java/lang/Runtime",
                     "java/lang/ProcessBuilder$Redirect", "java/lang/reflect/Method", "[Ljava/lang/ClassLoader;",
                     "org/eclipse/milo/opcua/sdk/client/OpcUaClient", "org/qore/dataprovider/opcua/GenericServer"):
            with self.subTest(name=name):
                self.assertEqual(1, len(check([(self.MAIN, make_class("java/lang/String", name))])))

    def test_methods(self):
        text, source = "Ljava/lang/String;", "Lorg/xml/sax/InputSource;"
        document = ")Lorg/w3c/dom/Document;"
        for owner, name, descriptor, errors in (
                ("org/xml/sax/InputSource", "<init>", "(Ljava/io/Reader;)V", 0),
                ("org/xml/sax/InputSource", "<init>", f"({text})V", 1),
                ("org/xml/sax/InputSource", "setSystemId", f"({text})V", 1),
                ("javax/xml/parsers/DocumentBuilder", "parse", f"({source}{document}", 0),
                ("javax/xml/parsers/DocumentBuilder", "parse", f"({text}{document}", 1),
                ("javax/xml/parsers/SAXParser", "parse", f"({text}Lorg/xml/sax/helpers/DefaultHandler;)V", 1),
                ("java/lang/String", "length", "()I", 0)):
            with self.subTest(owner=owner, name=name, descriptor=descriptor):
                self.assertEqual(errors, len(check([(self.MAIN, make_call(owner, name, descriptor))])))

    def test_entries(self):
        good = (self.MAIN, make_class("java/lang/Object"))
        self.assertEqual(1, len(check([good, ("org/eclipse/milo/A.class", make_class())])))
        self.assertEqual(1, len(check([good, (PACKAGE + "text.xml", b"")])))
        self.assertEqual(["the jar has no AddressSpaceSchema class"], check([]))


def main():
    if sys.argv[1:] == ["--self-test"]:
        unittest.main(argv=sys.argv[:1])
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    with zipfile.ZipFile(sys.argv[1]) as jar:
        errors = check([(name, jar.read(name)) for name in jar.namelist()])
    for error in errors:
        print(error, file=sys.stderr)
    if errors:
        sys.exit(1)
    print("the jar has only classes of the address-space parser, which refer to no other class than the allowed ones")


if __name__ == "__main__":
    main()
