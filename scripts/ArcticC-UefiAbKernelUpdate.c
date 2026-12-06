/* Included in the release updater of the isolated A/B-capable kernel. */
static int bootUpdateOnDisk;

static int update_slot_b_status(void)
{
    if (!bootUpdateOnDisk)
        return 0;
    NET_CMD_WRITE("Verified update in slot B: ");
    net_cmd_text(bootUpdateStaged.version);
    NET_CMD_WRITE(". Restart to try the new version.\n");
    return 1;
}

static int update_persist_verified(const BootUpdateManifest *manifest, unsigned char *image)
{
    int result = arcticc_ab_stage_download(image, manifest->size, manifest->sha256);
    if (result == AbStageUnsupported)
        return 0;

    boot_update_scratch_release(image);
    if (result == AbStageSaved)
    {
        update_discard();
        bootUpdateStaged = *manifest;
        bootUpdateOnDisk = 1;
        NET_CMD_WRITE("Update saved to slot B. Restart to try the new version.\n");
    }
    else if (result == AbStageProtected)
        NET_CMD_WRITE("Update refused: slot B is active or already awaiting a trial boot.\n");
    else
        NET_CMD_WRITE("Update failed: could not safely save and verify slot B.\n");
    return 1;
}
