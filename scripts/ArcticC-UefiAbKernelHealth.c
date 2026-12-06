/* Appended to the AHCI module in the isolated A/B test build only. */
enum
{
    AbHealthQ35 = 0x29c08086u,
    AbHealthSataBdf = (31u << 3) | 2u,
    AbHealthSataLba = 64,
    AbHealthWrite = 0x35,
    AbHealthFlush = 0xea,
    AbHealthDiskBytes = 64 * 1024 * 1024,
    AbHealthSectorBytes = 512,
    AbHealthWatchdogId = 0x25ab8086u,
    AbHealthWatchdogControl = 0x68,
    AbHealthWatchdogEnable = 2,
    AbHealthWatchdogLock = 1,
    AbStageDescriptorLba = 98304,
    AbStagePayloadLba = AbStageDescriptorLba + 1,
    AbStageMinBytes = 4096,
    AbStageMaxBytes = 8 * 1024 * 1024,
    AbStageLastLba = AbStagePayloadLba + AbStageMaxBytes / AbHealthSectorBytes - 1,
    AbStageSectorBatch = AhciMaxSectorBytes / AbHealthSectorBytes,
    AbStageLastDiskLba = AbHealthDiskBytes / AbHealthSectorBytes - 1,
    AbStageGptTableSectors = 32,
    AbStageBackupGpt = AbStageLastDiskLba - AbStageGptTableSectors,
    AbStageHeaderCrcOffset = 60,
    AbHealthInvalidPhase = 3,
    AbHealthSkipped = 3,
    AbStageSaved = 1, AbStageFailed = 0, AbStageUnsupported = -1, AbStageProtected = -2,
};

typedef struct AbStageImage
{
    const unsigned char *data;
    unsigned size;
    const unsigned char *sha256;
} AbStageImage;

static const unsigned char abStageMagic[] = "ARCTICC AB UP V1";

static void ab_health_log(const char *text)
{
    for (; *text; ++text)
    {
        unsigned char status;
        unsigned remaining = 100000;
        do
        {
            __asm__ volatile ("inb %w1, %0" : "=a"(status) : "d"((unsigned short)0x3fd));
        } while (!(status & 0x20) && --remaining);
        if (!remaining)
            return;
        __asm__ volatile ("outb %0, %w1" : : "a"((unsigned char)*text), "d"((unsigned short)0x3f8));
    }
}

static int ab_health_bytes_equal(const unsigned char *a, const unsigned char *b, unsigned size)
{
    for (unsigned index = 0; index < size; ++index)
        if (a[index] != b[index])
            return 0;
    return 1;
}

static void ab_health_write_u32(unsigned char *bytes, unsigned value)
{
    for (unsigned index = 0; index < 4; ++index)
        bytes[index] = (unsigned char)(value >> (index * 8));
}

static int ab_bytes_zero(const unsigned char *bytes, unsigned size)
{
    for (unsigned index = 0; index < size; ++index)
        if (bytes[index])
            return 0;
    return 1;
}

static unsigned ab_health_record_phase(const unsigned char *record)
{
    static const unsigned char magic[] = "ARCTICC AB OK V1";
    unsigned phase = ar9565_platform_read_le32(record + 16);
    if (!ab_health_bytes_equal(record, magic, sizeof(magic) - 1) || phase > 2 ||
        ar9565_platform_read_le32(record + 20) != ~phase ||
        ar9565_platform_read_le32(record + 40) != ahci_crc32(record, 40) ||
        ab_bytes_zero(record + 24, 16) || !ab_bytes_zero(record + 44, AbHealthSectorBytes - 44))
        return AbHealthInvalidPhase;
    return phase;
}

static int ab_health_disk_identity(unsigned port, unsigned bus)
{
    if (!ahci_read_command(port, bus, AhciIdentifyDevice, AbHealthSectorBytes))
        return 0;
    BootAhciProbe probe;
    static const char model[] = "QEMU HARDDISK";
    static const char serial[] = "ARCTICC-UEFI-TEST";
    if (!ahci_identify(&probe, bootAhciDma.buffer) || probe.bytes != AbHealthDiskBytes ||
        probe.sectorBytes != AbHealthSectorBytes ||
        !ab_health_bytes_equal((const unsigned char *)probe.model, (const unsigned char *)model, sizeof(model)))
        return 0;
    for (unsigned index = 0; index < 20; ++index)
    {
        unsigned char expected = index < sizeof(serial) - 1 ? (unsigned char)serial[index] : ' ';
        if (bootAhciDma.buffer[20 + (index ^ 1u)] != expected)
            return 0;
    }
    return 1;
}

/* Raw writes are confined to the health mailbox and the reserved B download area. */
static int ab_disk_command(unsigned port, unsigned bus, unsigned command, unsigned lba, unsigned sectors)
{
    const int data = command != AbHealthFlush;
    const int write = command == AbHealthWrite;
    const unsigned bytes = sectors * AbHealthSectorBytes;
    if (data && ((!write && command != AhciReadDmaExt) || !sectors || sectors > AbStageSectorBatch ||
        lba > AbStageLastDiskLba - (sectors - 1)))
        return 0;
    if (write && !(lba == AbHealthSataLba && sectors == 1) &&
        (lba < AbStageDescriptorLba || lba > AbStageLastLba - (sectors - 1)))
        return 0;

    const unsigned running = AhciSt | AhciCr | AhciFre | AhciFr;
    if ((ahci_read(port, AhciCmd) & (running | AhciClo)) != running || ahci_read(port, AhciIe) != 0 ||
        !ahci_port_addresses_match(port, bus, 0, bus + __builtin_offsetof(AhciDmaMemory, receivedFis), 0) ||
        !ahci_port_commands_idle(port) || !ahci_wait_clear(port, AhciTfd, AhciTfdBusy))
        return 0;

    AhciDmaMemory *dma = &bootAhciDma;
    ahci_clear_bytes(dma->commandFis, sizeof(dma->commandFis));
    dma->commandList[0] = 5 | (data ? 1u << 16 : 0) | (write ? 1u << 6 : 0);
    dma->commandList[1] = 0;
    dma->commandList[2] = bus + __builtin_offsetof(AhciDmaMemory, commandFis);
    dma->commandList[3] = 0;
    dma->prdt[0] = bus + __builtin_offsetof(AhciDmaMemory, buffer);
    dma->prdt[1] = dma->prdt[2] = 0;
    dma->prdt[3] = data ? bytes - 1 : 0;
    dma->commandFis[0] = 0x27;
    dma->commandFis[1] = 0x80;
    dma->commandFis[2] = (unsigned char)command;
    if (data)
    {
        dma->commandFis[4] = (unsigned char)lba;
        dma->commandFis[5] = (unsigned char)(lba >> 8);
        dma->commandFis[6] = (unsigned char)(lba >> 16);
        dma->commandFis[7] = 0x40;
        dma->commandFis[12] = (unsigned char)sectors;
        if (!write)
            ahci_clear_bytes(dma->buffer, bytes);
    }

    ar9565_platform_native_fence(0);
    ahci_write(port, AhciCi, 1);
    if (!ahci_wait_clear(port, AhciCi, 1))
        return 0;
    ar9565_platform_native_fence(0);
    return !(ahci_read(port, AhciIs) & AhciPortErrors) && !(ahci_read(port, AhciTfd) & (AhciTfdBusy | 1)) &&
        *(volatile unsigned *)&dma->commandList[1] == bytes;
}

static unsigned ab_health_commit(unsigned port, unsigned bus, int watchdog_running)
{
    if (!ab_health_disk_identity(port, bus))
    {
        ab_health_log("ARCTICC AB KERNEL HEALTH DISK ID REJECTED\r\n");
        return 0;
    }
    if (!ab_disk_command(port, bus, AhciReadDmaExt, AbHealthSataLba, 1))
    {
        ab_health_log("ARCTICC AB KERNEL HEALTH READ FAILED\r\n");
        return 0;
    }

    unsigned char *record = bootAhciDma.buffer;
    unsigned phase = ab_health_record_phase(record);
    if (phase == 2)
        return 2;
    if (!watchdog_running)
        return AbHealthSkipped;
    if (phase != 1)
    {
        ab_health_log("ARCTICC AB KERNEL HEALTH RECORD REJECTED\r\n");
        return 0;
    }

    ab_health_write_u32(record + 16, 2);
    ab_health_write_u32(record + 20, ~2u);
    ab_health_write_u32(record + 40, ahci_crc32(record, 40));
    unsigned char expected[AbHealthSectorBytes];
    for (unsigned index = 0; index < sizeof(expected); ++index)
        expected[index] = record[index];
    if (!ab_disk_command(port, bus, AbHealthWrite, AbHealthSataLba, 1) ||
        !ab_disk_command(port, bus, AbHealthFlush, 0, 0) ||
        !ab_disk_command(port, bus, AhciReadDmaExt, AbHealthSataLba, 1) ||
        !ab_health_bytes_equal(record, expected, sizeof(expected)))
    {
        ab_health_log("ARCTICC AB KERNEL HEALTH COMMIT FAILED\r\n");
        return 0;
    }
    return 1;
}

static int ab_stage_gpt_lba(const unsigned char *field, unsigned value)
{
    return ar9565_platform_read_le32(field) == value && !ar9565_platform_read_le32(field + 4);
}

static int ab_stage_gpt_table(unsigned port, unsigned bus, unsigned header_lba, unsigned table_lba, unsigned peer_lba)
{
    static const unsigned char esp_type[] = {
        0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11, 0xba, 0x4b, 0, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b,
    };
    unsigned char *bytes = bootAhciDma.buffer;
    if (!ab_disk_command(port, bus, AhciReadDmaExt, header_lba, 1) ||
        !ab_health_bytes_equal(bytes, (const unsigned char *)"EFI PART", 8) ||
        ar9565_platform_read_le32(bytes + 12) != 92 ||
        !ab_stage_gpt_lba(bytes + 24, header_lba) || !ab_stage_gpt_lba(bytes + 32, peer_lba) ||
        !ab_stage_gpt_lba(bytes + 40, 2 + AbStageGptTableSectors) ||
        !ab_stage_gpt_lba(bytes + 48, AbStageBackupGpt - 1) || !ab_stage_gpt_lba(bytes + 72, table_lba) ||
        ar9565_platform_read_le32(bytes + 80) != 128 || ar9565_platform_read_le32(bytes + 84) != 128)
        return 0;
    unsigned checksum = ar9565_platform_read_le32(bytes + 16);
    ab_health_write_u32(bytes + 16, 0);
    if (checksum != ahci_crc32(bytes, 92))
        return 0;

    for (unsigned index = 0; index < AbStageGptTableSectors; index += AbStageSectorBatch)
    {
        if (!ab_disk_command(port, bus, AhciReadDmaExt, table_lba + index, AbStageSectorBatch))
            return 0;
        unsigned required_zero = 0;
        if (!index)
        {
            if (!ab_health_bytes_equal(bytes, esp_type, sizeof(esp_type)) ||
                !ab_stage_gpt_lba(bytes + 32, 2048) || !ab_stage_gpt_lba(bytes + 40, AbStageDescriptorLba - 1))
                return 0;
            required_zero = 128;
        }
        if (!ab_bytes_zero(bytes + required_zero, AhciMaxSectorBytes - required_zero))
            return 0;
    }
    return 1;
}

static int ab_stage_descriptor_valid(const unsigned char *bytes)
{
    unsigned size = ar9565_platform_read_le32(bytes + 16);
    return ab_health_bytes_equal(bytes, abStageMagic, sizeof(abStageMagic) - 1) &&
        size >= AbStageMinBytes && size <= AbStageMaxBytes && ar9565_platform_read_le32(bytes + 20) == ~size &&
        !ab_bytes_zero(bytes + 28, 16) &&
        ar9565_platform_read_le32(bytes + AbStageHeaderCrcOffset) == ahci_crc32(bytes, AbStageHeaderCrcOffset) &&
        ab_bytes_zero(bytes + AbStageHeaderCrcOffset + 4, AbHealthSectorBytes - AbStageHeaderCrcOffset - 4);
}

static int ab_stage_transfer(unsigned port, unsigned bus, const AbStageImage *image, int write)
{
    unsigned char *buffer = bootAhciDma.buffer;
    for (unsigned offset = 0; offset < image->size; offset += AhciMaxSectorBytes)
    {
        unsigned lba = AbStagePayloadLba + offset / AbHealthSectorBytes;
        unsigned remaining = image->size - offset;
        unsigned length = remaining < AhciMaxSectorBytes ? remaining : AhciMaxSectorBytes;
        unsigned sectors = (length + AbHealthSectorBytes - 1) / AbHealthSectorBytes;
        unsigned padding = sectors * AbHealthSectorBytes - length;
        if (write)
        {
            for (unsigned index = 0; index < length; ++index)
                buffer[index] = image->data[offset + index];
            ahci_clear_bytes(buffer + length, padding);
            if (!ab_disk_command(port, bus, AbHealthWrite, lba, sectors))
                return 0;
        }
        else if (!ab_disk_command(port, bus, AhciReadDmaExt, lba, sectors) ||
            !ab_health_bytes_equal(buffer, image->data + offset, length) || !ab_bytes_zero(buffer + length, padding))
            return 0;
    }
    return 1;
}

static int ab_stage_commit(unsigned port, unsigned bus, const AbStageImage *image)
{
    if (!ab_health_disk_identity(port, bus) || !ab_stage_gpt_table(port, bus, 1, 2, AbStageLastDiskLba) ||
        !ab_stage_gpt_table(port, bus, AbStageLastDiskLba, AbStageBackupGpt, 1))
        return AbStageUnsupported;

    unsigned char *buffer = bootAhciDma.buffer;
    if (!ab_disk_command(port, bus, AhciReadDmaExt, AbHealthSataLba, 1))
        return AbStageFailed;
    unsigned phase = ab_bytes_zero(buffer, AbHealthSectorBytes) ? 0 : ab_health_record_phase(buffer);
    unsigned char previous_nonce[16];
    for (unsigned index = 0; index < sizeof(previous_nonce); ++index)
        previous_nonce[index] = buffer[24 + index];
    if (phase > 1 || (phase == 1 && ab_health_bytes_equal(previous_nonce, image->sha256, sizeof(previous_nonce))))
        return AbStageProtected;

    if (!ab_disk_command(port, bus, AhciReadDmaExt, AbStageDescriptorLba, 1))
        return AbStageFailed;
    if (ab_stage_descriptor_valid(buffer) &&
        (phase != 1 || !ab_health_bytes_equal(previous_nonce, buffer + 28, sizeof(previous_nonce))))
        return AbStageProtected;

    /* Invalidate the previous descriptor before overwriting any old payload. */
    if (!ab_bytes_zero(buffer, AbHealthSectorBytes))
    {
        ahci_clear_bytes(buffer, AbHealthSectorBytes);
        if (!ab_disk_command(port, bus, AbHealthWrite, AbStageDescriptorLba, 1) ||
            !ab_disk_command(port, bus, AbHealthFlush, 0, 0))
            return AbStageFailed;
    }

    if (!ab_stage_transfer(port, bus, image, 1) || !ab_disk_command(port, bus, AbHealthFlush, 0, 0) ||
        !ab_stage_transfer(port, bus, image, 0))
        return AbStageFailed;

    unsigned char descriptor[AbHealthSectorBytes] = {0};
    for (unsigned index = 0; index < sizeof(abStageMagic) - 1; ++index)
        descriptor[index] = abStageMagic[index];
    ab_health_write_u32(descriptor + 16, image->size);
    ab_health_write_u32(descriptor + 20, ~image->size);
    ab_health_write_u32(descriptor + 24, ahci_crc32(image->data, image->size));
    for (unsigned index = 0; index < 32; ++index)
        descriptor[28 + index] = image->sha256[index];
    ab_health_write_u32(descriptor + AbStageHeaderCrcOffset, ahci_crc32(descriptor, AbStageHeaderCrcOffset));
    for (unsigned index = 0; index < sizeof(descriptor); ++index)
        buffer[index] = descriptor[index];
    if (!ab_disk_command(port, bus, AbHealthWrite, AbStageDescriptorLba, 1) ||
        !ab_disk_command(port, bus, AbHealthFlush, 0, 0) ||
        !ab_disk_command(port, bus, AhciReadDmaExt, AbStageDescriptorLba, 1) ||
        !ab_health_bytes_equal(buffer, descriptor, sizeof(descriptor)))
        return AbStageFailed;
    return AbStageSaved;
}

static int ab_disk_transaction(unsigned bus, int watchdog_running, const AbStageImage *image)
{
    const unsigned bdf = AbHealthSataBdf;
    if (boot_pci_read(bdf, PCI_ID) != AhciIch9 || boot_pci_read(bdf, PCI_SUBSYSTEM) != AhciQemuSubsystem ||
        boot_pci_read(bdf, PCI_CLASS_REVISION) >> 8 != AhciClass)
        return image ? AbStageUnsupported : 0;
    unsigned base = boot_pci_read(bdf, AhciBarOffset);
    unsigned pci_command = boot_pci_read(bdf, PCI_COMMAND);
    if (base < 0x80000000u || (base & (AhciBarBytes - 1)) ||
        (pci_command & PCI_CMD_MEMORY) == 0 || !ahci_pci_interrupts_disabled(bdf, pci_command) ||
        (ahci_read(base, AhciGhc) & (AhciEnable | AhciHostReset)) != AhciEnable)
        return 0;

    const unsigned port = base + AhciPortStart;
    unsigned ports = ahci_read(base, AhciPi);
    if ((ports & ~0x3fu) || !(ports & 1) || (ahci_read(port, AhciSsts) & 0xf0f) != 0x103 ||
        ahci_read(port, AhciSig) != AhciAtaSignature)
        return 0;
    for (unsigned index = 1; index < 6; ++index)
    {
        const unsigned peer = port + AhciPortStride * index;
        if ((ports & (1u << index)) && ((ahci_read(peer, AhciSsts) & 15u) || !ahci_port_commands_idle(peer)))
            return 0;
    }

    const unsigned running = AhciSt | AhciCr | AhciFre | AhciFr;
    unsigned command = ahci_read(port, AhciCmd);
    unsigned prior_list = ahci_read(port, AhciClb), prior_list_high = ahci_read(port, AhciClbu);
    unsigned prior_fis = ahci_read(port, AhciFb), prior_fis_high = ahci_read(port, AhciFbu);
    unsigned short masked = (unsigned short)(pci_command | PCI_CMD_MASK_INTX);
    unsigned short stopped = (unsigned short)(masked & ~PCI_CMD_MASTER);
    if ((command & (AhciClo | AhciPortMultiplier | AhciInternalPortMask)) || !ahci_port_commands_idle(port) ||
        !ahci_wait_clear(port, AhciTfd, AhciTfdBusy) || !ahci_set_pci_command(bdf, masked))
        return 0;
    ahci_write(port, AhciIe, 0);
    if (!ahci_stop_port(port) || !ahci_set_pci_command(bdf, stopped))
        return 0;

    ahci_clear_bytes(&bootAhciDma, sizeof(bootAhciDma));
    int result = 0;
    if (ahci_set_port_addresses(port, bus, 0, bus + __builtin_offsetof(AhciDmaMemory, receivedFis), 0) &&
        ahci_set_pci_command(bdf, (unsigned short)(masked | PCI_CMD_MASTER)) &&
        ahci_start_port(port, (command & ~running) | AhciFre | AhciSt))
    {
        ahci_write(port, AhciIs, ahci_read(port, AhciIs));
        result = image ? ab_stage_commit(port, bus, image) : (int)ab_health_commit(port, bus, watchdog_running);
    }

    int engine_stopped = ahci_stop_port(port);
    int dma_disabled = ahci_set_pci_command(bdf, stopped);
    if (!engine_stopped || !dma_disabled ||
        !ahci_set_port_addresses(port, prior_list, prior_list_high, prior_fis, prior_fis_high))
    {
        bootAhciQuarantined = 1;
        return 0;
    }
    return result;
}

static unsigned char ab_health_watchdog_control(unsigned bdf)
{
    unsigned config = 0x80000000u | (bdf << 8) | AbHealthWatchdogControl;
    unsigned short port = PCI_CONFIG_ADDRESS;
    /* The emulated i6300esb exposes the lock/enable register on byte reads. */
    __asm__ volatile ("pushfl\n\tcli\n\toutl %%eax, %%dx\n\taddw $4, %%dx\n\tinb %%dx, %%al\n\tpopfl"
        : "+a"(config), "+d"(port) : : "cc", "memory");
    return (unsigned char)config;
}

static int ab_health_disarm_watchdog(unsigned bdf)
{
    unsigned current = ab_health_watchdog_control(bdf);
    if (current & AbHealthWatchdogLock)
        return 0;
    unsigned config = 0x80000000u | (bdf << 8) | AbHealthWatchdogControl;
    unsigned short port = PCI_CONFIG_ADDRESS;
    unsigned char control = (unsigned char)(current & ~AbHealthWatchdogEnable);
    __asm__ volatile ("pushfl\n\tcli\n\toutl %%eax, %%dx\n\taddw $4, %%dx\n\tmovb %%cl, %%al\n\toutb %%al, %%dx\n\tpopfl"
        : "+a"(config), "+d"(port) : "c"(control) : "cc", "memory");
    return (ab_health_watchdog_control(bdf) & AbHealthWatchdogEnable) == 0;
}

static unsigned ab_qemu_disk_bus(void)
{
    if (bootAhciQuarantined || !boot_terminal_reference_qemu() || boot_pci_read(0, PCI_ID) != AbHealthQ35)
        return 0;
    unsigned cr0;
    __asm__ volatile ("movl %%cr0, %0" : "=r"(cr0));
    unsigned bus = (unsigned)(__UINTPTR_TYPE__)&bootAhciDma;
    AhciQemuAcpi memory;
    if ((cr0 & (1u << 31)) || (bus & 1023u) || bus < 0x100000u ||
        bus > ~0u - sizeof(bootAhciDma) || !ahci_qemu_raw_map(&memory) ||
        !ahci_qemu_acpi_range(memory.rawMap, memory.rawBytes, bus, bus + sizeof(bootAhciDma), 0))
        return 0;
    return bus;
}

static unsigned ab_find_watchdog(void)
{
    unsigned watchdog = 0;
    for (unsigned bdf = 1; bdf < 256; ++bdf)
    {
        if (boot_pci_read(bdf, PCI_ID) != AbHealthWatchdogId)
            continue;
        if (watchdog)
            return 0;
        watchdog = bdf;
    }
    return watchdog;
}

static int arcticc_ab_stage_download(const unsigned char *data, unsigned size, const unsigned char *sha256)
{
    unsigned bus = ab_qemu_disk_bus();
    if (!bus)
        return AbStageUnsupported;
    unsigned watchdog = ab_find_watchdog();
    if (!watchdog)
        return AbStageUnsupported;
    unsigned control = ab_health_watchdog_control(watchdog);
    if (control & (AbHealthWatchdogEnable | AbHealthWatchdogLock))
        return AbStageProtected;
    if (!data || !sha256 || size < AbStageMinBytes || size > AbStageMaxBytes || ab_bytes_zero(sha256, 16))
        return AbStageFailed;

    const AbStageImage image = {data, size, sha256};
    return ab_disk_transaction(bus, 0, &image);
}

void arcticc_ab_kernel_health(void) __asm__("arcticc_ab_kernel_health");

void arcticc_ab_kernel_health(void)
{
    unsigned bus = ab_qemu_disk_bus();
    if (!bus)
        return;
    unsigned watchdog = ab_find_watchdog();
    if (!watchdog)
        return;
    unsigned control = ab_health_watchdog_control(watchdog);
    if (control & AbHealthWatchdogLock)
        return;

    int result = ab_disk_transaction(bus, (control & AbHealthWatchdogEnable) != 0, 0);
    if (result == AbHealthSkipped)
        return;
    if (result && ab_health_disarm_watchdog(watchdog))
        ab_health_log(result == 1 ? "ARCTICC AB KERNEL HEALTH COMMITTED\r\n" :
            "ARCTICC AB KERNEL HEALTH ALREADY COMMITTED\r\n");
    else
        ab_health_log("ARCTICC AB KERNEL HEALTH FAILED\r\n");
}
