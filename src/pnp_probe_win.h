#pragma once

#include "device_binding.h"

#include <string>
#include <vector>

namespace binding {

// Read-only enumeration of Bluetooth A2DP Audio Sink (0x110B) PnP instances
// using Windows Configuration Manager (CfgMgr32). Requires no admin rights and
// performs no registry or driver mutations.
bool enumerate_a2dp_sinks_readonly(
    std::vector<PnpDeviceRecord>& out_devices,
    std::string& error);

// Sets `connected` for each sink that has a live link to this PC now.
void mark_connected_sinks(std::vector<PnpDeviceRecord>& devices);

} // namespace binding
