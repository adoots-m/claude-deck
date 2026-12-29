# Third-party software, fonts and trademarks

Claude Deck's own code is MIT-licensed (see [LICENSE](LICENSE)). It builds on the
following projects, each under its own license.

## Firmware (runs on the deck)

| Component | License |
|---|---|
| [LVGL](https://lvgl.io) 8.4 | MIT |
| [ArduinoJson](https://arduinojson.org) 7 (bundled `ArduinoJson.h`) | MIT |
| [Arduino core for ESP32](https://github.com/espressif/arduino-esp32) | LGPL-2.1 |
| [Lucide](https://lucide.dev) icons (converted to `icon_*.c`) | ISC |
| [Inter](https://rsms.me/inter/), [Figtree](https://github.com/erikdkennedy/figtree), [Roboto](https://github.com/googlefonts/roboto-2), [Cascadia Code](https://github.com/microsoft/cascadia-code) (converted to `font_*.c`) | SIL Open Font License 1.1 |
| [DejaVu Sans](https://dejavu-fonts.github.io) (arrow and key symbols merged into the fonts) | Bitstream Vera / DejaVu license |

## Windows helper (ClaudeDeck.exe)

| Component | License |
|---|---|
| Python | PSF License |
| [pyserial](https://github.com/pyserial/pyserial) | BSD-3-Clause |
| [psutil](https://github.com/giampaolo/psutil) | BSD-3-Clause |
| [pywin32](https://github.com/mhammond/pywin32) | PSF License |
| [Pillow](https://python-pillow.org) | MIT-CMU (HPND) |
| [pystray](https://github.com/moses-palmer/pystray) | LGPL-3.0 — shipped as plain `.py` files inside the app folder, so it can be replaced |
| [uiautomation](https://github.com/yinkaisheng/Python-UIAutomation-for-Windows) | Apache-2.0 |
| [comtypes](https://github.com/enthought/comtypes) | MIT |
| [PyWinRT](https://github.com/pywinrt/pywinrt) (`winrt-*` packages) | MIT |
| [PyInstaller](https://pyinstaller.org) bootloader | GPL-2.0 with the bootloader exception (allows distributing the built app under any license) |
| [Inno Setup](https://jrsoftware.org/isinfo.php) (installer) | Inno Setup License |

## Trademarks

Claude Deck is an independent community project. It is **not affiliated with, endorsed by,
or sponsored by** Anthropic, OpenAI, Spotify, Microsoft, Zoom, Google, Waveshare or any other
company mentioned here.

Claude is a trademark of Anthropic, PBC. ChatGPT and the OpenAI logo are trademarks of OpenAI.
Spotify is a trademark of Spotify AB. Microsoft Teams, Windows, Visual Studio Code and their
logos are trademarks of Microsoft Corporation. Zoom is a trademark of Zoom Video Communications,
Inc. All other names and logos belong to their owners. The app logos shown on the deck are used
only to identify which app each panel controls.

If you represent one of these companies and want a logo removed, please open an issue.
