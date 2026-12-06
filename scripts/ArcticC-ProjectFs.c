/* FAT32 project files on the dedicated ArcticC SATA partition. */
static void *project_fs_copy(void *target, const void *source, size_t count)
{
    net_copy(target, source, count);
    return target;
}

static void *project_fill(void *target, int value, size_t count)
{
    unsigned char *bytes = target;
    for (size_t index = 0; index < count; ++index)
        bytes[index] = (unsigned char)value;
    return target;
}

static int project_compare(const void *left, const void *right, size_t count)
{
    const unsigned char *a = left, *b = right;
    for (size_t index = 0; index < count; ++index)
        if (a[index] != b[index])
            return (int)a[index] - b[index];
    return 0;
}

static char *project_find(const char *text, int character)
{
    do {
        if ((unsigned char)*text == (unsigned char)character)
            return (char *)text;
    } while (*text++);
    return 0;
}

static size_t project_length(const char *text)
{
    const char *end = text;
    while (*end)
        ++end;
    return (size_t)(end - text);
}

#pragma push_macro("_WIN32")
#undef _WIN32
#define FS_FATFS_WINDOW_ALIGNMENT 4
#define memcpy project_fs_copy
#define memset project_fill
#define memcmp project_compare
#define strchr project_find
#define strlen project_length
#include "ff.c"
#include "ffunicode.c"
#undef strlen
#undef strchr
#undef memcmp
#undef memset
#undef memcpy
#undef FS_FATFS_WINDOW_ALIGNMENT
#pragma pop_macro("_WIN32")

static FATFS projectVolume;
static int projectMounted;
static LBA_t projectSectorCount;
enum { ProjectSectorAttempts = 3 };

DSTATUS disk_status(BYTE volume)
{
    return volume == 0 && projectSectorCount ? 0 : STA_NOINIT;
}

DSTATUS disk_initialize(BYTE volume)
{
    if (volume == 0)
        projectSectorCount = arcticc_project_sectors();
    return disk_status(volume);
}

DRESULT disk_read(BYTE volume, BYTE *buffer, LBA_t sector, UINT count)
{
    if (disk_status(volume))
        return RES_NOTRDY;
    for (unsigned attempt = 0; attempt < ProjectSectorAttempts; ++attempt)
        if (arcticc_project_read(sector, buffer, count))
            return RES_OK;
    return RES_ERROR;
}

DRESULT disk_write(BYTE volume, const BYTE *buffer, LBA_t sector, UINT count)
{
    if (disk_status(volume))
        return RES_NOTRDY;
    /* Reissue only the same bytes to the same validated sectors. The provider
       flushes and reads them back before acknowledging the write. */
    for (unsigned attempt = 0; attempt < ProjectSectorAttempts; ++attempt)
        if (arcticc_project_write(sector, buffer, count))
            return RES_OK;
    return RES_ERROR;
}

DRESULT disk_ioctl(BYTE volume, BYTE command, void *value)
{
    if (disk_status(volume))
        return RES_NOTRDY;
    switch (command) {
    case CTRL_SYNC:
        return RES_OK;
    case GET_SECTOR_COUNT:
        *(LBA_t *)value = projectSectorCount;
        return RES_OK;
    case GET_SECTOR_SIZE:
        *(WORD *)value = 512;
        return RES_OK;
    case GET_BLOCK_SIZE:
        *(DWORD *)value = 1;
        return RES_OK;
    default:
        return RES_PARERR;
    }
}

DWORD get_fattime(void)
{
    unsigned clock, date;
    __asm__ volatile ("call boot_rtc_read_datetime" : "=a"(clock), "=d"(date) : : "ecx", "memory", "cc");
    unsigned year = (date >> 24) * 100 + (date >> 16 & 255);
    unsigned month = date >> 8 & 255, day = date & 255;
    unsigned hours = clock >> 16, minutes = clock >> 8 & 255, seconds = clock & 255;
    if (year < 1980 || year > 2107 || month < 1 || month > 12 || day < 1 || day > 31 ||
        hours > 23 || minutes > 59 || seconds > 59)
        return 1u << 21 | 1u << 16;
    return (year - 1980) << 25 | month << 21 | day << 16 | hours << 11 | minutes << 5 | seconds / 2;
}

#define PROJECT_WRITE(text) boot_network_command_write(text, sizeof(text) - 1)

enum { ProjectPathBytes = 260, ProjectStagedPathBytes = ProjectPathBytes + 10 };
static const char projectNextSuffix[] = ".arc-next";
static const char projectPreviousSuffix[] = ".arc-prev";

static void project_result(FRESULT result)
{
    if (result == FR_OK) {
        PROJECT_WRITE("Project file operation complete.\n");
        return;
    }
    PROJECT_WRITE("Project file operation failed (FAT error ");
    net_cmd_unsigned(result);
    PROJECT_WRITE(").\n");
}

static int project_path(NetCommandArgument argument, char *path)
{
    if (!argument.length || argument.length > 255)
        return 0;
    path[0] = '0';
    path[1] = ':';
    path[2] = '/';
    unsigned start = 0;
    for (unsigned index = 0; index <= argument.length; ++index) {
        unsigned char character = index < argument.length ? (unsigned char)argument.text[index] : 0;
        if (character == '/' || index == argument.length) {
            unsigned length = index - start;
            if (!length || argument.text[index - 1] == ' ' || argument.text[index - 1] == '.')
                return 0;
            if (length >= sizeof(projectNextSuffix) - 1) {
                const unsigned suffixLength = sizeof(projectNextSuffix) - 1;
                NetCommandArgument suffix = {argument.text + index - suffixLength, suffixLength};
                if (net_cmd_equals(suffix, projectNextSuffix) || net_cmd_equals(suffix, projectPreviousSuffix))
                    return 0;
            }
            start = index + 1;
        } else if (character < 32 || character == ':' || character == '\\')
            return 0;
        path[index + 3] = (char)character;
    }
    return 1;
}

static FRESULT project_list(const char *path)
{
    DIR directory;
    FRESULT result = f_opendir(&directory, path);
    if (result != FR_OK)
        return result;
    FILINFO entry;
    while ((result = f_readdir(&directory, &entry)) == FR_OK && entry.fname[0]) {
        net_cmd_text(entry.fname);
        if (entry.fattrib & AM_DIR)
            PROJECT_WRITE("/");
        PROJECT_WRITE("\n");
    }
    FRESULT closed = f_closedir(&directory);
    return result == FR_OK ? closed : result;
}

static void project_suffixed_path(char *destination, const char *path, const char *suffix)
{
    size_t length = project_length(path);
    project_fs_copy(destination, path, length);
    project_fs_copy(destination + length, suffix, project_length(suffix) + 1);
}

static FRESULT project_read_text(const char *path)
{
    FIL file;
    FRESULT result = f_open(&file, path, FA_READ);
    if (result == FR_NO_FILE) {
        /* An interruption between the two renames can leave the old copy under its backup name. */
        char previous[ProjectStagedPathBytes];
        project_suffixed_path(previous, path, projectPreviousSuffix);
        result = f_open(&file, previous, FA_READ);
    }
    if (result != FR_OK)
        return result;
    char page[256];
    unsigned remaining = 4096;
    while (remaining) {
        UINT size;
        result = f_read(&file, page, remaining < sizeof(page) ? remaining : sizeof(page), &size);
        if (result != FR_OK || !size)
            break;
        boot_network_command_write(page, size);
        remaining -= size;
    }
    PROJECT_WRITE("\n");
    if (!remaining && !f_eof(&file))
        PROJECT_WRITE("Project preview limited to 4096 bytes.\n");
    FRESULT closed = f_close(&file);
    return result == FR_OK ? closed : result;
}

static FRESULT project_write_new(const char *path, NetCommandArgument text)
{
    FIL file;
    FRESULT result = f_open(&file, path, FA_CREATE_NEW | FA_WRITE);
    if (result != FR_OK)
        return result;
    UINT written;
    result = f_write(&file, text.text, text.length, &written);
    FRESULT closed = f_close(&file);
    if (result == FR_OK && written == text.length)
        return closed;
    if (closed == FR_OK)
        (void)f_unlink(path);
    return result != FR_OK ? result : FR_DENIED;
}

static FRESULT project_remove_staged(const char *path)
{
    FILINFO info;
    FRESULT result = f_stat(path, &info);
    if (result == FR_NO_FILE)
        return FR_OK;
    if (result != FR_OK)
        return result;
    return (info.fattrib & AM_DIR) ? FR_DENIED : f_unlink(path);
}

static FRESULT project_write_text(const char *path, NetCommandArgument text)
{
    char next[ProjectStagedPathBytes], previous[ProjectStagedPathBytes];
    project_suffixed_path(next, path, projectNextSuffix);
    project_suffixed_path(previous, path, projectPreviousSuffix);
    FILINFO info;
    FRESULT existing = f_stat(path, &info);
    if (existing == FR_OK && (info.fattrib & AM_DIR))
        return FR_DENIED;
    if (existing != FR_OK && existing != FR_NO_FILE)
        return existing;

    FRESULT result = f_stat(previous, &info);
    if (result == FR_OK) {
        if (info.fattrib & AM_DIR)
            return FR_DENIED;
        result = existing == FR_OK ? f_unlink(previous) : f_rename(previous, path);
        if (result != FR_OK)
            return result;
        existing = FR_OK;
    } else if (result != FR_NO_FILE)
        return result;

    result = project_remove_staged(next);
    if (result == FR_OK)
        result = project_write_new(next, text);
    if (result != FR_OK)
        return result;
    if (existing == FR_OK) {
        result = f_rename(path, previous);
        if (result != FR_OK)
            return result;
    }
    result = f_rename(next, path);
    if (existing == FR_OK) {
        if (result != FR_OK)
            (void)f_rename(previous, path);
        else
            (void)f_unlink(previous);
    }
    return result;
}

int boot_network_command_project(void) __asm__("boot_network_command_project");

int boot_network_command_project(void)
{
    static const char *const operations[] = {"stat", "ls", "mkdir", "write", "read"};
    enum { Stat, List, Mkdir, Write, Read };
    NetCommandArgument operation, target, text, extra;
    char path[ProjectPathBytes] = "0:/";
    if (boot_network_command_argument(&operation) != 1)
        goto usage;
    unsigned kind = 0;
    while (kind < sizeof(operations)/sizeof(operations[0]) && !net_cmd_equals(operation, operations[kind]))
        ++kind;
    if (kind >= sizeof(operations)/sizeof(operations[0]))
        goto usage;
    int hasPath = boot_network_command_argument(&target);
    if (hasPath < 0 || (hasPath == 1 && (kind == Stat || !project_path(target, path))) ||
        (!hasPath && kind >= Mkdir) ||
        (kind == Write && boot_network_command_argument(&text) != 1) ||
        boot_network_command_argument(&extra) != 0)
        goto usage;

    if (!projectMounted) {
        FRESULT mounted = f_mount(&projectVolume, "0:", 1);
        if (mounted != FR_OK) {
            PROJECT_WRITE("ArcticC project volume unavailable.\n");
            return 1;
        }
        projectMounted = 1;
    }
    if (kind == Stat) {
        PROJECT_WRITE("ArcticC project volume ready. Sectors: ");
        net_cmd_unsigned(projectSectorCount);
        PROJECT_WRITE("\n");
        return 1;
    }
    FRESULT result;
    switch (kind) {
    case List:  result = project_list(path); break;
    case Mkdir: result = f_mkdir(path); break;
    case Write: result = project_write_text(path, text); break;
    default:    result = project_read_text(path); break;
    }
    project_result(result);
    return 1;

usage:
    PROJECT_WRITE("Usage: project stat | ls [path] | mkdir path | write file text | read file\n");
    return 1;
}

#undef PROJECT_WRITE
