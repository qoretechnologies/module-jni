#!/usr/bin/env python3
"""Independently reopen the shipment fixture and filled XLSX as OOXML."""
import sys
from pathlib import Path
from xml.etree import ElementTree as ET
from zipfile import ZipFile

S = "{http://schemas.openxmlformats.org/spreadsheetml/2006/main}"
mode, fixture, directory = sys.argv[1:]
directory = Path(directory)


def altered(name, part, edit):
    with ZipFile(fixture) as src, ZipFile(directory / (name + ".xlsx"), "w") as dst:
        for item in src.infolist():
            data = src.read(item)
            if item.filename == part:
                root = ET.fromstring(data)
                edit(root)
                data = ET.tostring(root, encoding="utf-8")
            dst.writestr(item, data)


def named(root, key, formula):
    node = ET.SubElement(root.find(S + "definedNames"), S + "definedName", name=key)
    node.text = formula
    return node


def inline_targets(sheet):
    """Give the target cells inline strings, as streaming writers do for every text"""
    for address in ("B3", "A6", "B6", "C6"):
        c = sheet.find(f".//{S}c[@r='{address}']")
        for child in list(c):
            c.remove(child)
        c.set("t", "inlineStr")
        ET.SubElement(ET.SubElement(c, S + "is"), S + "t").text = "Placeholder"


if mode == "prepare-inline-strings":
    altered("inline-strings", "xl/worksheets/sheet1.xml", inline_targets)
    sys.exit(0)

if mode == "prepare":
    with (directory / "oversize.xlsx").open("wb") as f:
        f.truncate(16 * 1024 * 1024 + 1)
    altered("overlap", "xl/workbook.xml", lambda w: named(w, "Alias", "'Shipment Form'!$B$3"))
    altered("table-overlap", "xl/workbook.xml", lambda w: named(w, "InsideTable", "'Shipment Form'!$A$6"))
    altered("ambiguous", "xl/workbook.xml",
            lambda w: named(w, "Partner", "'Instructions'!$C$3").set("localSheetId", "1"))
    altered("protected", "xl/worksheets/sheet1.xml", lambda w: ET.SubElement(w, S + "sheetProtection", sheet="1"))
    altered("totals", "xl/tables/table1.xml", lambda t: t.set("totalsRowCount", "1"))
    sys.exit(0)


def xml(archive, member):
    return ET.fromstring(archive.read(member))


def cell(sheet, address):
    return sheet.find(f".//{S}c[@r='{address}']")


def value(c, strings):
    if c.get("t") == "inlineStr":
        return "".join(c.find(S + "is").itertext())
    val = c.findtext(S + "v")
    return strings[int(val)] if c.get("t") == "s" else val


def verify(name, count):
    with ZipFile(fixture) as src, ZipFile(directory / name) as out:
        assert out.testzip() is None
        strings = ["".join(si.itertext()) for si in xml(out, "xl/sharedStrings.xml")]
        sheet = xml(out, "xl/worksheets/sheet1.xml")
        source = xml(src, "xl/worksheets/sheet1.xml")
        assert value(cell(sheet, "A1"), strings) == "Northwind Freight"
        partner = cell(sheet, "B3")
        assert value(partner, strings) == "=literal" and partner.find(S + "f") is None
        for member in src.namelist():
            if member.startswith("xl/media/"):
                assert src.read(member) == out.read(member)
        drawing = "xl/drawings/drawing1.xml"
        assert any(node.tag.endswith("}pic") for node in xml(out, drawing).iter())
        def anchors(archive):
            return [(n.tag, n.text) for n in xml(archive, drawing).iter()
                    if n.tag.rsplit("}", 1)[-1] in ("row", "col", "rowOff", "colOff")]
        assert anchors(src) == anchors(out)
        table = xml(out, "xl/tables/table1.xml")
        ref = f"A5:C{5 + max(1, count)}"
        assert table.get("ref") == table.find(S + "autoFilter").get("ref") == ref
        for i in range(count):
            row = str(6 + i)
            assert value(cell(sheet, "A" + row), strings) == f"{i + 1:05d}"
            date = cell(sheet, "B" + row)
            assert date.get("t", "n") == "n" and float(date.findtext(S + "v")) == 45963
            assert date.get("s") == cell(source, "B6").get("s")
            assert float(value(cell(sheet, "C" + row), strings)) == i + 1
        if not count:
            assert all(cell(sheet, col + "6").find(S + "v") is None for col in "ABC")
        footer = 8 + max(0, count - 1)
        assert f"A{footer}:B{footer}" in [m.get("ref") for m in sheet.iter(S + "mergeCell")]
        assert "Shipments" in cell(sheet, "C" + str(footer)).findtext(S + "f")
        workbook = xml(out, "xl/workbook.xml")
        names = {n.get("name"): n.text for n in workbook.iter(S + "definedName")}
        assert names["FooterRange"].endswith(f"$A${footer}:$C${footer}"), names
        assert names["TotalUnits"].endswith(f"$C${footer}")
        instructions = xml(out, "xl/worksheets/sheet2.xml")
        assert value(cell(instructions, "A1"), strings) == "Keep this sheet"
        assert cell(instructions, "A2").findtext(S + "f") == f"'Shipment Form'!C{footer}"
        terms = xml(out, "xl/worksheets/sheet3.xml")
        assert value(cell(terms, "A1"), strings) == "Contract terms"
        assert value(cell(terms, "A3"), strings) == "Net 30"
        assert cell(terms, "B3").findtext(S + "f") == "30+0"
        assert terms.find(f".//{S}mergeCell").get("ref") == "A1:D1"
        assert cell(terms, "A1").get("s") == cell(xml(src, "xl/worksheets/sheet3.xml"), "A1").get("s")
        assert xml(src, "xl/workbook.xml").find(S + "calcPr").get("calcMode") == "manual"
        assert workbook.find(S + "calcPr").get("calcMode", "auto") == "auto"
        assert workbook.find(S + "calcPr").get("fullCalcOnLoad") in ("true", "1")
        assert any(n.get("formatCode") == "yyyy-mm-dd" for n in xml(out, "xl/styles.xml").iter(S + "numFmt"))


def verify_scalar(name):
    with ZipFile(directory / name) as out:
        sheet = xml(out, "xl/worksheets/sheet1.xml")
        strings = ["".join(si.itertext()) for si in xml(out, "xl/sharedStrings.xml")]
        assert cell(sheet, "B3").get("t") == "b" and value(cell(sheet, "B3"), strings) == "1"
        assert cell(sheet, "C6").get("t") == "b" and value(cell(sheet, "C6"), strings) == "0"
        assert cell(sheet, "B6").find(S + "v") is None
        assert cell(sheet, "A6").find(S + "f") is None and value(cell(sheet, "A6"), strings) == "=1+2"


def verify_replaced(name):
    """Nothing is left of the inline strings, and the cells keep their styles"""
    with ZipFile(fixture) as src, ZipFile(directory / name) as out:
        data = out.read("xl/worksheets/sheet1.xml")
        assert b"Placeholder" not in data, name
        source, sheet = xml(src, "xl/worksheets/sheet1.xml"), ET.fromstring(data)
        for address in ("B3", "A6", "B6", "C6"):
            c = cell(sheet, address)
            assert c.find(S + "is") is None and c.get("t") != "inlineStr", (name, address)
            assert c.get("s", "0") == cell(source, address).get("s", "0"), (name, address)


if mode == "verify-inline-strings":
    for part in ("filled", "empty", "scalar"):
        verify_replaced(f"inline-strings-{part}.xlsx")
    verify("inline-strings-filled.xlsx", 3)
    verify("inline-strings-empty.xlsx", 0)
    verify_scalar("inline-strings-scalar.xlsx")
    sys.exit(0)

verify("inline.xlsx", 3)
verify("location.xlsx", 3)
verify("empty.xlsx", 0)
verify_scalar("scalar.xlsx")
