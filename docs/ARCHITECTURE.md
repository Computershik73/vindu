# How Vindu runs a Windows app on Android

## What the apps are

417 packages from one collection, read by `tools/survey.py` (2026-12-29):

| Windows | Apps | Their code | Their screens |
|---|---|---|---|
| 10 Mobile | 140 | .NET Native 96, C++ 21, IL 12, HTML 11 | XAML in 125, Direct3D 11 in 31 |
| Phone 8.1 | 101 | IL 86, C++ 12, HTML 3 | XAML, Direct3D 11 |
| Phone 8.0 | 53 | IL | Silverlight |
| Phone 7 | 123 | IL | Silverlight 93, XNA 30 |

Two things follow. **XAML is the platform**: an own version of it would be the largest part of the work and never quite right.
And **.NET Native is ordinary ARM code**: two thirds of the Windows 10 apps need no .NET runtime from Vindu.

## The cut

So the cut is made where Megler makes it, under the system's own libraries:

```
  the app (.appx, unchanged)
  Windows.UI.Xaml, combase, d3d11, KernelBase ... ntdll     the phone's own DLLs, unchanged
  ------------------------------------------------------    1324 stubs: mov ip, #number; svc #1; bx lr
  Vindu: NT system calls, win32k, drivers                   core/nt
  Linux, bionic, Surface, OpenGL ES / Vulkan, AAudio        Android
```

The 15063 image's `ntdll` (913 stubs, 456 calls) and `win32u` (411) enter the kernel in one way only. When an image is mapped,
each stub's `svc` becomes a jump to Vindu (`patchCalls`, pe.cpp); numbers are read from the image, so another build brings its
own. Windows' loader, heaps, thread pool, exceptions and COM are Windows' own.

The same image has the whole of Silverlight, the phone's .NET and XNA (`AGCore`, `System.Windows.ni`, `Microsoft.Phone.ni`,
`coreclr`, `Microsoft.Xna.Framework.*`), with which Windows 10 Mobile runs apps for 7.x and 8.x. That is the way to these.

## The processor

- **TEB**: Windows keeps it in `TPIDRURW`. Linux leaves that register to programs and keeps it per thread; the C library has
  `TPIDRURO`. Both live side by side with nothing rewritten. Kernels before 3.11 or so lose `TPIDRURW` (the first phone with one: a BlackBerry DTEK50);
  there every read of it is led to a few instructions behind the image (pe.cpp, patchTeb), and in images over 16 MB by way of memory below 64 KB.
- **Calls** go over to the host's stack in cpu_arm.S; no floating-point value crosses, so Android's softfp and Windows'
  hard-float never meet.
- **Memory**: the guest's is below 2 GB, as on the phone. Shared data is at 0x7FFE0000.
- **Faults** become `KiUserExceptionDispatcher` calls; `__try/__except` is Windows' own unwinder.
- **Phones without 32-bit ARM** need a translator behind the same border (guest addresses are 32-bit numbers everywhere in
  the core for that). Not begun.

## An app becomes an Android app

`converter/` writes the APK itself: binary manifest, resources, icon, signatures (scheme 2 and JAR). It runs on the phone.

- One Android package per Windows family: `app.vindu.a.<name>.p<publisher id>`, its own icon, name (from `resources.pri`, in the
  app's languages), permissions (from its capabilities) and links (from its protocols).
- The app's files are stored unpacked and page-aligned, and are read where they are (`--zip`, archive.cpp).
- **Where room is short** they stay packed in the APK (`Options.packed`), and so do Windows' files in Vindu's own (`Files.packed`: below 1400 MB free).
  What is opened is unpacked then (archive.cpp) and kept in the app's cache for the next start as long as Android does not call the disk low; what is
  beyond that has no name and goes when it is closed. Nothing else differs: one app, Khoilegram, needs 276 MB of it and starts in 13 s instead of 7.
- The code in it is a stub that takes the runtime from the installed Vindu, so an update of Vindu is one for every app.
- The key is made on the phone and kept in Vindu's files. **An app can be updated only by the same key**: it has to be part of
  any backup or move to another phone.

## The program and who shows it

The Windows program is a process of its own (`libvindurun.so`, 32-bit whatever the phone is), started by the app's activity
(`runtime/AppHost.java`, `jni/show.c`). Between them is a pair of sockets that keeps messages apart (link.cpp) and three pictures in shared
memory. Windows' files are read out of one image that Vindu keeps and lends to its apps (`SystemProvider`), the app's own out of its APK;
what it writes goes to its private folder. In the tests `tools/host.py` has the activity's end of the line.

## Windows' services and the shell

- `guest/minuser` is Vindu's user32: windows, queues, pointers, keys. A pointer's state is kept with each message, and a thread that asks is told of
  the message it has at hand. DirectManipulation sees a window's pointers first and says of each what becomes of it (#2503 to #2505, #2587).
- `guest/vindurt` runs the services (RPC, DCOM, fonts) in the app's process and has the classes that are the shell's on a phone: status bar, back
  button, keyboard pane, tiles, background tasks. `package.cpp` puts them where Windows looks for a class.
- Letters come to a text box as WM_CHAR, other keys through CoreWindow's KeyDown. On a phone the shell's text service does both; two patches in memory
  (pe.cpp) make XAML take the way that it has for a desktop.
- XAML learns of the keyboard by an interface that no header has (`IXamlPane` in inputpane.cpp) and brings the text box out from under it.
- Resources of a framework package (Microsoft.UI.Xaml) are found with the help of StateRepository, a service; packages.cpp answers in its place out of
  the app's own list, and `package.cpp` writes the folders of the frameworks into the registry.
- The package's identity is a container in the section that Windows itself reads (DEPG, RESP); its settings are app hives (registry.cpp).

## The compositor

dcomp.cpp reads the commands that dcomp.dll writes for win32kbase, compose.cpp draws. The numbers of types and properties were found by watching.

| Resource | |
|---|---|
| 0x1F, 0x20 | a visual, one with a brush. 0..2 offset, 0x15, 0x16 size, 0x17 opacity, 3 transform, 6 clip, 0x19 the offset as a vector |
| 0x52, 0x54, 0x56, 0x57, 0x58 | brushes: color, surface, mask, linear gradient (its colors are a row of a texture), nine grid (frames) |
| 0x45 | what a finger moves: DirectManipulation's channel writes it, the app's has it by a handle that SHARE gives |
| 0x6F | an expression: a program for a stack, in a shared section (0x64). 0..8 a constant, 9 a value asked for, 0xC to 0x10 minus, + - * /, 0x23 sine, 0x25 cosine, 0x3E, 0x3F a vector, 0x44 a 3x2 of numbers, 0x45 a 4x4 of a 3x2, 0x47 scale, 0x49, 0x4B translation, 0x4C a turn about an axis, 0x4E parts of a vector |
| 0x70 | keyframes, 0x30 bytes each: time, easing, value |
| 0x5D | a curve of time: polynomials and "again from here" |
| 0x77 | a set of properties, which the others read and write |

XAML goes in step with the screen by NtDCompositionWaitForChannel; dcomp.dll frees the pictures that are not shown any more by NtDCompositionCurrentBatchId(1), and
commits without end when it is told of none. A commit without anything new is answered at the next frame and not drawn. A frame is drawn in bands by several threads.

What a channel sends is seen with its own commit and not before (`made`, `resources`): a channel may keep changes for long, and the others do not wait for it.

"Above nobody" puts a child under all the others, "below nobody" over them.

## Sound

```
  MediaPlayer, MediaElement, AudioGraph, XAudio2, Media Foundation with its decoders       Windows' own, unchanged
  guest/mmdevapi    the one sound device (WASAPI): every stream of the process is mixed on one thread, 48000 x 2 x 16 bits
  core/nt/sound.cpp    a ring in shared memory, 40 ms ahead; without a player it goes by the clock
  android/jni/sound.c  takes 10 ms at a time out of it and gives them to OpenSL ES (in the tests: tools/host.py, into a .wav)
```

- Windows asks others whether an app may be heard; here it always may. `guest/vindurt/sound.cpp` answers for the audio service (its RPC interface, by hand),
  `guest/mfpalwp` for the phone's media service, `guest/mediaservice` keeps the properties of the buttons over the lock screen, `guest/avrt` lifts threads.
  The services AudioSrv, MediaService and the like "run" without their DLLs (`hollow`, services.cpp).
- A stream's clock is what the ear has heard: frames read, less what lies in the ring and at Android's.
- When the app is not seen its sound rests, unless its manifest says that it plays in the background.
- mfcore.dll checks its own code: marks (`--at`) in the wrong part of it end the process at mfcore+3d656. `tools/entries.py` takes a range.

## The network

```
  HttpClient, WinINet, WinHTTP, Winsock                                                    Windows' own, unchanged
  core/nt/net.cpp      \Device\Afd: Winsock's requests carried out with Linux' sockets, one thread waits for all that is not ready
  guest/dnsapi         names: asked of the phone (NtVinduResolve, a message to show.c, which has Android's DNS, VPN and private DNS)
  guest/sspicli        TLS: Windows' schannel.dll in the app's own process, with a small LSA around it
  core/nt/trust.cpp    whom to trust: Android's authorities, as crypt32.dll looks for them in the registry
  guest/iphlpapi       interfaces, addresses, changes; guest/vindurt/network.cpp: NetworkInformation. Both from NtVinduNet
```

- In Windows schannel is two halves, one in lsass.exe and one in the program. Here both are in the program: `ClientCallback` calls the other half, whose
  answer lies in whole pages and is to be carried over; the bits 0x60000000 of a buffer's kind are the LSA's own and must not reach the program, or it
  misses the bytes that were too many (SECBUFFER_EXTRA). `LsaPid` in the registry is the program's own number, so that ncryptprov.dll asks no key service.
- ConnectEx is never done at once, even to the phone itself: wininet.dll waits to be told.
- rpcrt4.dll gives the token attribute of a message no room on a client's port, though it says that it has: writing it spoils the stack (alpc.cpp).
- A page of an image that was made writable is told of as an ordinary writable one: iertutil.dll ends the process if it hears "copy on write".
- No proxy is looked for: `DefaultConnectionSettings` says "straight". Android's own proxy, if it has one, is not told yet.
- lsasrv.dll and samsrv.dll are stand-ins of a few lines: schannel wants them loaded.

`tools/check.sh` runs all of `tests/win`: `net.exe` (Winsock, 20), `web.exe` (a page by hand, 5), `http.exe` (WinINet and HttpClient, http and https; `http9.exe`
goes to a server that nobody vouches for and must be refused), `netinfo.exe` (31).

## Passwords

`PasswordVault` asks a service in lsass.exe, which has a file for each user under a key of the user's. Here the two classes are Vindu's own
(`guest/vindurt/vault.cpp`) with the service's rules: a resource and a name are compared without regard to case, 0x80070490 for what is not there, found
credentials come without their passwords. The file is the app's own, `SystemAppData/vault.dat`; `core/nt/vault.cpp` writes it and has it sealed by whoever shows
the program (messages 10 and 102): on a phone `runtime/Keep.java`, AES-GCM with a key that Android's key store gives to nobody (Android 5: a pair of keys that
seals a key for each time). When a phone cannot seal, nothing is written and the app has its passwords until it ends. `tools/host.py` plays the key store in the
tests; only a program that nobody shows writes them unsealed, which is a developer's own run.

`tests/KeepTest.java` tries Keep's sealing with a PC's keys; the key store itself can be tried on a phone alone.

## Looking into it

On a phone: `adb shell setprop debug.vindu.log "--snaps"` gives the next apps that are started more options of vindu-run (`--snaps --dump 20`: all stacks after
20 s, and the end) and puts their log into `/sdcard/Android/data/<app>/files/vindu.log`; `""` turns it off. `adb logcat -s Vindu` says when the first picture came.


`tools/try.sh <package>` runs a package with a script of touches (`SCRIPT="26:tap:360,700 31:type:Hello 35:key:8 40:shot:last 41:end"`), `tools/tryall.sh`
many of them and puts their pictures on one sheet. `PACKED=300` makes it a phone with little room. `--snaps` tells of every .NET exception and refused interface, `--at marks.txt` of every pass
through a place in a DLL (`tools/path.py` makes marks for a whole function). `TALK=1 tools/build-guest.sh minuser` logs all messages.

## What comes next

1. Pages of the web (WebView, WebAuthenticationBroker), without which nobody signs in. The phone's language and battery. Turning.
2. Direct3D 11 on the phone's GPU. 3. CoreCLR: the IL apps of 10 and 8.1, then .xap.
4. The .cab files read on the phone itself, so that no PC is needed. 5. A translator for phones without 32-bit ARM.
6. Android's decoders for AAC and H.264, its proxy, the microphone, the buttons over Android's lock screen, giving way to a call.
