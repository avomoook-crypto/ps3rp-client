{ pkgs ? import <nixpkgs> {} }:
let
  avaloniaRuntime = with pkgs; [
    fontconfig
    libx11 libxcursor libxext libxi libxrandr libxrender libxkbcommon
    libice libsm
    glib gtk3
    libGL vulkan-loader
  ];
in
pkgs.mkShell {
  packages = with pkgs; [
    gcc
    gnumake
    pkg-config
    SDL2
    ffmpeg
    openssl
  ];
  shellHook = ''
    export LD_LIBRARY_PATH="${pkgs.lib.makeLibraryPath avaloniaRuntime}''${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    echo "ps3rp-linux build shell: run 'make'"
  '';
}
