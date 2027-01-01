# What works, and where it was seen

"qemu" is the Android build of the core (armeabi-v7a, bionic) under qemu-arm in WSL, shown and touched by `tools/host.py` in the place of
Android's activity. "phone" is a Sharp A301SH (Snapdragon 8 Gen 2, Android 16), since 2026-12-30: the first one that Windows apps have run on.
An old phone, since 2027-01-01: a BlackBerry DTEK50 (Snapdragon 617, Android 6.0.1, Linux 3.10, 9.5 GB for everything).

## On the phone, 2026-12-30, Vindu 0.0.10

| What | Seen |
|---|---|
| appx to APK on the phone itself, and its installation | 15 packages, about ten seconds each |
| Apps that show their screens | all 15 below, and an Instagram client (its login page) |
| The first picture after the start | 1.05 to 1.4 s |
| A frame | 2 to 12 ms (median, by app), drawn by up to four of the cores that have 32-bit ARM; 140 to 220 MB of memory |
| Taps, a swipe with its inertia, Back; Gboard's letters, Russian ones too, and Backspace | TicTacToe, BatteryX, Notepad |
| Going away and coming back | BatteryX: the same process at the same place |
| Names by Android (with a VPN), HTTPS with Android's 120 authorities | 2048!: an answer of in.appcenter.ms |
| Passwords sealed by the real key store, over a restart and an update | `vault1` to `vault3` as an app: 15, 16, 32 |
| Sound | OpenSL ES played for TicTacToe's click (dumpsys audio); nobody has listened to it |

Not tried: turning the phone, a physical keyboard (`adb shell input text` lost every second letter).

## On the old phone, 2027-01-01, Vindu 0.0.11

| What | Seen |
|---|---|
| Khoilegram 2027.1.4.5 (Unigram for W10M with TDLib, Win2D, Microsoft.UI.Xaml 2.4) | its page for the phone number, drawn; the keyboard comes |
| The first picture after the start | 13 to 17 s with the files packed (Cortex-A53), 7 s when all of them were kept unpacked |
| Room | Vindu 190 MB, Khoilegram 62 MB; what is unpacked is kept only above Android's limit of 500 MB free |
| The kernel loses TPIDRURW | all 175 + 62 places of Khoilegram's two big DLLs go by the short way |

Installed by adb, the app converted on a PC (`Cli -packed`): the phone does not let Vindu install, "Unknown sources" is off. So the app's key is the PC's.

The same app in qemu: typing (the country follows the number), the list of countries, the page moves up for the keyboard and back, proxies can be added.
TDLib talks: through a SOCKS5 server on the PC it asked for 149.154.175.50:443 and sent its 152 bytes. Telegram itself was not reached: the network here
closes its addresses, for Windows without Vindu too. Nobody has signed in.

## Everything else

| What | Seen | Where |
|---|---|---|
| ntdll's loader, COM, Windows Runtime | `hello.exe` (5), `winrt.exe` (6), both also with `--teb-in-tls` (kernels that lose TPIDRURW) | qemu |
| Apps with their own screen, 2026-12-29 | 13 of the 16 below | qemu |
| Taps, swipes, scrolling with a finger and by itself, Back, typing with Backspace, arrows and Enter | Notepad, 2048!, BatteryX, Classic Color Lines, DeviceTest, mxAuthenticator, Butterscotch | qemu |
| Animations (storyboards, expressions, repeating ones) and gradients | LumiaClock, BatteryX, 2048! | qemu |
| Nothing is drawn while the app is away | LumiaClock | qemu |
| Sound by MediaPlayer (Media Foundation) | TicTacToe's Click.wav, heard sample for sample as it is in the package; no gaps | qemu |
| Sound by WASAPI and XAudio2 | `sound.exe` (7, 440.06 waves a second of 440), `xaudio.exe` (7, 660.97 of 660), with `tools/listen.sh` | qemu |
| Windows' decoders | `decode.exe` (7): two MP3 and a WMA out of apps, to their full length | qemu |
| Loads of several words at odd addresses, which Windows' kernel carries out | `align.exe` (9) | qemu |
| Winsock, names, pages by hand | `net.exe` (20), `web.exe` (5: example.com) | qemu |
| HTTP and HTTPS by WinINet and by Windows.Web.Http | `http.exe`, each way by itself (1, 2, 4, 8): TLS 1.2 by Windows' schannel, the certificate checked against the system's authorities | qemu |
| A certificate that nobody vouches for is refused | `http9.exe` (16), with `tests/tls-server.py` | qemu |
| Whether there is a network, over what, at what cost, and the change of it | `netinfo.exe` (31) | qemu |
| Passwords are kept between runs, sealed; nothing is written when they cannot be sealed | `vault1.exe` to `vault3.exe` (15, 16, 32), Oxidized | qemu; the sealing for Android with `tests/KeepTest.java` on a PC |
| Two threads that begin one thing (keyed events) | `once.exe` (4) | qemu |
| appx to APK | 393 packages: 316 made and accepted by Google's apksig, 76 refused rightly, 1 not opened by the test script because of its file name | PC |

## The apps

| App | |
|---|---|
| Classic Color Lines, LumiaClock, BatteryX, DeviceTest, mxAuthenticator, Notepad, UWP Tile Generator, Butterscotch | their screens, as far as they were walked through |
| TicTacToe | its menu with sound and the board; the board takes no marks (Win2D draws it; the gestures arrive), not looked into to the end |
| Dual Player | its first page and the player itself; no tune was opened in it |
| Airwaves | its page, which says that there is no radio |
| Win10Drive | its page that asks to sign in; signing in fails, it needs a page of the web |
| 2048! | also gets an answer by HTTPS from its own service (401: its key is no longer taken there) |
| WinArchive | its page and "connection_error": it finds api.winarchive.org, which did not answer a PC without Vindu either (2026-12-29) |
| Oxidized | its page of welcome; "Sign in" opens a WebView, and with it the app ends (c0000409 in EdgeManager.dll) |
| Total Commander | does not start: IL, needs the CoreCLR stage |

Seen to fail in earlier runs and not looked into to the end: Kikoriki Art Games, GrizzlyMusic (not tried again since there is sound), KioskBrowser, GrayBlueSky, Vivid Browser,
MuPen64Plus, PassKeep, Ping, Yandex Weather, AIDA64 (IL). Translator, Cartoon Capers and Zip Opener need framework packages that are not here.

## Known gaps

- **No AAC and no H.264** (.m4a, .mp4): Microsoft's decoders for them ask the kernel about their licence in an encrypted way that Vindu does not
  answer. They are to go to Android's own decoders. MP3, WMA and WAV are decoded.
- C++ apps of 8.1 (OpenTyrian, Minecraft PE, DOSBox) end while they start: c000027b, or a DLL that is not here.
- Apps speak English on a Russian phone, and see a full battery that is "not present": language and battery are not passed on yet.
- No server sockets of the Windows Runtime, WebSockets, background transfers or pings were tried; Android's proxy is not taken over; TLS 1.3 is not in this Windows.
- **No WebView** and nothing else that shows pages of the web (WebAuthenticationBroker): an app that makes one ends. No camera, microphone, sensors, radio.
- Tiles, badges, toasts and background tasks are taken and forgotten.
- The picture is drawn by the processor, 720 points wide.
- Of the compositor: the kinds of easing other than linear, Bezier, step and power are drawn as a square; an expression with an operation
  that is not known leaves the property as it was, and says so in the log.
- Phones without 32-bit ARM are refused with a reason.
- Store-encrypted packages (.eappx) and .xap are refused with a reason.
