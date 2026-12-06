#ifndef ARCTICC_UEFI_PROJECT_PARTITION_H
#define ARCTICC_UEFI_PROJECT_PARTITION_H

enum {
    projectReservedSectors = 32,
    projectFatCopies = 2,
    projectFatSectors = (projectSectorCount - projectReservedSectors + 131) / 130,
    projectDataLba = projectStartLba + projectReservedSectors + projectFatCopies * projectFatSectors,
    projectClusters = projectLastLba + 1 - projectDataLba,
    projectMarkerSector = 2
};

_Static_assert(projectClusters >= 65525, "project partition must use FAT32");
_Static_assert(projectFatSectors * sectorBytes / 4 >= projectClusters + 2, "project FAT must hold every cluster");
_Static_assert(projectReservedSectors * sectorBytes <= chunkBytes, "project reserved sectors must fit a buffer");

static const char projectFatLabel[] = "ARCTICCPRJ ";

static void projectCopy(uint8_t *destination, const void *source, EfiSize count)
{
    const uint8_t *bytes = source;
    for (EfiSize index = 0; index < count; ++index)
        destination[index] = bytes[index];
}

static void projectZero(uint8_t *destination, EfiSize count)
{
    for (EfiSize index = 0; index < count; ++index)
        destination[index] = 0;
}

static void buildProjectEntry(uint8_t *entry, const InstallationGuids *guids)
{
    projectZero(entry, 128);
    projectCopy(entry, &projectPartitionType, sizeof projectPartitionType);
    projectCopy(entry + 16, guids->project, 16);
    storeLittle64(entry + 32, projectStartLba);
    storeLittle64(entry + 40, projectLastLba);
    projectCopy(entry + 56, projectPartitionName, sizeof projectPartitionName);
}

static void buildProjectReserved(uint8_t *buffer, const Target *target, const InstallationGuids *guids)
{
    static const uint8_t bootStart[] = {0xeb, 0x58, 0x90, 'M', 'S', 'D', 'O', 'S', '5', '.', '0'};
    static const uint8_t markerMagic[16] = "ARCTICC PRJ V1";
    projectZero(buffer, projectReservedSectors * sectorBytes);
    projectCopy(buffer, bootStart, sizeof bootStart);
    buffer[12] = sectorBytes >> 8; /* Bytes per sector, little endian. */
    buffer[13] = 1;                 /* Sectors per cluster. */
    buffer[14] = projectReservedSectors;
    buffer[16] = projectFatCopies;
    buffer[21] = 0xf8;
    buffer[24] = 63;
    buffer[26] = 255;
    storeLittle32(buffer + 28, projectStartLba);
    storeLittle32(buffer + 32, projectSectorCount);
    storeLittle32(buffer + 36, projectFatSectors);
    storeLittle32(buffer + 44, 2);  /* Root directory cluster. */
    buffer[48] = 1;                 /* FSInfo sector. */
    buffer[50] = 6;                 /* Backup boot sector. */
    buffer[64] = 0x80;
    buffer[66] = 0x29;
    projectCopy(buffer + 67, guids->project, 4);
    projectCopy(buffer + 71, projectFatLabel, sizeof projectFatLabel - 1);
    projectCopy(buffer + 82, "FAT32   ", 8);
    buffer[510] = 0x55;
    buffer[511] = 0xaa;

    uint8_t *info = buffer + sectorBytes;
    storeLittle32(info, UINT32_C(0x41615252));
    storeLittle32(info + 484, UINT32_C(0x61417272));
    storeLittle32(info + 488, projectClusters - 1);
    storeLittle32(info + 492, 3);
    storeLittle32(info + 508, UINT32_C(0xaa550000));
    projectCopy(buffer + 6 * sectorBytes, buffer, 2 * sectorBytes);

    uint8_t *marker = buffer + projectMarkerSector * sectorBytes;
    projectCopy(marker, markerMagic, sizeof markerMagic);
    projectCopy(marker + 16, guids->disk, 16);
    projectCopy(marker + 32, guids->project, 16);
    projectCopy(marker + 48, target->ataSerial, sizeof target->ataSerial);
    storeLittle32(marker + 68, ~crc32Update(UINT32_MAX, marker, 68));
}

static int writeProjectPartition(Target target, const InstallationGuids *guids, uint8_t *buffer, uint8_t *readBack)
{
    buildProjectReserved(buffer, &target, guids);
    if (!transferBlock(target, projectStartLba, projectReservedSectors * sectorBytes, buffer, readBack))
        return 0;

    projectZero(buffer, chunkBytes);
    for (unsigned copy = 0; copy < projectFatCopies; ++copy) {
        const uint64_t fatLba = projectStartLba + projectReservedSectors + copy * projectFatSectors;
        storeLittle32(buffer, UINT32_C(0x0ffffff8));
        storeLittle32(buffer + 4, UINT32_C(0x0fffffff));
        storeLittle32(buffer + 8, UINT32_C(0x0fffffff));
        if (!transferBlock(target, fatLba, chunkBytes, buffer, readBack))
            return 0;
        projectZero(buffer, 12);
        for (unsigned offset = chunkBytes / sectorBytes; offset < projectFatSectors; offset += chunkBytes / sectorBytes) {
            EfiSize remaining = (projectFatSectors - offset) * sectorBytes;
            EfiSize length = remaining < chunkBytes ? remaining : chunkBytes;
            if (!transferBlock(target, fatLba + offset, length, buffer, readBack))
                return 0;
        }
    }

    projectCopy(buffer, projectFatLabel, sizeof projectFatLabel - 1);
    buffer[11] = 0x08; /* FAT directory attribute for the volume label. */
    return transferBlock(target, projectDataLba, sectorBytes, buffer, readBack);
}

#endif
