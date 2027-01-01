# Contributing to Device Control

Thanks for your interest! Every kind of help is welcome: trying your devices, bug reports, ideas and code.

## Ways to contribute

| What | How |
| --- | --- |
| Confirm a device | Most of the [compatible devices](docs/DEVICES.md) have not been tried on hardware. Open an issue with the **Device** template, whether yours works or not. |
| Report a bug | Open an issue with the **Bug report** template. |
| Suggest a feature | Open an issue with the **Feature request** template. Mock-ups help. |
| Code | Open an issue first for anything that is not trivial, then a pull request. |

## Development setup

Windows 11, with MinGW-w64, CMake and Ninja:

```
cmake -G Ninja -S . -B build -DBUILD_TESTS=ON
ninja -C build
ctest --test-dir build --output-on-failure
```

The executables are left in `dist`.

- `-DTEST_IDENTITY=ON -DOUT_DIR=<folder>` builds a copy with another identity, to try it without touching the installed one.
- `DeviceControl.exe --dump` prints what it reads from each device.
- `DeviceControl.exe --test-alert`, with the app running, forces the low battery alert; with `full` after it, the full charge one.
- `DeviceControl-Setup.exe /S` installs without asking.

## Code guidelines

- **C++17 and the Windows API**, with no frameworks or other dependencies. The executables are static and must run on a clean Windows 11.
- **No warnings:** CI fails with any.
- **Where things go:**
  - `src/devices/`: reading the devices. One file for each protocol in `drivers/`, which names its source at the top.
  - `src/`: the interface (`strip.cpp` is the taskbar; `flyout.cpp`, the panel), history, alerts and updates.
  - `src/setup/`: the installer.
  - `tests/`: tests of the logic that needs neither Windows nor a device.
- **Only read.** The app never changes a setting of a device on its own. The noise control of headphones is the one exception, and only when the user picks a mode.
- **When in doubt, show nothing.** An answer that does not fit the protocol gives no level, rather than a wrong one.
- **Do not wake devices up.** Ask as seldom as the protocol allows, and never wait without a limit for an answer.
- **Text:** everything the user sees is in Spanish and English, with `T(L"español", L"English")`. Code, comments and documentation are in English.

## Branches and commits

- `main` is always releasable. Work in short-lived branches: `feat/…`, `fix/…`, `perf/…`, `refactor/…`, `docs/…`, `test/…`, `chore/…`.
- Commit messages and pull request titles follow [Conventional Commits](https://www.conventionalcommits.org/), in English and in the imperative:
  ```text
  feat(devices): read the Pulsar X3
  fix(updater): keep the version already found when a check fails
  ```
  Usual scopes: `devices`, `noise`, `taskbar`, `panel`, `alerts`, `history`, `sound`, `printers`, `updater`, `setup`.
- Pull requests are squash-merged once CI passes, so the title becomes the commit on `main`.

## Pull requests

- One topic per pull request; small is better.
- Describe what changed and why, and how you tested it: device, connection and version of Windows.
- Add screenshots for visual changes.
- Add what users will notice to `[Unreleased]` in `CHANGELOG.md`, and new models to `docs/DEVICES.md`.

## Versions and releases

Device Control follows [Semantic Versioning](https://semver.org/).

1. Change the version in `src/app.h` and `res/app.rc`, and move `[Unreleased]` in `CHANGELOG.md` to the new version, with its date.
2. Once merged, tag the commit and push the tag: `git tag -a v1.2.3 -m "Device Control 1.2.3"` and `git push origin v1.2.3`.

GitHub builds and publishes it (`.github/workflows/release.yml`), with that section of the changelog as its description.

- **Every installed app is offered the version as soon as it is published.** They read `version.txt` from the latest release, with the version number and the
  SHA-256 of `DeviceControl-Setup.exe`, so both have to be in it and keep their names.
- `APP_REPO`, in `src/app.h`, is the repository where they look. If empty, the app is built without updates.
- That run also leaves the winget manifests, filled in from `.github/winget`, ready to be sent to `microsoft/winget-pkgs`.

## License

By contributing, you agree that your contributions are licensed under the project's license, the [GPLv3](LICENSE).
