/* x86-64 UEFI installer. The default build only accepts marked QEMU disks. */
#include <stddef.h>
#include <stdint.h>

#if defined(ARCTICC_PROJECT_INSTALL) && !defined(ARCTICC_PHYSICAL_INSTALLER)
#error The project partition requires the interactive physical installer.
#endif
#if defined(ARCTICC_AB_TRIAL_INSTALL) && !defined(ARCTICC_AB_INSTALL)
#error The recovery trial requires the interactive installed A/B layout.
#endif

#if defined(_WIN32)
#define EFIAPI
#else
#define EFIAPI __attribute__((ms_abi))
#endif

typedef uint64_t EfiStatus;
typedef uint64_t EfiSize;
typedef void *EfiHandle;
typedef uint16_t Char16;

typedef struct {
    uint32_t first;
    uint16_t second, third;
    uint8_t tail[8];
} EfiGuid;

typedef struct {
    uint64_t signature;
    uint32_t revision, size, crc, reserved;
} EfiTableHeader;

typedef struct EfiTextOutput EfiTextOutput;
struct EfiTextOutput {
    void *reset;
    EfiStatus (EFIAPI *outputString)(EfiTextOutput *, const Char16 *);
};

typedef struct {
    EfiTableHeader header;
    void *raiseTpl, *restoreTpl, *allocatePages, *freePages, *getMemoryMap;
    EfiStatus (EFIAPI *allocatePool)(uint32_t, EfiSize, void **);
    EfiStatus (EFIAPI *freePool)(void *);
    void *createEvent, *setTimer;
    EfiStatus (EFIAPI *waitForEvent)(EfiSize, void **, EfiSize *);
    void *signalEvent, *closeEvent, *checkEvent;
    void *installProtocolInterface, *reinstallProtocolInterface, *uninstallProtocolInterface;
    EfiStatus (EFIAPI *handleProtocol)(EfiHandle, const EfiGuid *, void **);
    void *reserved, *registerProtocolNotify, *locateHandle, *locateDevicePath;
    void *installConfigurationTable, *loadImage, *startImage, *exit, *unloadImage;
    void *exitBootServices, *getNextMonotonicCount, *stall, *setWatchdogTimer;
    void *connectController, *disconnectController, *openProtocol, *closeProtocol;
    void *openProtocolInformation, *protocolsPerHandle;
    EfiStatus (EFIAPI *locateHandleBuffer)(uint32_t, const EfiGuid *, void *, EfiSize *, EfiHandle **);
    EfiStatus (EFIAPI *locateProtocol)(const EfiGuid *, void *, void **);
} EfiBootServices;

typedef struct {
    EfiTableHeader header;
    const Char16 *firmwareVendor;
    uint32_t firmwareRevision;
    EfiHandle consoleInHandle;
    void *consoleIn;
    EfiHandle consoleOutHandle;
    EfiTextOutput *consoleOut;
    EfiHandle stderrHandle;
    EfiTextOutput *stderr;
    void *runtimeServices;
    EfiBootServices *bootServices;
} EfiSystemTable;

typedef struct {
    uint32_t revision;
    EfiHandle parent;
    EfiSystemTable *systemTable;
    EfiHandle device;
} EfiLoadedImage;

typedef struct EfiFile EfiFile;
struct EfiFile {
    uint64_t revision;
    EfiStatus (EFIAPI *open)(EfiFile *, EfiFile **, const Char16 *, uint64_t, uint64_t);
    EfiStatus (EFIAPI *close)(EfiFile *);
    void *deleteFile;
    EfiStatus (EFIAPI *read)(EfiFile *, EfiSize *, void *);
    void *write;
    EfiStatus (EFIAPI *getPosition)(EfiFile *, uint64_t *);
    EfiStatus (EFIAPI *setPosition)(EfiFile *, uint64_t);
};

typedef struct EfiSimpleFileSystem EfiSimpleFileSystem;
struct EfiSimpleFileSystem {
    uint64_t revision;
    EfiStatus (EFIAPI *openVolume)(EfiSimpleFileSystem *, EfiFile **);
};

typedef struct {
    uint32_t mediaId;
    uint8_t removable, present, logicalPartition, readOnly, writeCaching;
    uint32_t blockSize, ioAlign;
    uint64_t lastBlock;
} EfiBlockMedia;

typedef struct EfiBlockIo EfiBlockIo;
struct EfiBlockIo {
    uint64_t revision;
    const EfiBlockMedia *media;
    void *reset;
    EfiStatus (EFIAPI *readBlocks)(EfiBlockIo *, uint32_t, uint64_t, EfiSize, void *);
    EfiStatus (EFIAPI *writeBlocks)(EfiBlockIo *, uint32_t, uint64_t, EfiSize, const void *);
    EfiStatus (EFIAPI *flushBlocks)(EfiBlockIo *);
};

typedef struct EfiDiskInfo EfiDiskInfo;
struct EfiDiskInfo {
    EfiGuid interface;
    void *inquiry;
    EfiStatus (EFIAPI *identify)(EfiDiskInfo *, void *, uint32_t *);
};

_Static_assert(offsetof(EfiSystemTable, bootServices) == 96, "system table layout");
_Static_assert(offsetof(EfiBootServices, waitForEvent) == 96, "boot services layout");
_Static_assert(offsetof(EfiBootServices, handleProtocol) == 152, "boot services layout");
_Static_assert(offsetof(EfiBootServices, locateHandleBuffer) == 312, "boot services layout");
_Static_assert(offsetof(EfiBootServices, locateProtocol) == 320, "boot services layout");
_Static_assert(offsetof(EfiLoadedImage, device) == 24, "loaded image layout");
_Static_assert(offsetof(EfiFile, setPosition) == 56, "file protocol layout");
_Static_assert(offsetof(EfiBlockMedia, lastBlock) == 24, "block media layout");
_Static_assert(offsetof(EfiBlockIo, flushBlocks) == 40, "block I/O layout");

static const EfiGuid blockIoGuid = {0x964e5b21, 0x6459, 0x11d2, {0x8e, 0x39, 0, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
static const EfiGuid pathGuid = {0x09576e91, 0x6d3f, 0x11d2, {0x8e, 0x39, 0, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
static const EfiGuid diskInfoGuid = {0xd432a67f, 0x14dc, 0x484b, {0xb3, 0xbb, 0x3f, 0x02, 0x91, 0x84, 0x93, 0x27}};
static const EfiGuid ahciInterface = {0x9e498932, 0x4abc, 0x45af, {0xa3, 0x4d, 0x02, 0x47, 0x78, 0x7b, 0xe7, 0xc6}};
static const EfiGuid loadedImageGuid = {0x5b1b31a1, 0x9562, 0x11d2, {0x8e, 0x3f, 0, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
static const EfiGuid fileSystemGuid = {0x964e5b22, 0x6459, 0x11d2, {0x8e, 0x39, 0, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
static const EfiGuid espType = {0xc12a7328, 0xf81f, 0x11d2, {0xba, 0x4b, 0, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b}};
/* Keep a base relocation in the PE image even with RIP-relative code. */
static const EfiGuid *volatile loadedImageProtocol = &loadedImageGuid;

enum {
    sectorBytes = 512,
    diskSectors = 131072,
    lastLba = diskSectors - 1,
    tableSectors = 32,
    primarySectors = 2 + tableSectors,
    backupSectors = 1 + tableSectors,
    backupLba = diskSectors - backupSectors,
    chunkBytes = 32 * 1024,
    maxAlignment = 4096,
    sataPath = 1,
    usbPath = 2,
    partitionPath = 4,
    pciPath = 8
};

#if defined(ARCTICC_AB_TRIAL_INSTALL)
#include "ArcticC-UefiAbTco.h"
static const Char16 installPath[] = u"\\ABINST.IMG";
static const Char16 trialPath[] = u"\\ABTRIAL.IMG";
#else
static const Char16 installPath[] = u"\\INSTALL.IMG";
#endif
#if !defined(ARCTICC_PHYSICAL_INSTALLER)
static const uint8_t scratchSector[sectorBytes] = "ARCTICC UEFI VIRTUAL INSTALL TARGET V1\n";
#endif
#if defined(ARCTICC_AB_INSTALL)
#if !defined(ARCTICC_PHYSICAL_INSTALLER) || !defined(ARCTICC_PROJECT_INSTALL)
#error The installed A/B layout requires the physical project installer.
#endif
#include "ArcticC-UefiInstalledAb.h"
static const uint8_t payloadMagic[32] = "ARCTICC UEFI AB INSTALL V1";
#else
static const uint8_t payloadMagic[32] = "ARCTICC UEFI VIRTUAL INSTALL V1";
#endif

typedef struct {
    EfiHandle handle;
    EfiBlockIo *io;
    uint32_t mediaId;
    uint64_t lastLba;
#if defined(ARCTICC_PHYSICAL_INSTALLER)
    uint32_t blockSize, firstSectorCrc, lastSectorCrc;
    char model[41], serial[21];
#if defined(ARCTICC_PROJECT_INSTALL)
    uint8_t ataSerial[20];
#endif
#endif
} Target;

typedef struct {
    uint8_t disk[16], partition[16];
#if defined(ARCTICC_PROJECT_INSTALL)
    uint8_t project[16];
#endif
#if defined(ARCTICC_AB_INSTALL)
    uint8_t health[16], release[16];
#endif
} InstallationGuids;

#if defined(ARCTICC_AB_TRIAL_INSTALL)
typedef struct {
    EfiFile *file;
    uint64_t paddedBytes;
    uint8_t descriptor[sectorBytes];
} TrialPackage;
#endif

#if defined(ARCTICC_PHYSICAL_INSTALLER)
enum {
    physicalEspFirstLba = 2048,
#if defined(ARCTICC_AB_INSTALL)
    physicalEspLastLba = ArcticcInstalledAbReleaseLba - 1,
#else
    physicalEspLastLba = backupLba - 1,
#endif
    physicalTargetLimit = 8
};

#if defined(ARCTICC_PROJECT_INSTALL)
enum {
    projectStartLba = 131072,
    projectSectorCount = 262144,
    projectLastLba = projectStartLba + projectSectorCount - 1,
    minimumTargetLastLba = 524288 - 1
};
static const EfiGuid projectPartitionType = {
    0xebd0a0a2, 0xb9e5, 0x4433, {0x87, 0xc0, 0x68, 0xb6, 0xb7, 0x26, 0x99, 0xc7}
};
static const Char16 projectPartitionName[] = u"ArcticC Project";
#endif

#if defined(ARCTICC_AB_INSTALL)
_Static_assert((unsigned)ArcticcInstalledAbHealthLba >= primarySectors &&
               ArcticcInstalledAbIdentityLba == ArcticcInstalledAbHealthLba + 1 &&
               (unsigned)ArcticcInstalledAbIdentityLba < physicalEspFirstLba &&
               (unsigned)physicalEspFirstLba == (unsigned)ArcticcInstalledAbEspStart,
               "A/B health partition must fit between GPT and ESP");
_Static_assert(ArcticcInstalledAbReleaseLba == physicalEspLastLba + 1 &&
               ArcticcInstalledAbReleaseLba + ArcticcInstalledAbReleaseMaxBytes / sectorBytes <=
                   ArcticcInstalledAbReleaseLast &&
               ArcticcInstalledAbReleaseLast + 1 == projectStartLba &&
               (unsigned)projectLastLba == (unsigned)ArcticcInstalledAbProjectLast &&
               minimumTargetLastLba + 1 == ArcticcInstalledAbMinDiskSectors,
               "A/B release partition must fit between ESP and project");
#endif

static int physicalSerial;
#if defined(ARCTICC_AB_TRIAL_INSTALL)
static int trialHardwareAvailable(void)
{
    ArcticcTco watchdog;
    return physicalSerial || arcticc_tco_detect(&watchdog);
}
#endif
#endif

#if !defined(ARCTICC_PROJECT_INSTALL)
enum { minimumTargetLastLba = lastLba };
#endif

typedef enum {
    protectiveMbr,
    primaryGpt,
    backupGpt
} GptRegion;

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

static void configureSerial(void)
{
    out8(0x3f9, 0);
    out8(0x3fb, 0x80);
    out8(0x3f8, 1);
    out8(0x3f9, 0);
    out8(0x3fb, 3);
}

static void report(EfiSystemTable *system, int serial, const char *text)
{
    Char16 wide[128];
    unsigned length = 0;
    while (text[length] && length < 127) {
        if (serial) {
            unsigned attempts = 100000;
            while (attempts && !(in8(0x3fd) & 0x20))
                --attempts;
            if (attempts)
                out8(0x3f8, (uint8_t)text[length]);
        }
        wide[length] = (uint8_t)text[length];
        ++length;
    }
    wide[length] = 0;
    if (system->consoleOut && system->consoleOut->outputString)
        system->consoleOut->outputString(system->consoleOut, wide);
}

#if !defined(ARCTICC_PHYSICAL_INSTALLER)
static void reportTarget(EfiSystemTable *system, uint64_t bytes)
{
    const char prefix[] = "ARCTICC UEFI INSTALL TARGET QEMU HARDDISK ARCTICC-UEFI-TEST ";
    char text[sizeof prefix + 24];
    char digits[20];
    unsigned digitCount = 0;
    unsigned length = 0;
    for (; prefix[length]; ++length)
        text[length] = prefix[length];
    do {
        digits[digitCount++] = (char)('0' + bytes % 10);
        bytes /= 10;
    } while (bytes);
    while (digitCount)
        text[length++] = digits[--digitCount];
    text[length++] = ' ';
    text[length++] = 'B';
    text[length++] = '\r';
    text[length++] = '\n';
    text[length] = 0;
    report(system, 1, text);
}
#endif

static int equalBytes(const void *left, const void *right, EfiSize count)
{
    const uint8_t *a = left, *b = right;
    for (EfiSize index = 0; index < count; ++index)
        if (a[index] != b[index])
            return 0;
    return 1;
}

static int zeroBytes(const uint8_t *data, EfiSize count)
{
    for (EfiSize index = 0; index < count; ++index)
        if (data[index])
            return 0;
    return 1;
}

static uint32_t little32(const uint8_t *data)
{
    return data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

static uint64_t little64(const uint8_t *data)
{
    return little32(data) | ((uint64_t)little32(data + 4) << 32);
}

static void storeLittle32(uint8_t *data, uint32_t value)
{
    for (unsigned index = 0; index < 4; ++index)
        data[index] = (uint8_t)(value >> (index * 8));
}

static void storeLittle64(uint8_t *data, uint64_t value)
{
    storeLittle32(data, (uint32_t)value);
    storeLittle32(data + 4, (uint32_t)(value >> 32));
}

#if defined(ARCTICC_PHYSICAL_INSTALLER)
typedef struct EfiRng EfiRng;
struct EfiRng {
    void *getInfo;
    EfiStatus (EFIAPI *getRng)(EfiRng *, const EfiGuid *, EfiSize, uint8_t *);
};

static int readCpuRandom(uint8_t *bytes, unsigned size)
{
    uint32_t eax = 1, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx));
    if (!(ecx & UINT32_C(0x40000000)))
        return 0;

    for (unsigned offset = 0; offset < size; offset += 8) {
        uint64_t value;
        uint8_t ready;
        unsigned retries = 10;
        do {
            __asm__ volatile("rdrand %0; setc %1" : "=&r"(value), "=qm"(ready) : : "cc");
        } while (!ready && --retries);
        if (!ready)
            return 0;
        storeLittle64(bytes + offset, value);
    }
    return 1;
}

static int distinctGuids(const InstallationGuids *guids)
{
    const uint8_t *identifiers[] = {guids->disk, guids->partition,
#if defined(ARCTICC_PROJECT_INSTALL)
        guids->project,
#endif
#if defined(ARCTICC_AB_INSTALL)
        guids->health, guids->release,
#endif
    };
    for (unsigned index = 0; index < sizeof identifiers / sizeof identifiers[0]; ++index) {
        if (zeroBytes(identifiers[index], 16))
            return 0;
        for (unsigned earlier = 0; earlier < index; ++earlier)
            if (equalBytes(identifiers[index], identifiers[earlier], 16))
                return 0;
    }
    return 1;
}

static void setVersion4(uint8_t *guid)
{
    /* GUID bytes in GPT use the EFI GUID layout. The version nibble is in byte 7. */
    guid[7] = (uint8_t)((guid[7] & 15u) | 0x40u);
    guid[8] = (uint8_t)((guid[8] & 63u) | 0x80u);
}

static int freshGuids(EfiBootServices *services, InstallationGuids *guids)
{
    const EfiGuid rngGuid = {0x3152bca5, 0xeade, 0x433d, {0x86, 0x2e, 0xc0, 0x1c, 0xdc, 0x29, 0x1f, 0x44}};
    void *protocol = 0;
    int ready = 0;
    if (services->locateProtocol && !services->locateProtocol(&rngGuid, 0, &protocol) && protocol) {
        EfiRng *rng = protocol;
        ready = rng->getRng && !rng->getRng(rng, 0, sizeof(*guids), (uint8_t *)guids);
    }
    if (!ready || !distinctGuids(guids)) {
        if (!readCpuRandom((uint8_t *)guids, sizeof(*guids)) || !distinctGuids(guids))
            return 0;
    }

    setVersion4(guids->disk);
    setVersion4(guids->partition);
#if defined(ARCTICC_PROJECT_INSTALL)
    setVersion4(guids->project);
#endif
#if defined(ARCTICC_AB_INSTALL)
    setVersion4(guids->health);
    setVersion4(guids->release);
#endif
    return distinctGuids(guids);
}
#endif

static uint32_t crc32Update(uint32_t crc, const uint8_t *data, EfiSize count)
{
    for (EfiSize index = 0; index < count; ++index) {
        crc ^= data[index];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? UINT32_C(0xedb88320) : 0);
    }
    return crc;
}

static unsigned pathFlags(const uint8_t *node)
{
    unsigned flags = 0;
    unsigned remaining = 4096;
    while (remaining >= 4) {
        unsigned type = node[0], subtype = node[1];
        unsigned length = node[2] | ((unsigned)node[3] << 8);
        if (length < 4 || length > remaining)
            return 0;
        if (type == 0x7f)
            return subtype == 0xff && length == 4 ? flags : 0;
        if (type == 1 && subtype == 1 && length == 6)
            flags |= pciPath;
        if (type == 3 && subtype == 18 && length == 10)
            flags |= sataPath;
        if (type == 3 && (subtype == 5 || subtype == 15 || subtype == 16))
            flags |= usbPath;
        if (type == 4 && subtype == 1)
            flags |= partitionPath;
        node += length;
        remaining -= length;
    }
    return 0;
}

#if defined(ARCTICC_PHYSICAL_INSTALLER)
static int ataText(const uint8_t *identify, unsigned start, unsigned size, char *text)
{
    unsigned length = 0;
    for (unsigned index = 0; index < size; ++index) {
        const uint8_t ch = identify[start + (index ^ 1u)];
        if (ch < 32 || ch > 126)
            return 0;
        if (ch != ' ' || length)
            text[length++] = (char)ch;
    }
    while (length && text[length - 1] == ' ')
        --length;
    text[length] = '\0';
    return length != 0;
}

static int sameText(const char *left, const char *right)
{
    while (*left && *left == *right) {
        ++left;
        ++right;
    }
    return *left == *right;
}
#else
static int identifyText(const uint8_t *identify, unsigned start, unsigned size, const char *expected)
{
    unsigned index = 0;
    while (index < size && expected[index]) {
        if (identify[start + (index ^ 1u)] != (uint8_t)expected[index])
            return 0;
        ++index;
    }
    if (index == size && expected[index])
        return 0;
    for (; index < size; ++index)
        if (identify[start + (index ^ 1u)] != ' ')
            return 0;
    return 1;
}
#endif

static int readAt(EfiFile *file, uint64_t offset, EfiSize size, uint8_t *buffer)
{
    EfiSize actual = size;
    return !file->setPosition(file, offset) && !file->read(file, &actual, buffer) && actual == size;
}

static uint32_t gptHeaderCrc(const uint8_t *header)
{
    static const uint8_t zeros[4] = {0};
    uint32_t crc = crc32Update(UINT32_MAX, header, 16);
    crc = crc32Update(crc, zeros, sizeof(zeros));
    return ~crc32Update(crc, header + 20, 72);
}

static int gptHeader(const uint8_t *header, const uint8_t *table, uint64_t at, uint64_t other, uint64_t entries)
{
    return equalBytes(header, "EFI PART", 8) && little32(header + 8) == 0x10000 &&
           little32(header + 12) == 92 && little32(header + 16) == gptHeaderCrc(header) &&
           !little32(header + 20) && little64(header + 24) == at && little64(header + 32) == other &&
           little64(header + 40) >= primarySectors && little64(header + 48) < backupLba &&
           little64(header + 40) <= little64(header + 48) && !zeroBytes(header + 56, 16) &&
           little64(header + 72) == entries && little32(header + 80) == 128 && little32(header + 84) == 128 &&
           little32(header + 88) == ~crc32Update(UINT32_MAX, table, tableSectors * sectorBytes);
}

static int validPayload(EfiFile *file, uint64_t *prefixBytes, uint8_t *primary, uint8_t *backup)
{
    uint64_t size;
    const EfiSize suffixBytes = backupSectors * sectorBytes;
    if (file->setPosition(file, UINT64_MAX) || file->getPosition(file, &size) ||
        size <= (primarySectors + backupSectors + 1) * sectorBytes ||
        size > diskSectors * sectorBytes || size % sectorBytes)
        return 0;
    const uint64_t payloadBytes = size - sectorBytes;
    if (!readAt(file, payloadBytes, sectorBytes, primary) ||
        !equalBytes(primary, payloadMagic, sizeof(payloadMagic)) ||
        little64(primary + 32) != payloadBytes || !zeroBytes(primary + 44, sectorBytes - 44))
        return 0;
    const uint32_t expectedCrc = little32(primary + 40);
    uint32_t crc = UINT32_MAX;
    for (uint64_t offset = 0; offset < payloadBytes;) {
        EfiSize count = payloadBytes - offset < chunkBytes ? payloadBytes - offset : chunkBytes;
        if (!readAt(file, offset, count, primary))
            return 0;
        crc = crc32Update(crc, primary, count);
        offset += count;
    }
    if (~crc != expectedCrc)
        return 0;
    *prefixBytes = payloadBytes - suffixBytes;
    if (!readAt(file, 0, primarySectors * sectorBytes, primary) ||
        !readAt(file, *prefixBytes, suffixBytes, backup))
        return 0;

    const uint8_t *mbrPartition = primary + 446;
    const uint8_t *header = primary + sectorBytes;
    const uint8_t *table = primary + 2 * sectorBytes;
    const uint8_t *backupHeader = backup + tableSectors * sectorBytes;
    if (primary[510] != 0x55 || primary[511] != 0xaa || mbrPartition[4] != 0xee ||
        little32(mbrPartition + 8) != 1 || little32(mbrPartition + 12) != lastLba ||
        !zeroBytes(mbrPartition + 16, 48) ||
        !gptHeader(header, table, 1, lastLba, 2) ||
        !gptHeader(backupHeader, backup, lastLba, 1, backupLba) ||
        !equalBytes(header + 40, backupHeader + 40, 32) ||
        !equalBytes(table, backup, tableSectors * sectorBytes))
        return 0;

    unsigned espCount = 0;
    for (unsigned index = 0; index < 128; ++index) {
        const uint8_t *entry = table + index * 128;
        if (zeroBytes(entry, 16))
            continue;
        uint64_t first = little64(entry + 32), last = little64(entry + 40);
        if (++espCount != 1 || !equalBytes(entry, &espType, 16) || zeroBytes(entry + 16, 16) ||
            first < little64(header + 40) || last > little64(header + 48) ||
            /* The unused tail of the FAT volume is omitted from the payload. */
            first > last || first >= *prefixBytes / sectorBytes)
            return 0;
#if defined(ARCTICC_PHYSICAL_INSTALLER)
        if (index != 0 || first != physicalEspFirstLba || last != physicalEspLastLba ||
            *prefixBytes / sectorBytes > last + 1)
            return 0;
#endif
    }
    return espCount == 1;
}

static int probeTarget(EfiBootServices *services, EfiHandle source, EfiHandle handle, Target *target, uint8_t *buffer)
{
    void *protocol = 0;
    if (handle == source || services->handleProtocol(handle, &pathGuid, &protocol) ||
        !protocol || pathFlags(protocol) != (pciPath | sataPath))
        return 0;
    if (services->handleProtocol(handle, &blockIoGuid, &protocol) || !protocol)
        return 0;
    EfiBlockIo *io = protocol;
    const EfiBlockMedia *media = io->media;
    if (!media || !io->readBlocks || !io->writeBlocks || !io->flushBlocks || !media->present ||
        media->logicalPartition || media->readOnly || media->removable || media->blockSize != sectorBytes ||
        media->lastBlock < minimumTargetLastLba || media->lastBlock >= UINT64_MAX / sectorBytes ||
        media->ioAlign > maxAlignment || (media->ioAlign && maxAlignment % media->ioAlign))
        return 0;
#if defined(ARCTICC_PROJECT_INSTALL)
    if (media->lastBlock >= UINT32_MAX)
        return 0;
#endif
    uint64_t targetLastLba = media->lastBlock;
    if (services->handleProtocol(handle, &diskInfoGuid, &protocol) || !protocol)
        return 0;
    EfiDiskInfo *info = protocol;
    uint32_t size = sectorBytes;
    if (!equalBytes(&info->interface, &ahciInterface, sizeof(ahciInterface)) ||
        !info->identify || info->identify(info, buffer, &size) || size != sectorBytes ||
        (buffer[1] & 0x80))
        return 0;
    uint32_t mediaId = media->mediaId;
#if defined(ARCTICC_PHYSICAL_INSTALLER)
    if (!ataText(buffer, 54, 40, target->model) || !ataText(buffer, 20, 20, target->serial))
        return 0;
#if defined(ARCTICC_AB_TRIAL_INSTALL)
    /* This diagnostic USB is for the verified target, even on a host with multiple SATA disks. */
    if (!sameText(target->model, "ST1000LM024 HN-M101MBB") ||
        (targetLastLba + 1) * sectorBytes != UINT64_C(1000204886016))
        return 0;
#endif
#if defined(ARCTICC_PROJECT_INSTALL)
    for (unsigned index = 0; index < sizeof target->ataSerial; ++index)
        target->ataSerial[index] = buffer[20 + (index ^ 1u)];
#endif
    if (io->readBlocks(io, mediaId, 0, sectorBytes, buffer))
        return 0;
    target->firstSectorCrc = ~crc32Update(UINT32_MAX, buffer, sectorBytes);
    if (io->readBlocks(io, mediaId, targetLastLba, sectorBytes, buffer))
        return 0;
    target->lastSectorCrc = ~crc32Update(UINT32_MAX, buffer, sectorBytes);
    target->blockSize = media->blockSize;
#else
    if (!identifyText(buffer, 20, 20, "ARCTICC-UEFI-TEST") ||
        !identifyText(buffer, 54, 40, "QEMU HARDDISK"))
        return 0;
    if (io->readBlocks(io, mediaId, 0, sectorBytes, buffer) ||
        !equalBytes(buffer, scratchSector, sectorBytes) ||
        io->readBlocks(io, mediaId, 1, sectorBytes, buffer) || !zeroBytes(buffer, sectorBytes) ||
        io->readBlocks(io, mediaId, targetLastLba, sectorBytes, buffer) || !zeroBytes(buffer, sectorBytes))
        return 0;
#endif
    target->handle = handle;
    target->io = io;
    target->mediaId = mediaId;
    target->lastLba = targetLastLba;
    return 1;
}

#if defined(ARCTICC_PHYSICAL_INSTALLER)
static unsigned inventoryTargets(EfiBootServices *services, EfiHandle source, Target *targets,
                                 uint8_t *buffer, int *complete)
{
    EfiHandle *handles = 0;
    EfiSize count = 0;
    unsigned used = 0;
    *complete = 0;
    if (services->locateHandleBuffer(2, &blockIoGuid, 0, &count, &handles) || !handles)
        return 0;

    *complete = 1;
    for (EfiSize index = 0; index < count; ++index) {
        Target candidate;
        if (!probeTarget(services, source, handles[index], &candidate, buffer))
            continue;
        if (used == physicalTargetLimit) {
            *complete = 0;
            break;
        }
        for (unsigned known = 0; known < used; ++known) {
            if (sameText(targets[known].model, candidate.model) && sameText(targets[known].serial, candidate.serial))
                *complete = 0;
        }
        targets[used++] = candidate;
    }
    services->freePool(handles);
    return used;
}

static int sameDisk(const Target *selected, const Target *checked)
{
#if defined(ARCTICC_PROJECT_INSTALL)
    if (!equalBytes(selected->ataSerial, checked->ataSerial, sizeof selected->ataSerial))
        return 0;
#endif
    return selected->handle == checked->handle && selected->io == checked->io &&
           selected->mediaId == checked->mediaId && selected->lastLba == checked->lastLba &&
           selected->blockSize == checked->blockSize && selected->firstSectorCrc == checked->firstSectorCrc &&
           selected->lastSectorCrc == checked->lastSectorCrc && sameText(selected->model, checked->model) &&
           sameText(selected->serial, checked->serial);
}
#else
static unsigned findTarget(EfiBootServices *services, EfiHandle source, Target *target, uint8_t *buffer)
{
    EfiHandle *handles = 0;
    EfiSize count = 0;
    unsigned targets = 0;
    if (services->locateHandleBuffer(2, &blockIoGuid, 0, &count, &handles) || !handles)
        return 0;
    for (EfiSize index = 0; index < count; ++index)
        if (probeTarget(services, source, handles[index], target, buffer))
            ++targets;
    services->freePool(handles);
    return targets;
}
#endif

static EfiHandle usbSource(EfiBootServices *services, EfiHandle image)
{
    void *protocol = 0;
    if (services->handleProtocol(image, loadedImageProtocol, &protocol) || !protocol)
        return 0;
    EfiHandle device = ((EfiLoadedImage *)protocol)->device;
    if (!device || services->handleProtocol(device, &pathGuid, &protocol) || !protocol ||
        !(pathFlags(protocol) & usbPath))
        return 0;
    return device;
}

static EfiFile *openPayload(EfiBootServices *services, EfiHandle device, const Char16 *path)
{
    void *protocol = 0;
    if (!device || services->handleProtocol(device, &fileSystemGuid, &protocol) || !protocol)
        return 0;
    EfiSimpleFileSystem *fileSystem = protocol;
    EfiFile *root = 0, *file = 0;
    if (fileSystem->openVolume(fileSystem, &root) || !root)
        return 0;
    EfiStatus status = root->open(root, &file, path, 1, 0);
    root->close(root);
    return status ? 0 : file;
}

static int transferBlock(Target target, uint64_t lba, EfiSize bytes, const uint8_t *buffer, uint8_t *readBack)
{
    if (readBack)
        return !target.io->readBlocks(target.io, target.mediaId, lba, bytes, readBack) &&
               equalBytes(buffer, readBack, bytes);
    return !target.io->writeBlocks(target.io, target.mediaId, lba, bytes, buffer);
}

#if defined(ARCTICC_PROJECT_INSTALL)
#include "ArcticC-UefiProjectPartition.h"
#endif

#if defined(ARCTICC_AB_INSTALL)
static void buildAbEntry(uint8_t *entry, const uint8_t *type, const uint8_t *id, uint64_t first,
                         uint64_t last, const Char16 *name, EfiSize nameBytes)
{
    projectZero(entry, 128);
    projectCopy(entry, type, 16);
    projectCopy(entry + 16, id, 16);
    storeLittle64(entry + 32, first);
    storeLittle64(entry + 40, last);
    projectCopy(entry + 56, name, nameBytes);
}

static void buildAbEntries(uint8_t *table, const InstallationGuids *guids)
{
    static const uint8_t healthType[16] = ARCTICC_INSTALLED_AB_HEALTH_TYPE;
    static const uint8_t releaseType[16] = ARCTICC_INSTALLED_AB_RELEASE_TYPE;
    static const Char16 healthName[] = u"ArcticC Health";
    static const Char16 releaseName[] = u"ArcticC Update";
    buildAbEntry(table + ArcticcInstalledAbHealthPartitionIndex * 128, healthType, guids->health,
                 ArcticcInstalledAbHealthLba, ArcticcInstalledAbIdentityLba, healthName, sizeof healthName);
    buildAbEntry(table + ArcticcInstalledAbReleasePartitionIndex * 128, releaseType, guids->release,
                 ArcticcInstalledAbReleaseLba, ArcticcInstalledAbReleaseLast, releaseName, sizeof releaseName);
}

static int prepareAbPartitions(Target target, const InstallationGuids *guids, uint8_t *buffer,
                               uint8_t *readBack)
{
    static const uint8_t identityMagic[] = ARCTICC_INSTALLED_AB_MAGIC;
    _Static_assert(sizeof identityMagic - 1 == 16, "A/B identity magic length");
    projectZero(buffer, 2 * sectorBytes);
    /* A zero release descriptor invalidates any stale image from a prior installation. */
    if (!transferBlock(target, ArcticcInstalledAbReleaseLba, sectorBytes, buffer, 0))
        return 0;

    uint8_t *identity = buffer + sectorBytes;
    projectCopy(identity, identityMagic, sizeof identityMagic - 1);
    projectCopy(identity + ArcticcInstalledAbDiskGuidOffset, guids->disk, 16);
    projectCopy(identity + ArcticcInstalledAbEspGuidOffset, guids->partition, 16);
    projectCopy(identity + ArcticcInstalledAbAtaSerialOffset, target.ataSerial, sizeof target.ataSerial);
    storeLittle32(identity + ArcticcInstalledAbCrcOffset,
                  ~crc32Update(UINT32_MAX, identity, ArcticcInstalledAbCrcOffset));
    return transferBlock(target, ArcticcInstalledAbHealthLba, 2 * sectorBytes, buffer, 0) &&
           !target.io->flushBlocks(target.io) &&
           transferBlock(target, ArcticcInstalledAbHealthLba, 2 * sectorBytes, buffer, readBack) &&
           transferBlock(target, ArcticcInstalledAbReleaseLba, sectorBytes, buffer, readBack);
}
#endif

static int transfer(EfiFile *file, Target target, uint64_t offset, uint64_t lba, uint64_t remaining,
                    uint8_t *buffer, uint8_t *readBack)
{
    while (remaining) {
        EfiSize bytes = remaining < chunkBytes ? remaining : chunkBytes;
        if (!readAt(file, offset, bytes, buffer) || !transferBlock(target, lba, bytes, buffer, readBack))
            return 0;
        offset += bytes;
        lba += bytes / sectorBytes;
        remaining -= bytes;
    }
    return 1;
}

#if defined(ARCTICC_AB_TRIAL_INSTALL)
static int validTrial(TrialPackage *trial, uint8_t *buffer)
{
    static const uint8_t magic[] = "ARCTICC AB UP V1";
    _Static_assert(sizeof magic - 1 == 16, "release descriptor magic length");
    uint64_t fileBytes;
    if (trial->file->setPosition(trial->file, UINT64_MAX) || trial->file->getPosition(trial->file, &fileBytes) ||
        !readAt(trial->file, 0, sectorBytes, trial->descriptor))
        return 0;
    const uint8_t *descriptor = trial->descriptor;
    const uint32_t size = little32(descriptor + 16);
    if (!equalBytes(descriptor, magic, sizeof magic - 1) || size < 4096 || size > ArcticcInstalledAbReleaseMaxBytes ||
        little32(descriptor + 20) != ~size || zeroBytes(descriptor + 28, 16) ||
        little32(descriptor + 60) != ~crc32Update(UINT32_MAX, descriptor, 60) ||
        !zeroBytes(descriptor + 64, sectorBytes - 64))
        return 0;

    trial->paddedBytes = ((uint64_t)size + sectorBytes - 1) / sectorBytes * sectorBytes;
    if (fileBytes != sectorBytes + trial->paddedBytes)
        return 0;
    uint32_t crc = UINT32_MAX;
    for (uint64_t offset = 0; offset < trial->paddedBytes;) {
        EfiSize bytes = trial->paddedBytes - offset < chunkBytes ? trial->paddedBytes - offset : chunkBytes;
        if (!readAt(trial->file, sectorBytes + offset, bytes, buffer))
            return 0;
        EfiSize kernelBytes = size - offset < bytes ? size - offset : bytes;
        if (!zeroBytes(buffer + kernelBytes, bytes - kernelBytes))
            return 0;
        crc = crc32Update(crc, buffer, kernelBytes);
        offset += bytes;
    }
    return ~crc == little32(descriptor + 24);
}

static int prepareTrial(Target target, const TrialPackage *trial, uint8_t *buffer, uint8_t *readBack)
{
    const uint64_t firstLba = ArcticcInstalledAbReleaseLba + 1;
    const uint32_t size = little32(trial->descriptor + 16);
    if (!transfer(trial->file, target, sectorBytes, firstLba, trial->paddedBytes, buffer, 0) ||
        target.io->flushBlocks(target.io))
        return 0;

    /* Verify the persisted copy before enabling the trial. The boot manager also verifies SHA-256. */
    uint32_t crc = UINT32_MAX;
    for (uint64_t offset = 0; offset < trial->paddedBytes;) {
        EfiSize bytes = trial->paddedBytes - offset < chunkBytes ? trial->paddedBytes - offset : chunkBytes;
        if (target.io->readBlocks(target.io, target.mediaId, firstLba + offset / sectorBytes, bytes, readBack))
            return 0;
        EfiSize kernelBytes = size - offset < bytes ? size - offset : bytes;
        if (!zeroBytes(readBack + kernelBytes, bytes - kernelBytes))
            return 0;
        crc = crc32Update(crc, readBack, kernelBytes);
        offset += bytes;
    }
    if (~crc != little32(trial->descriptor + 24))
        return 0;
    projectCopy(buffer, trial->descriptor, sectorBytes);
    return transferBlock(target, ArcticcInstalledAbReleaseLba, sectorBytes, buffer, 0) &&
           !target.io->flushBlocks(target.io) &&
           transferBlock(target, ArcticcInstalledAbReleaseLba, sectorBytes, buffer, readBack);
}
#endif

/* Relocate the backup and grow the usable range, preserving the template ESP and table CRC. */
static void relocateHeader(uint8_t *header, uint64_t at, uint64_t other, uint64_t entries,
                           uint64_t targetBackupLba)
{
    storeLittle64(header + 24, at);
    storeLittle64(header + 32, other);
    storeLittle64(header + 48, targetBackupLba - 1);
    storeLittle64(header + 72, entries);
    storeLittle32(header + 16, gptHeaderCrc(header));
}

static int transferGpt(EfiFile *file, Target target, uint64_t prefixBytes, GptRegion region,
                       const InstallationGuids *guids, uint8_t *buffer, uint8_t *readBack)
{
    const uint64_t targetBackupLba = target.lastLba - tableSectors;
    uint64_t offset = 0, lba = 0;
    EfiSize bytes = sectorBytes;
    if (region == primaryGpt) {
        offset = sectorBytes;
        lba = 1;
        bytes = (primarySectors - 1) * sectorBytes;
    } else if (region == backupGpt) {
        offset = prefixBytes;
        lba = targetBackupLba;
        bytes = backupSectors * sectorBytes;
    }
    if (!readAt(file, offset, bytes, buffer))
        return 0;
    if (guids && region != protectiveMbr) {
        uint8_t *table = region == primaryGpt ? buffer + sectorBytes : buffer;
        uint8_t *header = region == primaryGpt ? buffer : buffer + tableSectors * sectorBytes;
        for (unsigned index = 0; index < 16; ++index) {
            table[16 + index] = guids->partition[index];
            header[56 + index] = guids->disk[index];
        }
#if defined(ARCTICC_PROJECT_INSTALL)
        buildProjectEntry(table + 128, guids);
#endif
#if defined(ARCTICC_AB_INSTALL)
        buildAbEntries(table, guids);
#endif
        storeLittle32(header + 88, ~crc32Update(UINT32_MAX, table, tableSectors * sectorBytes));
    }
    if (region == primaryGpt)
        relocateHeader(buffer, 1, target.lastLba, 2, targetBackupLba);
    else if (region == backupGpt)
        relocateHeader(buffer + tableSectors * sectorBytes, target.lastLba, 1, targetBackupLba, targetBackupLba);
    else
        storeLittle32(buffer + 446 + 12, target.lastLba > UINT32_MAX ? UINT32_MAX : (uint32_t)target.lastLba);
    return transferBlock(target, lba, bytes, buffer, readBack);
}

static int zeroUnusedEsp(Target target, uint64_t lba, uint8_t *zeros, uint8_t *readBack)
{
#if defined(ARCTICC_AB_INSTALL)
    const uint64_t endLba = physicalEspLastLba + 1;
#else
    const uint64_t endLba = backupLba;
#endif
    for (unsigned index = 0; index < chunkBytes; ++index)
        zeros[index] = 0;
    while (lba < endLba) {
        uint64_t remaining = (endLba - lba) * sectorBytes;
        EfiSize bytes = remaining < chunkBytes ? remaining : chunkBytes;
        if (!transferBlock(target, lba, bytes, zeros, readBack))
            return 0;
        lba += bytes / sectorBytes;
    }
    return 1;
}

static const char *writeImage(EfiFile *file, uint64_t prefixBytes, Target target,
#if defined(ARCTICC_AB_TRIAL_INSTALL)
                              const TrialPackage *trial,
#endif
                              const InstallationGuids *guids, uint8_t *buffer, uint8_t *readBack)
{
    const uint64_t primaryBytes = primarySectors * sectorBytes;
#if defined(ARCTICC_PROJECT_INSTALL)
    if (!guids || target.lastLba < minimumTargetLastLba || target.lastLba >= UINT32_MAX)
        return "target cannot hold the project partition.";
#endif
    if (!transfer(file, target, primaryBytes, primarySectors, prefixBytes - primaryBytes, buffer, 0) ||
        (guids && !zeroUnusedEsp(target, prefixBytes / sectorBytes, buffer, 0)))
        return "disk write or flush failed.";
#if defined(ARCTICC_PROJECT_INSTALL)
    if (!writeProjectPartition(target, guids, buffer, 0) || target.io->flushBlocks(target.io))
        return "project partition write or flush failed.";
    if (!transfer(file, target, primaryBytes, primarySectors, prefixBytes - primaryBytes, buffer, readBack) ||
        !zeroUnusedEsp(target, prefixBytes / sectorBytes, buffer, readBack) ||
        !writeProjectPartition(target, guids, buffer, readBack))
        return "ESP or project partition read-back did not match.";
#endif
#if defined(ARCTICC_AB_INSTALL)
    if (!prepareAbPartitions(target, guids, buffer, readBack))
        return "watchdog partition preparation or read-back failed.";
#endif
#if defined(ARCTICC_AB_TRIAL_INSTALL)
    if (!prepareTrial(target, trial, buffer, readBack))
        return "watchdog trial staging or read-back failed.";
#endif
    /* Commit the tables after preparing the new partitions. */
    if (!transferGpt(file, target, prefixBytes, backupGpt, guids, buffer, 0) ||
        !transferGpt(file, target, prefixBytes, primaryGpt, guids, buffer, 0) ||
        !transferGpt(file, target, prefixBytes, protectiveMbr, guids, buffer, 0) ||
        target.io->flushBlocks(target.io))
        return "disk write or flush failed.";
    if (!transferGpt(file, target, prefixBytes, protectiveMbr, guids, buffer, readBack) ||
        !transferGpt(file, target, prefixBytes, primaryGpt, guids, buffer, readBack) ||
#if !defined(ARCTICC_PROJECT_INSTALL)
        !transfer(file, target, primaryBytes, primarySectors, prefixBytes - primaryBytes, buffer, readBack) ||
        (guids && !zeroUnusedEsp(target, prefixBytes / sectorBytes, buffer, readBack)) ||
#endif
        !transferGpt(file, target, prefixBytes, backupGpt, guids, buffer, readBack))
        return "disk read-back did not match.";
    return 0;
}

#if defined(ARCTICC_PHYSICAL_INSTALLER)
#include "ArcticC-UefiInstallUi.h"

static const char *physicalInstall(EfiSystemTable *system, EfiHandle source,
                                   uint8_t *buffer, uint8_t *readBack, int *installed)
{
    EfiBootServices *services = system->bootServices;
    Target targets[physicalTargetLimit];
    int complete;
    unsigned count = inventoryTargets(services, source, targets, buffer, &complete);
    const Target *selected = reviewAndConfirm(system, targets, count, complete);
    if (!selected)
        return 0;

    EfiFile *file = openPayload(services, source, installPath);
#if defined(ARCTICC_AB_TRIAL_INSTALL)
    if (!file)
        return "USB payload ABINST.IMG unavailable.";
    TrialPackage trial = {.file = openPayload(services, source, trialPath)};
#else
    if (!file)
        return "USB payload INSTALL.IMG unavailable.";
#endif

    uint64_t prefixBytes;
    InstallationGuids guids = {0};
    Target checked;
    const char *failure;
    if (!validPayload(file, &prefixBytes, buffer, readBack))
        failure = "invalid GPT or payload.";
#if defined(ARCTICC_AB_TRIAL_INSTALL)
    else if (!trialHardwareAvailable())
        failure = "the Intel watchdog is unavailable.";
    else if (!trial.file || !validTrial(&trial, buffer))
        failure = "missing or invalid ABTRIAL.IMG.";
#endif
    else if (!freshGuids(services, &guids))
        failure = "could not generate unique disk identifiers.";
    else if (!probeTarget(services, source, selected->handle, &checked, buffer) || !sameDisk(selected, &checked))
        failure = "selected disk changed.";
    else
        failure = writeImage(file, prefixBytes, checked,
#if defined(ARCTICC_AB_TRIAL_INSTALL)
                             &trial,
#endif
                             &guids, buffer, readBack);
#if defined(ARCTICC_AB_TRIAL_INSTALL)
    if (trial.file)
        trial.file->close(trial.file);
#endif
    file->close(file);

    *installed = failure == 0;
    return failure;
}
#else
static const char *install(EfiSystemTable *system, EfiFile *file, EfiHandle source,
                           uint8_t *buffer, uint8_t *readBack)
{
    uint64_t prefixBytes;
    if (!validPayload(file, &prefixBytes, buffer, readBack))
        return "invalid GPT or payload.";
    EfiBootServices *services = system->bootServices;
    Target target = {0};
    unsigned targets = findTarget(services, source, &target, buffer);
    if (targets != 1)
        return targets ? "multiple matching scratch disks." : "matching scratch disk unavailable.";
    Target checked = {0};
    if (!probeTarget(services, source, target.handle, &checked, buffer) ||
        checked.io != target.io || checked.mediaId != target.mediaId || checked.lastLba != target.lastLba)
        return "scratch disk changed.";

    reportTarget(system, (target.lastLba + 1) * sectorBytes);
    return writeImage(file, prefixBytes, checked, 0, buffer, readBack);
}
#endif

EfiStatus EFIAPI efiMain(EfiHandle image, EfiSystemTable *system)
{
    const EfiStatus aborted = UINT64_C(0x8000000000000015);
    int serial = qemuMachine();
    EfiBootServices *services = system->bootServices;
    EfiHandle source = usbSource(services, image);
    void *allocation = 0;
    const char *failure;

#if defined(ARCTICC_PHYSICAL_INSTALLER)
    physicalSerial = serial;
    if (serial)
        configureSerial();
    int installed = 0;
    failure = "installer must start from a USB device.";
    if (source) {
        failure = "buffer allocation failed.";
        if (!services->allocatePool(2, 2 * chunkBytes + maxAlignment - 1, &allocation)) {
            uintptr_t aligned = ((uintptr_t)allocation + maxAlignment - 1) & ~(uintptr_t)(maxAlignment - 1);
            uint8_t *buffer = (uint8_t *)aligned;
            failure = physicalInstall(system, source, buffer, buffer + chunkBytes, &installed);
            services->freePool(allocation);
        }
    }
    if (!failure && !installed)
        return 0;
#else
    if (!serial) {
        report(system, 0, "ArcticC UEFI virtual installer requires QEMU.\r\n");
        return aborted;
    }
    configureSerial();
    report(system, 1, "ARCTICC UEFI INSTALL START\r\n");
    EfiFile *file = openPayload(services, source, installPath);
    failure = "USB payload INSTALL.IMG unavailable.";
    if (file) {
        failure = "buffer allocation failed.";
        if (!services->allocatePool(2, 2 * chunkBytes + maxAlignment - 1, &allocation)) {
            uintptr_t aligned = ((uintptr_t)allocation + maxAlignment - 1) & ~(uintptr_t)(maxAlignment - 1);
            uint8_t *buffer = (uint8_t *)aligned;
            failure = install(system, file, source, buffer, buffer + chunkBytes);
            services->freePool(allocation);
        }
        file->close(file);
    }
#endif
    if (failure) {
        char message[128] = "ARCTICC UEFI INSTALL FAIL: ";
        size_t length = sizeof("ARCTICC UEFI INSTALL FAIL: ") - 1;
        while (*failure && length < sizeof(message) - 3)
            message[length++] = *failure++;
        message[length++] = '\r';
        message[length++] = '\n';
        message[length] = '\0';
        report(system, serial, message);
#if defined(ARCTICC_PHYSICAL_INSTALLER)
        EfiUiKey key;
        report(system, physicalSerial, "Namestitev se je ustavila. Pritisni Enter za vrnitev.\r\n");
        while (uiReadKey(system, &key) && key.character != '\r' && !uiEscape(key)) {
        }
#endif
        return aborted;
    }
    report(system, serial, "ARCTICC UEFI INSTALL PASS\r\n");
#if defined(ARCTICC_PHYSICAL_INSTALLER)
    EfiUiKey key;
    report(system, physicalSerial, "Namestitev je preverjena. Odstrani USB in ponovno zazeni racunalnik.\r\n");
#if defined(ARCTICC_AB_TRIAL_INSTALL)
    report(system, physicalSerial, "Prvi zagon preizkusi B. Priblizno 24 sekund po prikazu namizja B zamrzne.\r\n");
    report(system, physicalSerial, "Watchdog naj nato sam znova zazene sistem A z notranjega diska.\r\n");
#endif
    report(system, physicalSerial, "Enter vrne v zagonski meni.\r\n");
    while (uiReadKey(system, &key) && key.character != '\r' && !uiEscape(key)) {
    }
#endif
    return 0;
}
