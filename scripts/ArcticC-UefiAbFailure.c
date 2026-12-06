/* QEMU-only EFI boot failure fixture for the ArcticC A/B rollback test. */
#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#define EFIAPI
#else
#define EFIAPI __attribute__((ms_abi))
#endif

typedef uint64_t EfiStatus;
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
    void *beforeHandleProtocol[16];
    EfiStatus (EFIAPI *handleProtocol)(EfiHandle, const EfiGuid *, void **);
    void *beforeStall[11];
    EfiStatus (EFIAPI *stall)(uint64_t);
    EfiStatus (EFIAPI *setWatchdogTimer)(uint64_t, uint64_t, uint64_t, const Char16 *);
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

typedef struct EfiFile EfiFile;
struct EfiFile {
    uint64_t revision;
    EfiStatus (EFIAPI *open)(EfiFile *, EfiFile **, const Char16 *, uint64_t, uint64_t);
    EfiStatus (EFIAPI *close)(EfiFile *);
    void *deleteFile;
    EfiStatus (EFIAPI *read)(EfiFile *, uint64_t *, void *);
    void *write;
    EfiStatus (EFIAPI *getPosition)(EfiFile *, uint64_t *);
    EfiStatus (EFIAPI *setPosition)(EfiFile *, uint64_t);
};

typedef struct EfiSimpleFileSystem EfiSimpleFileSystem;
struct EfiSimpleFileSystem {
    uint64_t revision;
    EfiStatus (EFIAPI *openVolume)(EfiSimpleFileSystem *, EfiFile **);
};

_Static_assert(offsetof(EfiSystemTable, bootServices) == 96, "system table layout");
_Static_assert(offsetof(EfiBootServices, handleProtocol) == 152, "HandleProtocol layout");
_Static_assert(offsetof(EfiBootServices, stall) == 248, "Stall layout");
_Static_assert(offsetof(EfiBootServices, setWatchdogTimer) == 256, "SetWatchdogTimer layout");
_Static_assert(offsetof(EfiLoadedImage, device) == 24, "loaded image layout");
_Static_assert(offsetof(EfiFile, setPosition) == 56, "file protocol layout");

static const EfiGuid loadedGuid = {0x5b1b31a1, 0x9562, 0x11d2, {0x8e, 0x3f, 0, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
static const EfiGuid fileSystemGuid = {0x964e5b22, 0x6459, 0x11d2, {0x8e, 0x39, 0, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
/* Keep a base relocation in the x64 PE even if generated code is RIP-relative. */
static const EfiGuid *volatile loadedProtocol = &loadedGuid;
static const Char16 candidatePath[] = u"\\EFI\\BOOT\\SLOTB.BIN";
static uint8_t readBuffer[32768];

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

static uint32_t little32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
           (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static int hasMultibootHeader(const uint8_t *bytes, uint64_t size)
{
    for (uint64_t offset = 0; offset + 16 <= size; offset += 8) {
        const uint8_t *header = bytes + offset;
        uint32_t magic = little32(header);
        if (magic != UINT32_C(0xe85250d6))
            continue;
        uint32_t architecture = little32(header + 4);
        uint32_t length = little32(header + 8);
        uint32_t checksum = little32(header + 12);
        if (!architecture && length >= 24 && length <= size - offset && !(length % 8) &&
            !(magic + architecture + length + checksum))
            return 1;
    }
    return 0;
}

static uint32_t addCrc32(uint32_t crc, const uint8_t *bytes, uint64_t count)
{
    static const uint32_t nibble[16] = {
        0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac,
        0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
        0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c,
        0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c
    };
    for (uint64_t index = 0; index < count; ++index) {
        crc ^= bytes[index];
        crc = (crc >> 4) ^ nibble[crc & 15];
        crc = (crc >> 4) ^ nibble[crc & 15];
    }
    return crc;
}

static int verifyCandidate(EfiFile *file, uint32_t *checksum)
{
    uint64_t length;
    if (file->setPosition(file, UINT64_MAX) || file->getPosition(file, &length) ||
        length < sizeof(readBuffer) || length > 32 * 1024 * 1024 || file->setPosition(file, 0))
        return 0;

    uint32_t crc = UINT32_MAX;
    for (uint64_t offset = 0; offset < length;) {
        uint64_t expected = length - offset;
        if (expected > sizeof(readBuffer))
            expected = sizeof(readBuffer);
        uint64_t received = expected;
        if (file->read(file, &received, readBuffer) || received != expected ||
            (!offset && !hasMultibootHeader(readBuffer, received)))
            return 0;
        crc = addCrc32(crc, readBuffer, received);
        offset += received;
    }
    *checksum = ~crc;
    return 1;
}

static int candidateCrc(EfiHandle image, EfiBootServices *services, uint32_t *checksum)
{
    void *protocol = NULL;
    if (services->handleProtocol(image, loadedProtocol, &protocol) || !protocol)
        return 0;
    EfiHandle device = ((EfiLoadedImage *)protocol)->device;
    protocol = NULL;
    if (!device || services->handleProtocol(device, &fileSystemGuid, &protocol) || !protocol)
        return 0;

    EfiSimpleFileSystem *fileSystem = protocol;
    EfiFile *root = NULL;
    EfiFile *file = NULL;
    if (fileSystem->openVolume(fileSystem, &root) || !root)
        return 0;

    int ok = !root->open(root, &file, candidatePath, 1, 0) && file &&
             verifyCandidate(file, checksum);
    if (file && file->close(file))
        ok = 0;
    if (root->close(root))
        ok = 0;
    return ok;
}

static void logCandidateCrc(uint32_t checksum)
{
    static const char digits[] = "0123456789abcdef";
    char line[] = "ARCTICC AB B IMAGE CRC32 00000000\r\n";
    const size_t firstDigit = sizeof("ARCTICC AB B IMAGE CRC32 ") - 1;
    for (unsigned index = 0; index < 8; ++index)
        line[firstDigit + index] = digits[(checksum >> (28 - index * 4)) & 15];
    serialLine(line);
}

EfiStatus EFIAPI efiMain(EfiHandle image, EfiSystemTable *system)
{
    const EfiStatus denied = UINT64_C(0x800000000000000f);
    const EfiStatus loadError = UINT64_C(0x8000000000000001);
    if (!qemuMachine())
        return denied;

    configureSerial();
    EfiBootServices *services = system->bootServices;
    uint32_t checksum = 0;
    if (!candidateCrc(image, services, &checksum)) {
        serialLine("ARCTICC AB B IMAGE INVALID\r\n");
        return loadError;
    }
    serialLine("ARCTICC AB B IMAGE VERIFIED\r\n");
    logCandidateCrc(checksum);

    EfiStatus status = services->setWatchdogTimer(3, 0x10000, 0, NULL);
    if (status) {
        serialLine("ARCTICC AB B WATCHDOG UNAVAILABLE\r\n");
        return status;
    }
    serialLine("ARCTICC AB B WATCHDOG ARMED\r\n");
    for (;;)
        services->stall(1000000);
}
