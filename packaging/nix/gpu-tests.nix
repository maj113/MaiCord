{
  lib,
  maicord,
  mesa,
  libglvnd,
}:

# The GPU tests of the client (tests/gpu: the shader pack, the ui quads, glyph and media scenes against the
# pictures Direct3D 11 made), run on Mesa's llvmpipe in the sandbox. They are the check that the hand-written GLSL pack
# renders like the HLSL it is the twin of.
#
# A build with tests defines test-only switches (MAICORD_TEST_HOOKS), so this is never the package that is installed:
# the result is only the log of the run.
let
  # The cases of tests/gpu that need no window: their names in rules/linux_tests.txt.
  cases = lib.concatStringsSep "," [
    "maicord_gpu_bitmap_glyph"
    "maicord_gpu_clear_readback"
    "maicord_gpu_glyphs"
    "maicord_gpu_media"
    "maicord_gpu_shader_pack"
    "maicord_gpu_shader_pack_no_dual_source"
    "maicord_gpu_shader_pack_small_groups"
    "maicord_gpu_sync"
    "maicord_gpu_sync_no_prestart"
    "maicord_gpu_sync_no_timers"
    "maicord_gpu_ui_quads"
  ];
in
maicord.overrideAttrs (old: {
  pname = "maicord-gpu-tests";

  # A test run builds the test program (the client is not linked), but its cases cannot start before preCheck gives the
  # program the store's loader: they fail here, and the check runs them again. A failed build fails that run too.
  buildFlags = [
    "--test"
    "--skip-client"
    "--keep-intermediates"
    "--test-names"
    cases
  ];
  buildPhase = ''
    runHook preBuild
    sh tools/build.sh "''${buildFlags[@]}" || true
    runHook postBuild
  '';

  doCheck = true;
  # The test programs are freestanding images like the client: the loader of the store, and the libraries through
  # LD_LIBRARY_PATH (an RPATH would fail the tool's image audit).
  preCheck = ''
    for test in $MAICORD_LINUX_BUILD/MaiCordGpu*Tests; do
      patchelf --set-interpreter "$(< "$NIX_BINTOOLS/nix-support/dynamic-linker")" "$test"
    done
    export LD_LIBRARY_PATH="${lib.makeLibraryPath (old.runtimeDependencies ++ [ libglvnd ])}"
    export LIBGL_ALWAYS_SOFTWARE=1
    export __EGL_VENDOR_LIBRARY_FILENAMES=${mesa}/share/glvnd/egl_vendor.d/50_mesa.json
    export LIBGL_DRIVERS_PATH=${mesa}/lib/dri
  '';
  checkPhase = ''
    runHook preCheck
    sh tools/build.sh "''${buildFlags[@]}" > $NIX_BUILD_TOP/tests.log 2>&1 || { cat $NIX_BUILD_TOP/tests.log; exit 1; }
    cat $NIX_BUILD_TOP/tests.log
    runHook postCheck
  '';

  installPhase = ''
    runHook preInstall
    mkdir -p $out
    cp $NIX_BUILD_TOP/tests.log $out/
    runHook postInstall
  '';

  doInstallCheck = false;
  passthru = { };
  meta = old.meta // {
    description = "GPU tests of MaiCord on llvmpipe";
  };
})
