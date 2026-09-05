#!/usr/bin/env python3
"""Erzeugt die Nachrichtentabellen fuer den PSP-Port.

Auf dem N64 baut z_message.c seine `sNesMessageEntryTable` aus Zeigern, die
der Linker vergibt: `assets/text/nes_message_data_static.c` legt jede
Nachricht als eigenes `const char _message_XXXX_nes[]` an, das Linkerskript
schiebt sie in ein eigenes Segment, und der Abstand zweier aufeinander-
folgender Zeiger IST die Laenge der Nachricht.

Das laesst sich hier nicht nachbauen: es gibt kein Linkerskript, das die
Reihenfolge garantiert, und die knapp 300 KB Text muessten dafuer ins EBOOT.
Stattdessen wird dieselbe Tabelle aus dem `code`-Segment des Baseroms
gelesen -- also aus genau den Daten, die das Original zur Laufzeit benutzt --
und als Offset/Laenge-Paar je textId ausgegeben. Der Text selbst bleibt in
der .z64 und wird wie beim Original per DMA nachgeladen.

Vorbild: reference/oot-psp-z2442, tools/psp_port_asset_segments.py.
"""

import argparse
import pathlib
import struct
import sys

# Die vier Tabellen im PAL-`code`-Segment. `nes` und `staff` sind vollstaendig
# (textId, typePos, Zeiger je Eintrag, mit 0xFFFF als Endmarke); `ger` und
# `fra` sind Kindtabellen: reine Zeigerfelder, die Eintrag fuer Eintrag zu
# `nes` gehoeren. Genau so liest sie auch das Original.
PARENT_LAYOUT = {
    "nes": ("sNesMessageEntryTable", "nes_message_data_static"),
    "staff": ("sStaffMessageEntryTable", "staff_message_data_static"),
}
CHILD_LAYOUT = {
    "ger": ("sGerMessageEntryTable", "ger_message_data_static", "nes"),
    "fra": ("sFraMessageEntryTable", "fra_message_data_static", "nes"),
}


def segment_offset(addr):
    """Segmentierte N64-Adresse (0x07xxxxxx) auf den Versatz im Segment."""
    return addr & ~0x0F000000


def read_parent(code, code_vram, table_addr, segment_size):
    off = table_addr - code_vram
    raw = []
    while True:
        text_id, type_pos, addr = struct.unpack(">HBxI", code[off : off + 8])
        off += 8
        raw.append((text_id, type_pos, addr))
        if text_id == 0xFFFF:
            break

    out = []
    for i, (text_id, type_pos, addr) in enumerate(raw[:-1]):
        next_id, _, next_addr = raw[i + 1]
        start = segment_offset(addr)
        end = segment_offset(next_addr) if next_id != 0xFFFF else segment_size
        out.append((text_id, type_pos, start, end - start))
    return out


def read_child(code, code_vram, table_addr, segment_size, parent):
    off = table_addr - code_vram
    out = []
    for text_id, type_pos, _, _ in parent:
        # 0xFFFC (die Zeichensatz-Reihenfolge) steht nur in der Elterntabelle.
        if text_id == 0xFFFC:
            continue
        curr, nxt = struct.unpack(">II", code[off : off + 8])
        off += 4
        start = segment_offset(curr)
        end = segment_offset(nxt) if text_id != 0xFFFD else segment_size
        out.append((text_id, type_pos, start, end - start))
    return out


def sanity_check(name, entries, segment_size):
    """Eine Tabelle, die sich nicht luecken- und ueberlappungsfrei ueber das
    Segment legt, ist falsch gelesen -- lieber hier abbrechen als im Spiel
    Textmuell anzeigen."""
    problems = []
    for text_id, _, start, length in entries:
        if length <= 0 or start + length > segment_size:
            problems.append(f"{name} 0x{text_id:04X}: off={start} len={length}")
    if problems:
        raise SystemExit("Unplausible Nachrichteneintraege:\n  " + "\n  ".join(problems))


def emit(fp, name, entries):
    fp.write(f"const PspMessageEntry gPspMessageEntries_{name}[] = {{\n")
    for text_id, type_pos, start, length in entries:
        fp.write(f"    {{ 0x{text_id:04X}, 0x{type_pos:02X}, 0x{start:06X}, 0x{length:04X} }},\n")
    fp.write("};\n")
    fp.write(
        f"const u32 gPspMessageEntryCount_{name} = "
        f"sizeof(gPspMessageEntries_{name}) / sizeof(gPspMessageEntries_{name}[0]);\n\n"
    )


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--baserom-dir", required=True)
    ap.add_argument("--config", required=True, help="baseroms/<version>/config.yml")
    ap.add_argument("--segments", required=True, help="baseroms/<version>/segments.csv")
    ap.add_argument("-o", "--output", required=True)
    args = ap.parse_args()

    baserom = pathlib.Path(args.baserom_dir)

    # config.yml wird von Hand geparst: PyYAML ist in dieser Umgebung nicht
    # installiert, und gebraucht werden nur vier Zahlen.
    variables = {}
    for line in pathlib.Path(args.config).read_text().splitlines():
        line = line.strip()
        if ":" in line and line.split(":")[0].strip() in (
            "sNesMessageEntryTable",
            "sGerMessageEntryTable",
            "sFraMessageEntryTable",
            "sStaffMessageEntryTable",
        ):
            k, v = line.split(":", 1)
            variables[k.strip()] = int(v.strip(), 0)

    code_vram = None
    for line in pathlib.Path(args.segments).read_text().splitlines():
        if line.startswith("code,"):
            code_vram = int(line.split(",")[1], 16)
    if code_vram is None:
        raise SystemExit("kein `code`-Eintrag in segments.csv")

    code = (baserom / "code").read_bytes()
    tables = {}

    for key, (table_name, segment_name) in PARENT_LAYOUT.items():
        size = (baserom / segment_name).stat().st_size
        tables[key] = read_parent(code, code_vram, variables[table_name], size)
        sanity_check(key, tables[key], size)

    for key, (table_name, segment_name, parent_key) in CHILD_LAYOUT.items():
        size = (baserom / segment_name).stat().st_size
        tables[key] = read_child(code, code_vram, variables[table_name], size, tables[parent_key])
        sanity_check(key, tables[key], size)

    out = pathlib.Path(args.output)
    out.parent.mkdir(parents=True, exist_ok=True)
    with out.open("w") as fp:
        fp.write("/* Erzeugt von psp/tools/gen_message_entries.py -- nicht von Hand aendern. */\n")
        fp.write('#include "psp_message_entries.h"\n\n')
        for key in ("nes", "ger", "fra", "staff"):
            emit(fp, key, tables[key])

    for key in ("nes", "ger", "fra", "staff"):
        print(f"  MSGTAB  {key}: {len(tables[key])} Eintraege", file=sys.stderr)


if __name__ == "__main__":
    main()
