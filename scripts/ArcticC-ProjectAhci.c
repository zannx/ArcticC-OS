/* Appended to the existing AHCI module for the dedicated project volume. */
enum
{
    ProjectSectorBytes = 512,
    ProjectSectorBatch = AhciMaxSectorBytes / ProjectSectorBytes,
    ProjectFirstLba = 131072,
    ProjectSectors = 262144,
    ProjectMinimumDiskSectors = 524288,
    ProjectMarkerSector = 2,
    ProjectGptHeaderBytes = 92,
    ProjectGptEntries = 128,
    ProjectGptEntryBytes = 128,
    ProjectGptTableSectors = 32,
    ProjectQ35 = 0x29c08086u,
    ProjectWriteDma = 0x35,
    ProjectFlush = 0xea,
};

typedef struct ProjectDisk
{
    unsigned port, bus, capacity;
    unsigned char serial[20];
    int qemuFixture;
} ProjectDisk;

typedef struct ProjectGpt
{
    unsigned entriesCrc;
    unsigned char diskId[16], espId[16], projectId[16];
    int installedAb;
} ProjectGpt;

static int project_equal(const unsigned char *a, const unsigned char *b, unsigned bytes)
{
    while (bytes--)
        if (*a++ != *b++)
            return 0;
    return 1;
}

static int project_zero(const unsigned char *value, unsigned bytes)
{
    while (bytes--)
        if (*value++)
            return 0;
    return 1;
}

static void project_copy(unsigned char *target, const unsigned char *source, unsigned bytes)
{
    while (bytes--)
        *target++ = *source++;
}

static int project_gpt_lba(const unsigned char *field, unsigned lba)
{
    return ar9565_platform_read_le32(field) == lba && !ar9565_platform_read_le32(field + 4);
}

static int project_disk_command(const ProjectDisk *disk, unsigned command, unsigned lba, unsigned count)
{
    const int write = command == ProjectWriteDma;
    const int flush = command == ProjectFlush;
    if ((!write && !flush && command != AhciReadDmaExt) ||
        (flush && (count || lba)) || (!flush && (!count || count > ProjectSectorBatch ||
            count > disk->capacity || lba > disk->capacity - count)) ||
        (write && (lba < ProjectFirstLba || lba > ProjectFirstLba + ProjectSectors - count)))
        return 0;

    const unsigned port = disk->port, bus = disk->bus;
    const unsigned running = AhciSt | AhciCr | AhciFre | AhciFr;
    if ((ahci_read(port, AhciCmd) & (running | AhciClo)) != running || ahci_read(port, AhciIe) ||
        !ahci_port_addresses_match(port, bus, 0, bus + __builtin_offsetof(AhciDmaMemory, receivedFis), 0) ||
        !ahci_port_commands_idle(port) || !ahci_wait_clear(port, AhciTfd, AhciTfdBusy))
        return 0;

    AhciDmaMemory *dma = &bootAhciDma;
    const unsigned bytes = count * ProjectSectorBytes;
    ahci_clear_bytes(dma->commandFis, sizeof(dma->commandFis));
    dma->commandList[0] = 5 | (flush ? 0 : 1u << 16) | (write ? 1u << 6 : 0);
    dma->commandList[1] = 0;
    dma->commandList[2] = bus + __builtin_offsetof(AhciDmaMemory, commandFis);
    dma->commandList[3] = 0;
    dma->prdt[0] = bus + __builtin_offsetof(AhciDmaMemory, buffer);
    dma->prdt[1] = dma->prdt[2] = 0;
    dma->prdt[3] = flush ? 0 : bytes - 1;
    dma->commandFis[0] = 0x27;
    dma->commandFis[1] = 0x80;
    dma->commandFis[2] = (unsigned char)command;
    if (!flush)
    {
        dma->commandFis[4] = (unsigned char)lba;
        dma->commandFis[5] = (unsigned char)(lba >> 8);
        dma->commandFis[6] = (unsigned char)(lba >> 16);
        dma->commandFis[7] = 0x40;
        dma->commandFis[8] = (unsigned char)(lba >> 24);
        dma->commandFis[12] = (unsigned char)count;
        if (!write)
            ahci_clear_bytes(dma->buffer, bytes);
    }

    ar9565_platform_native_fence(0);
    ahci_write(port, AhciCi, 1);
    if (!ahci_wait_clear(port, AhciCi, 1) || !ahci_wait_clear(port, AhciTfd, AhciTfdBusy))
        return 0;
    ar9565_platform_native_fence(0);
    return !(ahci_read(port, AhciIs) & AhciPortErrors) && !(ahci_read(port, AhciTfd) & (AhciTfdBusy | 1)) &&
        *(volatile unsigned *)&dma->commandList[1] == bytes;
}

static int project_disk_identity(ProjectDisk *disk)
{
    BootAhciProbe probe;
    const unsigned char *identify = bootAhciDma.buffer;
    static const unsigned char qemuModel[] = "QEMU HARDDISK";
    static const unsigned char qemuSerial[] = "ARCTICC-PROJECT-QEMU";
    _Static_assert(sizeof(qemuSerial) == sizeof(disk->serial) + 1, "ATA serial length");
    if (!ahci_read_command(disk->port, disk->bus, AhciIdentifyDevice, ProjectSectorBytes) ||
        !ahci_identify(&probe, identify) || probe.sectorBytes != ProjectSectorBytes ||
        !(ahci_word(identify, 83) & (1u << 13))) /* ATA FLUSH CACHE EXT */
        return 0;
    const unsigned long long capacity = probe.bytes >> 9;
    if (capacity < ProjectMinimumDiskSectors || capacity > ~0u)
        return 0;
    disk->capacity = (unsigned)capacity;

    int nonblank = 0;
    for (unsigned index = 0; index < sizeof(disk->serial); ++index)
    {
        unsigned char ch = identify[20 + (index ^ 1u)];
        if (ch < 32 || ch > 126)
            return 0;
        disk->serial[index] = ch;
        nonblank |= ch != ' ';
    }
    disk->qemuFixture = project_equal((const unsigned char *)probe.model, qemuModel, sizeof(qemuModel)) &&
        project_equal(disk->serial, qemuSerial, sizeof(disk->serial));
    return nonblank;
}

static int project_name_matches(const unsigned char *name)
{
    static const unsigned char nameAscii[] = "ArcticC Project";
    for (unsigned index = 0; index < sizeof(nameAscii) - 1; ++index)
        if (name[2 * index] != nameAscii[index] || name[2 * index + 1])
            return 0;
    return project_zero(name + 2 * (sizeof(nameAscii) - 1), 72 - 2 * (sizeof(nameAscii) - 1));
}

static unsigned project_crc_update(unsigned crc, const unsigned char *buffer, unsigned bytes)
{
    while (bytes--)
    {
        crc ^= *buffer++;
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((0u - (crc & 1u)) & 0xedb88320u);
    }
    return crc;
}

static int project_read_gpt(const ProjectDisk *disk, unsigned header, unsigned peer, unsigned table, ProjectGpt *gpt)
{
    static const unsigned char espType[] = {
        0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11, 0xba, 0x4b, 0, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b,
    };
    static const unsigned char dataType[] = {
        0xa2, 0xa0, 0xd0, 0xeb, 0xe5, 0xb9, 0x33, 0x44, 0x87, 0xc0, 0x68, 0xb6, 0xb7, 0x26, 0x99, 0xc7,
    };
    static const unsigned char healthType[] = ARCTICC_INSTALLED_AB_HEALTH_TYPE;
    static const unsigned char releaseType[] = ARCTICC_INSTALLED_AB_RELEASE_TYPE;
    unsigned char *bytes = bootAhciDma.buffer;
    if (!project_disk_command(disk, AhciReadDmaExt, header, 1) ||
        !project_equal(bytes, (const unsigned char *)"EFI PART", 8) ||
        ar9565_platform_read_le32(bytes + 8) != 0x00010000u ||
        ar9565_platform_read_le32(bytes + 12) != ProjectGptHeaderBytes ||
        !project_zero(bytes + 20, 4) || !project_gpt_lba(bytes + 24, header) || !project_gpt_lba(bytes + 32, peer) ||
        !project_gpt_lba(bytes + 40, 2 + ProjectGptTableSectors) ||
        !project_gpt_lba(bytes + 48, disk->capacity - ProjectGptTableSectors - 2) ||
        project_zero(bytes + 56, 16) || !project_gpt_lba(bytes + 72, table) ||
        ar9565_platform_read_le32(bytes + 80) != ProjectGptEntries ||
        ar9565_platform_read_le32(bytes + 84) != ProjectGptEntryBytes)
        return 0;
    unsigned headerCrc = ar9565_platform_read_le32(bytes + 16);
    ahci_clear_bytes(bytes + 16, 4);
    if (headerCrc != ahci_crc32(bytes, ProjectGptHeaderBytes))
        return 0;
    gpt->entriesCrc = ar9565_platform_read_le32(bytes + 88);
    project_copy(gpt->diskId, bytes + 56, sizeof(gpt->diskId));

    unsigned esp = 0, project = 0, health = 0, release = 0, checksum = ~0u;
    unsigned indexes = 0;
    unsigned espEnd = 0;
    for (unsigned lba = table; lba < table + ProjectGptTableSectors; lba += ProjectSectorBatch)
    {
        if (!project_disk_command(disk, AhciReadDmaExt, lba, ProjectSectorBatch))
            return 0;
        checksum = project_crc_update(checksum, bytes, AhciMaxSectorBytes);
        for (unsigned offset = 0; offset < AhciMaxSectorBytes; offset += ProjectGptEntryBytes)
        {
            const unsigned char *entry = bytes + offset;
            unsigned index = ((lba - table) * ProjectSectorBytes + offset) / ProjectGptEntryBytes;
            if (project_zero(entry, 16))
                continue;
            if (project_zero(entry + 16, 16) || project_equal(entry + 16, gpt->diskId, 16))
                return 0;
            if (project_equal(entry, espType, sizeof(espType)))
            {
                unsigned end = ar9565_platform_read_le32(entry + 40);
                if (esp++ || !project_gpt_lba(entry + 32, 2048) || !project_gpt_lba(entry + 40, end) ||
                    end < 2048 || end >= ProjectFirstLba)
                    return 0;
                espEnd = end;
                indexes |= index == 0 ? 1u : 0u;
                project_copy(gpt->espId, entry + 16, sizeof(gpt->espId));
            }
            else if (project_equal(entry, dataType, sizeof(dataType)))
            {
                if (project++ || !project_name_matches(entry + 56) ||
                    !project_gpt_lba(entry + 32, ProjectFirstLba) ||
                    !project_gpt_lba(entry + 40, ProjectFirstLba + ProjectSectors - 1) || !project_zero(entry + 48, 8))
                    return 0;
                indexes |= index == 1 ? 2u : 0u;
                project_copy(gpt->projectId, entry + 16, sizeof(gpt->projectId));
            }
            else if (project_equal(entry, healthType, sizeof(healthType)))
            {
                if (health++ || index != ArcticcInstalledAbHealthPartitionIndex ||
                    !project_gpt_lba(entry + 32, ArcticcInstalledAbHealthLba) ||
                    !project_gpt_lba(entry + 40, ArcticcInstalledAbIdentityLba))
                    return 0;
            }
            else if (project_equal(entry, releaseType, sizeof(releaseType)))
            {
                if (release++ || index != ArcticcInstalledAbReleasePartitionIndex ||
                    !project_gpt_lba(entry + 32, ArcticcInstalledAbReleaseLba) ||
                    !project_gpt_lba(entry + 40, ArcticcInstalledAbReleaseLast))
                    return 0;
            }
            else
                return 0;
        }
    }
    gpt->installedAb = health == 1 && release == 1 && indexes == 3 && espEnd == ArcticcInstalledAbReleaseLba - 1;
    return esp == 1 && project == 1 && ((!health && !release) || gpt->installedAb) &&
        !project_equal(gpt->espId, gpt->projectId, sizeof(gpt->espId)) &&
        ~checksum == gpt->entriesCrc;
}

static int project_validate_gpt(const ProjectDisk *disk, ProjectGpt *gpt)
{
    ProjectGpt backup;
    const unsigned end = disk->capacity - 1;
    return project_disk_command(disk, AhciReadDmaExt, 0, 1) &&
        bootAhciDma.buffer[450] == 0xee && ahci_word(bootAhciDma.buffer, 255) == 0xaa55u &&
        ar9565_platform_read_le32(bootAhciDma.buffer + 454) == 1u &&
        ar9565_platform_read_le32(bootAhciDma.buffer + 458) == end &&
        project_zero(bootAhciDma.buffer + 462, 3 * 16) &&
        project_read_gpt(disk, 1, end, 2, gpt) &&
        project_read_gpt(disk, end, 1, end - ProjectGptTableSectors, &backup) &&
        gpt->entriesCrc == backup.entriesCrc && gpt->installedAb == backup.installedAb &&
        project_equal(gpt->diskId, backup.diskId, sizeof(gpt->diskId)) &&
        project_equal(gpt->espId, backup.espId, sizeof(gpt->espId)) &&
        project_equal(gpt->projectId, backup.projectId, sizeof(gpt->projectId));
}

static unsigned project_read_volume(const ProjectDisk *disk, const ProjectGpt *gpt)
{
    static const unsigned char markerMagic[16] = "ARCTICC PRJ V1";
    static const unsigned char fatLabel[] = "ARCTICCPRJ ";
    unsigned char *bytes = bootAhciDma.buffer;
    if (!project_disk_command(disk, AhciReadDmaExt, ProjectFirstLba + ProjectMarkerSector, 1) ||
        !project_equal(bytes, markerMagic, sizeof(markerMagic)) ||
        !project_equal(bytes + 16, gpt->diskId, sizeof(gpt->diskId)) ||
        !project_equal(bytes + 32, gpt->projectId, sizeof(gpt->projectId)) ||
        !project_equal(bytes + 48, disk->serial, sizeof(disk->serial)) ||
        ar9565_platform_read_le32(bytes + 68) != ahci_crc32(bytes, 68) || !project_zero(bytes + 72, 440) ||
        !project_disk_command(disk, AhciReadDmaExt, ProjectFirstLba, 1))
        return 0;

    unsigned sectorsPerCluster = bytes[13];
    unsigned reserved = bytes[14] | ((unsigned)bytes[15] << 8);
    unsigned fatSectors = ar9565_platform_read_le32(bytes + 36);
    if ((bytes[11] | ((unsigned)bytes[12] << 8)) != ProjectSectorBytes ||
        !sectorsPerCluster || sectorsPerCluster > 64 || (sectorsPerCluster & (sectorsPerCluster - 1)) ||
        reserved < 8 || bytes[16] != 2 || !project_zero(bytes + 17, 4) || !project_zero(bytes + 22, 2) ||
        ar9565_platform_read_le32(bytes + 32) != ProjectSectors || !fatSectors ||
        fatSectors >= (ProjectSectors - reserved) / 2 || !project_zero(bytes + 40, 4) ||
        ahci_word(bytes, 24) != 1 || ahci_word(bytes, 25) != 6 || ahci_word(bytes, 255) != 0xaa55u ||
        !project_equal(bytes + 71, fatLabel, sizeof(fatLabel) - 1))
        return 0;
    unsigned clusters = (ProjectSectors - reserved - 2 * fatSectors) / sectorsPerCluster;
    unsigned root = ar9565_platform_read_le32(bytes + 44);
    return clusters >= 65525 && root >= 2 && root < clusters + 2 && fatSectors * 128 >= clusters + 2 ? reserved : 0;
}

static int project_transfer(const ProjectDisk *disk, unsigned lba, unsigned count, unsigned char *buffer, int write)
{
    unsigned end = lba + count;
    while (lba < end)
    {
        unsigned batch = end - lba < ProjectSectorBatch ? end - lba : ProjectSectorBatch;
        unsigned bytes = batch * ProjectSectorBytes;
        if (write)
            project_copy(bootAhciDma.buffer, buffer, bytes);
        if (!project_disk_command(disk, write ? ProjectWriteDma : AhciReadDmaExt, ProjectFirstLba + lba, batch))
            return 0;
        if (!write)
            project_copy(buffer, bootAhciDma.buffer, bytes);
        lba += batch;
        buffer += bytes;
    }
    return 1;
}

static int project_verify_write(const ProjectDisk *disk, unsigned lba, unsigned count, const unsigned char *buffer)
{
    if (!project_disk_command(disk, ProjectFlush, 0, 0))
        return 0;
    unsigned end = lba + count;
    while (lba < end)
    {
        unsigned batch = end - lba < ProjectSectorBatch ? end - lba : ProjectSectorBatch;
        if (!project_disk_command(disk, AhciReadDmaExt, ProjectFirstLba + lba, batch) ||
            !project_equal(bootAhciDma.buffer, buffer, batch * ProjectSectorBytes))
            return 0;
        lba += batch;
        buffer += batch * ProjectSectorBytes;
    }
    return 1;
}

static unsigned project_dma_bus(const BootPciDevice *device, unsigned bar, int qemu)
{
    unsigned bus;
    if (!qemu)
        return ar9565_platform_native_memory(bar, AhciBarBytes, 0) &&
            ar9565_platform_native_uncached(bar, AhciBarBytes) &&
            ahci_identity(device, 0) == Ar9565DmaProofVerified &&
            ar9565_platform_native_map(0, &bootAhciDma, sizeof(bootAhciDma), &bus) && !(bus & 1023u) ? bus : 0;

    AhciQemuAcpi memory;
    unsigned cr0;
    __asm__ volatile ("movl %%cr0, %0" : "=r"(cr0));
    bus = (unsigned)(__UINTPTR_TYPE__)&bootAhciDma;
    if ((cr0 & (1u << 31)) || boot_pci_read(0, PCI_ID) != ProjectQ35 || bar < 0x80000000u ||
        bus < 0x100000u || (bus & 1023u) || bus > ~0u - sizeof(bootAhciDma) ||
        !ahci_qemu_raw_map(&memory) ||
        !ahci_qemu_acpi_range(memory.rawMap, memory.rawBytes, bus, bus + sizeof(bootAhciDma), 0))
        return 0;
    return bus;
}

static int project_controller(BootPciDevice *controller, int qemu)
{
    BootPciDevice device;
    unsigned index = 0;
    int found = 0;
    while ((index = boot_pci_list(index, &device)) != 0)
    {
        if ((device.classRevision >> 8) != AhciClass)
            continue;
        if (found || (qemu ? (device.ids != AhciIch9 || device.subsystem != AhciQemuSubsystem ||
                device.address != ((31u << 3) | 2u)) : device.ids != AhciLynxPoint))
            return 0;
        *controller = device;
        found = 1;
    }
    return found;
}

static unsigned project_port(unsigned bar, int qemu)
{
    unsigned version = ahci_read(bar, AhciVersion);
    unsigned ports = ahci_read(bar, AhciPi);
    if ((ahci_read(bar, AhciGhc) & (AhciEnable | AhciHostReset)) != AhciEnable ||
        (version >> 16) != 1 || (version & 0xffffu) > 0x0301 || !ports || (ports & ~0x3fu) ||
        (version >= 0x00010200u && (ahci_read(bar, AhciCap2) & AhciHandoff) &&
            (ahci_read(bar, AhciBohc) & (AhciBiosOwns | AhciBiosBusy))))
        return 0;

    unsigned selected = 0;
    for (unsigned index = 0; index < 6; ++index)
    {
        if (!(ports & (1u << index)))
            continue;
        unsigned port = bar + AhciPortStart + index * AhciPortStride;
        unsigned status = ahci_read(port, AhciSsts);
        unsigned command = ahci_read(port, AhciCmd);
        if (status == ~0u || command == ~0u || !ahci_port_commands_idle(port))
            return 0;
        if (status & 15u)
        {
            if (selected || (qemu && index) || (status & 0xf0f) != 0x103 ||
                ahci_read(port, AhciSig) != AhciAtaSignature || (command & AhciInternalPortMask))
                return 0;
            selected = port;
        }
        else if (!qemu && (command & (AhciSt | AhciCr | AhciFre | AhciFr)))
            return 0;
    }
    return selected;
}

typedef int (*ProjectDiskOperation)(const ProjectDisk *, const ProjectGpt *, void *);

typedef struct ProjectIo
{
    unsigned lba, count;
    unsigned char *buffer;
    int write;
} ProjectIo;

static int project_operation(const ProjectDisk *disk, const ProjectGpt *gpt, void *argument)
{
    const ProjectIo *io = argument;
    unsigned reserved = project_read_volume(disk, gpt);
    if (!reserved)
        return 0;
    if (!io->count)
        return 1;
    /* Only the two FSInfo sectors are mutable in the FAT reserved region. */
    if (io->write && io->lba < reserved && (io->count != 1 || (io->lba != 1 && io->lba != 7)))
        return 0;
    return project_transfer(disk, io->lba, io->count, io->buffer, io->write) &&
        (!io->write || project_verify_write(disk, io->lba, io->count, io->buffer));
}

static int project_disk_transaction(ProjectDiskOperation operation, void *argument, int installedAb)
{
    if (bootAhciQuarantined || !boot_terminal_native_hardware())
        return 0;
    int qemu = boot_terminal_reference_qemu();
    BootPciDevice device;
    if (!project_controller(&device, qemu))
        return 0;
    const unsigned bdf = device.address;
    unsigned bar = boot_pci_read(bdf, AhciBarOffset);
    unsigned pci = boot_pci_read(bdf, PCI_COMMAND);
    if (pci == ~0u || !(pci & PCI_CMD_MEMORY) || (boot_pci_read(bdf, PCI_HEADER) & 0x007f0000u) ||
        bar < 0x01000000u || (bar & (AhciBarBytes - 1)) || !ahci_pci_interrupts_disabled(bdf, pci))
        return 0;
    unsigned bus = project_dma_bus(&device, bar, qemu);
    unsigned port = bus ? project_port(bar, qemu) : 0;
    if (!port)
        return 0;

    AhciPortState previous = {
        .clb = ahci_read(port, AhciClb), .clbu = ahci_read(port, AhciClbu),
        .fb = ahci_read(port, AhciFb), .fbu = ahci_read(port, AhciFbu),
        .command = ahci_read(port, AhciCmd), .events = ahci_read(port, AhciIs),
    };
    if ((previous.command & (AhciClo | AhciPortMultiplier | 0xf0000000u)) ||
        (previous.events & AhciPortErrors) || !ahci_wait_clear(port, AhciTfd, AhciTfdBusy))
        return 0;
    const unsigned short masked = (unsigned short)(pci | PCI_CMD_MASK_INTX);
    const unsigned short stopped = (unsigned short)(masked & ~PCI_CMD_MASTER);
    if (!ahci_set_pci_command(bdf, masked))
        return 0;
    ahci_write(port, AhciIe, 0);
    if (!ahci_stop_port(port) || !ahci_set_pci_command(bdf, stopped))
    {
        ahci_set_pci_command(bdf, stopped);
        bootAhciQuarantined = 1;
        return 0;
    }

    int result = 0;
    ahci_clear_bytes(&bootAhciDma, sizeof(bootAhciDma));
    if (ahci_set_port_addresses(port, bus, 0, bus + __builtin_offsetof(AhciDmaMemory, receivedFis), 0) &&
        ahci_set_pci_command(bdf, (unsigned short)(masked | PCI_CMD_MASTER)) &&
        ahci_start_port(port, (previous.command & ~(AhciSt | AhciCr | AhciFre | AhciFr)) | AhciFre | AhciSt))
    {
        ProjectDisk disk = {.port = port, .bus = bus};
        ProjectGpt gpt;
        if (project_disk_identity(&disk) && project_validate_gpt(&disk, &gpt) &&
            (!installedAb || gpt.installedAb) && (!qemu || gpt.installedAb || disk.qemuFixture))
            result = operation(&disk, &gpt, argument);
    }
    int engineStopped = ahci_stop_port(port);
    int dmaStopped = ahci_set_pci_command(bdf, stopped);
    if (!engineStopped || !dmaStopped ||
        !ahci_set_port_addresses(port, previous.clb, previous.clbu, previous.fb, previous.fbu))
    {
        bootAhciQuarantined = 1;
        return 0;
    }
    unsigned events = ahci_read(port, AhciIs);
    if (events != ~0u && (events & ~previous.events))
        ahci_write(port, AhciIs, events & ~previous.events);
    return result;
}

static int project_io(unsigned lba, unsigned count, unsigned char *buffer, int write)
{
    if (count > 128 || (count && (!buffer || lba >= ProjectSectors || count > ProjectSectors - lba)))
        return 0;
    ProjectIo request = {lba, count, buffer, write};
    return project_disk_transaction(project_operation, &request, 0);
}

unsigned arcticc_project_sectors(void) __asm__("arcticc_project_sectors");
int arcticc_project_read(unsigned lba, void *sectors, unsigned count) __asm__("arcticc_project_read");
int arcticc_project_write(unsigned lba, const void *sectors, unsigned count) __asm__("arcticc_project_write");

unsigned arcticc_project_sectors(void)
{
    return project_io(0, 0, 0, 0) ? ProjectSectors : 0;
}

int arcticc_project_read(unsigned lba, void *sectors, unsigned count)
{
    return count && project_io(lba, count, sectors, 0);
}

int arcticc_project_write(unsigned lba, const void *sectors, unsigned count)
{
    return count && project_io(lba, count, (unsigned char *)sectors, 1);
}
