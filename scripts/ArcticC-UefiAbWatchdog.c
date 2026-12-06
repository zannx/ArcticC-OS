/* EFI chainloader for boot under an i6300esb or Haswell-LP hardware watchdog. */
#include <stddef.h>
#include <stdint.h>

#ifdef ARCTICC_INSTALLED_AB
#include "ArcticC-UefiAbTco.h"
#endif

#if defined(_WIN32)
#define EFIAPI
#else
#define EFIAPI __attribute__((ms_abi))
#endif

typedef uint64_t EfiStatus;
typedef uint64_t EfiSize;
typedef uint16_t Char16;
typedef void *EfiHandle;

typedef struct {
    uint32_t first;
    uint16_t second, third;
    uint8_t tail[8];
} EfiGuid;

typedef struct {
    uint64_t signature;
    uint32_t revision, size, crc, reserved;
} EfiTableHeader;

typedef struct {
    EfiTableHeader header;
    void *beforeFreePool[6];
    EfiStatus (EFIAPI *freePool)(void *);
    void *beforeHandleProtocol[9];
    EfiStatus (EFIAPI *handleProtocol)(EfiHandle, const EfiGuid *, void **);
    void *beforeLoadImage[5];
    EfiStatus (EFIAPI *loadImage)(uint8_t, EfiHandle, const void *, const void *, EfiSize, EfiHandle *);
    EfiStatus (EFIAPI *startImage)(EfiHandle, EfiSize *, Char16 **);
    void *exit;
    EfiStatus (EFIAPI *unloadImage)(EfiHandle);
    void *beforeStall[2];
    EfiStatus (EFIAPI *stall)(EfiSize);
    EfiStatus (EFIAPI *setWatchdogTimer)(uint64_t, uint64_t, EfiSize, const Char16 *);
    void *beforeLocateHandleBuffer[6];
    EfiStatus (EFIAPI *locateHandleBuffer)(uint32_t, const EfiGuid *, const void *, EfiSize *, EfiHandle **);
} EfiBootServices;

typedef struct {
    EfiTableHeader header;
    const Char16 *firmwareVendor;
    uint32_t firmwareRevision;
    void *consoleAndRuntimeServices[7];
    EfiBootServices *bootServices;
} EfiSystemTable;

typedef struct {
    uint32_t revision;
    EfiHandle parent;
    EfiSystemTable *system;
    EfiHandle device;
} EfiLoadedImage;

typedef struct EfiPciIo EfiPciIo;
typedef EfiStatus (EFIAPI *PciMemAccess)(EfiPciIo *, uint32_t, uint8_t, uint64_t, EfiSize, void *);
typedef EfiStatus (EFIAPI *PciConfigAccess)(EfiPciIo *, uint32_t, uint32_t, EfiSize, void *);

struct EfiPciIo {
    void *pollMem, *pollIo;
    PciMemAccess memRead, memWrite;
    void *ioRead, *ioWrite;
    PciConfigAccess pciRead, pciWrite;
    void *copyMem, *map, *unmap, *allocateBuffer, *freeBuffer, *flush, *getLocation;
    EfiStatus (EFIAPI *attributes)(EfiPciIo *, uint32_t, uint64_t, uint64_t *);
};

_Static_assert(offsetof(EfiSystemTable, bootServices) == 96, "EFI system table");
_Static_assert(offsetof(EfiBootServices, freePool) == 72, "EFI FreePool");
_Static_assert(offsetof(EfiBootServices, handleProtocol) == 152, "EFI HandleProtocol");
_Static_assert(offsetof(EfiBootServices, loadImage) == 200, "EFI LoadImage");
_Static_assert(offsetof(EfiBootServices, stall) == 248, "EFI Stall");
_Static_assert(offsetof(EfiBootServices, setWatchdogTimer) == 256, "EFI SetWatchdogTimer");
_Static_assert(offsetof(EfiBootServices, locateHandleBuffer) == 312, "EFI LocateHandleBuffer");
_Static_assert(offsetof(EfiLoadedImage, device) == 24, "EFI loaded image");
_Static_assert(offsetof(EfiPciIo, pciRead) == 48, "EFI PCI I/O config access");
_Static_assert(offsetof(EfiPciIo, attributes) == 120, "EFI PCI I/O attributes");

static const EfiGuid loadedGuid = {0x5b1b31a1, 0x9562, 0x11d2, {0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
static const EfiGuid pathGuid = {0x09576e91, 0x6d3f, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
static const EfiGuid pciGuid = {0x4cf5b200, 0x68b8, 0x4ca5, {0x9e, 0xec, 0xb2, 0x3e, 0x3f, 0x50, 0x02, 0x9a}};

/* Preserve a base relocation in the freestanding PE image. */
static const EfiGuid *volatile loadedProtocol = &loadedGuid;
#ifdef ARCTICC_AB_SLOT_A
static const Char16 loaderPath[] = u"\\EFI\\ACTIVE\\LIMINE.EFI";
#else
static const Char16 loaderPath[] = u"\\EFI\\TRIAL\\LIMINE.EFI";
#endif
static const uint8_t endNode[] = {0x7f, 0xff, 4, 0};
static const EfiStatus aborted = UINT64_C(0x8000000000000015);

enum {
    devicePathBytes = 1024,
    byProtocol = 2,
    pciUint8 = 0,
    pciUint16 = 1,
    pciUint32 = 2,
    pciAttributeGet = 0,
    pciAttributeEnable = 2,
    pciAttributeDisable = 3,
    pciMemory = 0x200,
    watchdogPciId = 0x25ab8086,
    watchdogConfig = 0x60,
    watchdogControl = 0x68,
    watchdogTimer1 = 0x00,
    watchdogTimer2 = 0x04,
    watchdogReload = 0x0c,
    watchdogInterruptDisabled = 3,
    watchdogLocked = 1,
    watchdogEnabled = 2,
    watchdogPreviousReset = 1 << 9,
    watchdogOldResetFlag = 1 << 12,
    watchdogPing = 1 << 8,
    /* Two stages of 9,600 ticks at 983,040 ns each give about 19 seconds. */
    watchdogStageTicks = 9600
};

typedef struct {
    EfiPciIo *pci;
    uint16_t previousConfig;
    int restoreMemory;
} Watchdog;

static uint8_t in8(uint16_t port)
{
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void out8(uint16_t port, uint8_t value)
{
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static int qemuMachine(void)
{
    uint32_t eax = 1, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx));
    if (!(ecx & UINT32_C(0x80000000)))
        return 0;
    __asm__ volatile("outw %0, %1" : : "a"((uint16_t)0), "Nd"((uint16_t)0x510));
    return in8(0x511) == 'Q' && in8(0x511) == 'E' && in8(0x511) == 'M' && in8(0x511) == 'U';
}

static void serialLine(const char *text)
{
    for (; *text; ++text) {
        unsigned attempts = 100000;
        while (!(in8(0x3fd) & 0x20) && --attempts)
            ;
        if (!attempts)
            return;
        out8(0x3f8, (uint8_t)*text);
    }
}

/* Use only the volume of this EFI app. Reject external and non-SATA boot paths. */
static size_t sataPathLength(const uint8_t *path)
{
    size_t offset = 0, sataEnd = 0;
    int pci = 0;
    while (offset + 4 <= devicePathBytes) {
        const uint8_t *node = path + offset;
        size_t length = node[2] | ((size_t)node[3] << 8);
        if (length < 4 || length > devicePathBytes - offset)
            return 0;
        if (node[0] == 1 && node[1] == 1 && length == 6)
            pci = 1;
        if (node[0] == 3) {
            if (node[1] != 18 || length != 10 || !pci || sataEnd)
                return 0;
            sataEnd = offset + length;
        }
        if (node[0] == 4) {
            if (node[1] != 1 || length != 42 || offset != sataEnd || !sataEnd ||
                offset + length + sizeof endNode > devicePathBytes)
                return 0;
            for (size_t index = 0; index < sizeof endNode; ++index)
                if (node[length + index] != endNode[index])
                    return 0;
            return offset + length;
        }
        if (node[0] == 0x7f)
            return 0;
        offset += length;
    }
    return 0;
}

static EfiStatus loadKernelLoader(EfiBootServices *services, EfiHandle image, EfiHandle *child)
{
    void *protocol = NULL;
    if (services->handleProtocol(image, loadedProtocol, &protocol) || !protocol)
        return aborted;
    const EfiLoadedImage *loaded = protocol;
    if (!loaded->device || services->handleProtocol(loaded->device, &pathGuid, &protocol) || !protocol)
        return aborted;

    const uint8_t *volume = protocol;
    size_t prefixLength = sataPathLength(volume);
    if (!prefixLength)
        return aborted;
    uint8_t fullPath[devicePathBytes + 4 + sizeof loaderPath];
    for (size_t index = 0; index < prefixLength; ++index)
        fullPath[index] = volume[index];
    uint8_t *node = fullPath + prefixLength;
    const size_t nodeLength = 4 + sizeof loaderPath;
    node[0] = 4;
    node[1] = 4;
    node[2] = (uint8_t)nodeLength;
    node[3] = (uint8_t)(nodeLength >> 8);
    for (size_t index = 0; index < sizeof loaderPath / sizeof loaderPath[0]; ++index) {
        node[4 + 2 * index] = (uint8_t)loaderPath[index];
        node[5 + 2 * index] = (uint8_t)(loaderPath[index] >> 8);
    }
    for (size_t index = 0; index < sizeof endNode; ++index)
        node[nodeLength + index] = endNode[index];
    return services->loadImage(0, image, fullPath, NULL, 0, child);
}

static EfiPciIo *findWatchdog(EfiBootServices *services)
{
    EfiHandle *handles = NULL;
    EfiSize count = 0;
    if (services->locateHandleBuffer(byProtocol, &pciGuid, NULL, &count, &handles) || !handles)
        return NULL;

    unsigned matches = 0;
    EfiPciIo *watchdog = NULL;
    for (EfiSize index = 0; index < count; ++index) {
        void *protocol = NULL;
        if (services->handleProtocol(handles[index], &pciGuid, &protocol) || !protocol)
            continue;
        EfiPciIo *pci = protocol;
        uint32_t id;
        if (!pci->pciRead(pci, pciUint32, 0, 1, &id) && id == watchdogPciId) {
            watchdog = pci;
            ++matches;
        }
    }
    services->freePool(handles);
    return matches == 1 ? watchdog : NULL;
}

static int unlockWatchdog(EfiPciIo *pci)
{
    uint16_t first = 0x80, second = 0x86;
    return !pci->memWrite(pci, pciUint16, 0, watchdogReload, 1, &first) &&
           !pci->memWrite(pci, pciUint16, 0, watchdogReload, 1, &second);
}

static int disarmWatchdog(const Watchdog *watchdog)
{
    EfiPciIo *pci = watchdog->pci;
    uint8_t disable = 0, control;
    if (pci->pciWrite(pci, pciUint8, watchdogControl, 1, &disable) ||
        pci->pciRead(pci, pciUint8, watchdogControl, 1, &control) || (control & watchdogEnabled))
        return 0;

    uint16_t restore = watchdog->previousConfig;
    EfiStatus configStatus = pci->pciWrite(pci, pciUint16, watchdogConfig, 1, &restore);
    EfiStatus memoryStatus = watchdog->restoreMemory ?
        pci->attributes(pci, pciAttributeDisable, pciMemory, NULL) : 0;
    return !configStatus && !memoryStatus;
}

static int armWatchdog(Watchdog *watchdog)
{
    EfiPciIo *pci = watchdog->pci;
    uint8_t control;
    uint64_t attributes;
    if (pci->pciRead(pci, pciUint8, watchdogControl, 1, &control) ||
        (control & (watchdogLocked | watchdogEnabled)) ||
        pci->pciRead(pci, pciUint16, watchdogConfig, 1, &watchdog->previousConfig) ||
        pci->attributes(pci, pciAttributeGet, 0, &attributes))
        return 0;

    if (!(attributes & pciMemory)) {
        if (pci->attributes(pci, pciAttributeEnable, pciMemory, NULL))
            return 0;
        watchdog->restoreMemory = 1;
    }

    uint16_t config = watchdogInterruptDisabled, actualConfig, reloadState;
    uint16_t reload = watchdogPing | watchdogPreviousReset;
    uint32_t ticks = watchdogStageTicks;
    uint8_t enable = watchdogEnabled;
    if (pci->pciWrite(pci, pciUint16, watchdogConfig, 1, &config) ||
        pci->pciRead(pci, pciUint16, watchdogConfig, 1, &actualConfig) || actualConfig != config ||
        pci->memRead(pci, pciUint16, 0, watchdogReload, 1, &reloadState) ||
        (reloadState & ~(watchdogPreviousReset | watchdogOldResetFlag)) ||
        !unlockWatchdog(pci) || pci->memWrite(pci, pciUint32, 0, watchdogTimer1, 1, &ticks) ||
        !unlockWatchdog(pci) || pci->memWrite(pci, pciUint32, 0, watchdogTimer2, 1, &ticks) ||
        !unlockWatchdog(pci) || pci->memWrite(pci, pciUint16, 0, watchdogReload, 1, &reload) ||
        pci->pciWrite(pci, pciUint8, watchdogControl, 1, &enable) ||
        pci->pciRead(pci, pciUint8, watchdogControl, 1, &control) || control != enable) {
        disarmWatchdog(watchdog);
        return 0;
    }
    return 1;
}

#ifdef ARCTICC_INSTALLED_AB
static EfiStatus startWithoutWatchdog(EfiBootServices *services, EfiHandle child)
{
#ifdef ARCTICC_AB_SLOT_A
    serialLine("ARCTICC AB STARTING STABLE WITHOUT HARDWARE WATCHDOG\r\n");
    EfiStatus status = services->startImage(child, NULL, NULL);
    return status ? status : aborted;
#else
    services->unloadImage(child);
    return aborted;
#endif
}

static EfiStatus startWithTco(EfiBootServices *services, EfiHandle child)
{
    ArcticcTco tco;
    ArcticcTcoSaved saved;
    if (!arcticc_tco_detect(&tco)) {
        serialLine("ARCTICC AB HARDWARE WATCHDOG NOT FOUND\r\n");
        return startWithoutWatchdog(services, child);
    }

    int arm = services->setWatchdogTimer(0, 0, 0, NULL) ? 0 : arcticc_tco_arm(&tco, &saved);
    if (arm > 0) {
        unsigned initial = arcticc_tco_remaining(&tco);
        if (services->stall(1250000) || !arcticc_tco_running(&tco) ||
            arcticc_tco_remaining(&tco) >= initial) {
            arm = arcticc_tco_restore(&tco, &saved) ? 0 : -1;
        }
    }
    if (arm <= 0) {
        serialLine("ARCTICC AB HARDWARE WATCHDOG ARM ERROR\r\n");
        if (!arm)
            return startWithoutWatchdog(services, child);
        services->unloadImage(child);
        return aborted;
    }

    arcticc_tco_ping(&tco);
    serialLine("ARCTICC AB HARDWARE WATCHDOG ARMED\r\n");
    EfiStatus status = services->startImage(child, NULL, NULL);
    if (!arcticc_tco_restore(&tco, &saved))
        serialLine("ARCTICC AB HARDWARE WATCHDOG DISARM ERROR\r\n");
    return status ? status : aborted;
}
#endif

EfiStatus EFIAPI efiMain(EfiHandle image, EfiSystemTable *system)
{
    int qemu = qemuMachine();
#ifndef ARCTICC_INSTALLED_AB
    if (!qemu)
        return aborted;
#endif

    EfiBootServices *services = system->bootServices;
    EfiHandle child = NULL;
    EfiStatus status = loadKernelLoader(services, image, &child);
    if (status || !child) {
        serialLine("ARCTICC AB KERNEL EFI LOAD ERROR\r\n");
        return status ? status : aborted;
    }

#ifdef ARCTICC_INSTALLED_AB
    if (!qemu)
        return startWithTco(services, child);
#endif

    Watchdog watchdog = {findWatchdog(services), 0, 0};
    if (!watchdog.pci) {
        serialLine("ARCTICC AB HARDWARE WATCHDOG NOT FOUND\r\n");
#ifdef ARCTICC_INSTALLED_AB
        return startWithoutWatchdog(services, child);
#else
        services->unloadImage(child);
        return aborted;
#endif
    }

    if (services->setWatchdogTimer(0, 0, 0, NULL) || !armWatchdog(&watchdog)) {
        serialLine("ARCTICC AB HARDWARE WATCHDOG ARM ERROR\r\n");
        services->unloadImage(child);
        return aborted;
    }

    serialLine("ARCTICC AB HARDWARE WATCHDOG ARMED\r\n");
    status = services->startImage(child, NULL, NULL);
    if (!disarmWatchdog(&watchdog))
        serialLine("ARCTICC AB HARDWARE WATCHDOG DISARM ERROR\r\n");
    return status ? status : aborted;
}
