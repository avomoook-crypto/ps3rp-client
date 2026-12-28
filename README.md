# PS3 Remote Play

English · [Русский](README.ru.md)

A client for streaming from your PlayStation 3 over the local network. It
combines a C# / Avalonia interface with the native PREMO and FFmpeg core.
Targets include Linux, Windows, macOS and Android.

- Connection setup imports a profile for a device already paired with your PS3
  and can discover the console on the local network.
- Settings and control bindings are shared across platforms. The UI supports
  English, Russian and the system language.
- USB and Bluetooth gamepads are supported through SDL2 on desktop and Android
  input APIs on mobile.

## Android APK

Open **Actions → Build clients**, choose a successful run and download the
**ps3rp-android-arm64** artifact. It contains `ps3rp-android-arm64-debug.apk`
and the dependency source archives and notices. Tags beginning with `v` also
publish the APK in **Releases** as a prerelease.

## Setup and builds

[Connection, controls and build instructions](ps3rp-linux/avalonia/README.en.md)

The default pairing profile location on Linux is
`~/.config/premo-linux/config`. Keep that file private.

APK builds use [FFmpeg](https://ffmpeg.org/) under LGPL 2.1 or later and
[OpenSSL](https://openssl.org/) under Apache 2.0. The build instructions specify
the corresponding sources and the build script.
