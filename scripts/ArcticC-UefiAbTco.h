#ifndef ARCTICC_UEFI_AB_TCO_H
#define ARCTICC_UEFI_AB_TCO_H

#include <stdint.h>

/* Intel 8 Series PCH LPC/RCBA and TCO registers. Enable only on the target board's
 * LPC device ID, which identifies the Lynx Point-LP iTCO v2 register layout. */
enum {
    ArcticcTcoLpcAddress = 0x0000f800,
    ArcticcTcoAcpiBase = 0x40,
    ArcticcTcoAcpiControl = 0x44,
    ArcticcTcoAcpiDecode = 1 << 7,
    ArcticcTcoRcba = 0xf0,
    ArcticcTcoGeneralControl = 0x3410,
    ArcticcTcoNoReboot = 1 << 5,
    ArcticcTcoSmiEnable = 0x30,
    ArcticcTcoSmi = 1 << 13,
    ArcticcTcoOffset = 0x60,
    ArcticcTcoReload = 0x00,
    ArcticcTcoFirstStatus = 0x04,
    ArcticcTcoSecondStatus = 0x06,
    ArcticcTcoControl = 0x08,
    ArcticcTcoPolicy = 0x0a,
    ArcticcTcoTimer = 0x12,
    ArcticcTcoHalt = 1 << 11,
    ArcticcTcoFirstTimeout = 1 << 3,
    ArcticcTcoSecondTimeout = 1 << 1,
    ArcticcTcoBootStatus = 1 << 2,
    ArcticcTcoPolicyMask = 3 << 4,
    ArcticcTcoTicksMask = 0x3ff,
    /* A 0.6 second tick gives 30 seconds per timeout and up to 60 until reset. */
    ArcticcTcoTicks = 50
};

typedef struct {
    uint16_t base;
    uintptr_t gcs;
} ArcticcTco;

typedef struct {
    uint16_t timer;
    uint32_t smi;
    uint32_t gcs;
} ArcticcTcoSaved;

static inline uint16_t arcticc_tco_in16(uint16_t port)
{
    uint16_t value;
    __asm__ volatile("inw %1, %0" : "=a"(value) : "Nd"(port) : "memory");
    return value;
}

static inline uint32_t arcticc_tco_in32(uint16_t port)
{
    uint32_t value;
    __asm__ volatile("inl %1, %0" : "=a"(value) : "Nd"(port) : "memory");
    return value;
}

static inline void arcticc_tco_out16(uint16_t port, uint16_t value)
{
    __asm__ volatile("outw %0, %1" : : "a"(value), "Nd"(port) : "memory");
}

static inline void arcticc_tco_out32(uint16_t port, uint32_t value)
{
    __asm__ volatile("outl %0, %1" : : "a"(value), "Nd"(port) : "memory");
}

static inline uint32_t arcticc_tco_lpc_config(unsigned offset)
{
    uintptr_t flags;
    __asm__ volatile("pushf; pop %0; cli" : "=r"(flags) : : "memory");
    uint32_t previous = arcticc_tco_in32(0xcf8);
    arcticc_tco_out32(0xcf8, 0x80000000u | ArcticcTcoLpcAddress | offset);
    uint32_t value = arcticc_tco_in32(0xcfc);
    arcticc_tco_out32(0xcf8, previous);
    __asm__ volatile("push %0; popf" : : "r"(flags) : "memory", "cc");
    return value;
}

static inline int arcticc_tco_detect(ArcticcTco *tco)
{
    uint32_t eax = 1, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx));
    if ((ecx & 0x80000000u) ||
        arcticc_tco_lpc_config(0) != 0x9c438086u ||
        !(arcticc_tco_lpc_config(ArcticcTcoAcpiControl) & ArcticcTcoAcpiDecode))
        return 0;

    uint32_t acpi = arcticc_tco_lpc_config(ArcticcTcoAcpiBase) & 0xff80u;
    uint32_t rcba = arcticc_tco_lpc_config(ArcticcTcoRcba);
    uintptr_t gcs = (rcba & 0xffffc000u) + ArcticcTcoGeneralControl;
    if (acpi < 0x400 || !(rcba & 1) || gcs < 0xf0000000u)
        return 0;
#ifdef ARCTICC_TCO_MMIO_VALID
    if (!ARCTICC_TCO_MMIO_VALID(gcs, sizeof(uint32_t)))
        return 0;
#endif
    tco->base = (uint16_t)acpi;
    tco->gcs = gcs;
    return 1;
}

/* Firmware can consume SECOND_TO_STS before this code runs. */
static inline int arcticc_tco_previous_reset(const ArcticcTco *tco)
{
    uint16_t status = arcticc_tco_in16(tco->base + ArcticcTcoOffset + ArcticcTcoSecondStatus);
    return status == 0xffffu ? -1 : (status & ArcticcTcoSecondTimeout) != 0;
}

static inline unsigned arcticc_tco_remaining(const ArcticcTco *tco)
{
    return arcticc_tco_in16(tco->base + ArcticcTcoOffset + ArcticcTcoReload) &
        ArcticcTcoTicksMask;
}

static inline int arcticc_tco_running(const ArcticcTco *tco)
{
    uint16_t base = tco->base + ArcticcTcoOffset;
    unsigned remaining = arcticc_tco_remaining(tco);
    return !(arcticc_tco_in16(base + ArcticcTcoControl) & ArcticcTcoHalt) &&
        (arcticc_tco_in16(base + ArcticcTcoTimer) & ArcticcTcoTicksMask) == ArcticcTcoTicks &&
        remaining > 0 && remaining <= ArcticcTcoTicks &&
        !(*(volatile uint32_t *)tco->gcs & ArcticcTcoNoReboot) &&
        !(arcticc_tco_in32(tco->base + ArcticcTcoSmiEnable) & ArcticcTcoSmi);
}

static inline void arcticc_tco_ping(const ArcticcTco *tco)
{
    arcticc_tco_out16(tco->base + ArcticcTcoOffset + ArcticcTcoReload, 1);
}

static inline int arcticc_tco_stop(const ArcticcTco *tco)
{
    uint16_t port = tco->base + ArcticcTcoOffset + ArcticcTcoControl;
    uint16_t control = arcticc_tco_in16(port);
    if (control == 0xffffu)
        return 0;
    arcticc_tco_out16(port, control | ArcticcTcoHalt);
    control = arcticc_tco_in16(port);
    return control != 0xffffu && (control & ArcticcTcoHalt);
}

/* Call only when unwinding a firmware arm attempt or a returned EFI child. */
static inline int arcticc_tco_restore(const ArcticcTco *tco, const ArcticcTcoSaved *saved)
{
    if (!arcticc_tco_stop(tco))
        return 0;
    volatile uint32_t *gcs = (volatile uint32_t *)tco->gcs;
    uint16_t timer = tco->base + ArcticcTcoOffset + ArcticcTcoTimer;
    uint16_t smi = tco->base + ArcticcTcoSmiEnable;
    *gcs = (*gcs & ~ArcticcTcoNoReboot) | (saved->gcs & ArcticcTcoNoReboot);
    arcticc_tco_out32(smi, (arcticc_tco_in32(smi) & ~ArcticcTcoSmi) |
        (saved->smi & ArcticcTcoSmi));
    arcticc_tco_out16(timer, saved->timer);
    return (*gcs & ArcticcTcoNoReboot) == (saved->gcs & ArcticcTcoNoReboot) &&
        (arcticc_tco_in32(smi) & ArcticcTcoSmi) == (saved->smi & ArcticcTcoSmi) &&
        arcticc_tco_in16(timer) == saved->timer;
}

/* 1 armed, 0 unavailable, -1 unable to restore firmware state. */
static inline int arcticc_tco_arm(const ArcticcTco *tco, ArcticcTcoSaved *saved)
{
    uint16_t base = tco->base + ArcticcTcoOffset;
    uint16_t control = arcticc_tco_in16(base + ArcticcTcoControl);
    uint16_t policy = arcticc_tco_in16(base + ArcticcTcoPolicy);
    volatile uint32_t *gcs = (volatile uint32_t *)tco->gcs;
    uint16_t smi = tco->base + ArcticcTcoSmiEnable;
    if (control == 0xffffu || !(control & ArcticcTcoHalt) || (policy & ArcticcTcoPolicyMask))
        return 0;
    saved->timer = arcticc_tco_in16(base + ArcticcTcoTimer);
    saved->smi = arcticc_tco_in32(smi);
    saved->gcs = *gcs;
    if (saved->timer == 0xffffu || saved->smi == 0xffffffffu || saved->gcs == 0xffffffffu)
        return 0;

    /* Mask just the watchdog SMI so firmware cannot service our deadline. */
    arcticc_tco_out32(smi, saved->smi & ~ArcticcTcoSmi);
    *gcs = saved->gcs & ~ArcticcTcoNoReboot;
    if ((arcticc_tco_in32(smi) & ArcticcTcoSmi) || (*gcs & ArcticcTcoNoReboot))
        return arcticc_tco_restore(tco, saved) ? 0 : -1;

    arcticc_tco_out16(base + ArcticcTcoTimer,
        (saved->timer & ~ArcticcTcoTicksMask) | ArcticcTcoTicks);
    arcticc_tco_out16(base + ArcticcTcoFirstStatus, ArcticcTcoFirstTimeout);
    arcticc_tco_out16(base + ArcticcTcoSecondStatus, ArcticcTcoSecondTimeout);
    arcticc_tco_out16(base + ArcticcTcoSecondStatus, ArcticcTcoBootStatus);
    arcticc_tco_ping(tco);
    arcticc_tco_out16(base + ArcticcTcoControl, control & ~ArcticcTcoHalt);
    if (arcticc_tco_running(tco) && arcticc_tco_previous_reset(tco) == 0)
        return 1;
    return arcticc_tco_restore(tco, saved) ? 0 : -1;
}

#endif
