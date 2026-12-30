{
  description = "Development environment for the A-10 Cuba! Linux port";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs = { self, nixpkgs, ... }:
    let
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forAllSystems = f: nixpkgs.lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});
    in {
      packages.x86_64-linux.a10cuba-sdl-host = let
        pkgs = nixpkgs.legacyPackages.x86_64-linux;
      in pkgs.stdenv.mkDerivation {
        pname = "a10cuba-sdl-host";
        version = "0.1.0";
        src = self;
        nativeBuildInputs = with pkgs; [ cmake pkg-config ];
        buildInputs = with pkgs; [ sdl3 openxr-loader libglvnd libx11 ];
        cmakeFlags = [ "-DA10_OPENXR=ON" "-DBUILD_TESTING=OFF" ];
        buildFlags = [ "a10-sdl-host" ];
        installPhase = ''
          runHook preInstall
          install -Dm755 a10-sdl-host "$out/bin/a10-sdl-host"
          runHook postInstall
        '';
        # SteamVR loads these libraries by name from its OpenXR runtime.
        postFixup = ''
          patchelf --add-rpath ${pkgs.lib.makeLibraryPath (with pkgs; [ libuuid libglvnd vulkan-loader ])} $out/bin/a10-sdl-host
        '';
        meta.description = "SDL3 front end for the native A-10 Cuba! runner";
      };
      packages.x86_64-linux.a10cuba = let
        pkgs = nixpkgs.legacyPackages.x86_64-linux;
      in pkgs.writeShellApplication {
        name = "a10cuba";
        runtimeInputs = with pkgs; [ coreutils findutils p7zip qemu-user python3 unar ];
        text = ''
          export A10_MISSION_PLANNER=${self.packages.x86_64-linux.a10-mission-planner}/bin/a10-mission-planner
          export A10_START_MENU=${self.packages.x86_64-linux.a10-mission-planner}/bin/a10-start-menu
          export A10_UI_TOOLS=${./tools}
          export A10_PE32_NATIVE_BIN=${self.packages.x86_64-linux.a10cuba-native}/bin/a10-pe32-native
          export A10_SDL_HOST=${self.packages.x86_64-linux.a10cuba-sdl-host}/bin/a10-sdl-host
          ${builtins.readFile ./scripts/a10cuba.sh}
        '';
      };
      packages.x86_64-linux.default = self.packages.x86_64-linux.a10cuba;
      apps.x86_64-linux.a10cuba = {
        type = "app";
        program = "${self.packages.x86_64-linux.a10cuba}/bin/a10cuba";
        meta.description = "Play the original A-10 Cuba! natively with SDL3";
      };
      apps.x86_64-linux.default = self.apps.x86_64-linux.a10cuba;
      packages.x86_64-linux.a10cuba-wine = let
        pkgs = nixpkgs.legacyPackages.x86_64-linux;
      in pkgs.writeShellApplication {
        name = "a10cuba-wine";
        runtimeInputs = with pkgs; [ coreutils p7zip util-linux wineWow64Packages.stable ];
        text = ''
          export A10_CUBA_SOUND_MAP=${pkgs.lib.escapeShellArg (toString ./share/sound-events.txt)}
          ${builtins.readFile ./scripts/a10cuba-wine.sh}
        '';
      };
      apps.x86_64-linux.a10cuba-wine = {
        type = "app";
        program = "${self.packages.x86_64-linux.a10cuba-wine}/bin/a10cuba-wine";
      };
      packages.x86_64-linux.a10cuba-native = let
        pkgs = nixpkgs.legacyPackages.x86_64-linux;
      in pkgs.stdenv.mkDerivation {
        pname = "a10cuba-native";
        version = "0.1.0";
        src = self;
        dontConfigure = true;
        hardeningDisable = [ "all" ]; # Freestanding, static Linux/i386 ELF.
        buildPhase = ''
          runHook preBuild
          sh ./scripts/build-native-pe32.sh ./a10-pe32-native
          runHook postBuild
        '';
        installPhase = ''
          runHook preInstall
          install -Dm755 ./a10-pe32-native "$out/bin/a10-pe32-native"
          runHook postInstall
        '';
        meta = {
          description = "Experimental freestanding Linux/i386 PE32 mapping and import inspection bootstrap";
          platforms = [ "x86_64-linux" ];
        };
      };
      apps.x86_64-linux.a10cuba-native = let
        pkgs = nixpkgs.legacyPackages.x86_64-linux;
        runner = pkgs.writeShellApplication {
          name = "a10cuba-native";
          text = ''
            export A10_PE32_NATIVE_BIN=${self.packages.x86_64-linux.a10cuba-native}/bin/a10-pe32-native
            ${builtins.readFile ./scripts/a10cuba-native.sh}
          '';
        };
      in {
        type = "app";
        program = "${runner}/bin/a10cuba-native";
        meta.description = "Inspect original A-10 Cuba PE32 modules with the native i386 bootstrap";
      };
      packages.x86_64-linux.a10attack-basilisk = let
        pkgs = nixpkgs.legacyPackages.x86_64-linux;
      in pkgs.writeShellApplication {
        name = "a10attack-basilisk";
        runtimeInputs = with pkgs; [ basiliskii coreutils gamescope hfsutils python3 unar unzip util-linux ];
        text = ''
          export A10_MACBINARY=${./tools/macbinary.py}
          ${builtins.readFile ./scripts/a10attack-basilisk.sh}
        '';
      };
      apps.x86_64-linux.a10attack-basilisk = {
        type = "app";
        program = "${self.packages.x86_64-linux.a10attack-basilisk}/bin/a10attack-basilisk";
        meta.description = "Run the Mac game A-10 Attack! in Basilisk II";
      };
      packages.x86_64-linux.a10mesh = let
        pkgs = nixpkgs.legacyPackages.x86_64-linux;
      in pkgs.writeShellApplication {
        name = "a10mesh";
        runtimeInputs = [ pkgs.python3 ];
        text = ''
          exec python3 -I ${pkgs.lib.escapeShellArg "${./tools}/a10mesh.py"} "$@"
        '';
        meta.description = "Extract meshes from A-10 Cuba! mission databases";
      };
      apps.x86_64-linux.a10mesh = {
        type = "app";
        program = "${self.packages.x86_64-linux.a10mesh}/bin/a10mesh";
        meta.description = "Extract meshes from A-10 Cuba! mission databases";
      };
      packages.x86_64-linux.a10export = let
        pkgs = nixpkgs.legacyPackages.x86_64-linux;
      in pkgs.writeShellApplication {
        name = "a10export";
        runtimeInputs = [ pkgs.python3 ];
        text = ''
          exec python3 -I ${pkgs.lib.escapeShellArg "${./tools}/a10export.py"} "$@"
        '';
        meta.description = "Export an A-10 Cuba! database as text";
      };
      apps.x86_64-linux.a10export = {
        type = "app";
        program = "${self.packages.x86_64-linux.a10export}/bin/a10export";
        meta.description = "Export an A-10 Cuba! database as text";
      };
      packages.x86_64-linux.a10-model-viewer = let
        pkgs = nixpkgs.legacyPackages.x86_64-linux;
      in pkgs.stdenv.mkDerivation {
        pname = "a10-model-viewer";
        version = "0.1.0";
        src = self;
        nativeBuildInputs = with pkgs; [ cmake pkg-config python3 ];
        buildInputs = [ pkgs.sdl3 ];
        cmakeFlags = [ "-DBUILD_TESTING=OFF" ];
        buildFlags = [ "a10-model-viewer" ];
        doCheck = true;
        checkPhase = ''
          runHook preCheck
          python3 ${./tests/test_model_viewer.py} ./a10-model-viewer
          runHook postCheck
        '';
        installPhase = ''
          runHook preInstall
          install -Dm755 a10-model-viewer "$out/bin/a10-model-viewer"
          runHook postInstall
        '';
        meta = {
          description = "Browse A-10 Cuba! meshes with OpenGL ES 2 or OpenGL 3.3";
          mainProgram = "a10-model-viewer";
        };
      };
      apps.x86_64-linux.a10-model-viewer = {
        type = "app";
        program = "${self.packages.x86_64-linux.a10-model-viewer}/bin/a10-model-viewer";
        meta.description = "Browse A-10 Cuba! meshes with OpenGL ES 2 or OpenGL 3.3";
      };
      packages.x86_64-linux.a10-mission-planner = let
        pkgs = nixpkgs.legacyPackages.x86_64-linux;
      in pkgs.stdenv.mkDerivation {
        pname = "a10-mission-planner";
        version = "0.1.0";
        src = self;
        nativeBuildInputs = with pkgs; [ cmake pkg-config ];
        buildInputs = [ pkgs.sdl3 ];
        cmakeFlags = [ "-DBUILD_TESTING=OFF" ];
        buildFlags = [ "a10-mission-planner" "a10-start-menu" ];
        installPhase = ''
          runHook preInstall
          install -Dm755 a10-mission-planner "$out/bin/a10-mission-planner"
          install -Dm755 a10-start-menu "$out/bin/a10-start-menu"
          runHook postInstall
        '';
        meta = {
          description = "Edit A-10 Cuba! flight paths on a tactical map";
          mainProgram = "a10-mission-planner";
        };
      };
      apps.x86_64-linux.a10-mission-planner = {
        type = "app";
        program = "${self.packages.x86_64-linux.a10-mission-planner}/bin/a10-mission-planner";
        meta.description = "Edit A-10 Cuba! flight paths on a tactical map";
      };
      devShells = forAllSystems (pkgs: {
        default = pkgs.mkShell {
          packages = with pkgs; [
            sdl3
            openxr-loader
            libglvnd
            libx11
            binutils
            cmake
            file
            gcc
            gdb
            ninja
            unar
            p7zip
            pkg-config
            python3
            zstd
          ];
          shellHook = ''
            export LD_LIBRARY_PATH=${pkgs.lib.makeLibraryPath (with pkgs; [ libuuid libglvnd vulkan-loader ])}''${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
          '';
        };
      });
    };
}
