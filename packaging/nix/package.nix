# MaiCord built from source, the recipe of nixpkgs' pkgs/by-name/ma/maicord/package.nix. The nixpkgs copy is this file as
# it is at the tag it builds, without this paragraph and with the three places marked "nixpkgs:" changed
# (packaging/README.md, "Nix (nix/) and nixpkgs").
#
# The decisions are explained beside the lines they concern: a stock LLVM 23 for the project's contract, the run-time
# libraries on the program's run path, and the tarball's layout without the self-updater's marker. The shaders need no
# tools beyond python.
{
  lib,
  callPackage,
  stdenv,
  # nixpkgs: fetchFromGitHub instead of these two; the flake passes its checkout and the project version.
  src,
  version,
  python3,
  llvmPackages_23,
  autoPatchelfHook,
  addDriverRunpath,
  versionCheckHook,
  nix-update-script,
  # Opened with dlopen at run time, by soname: see "runtimeDependencies" below.
  openssl,
  wayland,
  libxkbcommon,
  libglvnd,
  fontconfig,
  libpulseaudio,
  pipewire,
  libva,
  dav1d,
  openh264,
  libfido2,
  speechd-minimal,
  enchant,
}:

let
  # The freestanding contract (-nostdinc, its own headers, its own _start, no libc beyond a generated stub) builds with a
  # stock clang and lld 23; upstream builds with LLVM 24 of maj113/llvm-pe, whose extra code generation options the build
  # tool adds only for that release, so this build is the same program without them, somewhat bigger.
  llvm = llvmPackages_23;
in
stdenv.mkDerivation (finalAttrs: {
  pname = "maicord";
  # nixpkgs: version = "X.Y.Z"; and src = fetchFromGitHub { owner = "maj113"; repo = "MaiCord"; tag = "v${finalAttrs.version}";
  # hash = "sha256-..."; } (no submodules, no Git LFS, no export-ignore: the tag's archive is the whole tree).
  inherit src version;

  strictDeps = true;
  __structuredAttrs = true;

  nativeBuildInputs = [
    python3
    # The unwrapped compilers: the build is freestanding and the nixpkgs wrappers (libc paths, hardening flags and
    # a program interpreter of their own at link time) would only fight its contract.
    llvm.clang-unwrapped
    llvm.lld
    llvm.llvm
    autoPatchelfHook
  ];

  # The program's only DT_NEEDED entry is libc.so.6 (a generated stub), which autoPatchelfHook resolves to the glibc of
  # the stdenv. Every other library is opened with dlopen by soname, and a missing one only turns a feature off, so the
  # loader never reports it: runtimeDependencies puts them on the run path of the program, and the GPU drivers (Mesa,
  # NVIDIA, the VA-API drivers) of NixOS live under /run/opengl-driver.
  runtimeDependencies = map lib.getLib [
    openssl
    wayland
    libxkbcommon
    libglvnd
    fontconfig
    libpulseaudio
    pipewire
    libva
    dav1d
    openh264
    libfido2
    speechd-minimal
    enchant
  ];
  appendRunpaths = [ "${addDriverRunpath.driverLink}/lib" ];

  env = {
    # Numbers the build (there is no git checkout to take it from). MAICORD_LINUX_RELEASES is not set, so this build
    # never carries the self-updater: it is for the tarball install, whose .maicord-portable marker the store has not.
    MAICORD_UPDATE_VERSION = finalAttrs.version;
  };

  dontConfigure = true;
  # The build tool (tools/build.sh, which compiles it): MAICORD_LLVM_BIN names one directory with the programs of this
  # LLVM (clang, clang++, ld.lld, llvm-ar), so nothing is fetched; the tool's cache and the build directory are outside
  # the source tree.
  preBuild = ''
    mkdir -p $NIX_BUILD_TOP/llvm
    ln -s ${llvm.clang-unwrapped}/bin/clang ${llvm.clang-unwrapped}/bin/clang++ ${llvm.lld}/bin/ld.lld \
      ${llvm.llvm}/bin/llvm-ar $NIX_BUILD_TOP/llvm/
    export MAICORD_LLVM_BIN=$NIX_BUILD_TOP/llvm MAICORD_TOOLCHAIN_CACHE=$NIX_BUILD_TOP/cache
    export MAICORD_LINUX_BUILD=$NIX_BUILD_TOP/build
  '';
  buildPhase = ''
    runHook preBuild
    sh tools/build.sh ''${buildFlags[@]+"''${buildFlags[@]}"}
    runHook postBuild
  '';

  installPhase = ''
    runHook preInstall

    # The program finds fonts/ and licenses/ next to its real executable (/proc/self/exe), so the store keeps them
    # together, and bin/maicord is a link to it.
    install -Dm755 $MAICORD_LINUX_BUILD/MaiCord $out/lib/maicord/MaiCord
    cp -r $MAICORD_LINUX_BUILD/fonts $MAICORD_LINUX_BUILD/licenses $out/lib/maicord/
    mkdir -p $out/bin
    ln -s $out/lib/maicord/MaiCord $out/bin/maicord

    # The desktop entry (discord:// and maicord:// links), the icons and the AppStream metadata.
    cp -r assets/desktop $out/share
    mkdir -p $out/share/metainfo
    substitute packaging/metainfo/io.github.maj113.MaiCord.metainfo.xml.in \
      $out/share/metainfo/io.github.maj113.MaiCord.metainfo.xml --replace-fail '@RELEASES@' ""

    runHook postInstall
  '';

  doInstallCheck = true;
  nativeInstallCheckInputs = [ versionCheckHook ];

  passthru = {
    tests.gpu = callPackage ./gpu-tests.nix { maicord = finalAttrs.finalPackage; };
    updateScript = nix-update-script { };
  };

  meta = {
    description = "Unofficial native Discord client written in C++";
    longDescription = ''
      MaiCord is a Discord client written from scratch in C++: it shapes its own text and draws its own interface on
      the GPU, with no Electron, browser engine or web view. It runs on Wayland.

      It is not affiliated with, endorsed by or supported by Discord Inc., and using a third-party client may violate
      Discord's Terms of Service.
    '';
    homepage = "https://maicord.com/";
    changelog = "https://github.com/maj113/MaiCord/releases/tag/v${finalAttrs.version}";
    license = with lib.licenses; [
      mpl20
      # The bundled fonts, the Twemoji flags, the Opus tables' notice, the emoji tables, Lucide icons and Unicode data.
      ofl
      cc-by-40
      cc0
      bsd3
      mit
      isc
      unicode-30
    ];
    mainProgram = "maicord";
    # nixpkgs: maintainers = with lib.maintainers; [ maj113 ]; (the handle is added to maintainers/maintainer-list.nix first).
    maintainers = [ ];
    platforms = [ "x86_64-linux" ];
  };
})
