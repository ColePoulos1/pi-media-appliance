// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <string>

class CURL;
class CVariant;

namespace XFILE::READ_ONLY_MEDIA
{
// Protect the union of all profiles, including when the viewer switches profiles.
void SetFolders(const std::string& profileRoot, const CVariant& folders);
bool Protected(const CURL& url, bool includeAncestors = false);
bool Overlap(const std::string& first, const std::string& second);
} // namespace XFILE::READ_ONLY_MEDIA
