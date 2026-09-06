#!/usr/bin/env python3
"""Erzeugt die PARAM.SFO fuer das PSP-Speicherverzeichnis.

Ein Spielstand, der im XMB auftauchen soll, liegt nicht als lose Datei
irgendwo, sondern als Verzeichnis unter `ms0:/PSP/SAVEDATA/<Kennung>/` mit
einer PARAM.SFO darin. Die PARAM.SFO ist es, die dem XMB Titel und
Beschreibung nennt; ohne sie zeigt es das Verzeichnis gar nicht an.

Warum beim Bauen und nicht zur Laufzeit: die Datei ist ein Binaerformat mit
einer sortierten Schluesseltabelle und drei ineinandergreifenden Versaetzen.
Das zur Laufzeit in C zusammenzusetzen waere mehr Code als der eigentliche
Spielstand und liesse sich nur auf dem Geraet pruefen. Hier wird sie einmal
erzeugt, sofort wieder eingelesen und Feld fuer Feld gegen die Eingabe
verglichen -- schlaegt das fehl, bricht der Bau ab. Dasselbe Verfahren wie
bei den Nachrichtentabellen (gen_message_entries.py).

Format (PSF, Version 1.1):
  Kopf      20 Byte: Magie "\\0PSF", Version, Beginn Schluesseltabelle,
                     Beginn Datentabelle, Anzahl Eintraege
  Index     16 Byte je Eintrag: Schluesselversatz (u16), Datenformat (u16),
                     benutzte Laenge (u32), Hoechstlaenge (u32),
                     Datenversatz (u32)
  Schluessel  nullterminierte Namen, ALPHABETISCH sortiert
  Daten     die Werte, an der Hoechstlaenge ausgerichtet

Datenformate: 0x0004 binaer, 0x0204 Zeichenkette mit Null, 0x0404 u32.
"""

import argparse
import struct
import sys

FMT_BINARY = 0x0004
FMT_STRING = 0x0204
FMT_UINT32 = 0x0404


def build_sfo(entries):
    """entries: Liste (schluessel, format, wert, hoechstlaenge).

    Die Schluesseltabelle MUSS alphabetisch sortiert sein -- das Betriebs-
    system sucht darin binaer. Wir sortieren hier, statt uns auf die
    Aufrufreihenfolge zu verlassen.
    """
    entries = sorted(entries, key=lambda e: e[0])

    key_blob = bytearray()
    key_offsets = []
    for key, _fmt, _val, _maxlen in entries:
        key_offsets.append(len(key_blob))
        key_blob += key.encode('ascii') + b'\x00'
    while len(key_blob) % 4:
        key_blob += b'\x00'

    data_blob = bytearray()
    data_offsets = []
    data_lens = []
    for _key, fmt, val, maxlen in entries:
        if fmt == FMT_UINT32:
            raw = struct.pack('<I', val)
        elif fmt == FMT_STRING:
            raw = val.encode('utf-8') + b'\x00'
        else:
            raw = bytes(val)
        if len(raw) > maxlen:
            raise ValueError(f"{_key}: {len(raw)} Byte passen nicht in {maxlen}")
        data_offsets.append(len(data_blob))
        data_lens.append(len(raw))
        data_blob += raw + b'\x00' * (maxlen - len(raw))

    header_size = 20
    index_size = 16 * len(entries)
    key_table_start = header_size + index_size
    data_table_start = key_table_start + len(key_blob)

    out = bytearray()
    out += b'\x00PSF' + struct.pack('<III', 0x00000101, key_table_start, data_table_start)
    out += struct.pack('<I', len(entries))
    for i, (_key, fmt, _val, maxlen) in enumerate(entries):
        out += struct.pack('<HHIII', key_offsets[i], fmt, data_lens[i], maxlen, data_offsets[i])
    out += key_blob
    out += data_blob
    return bytes(out)


def parse_sfo(blob):
    """Zurueckelesen, damit der Bau nicht auf eine ungeprueefte Datei baut."""
    if blob[:4] != b'\x00PSF':
        raise ValueError("keine PSF-Magie")
    version, key_start, data_start, count = struct.unpack('<IIII', blob[4:20])
    if version != 0x00000101:
        raise ValueError(f"unerwartete Version {version:#x}")
    out = {}
    for i in range(count):
        off = 20 + 16 * i
        key_off, fmt, dlen, dmax, data_off = struct.unpack('<HHIII', blob[off:off + 16])
        kend = blob.index(b'\x00', key_start + key_off)
        key = blob[key_start + key_off:kend].decode('ascii')
        raw = blob[data_start + data_off:data_start + data_off + dlen]
        if fmt == FMT_UINT32:
            val = struct.unpack('<I', raw)[0]
        elif fmt == FMT_STRING:
            val = raw.rstrip(b'\x00').decode('utf-8')
        else:
            val = bytes(raw)
        out[key] = (fmt, val, dmax)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', required=True, help="Ziel-C-Datei")
    ap.add_argument('--directory', default='OOTPSP0000', help="Name unter PSP/SAVEDATA/")
    ap.add_argument('--title', default='The Legend of Zelda: Ocarina of Time')
    ap.add_argument('--savedata-title', default='Ocarina of Time')
    ap.add_argument('--detail', default='Spielstand (Cartridge-SRAM, 32 KB)')
    args = ap.parse_args()

    entries = [
        # "MS" heisst: liegt auf dem Memory Stick. Ohne das taucht der
        # Eintrag im XMB nicht auf.
        ('CATEGORY', FMT_STRING, 'MS', 4),
        ('PARENTAL_LEVEL', FMT_UINT32, 0, 4),
        ('SAVEDATA_DETAIL', FMT_STRING, args.detail, 1024),
        ('SAVEDATA_DIRECTORY', FMT_STRING, args.directory, 64),
        # Die Pruefsummenliste bleibt null: sie beschreibt die VERSCHLUESSELTEN
        # Dateien, die sceUtilitySavedata anlegt. Unsere DATA.BIN ist
        # unverschluesselt, also gibt es dort nichts einzutragen. Das XMB
        # listet, kopiert und loescht den Eintrag trotzdem.
        ('SAVEDATA_FILE_LIST', FMT_BINARY, b'\x00' * 3168, 3168),
        ('SAVEDATA_PARAMS', FMT_BINARY, b'\x00' * 128, 128),
        ('SAVEDATA_TITLE', FMT_STRING, args.savedata_title, 128),
        ('TITLE', FMT_STRING, args.title, 128),
    ]

    blob = build_sfo(entries)

    # Sofort zurueckelesen und Feld fuer Feld vergleichen.
    got = parse_sfo(blob)
    for key, fmt, val, maxlen in entries:
        if key not in got:
            sys.exit(f"FEHLER: {key} fehlt beim Zurueckelesen")
        gfmt, gval, gmax = got[key]
        if (gfmt, gval, gmax) != (fmt, val, maxlen):
            sys.exit(f"FEHLER: {key} kam anders zurueck: {gval!r} statt {val!r}")
    if len(got) != len(entries):
        sys.exit("FEHLER: Anzahl der Eintraege stimmt nicht")

    with open(args.out, 'w', encoding='utf-8') as f:
        f.write("/* ERZEUGT von psp/tools/gen_savedata_sfo.py -- nicht von Hand aendern.\n")
        f.write(" * PARAM.SFO fuer ms0:/PSP/SAVEDATA/%s/ .\n" % args.directory)
        f.write(" * Beim Erzeugen zurueckgelesen und Feld fuer Feld geprueft. */\n\n")
        f.write("const unsigned char gPspSavedataParamSfo[] = {\n")
        for i in range(0, len(blob), 16):
            f.write('    ' + ' '.join('0x%02x,' % b for b in blob[i:i + 16]) + '\n')
        f.write("};\n")
        f.write("const unsigned int gPspSavedataParamSfoSize = %d;\n" % len(blob))
        f.write('const char gPspSavedataDirName[] = "%s";\n' % args.directory)

    print("PARAM.SFO: %d Byte, %d Eintraege, geprueft" % (len(blob), len(entries)))


if __name__ == '__main__':
    main()
