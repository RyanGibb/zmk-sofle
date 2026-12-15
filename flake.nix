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
      inherit (zmk-nix.legacyPackages.${system}) buildKeyboard buildSplitKeyboard;
    in rec {
      default = firmware;

      firmware = buildSplitKeyboard {
        name = "firmware";

        src = nixpkgs.lib.sourceFilesBySuffices self [ ".board" ".c" ".cmake" ".conf" ".defconfig" ".dts" ".dtsi" ".h" ".json" ".keymap" ".overlay" ".shield" "CMakeLists.txt" ".yaml" ".yml" "Kconfig" "_defconfig" ];

        board = "nice_nano//zmk";
        shield = "eyelash_sofle_%PART% nice_view";
        parts = [ "left" "right" ];

        enableZmkStudio = true;
        extraCmakeFlags = [ "-DCONFIG_ZMK_STUDIO_LOCKING=n" ];

        # The commit the firmware is built from (EYELASH_FIRMWARE_REV in
        # Kconfig); the build itself has no .git to ask.
        env.EYELASH_GIT_REV = self.shortRev or self.dirtyShortRev or "unknown";

        zephyrDepsHash = "sha256-1RJO5SAW1ngvEmj+7wBc7vKlgvVF9QHTPdV8RKPA9uk=";

        meta = {
          description = "ZMK firmware for the Eyelash Sofle";
          license = nixpkgs.lib.licenses.mit;
          platforms = nixpkgs.lib.platforms.all;
        };
      };

      settings_reset = buildKeyboard {
        name = "settings_reset";

        # Reuse the split build's west checkout instead of fetching it again
        inherit (firmware) src westDeps;
        zephyrDepsHash = firmware.westDeps.outputHash;

        board = "nice_nano//zmk";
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
