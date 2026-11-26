// Copy to wifi_secrets.h (git ignores it) and fill in your networks. The ESP32 only does 2.4 GHz.
// Networks can also be set at run time over USB: send the line  WIFI ssid|password  to the serial port.
#pragma once
#define WIFI_NETWORKS { {"My 2.4GHz network", "its password"} }
