#include "driver_lifecycle.h"

WHBT_RESULT WhbtPowerUp(WHBT_DEVICE* device)
{
    if (device->removed) return WhbtNotReady;
    device->powered = TRUE;
    return WhbtOk;
}

void WhbtPowerDown(WHBT_DEVICE* device, BOOLEAN removed)
{
    device->powered = FALSE;
    if (removed) device->removed = TRUE;
    WhbtCleanup(device, device->binding.owner_file);
}

WHBT_RESULT WhbtOpen(WHBT_DEVICE* device, UINT64 file, UINT32 desired)
{
    if (!device->powered) return WhbtNotReady;
    // A metadata-only open must not claim the service's slot.
    if (!file || !(desired & (FILE_READ_DATA | FILE_WRITE_DATA))) return WhbtDenied;
    if (device->binding.owner_file) return WhbtBusy;
    if (device->generation == MAXUINT64) return WhbtFailed;
    // The I/O manager also enforces each IOCTL's access bits on the calling handle.
    device->owner_access = desired & (FILE_READ_DATA | FILE_WRITE_DATA);
    device->binding.owner_file = file;
    device->binding.session = ++device->generation;
    return WhbtOk;
}

void WhbtCleanup(WHBT_DEVICE* device, UINT64 file)
{
    if (device->binding.owner_file == file) {
        device->owner_access = 0;
        RtlZeroMemory(&device->binding, sizeof(device->binding));
    }
}

WHBT_RESULT WhbtDispatch(const WHBT_DEVICE* device, UINT64 file,
                         UINT32 code, void* buffer, size_t input, size_t output,
                         size_t* returned)
{
    WHBT_REQUEST request;
    WHBT_STATUS status = {0};
    WHBT_RESULT result;
    *returned = 0;
    if (!device->powered) return WhbtNotReady;
    result = WhbtValidate(&device->binding, file, device->owner_access, code,
                          buffer, input, output, &request);
    // The lab driver has no BthPort channels and never acknowledges a transfer.
    if (result == WhbtWrongChannel && !device->binding.signal_cid) return WhbtNotReady;
    if (result != WhbtOk) return result;
    if (code != WHBT_QUERY) return WhbtNotReady;

    status.version = WHBT_VERSION;
    status.size = sizeof(status);
    status.session = device->binding.session;
    RtlCopyMemory(buffer, &status, sizeof(status));
    *returned = sizeof(status);
    return WhbtOk;
}
