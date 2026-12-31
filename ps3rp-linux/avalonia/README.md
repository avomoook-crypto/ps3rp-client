# PS3 Remote Play

[English](README.en.md) · Русский

Клиент C# / Avalonia использует существующие PREMO и FFmpeg из `ps3rp-linux/src`.
Настольное приложение рассчитано на Linux, Windows и macOS. Android использует
тот же интерфейс и нативное ядро, а звук выводит через AudioTrack.

## Подключение и управление

1. Включите дистанционное воспроизведение в меню **Сеть** на PS3.
2. Нажмите **Настроить подключение** и выберите файл `config` от
   `ps3rp-linux`. Стандартный путь в Linux — `~/.config/premo-linux/config`.
   Список команд для подготовки профиля показывает `./ps3rp-linux --help`. При переносе файла на Android
   выбирайте его через системный диалог. В файле находятся данные сопряжения.
3. Нажмите **Найти PS3** или задайте IPv4-адрес вручную. При пустом адресе
   клиент ищет консоль при подключении. Сохраните профиль и нажмите **Подключиться**.

Разрешение, битрейт, звук и мёртвая зона стиков находятся в **Настройках**.
Язык можно выбрать в **Настройки → Интерфейс**. Доступны русский, английский и язык системы.
В **Управлении** нажмите на текущее назначение и затем на клавишу или кнопку
геймпада. Клавиатурные назначения сохраняются при смене раскладки ОС.
Чтобы очистить назначение, откройте контекстное меню правой кнопкой
мыши или долгим нажатием. Кнопка **По умолчанию** восстанавливает обе раскладки.

Подключите геймпад по USB или сопрягите его по Bluetooth в настройках ОС.
Стандартная раскладка передаёт обе пары осей стиков, крестовину, кнопки и
триггеры L2/R2. При стандартных назначениях Select и Start их одновременное
нажатие вызывает кнопку PS. На ПК контроллеры из базы SDL уже имеют готовую
раскладку. У обычных джойстиков без раскладки SDL первые четыре оси идут на
стики, первый hat — на крестовину, а кнопки Raw1–Raw32 можно назначить вручную.
Клиент использует один геймпад за раз.

## Linux

Нужны .NET 8 SDK и зависимости из [основного README](../README.md).
Из каталога `ps3rp-linux` выполните:

```sh
make avalonia-native
dotnet run --project avalonia/Desktop/Desktop.csproj \
  -p:PremoNativeDir="$PWD/avalonia/build/native"
```

На NixOS выполните обе команды из `nix-shell`. Он добавляет библиотеки
сборки и системные зависимости Avalonia. Графический клиент запускается в
сеансе рабочего стола. Библиотека и остальные файлы, расположенные в `PremoNativeDir`,
копируются в каталог приложения при сборке и публикации.

## Windows и macOS

Нужны .NET 8 SDK, CMake, компилятор C++, pkg-config, FFmpeg, SDL2 и OpenSSL
той же архитектуры, что и .NET. На Windows используйте, например, среду MSYS2
UCRT64 с зависимостями UCRT64 и запускайте CMake из её терминала.
На macOS используйте библиотеки, видимые через pkg-config.

Из каталога `ps3rp-linux/avalonia` выполните:

```sh
cmake -S Native -B build/desktop -DCMAKE_BUILD_TYPE=Release
cmake --build build/desktop --config Release
cmake --install build/desktop --config Release --prefix "$PWD/build/native"
dotnet run --project Desktop/Desktop.csproj -p:PremoNativeDir="$PWD/build/native"
```

Динамические зависимости (FFmpeg, OpenSSL, SDL2 и зависимости компилятора)
должны быть доступны загрузчику ОС. На Windows используйте каталог `bin` из
UCRT64 в `PATH` при запуске или положите нужные DLL рядом с приложением.

## Android

Нужны .NET 8 с workload `android`, Android SDK/JDK, CMake, pkg-config и
Android NDK. Минимальная поддерживаемая версия устройства — Android 7.0
(API 24). По умолчанию собирается APK для ARM64. Версию для x86-64 можно
собрать, передав `-r android-x64`.

Из каталога `ps3rp-linux/avalonia` выполните:

```sh
dotnet workload restore Android/Android.csproj
export ANDROID_NDK_HOME=/absolute/path/to/android-sdk/ndk/28.2.13676358
scripts/build-android-native.sh arm64-v8a
dotnet build Android/Android.csproj -c Debug -p:AndroidPackageFormats=apk
```

Скрипт собирает FFmpeg как отдельные библиотеки Android и статически
подключает OpenSSL Crypto к нативному мосту. Для x86-64 передайте скрипту
`x86_64` и добавьте `-r android-x64` к команде `dotnet build`.
Подписанный отладочный APK появляется в `Android/bin/Debug/net8.0-android/<RID>/`.

На GitHub откройте **Actions → Build clients → нужный запуск → Artifacts →
ps3rp-android-arm64**. В архиве находится `ps3rp-android-arm64-debug.apk`.
Теги `v*` после успешной сборки публикуют этот APK в **Releases** как
предварительную версию. Отладочная подпись на разных запусках CI может
отличаться. Перед удалением старой установки сохраните копию профиля
сопряжения: Android удаляет данные приложения вместе с ним.

Android-сборка использует [FFmpeg 8.1.1](https://ffmpeg.org/releases/ffmpeg-8.1.1.tar.xz)
под LGPL 2.1 или более поздней версией и
[OpenSSL 3.6.2](https://github.com/openssl/openssl/releases/tag/openssl-3.6.2)
под Apache 2.0. Исходники зависимостей и тексты лицензий входят в артефакт CI.


### 32-bit ARMv7

Build native libraries with `scripts/build-android-native.sh armeabi-v7a`, then build with `dotnet build Android/Android.csproj -c Debug -r android-arm -p:AndroidPackageFormats=apk`. The resulting APK must contain native libraries under `lib/armeabi-v7a/`.


The ARMv7 Android package is built by the `android-armv7` GitHub Actions job and uploaded as the `ps3rp-android-armv7` artifact.
