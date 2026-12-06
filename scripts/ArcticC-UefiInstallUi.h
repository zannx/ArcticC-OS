#ifndef ARCTICC_UEFI_INSTALL_UI_H
#define ARCTICC_UEFI_INSTALL_UI_H

typedef struct {
    uint16_t scan;
    Char16 character;
} EfiUiKey;

typedef struct EfiUiTextInput EfiUiTextInput;
struct EfiUiTextInput {
    void *reset;
    EfiStatus (EFIAPI *readKeyStroke)(EfiUiTextInput *, EfiUiKey *);
    void *waitForKey;
};

_Static_assert(sizeof(EfiUiKey) == 4, "EFI input key layout");
_Static_assert(offsetof(EfiUiTextInput, waitForKey) == 16, "EFI input protocol layout");

static void uiMarker(EfiSystemTable *system, const char *line)
{
    if (physicalSerial)
        report(system, 1, line);
}

static char *uiAppend(char *output, const char *text)
{
    while (*text)
        *output++ = *text++;
    return output;
}

static char *uiAppendNumber(char *output, uint64_t value)
{
    char digits[20];
    unsigned length = 0;
    do {
        digits[length++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    while (length)
        *output++ = digits[--length];
    return output;
}

static void uiTextLine(EfiSystemTable *system, const char *label, const char *value)
{
    char line[128];
    *uiAppend(uiAppend(uiAppend(line, label), value), "\r\n") = '\0';
    report(system, 0, line);
}

static void uiByteLine(EfiSystemTable *system, const char *label, uint64_t bytes)
{
    char line[128];
    *uiAppend(uiAppendNumber(uiAppend(line, label), bytes), " B\r\n") = '\0';
    report(system, 0, line);
}

static void uiShowTarget(EfiSystemTable *system, const Target *target, unsigned number)
{
    char label[32];
    *uiAppend(uiAppendNumber(uiAppend(label, "  ["), number), "] ") = '\0';
    uiTextLine(system, label, target->model);
    uiTextLine(system, "      Serijska stevilka: ", target->serial);
    uiByteLine(system, "      Kapaciteta: ", (target->lastLba + 1) * target->blockSize);
    uiByteLine(system, "      Logicni sektor: ", target->blockSize);
    uiByteLine(system, "      Nacrtovana particija EFI FAT32: ",
               (uint64_t)(physicalEspLastLba - physicalEspFirstLba + 1) * target->blockSize);
#if defined(ARCTICC_AB_INSTALL)
    uiByteLine(system, "      Rezerviran prostor za watchdog in posodobitve: ",
               (ArcticcInstalledAbReleaseLast - ArcticcInstalledAbReleaseLba + 3u) * target->blockSize);
#endif
#if defined(ARCTICC_PROJECT_INSTALL)
    uiByteLine(system, "      Nacrtovan prostor za projekt FAT32: ",
               (uint64_t)projectSectorCount * target->blockSize);
    uiByteLine(system, "      Nedodeljen prostor po projektni particiji: ",
               (target->lastLba - tableSectors - projectLastLba - 1) * target->blockSize);
#else
    uiByteLine(system, "      Nedodeljen prostor po particiji EFI: ",
               (target->lastLba - tableSectors - physicalEspLastLba - 1) * target->blockSize);
#endif
}

static int uiReadKey(EfiSystemTable *system, EfiUiKey *key)
{
    EfiUiTextInput *input = system->consoleIn;
    if (!input || !input->readKeyStroke || !input->waitForKey || !system->bootServices ||
        !system->bootServices->waitForEvent)
        return 0;

    const EfiStatus notReady = UINT64_C(0x8000000000000006);
    EfiStatus status;
    do {
        void *event = input->waitForKey;
        EfiSize eventIndex;
        if (system->bootServices->waitForEvent(1, &event, &eventIndex) || eventIndex)
            return 0;
        status = input->readKeyStroke(input, key);
    } while (status == notReady);
    return !status;
}

static int uiEscape(EfiUiKey key)
{
    return key.scan == 0x17 || key.character == 27;
}

static int uiReadLine(EfiSystemTable *system, char *line, size_t capacity)
{
    size_t length = 0;
    EfiUiKey key;
    while (uiReadKey(system, &key)) {
        if (uiEscape(key))
            return 0;
        if (key.character == '\r' || key.character == '\n') {
            line[length] = '\0';
            report(system, 0, "\r\n");
            return 1;
        }
        if (key.character == '\b') {
            if (length) {
                --length;
                report(system, 0, "\b \b");
            }
            continue;
        }
        if (key.character < ' ' || key.character > '~' || length + 1 == capacity)
            return 0;
        line[length++] = (char)key.character;
        char echo[2] = {(char)key.character, '\0'};
        report(system, 0, echo);
    }
    return 0;
}

static const Target *uiCancelInstall(EfiSystemTable *system)
{
    report(system, 0, "\r\nNamestitev je preklicana.\r\n");
    uiMarker(system, "ARCTICC UEFI INSTALL CANCEL\r\n");
    return NULL;
}

static const Target *reviewAndConfirm(EfiSystemTable *system, const Target targets[], unsigned count,
                                      int inventoryComplete)
{
    report(system, 0, "\r\nArcticC OS - Pregled diska (samo branje)\r\n\r\n");
    for (unsigned index = 0; index < count; ++index)
        uiShowTarget(system, &targets[index], index + 1);

    if (!count)
        report(system, 0, "Podprtega notranjega diska SATA ni bilo mogoce izbrati.\r\n");
    if (!inventoryComplete)
        report(system, 0, "Pregled ni popoln. Namestitev ni na voljo.\r\n");

    /* A failed or truncated inventory must never lead to a destructive choice. */
    int canInstall = inventoryComplete && count && count <= 9;
#if defined(ARCTICC_AB_TRIAL_INSTALL)
    report(system, 0, "Preizkus A/B za notranji disk ST1000LM024 HN-M101MBB (1 TB).\r\n");
    if (!trialHardwareAvailable()) {
        report(system, 0, "Podprti Intel watchdog ni zaznan. Namestitev ni na voljo.\r\n");
        canInstall = 0;
    }
#endif
    if (canInstall)
        report(system, 0, "\r\n[Enter] Nazaj   [N] Izberi disk za namestitev\r\n");
    else
        report(system, 0, "\r\n[Enter] Nazaj\r\n");
    uiMarker(system, "ARCTICC UEFI REVIEW READY\r\n");

    EfiUiKey key;
    for (;;) {
        if (!uiReadKey(system, &key) || uiEscape(key) || key.character == '\r' || key.character == '\n')
            return uiCancelInstall(system);
        if (canInstall && (key.character == 'n' || key.character == 'N'))
            break;
    }

    report(system, 0, "\r\nVpisi stevilko diska in pritisni Enter. Prazno ali Esc preklice izbiro.\r\n");
    uiMarker(system, "ARCTICC UEFI SELECT READY\r\n");
    char choice[2];
    if (!uiReadLine(system, choice, sizeof(choice)) || choice[0] < '1' ||
        choice[0] > '0' + (int)count)
        return uiCancelInstall(system);

    unsigned number = (unsigned)(choice[0] - '0');
    const Target *target = &targets[number - 1];
    report(system, 0, "\r\nIzbrani disk za namestitev\r\n");
    uiShowTarget(system, target, number);
    report(system, 0, "Namestitev izbrise obstojece particije na tem disku.\r\n");
#if defined(ARCTICC_AB_TRIAL_INSTALL)
    report(system, 0, "Prvi zagon brez USB-ja preizkusi B, ki namenoma zamrzne. Watchdog naj zazene A.\r\n");
#endif
    char confirmation[] = "IZBRISI 1";
    confirmation[8] = choice[0];
    uiTextLine(system, "Za potrditev vpisi in pritisni Enter: ", confirmation);
    report(system, 0, "Prazno ali Esc preklice namestitev.\r\n");
    uiMarker(system, "ARCTICC UEFI CONFIRM READY\r\n");

    char answer[sizeof(confirmation)];
    if (!uiReadLine(system, answer, sizeof(answer)))
        return uiCancelInstall(system);
    for (size_t index = 0; index < sizeof(confirmation); ++index) {
        char character = answer[index];
        if (character >= 'a' && character <= 'z')
            character = (char)(character - 'a' + 'A');
        if (character != confirmation[index])
            return uiCancelInstall(system);
    }
    return target;
}

#endif
