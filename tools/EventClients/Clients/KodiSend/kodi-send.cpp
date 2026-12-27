/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "../../lib/c++/xbmcclient.h"

#include <string_view>
#include <unistd.h>

// LibreELEC's LIRC sleep hook, kodi-remote and SSH tests only need local actions.
int main(int argc, char* argv[])
{
  std::string_view action;
  for (int i = 1; i < argc; ++i)
  {
    const std::string_view arg(argv[i]);
    if (arg == "--host=127.0.0.1")
      continue;
    if (arg == "-a" && i + 1 < argc)
      action = argv[++i];
    else if (arg.substr(0, 9) == "--action=")
      action = arg.substr(9);
    else
      return 2;
  }

  if (action.empty())
    return 2;

  const int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0)
    return 1;
  CAddress loopback("127.0.0.1");
  const bool sent = CPacketACTION(action.data(), ACTION_BUTTON).Send(fd, loopback, 0);
  close(fd);
  return sent ? 0 : 1;
}
