# Vindu

**English** | [Русский](README.ru.md)

**Windows 10 Mobile apps on Android, without Windows 10 Mobile.** Vindu ("window" in Norwegian) is
[Megler](https://github.com/Computershik73/megler-w10m) the other way round: an app's own ARM code runs on the phone's
processor, together with the user-mode DLLs of Windows it was made for, and Vindu stands in for what is under them: the NT
kernel, the window manager, the drivers. No Windows boots and nothing is emulated on a processor that runs 32-bit ARM.
Windows Phone 8.1 and 7.x are to follow on the same base.

**State, 2027-01-01: apps show their screens.** XAML apps start, draw, scroll and take touches and typing on two phones: a new one (Android 16,
Snapdragon 8 Gen 2, about a second to the first picture) and an old one (BlackBerry DTEK50, Android 6, 13 seconds and more for a big app). There are
sound and network (HTTP, HTTPS, sockets). [docs/STATUS.md](docs/STATUS.md) says exactly what has been seen working and where.

Not there yet: pages of the web inside apps (WebView) and signing in through them, AAC and H.264, apps of Windows Phone 8.1 and 7.x.

| | |
|---|---|
| `core/nt/` | the NT layer: memory, PE images, threads, waits, files, registry, exceptions, system calls (C++, ARM assembly) |
| `converter/` | makes an APK of an .appx or .appxbundle, on the phone and on a PC (Java 8, nothing else needed) |
| `android/` | the Android app: the library of Windows apps, the installer, the check of the phone; the stub in each converted app |
| `guest/` | Vindu's own Windows DLLs: the window manager (`minuser`), services and the shell's classes (`vindurt`), the sound device (`mmdevapi`) and what goes with it (C, C++; MSVC for ARM) |
| `tests/win/` | small programs for Windows on ARM that say whether the core is right |
| `tools/` | building, running under qemu-arm, making the system folder, looking into Windows' DLLs |

## Vindu and WinDroid

[WinDroid](https://github.com/WindySha/WinDroid) has the same idea: Windows' own programs over an NT layer that lives in an Android app, without root and
without a virtual machine. It brings up the whole of Windows 10 Mobile. Vindu leaves Windows out and brings **the app**.

| | Vindu 0.0.11 | WinDroid 0.8.2 |
|---|---|---|
| **What you get** | Every Windows app becomes an Android app: its own icon, its own place among the recent apps, uninstalled like any other | One Android app with all of Windows in it; Windows apps are opened from its Start |
| **From the icon to the app** | Nothing has to start first: 1.05 to 1.4 s to the first picture on a Snapdragon 8 Gen 2; 13 to 17 s for a big app on a phone of 2016 | Windows starts first; setting it up takes one to three minutes the first time |
| **32-bit ARM apps** | Run as they are, on the phone's processor | Are translated; the same small app starts in 3.9 s, against 1.1 s when made for ARM64, and takes about three times the memory |
| **Android** | 5 or later; seen on phones with 6 (Linux 3.10) and 16 | 9 or later, 8.1 with an APK built by yourself; 8.1 to 11 tried in virtual machines only |
| **Room** | About 190 MB with Windows' files packed, 680 MB unpacked, and the apps | 4 to 5 GB free, of which Windows takes about 2.6 |
| **Settings of Android** | None to change | *Disable child process restrictions* in the developer options, or fewer apps stay open |
| **Apart from each other** | Every Windows app has an Android sandbox of its own, and only the permissions that it asks for | All Windows apps share the sandbox and the rights of one Android app |
| **How many apps** | As many as the phone holds | 20 from outside the Store, about 8 of them free |

What this way promises: Windows apps that live next to Android's own instead of in a second system; old and small phones; an app that ends takes nothing else with
it; one update of Vindu is an update for every app. Windows Phone 8.1 and 7.x are to come on the same base.

**Where WinDroid is ahead today:** ARM64 apps, and phones whose processor has no 32-bit ARM any more (Vindu does not run there; it would need a translator). Start,
Edge and the rest of Windows itself, pages of the web inside apps, `.xap` packages, H.264 and AAC, camera, sensors and battery, and many more apps tried. Whoever wants
Windows 10 Mobile itself on a phone wants WinDroid.

As of 2027-01-01. Vindu's figures are from [docs/STATUS.md](docs/STATUS.md), WinDroid's from its README and
[known issues](https://github.com/WindySha/WinDroid/blob/main/KNOWN-ISSUES.md); nobody has measured both on the same phone.

## Putting it on a phone

Android 5 or later, on a processor that still runs 32-bit ARM.

1. Build `Vindu-<version>.apk` (below) and install it. What each version brought is in [the releases](../../releases).
2. Make `vindu-system.zip` on a PC out of your own Windows 10 Mobile packages (below), copy it to the phone and choose it in Vindu, "Windows system files" in the menu. It takes about 500 MB there.
3. Give Vindu an `.appx` or `.appxbundle` for ARM: it makes an Android app of it and installs it.

A newer version goes over the older one, and the apps stay. Make `vindu-system.zip` anew with it: Vindu's own Windows DLLs are in there.

## Microsoft's files

Neither the source nor `Vindu-<version>.apk` has any. `tools/make-root.py` and `tools/registry.py` make the system folder out of **your own**
Windows 10 Mobile packages (the `.cab` files of an update), and what they make stays with you: so does a `-personal.apk`, which has these files inside.

## Building

Git Bash on Windows, with the Android NDK r21e, build-tools 29.0.3, platform android-30, JDK 8, Visual Studio 2022 with the
14.44 ARM tools (for `guest/` and the tests), WSL with qemu-user, 7-Zip.

```
python tools/make-root.py <folder with .cab files> build/root combase.dll windows.globalization.dll windows.web.dll modernapiexthost.dll rpcss.dll
python tools/registry.py <folder with .cab files> build/root
python -I tools/frameworks.py build/frameworks <folder with the .appx files of the library packages>
bash tools/build-guest.sh
python tools/image.py --packed build/vindu-system.zip build/root=Windows,registry.txt build/frameworks
bash tools/build-core.sh
bash tools/build-tests.sh
bash tools/run.sh build/tests/hello.exe      # 5 is right
bash tools/check.sh                          # all the tests, each with its right answer
bash tools/build-android.sh                  # build/Vindu-<version>.apk, without the system files
SYSTEM=build/vindu-system.zip bash tools/build-android.sh   # build/Vindu-<version>-personal.apk, with them: for you alone
```
