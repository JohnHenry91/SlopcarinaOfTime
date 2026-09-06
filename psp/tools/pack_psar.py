#!/usr/bin/env python3
"""Packt .z64 und alle Blobs in EIN Archiv fuer die DATA.PSAR-Sektion der EBOOT.

Warum ueberhaupt: eine PBP ist ein Container mit acht Sektionen, und DATA.PSAR
ist die, in der PS1-Spiele ihr komplettes Disc-Abbild tragen. Sie wird beim
Start NICHT in den Arbeitsspeicher geladen -- anders als DATA.PSP, das
Programm selbst -- sondern liegt nur in der Datei und wird bei Bedarf gelesen.
Genau deshalb passen dort 91 MB hinein, die im Programm niemals Platz haetten.

Was das loest, ausser "eine Datei statt 1024":
  * Das MFILE-Limit. 1023 Blobs brauchten einen LRU von acht offenen
    Deskriptoren, weil sonst irgendwann jedes sceIoOpen im ganzen Prozess
    scheiterte. Mit einem Archiv gibt es genau einen Deskriptor.
  * Standby. Jeder offene Deskriptor stirbt beim Aufwachen; einer laesst sich
    trivial wieder oeffnen, 1023 nicht.
  * Die Segment-8/9-Kollision. Sie entsteht nur, weil unser Modul ueber die
    Adresse 0x09000000 hinausreicht -- und zwar um 382 KB, bei 4,74 MB
    einkompilierten Assets. Wandern die hier hinein, liegt das ganze Modul
    unterhalb der Grenze, und "Adresse im Modul" wird zu einem BEWEIS fuer
    "nativer Zeiger" statt zu einer Vermutung.

Die Namen kommen aus den erzeugten Registries, nicht aus einem
Verzeichnis-Glob: der Lader schlaegt genau unter diesen Zeichenketten nach,
und ein Name, der nur fast stimmt, waere ein stiller Fehlschlag.

Format (alles little-endian, wie die PSP):
    0x00  char     magic[8]     "OOTPSAR1"
    0x08  uint32   entryCount
    0x0C  uint32   tocOffset    (immer 0x20)
    0x10  uint32   dataAlign
    0x14  uint32   totalSize
    0x18  uint32   reserved[2]
    0x20  Eintraege je 72 Byte: char name[64]; uint32 offset; uint32 size
          danach die Daten, jeweils an dataAlign ausgerichtet.
"""

import argparse
import os
import re
import struct
import sys

MAGIC = b'OOTPSAR1'
HEADER_SIZE = 0x20
NAME_LEN = 64
ENTRY_SIZE = NAME_LEN + 8
ROM_ENTRY_NAME = 'rom'

# 64 Byte ist die Cachezeilengroesse der PSP. Ein Eintrag, der daran
# ausgerichtet beginnt, laesst sich ohne Lese-Modifizier-Zyklus in einen
# ausgerichteten Puffer holen.
DEFAULT_ALIGN = 64


def fnv1a(name):
    """Muss Byte fuer Byte dieselbe Rechnung sein wie PspPsarHash() im Lader."""
    h = 0x811C9DC5
    for b in name.encode('utf-8'):
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


def read_registry_paths(path, path_group):
    """Zieht die Blob-Pfade aus einer erzeugten .inc-Datei.

    Bewusst eine strenge Zeilenform statt eines lockeren Suchmusters: die
    Registries sind erzeugt, ihre Form ist stabil, und eine Zeile, die nicht
    passt, soll auffallen statt uebersprungen zu werden.
    """
    out = []
    with open(path, encoding='utf-8') as f:
        for lineno, line in enumerate(f, 1):
            line = line.strip()
            if not line or line.startswith('/*') or line.startswith('*'):
                continue
            m = re.match(r'^\{[^"]*"([^"]+)"\s*\},?$', line)
            if not m:
                sys.exit(f"{path}:{lineno}: unerwartete Zeile: {line!r}")
            out.append(m.group(path_group))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', required=True)
    ap.add_argument('--rom', required=True, help="die .z64")
    ap.add_argument('--blob-root', required=True,
                    help="Verzeichnis, gegen das die Registry-Pfade aufgeloest werden")
    ap.add_argument('--registry', action='append', required=True,
                    help="erzeugte .inc mit den Blob-Pfaden (mehrfach erlaubt)")
    ap.add_argument('--align', type=int, default=DEFAULT_ALIGN)
    args = ap.parse_args()

    names = [ROM_ENTRY_NAME]
    sources = {ROM_ENTRY_NAME: args.rom}

    for reg in args.registry:
        for rel in read_registry_paths(reg, 1):
            if rel in sources:
                continue  # derselbe Blob steht in beiden Registries -- einmal reicht
            src = os.path.join(args.blob_root, os.path.basename(rel))
            if not os.path.isfile(src):
                sys.exit(f"FEHLER: {reg} nennt {rel}, aber {src} fehlt")
            names.append(rel)
            sources[rel] = src

    for n in names:
        if len(n.encode('utf-8')) >= NAME_LEN:
            sys.exit(f"FEHLER: Name zu lang fuer das Inhaltsverzeichnis: {n}")

    # Der Lader haelt zur Laufzeit KEINE Namen, sondern nur deren FNV-1a-Hash:
    # 1024 Namen zu je 64 Byte waeren 64 KB Arbeitsspeicher fuer etwas, das nur
    # beim Nachschlagen gebraucht wird, und ein linearer Namensvergleich pro
    # Audio-Lesevorgang -- mehrere pro Frame -- waere ohnehin zu teuer.
    #
    # Das ist nur zulaessig, wenn die Hashes eindeutig sind. Statt zur Laufzeit
    # auf Glueck zu setzen, wird es hier bewiesen. Schlaegt es fehl, ist der
    # Bau kaputt und nicht das Spiel.
    hashes = {}
    for n in names:
        h = fnv1a(n)
        if h in hashes:
            sys.exit(f"FEHLER: Hash-Kollision zwischen {hashes[h]!r} und {n!r} -- "
                     f"Namen aendern oder den Lader auf Namensvergleich umstellen")
        hashes[h] = n

    data_start = HEADER_SIZE + ENTRY_SIZE * len(names)
    if data_start % args.align:
        data_start += args.align - (data_start % args.align)

    offsets = {}
    sizes = {}
    cursor = data_start
    for n in names:
        size = os.path.getsize(sources[n])
        offsets[n] = cursor
        sizes[n] = size
        cursor += size
        if cursor % args.align:
            cursor += args.align - (cursor % args.align)
    total = cursor

    tmp = args.out + '.tmp'
    with open(tmp, 'wb') as out:
        out.write(MAGIC)
        out.write(struct.pack('<IIII', len(names), HEADER_SIZE, args.align, total))
        out.write(struct.pack('<II', 0, 0))
        for n in names:
            out.write(n.encode('utf-8').ljust(NAME_LEN, b'\x00'))
            out.write(struct.pack('<II', offsets[n], sizes[n]))
        for n in names:
            out.seek(offsets[n])
            with open(sources[n], 'rb') as f:
                while True:
                    chunk = f.read(1 << 20)
                    if not chunk:
                        break
                    out.write(chunk)
        out.truncate(total)
        out.seek(total - 1)
        out.write(b'\x00')

    # Zurueckelesen und stichprobenartig vergleichen. Ein Archiv, das der
    # Lader spaeter still falsch liest, ist teurer als ein Bau, der hier
    # abbricht -- dasselbe Verfahren wie bei den Nachrichtentabellen und der
    # PARAM.SFO.
    with open(tmp, 'rb') as f:
        head = f.read(HEADER_SIZE)
        if head[:8] != MAGIC:
            sys.exit("FEHLER: eigene Magie nicht wiedergefunden")
        count, toc_off, align, tot = struct.unpack('<IIII', head[8:24])
        if count != len(names) or toc_off != HEADER_SIZE or tot != total:
            sys.exit("FEHLER: Kopf stimmt nach dem Schreiben nicht")
        f.seek(toc_off)
        seen = {}
        for _ in range(count):
            raw = f.read(ENTRY_SIZE)
            name = raw[:NAME_LEN].split(b'\x00')[0].decode('utf-8')
            off, size = struct.unpack('<II', raw[NAME_LEN:])
            seen[name] = (off, size)
        if set(seen) != set(names):
            sys.exit("FEHLER: Namen im Inhaltsverzeichnis weichen ab")
        # Erster, letzter und der groesste Eintrag, jeweils Anfang und Ende.
        probe = {names[0], names[-1], max(names, key=lambda n: sizes[n])}
        for n in sorted(probe):
            off, size = seen[n]
            if (off, size) != (offsets[n], sizes[n]):
                sys.exit(f"FEHLER: {n} steht falsch im Inhaltsverzeichnis")
            if off % align:
                sys.exit(f"FEHLER: {n} ist nicht ausgerichtet")
            with open(sources[n], 'rb') as src:
                f.seek(off)
                if f.read(4096) != src.read(4096):
                    sys.exit(f"FEHLER: {n} beginnt anders als die Quelle")
                if size > 4096:
                    src.seek(size - 4096)
                    f.seek(off + size - 4096)
                    if f.read(4096) != src.read(4096):
                        sys.exit(f"FEHLER: {n} endet anders als die Quelle")

    os.replace(tmp, args.out)
    print("PSAR: %d Eintraege, %.1f MB, ausgerichtet auf %d, geprueft"
          % (len(names), total / 1048576.0, args.align))


if __name__ == '__main__':
    main()
