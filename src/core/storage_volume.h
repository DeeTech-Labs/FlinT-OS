#pragma once

namespace flint::firmware {
// Factory mounts read-only. Only a completely erased writable volume may be provisioned.
bool mountStorageVolume(const char *label, const char *path, bool readOnly);
} // namespace flint::firmware
