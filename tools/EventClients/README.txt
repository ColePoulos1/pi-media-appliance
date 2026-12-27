Local event client
------------------

The Linux build includes kodi-send for LibreELEC's LIRC sleep hook, kodi-remote
and local testing. It sends one action to the loopback event server on UDP
port 9777. Use kodi-send -a "Quit" or kodi-send --action="Quit".

The C++ event server packet definitions are in lib/c++/xbmcclient.h.
The examples directory contains standalone clients for other packet types.
