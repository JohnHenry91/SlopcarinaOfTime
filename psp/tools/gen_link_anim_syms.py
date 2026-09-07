#!/usr/bin/env python3
"""Absolute Symbole fuer link_animetion, damit die 2,5 MB nicht mehr im EBOOT liegen.

HINTERGRUND
-----------
`extracted/.../link_animetion.c` ist mit 2,46 MB die groesste einzelne
Asset-Quelle des Ports und war bis hierher fest mitgelinkt -- also 2,46 MB
Arbeitsspeicher, die auf der PSP dauerhaft belegt sind, obwohl pro Bild nur
134 Bytes daraus gelesen werden (ein einziges Animationsbild von Link).

Der Knoten war `gameplay_keep`s `player_anim_headers.c`: dessen
`LinkAnimationHeader`-Eintraege halten im Feld `segment` einen ECHTEN,
vom Linker aufgeloesten Zeiger auf `gPlayerAnim_*_Data` -- solange diese
Symbole nur in link_animetion.c existieren, zieht der Linker die ganze Datei
herein.

Die Aufloesung: dieselben Symbole als ABSOLUTE Adressen definieren, naemlich
als N64-Segmentadressen `0x07000000 + Dateiversatz`. Dann

  * ist link_animetion.c nicht mehr noetig und faellt aus dem Build,
  * bleibt player_anim_headers.c unveraendert (es sieht weiterhin ein Symbol),
  * und AnimTaskQueue_AddLoadPlayerFrame nimmt von selbst den richtigen Zweig:
    PspStaticAssetIsStatic() antwortet fuer 0x07xxxxxx "nicht nativ", also
    laeuft der DMA-Pfad mit LINK_ANIMATION_OFFSET (romStart +
    SEGMENT_OFFSET(addr) + Bildversatz) und dem Big-Endian-Fixup -- genau der
    Weg, den der Kommentar dort seit jeher als Rueckfallebene beschreibt.

Der Basisabzug PSP_MODULE_BASE ist derselbe Kniff wie in
psp/src/segment_roms_psp.c: der PSP-Modullader addiert die Ladeadresse auf
JEDE relozierte Wortstelle, auch auf absolute Symbole. Vorher abziehen hebt das
exakt auf.

DIE VERSAETZE SIND NICHT GERATEN
--------------------------------
link_animetion.c enthaelt zwischen den Animationen Fuellfelder, deren Namen
ihren eigenen Dateiversatz tragen (`link_animetion_zeros_000A78`). Dieses
Skript laeuft die Datei in Reihenfolge durch, summiert die Groessen und
PRUEFT jeden dieser 394 Namen gegen den selbst errechneten Versatz. Stimmt auch
nur einer nicht, bricht es ab, statt eine falsche Tabelle zu erzeugen.
"""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC_C = os.path.join(ROOT, "extracted/pal-1.0/assets/misc/link_animetion/link_animetion.c")
SRC_H = os.path.join(ROOT, "extracted/pal-1.0/assets/misc/link_animetion/link_animetion.h")
OUT_C = os.path.join(ROOT, "psp/build/psp_link_anim_syms_gen.c")

PSP_MODULE_BASE = 0x08804000
LINK_ANIM_SEGMENT = 0x07000000
# include/player.h: PLAYER_LIMB_MAX == 0x16. Ein Bild sind
# (PLAYER_LIMB_MAX * 3 + 1) s16 -- 22 Gelenke zu je drei Winkeln plus das
# Wurzel-Flag --, also 134 Bytes. Dieselbe Rechnung wie in
# AnimTaskQueue_AddLoadPlayerFrame (sizeof(Vec3s) * limbCount + 2).
PLAYER_LIMB_MAX = 0x16
S16_PER_FRAME = PLAYER_LIMB_MAX * 3 + 1


def main():
    framecounts = {}
    for line in open(SRC_H, encoding="utf-8"):
        m = re.match(r"#define\s+FRAMECOUNT_(\w+)\s+(\d+)\s*$", line.strip())
        if m:
            framecounts[m.group(1)] = int(m.group(2))

    entries = []
    offset = 0
    checked_pads = 0

    for line in open(SRC_C, encoding="utf-8"):
        line = line.strip()

        m = re.match(r"s16\s+(\w+)\[FRAMECOUNT_(\w+)\s*\*\s*\(PLAYER_LIMB_MAX\s*\*\s*3\s*\+\s*1\)\]\s*=", line)
        if m:
            # Jedes Symbol beginnt an einer durch 4 teilbaren Stelle. Das ist
            # keine Annahme: eine Animation mit ungerader Bildzahl endet auf
            # einer nur durch 2 teilbaren Adresse (L_bouzen: 15 Bilder, Ende
            # 0x1CDA), und das naechste benannte Fuellfeld liegt dort bei
            # 0x1CDC. Die Pruefung unten faellt sofort auf, wenn die Regel
            # anderswo nicht traegt.
            offset = (offset + 3) & ~3
            name, fc_name = m.group(1), m.group(2)
            if name != fc_name:
                sys.exit("FRAMECOUNT passt nicht zum Feld: %s vs %s" % (name, fc_name))
            if name not in framecounts:
                sys.exit("kein FRAMECOUNT fuer %s" % name)
            entries.append((name, offset))
            offset += framecounts[name] * S16_PER_FRAME * 2
            continue

        m = re.match(r"u8\s+link_animetion_zeros_([0-9A-Fa-f]+)\[(\d+)\]", line)
        if m:
            offset = (offset + 3) & ~3
            declared = int(m.group(1), 16)
            if declared != offset:
                sys.exit("Versatz laeuft auseinander: link_animetion_zeros_%s liegt laut Name bei 0x%X, "
                         "gerechnet 0x%X" % (m.group(1), declared, offset))
            checked_pads += 1
            offset += int(m.group(2))
            continue

    if not entries:
        sys.exit("keine Animationsfelder gefunden -- hat sich das Format geaendert?")
    if checked_pads == 0:
        sys.exit("kein einziges Fuellfeld geprueft -- die Pruefung waere wertlos")

    with open(OUT_C, "w", encoding="utf-8") as f:
        f.write("/* AUTO-GENERIERT von psp/tools/gen_link_anim_syms.py -- nicht von Hand aendern.\n"
                " *\n"
                " * Jedes gPlayerAnim_*_Data als absolutes Symbol auf seine N64-Segmentadresse\n"
                " * 0x07000000 + Dateiversatz, abzueglich der Modulbasis (der PSP-Lader addiert\n"
                " * sie beim Relozieren wieder drauf -- siehe psp/src/segment_roms_psp.c).\n"
                " *\n"
                " * Damit faellt extracted/.../link_animetion.c aus dem Build: %d Animationen,\n"
                " * %d Bytes, die nicht mehr im Arbeitsspeicher liegen. Gelesen wird pro Bild\n"
                " * ein einzelnes Animationsbild per DMA aus der .z64.\n"
                " *\n"
                " * Die Versaetze sind gegen alle %d Fuellfelder der Quelldatei geprueft, deren\n"
                " * Namen ihren eigenen Versatz tragen. */\n"
                % (len(entries), offset, checked_pads))
        f.write("\n#define PSP_MODULE_BASE 0x08804000U\n\n")
        for name, off in entries:
            value = (LINK_ANIM_SEGMENT + off - PSP_MODULE_BASE) & 0xFFFFFFFF
            f.write('__asm__(".globl %s\\n%s = 0x%08x\\n"); /* +0x%06X */\n' % (name, name, value, off))

    print("%d Symbole, %d Bytes, %d Fuellfelder geprueft -> %s"
          % (len(entries), offset, checked_pads, os.path.relpath(OUT_C, ROOT)))


if __name__ == "__main__":
    main()
