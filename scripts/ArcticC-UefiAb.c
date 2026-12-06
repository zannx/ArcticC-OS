/* UEFI boot supervisor for the installed A/B layout and the original QEMU fixture. */
#include <stddef.h>
#include <stdint.h>
#include "ArcticC-UefiInstalledAb.h"
#include "ArcticC-UefiAbTco.h"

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
    void *raiseTpl, *restoreTpl, *allocatePages, *freePages, *getMemoryMap;
    void *allocatePool;
    EfiStatus (EFIAPI *freePool)(void *);
    void *createEvent, *setTimer, *waitForEvent;
    void *signalEvent, *closeEvent, *checkEvent, *installProtocolInterface;
    void *reinstallProtocolInterface, *uninstallProtocolInterface;
    EfiStatus (EFIAPI *handleProtocol)(EfiHandle, const EfiGuid *, void **);
    void *reserved, *registerProtocolNotify, *locateHandle;
    EfiStatus (EFIAPI *locateDevicePath)(const EfiGuid *, void **, EfiHandle *);
    void *installConfigurationTable;
    EfiStatus (EFIAPI *loadImage)(uint8_t, EfiHandle, const void *, const void *, EfiSize, EfiHandle *);
    EfiStatus (EFIAPI *startImage)(EfiHandle, EfiSize *, Char16 **);
    void *exit, *unloadImage;
    void *beforeLocateHandleBuffer[10];
    EfiStatus (EFIAPI *locateHandleBuffer)(uint32_t, const EfiGuid *, const void *, EfiSize *, EfiHandle **);
} EfiBootServices;

typedef struct {
    EfiTableHeader header;
    void *getTime, *setTime, *getWakeupTime, *setWakeupTime, *setVirtualAddressMap;
    void *convertPointer, *getVariable, *getNextVariableName, *setVariable, *getNextHighMonotonicCount;
    void (EFIAPI *resetSystem)(uint32_t, EfiStatus, EfiSize, const void *);
} EfiRuntimeServices;

typedef struct {
    EfiTableHeader header;
    const Char16 *firmwareVendor;
    uint32_t firmwareRevision;
    EfiHandle consoleInHandle;
    void *consoleIn;
    EfiHandle consoleOutHandle;
    void *consoleOut;
    EfiHandle stderrHandle;
    void *stderr;
    EfiRuntimeServices *runtimeServices;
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
    EfiStatus (EFIAPI *deleteFile)(EfiFile *);
    EfiStatus (EFIAPI *read)(EfiFile *, EfiSize *, void *);
    EfiStatus (EFIAPI *write)(EfiFile *, EfiSize *, const void *);
    EfiStatus (EFIAPI *getPosition)(EfiFile *, uint64_t *);
    EfiStatus (EFIAPI *setPosition)(EfiFile *, uint64_t);
    void *getInfo, *setInfo;
    EfiStatus (EFIAPI *flush)(EfiFile *);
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

typedef struct EfiPciIo EfiPciIo;
struct EfiPciIo {
    void *pollMem, *pollIo;
    EfiStatus (EFIAPI *memRead)(EfiPciIo *, uint32_t, uint8_t, uint64_t, EfiSize, void *);
    void *memWrite, *ioRead, *ioWrite;
    EfiStatus (EFIAPI *pciRead)(EfiPciIo *, uint32_t, uint32_t, EfiSize, void *);
    void *beforeAttributes[8];
    EfiStatus (EFIAPI *attributes)(EfiPciIo *, uint32_t, uint64_t, uint64_t *);
};

_Static_assert(offsetof(EfiSystemTable, bootServices) == 96, "EFI system table");
_Static_assert(offsetof(EfiRuntimeServices, resetSystem) == 104, "EFI runtime services");
_Static_assert(offsetof(EfiBootServices, locateDevicePath) == 184, "EFI boot services");
_Static_assert(offsetof(EfiBootServices, startImage) == 208, "EFI boot services");
_Static_assert(offsetof(EfiBootServices, locateHandleBuffer) == 312, "EFI boot services");
_Static_assert(offsetof(EfiLoadedImage, device) == 24, "EFI loaded image");
_Static_assert(offsetof(EfiFile, flush) == 80, "EFI file protocol");
_Static_assert(offsetof(EfiBlockIo, flushBlocks) == 40, "EFI block I/O protocol");
_Static_assert(offsetof(EfiPciIo, attributes) == 120, "EFI PCI I/O protocol");

static const EfiGuid pathGuid = {0x09576e91, 0x6d3f, 0x11d2, {0x8e, 0x39, 0, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
static const EfiGuid loadedGuid = {0x5b1b31a1, 0x9562, 0x11d2, {0x8e, 0x3f, 0, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
static const EfiGuid fileSystemGuid = {0x964e5b22, 0x6459, 0x11d2, {0x8e, 0x39, 0, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
static const EfiGuid blockIoGuid = {0x964e5b21, 0x6459, 0x11d2, {0x8e, 0x39, 0, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
static const EfiGuid diskInfoGuid = {0xd432a67f, 0x14dc, 0x484b, {0xb3, 0xbb, 0x3f, 0x02, 0x91, 0x84, 0x93, 0x27}};
static const EfiGuid ahciGuid = {0x9e498932, 0x4abc, 0x45af, {0xa3, 0x4d, 0x02, 0x47, 0x78, 0x7b, 0xe7, 0xc6}};
static const EfiGuid pciGuid = {0x4cf5b200, 0x68b8, 0x4ca5, {0x9e, 0xec, 0xb2, 0x3e, 0x3f, 0x50, 0x02, 0x9a}};

/* A PE relocation is necessary even when most references are RIP-relative. */
static const EfiGuid *volatile loadedProtocol = &loadedGuid;
static const uint8_t endNode[] = {0x7f, 0xff, 4, 0};
static const Char16 statePath[] = u"\\ABSTATE.BIN";
static const Char16 inboxEfi[] = u"\\INBOX.EFI";
static const Char16 inboxBin[] = u"\\INBOX.BIN";
static const Char16 slotA[] = u"\\EFI\\BOOT\\SLOTA.EFI";
static const Char16 slotB[] = u"\\EFI\\BOOT\\SLOTB.EFI";
static const Char16 slotBKernel[] = u"\\EFI\\BOOT\\SLOTB.BIN";
static const Char16 promotedSlotB[] = u"\\EFI\\TRIAL\\LIMINE.EFI";
static const uint8_t stateMagic[16] = "ARCTICC AB V1";
static const uint8_t healthMagic[] = "ARCTICC AB OK V1";
static const uint8_t releaseMagic[] = "ARCTICC AB UP V1";
_Static_assert(sizeof healthMagic - 1 == 16, "health record magic length");
_Static_assert(sizeof releaseMagic - 1 == 16, "release record magic length");
static const uint64_t fileRead = 1;
static const uint64_t fileReadWrite = 3;
static const uint64_t fileCreate = UINT64_C(0x8000000000000003);
static const EfiStatus aborted = UINT64_C(0x8000000000000015);

enum {
    recordBytes = 512, chunkBytes = 16384, maxFileBytes = 16 * 1024 * 1024, pathBytes = 1024,
    healthLba = 64, fixturePartitionLba = 2048, fixtureLastLba = 131071,
    releaseHeaderLba = 98304, releasePayloadLba = releaseHeaderLba + 1,
    minReleaseBytes = 4096, maxReleaseBytes = 8 * 1024 * 1024
};
_Static_assert(releasePayloadLba + maxReleaseBytes / recordBytes <= fixtureLastLba - 32,
               "release payload must end before backup GPT");
_Static_assert(healthLba == (int)ArcticcInstalledAbHealthLba &&
               releaseHeaderLba == (int)ArcticcInstalledAbReleaseLba &&
               maxReleaseBytes == (int)ArcticcInstalledAbReleaseMaxBytes &&
               releasePayloadLba + maxReleaseBytes / recordBytes - 1 <= ArcticcInstalledAbReleaseLast,
               "the installed mailboxes must contain all raw writes");
enum { stateFactory, stateReady, stateAttempted, stateStaging, stateAccepted, stateInvalid };
enum { healthPrepared, healthArmed, healthConfirmed, healthClean, healthAbsent, healthInvalid };
enum {
    byProtocol = 2, pciUint16 = 1, pciUint32 = 2, pciAttributeGet = 0, pciAttributeEnable = 2,
    pciAttributeDisable = 3, pciMemory = 0x200, watchdogPciId = 0x25ab8086, watchdogReload = 0x0c
};

static _Alignas(4096) uint8_t bufferA[chunkBytes], bufferB[chunkBytes];
static int serialEnabled;

typedef struct {
    const uint8_t *devicePath;
    size_t pathLength;
    EfiFile *root;
    EfiBlockIo *disk;
    uint32_t mediaId;
    int healthArea;
    int releaseArea;
    int installed;
} Volume;

typedef struct {
    unsigned phase;
    uint8_t nonce[16];
} HealthRecord;

typedef struct {
    uint32_t size, crc;
    uint8_t sha256[32];
} ReleaseRecord;

typedef struct {
    uint32_t words[8];
    uint32_t total;
    uint8_t block[64];
} Sha256;

static uint8_t inByte(uint16_t port)
{
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void outByte(uint16_t port, uint8_t value)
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
    return inByte(0x511) == 'Q' && inByte(0x511) == 'E' && inByte(0x511) == 'M' && inByte(0x511) == 'U';
}

static void configureSerial(void)
{
    outByte(0x3f9, 0);
    outByte(0x3fb, 0x80);
    outByte(0x3f8, 1);
    outByte(0x3f9, 0);
    outByte(0x3fb, 3);
}

static void logLine(const char *text)
{
    if (!serialEnabled)
        return;
    for (; *text; ++text) {
        unsigned attempts = 100000;
        while (attempts && !(inByte(0x3fd) & 0x20))
            --attempts;
        if (attempts)
            outByte(0x3f8, (uint8_t)*text);
    }
}

static int equalBytes(const void *left, const void *right, EfiSize count)
{
    const uint8_t *a = left, *b = right;
    for (EfiSize index = 0; index < count; ++index)
        if (a[index] != b[index])
            return 0;
    return 1;
}

static void copyBytes(uint8_t *destination, const uint8_t *source, size_t count)
{
    for (size_t index = 0; index < count; ++index)
        destination[index] = source[index];
}

static uint32_t get32(const uint8_t *source)
{
    return source[0] | ((uint32_t)source[1] << 8) | ((uint32_t)source[2] << 16) | ((uint32_t)source[3] << 24);
}

static uint64_t get64(const uint8_t *source)
{
    return get32(source) | ((uint64_t)get32(source + 4) << 32);
}

static void put32(uint8_t *destination, uint32_t value)
{
    for (unsigned index = 0; index < 4; ++index)
        destination[index] = (uint8_t)(value >> (index * 8));
}

static uint32_t crcUpdate(uint32_t crc, const uint8_t *bytes, size_t count)
{
    for (size_t index = 0; index < count; ++index) {
        crc ^= bytes[index];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1u) ? UINT32_C(0xedb88320) : 0);
    }
    return crc;
}

static uint32_t crc32(const uint8_t *bytes, size_t count)
{
    return ~crcUpdate(UINT32_MAX, bytes, count);
}

static int zeroBytes(const uint8_t *bytes, size_t count)
{
    for (size_t index = 0; index < count; ++index)
        if (bytes[index])
            return 0;
    return 1;
}

static uint32_t rotateRight(uint32_t word, unsigned bits)
{
    return (word >> bits) | (word << (32 - bits));
}

static void sha256Transform(Sha256 *hash)
{
    static const uint32_t constants[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
    };
    uint32_t schedule[64];
    for (unsigned index = 0; index < 16; ++index) {
        const uint8_t *source = hash->block + 4 * index;
        schedule[index] = (uint32_t)source[0] << 24 | (uint32_t)source[1] << 16 | (uint32_t)source[2] << 8 | source[3];
    }
    for (unsigned index = 16; index < 64; ++index) {
        uint32_t a = schedule[index - 15], b = schedule[index - 2];
        uint32_t s0 = rotateRight(a, 7) ^ rotateRight(a, 18) ^ (a >> 3);
        uint32_t s1 = rotateRight(b, 17) ^ rotateRight(b, 19) ^ (b >> 10);
        schedule[index] = schedule[index - 16] + s0 + schedule[index - 7] + s1;
    }
    uint32_t a = hash->words[0], b = hash->words[1], c = hash->words[2], d = hash->words[3];
    uint32_t e = hash->words[4], f = hash->words[5], g = hash->words[6], h = hash->words[7];
    for (unsigned index = 0; index < 64; ++index) {
        uint32_t s0 = rotateRight(a, 2) ^ rotateRight(a, 13) ^ rotateRight(a, 22);
        uint32_t s1 = rotateRight(e, 6) ^ rotateRight(e, 11) ^ rotateRight(e, 25);
        uint32_t choice = (e & f) ^ (~e & g);
        uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t1 = h + s1 + choice + constants[index] + schedule[index];
        uint32_t t2 = s0 + majority;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    hash->words[0] += a;
    hash->words[1] += b;
    hash->words[2] += c;
    hash->words[3] += d;
    hash->words[4] += e;
    hash->words[5] += f;
    hash->words[6] += g;
    hash->words[7] += h;
}

static Sha256 sha256Start(void)
{
    return (Sha256){{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                     0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19}, 0, {0}};
}

static void sha256Update(Sha256 *hash, const uint8_t *bytes, size_t count)
{
    while (count) {
        unsigned offset = hash->total % sizeof hash->block;
        size_t length = sizeof hash->block - offset;
        if (length > count)
            length = count;
        copyBytes(hash->block + offset, bytes, length);
        hash->total += (uint32_t)length;
        if (offset + length == sizeof hash->block)
            sha256Transform(hash);
        bytes += length;
        count -= length;
    }
}

static int sha256Matches(Sha256 *hash, const uint8_t expected[32])
{
    uint8_t padding[64] = {128};
    unsigned offset = hash->total % sizeof hash->block;
    uint64_t bits = (uint64_t)hash->total * 8;
    sha256Update(hash, padding, (offset < 56 ? 56 : 120) - offset);
    for (unsigned index = 0; index < 8; ++index)
        padding[7 - index] = (uint8_t)(bits >> (index * 8));
    sha256Update(hash, padding, 8);
    uint8_t digest[32];
    for (unsigned index = 0; index < sizeof digest; ++index)
        digest[index] = (uint8_t)(hash->words[index / 4] >> (24 - (index % 4) * 8));
    return equalBytes(digest, expected, sizeof digest);
}

/* Only accept a partition below PCI SATA. A USB or a multi-instance path is excluded. */
static int sataVolumePath(const uint8_t *path, size_t *diskLength, size_t *volumeLength)
{
    size_t offset = 0, sataEnd = 0;
    int pci = 0;
    while (offset + 4 <= pathBytes) {
        const uint8_t *node = path + offset;
        size_t length = node[2] | ((size_t)node[3] << 8);
        if (length < 4 || length > pathBytes - offset)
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
                offset + length + sizeof endNode > pathBytes ||
                !equalBytes(node + length, endNode, sizeof endNode))
                return 0;
            *diskLength = sataEnd;
            *volumeLength = offset + length;
            return 1;
        }
        if (node[0] == 0x7f)
            return 0;
        offset += length;
    }
    return 0;
}

static int ataFieldMatches(const uint8_t *identify, unsigned start, unsigned count, const char *expected)
{
    unsigned index = 0;
    while (index < count && *expected) {
        if (identify[start + (index ^ 1u)] != (uint8_t)*expected++)
            return 0;
        ++index;
    }
    if (*expected)
        return 0;
    for (; index < count; ++index)
        if (identify[start + (index ^ 1u)] != ' ')
            return 0;
    return 1;
}

static int installedGptHeader(const uint8_t *header, const uint8_t *table, uint64_t lba,
                              uint64_t peer, uint64_t tableLba, uint64_t last)
{
    static const uint8_t zeros[4] = {0};
    uint32_t crc = crcUpdate(UINT32_MAX, header, 16);
    crc = crcUpdate(crc, zeros, sizeof zeros);
    crc = ~crcUpdate(crc, header + 20, 72);
    return equalBytes(header, "EFI PART", 8) && get32(header + 8) == 0x10000 &&
           get32(header + 12) == 92 && get32(header + 16) == crc && !get32(header + 20) &&
           get64(header + 24) == lba && get64(header + 32) == peer &&
           get64(header + 40) == 34 && get64(header + 48) == last - 33 &&
           !zeroBytes(header + 56, 16) && get64(header + 72) == tableLba &&
           get32(header + 80) == 128 && get32(header + 84) == 128 &&
           get32(header + 88) == crc32(table, chunkBytes);
}

static int installedEntry(const uint8_t *entry, const uint8_t *type, uint64_t first, uint64_t last)
{
    return equalBytes(entry, type, 16) && !zeroBytes(entry + 16, 16) &&
           get64(entry + 32) == first && get64(entry + 40) == last;
}

static int installedVolume(const Volume *volume, const uint8_t *partitionNode, const uint8_t *identify)
{
    static const uint8_t espType[16] = {0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11,
                                        0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b};
    static const uint8_t projectType[16] = {0xa2, 0xa0, 0xd0, 0xeb, 0xe5, 0xb9, 0x33, 0x44,
                                            0x87, 0xc0, 0x68, 0xb6, 0xb7, 0x26, 0x99, 0xc7};
    static const uint8_t healthType[16] = ARCTICC_INSTALLED_AB_HEALTH_TYPE;
    static const uint8_t releaseType[16] = ARCTICC_INSTALLED_AB_RELEASE_TYPE;
    static const uint8_t identityMagic[] = ARCTICC_INSTALLED_AB_MAGIC;
    const EfiBlockMedia *media = volume->disk->media;
    const uint64_t last = media->lastBlock;
    if (last < ArcticcInstalledAbMinDiskSectors - 1 || last >= UINT32_MAX ||
        partitionNode[40] != 2 || partitionNode[41] != 2 || get32(partitionNode + 4) != 1 ||
        get64(partitionNode + 8) != ArcticcInstalledAbEspStart ||
        get64(partitionNode + 16) != ArcticcInstalledAbReleaseLba - ArcticcInstalledAbEspStart ||
        !volume->disk->readBlocks || !volume->disk->writeBlocks ||
        (media->ioAlign && ((uintptr_t)bufferA % media->ioAlign || (uintptr_t)bufferB % media->ioAlign)))
        return 0;

    uint8_t serial[20];
    int meaningful = 0;
    for (unsigned index = 0; index < sizeof serial; ++index) {
        uint8_t byte = identify[20 + (index ^ 1u)];
        if (byte < ' ' || byte > '~')
            return 0;
        meaningful |= byte != ' ';
        serial[index] = byte;
    }
    if (!meaningful)
        return 0;

    EfiBlockIo *disk = volume->disk;
    const uint32_t id = volume->mediaId;
    if (disk->readBlocks(disk, id, 2, chunkBytes, bufferA) ||
        disk->readBlocks(disk, id, 1, recordBytes, bufferB) ||
        !installedGptHeader(bufferB, bufferA, 1, last, 2, last) ||
        !installedEntry(bufferA, espType, ArcticcInstalledAbEspStart, ArcticcInstalledAbReleaseLba - 1) ||
        !equalBytes(bufferA + 16, partitionNode + 24, 16) ||
        !installedEntry(bufferA + 128, projectType, ArcticcInstalledAbProjectStart, ArcticcInstalledAbProjectLast) ||
        !installedEntry(bufferA + 128 * ArcticcInstalledAbHealthPartitionIndex, healthType,
                        ArcticcInstalledAbHealthLba, ArcticcInstalledAbIdentityLba) ||
        !installedEntry(bufferA + 128 * ArcticcInstalledAbReleasePartitionIndex, releaseType,
                        ArcticcInstalledAbReleaseLba, ArcticcInstalledAbReleaseLast) ||
        !zeroBytes(bufferA + 512, chunkBytes - 512))
        return 0;

    uint8_t diskGuid[16];
    copyBytes(diskGuid, bufferB + 56, sizeof diskGuid);
    if (disk->readBlocks(disk, id, last - 32, chunkBytes, bufferB) ||
        !equalBytes(bufferA, bufferB, chunkBytes) ||
        disk->readBlocks(disk, id, last, recordBytes, bufferB) ||
        !installedGptHeader(bufferB, bufferA, last, 1, last - 32, last) ||
        !equalBytes(bufferB + 56, diskGuid, sizeof diskGuid) ||
        disk->readBlocks(disk, id, ArcticcInstalledAbIdentityLba, recordBytes, bufferB))
        return 0;
    return equalBytes(bufferB, identityMagic, sizeof identityMagic - 1) &&
           equalBytes(bufferB + ArcticcInstalledAbDiskGuidOffset, diskGuid, sizeof diskGuid) &&
           equalBytes(bufferB + ArcticcInstalledAbEspGuidOffset, partitionNode + 24, 16) &&
           equalBytes(bufferB + ArcticcInstalledAbAtaSerialOffset, serial, sizeof serial) &&
           get32(bufferB + ArcticcInstalledAbCrcOffset) == crc32(bufferB, ArcticcInstalledAbCrcOffset) &&
           zeroBytes(bufferB + ArcticcInstalledAbIdentityBytes, recordBytes - ArcticcInstalledAbIdentityBytes);
}

static int openVolume(EfiBootServices *services, EfiHandle image, Volume *volume)
{
    void *protocol = 0;
    if (services->handleProtocol(image, loadedProtocol, &protocol) || !protocol)
        return 0;
    EfiHandle partition = ((const EfiLoadedImage *)protocol)->device;
    if (!partition || services->handleProtocol(partition, &pathGuid, &protocol) || !protocol)
        return 0;
    volume->devicePath = protocol;

    size_t diskLength;
    if (!sataVolumePath(volume->devicePath, &diskLength, &volume->pathLength))
        return 0;
    uint8_t diskPath[pathBytes];
    copyBytes(diskPath, volume->devicePath, diskLength);
    copyBytes(diskPath + diskLength, endNode, sizeof endNode);
    void *remaining = diskPath;
    EfiHandle disk = 0;
    if (services->locateDevicePath(&blockIoGuid, &remaining, &disk) || !disk || disk == partition ||
        remaining != diskPath + diskLength || services->handleProtocol(disk, &blockIoGuid, &protocol) || !protocol)
        return 0;
    volume->disk = protocol;
    const EfiBlockMedia *media = volume->disk->media;
    if (!media || !media->present || media->removable || media->logicalPartition || media->readOnly ||
        media->blockSize != recordBytes || !volume->disk->flushBlocks)
        return 0;
    volume->mediaId = media->mediaId;
    if (services->handleProtocol(disk, &diskInfoGuid, &protocol) || !protocol)
        return 0;
    EfiDiskInfo *identify = protocol;
    uint32_t length = recordBytes;
    if (!equalBytes(&identify->interface, &ahciGuid, sizeof ahciGuid) || !identify->identify ||
        identify->identify(identify, bufferA, &length) || length != recordBytes)
        return 0;
    const uint8_t *partitionNode = volume->devicePath + diskLength;
    int fixture = serialEnabled && media->lastBlock == fixtureLastLba &&
                  ataFieldMatches(bufferA, 20, 20, "ARCTICC-UEFI-TEST") &&
                  ataFieldMatches(bufferA, 54, 40, "QEMU HARDDISK");
    if (fixture) {
        volume->healthArea = partitionNode[40] == 2 && partitionNode[41] == 2 &&
                             get32(partitionNode + 4) == 1 && get64(partitionNode + 8) == fixturePartitionLba;
        volume->releaseArea = volume->healthArea && get64(partitionNode + 16) == releaseHeaderLba - fixturePartitionLba;
    } else {
        volume->installed = installedVolume(volume, partitionNode, bufferA);
        if (!volume->installed)
            return 0;
        volume->healthArea = volume->releaseArea = 1;
    }
    if (services->handleProtocol(partition, &fileSystemGuid, &protocol) || !protocol)
        return 0;
    EfiSimpleFileSystem *fileSystem = protocol;
    return !fileSystem->openVolume(fileSystem, &volume->root) && volume->root;
}

static int fileLength(EfiFile *file, uint64_t *length)
{
    return !file->setPosition(file, UINT64_MAX) && !file->getPosition(file, length) && !file->setPosition(file, 0);
}

static int readExact(EfiFile *file, EfiSize count, uint8_t *bytes)
{
    EfiSize actual = count;
    return !file->read(file, &actual, bytes) && actual == count;
}

static int writeExact(EfiFile *file, EfiSize count, const uint8_t *bytes)
{
    EfiSize actual = count;
    return !file->write(file, &actual, bytes) && actual == count;
}

static unsigned readState(EfiFile *root)
{
    EfiFile *file = 0;
    if (root->open(root, &file, statePath, fileRead, 0) || !file)
        return stateInvalid;
    uint64_t length;
    uint8_t record[recordBytes];
    int read = fileLength(file, &length) && length == sizeof record && readExact(file, sizeof record, record);
    if (file->close(file) || !read || !equalBytes(record, stateMagic, sizeof stateMagic))
        return stateInvalid;
    uint32_t phase = get32(record + 16);
    if (phase > stateAccepted || get32(record + 20) != ~phase || get32(record + 24) != crc32(record, 24) ||
        !zeroBytes(record + 28, recordBytes - 28))
        return stateInvalid;
    return phase;
}

static int commitState(const Volume *volume, unsigned phase)
{
    EfiFile *file = 0;
    if (volume->root->open(volume->root, &file, statePath, fileReadWrite, 0) || !file)
        return 0;
    uint8_t record[recordBytes];
    copyBytes(record, stateMagic, sizeof stateMagic);
    put32(record + 16, phase);
    put32(record + 20, ~phase);
    put32(record + 24, crc32(record, 24));
    for (unsigned index = 28; index < sizeof record; ++index)
        record[index] = 0;
    uint64_t length;
    int written = fileLength(file, &length) && length == sizeof record &&
                  writeExact(file, sizeof record, record) && !file->flush(file);
    return !file->close(file) && written && !volume->disk->flushBlocks(volume->disk) &&
           readState(volume->root) == phase;
}

static int healthMediaAvailable(const Volume *volume)
{
    const EfiBlockMedia *media = volume->disk->media;
    return volume->healthArea && media && media->present && !media->removable && !media->logicalPartition &&
           !media->readOnly && media->mediaId == volume->mediaId && media->blockSize == recordBytes &&
           (volume->installed || media->lastBlock == fixtureLastLba) &&
           volume->disk->readBlocks && volume->disk->writeBlocks &&
           volume->disk->flushBlocks &&
           (!media->ioAlign || (!((uintptr_t)bufferA % media->ioAlign) && !((uintptr_t)bufferB % media->ioAlign)));
}

static HealthRecord readHealth(const Volume *volume)
{
    HealthRecord result = {healthInvalid, {0}};
    if (!healthMediaAvailable(volume) ||
        volume->disk->readBlocks(volume->disk, volume->mediaId, healthLba, recordBytes, bufferA))
        return result;
    if (zeroBytes(bufferA, recordBytes)) {
        result.phase = healthAbsent;
        return result;
    }
    uint32_t phase = get32(bufferA + 16);
    unsigned maxPhase = volume->installed ? healthClean : healthConfirmed;
    if (!equalBytes(bufferA, healthMagic, sizeof healthMagic - 1) || phase > maxPhase ||
        get32(bufferA + 20) != ~phase || get32(bufferA + 40) != crc32(bufferA, 40) ||
        !zeroBytes(bufferA + 44, recordBytes - 44))
        return result;
    result.phase = phase;
    copyBytes(result.nonce, bufferA + 24, sizeof result.nonce);
    return result;
}

static int writeHealth(const Volume *volume, unsigned phase)
{
    put32(bufferA + 16, phase);
    put32(bufferA + 20, ~(uint32_t)phase);
    put32(bufferA + 40, crc32(bufferA, 40));
    return !volume->disk->writeBlocks(volume->disk, volume->mediaId, healthLba, recordBytes, bufferA) &&
           !volume->disk->flushBlocks(volume->disk) &&
           !volume->disk->readBlocks(volume->disk, volume->mediaId, healthLba, recordBytes, bufferB) &&
           equalBytes(bufferA, bufferB, recordBytes);
}

static int armHealth(const Volume *volume, const HealthRecord *prepared)
{
    HealthRecord current = readHealth(volume);
    return current.phase == healthPrepared && equalBytes(current.nonce, prepared->nonce, sizeof current.nonce) &&
           writeHealth(volume, healthArmed);
}

static int rearmHealth(const Volume *volume, const HealthRecord *previous)
{
    HealthRecord current = readHealth(volume);
    return current.phase == previous->phase && equalBytes(current.nonce, previous->nonce, sizeof current.nonce) &&
           writeHealth(volume, healthArmed);
}

static int prepareReleaseHealth(const Volume *volume, const ReleaseRecord *release)
{
    if (!healthMediaAvailable(volume))
        return 0;
    for (unsigned index = 0; index < recordBytes; ++index)
        bufferA[index] = 0;
    copyBytes(bufferA, healthMagic, sizeof healthMagic - 1);
    copyBytes(bufferA + 24, release->sha256, sizeof ((HealthRecord *)0)->nonce);
    return writeHealth(volume, healthPrepared);
}

static ReleaseRecord readRelease(const Volume *volume)
{
    ReleaseRecord result = {0};
    if (!volume->releaseArea || !healthMediaAvailable(volume) ||
        volume->disk->readBlocks(volume->disk, volume->mediaId, releaseHeaderLba, recordBytes, bufferA))
        return result;
    uint32_t size = get32(bufferA + 16);
    if (!equalBytes(bufferA, releaseMagic, sizeof releaseMagic - 1) || size < minReleaseBytes ||
        size > maxReleaseBytes || get32(bufferA + 20) != ~size ||
        get32(bufferA + 60) != crc32(bufferA, 60) || !zeroBytes(bufferA + 64, recordBytes - 64) ||
        zeroBytes(bufferA + 28, sizeof ((HealthRecord *)0)->nonce))
        return result;
    result.size = size;
    result.crc = get32(bufferA + 24);
    copyBytes(result.sha256, bufferA + 28, sizeof result.sha256);
    return result;
}

static int newRelease(const Volume *volume, const ReleaseRecord *release, unsigned phase, const HealthRecord *health)
{
    if (!release->size || health->phase == healthClean || health->phase == healthInvalid ||
        (health->phase == healthConfirmed && (!volume->installed || phase != stateStaging)) ||
        (phase != stateFactory && phase != stateAttempted && phase != stateStaging))
        return 0;
    return health->phase == healthAbsent || !equalBytes(release->sha256, health->nonce, sizeof health->nonce) ||
           (phase == stateStaging && health->phase == healthPrepared);
}

/* A watchdog reset can occur after B writes its acknowledgment but before it disarms the timer. */
static int watchdogDidNotReset(EfiBootServices *services)
{
    if (!serialEnabled) {
        ArcticcTco watchdog;
        return arcticc_tco_detect(&watchdog) && arcticc_tco_previous_reset(&watchdog) == 0;
    }
    EfiHandle *handles = 0;
    EfiSize count = 0;
    if (services->locateHandleBuffer(byProtocol, &pciGuid, 0, &count, &handles) || !handles)
        return 0;

    EfiPciIo *watchdog = 0;
    unsigned matches = 0;
    for (EfiSize index = 0; index < count; ++index) {
        void *protocol = 0;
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
    uint64_t attributes;
    if (matches != 1 || watchdog->attributes(watchdog, pciAttributeGet, 0, &attributes))
        return 0;
    int restoreMemory = !(attributes & pciMemory);
    if (restoreMemory && watchdog->attributes(watchdog, pciAttributeEnable, pciMemory, 0))
        return 0;

    /* QEMU exposes the previous watchdog reset in bits 9 and 12 of this word. */
    uint16_t status;
    int noReset = !watchdog->memRead(watchdog, pciUint16, 0, watchdogReload, 1, &status) && !status;
    if (restoreMemory && watchdog->attributes(watchdog, pciAttributeDisable, pciMemory, 0))
        return 0;
    return noReset;
}

static int transferFile(EfiFile *root, const Char16 *inbox, const Char16 *slot, int copy)
{
    EfiFile *source = 0, *destination = 0;
    if (root->open(root, &source, inbox, fileRead, 0) || !source)
        return 0;
    int ok = !root->open(root, &destination, slot, copy ? fileCreate : fileRead, 0) && destination;
    if (ok) {
        uint64_t remaining, size;
        ok = fileLength(source, &remaining) && remaining && remaining <= maxFileBytes &&
             fileLength(destination, &size) && (copy ? size <= remaining : size == remaining);
        while (ok && remaining) {
            EfiSize count = remaining < chunkBytes ? remaining : chunkBytes;
            ok = readExact(source, count, bufferA) &&
                 (copy ? writeExact(destination, count, bufferA) :
                  readExact(destination, count, bufferB) && equalBytes(bufferA, bufferB, count));
            remaining -= count;
        }
        if (copy && ok)
            ok = !destination->flush(destination);
        ok = !destination->close(destination) && ok;
    }
    return !source->close(source) && ok;
}

static int verifyReleaseKernel(EfiFile *root, const ReleaseRecord *release)
{
    EfiFile *file = 0;
    if (root->open(root, &file, slotBKernel, fileRead, 0) || !file)
        return 0;
    uint64_t length;
    int ok = fileLength(file, &length) && length == release->size;
    uint32_t remaining = release->size;
    Sha256 hash = sha256Start();
    while (ok && remaining) {
        uint32_t count = remaining < chunkBytes ? remaining : chunkBytes;
        ok = readExact(file, count, bufferA);
        if (ok)
            sha256Update(&hash, bufferA, count);
        remaining -= count;
    }
    return !file->close(file) && ok && sha256Matches(&hash, release->sha256);
}

static int verifyLegacyCandidate(EfiFile *root)
{
    return transferFile(root, inboxEfi, slotB, 0) && transferFile(root, inboxBin, slotBKernel, 0);
}

static int verifyCandidate(const Volume *volume, const HealthRecord *health, const ReleaseRecord *release)
{
    if (!volume->releaseArea)
        return verifyLegacyCandidate(volume->root);
    return release->size && equalBytes(health->nonce, release->sha256, sizeof health->nonce) &&
           (volume->installed || transferFile(volume->root, inboxEfi, slotB, 0)) &&
           verifyReleaseKernel(volume->root, release);
}

static int stageCandidate(const Volume *volume)
{
    /* A reboot during staging must leave A selected, even if B's files exist. */
    return commitState(volume, stateStaging) &&
           transferFile(volume->root, inboxEfi, slotB, 1) &&
           transferFile(volume->root, inboxBin, slotBKernel, 1) &&
           !volume->disk->flushBlocks(volume->disk) && verifyLegacyCandidate(volume->root) &&
           commitState(volume, stateReady);
}

static int openReleaseKernel(EfiFile *root, uint32_t size, EfiFile **file)
{
    if (root->open(root, file, slotBKernel, fileCreate, 0) || !*file)
        return 0;
    uint64_t previousSize;
    if (!fileLength(*file, &previousSize)) {
        (*file)->close(*file);
        return 0;
    }
    if (previousSize <= size)
        return 1;

    /* A shorter release cannot leave trailing bytes from an earlier slot B. */
    EfiStatus status = (*file)->deleteFile(*file);
    *file = 0;
    return !status && !root->open(root, file, slotBKernel, fileCreate, 0) && *file;
}

static int copyReleaseKernel(const Volume *volume, const ReleaseRecord *release)
{
    EfiFile *file = 0;
    if (!openReleaseKernel(volume->root, release->size, &file))
        return 0;
    uint32_t remaining = release->size, crc = UINT32_MAX;
    uint64_t lba = releasePayloadLba;
    Sha256 hash = sha256Start();
    int ok = 1;
    while (ok && remaining) {
        uint32_t count = remaining < chunkBytes ? remaining : chunkBytes;
        uint32_t aligned = (count + recordBytes - 1) / recordBytes * recordBytes;
        ok = !volume->disk->readBlocks(volume->disk, volume->mediaId, lba, aligned, bufferA);
        if (ok) {
            crc = crcUpdate(crc, bufferA, count);
            sha256Update(&hash, bufferA, count);
            ok = zeroBytes(bufferA + count, aligned - count) && writeExact(file, count, bufferA);
        }
        remaining -= count;
        lba += aligned / recordBytes;
    }
    ok = ok && ~crc == release->crc && sha256Matches(&hash, release->sha256) && !file->flush(file);
    return !file->close(file) && ok;
}

static int stageRelease(const Volume *volume, const ReleaseRecord *release)
{
    return commitState(volume, stateStaging) &&
           (volume->installed || transferFile(volume->root, inboxEfi, slotB, 1)) && copyReleaseKernel(volume, release) &&
           !volume->disk->flushBlocks(volume->disk) &&
           (volume->installed || transferFile(volume->root, inboxEfi, slotB, 0)) &&
           verifyReleaseKernel(volume->root, release) && prepareReleaseHealth(volume, release) &&
           commitState(volume, stateReady);
}

static EfiStatus bootChild(EfiBootServices *services, EfiHandle image, const Volume *volume, const Char16 *file)
{
    uint8_t path[pathBytes + 128];
    size_t length = 0;
    while (file[length++]) { }
    size_t nodeLength = 4 + length * sizeof(Char16);
    if (volume->pathLength + nodeLength + sizeof endNode > sizeof path)
        return aborted;
    copyBytes(path, volume->devicePath, volume->pathLength);
    uint8_t *node = path + volume->pathLength;
    node[0] = 4;
    node[1] = 4;
    node[2] = (uint8_t)nodeLength;
    node[3] = (uint8_t)(nodeLength >> 8);
    for (size_t index = 0; index < length; ++index) {
        node[4 + 2 * index] = (uint8_t)file[index];
        node[5 + 2 * index] = (uint8_t)(file[index] >> 8);
    }
    copyBytes(node + nodeLength, endNode, sizeof endNode);
    EfiHandle child = 0;
    EfiStatus status = services->loadImage(0, image, path, 0, 0, &child);
    if (status || !child)
        return status ? status : aborted;
    return services->startImage(child, 0, 0);
}

EfiStatus EFIAPI efiMain(EfiHandle image, EfiSystemTable *system)
{
    serialEnabled = qemuMachine();
    if (serialEnabled)
        configureSerial();
    EfiBootServices *services = system->bootServices;
    Volume volume = {0};
    if (!openVolume(services, image, &volume)) {
        logLine("\r\nARCTICC AB REJECTED MEDIA\r\n");
        return aborted;
    }

    unsigned phase = readState(volume.root);
    HealthRecord health = readHealth(&volume);
    ReleaseRecord release = readRelease(&volume);
    if (volume.releaseArea) {
        if (newRelease(&volume, &release, phase, &health)) {
            if (stageRelease(&volume, &release)) {
                logLine("\r\nARCTICC AB RELEASE STAGED\r\n");
                phase = stateReady;
                health = readHealth(&volume);
            } else {
                logLine("\r\nARCTICC AB RELEASE STAGING FAILED\r\n");
                phase = stateStaging;
            }
        }
    } else if (phase == stateFactory) {
        if (stageCandidate(&volume)) {
            logLine("\r\nARCTICC AB STAGED\r\n");
            phase = stateReady;
        } else {
            logLine("\r\nARCTICC AB STAGING FAILED\r\n");
            phase = stateStaging;
        }
    }
    const unsigned acceptedHealth = volume.installed ? healthClean : healthConfirmed;
    const int previousB = phase == stateAttempted || (volume.installed && phase == stateAccepted);
    const int watchdogReset = previousB && (health.phase == acceptedHealth ||
                              (volume.installed && health.phase == healthConfirmed)) && !watchdogDidNotReset(services);
    const int uncleanRestart = previousB && volume.installed && health.phase != healthClean;
    if (watchdogReset || uncleanRestart) {
        if (watchdogReset)
            logLine("\r\nARCTICC AB REJECT B WATCHDOG STATUS\r\n");
        if (uncleanRestart)
            logLine("\r\nARCTICC AB REJECT B UNCLEAN RESTART\r\n");
        if (!commitState(&volume, stateStaging)) {
            logLine("\r\nARCTICC AB REJECT B STATE WRITE FAILED\r\n");
        } else if (volume.installed && (health.phase == healthConfirmed || health.phase == healthClean) &&
                   !rearmHealth(&volume, &health)) {
            logLine("\r\nARCTICC AB REJECT B HEALTH WRITE FAILED\r\n");
        }
        phase = stateStaging;
    }
    if ((phase == stateAttempted || phase == stateAccepted) && health.phase == acceptedHealth &&
        verifyCandidate(&volume, &health, &release) && (phase == stateAccepted || commitState(&volume, stateAccepted)) &&
        (!volume.installed || rearmHealth(&volume, &health))) {
        logLine(phase == stateAccepted ? "\r\nARCTICC AB KEEP B\r\n" : "\r\nARCTICC AB PROMOTE B\r\n");
        bootChild(services, image, &volume, volume.installed ? slotB : promotedSlotB);
        logLine("\r\nARCTICC AB REJECT B\r\n");
        if (!commitState(&volume, stateStaging))
            logLine("\r\nARCTICC AB REJECT B STATE WRITE FAILED\r\n");
    }
    if (phase == stateReady && (health.phase == healthAbsent || health.phase == healthPrepared) &&
        verifyCandidate(&volume, &health, &release) && commitState(&volume, stateAttempted) &&
        (health.phase == healthAbsent || armHealth(&volume, &health))) {
        volume.root->close(volume.root);
        volume.root = 0;
        logLine("\r\nARCTICC AB ATTEMPT B\r\n");
        bootChild(services, image, &volume, slotB);
        logLine("\r\nARCTICC AB B RETURNED, RESET\r\n");
        if (system->runtimeServices && system->runtimeServices->resetSystem)
            system->runtimeServices->resetSystem(0, aborted, 0, 0);
    }

    if (volume.root)
        volume.root->close(volume.root);
    logLine("\r\nARCTICC AB ROLLBACK A\r\n");
    logLine("\r\nARCTICC AB BOOT A\r\n");
    return bootChild(services, image, &volume, slotA);
}
