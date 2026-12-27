/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

namespace KODI::APPLIANCE::NETWORK
{
#ifdef HAS_DBUS
bool Available();
void Open();
#else
inline bool Available()
{
  return false;
}
inline void Open()
{
}
#endif
} // namespace KODI::APPLIANCE::NETWORK
