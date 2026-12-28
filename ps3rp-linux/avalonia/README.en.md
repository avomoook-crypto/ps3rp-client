# PS3 Remote Play

English · [Русский](README.md)

The C# and Avalonia client uses the PREMO and FFmpeg implementation in
`ps3rp-linux/src`. The desktop target supports Linux, Windows and macOS.
Android shares the UI and native core and plays audio through AudioTrack.

## Connect and play

1. Open **Network → Remote Play** on the PS3.
2. Select **Set up connection** and import the `config` file from
   `ps3rp-linux` for a device already paired with your PS3. On Linux the
   default is `~/.config/premo-linux/config` or
   `$XDG_CONFIG_HOME/premo-linux/config`. The file contains pairing credentials.
3. Select **Find PS3** or enter its IPv4 address. Leave the address blank to
   discover the console when connecting. Save the profile and select **Connect**.

**Settings** contains the interface language, video resolution, bitrate, audio
and stick dead zone. Choose English, Russian or the system language.
Under **Controls**, select a binding and press a key or gamepad button.
Keyboard bindings follow physical key positions when you switch keyboard
layouts. Right-click or long-press a binding to remove it, or select
**Reset defaults** to reset both devices' bindings.

Connect a USB gamepad or pair one over Bluetooth in your device settings.
The standard mapping handles the sticks, D-pad, buttons and L2/R2 triggers.
With the default Start and Select mappings, pressing them together sends the PS
button. Desktop uses SDL2 gamepad mappings. For generic joysticks without an
SDL mapping, the first four axes act as sticks, the first hat acts as the
D-pad, and Raw1–Raw32 can be mapped manually. One gamepad is used at a time.

## Linux

Install the .NET 8 SDK and development packages for SDL2, FFmpeg and OpenSSL,
plus a C++ compiler, make and pkg-config. From the `ps3rp-linux` directory run:

```sh
make avalonia-native
dotnet run --project avalonia/Desktop/Desktop.csproj \
  -p:PremoNativeDir="$PWD/avalonia/build/native"
```

On NixOS run both commands in `nix-shell` so the compiler and Avalonia can find
their native libraries. Launch the client from your graphical desktop session.

## Windows and macOS

Install the .NET 8 SDK, CMake, a C++ compiler, pkg-config, SDL2, FFmpeg and
OpenSSL for the same architecture as .NET. On Windows, MSYS2 UCRT64 provides
the compiler and native libraries. Run CMake from its terminal. On macOS,
use dependencies visible through pkg-config.

From `ps3rp-linux/avalonia` run:

```sh
cmake -S Native -B build/desktop -DCMAKE_BUILD_TYPE=Release
cmake --build build/desktop --config Release
cmake --install build/desktop --config Release --prefix "$PWD/build/native"
dotnet run --project Desktop/Desktop.csproj -p:PremoNativeDir="$PWD/build/native"
```

Keep dynamic dependencies available to the OS loader. On Windows, keep the
UCRT64 `bin` directory on `PATH` or place the required DLLs beside the app.

## Android

The project targets Android 7.0 (API 24) or later. Install the .NET 8 SDK with
the Android workload, Android SDK (platform and build tools 34), JDK 17,
Android NDK, CMake and pkg-config. From `ps3rp-linux/avalonia` run:

```sh
dotnet workload restore Android/Android.csproj
export ANDROID_NDK_HOME=/absolute/path/to/android-sdk/ndk/28.2.13676358
scripts/build-android-native.sh arm64-v8a
dotnet build Android/Android.csproj -c Debug -p:AndroidPackageFormats=apk
```

The script builds shared FFmpeg libraries and statically links OpenSSL Crypto
into the native bridge. For an x86-64 emulator, pass `x86_64` to the script and
add `-r android-x64` to the build command. The signed debug APK is placed under
`Android/bin/Debug/net8.0-android/<RID>/`.

On GitHub, open **Actions → Build clients → a successful run → Artifacts →
ps3rp-android-arm64**. The archive contains `ps3rp-android-arm64-debug.apk`.
Pushing a `v*` tag publishes this APK as a prerelease after successful builds.
Debug signing keys may differ between CI runs. Keep a copy of your pairing
profile before uninstalling an older build, because Android removes app data
when the app is uninstalled.

The APK uses [FFmpeg 8.1.1](https://ffmpeg.org/releases/ffmpeg-8.1.1.tar.xz)
under LGPL 2.1 or later and
[OpenSSL 3.6.2](https://github.com/openssl/openssl/releases/tag/openssl-3.6.2)
under Apache 2.0. The CI artifact includes the corresponding dependency sources
and notices.
