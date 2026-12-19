// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "utils/Variant.h"

#include <string>

namespace KODI::APPLIANCE
{
bool WriteState(const std::string& path, const std::string& value, bool privateFile = false);
std::string ReadState(const std::string& path);
CVariant ReadJson(const std::string& path);
} // namespace KODI::APPLIANCE
