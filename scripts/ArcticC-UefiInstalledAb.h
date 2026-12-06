#ifndef ARCTICC_UEFI_INSTALLED_AB_H
#define ARCTICC_UEFI_INSTALLED_AB_H

enum {
    ArcticcInstalledAbHealthLba = 64,
    ArcticcInstalledAbIdentityLba = 65,
    ArcticcInstalledAbEspStart = 2048,
    ArcticcInstalledAbReleaseLba = 98304,
    ArcticcInstalledAbReleaseLast = 131071,
    ArcticcInstalledAbReleaseMaxBytes = 8 * 1024 * 1024,
    ArcticcInstalledAbProjectStart = 131072,
    ArcticcInstalledAbProjectLast = 393215,
    ArcticcInstalledAbMinDiskSectors = 524288,
    ArcticcInstalledAbHealthPartitionIndex = 2,
    ArcticcInstalledAbReleasePartitionIndex = 3,
    ArcticcInstalledAbDiskGuidOffset = 16,
    ArcticcInstalledAbEspGuidOffset = 32,
    ArcticcInstalledAbAtaSerialOffset = 48,
    ArcticcInstalledAbCrcOffset = 68,
    ArcticcInstalledAbIdentityBytes = 72
};

#define ARCTICC_INSTALLED_AB_MAGIC "ARCTICC AB DISK1"

/* GPT type GUIDs serialized in the on-disk EFI byte order. */
#define ARCTICC_INSTALLED_AB_HEALTH_TYPE \
    {0x69, 0x61, 0x8e, 0x1d, 0x27, 0xd4, 0x1a, 0x4e, 0xbd, 0x84, 0x62, 0x77, 0x20, 0xc3, 0x19, 0xf1}
#define ARCTICC_INSTALLED_AB_RELEASE_TYPE \
    {0x96, 0x77, 0x4d, 0xd1, 0x23, 0xce, 0xe7, 0x40, 0x92, 0xd5, 0x81, 0x27, 0xfb, 0xc3, 0x65, 0x10}

#endif
