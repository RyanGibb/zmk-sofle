{
  inputs = {
    # Pinned below unstable: nanopb (ZMK Studio) needs setuptools' pkg_resources,
    # which newer nixpkgs no longer ships.
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-25.11";

    zmk-nix = {
      url = "github:lilyinstarlight/zmk-nix";
      inputs.nixpkgs.follows = "nixpkgs";
    };
  };

  outputs = { self, nixpkgs, zmk-nix }: let
    forAllSystems = nixpkgs.lib.genAttrs (nixpkgs.lib.attrNames zmk-nix.packages);
  in {
    packages = forAllSystems (system: let
      pkgs = nixpkgs.legacyPackages.${system};
      zmk = zmk-nix.legacyPackages.${system};

      # The cormoran ZMK modules rely on implicit function declarations, which
      # GCC 14 turns into hard errors; GCC 13 still only warns (as CI's does).
      buildKeyboard = zmk.buildKeyboard.override {
        buildZephyrPackage = zmk.buildZephyrPackage.override {
          gcc-arm-embedded = pkgs.gcc-arm-embedded-13;
        };
      };
      buildSplitKeyboard = zmk.buildSplitKeyboard.override { inherit buildKeyboard; };
    in rec {
      default = firmware;

      firmware = buildSplitKeyboard {
        name = "firmware";

        src = nixpkgs.lib.sourceFilesBySuffices self [ ".board" ".c" ".cmake" ".conf" ".defconfig" ".dts" ".dtsi" ".h" ".json" ".keymap" ".overlay" ".shield" "CMakeLists.txt" ".yaml" ".yml" "Kconfig" "_defconfig" ];

        board = "nice_nano_v2";
        shield = "eyelash_sofle_%PART% nice_view";
        parts = [ "left" "right" ];

        enableZmkStudio = true;
        extraCmakeFlags = [
          "-DCONFIG_ZMK_STUDIO_LOCKING=n"
          # The cormoran modules use cos/sin/sscanf, which Zephyr's minimal libc
          # (the default with this toolchain) lacks; CI's Zephyr SDK uses picolibc.
          "-DCONFIG_NEWLIB_LIBC=y"
        ];

        zephyrDepsHash = "sha256-fGfYv1LjAd4TYAh6Id8yOwg3yPlD8NrthOr2up2K+l0=";

        meta = {
          description = "ZMK firmware";
          license = nixpkgs.lib.licenses.mit;
          platforms = nixpkgs.lib.platforms.all;
        };
      };

      settings_reset = buildKeyboard {
        name = "settings_reset";

        # Reuse the split build's west checkout instead of fetching it again
        inherit (firmware) src westDeps;
        zephyrDepsHash = firmware.westDeps.outputHash;

        board = "nice_nano_v2";
        shield = "settings_reset";

        meta = firmware.meta // { description = "ZMK settings reset firmware"; };
      };

      flash = zmk-nix.packages.${system}.flash.override { inherit firmware; };
      update = zmk-nix.packages.${system}.update;
    });

    devShells = forAllSystems (system: {
      default = import ./dev-shell.nix {
        inherit (nixpkgs) lib;
        pkgs = nixpkgs.legacyPackages.${system};
        zmkShell = zmk-nix.devShells.${system}.default;
        inherit (self.packages.${system}) firmware;
      };
    });
  };
}
