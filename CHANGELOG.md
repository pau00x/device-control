# Changelog

The changes people notice in each version. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the
versions [Semantic Versioning](https://semver.org/).

## [Unreleased]

## [1.20.0] - 2027-01-01

A review of the whole app, with no new features: what could go wrong, and what could take less work.

### Fixed

- The battery history could be erased if its file could not be read for a moment when the app started.
- *Start with Windows* now shows and changes the real state, also when it was turned off in Task Manager.
- If the daily check for updates fails, a new version that had already been found is no longer forgotten.
- **Fnatic, EWEADN and X23:** mice of other brands that share their receiver are no longer taken for one of them, and the mouse is read again after unplugging its receiver.
- **HyperX:** with two devices connected, each one keeps its own state.
- **ATK keyboards:** the level is read straight away when the cable is unplugged.
- **AirPods:** the level of the previous connection is no longer shown when they connect again.
- **GameSir over Bluetooth:** a reading is discarded if the controller has changed in the meantime.
- **Akko headsets:** the last level is no longer kept after the receiver is unplugged.
- **VGN Neon68 and Neon75:** their level no longer reads 0% all the time.
- **MSI Clutch:** the mouse is read again when there is also a VERSA 300 ELITE connected.
- **IPI PIAO:** a mouse that is waking up is asked for its level again.
- **Soundcore:** the charging state of each earbud no longer comes and goes, and the level of the previous connection is no longer shown.
- A small memory leak when the display scale changed.

### Changed

- Less work in the background: the taskbar icons are only redrawn when something changes, and the remaining time and the panel background are not worked out again if they are the same.

## [1.19.0] - 2026-12-30

- New on the page of headphones, **Noise control**: off, transparency, adaptive or noise cancelling, whichever the model has. It is the only setting the app can change, and only when you pick another mode.
- For Sony, Galaxy Buds, Bose, Soundcore, Nothing and CMF, Huawei and Honor, Sennheiser, SteelSeries, Sony INZONE, OPPO, realme and OnePlus, Jabra Evolve2 55, EarFun, SOUNDPEATS, UGREEN, 1MORE, Moondrop and Haylou. The models are in the [list of compatible devices](https://github.com/pau00x/device-control/blob/main/docs/DEVICES.md#noise-control).
- For AirPods and Beats too, but only if an AAP driver (NTPods, PodPilot or MagicPods) is already installed: Windows does not let apps open the channel they use.
- None of these has been confirmed on hardware yet. The selector is only shown when the headphones answer, and if they do not take a change it goes back to the mode they were in.

## [1.18.0] - 2026-12-30

About 120 more models, from the protocols documented by Octans, battery-hub and vigil-watt. They have not been confirmed on hardware yet: if an answer does not fit, no level is shown. The [full list of compatible devices](https://github.com/pau00x/device-control/blob/main/docs/DEVICES.md) is now in the repository.

- **Mice:** HyperX Pulsefire Haste 2 S, Scyrox V6S, V8S, V10 and LX08, CHAOS M1 to M3 PRO, Lenovo Legion M600, M600s and M6X S, SE and L, Xiaomi Mouse X1 and Mouse 4 Pro over Bluetooth, Corsair SABRE v3 PRO, MSI VERSA PRO, ATK A9 PRO MAX, X1 NearLink and Duckbill ELITE, Delux M618XSD, CROCIRIS X7S, AULA Kunlun X5 and L9 Ultra, Microsoft Mobile Mouse 4000, Genesis Zircon 660 Pro and others.
- **Keyboards:** SteelSeries Apex Pro Mini Wireless, ROG Claymore II, 8BitDo Retro 108, ATK A98 and V75X Ultra, MCHOSE G87 V3 and K87S, Royal Kludge R87 Pro V2, WOB Zen65, KRUX Drox, HATOR Icefall PRO, LANGTU, MelGeek MADE90 and NuPhy Node on its cable.
- **Headsets:** Razer Barracuda, SteelSeries Arctis 7P, Turtle Beach Stealth Pro II and Atlas Air, ROG Strix Go 2.4 and Cetra SpeedNova, TUF H3 Wireless, EDIFIER Halo Space and Evo Space, HECATE V3, V5 and G5 MAX V2, VGN Siren V2, AULA G9 and A700, Skullcandy PLYR, EPOS BTD 800 and Yealink BT51.
- **Controllers:** ROG Raikiri II, NVIDIA SHIELD, Joy-Con, BEITONG KP40A and more KP40 and KP40D, Leadjoy, and controllers with SInput firmware.
- **On their USB cable too:** many mice, keyboards and headsets whose receiver was already read.

## [1.17.1] - 2026-12-29

- When the computer wakes up, an Incott mouse is shown again within seconds of moving it. Its receiver forgets the battery level while the computer sleeps and answers 0 % until the mouse sends it again, which was taken for a mouse that is switched off.
- A device that is there but has not sent its level yet shows the last one known, also right after starting the app.

## [1.17.0] - 2026-12-28

- New settings page, Advanced: unknown devices, which was on the main page, and Clear battery history.
- The updates page is now About, with the credits and the license too.
- The time left is worked out again from scratch. It leaves out the leaps some devices make when they correct their own reading, readings that tremble no longer confuse it, and it works with levels that go in steps of 5, 10 or 25 %.
- It is only shown when there is enough to tell, which depends on each model. Until then the device page says when it will be ready.
- With three days of use or more it is given in days, at your own pace.
- What was learnt on one charge is kept for the next ones: the history now lasts 90 days.
- The history of the Logitech G325 starts again, because the old levels were not its own.
- New in the page of each device, Copy information: what is needed to report a fault on GitHub, without names or addresses of Bluetooth devices.
- Devices without battery information have a page too.
- A device that misses an answer is no longer shown a second time as an unknown one.

## [1.16.0] - 2026-12-28

A review of the open problem reports of the projects that read batteries on Windows (BatteryHub, HaloBattery, HeadsetControl, BatteryTray, Solaar, OpenRazer), with their fixes. Most of them could not be tried on the devices themselves.

**Shown wrongly**

- Levels that a device gives in a few steps (Low, Medium, Full) are written as such, no longer as an exact percentage.
- While a device charges and gives no level, the last one is kept and it says "Charging". Several mice showed 100 % or 0 % on the cable.
- A malformed answer no longer counts as 100 %.
- Bluetooth Xbox controllers no longer show a false 10 %, nor GameSir and 8BitDo ones a level that is not theirs.
- Battery finished charging is now recognised on Keychron and AULA devices, and DAREU, Rapoo and SteelSeries mice no longer mistake other states for charging.
- The full charge alert no longer depends on seeing exactly 100 %.

**Disturbing the device**

- Wireless keyboards are asked less often, and never while nobody is using the computer: on many of them each question lit them up or kept them awake.
- The SteelSeries Arctis Nova 5 and 5X are asked every 3 minutes: their sound crackles at each question.
- The frequent check that notices a mouse being switched off only talks to that receiver, and no longer lists every device each time.
- Wired Razer mice are never asked, and wireless ones only in the way each model understands: the wrong one could freeze them for a moment.

**Disappearing or never shown**

- Mice of about 140 ATK, VXE and Rapoo models are recognised by their receiver or by name.
- ASUS ROG mice that refuse the first question when they wake up are asked again.
- Mice that were off when the computer started are looked for every 2 minutes, not every 10.
- Razer keyboards keep their last level while Synapse is using them.
- New: SteelSeries Apex Pro TKL Wireless (2023 and Gen 3), GameBuds and more Aerox cables; Logitech G PRO X 3 and G930; EPOS H3PRO Hybrid and GSP 370; FIFINE HT6; Lenovo Wireless VoIP; Akko Verge S9 Ultra; HECATE GX03 Ultra; HyperX Cloud Flight 2 and Stinger 2; Sony PULSE Elite; Corsair Slipstream v2 receivers; Keychron 8K mice, G3 Air and Q1 Max; Alienware Pro keyboard; ATK A87 Ultra; Redragon K673 Pro and K707; YUNZII C21; KZZI K98; AULA Kunlun L5 Ultra; VGN Dragonfly 3 Master+; Attack Shark X3; Valkyrie VK M3; Delux M500 and M800 Pro; ASUS ProArt MD301 and MD200.

**Also**

- New setting, Unknown devices: asks the models that are not recognised for their battery in the ways many brands share. Off by default.
- The Logitech G325 headset shows its own level, in steps of 1 %, instead of one worked out from its voltage that could be several points off. G HUB shows the same level rounded to tens.

## [1.15.2] - 2026-12-28

- Devices that have been asleep for 10 minutes are no longer shown, whatever the brand: many receivers cannot tell asleep from switched off. They come back when used.
- Mice whose receiver goes on repeating the last level after they are switched off (Fantech Raigor and generic "2.4G Mouse", Zebronics, AJAZZ NearLink) are recognised by their movement: shown dimmed after 3 minutes still, and then removed.
- The Xiaomi Mi Mouse 4 Pro is dimmed after 3 minutes without an answer, instead of 30.
- Keyboards with an I-CHIP receiver no longer show a fixed 80 % that was not their battery.

## [1.15.1] - 2026-12-28

- Incott mice disappear a few seconds after being switched off, instead of staying with their last level. When they fall asleep they are shown dimmed.

## [1.15.0] - 2026-12-27

- With many devices, sound outputs or printers, the panel no longer grows without limit: the list scrolls, with the Windows 11 scroll bar.
- The alert sliders look and move like the Windows ones, show the value above the thumb, follow the mouse and change in steps of 1 %. Clicking on their text no longer changes them.
- Works with screen readers, such as Narrator: every control in the panel and the icons on the taskbar are announced, and can be pressed.
- Text is drawn like in the Windows 11 panels, no longer thicker and narrower, and the shadow and the border of the panel match theirs.
- Light mode and the Windows contrast themes, both measured against the Windows 11 panels.

## [1.14.0] - 2026-12-27

- The icons also appear on the taskbars of the other displays, and the panel opens on the display where you click. It can be turned off in Taskbar › On every display.
- Lighter percentage next to the icons, and a thinner battery bar.
- The panel uses a third of the processor time or less while moving the mouse over it or refreshing.

## [1.13.0] - 2026-12-27

- The app is now in English too: Spanish on a Windows in Spanish, English on the rest.

## [1.12.0] - 2026-12-27

- Choose how the battery is shown on the taskbar: nothing, percentage, or a small bar under each icon.
- A small arrow next to the icon shows that a device is charging, instead of a bolt.
- The standalone app is now published as `DeviceControl-Portable.exe`.
- The repository, its documentation and the release notes are now in English.

## [1.11.2] - 2026-12-27

- Looking for updates no longer uses the GitHub API, which only allows 60 requests per hour from each connection.

## [1.11.1] - 2026-12-27

- Updates open from the version text at the bottom of the settings, which also announces a new version when there is one.
- Fixed: checking for updates highlighted the row below.

## [1.11.0] - 2026-12-27

- Automatic updates: once a day the app looks for a new version and lets you know. It only installs it when you ask, after verifying the download.

## [1.10.1] - 2026-12-27

- First public version: battery of wireless devices on the Windows 11 taskbar, with its own panel, sound output, printers, history and alerts.
