/* Echtes Speichern: SsSram_ReadWrite auf eine Datei auf dem Memory Stick.
 *
 * Das Original spricht den SRAM-Baustein der Cartridge ueber PI-DMA an
 * (src/boot/ss_sram.c). Auf PSP gibt es nichts dergleichen, und der Rumpf in
 * psp/src/phase1_stubs.c war bis hierher leer -- der Port startete deshalb bei
 * jedem Start in Sram_InitDebugSave's Standardspielstand, und jedes Speichern
 * im Spiel ging ins Leere.
 *
 * Der ganze SRAM ist 0x8000 Byte gross. Das ist wenig genug, um ihn schlicht
 * komplett im Speicher zu halten und bei jedem Schreibzugriff als Ganzes
 * auszuspielen. Damit ist die Datei nach jedem einzelnen Schreibvorgang
 * vollstaendig und in sich stimmig -- es gibt keinen Zustand, in dem nur die
 * Haelfte eines Spielstands auf dem Stick liegt, weil das Geraet zwischen zwei
 * Teilschreibvorgaengen ausgeschaltet wurde. z_sram.c schreibt ohnehin nur bei
 * wirklichen Speicherpunkten, also ein paar Mal pro Sitzung.
 *
 * Der Spielstand liegt im ECHTEN PSP-Speicherverzeichnis, also als
 * ms0:/PSP/SAVEDATA/OOTPSP0000/ mit DATA.BIN und PARAM.SFO darin. Erst die
 * PARAM.SFO macht ihn fuer das XMB sichtbar -- ohne sie zeigt das Geraet das
 * Verzeichnis gar nicht an, und der Spieler koennte den Stand weder kopieren
 * noch loeschen. Die Datei wird beim Bauen erzeugt und geprueft
 * (psp/tools/gen_savedata_sfo.py) und hier nur noch hingeschrieben, wenn sie
 * fehlt.
 *
 * Was das NICHT ist: ein ueber sceUtilitySavedata geschriebener Stand. Das
 * waere der Weg eines Verkaufsspiels; es verschluesselt und signiert, und
 * seine Bedienoberflaeche muesste ueber mehrere Frames abgefragt werden. Ein
 * von Hand angelegtes Verzeichnis listet das XMB genauso -- es kann es nur
 * nicht signieren, was fuer einen unverschluesselten Stand ohne Belang ist.
 *
 * KEIN dauerhaft offener Deskriptor. Das ist Absicht: Standby zerstoert offene
 * Deskriptoren dieses Ports (siehe die Blob-Deskriptoren in der
 * Standby-Sitzung), und ein Spielstand ist genau das, was einen solchen Fehler
 * nicht ueberleben darf. Oeffnen, schreiben, schliessen -- jedes Mal.
 */

#include <pspiofilemgr.h>
#include <string.h>

#include "ultra64.h"
#include "sram.h"
#include "psp_blob_assets.h"

/* Das Original adressiert den SRAM als physikalische Adresse ab
 * OS_K1_TO_PHYSICAL(0xA8000000). Jeder Aufruf in z_sram.c hat genau diese
 * Basis plus einen Versatz. */
#define PSP_SRAM_PHYS_BASE ((u32)OS_K1_TO_PHYSICAL(0xA8000000))

#define PSP_SRAM_FILE "DATA.BIN"
#define PSP_SRAM_PROBE "save.tmp"
#define PSP_SRAM_SFO "PARAM.SFO"

extern const unsigned char gPspSavedataParamSfo[];
extern const unsigned int gPspSavedataParamSfoSize;
extern const char gPspSavedataDirName[];

/* Nicht static, damit Puffer, Pfad und Zaehler mit dem PPSSPP-Debugger direkt
 * gelesen werden koennen, wenn eine Speicherfrage aufkommt. */
u8 gPspSramImage[SRAM_SIZE];
u32 gPspSramLoaded = 0;     /* 0 = noch nicht von Platte gelesen */
u32 gPspSramFileFound = 0;  /* 1 = beim Start lag eine gueltige Datei da */
u32 gPspSramReads = 0;
u32 gPspSramWrites = 0;
u32 gPspSramFlushOk = 0;
u32 gPspSramFlushFail = 0;
s32 gPspSramLastErr = 0;
u32 gPspSramRangeRejects = 0;
u32 gPspSramPathIndex = 0;  /* welcher Kandidat gewonnen hat, 0 = noch nicht gesucht */
u32 gPspSramSfoWritten = 0; /* 1 = PARAM.SFO angelegt, 2 = unvollstaendig */
u32 gPspSramMigrated = 0;   /* 1 = aus einem frueheren Ablageort uebernommen */
char gPspSramPath[256];     /* der tatsaechlich benutzte Pfad, leer = keiner */

/* Warum der Pfad geprueft und nicht einfach gesetzt wird.
 *
 * Der erste Anlauf nahm das Basisverzeichnis der Blobs (PspBlob_GetBaseDir,
 * aus argv[0]). Unter PPSSPP ist das `umd0:/` -- und dorthin zu schreiben
 * SIEHT AUS WIE ERFOLG: sceIoWrite gibt die volle Byteanzahl zurueck, ein
 * anschliessendes Lesen liefert dieselben Bytes wieder, und das ueberlebt
 * sogar einen Spielneustart. Trotzdem entsteht keine Datei: PPSSPP haelt das
 * UMD-Abbild im Arbeitsspeicher. Am laufenden Spiel geprueft -- keine
 * save.srm im Dateisystem, kein offener Deskriptor im Emulatorprozess. Auf
 * echter Hardware ist `umd0:` ohnehin schreibgeschuetzt.
 *
 * Damit ist WEDER der Rueckgabewert NOCH ein Hin-und-Rueck-Test allein ein
 * Beleg. Bei einem Spielstand waere das der unangenehmste denkbare Fehler:
 * der Spieler sieht "gespeichert" und hat beim naechsten Einschalten nichts.
 *
 * Also zwei Bedingungen, beide notwendig:
 *   1. Der Pfad muss auf `ms0:` liegen. Der Memory Stick ist das einzige
 *      beschreibbare, dauerhafte Medium einer PSP -- umd0:, disc0: und host0:
 *      sind es nicht, gleichgueltig was sie zurueckmelden.
 *   2. Eine kleine Datei muss sich schreiben, zurueckzulesen, vergleichen und
 *      loeschen lassen. Das faengt den vollen oder schreibgeschuetzten Stick.
 *
 * Reihenfolge der Kandidaten: das Verzeichnis neben dem EBOOT zuerst -- auf
 * echter Hardware ist das `ms0:/PSP/GAME/<spiel>/` und damit richtig und
 * unabhaengig davon, wie der Ordner heisst. Danach die festen Wege, falls
 * argv[0] nichts Brauchbares hergibt (unter PPSSPP genau der Fall). */
static const char* const sSramDirs[] = {
    "ms0:/PSP/SAVEDATA/OOTPSP0000/", /* das richtige, im XMB sichtbare */
    NULL,                            /* Platzhalter: PspBlob_GetBaseDir() */
    "ms0:/PSP/GAME/OOTPSP/",
    "ms0:/",
};

/* Fruehere Ablageorte, die nur noch GELESEN werden, wenn am richtigen Ort
 * nichts liegt. Ein Spielstand, den der Spieler schon hat, darf durch einen
 * Umzug nicht verschwinden; der erste Schreibvorgang legt ihn dann am neuen
 * Ort ab. Wer hier etwas eintraegt, traegt es NIE wieder aus. */
static const char* const sSramLegacyPaths[] = {
    "ms0:/PSP/SAVEDATA/OOTPSP/save.srm",
};

static int PspSramJoin(char* out, size_t outSize, const char* dir, const char* file) {
    size_t n = strlen(dir);

    if (n + strlen(file) + 1 > outSize) {
        return 0;
    }
    memcpy(out, dir, n);
    strcpy(out + n, file);
    return 1;
}

/* Ein Byte schreiben, schliessen, wieder oeffnen, lesen, vergleichen, loeschen.
 * Nur wenn das durchlaeuft, ist das Verzeichnis wirklich beschreibbar. */
static int PspSramDirWritable(const char* dir) {
    char probe[256];
    SceUID fd;
    u8 out = 0x5A;
    u8 in = 0;
    int n;

    if (!PspSramJoin(probe, sizeof(probe), dir, PSP_SRAM_PROBE)) {
        return 0;
    }

    fd = sceIoOpen(probe, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0) {
        gPspSramLastErr = (s32)fd;
        return 0;
    }
    n = sceIoWrite(fd, &out, 1);
    sceIoClose(fd);
    if (n != 1) {
        gPspSramLastErr = n;
        sceIoRemove(probe);
        return 0;
    }

    fd = sceIoOpen(probe, PSP_O_RDONLY, 0777);
    if (fd < 0) {
        gPspSramLastErr = (s32)fd;
        return 0;
    }
    n = sceIoRead(fd, &in, 1);
    sceIoClose(fd);
    sceIoRemove(probe);

    return (n == 1) && (in == out);
}

/* Die PARAM.SFO anlegen, falls sie fehlt oder die falsche Groesse hat.
 *
 * Nur einmal geschrieben, nicht bei jedem Speichern: der Inhalt ist fest, und
 * ein Spieler, der Titel oder Beschreibung im XMB umbenannt hat, soll das
 * nicht bei jedem Speichern zurueckgesetzt bekommen. Die Groessenpruefung
 * faengt den Fall, dass ein frueherer Schreibvorgang mittendrin abgebrochen
 * ist. */
static void PspSramEnsureParamSfo(const char* dir) {
    char path[256];
    SceIoStat st;
    SceUID fd;

    if (!PspSramJoin(path, sizeof(path), dir, PSP_SRAM_SFO)) {
        return;
    }
    if (sceIoGetstat(path, &st) >= 0 && st.st_size == (SceOff)gPspSavedataParamSfoSize) {
        return; /* liegt schon da und ist vollstaendig */
    }

    fd = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0) {
        gPspSramLastErr = (s32)fd;
        return;
    }
    if (sceIoWrite(fd, gPspSavedataParamSfo, (SceSize)gPspSavedataParamSfoSize) ==
        (int)gPspSavedataParamSfoSize) {
        gPspSramSfoWritten = 1;
    } else {
        gPspSramSfoWritten = 2; /* angelegt, aber unvollstaendig */
    }
    sceIoClose(fd);
}

/* Einmalig den Pfad festlegen. Leerer gPspSramPath heisst: nirgends
 * beschreibbar -- dann bleibt der SRAM rein im Speicher, das Spiel laeuft
 * weiter, und gPspSramFlushFail sagt beim Nachsehen die Wahrheit. */
static const char* PspSramPath(void) {
    size_t i;

    if (gPspSramPath[0] != '\0' || gPspSramPathIndex == 0xFFFFFFFFu) {
        return gPspSramPath;
    }

    for (i = 0; i < sizeof(sSramDirs) / sizeof(sSramDirs[0]); i++) {
        const char* dir = (sSramDirs[i] != NULL) ? sSramDirs[i] : PspBlob_GetBaseDir();

        if (dir == NULL || dir[0] == '\0') {
            continue;
        }
        /* Bedingung 1: nur der Memory Stick. Siehe Kopfkommentar -- ohne das
         * gewinnt unter PPSSPP `umd0:/` den Hin-und-Rueck-Test und der
         * Spielstand ist beim naechsten Start des Emulators weg. */
        if (strncmp(dir, "ms0:", 4) != 0) {
            continue;
        }
        /* Das SAVEDATA-Unterverzeichnis gibt es beim ersten Start noch nicht.
         * Ein bereits vorhandenes anzulegen schadet nicht. */
        if (sSramDirs[i] != NULL) {
            sceIoMkdir(dir, 0777);
        }
        if (PspSramDirWritable(dir) && PspSramJoin(gPspSramPath, sizeof(gPspSramPath), dir, PSP_SRAM_FILE)) {
            gPspSramPathIndex = (u32)(i + 1);
            PspSramEnsureParamSfo(dir);
            return gPspSramPath;
        }
    }

    gPspSramPathIndex = 0xFFFFFFFFu; /* geprueft, nichts gefunden -- nicht erneut suchen */
    return gPspSramPath;
}

/* Beim ersten Zugriff einmalig von Platte lesen.
 *
 * Fehlt die Datei oder hat sie die falsche Groesse, bleibt der Puffer auf
 * null. Das ist genau richtig: eine leere Kopfkennung laesst Sram_VerifyAndLoadAllSaves
 * die Standardspielstaende anlegen -- dasselbe, was auf einer frischen
 * Cartridge passiert. Eine halb gelesene Datei waere schlimmer als gar keine,
 * deshalb wird nur die exakte Groesse akzeptiert. */
static int PspSramTryReadFile(const char* path) {
    SceUID fd;
    int n;

    fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) {
        gPspSramLastErr = (s32)fd;
        return 0;
    }
    n = sceIoRead(fd, gPspSramImage, (SceSize)sizeof(gPspSramImage));
    sceIoClose(fd);

    if (n == (int)sizeof(gPspSramImage)) {
        return 1;
    }
    /* Kurz gelesen: verwerfen, nicht halb glauben. */
    bzero(gPspSramImage, sizeof(gPspSramImage));
    gPspSramLastErr = n;
    return 0;
}

static void PspSramEnsureLoaded(void) {
    size_t i;

    if (gPspSramLoaded) {
        return;
    }
    gPspSramLoaded = 1;
    bzero(gPspSramImage, sizeof(gPspSramImage));

    if (PspSramPath()[0] == '\0') {
        return; /* nirgends beschreibbar -- reiner Speicher-SRAM */
    }

    if (PspSramTryReadFile(gPspSramPath)) {
        gPspSramFileFound = 1;
        return;
    }

    /* Nichts am richtigen Ort. Bevor der Spieler als neu anfaengt, die
     * frueheren Ablageorte durchsehen -- siehe sSramLegacyPaths. Uebernommen
     * wird nur in den Speicher; auf Platte landet der Stand am neuen Ort beim
     * naechsten Schreibvorgang, und die alte Datei bleibt unangetastet. Sie
     * hier zu loeschen waere die eine Handlung, die sich nicht zuruecknehmen
     * laesst, falls an dieser Uebernahme doch etwas falsch ist. */
    for (i = 0; i < sizeof(sSramLegacyPaths) / sizeof(sSramLegacyPaths[0]); i++) {
        if (PspSramTryReadFile(sSramLegacyPaths[i])) {
            gPspSramFileFound = 1;
            gPspSramMigrated = 1;
            return;
        }
    }
}

/* Den ganzen Abzug ausspielen. Siehe Kopfkommentar: als Ganzes, weil eine
 * vollstaendige Datei nach jedem Schreibvorgang mehr wert ist als der
 * gesparte Schreibaufwand. */
static void PspSramFlush(void) {
    SceUID fd;
    int n;

    if (PspSramPath()[0] == '\0') {
        gPspSramFlushFail++;
        return;
    }

    fd = sceIoOpen(gPspSramPath, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0) {
        gPspSramLastErr = (s32)fd;
        gPspSramFlushFail++;
        return;
    }
    n = sceIoWrite(fd, gPspSramImage, (SceSize)sizeof(gPspSramImage));
    sceIoClose(fd);

    if (n == (int)sizeof(gPspSramImage)) {
        gPspSramFlushOk++;
        gPspSramFileFound = 1;
    } else {
        gPspSramLastErr = n;
        gPspSramFlushFail++;
    }
}

void SsSram_ReadWrite(s32 addr, void* dramAddr, size_t size, s32 direction) {
    u32 offset = (u32)addr - PSP_SRAM_PHYS_BASE;

    PspSramEnsureLoaded();

    /* Der Bereich wird geprueft, obwohl jeder heutige Aufruf in z_sram.c
     * nachweislich innerhalb liegt: dies ist die einzige Stelle des Ports, an
     * der eine fremde Adresse einen 32-KB-Puffer treffen koennte, und ein
     * stiller Ueberlauf hier waere ein zerstoerter Spielstand statt eines
     * Absturzes -- also der unangenehmste Fehler, den man bekommen kann. Der
     * Zaehler macht die Ablehnung sichtbar, statt sie zu verschweigen. */
    if ((u32)addr < PSP_SRAM_PHYS_BASE || offset > sizeof(gPspSramImage) ||
        size > sizeof(gPspSramImage) - offset) {
        gPspSramRangeRejects++;
        return;
    }

    if (direction == OS_READ) {
        memcpy(dramAddr, gPspSramImage + offset, size);
        gPspSramReads++;
    } else if (direction == OS_WRITE) {
        memcpy(gPspSramImage + offset, dramAddr, size);
        gPspSramWrites++;
        PspSramFlush();
    }
}
