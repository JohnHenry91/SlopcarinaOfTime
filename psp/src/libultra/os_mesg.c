/* Message queues backed by real PSP semaphores, so OS_MESG_BLOCK actually
 * blocks the calling thread instead of returning -1.
 *
 * The previous version of this file (ported from Shipwright's
 * libultraship/os_mesg.cpp) treated every queue as non-blocking, which
 * relied on nothing ever really needing to block — true for Pad polling,
 * false for src/boot/z_std_dma.c's DmaMgr: DmaMgr_RequestSync sends a
 * request then blocks on osRecvMesg waiting for the DMA thread's reply. Now
 * that os_thread.c uses real PSP threads (see that file's header comment),
 * this needs to be real blocking too, or the DMA thread and its caller can
 * never actually hand off to each other.
 *
 * Classic bounded-buffer producer/consumer, one triplet of PSP kernel
 * objects per OSMesgQueue:
 *   - semFree: counts empty slots (senders wait on this when full)
 *   - semFull: counts filled slots (receivers wait on this when empty)
 *   - mutex:   protects the ring buffer indices during the actual copy
 *
 * libultra has no osDestroyMesgQueue — queues just stop being used once
 * their backing memory (often a stack local, re-created on every call, e.g.
 * every DmaMgr_RequestSync) goes out of scope. Since PSP semaphores are
 * kernel objects that must be explicitly deleted or they leak, this table
 * treats a second osCreateMesgQueue on the same address as "this queue was
 * torn down and rebuilt", which is exactly what it means in practice: the
 * same stack slot getting reinitialized call after call.
 */

#include <pspthreadman.h>
#include <stddef.h>

#include "ultra64.h"

/* ---------------------------------------------------------------------------
 * Main-thread deadlock guard.
 *
 * This port's single most common failure mode is a silent stall: the game stops
 * responding with no crash, no assert and no CPU load, because the main thread
 * is parked in a blocking queue operation whose counterpart no longer exists.
 * That happens because the N64 thread topology was collapsed into one loop, so
 * several libultra send/receive pairs lost one half (GameState_Init/Destroy's
 * gfxCtx->queue token is one example that cost two debugging rounds).
 *
 * reference/libultraship/src/libultraship/libultra/os_mesg.cpp solves this by
 * making the queues NEVER block -- it ignores the OS_MESG_BLOCK flag entirely
 * and returns -1 when a queue is full or empty. That is safe there because
 * that port has no libultra worker threads at all.
 *
 * We cannot copy it wholesale: padmgr.c and z_std_dma.c really do create PSP
 * threads here (they are the two `oot_thread` entries visible in PPSSPP's
 * thread list), and their entry functions are `for(;;) osRecvMesg(..., BLOCK)`
 * loops. Making those non-blocking would turn them into busy-wait spins.
 *
 * So the guard is applied where the problem actually is: only the MAIN thread
 * gets a bounded wait. Worker threads keep waiting forever, which is precisely
 * what they are for. On timeout the call returns -1 like libultraship's would,
 * leaving the caller's own error handling to deal with it -- a bounded glitch
 * instead of a dead console, the same philosophy as the os_cache argument
 * clamping and the display-list depth cap.
 * ------------------------------------------------------------------------- */
#define PSP_MESG_MAIN_TIMEOUT_US 2000000 /* generous: no legitimate wait is this long */

static SceUID sPspMainThreadId = -1;

/* Counts waits that timed out rather than being satisfied. Non-zero means a
 * real send/receive imbalance was hit and survived -- pair it with
 * gPspMesgBlockedSendRa/RecvRa to find the call site. */
unsigned int gPspMesgSendTimeouts;
unsigned int gPspMesgRecvTimeouts;

void PspOsMesgSetMainThread(void) {
    sPspMainThreadId = sceKernelGetThreadId();
}

/* Wait on `sema`, bounded if we are the main thread. Returns 0 on success. */
/* Diagnostics for a wait that came back without the message. The return code
 * was discarded, which hid the difference between the two things that look
 * identical from every counter: a real timeout (main thread, 2 s) and a
 * kernel error returned instantly (deleted or unknown semaphore). Measured at
 * over a MILLION per second during a freeze, so it was never a timeout. */
int gPspMesgWaitLastErr;
SceUID gPspMesgWaitLastSema;
unsigned int gPspMesgWaitErrCount;
unsigned int gPspMesgWaitYields;

static int PspMesgWait(SceUID sema) {
    int ret;

    if (sema < 0) {
        gPspMesgWaitLastErr = 0;
        gPspMesgWaitLastSema = sema;
        ++gPspMesgWaitErrCount;
        goto failed;
    }

    if (sPspMainThreadId >= 0 && sceKernelGetThreadId() == sPspMainThreadId) {
        SceUInt timeout = PSP_MESG_MAIN_TIMEOUT_US;

        ret = sceKernelWaitSema(sema, 1, &timeout);
    } else {
        ret = sceKernelWaitSema(sema, 1, NULL);
    }
    if (ret >= 0) {
        return 0;
    }
    gPspMesgWaitLastErr = ret;
    gPspMesgWaitLastSema = sema;
    ++gPspMesgWaitErrCount;

failed:
    /* Do not hand a failure straight back to a `for(;;) osRecvMesg(BLOCK)`
     * worker. DmaMgr and PadMgr are exactly that shape and they run ABOVE the
     * render loop (see PspPriorityFromOSPri), so an instantly-failing wait
     * turns into a busy spin that starves every lower-priority thread --
     * measured: the renderer and the audio thread both stop dead while this
     * one burns the CPU. Yielding costs a failing worker nothing and keeps a
     * broken queue a slowdown instead of a frozen console. */
    ++gPspMesgWaitYields;
    sceKernelDelayThread(1000);
    return -1;
}

/* Queue-table health.
 *
 * osCreateMesgQueue has no libultra counterpart for destruction, so this shim
 * tracks queues in a fixed table and evicts round-robin when it fills. That is
 * only safe if evicted queues are genuinely dead. DmaMgr_RequestSync creates a
 * queue on the CALLER'S STACK on every single call, so the table churns
 * through a new address per call and eviction becomes routine rather than
 * exceptional -- and once a still-live queue is evicted, FindEntry returns
 * NULL for it and every send/receive on it fails with -1 forever.
 *
 * evictions climbing, and noEntry non-zero, is that failure. */
unsigned int gPspMesgEvictions;
unsigned int gPspMesgNoEntrySend;
unsigned int gPspMesgNoEntryRecv;
unsigned int gPspMesgLiveQueues;

/* 64 was not enough. Entries are never released -- libultra has no
 * osDestroyMesgQueue, so a slot is only reclaimed when the SAME address is
 * re-created -- and a session easily sees more than 64 distinct queue
 * addresses (every DmaMgr_RequestSync builds one on the caller's stack, every
 * scene load brings its own). 256 entries cost 5 KB and make eviction rare;
 * the policy below makes it survivable when it does happen. */
#define MAX_TRACKED_QUEUES 256

typedef struct {
    OSMesgQueue* mq; /* NULL = free slot */
    SceUID semFree;
    SceUID semFull;
    SceUID mutex;
    unsigned int lastUse; /* for the LRU eviction below; 0 = never used */
} MesgQueueMapEntry;

static MesgQueueMapEntry sQueueMap[MAX_TRACKED_QUEUES];

typedef struct {
    OSMesgQueue* queue;
    OSMesg msg;
} __OSEventState;

static __OSEventState sEventStateTab[OS_NUM_EVENTS];

static void DeleteEntrySemas(MesgQueueMapEntry* e) {
    if (e->semFree >= 0) {
        sceKernelDeleteSema(e->semFree);
    }
    if (e->semFull >= 0) {
        sceKernelDeleteSema(e->semFull);
    }
    if (e->mutex >= 0) {
        sceKernelDeleteSema(e->mutex);
    }
    /* Blank the ids. Without this a deleted entry keeps POSITIVE handles that
     * the kernel no longer knows, and nothing downstream can tell it apart
     * from a healthy one: sceKernelWaitSema just fails instantly, forever. */
    e->semFree = -1;
    e->semFull = -1;
    e->mutex = -1;
}

/* Ticks on every successful lookup, so `lastUse` orders the table by how
 * recently each queue was actually touched. */
static unsigned int sUseTick;

static MesgQueueMapEntry* FindEntry(OSMesgQueue* mq) {
    for (int i = 0; i < MAX_TRACKED_QUEUES; i++) {
        if (sQueueMap[i].mq == mq) {
            sQueueMap[i].lastUse = ++sUseTick;
            return &sQueueMap[i];
        }
    }
    return NULL;
}

static MesgQueueMapEntry* AllocEntry(OSMesgQueue* mq) {
    MesgQueueMapEntry* e = FindEntry(mq);
    if (e != NULL) {
        DeleteEntrySemas(e);
        return e;
    }

    for (int i = 0; i < MAX_TRACKED_QUEUES; i++) {
        if (sQueueMap[i].mq == NULL) {
            return &sQueueMap[i];
        }
    }

    /* Table exhausted: evict the LEAST RECENTLY USED entry.
     *
     * This used to evict round-robin from index 0, which is the worst possible
     * choice: index 0 and 1 are the queues created earliest in the boot, and
     * those are precisely the permanent ones -- DmaMgr's among them. Measured
     * freeze: after two evictions DmaMgr's queue was gone from the table, so
     * osRecvMesg(OS_MESG_BLOCK) returned -1 instantly instead of parking, and
     * DmaMgr_ThreadEntry's `for(;;)` loop span at NINE MILLION calls per
     * second. It runs at PSP priority 25, above the renderer (32) and the
     * audio thread (29), so both simply stopped: a frozen console with no
     * crash. gPspMesgNoEntryRecv was the counter that showed it.
     *
     * LRU cannot pick a queue like that: DmaMgr's is touched several times a
     * second, so it is never the oldest. What gets evicted is what genuinely
     * fell out of use -- a dead stack-local queue -- which is exactly the
     * intent. */
    {
        unsigned int oldest = 0xFFFFFFFFu;
        int victim = 0;

        for (int i = 0; i < MAX_TRACKED_QUEUES; i++) {
            if (sQueueMap[i].lastUse <= oldest) {
                oldest = sQueueMap[i].lastUse;
                victim = i;
            }
        }
#if TARGET_PSP
        {
            extern void PspDebugLogQueueEvict(void* evictedMq, void* newMq);
            PspDebugLogQueueEvict((void*)sQueueMap[victim].mq, (void*)mq);
        }
#endif
        ++gPspMesgEvictions;
        e = &sQueueMap[victim];
    }
    DeleteEntrySemas(e);
    return e;
}

void osCreateMesgQueue(OSMesgQueue* mq, OSMesg* msgBuf, s32 count) {
    MesgQueueMapEntry* e = AllocEntry(mq);

    e->mq = mq;
    /* A slot taken over from an evicted queue still carries that queue's old
     * (lowest) lastUse. Without this the brand-new entry is immediately the
     * LRU victim again, and the table would thrash on the newest queue rather
     * than the coldest one. */
    e->lastUse = ++sUseTick;
    e->semFree = sceKernelCreateSema("mqFree", 0, count, count, NULL);
    e->semFull = sceKernelCreateSema("mqFull", 0, 0, count, NULL);
    e->mutex = sceKernelCreateSema("mqMutex", 0, 1, 1, NULL);

    mq->validCount = 0;
    mq->first = 0;
    mq->msgCount = count;
    mq->msg = msgBuf;
}

/* Who is parked in a blocking queue operation right now.
 *
 * This port's characteristic failure is not a crash but a silent stall: the
 * game stops responding with no fault, no assert and no CPU load, because a
 * blocking osSendMesg/osRecvMesg is waiting on a queue whose counterpart no
 * longer exists on this platform (the N64 thread topology was collapsed into a
 * single loop, so several send/receive pairs lost one half). Resolving the PC
 * only ever says "osSendMesg" -- useless, since every queue in the game funnels
 * through here. What is actually needed is the CALLER and the QUEUE.
 *
 * So record both immediately before parking, and clear on wake. Non-zero
 * gPspMesgBlockedSendRa while the game is stalled names the exact call site;
 * feed it to the psp-nm nearest-preceding-symbol lookup. Costs two stores on
 * the blocking path only. */
unsigned int gPspMesgBlockedSendRa;
unsigned int gPspMesgBlockedSendQueue;
unsigned int gPspMesgBlockedRecvRa;
unsigned int gPspMesgBlockedRecvQueue;
unsigned int gPspMesgSendWaits;
unsigned int gPspMesgRecvWaits;


s32 osSendMesg(OSMesgQueue* mq, OSMesg msg, s32 flag) {
    MesgQueueMapEntry* e = FindEntry(mq);
    s32 index;

    if (e == NULL) {
        ++gPspMesgNoEntrySend; /* queue unknown or evicted while still in use */
        if (flag == OS_MESG_BLOCK) {
            ++gPspMesgWaitYields;
            sceKernelDelayThread(1000);
        }
        return -1;
    }

    if (flag == OS_MESG_BLOCK) {
        /* Only record when the queue is actually full, i.e. when this call is
         * about to park. A poll that succeeds is the normal case and must stay
         * free of bookkeeping. */
        if (sceKernelPollSema(e->semFree, 1) != 0) {
            int waited;

            ++gPspMesgSendWaits;
            gPspMesgBlockedSendRa = (unsigned int)(uintptr_t)__builtin_return_address(0);
            gPspMesgBlockedSendQueue = (unsigned int)(uintptr_t)mq;
            waited = PspMesgWait(e->semFree);
            if (waited != 0) {
                /* Main-thread timeout: the queue is full and nothing is
                 * draining it. Leave the diagnostics set so the stalled call
                 * site stays identifiable, and fail like libultraship does. */
                ++gPspMesgSendTimeouts;
                return -1;
            }
            gPspMesgBlockedSendRa = 0;
            gPspMesgBlockedSendQueue = 0;
        }
    } else {
        if (sceKernelPollSema(e->semFree, 1) != 0) {
            return -1;
        }
    }

    sceKernelWaitSema(e->mutex, 1, NULL);
    index = (mq->first + mq->validCount) % mq->msgCount;
    mq->msg[index] = msg;
    mq->validCount++;
    sceKernelSignalSema(e->mutex, 1);

    sceKernelSignalSema(e->semFull, 1);
    return 0;
}

s32 osJamMesg(OSMesgQueue* mq, OSMesg msg, s32 flag) {
    MesgQueueMapEntry* e = FindEntry(mq);

    if (e == NULL) {
        return -1;
    }

    if (flag == OS_MESG_BLOCK) {
        sceKernelWaitSema(e->semFree, 1, NULL);
    } else {
        if (sceKernelPollSema(e->semFree, 1) != 0) {
            return -1;
        }
    }

    sceKernelWaitSema(e->mutex, 1, NULL);
    mq->first = (mq->first + mq->msgCount - 1) % mq->msgCount;
    mq->msg[mq->first] = msg;
    mq->validCount++;
    sceKernelSignalSema(e->mutex, 1);

    sceKernelSignalSema(e->semFull, 1);
    return 0;
}

s32 osRecvMesg(OSMesgQueue* mq, OSMesg* msg, s32 flag) {
    MesgQueueMapEntry* e = FindEntry(mq);

    if (e == NULL) {
        ++gPspMesgNoEntryRecv; /* queue unknown or evicted while still in use */
        if (flag == OS_MESG_BLOCK) {
            /* Same reason as the yield in PspMesgWait: a worker whose queue
             * vanished would otherwise spin here at millions of calls per
             * second and starve every thread below it. */
            ++gPspMesgWaitYields;
            sceKernelDelayThread(1000);
        }
        return -1;
    }

    if (flag == OS_MESG_BLOCK) {
        /* See the note above osSendMesg: record caller and queue only when
         * this call is actually about to park. */
        if (sceKernelPollSema(e->semFull, 1) != 0) {
            int waited;

            ++gPspMesgRecvWaits;
            gPspMesgBlockedRecvRa = (unsigned int)(uintptr_t)__builtin_return_address(0);
            gPspMesgBlockedRecvQueue = (unsigned int)(uintptr_t)mq;
            waited = PspMesgWait(e->semFull);
            if (waited != 0) {
                /* Main-thread timeout: nothing is going to post to this queue.
                 * Diagnostics stay set on purpose, see the send side. */
                ++gPspMesgRecvTimeouts;
                return -1;
            }
            gPspMesgBlockedRecvRa = 0;
            gPspMesgBlockedRecvQueue = 0;
        }
    } else {
        if (sceKernelPollSema(e->semFull, 1) != 0) {
            return -1;
        }
    }

    sceKernelWaitSema(e->mutex, 1, NULL);
    if (msg != NULL) {
        *msg = mq->msg[mq->first];
    }
    mq->first = (mq->first + 1) % mq->msgCount;
    mq->validCount--;
    sceKernelSignalSema(e->mutex, 1);

    sceKernelSignalSema(e->semFree, 1);
    return 0;
}

void osSetEventMesg(OSEvent event, OSMesgQueue* mq, OSMesg msg) {
    sEventStateTab[event].queue = mq;
    sEventStateTab[event].msg = msg;
}
