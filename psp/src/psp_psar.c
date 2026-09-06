/* Siehe psp/include/psp_psar.h fuer das Warum. Hier steht das Wie. */

#include <pspiofilemgr.h>
#include <string.h>

#include "psp_psar.h"

#define PSAR_MAGIC0 0x50544F4Fu /* "OOTP" little-endian gelesen */
#define PSAR_MAGIC1 0x31524153u /* "SAR1" */
#define PSAR_HEADER_SIZE 0x20
#define PSAR_NAME_LEN 64
#define PSAR_ENTRY_SIZE (PSAR_NAME_LEN + 8)

/* Offene Adressierung, Zweierpotenz, mindestens doppelt so gross wie die
 * erwarteten 1024 Eintraege -- bei halber Fuellung bleibt die Suche im Mittel
 * unter zwei Sonden. */
#define PSAR_SLOTS 2048

typedef struct {
    uint32_t hash;   /* 0 = Steckplatz frei */
    uint32_t offset; /* vom Anfang der PSAR-Sektion */
    uint32_t size;
} PspPsarSlot;

/* Nicht static, damit sich der Zustand mit dem PPSSPP-Debugger direkt lesen
 * laesst, wenn eine Asset-Frage aufkommt. */
uint32_t gPspPsarBase;      /* Versatz der DATA.PSAR-Sektion in der PBP */
uint32_t gPspPsarEntries;
uint32_t gPspPsarReads;
uint32_t gPspPsarMisses;    /* Name nicht im Inhaltsverzeichnis */
uint32_t gPspPsarShortReads;
uint32_t gPspPsarReopens;
uint32_t gPspPsarReopenFails;
int32_t  gPspPsarLastErr;
char     gPspPsarPath[256];

static PspPsarSlot sSlots[PSAR_SLOTS];
static SceUID sFd[PSP_PSAR_CH_COUNT];
static int sAvailable;
static volatile int sResumePending;

/* Muss Byte fuer Byte dieselbe Rechnung sein wie fnv1a() im Packer. Der
 * Packer BEWEIST beim Bauen, dass die 1024 Namen kollisionsfrei hashen --
 * deshalb darf hier auf den Namensvergleich verzichtet werden, und deshalb
 * muessen beide Rechnungen zusammenbleiben. */
static uint32_t PspPsarHash(const char* s) {
    uint32_t h = 0x811C9DC5u;

    while (*s != '\0') {
        h ^= (uint32_t)(unsigned char)*s++;
        h *= 0x01000193u;
    }
    /* 0 markiert den freien Steckplatz, also darf kein Name darauf fallen. */
    return (h == 0) ? 1u : h;
}

static void PspPsarInsert(uint32_t hash, uint32_t offset, uint32_t size) {
    uint32_t i = hash & (PSAR_SLOTS - 1);

    while (sSlots[i].hash != 0) {
        if (sSlots[i].hash == hash) {
            return; /* schon drin -- der Packer schliesst Doppelte aus */
        }
        i = (i + 1) & (PSAR_SLOTS - 1);
    }
    sSlots[i].hash = hash;
    sSlots[i].offset = offset;
    sSlots[i].size = size;
}

static const PspPsarSlot* PspPsarFind(const char* name) {
    uint32_t hash = PspPsarHash(name);
    uint32_t i = hash & (PSAR_SLOTS - 1);
    uint32_t probes = 0;

    while (sSlots[i].hash != 0) {
        if (sSlots[i].hash == hash) {
            return &sSlots[i];
        }
        i = (i + 1) & (PSAR_SLOTS - 1);
        if (++probes >= PSAR_SLOTS) {
            break;
        }
    }
    return NULL;
}

static SceUID PspPsarOpen(void) {
    return sceIoOpen(gPspPsarPath, PSP_O_RDONLY, 0777);
}

/* Standby schaltet den Memory Stick ab; jeder darueber offene Deskriptor
 * kommt ungueltig zurueck. Mit EINER Datei ist das Wiederherstellen trivial --
 * das war mit 1023 Blob-Deskriptoren der Grund fuer einen ganzen LRU. */
static void PspPsarHandleResume(void) {
    int i;

    sResumePending = 0;
    for (i = 0; i < PSP_PSAR_CH_COUNT; i++) {
        if (sFd[i] >= 0) {
            sceIoClose(sFd[i]);
        }
        sFd[i] = PspPsarOpen();
        if (sFd[i] < 0) {
            ++gPspPsarReopenFails;
        } else {
            ++gPspPsarReopens;
        }
    }
}

void PspPsar_NotifyResume(void) {
    sResumePending = 1;
}

/* Kandidaten fuer die eigene EBOOT, in dieser Reihenfolge probiert.
 *
 * argv[0] ist auf echter Hardware der richtige und ausreichende Weg. Unter
 * PPSSPP ist es `umd0:/EBOOT.PBP` -- und was der Emulator dort ausliefert, ist
 * NICHT unsere Datei: gelesen wurde ein PBP-Kopf, dessen DATA.PSAR bei 364
 * steht, also die synthetische UMD-Sicht. Dieselbe Illusion wie beim
 * Spielstand, wo Schreibvorgaenge nach umd0:/ Erfolg meldeten und nie auf der
 * Platte ankamen.
 *
 * Deshalb wird der Pfad nicht geglaubt, sondern der INHALT geprueft: erst wenn
 * an der DATA.PSAR-Stelle unsere Magie steht, gilt der Kandidat. Ein falscher
 * Pfad kostet einen fehlgeschlagenen Oeffnungsversuch und sonst nichts. */
static const char* const sEbootCandidates[] = {
    NULL, /* Platzhalter: argv[0] */
    "ms0:/PSP/GAME/OOTPSP/EBOOT.PBP",
};

/* Oeffnet `path`, prueft PBP-Kopf und PSAR-Magie und liefert bei Erfolg den
 * Deskriptor samt Basisversatz zurueck. Sonst -1. */
static SceUID PspPsarProbe(const char* path, uint32_t* baseOut) {
    unsigned char pbp[40];
    unsigned char head[8];
    uint32_t base;
    SceUID fd;

    fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    if (fd < 0) {
        gPspPsarLastErr = (int32_t)fd;
        return -1;
    }
    /* Der PBP-Kopf: Magie(4) + Version(4) + ACHT Sektionsversaetze ab Byte 8.
     * DATA.PSAR ist Index 7, steht also bei Byte 8 + 7*4 = 36.
     *
     * Byte 32 waere Index 6 = DATA.PSP, das Programm selbst. Genau das stand
     * hier zuerst, und die Sonde hat es sofort verraten: gPspPsarBase kam als
     * 364 heraus, was exakt der Versatz von DATA.PSP in dieser EBOOT ist.
     * Eine Basis, die aussieht wie ein plausibler kleiner Wert, ist der
     * unangenehmste Zahlendreher -- deshalb steht die Rechnung hier
     * ausgeschrieben. */
    if (sceIoRead(fd, pbp, sizeof(pbp)) != (int)sizeof(pbp) ||
        pbp[0] != 0x00 || pbp[1] != 'P' || pbp[2] != 'B' || pbp[3] != 'P') {
        gPspPsarLastErr = -1;
        sceIoClose(fd);
        return -1;
    }
    base = (uint32_t)pbp[36] | ((uint32_t)pbp[37] << 8) |
           ((uint32_t)pbp[38] << 16) | ((uint32_t)pbp[39] << 24);

    sceIoLseek(fd, (SceOff)base, PSP_SEEK_SET);
    if (sceIoRead(fd, head, sizeof(head)) != (int)sizeof(head)) {
        gPspPsarLastErr = -2;
        sceIoClose(fd);
        return -1;
    }
    if (memcmp(head, "OOTPSAR1", 8) != 0) {
        gPspPsarLastErr = -3;
        sceIoClose(fd);
        return -1;
    }
    *baseOut = base;
    return fd;
}

void PspPsar_Init(const char* ebootPath) {
    unsigned char head[PSAR_HEADER_SIZE];
    uint32_t count;
    uint32_t tocOff;
    uint32_t i;
    uint32_t c;
    SceUID fd = -1;
    int n;

    for (i = 0; i < PSP_PSAR_CH_COUNT; i++) {
        sFd[i] = -1;
    }

    for (c = 0; c < sizeof(sEbootCandidates) / sizeof(sEbootCandidates[0]); c++) {
        const char* cand = (sEbootCandidates[c] != NULL) ? sEbootCandidates[c] : ebootPath;

        if (cand == NULL || cand[0] == '\0') {
            continue;
        }
        fd = PspPsarProbe(cand, &gPspPsarBase);
        if (fd >= 0) {
            for (i = 0; cand[i] != '\0' && i < sizeof(gPspPsarPath) - 1; i++) {
                gPspPsarPath[i] = cand[i];
            }
            gPspPsarPath[i] = '\0';
            break;
        }
    }
    if (fd < 0) {
        /* Keine brauchbare PSAR-Sektion gefunden. Kein Fehler an sich -- der
         * Lader faellt dann auf die losen Dateien zurueck. */
        return;
    }

    sceIoLseek(fd, (SceOff)gPspPsarBase, PSP_SEEK_SET);
    if (sceIoRead(fd, head, sizeof(head)) != (int)sizeof(head)) {
        gPspPsarLastErr = -2;
        sceIoClose(fd);
        return;
    }
    count  = (uint32_t)head[8]  | ((uint32_t)head[9] << 8)  | ((uint32_t)head[10] << 16) | ((uint32_t)head[11] << 24);
    tocOff = (uint32_t)head[12] | ((uint32_t)head[13] << 8) | ((uint32_t)head[14] << 16) | ((uint32_t)head[15] << 24);

    if (count == 0 || count > (PSAR_SLOTS / 2)) {
        /* Ueber der halben Tabelle wuerde die offene Adressierung entarten.
         * Lieber gar nicht benutzen als langsam und unberechenbar. */
        gPspPsarLastErr = -4;
        sceIoClose(fd);
        return;
    }

    sceIoLseek(fd, (SceOff)(gPspPsarBase + tocOff), PSP_SEEK_SET);
    for (i = 0; i < count; i++) {
        unsigned char e[PSAR_ENTRY_SIZE];
        uint32_t off;
        uint32_t size;

        n = sceIoRead(fd, e, sizeof(e));
        if (n != (int)sizeof(e)) {
            gPspPsarLastErr = -5;
            sceIoClose(fd);
            return;
        }
        e[PSAR_NAME_LEN - 1] = '\0';
        off  = (uint32_t)e[PSAR_NAME_LEN]     | ((uint32_t)e[PSAR_NAME_LEN + 1] << 8) |
               ((uint32_t)e[PSAR_NAME_LEN + 2] << 16) | ((uint32_t)e[PSAR_NAME_LEN + 3] << 24);
        size = (uint32_t)e[PSAR_NAME_LEN + 4] | ((uint32_t)e[PSAR_NAME_LEN + 5] << 8) |
               ((uint32_t)e[PSAR_NAME_LEN + 6] << 16) | ((uint32_t)e[PSAR_NAME_LEN + 7] << 24);
        PspPsarInsert(PspPsarHash((const char*)e), off, size);
    }
    sceIoClose(fd);

    gPspPsarEntries = count;

    for (i = 0; i < PSP_PSAR_CH_COUNT; i++) {
        sFd[i] = PspPsarOpen();
        if (sFd[i] < 0) {
            gPspPsarLastErr = (int32_t)sFd[i];
            /* Ein fehlender Kanal macht das Archiv nicht unbrauchbar; der
             * Lesevorgang faellt dann fuer diesen Kanal aus und der Aufrufer
             * nimmt seinen eigenen Rueckfallpfad. */
        }
    }
    sAvailable = 1;
}

int PspPsar_Available(void) {
    return sAvailable;
}

uint32_t PspPsar_EntrySize(const char* name) {
    const PspPsarSlot* s;

    if (!sAvailable || name == NULL) {
        return 0;
    }
    s = PspPsarFind(name);
    return (s != NULL) ? s->size : 0;
}

uint32_t PspPsar_ReadAt(PspPsarChannel ch, const char* name, uint32_t offset, void* dst, uint32_t size) {
    const PspPsarSlot* s;
    uint32_t avail;
    int got;

    if (!sAvailable || name == NULL || dst == NULL || size == 0 ||
        (unsigned int)ch >= (unsigned int)PSP_PSAR_CH_COUNT) {
        return 0;
    }
    if (sResumePending) {
        PspPsarHandleResume();
    }
    if (sFd[ch] < 0) {
        return 0;
    }

    s = PspPsarFind(name);
    if (s == NULL) {
        ++gPspPsarMisses;
        return 0;
    }
    if (offset >= s->size) {
        return 0;
    }

    /* Nie ueber das Ende des Eintrags hinaus. Der Aufrufer darf mehr
     * anfordern -- die Audio-Sample-Fenster tun das am Ende jeder Sample-Bank
     * regelmaessig -- und bekommt dann weniger zurueck. Ohne diese Grenze
     * wuerde in den Puffer hinein gelesen, was zufaellig als naechstes im
     * Archiv liegt: der ANFANG EINES ANDEREN ASSETS. Das ist genau der
     * Fehler, den die losen Dateien nicht haben konnten, weil dort hinter dem
     * Dateiende nichts kommt. */
    avail = s->size - offset;
    if (size > avail) {
        size = avail;
    }

    sceIoLseek(sFd[ch], (SceOff)(gPspPsarBase + s->offset + offset), PSP_SEEK_SET);
    got = sceIoRead(sFd[ch], dst, (SceSize)size);
    if (got < 0) {
        gPspPsarLastErr = got;
        return 0;
    }
    ++gPspPsarReads;
    if ((uint32_t)got != size) {
        ++gPspPsarShortReads;
    }
    return (uint32_t)got;
}
