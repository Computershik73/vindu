# Vindu

**Windows 10 Mobile apps on Android, without Windows 10 Mobile.** Vindu ("window" in Norwegian) is
[Megler](https://github.com/Computershik73/megler-w10m) the other way round: an app's own ARM code runs on the phone's
processor, together with the user-mode DLLs of Windows it was made for, and Vindu stands in for what is under them: the NT
kernel, the window manager, the drivers. No Windows boots and nothing is emulated on a processor that runs 32-bit ARM.
Windows Phone 8.1 and 7.x are to follow on the same base.

**State, 2026-12-30: apps show their screens.** XAML apps start in a second, draw, scroll and take touches and typing on a
phone (Android 16, Snapdragon 8 Gen 2). There are sound and network (HTTP, HTTPS, sockets).
[docs/STATUS.md](docs/STATUS.md) says exactly what has been seen working and where.

| | |
|---|---|
| `core/nt/` | the NT layer: memory, PE images, threads, waits, files, registry, exceptions, system calls (C++, ARM assembly) |
| `converter/` | makes an APK of an .appx or .appxbundle, on the phone and on a PC (Java 8, nothing else needed) |
| `android/` | the Android app: the library of Windows apps, the installer, the check of the phone; the stub in each converted app |
| `guest/` | Vindu's own Windows DLLs: the window manager (`minuser`), services and the shell's classes (`vindurt`), the sound device (`mmdevapi`) and what goes with it (C, C++; MSVC for ARM) |
| `tests/win/` | small programs for Windows on ARM that say whether the core is right |
| `tools/` | building, running under qemu-arm, making the system folder, looking into Windows' DLLs |

## Putting it on a phone

On the phone, signed in to GitHub: [the latest release](../../releases/latest), `Vindu-<version>-personal.apk`, open it. Windows' files are in it, nothing else is needed.
Then give Vindu an `.appx` or `.appxbundle` for ARM. A newer version goes over the older one, and the apps stay. Android 5 or later, on a processor that
still runs 32-bit ARM.

## Microsoft's files

**This repository is private, and has to stay so: the personal APKs of its releases hold Microsoft's files, for their owner alone.** Before it is ever opened to
others, its releases go. The source has none of these files. `tools/make-root.py` and `tools/registry.py` make the system folder out of
**your own** Windows 10 Mobile packages (the `.cab` files of an update); what they make stays with you.

## Building

Git Bash on Windows, with the Android NDK r21e, build-tools 29.0.3, platform android-30, JDK 8, Visual Studio 2022 with the
14.44 ARM tools (for the tests), WSL with qemu-user, 7-Zip.

```
python tools/make-root.py --zip build/vindu-system.zip <folder with .cab files> build/root combase.dll windows.globalization.dll windows.web.dll modernapiexthost.dll rpcss.dll
python tools/registry.py <folder with .cab files> build/root
bash tools/build-core.sh
bash tools/build-tests.sh
bash tools/run.sh build/tests/hello.exe      # 5 is right
bash tools/run.sh build/tests/winrt.exe      # 6 is right
bash tools/build-android.sh                  # build/Vindu-<version>.apk, without the system files
SYSTEM=build/vindu-system.zip bash tools/build-android.sh   # build/Vindu-<version>-personal.apk, with them: for you alone
```
