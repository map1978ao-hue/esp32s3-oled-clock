import os
from pathlib import Path

def cstr(value):
    return value.replace("\\", "\\\\").replace('"', '\\"')

Path("main/wifi_config.h").write_text(
    '#pragma once\n'
    '#define WIFI_SSID "' + cstr(os.getenv("WIFI_SSID", "")) + '"\n'
    '#define WIFI_PASSWORD "' + cstr(os.getenv("WIFI_PASSWORD", "")) + '"\n'
)
print("Wi-Fi configuration header generated.")
