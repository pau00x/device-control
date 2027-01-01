<div align="center">

<img src="docs/logo.png" width="96" alt="">

# Device Control

**The battery of your wireless devices, on the Windows 11 taskbar.**

[![Latest release](https://img.shields.io/github/v/release/pau00x/device-control?label=release&color=444)](https://github.com/pau00x/device-control/releases/latest)
![Windows 11](https://img.shields.io/badge/Windows-11-444)
[![License: GPLv3](https://img.shields.io/badge/license-GPLv3-444)](LICENSE)

[**Download**](https://github.com/pau00x/device-control/releases/latest) · [Compatible devices](docs/DEVICES.md) · [Changelog](CHANGELOG.md) · [Build](#build) · [Contributing](CONTRIBUTING.md)

<img src="docs/panel.png" width="400" alt="Panel with four devices and their battery, printers and sound output">

</div>

Mice, keyboards, headsets and controllers, over 2.4 GHz or Bluetooth. A small native app, with no frameworks, that looks and
moves like the Windows quick settings. It is in Spanish on a Windows in Spanish,
and in English on the rest.

## Download

| File | For |
| --- | --- |
| [`DeviceControl-Setup.exe`](https://github.com/pau00x/device-control/releases/latest) | **Recommended.** Installs for the current user, without administrator rights, and updates itself. |
| [`DeviceControl-Portable.exe`](https://github.com/pau00x/device-control/releases/latest) | Running it without installing. Alerts are shown, but don't stay in the notification centre. |

The files are not signed, so SmartScreen may ask before running them. To uninstall, use *Installed apps* in Windows.

## Compatible devices

More than 1,150 models of 183 brands. **[See the whole list](docs/DEVICES.md)**, with the ones that have been confirmed.

| | Brands |
| --- | --- |
| **Mice** | Logitech, Razer, SteelSeries, HyperX, ASUS, Corsair, Pulsar, LAMZU, ATK / VXE, VGN, Rapoo, ZOWIE and 104 more brands |
| **Keyboards** | Logitech, Razer, ASUS, Corsair, SteelSeries, Keychron, AULA, AJAZZ, MCHOSE, NuPhy, Royal Kludge, CHERRY and 36 more brands |
| **Headsets** | Logitech, HyperX, SteelSeries, Razer, Corsair, ASTRO, JBL, Sony, Turtle Beach, Audeze, Jabra, AirPods Max and 41 more brands |
| **Earbuds** | AirPods, Galaxy Buds, Pixel Buds, Sony, Soundcore, Nothing / CMF, Huawei, Beats and 4 more brands |
| **Controllers** | Xbox, PlayStation, Nintendo, 8BitDo, GameSir, Flydigi, SCUF, ASUS and 7 more brands |

Also anything whose battery Windows already shows over Bluetooth, from any brand. Yours is not read? Try *Unknown devices* in Settings › Advanced, or
[open an issue](https://github.com/pau00x/device-control/issues) with the model and what *Copy information* gives.

## Features

### On the taskbar

Choose what goes with each icon. A small arrow means charging. Dimmed means asleep: last known value. Disconnected devices are not shown.

| Nothing | Percentage | Bar |
| :---: | :---: | :---: |
| <img src="docs/taskbar-none.png" height="32" alt="Icons only"> | <img src="docs/taskbar-percentage.png" height="32" alt="Icons with their percentage"> | <img src="docs/taskbar-bar.png" height="32" alt="Icons with a level bar below"> |

### In the panel

<table>
<tr>
<td width="50%"><img src="docs/device.png" alt="Page of a device, with its battery history"></td>
<td width="50%"><img src="docs/taskbar-settings.png" alt="Taskbar settings"></td>
</tr>
<tr>
<td align="center">History and remaining time of each device</td>
<td align="center">What is shown on the taskbar, and where</td>
</tr>
</table>

- **Devices:** level, charging state and remaining hours of use. Drag them to change their order.
- **Unknown devices:** optionally, models that are not recognised are asked in the ways many brands share. In Settings › Advanced, off by default.
- **Noise control:** off, transparency, adaptive or noise cancelling, on the page of the [headphones that allow it](docs/DEVICES.md#noise-control).
- **Alerts:** low battery and full charge, as Windows notifications, for all devices or for each one.
- **Sound output:** switch it from the panel or with a keyboard shortcut (Ctrl+Alt+Shift+O by default).
- **Automatic switching:** the sound moves to a headset when it is turned on, and comes back when it is turned off. Optionally, the microphone too.
- **Printers:** the ones that are on, with their status, queue, and toner or ink levels.
- **Updates:** checked once a day, installed only when you ask. In About, which opens from the version at the bottom of the settings.
- **Keyboard:** Tab and arrows to move, Enter or Space to press, Alt+Shift+Up/Down to reorder, Backspace to go back, Esc to close.
- **Accessibility:** works with Narrator and other screen readers, and follows the Windows contrast themes.

## Privacy

The history stays on this PC, in `%LOCALAPPDATA%\DeviceControl`, for 90 days. It can be cleared in Settings › Advanced, and uninstalling deletes it. The only connection to the
internet is to GitHub, to look for updates, and it can be turned off.

## Known limits

- The `25A7:FA70` receiver, common to many keyboards, does not send the battery to the PC: it is only shown as connected.
- USB printers only report their status, not their levels. Network printers must support IPP.
- Remaining time needs at least two hours of use and a 3 % drop.
- Automatic switching needs a receiver that knows whether the headset is on. Otherwise it only notices when it is plugged in.

## Build

With MinGW-w64, CMake and Ninja:

```
cmake -G Ninja -S . -B build
ninja -C build
```

The executables are left in `dist`. [CONTRIBUTING.md](CONTRIBUTING.md) has the development options, the tests and how versions are published.

## Credits and license

The device reading (`src/devices`) comes from [BatteryHub](https://github.com/krisgfx9/Wireless-Device-Battery-Monitor), commit
`c46ba83205b33097d26b7e22fb43f7fad679c5ec`, with changes from December 2026: without HeadsetControl, history, reports or the G435
option, and with its registry key renamed. The interface is new.

Protocols and fixes for more devices come from [HaloBattery](https://github.com/HeyOkay/HaloBattery),
[HeadsetControl](https://github.com/Sapd/HeadsetControl), [BatteryTray](https://github.com/qu1ncky/BatteryTray),
[OpenLinkHub](https://github.com/jurkovic-nikola/OpenLinkHub), [Octans](https://github.com/s0ng1v/Octans),
[battery-hub](https://github.com/battery-hub/battery-hub), [vigil-watt](https://github.com/evren-oct/vigil-watt), [Solaar](https://github.com/pwr-Solaar/Solaar) and
[OpenRazer](https://github.com/openrazer/openrazer). Each driver names its source.

The noise control is written from the protocols documented by [Gadgetbridge](https://codeberg.org/Freeyourgadget/Gadgetbridge),
[GalaxyBudsClient](https://github.com/ThePBone/GalaxyBudsClient), [OpenSCQ30](https://github.com/Oppzippy/OpenSCQ30),
[bosectl](https://github.com/aaronsb/bosectl), [LibrePods](https://github.com/kavishdevar/librepods), HeadsetControl and
[Arctis Sound Manager](https://github.com/loteran/Arctis-Sound-Manager), without using their code.

The whole project is distributed under the [GPLv3](LICENSE).
