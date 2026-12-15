# The shell `nix develop` gives: west, the firmware's own toolchain, and a west
# workspace in build/west for quick, incremental builds while trying changes.
#
#   build [part...]  builds the halves (all if none are named) with the same
#                    flags as `nix build .#firmware`, into build/west/build/
#   flash [part...]  builds them, then copies each to a half in its bootloader
#
# The workspace is a copy of the sources Nix fetched for the firmware, made on
# first entry and again whenever they change (flake.lock or config/west.yml).
# The keymap, confs, boards and code are read from the repo itself. Use
# `nix build .#firmware` for a clean build before committing.
{ lib, pkgs, zmkShell, firmware }:

let
  inherit (firmware) parts westDeps;
  toolchain = firmware.${lib.head parts}.drvAttrs.GNUARMEMB_TOOLCHAIN_PATH;
  partsText = lib.concatStringsSep " " parts;

  sync = pkgs.writeShellApplication {
    name = "zmk-west-sync";
    runtimeInputs = [ pkgs.git ];
    text = ''
      ws="$(git rev-parse --show-toplevel)/build/west"
      if [ "$(cat "$ws/.west-deps" 2>/dev/null)" = ${westDeps} ]; then
        exit 0
      fi
      echo "Copying the firmware's sources into $ws..."
      rm -rf "$ws"
      mkdir -p "$ws/.west"
      cp --no-preserve=mode -rt "$ws" ${westDeps}/*
      ln -s ../../config "$ws/config"
      printf '[manifest]\npath = config\nfile = west.yml\n' >"$ws/.west/config"
      echo ${westDeps} >"$ws/.west-deps"
    '';
  };

  build = pkgs.writeShellApplication {
    name = "build";
    runtimeInputs = [ pkgs.git sync ];
    text = ''
      export ZEPHYR_TOOLCHAIN_VARIANT=gnuarmemb
      export GNUARMEMB_TOOLCHAIN_PATH=${toolchain}
      root="$(git rev-parse --show-toplevel)"
      ws="$root/build/west"
      zmk-west-sync
      cd "$ws"

      # As the Nix build does, make the ZMK Studio protocol generator's
      # scripts runnable with this shell's Python: west's own wrapper puts a
      # bare Python first on the PATH, which lacks the generator's packages.
      python="$(command -v python3)"
      for script in modules/lib/nanopb/generator/{nanopb_generator,protoc,protoc-gen-nanopb}; do
        if [ -e "$script" ]; then
          sed -i "1s|^#!.*|#!$python|" "$script"
          chmod +x "$script"
        fi
      done

      # As the flake does for the Nix build, and with -dirty if it has
      # uncommitted changes.
      EYELASH_GIT_REV="$(git -C "$root" describe --always --dirty --abbrev=7 --exclude='*')"
      export EYELASH_GIT_REV

      [ $# -gt 0 ] || set -- ${partsText}
      for part in "$@"; do
        case "$part" in
          ${lib.concatMapStrings (part: ''
            ${part}) flags=(${lib.escapeShellArgs firmware.${part}.westBuildFlags}) ;;
          '') parts}
          *) echo "There is no part '$part'; the parts are: ${partsText}" >&2; exit 1 ;;
        esac
        # What the Nix build adds to each part's flags.
        flags+=(
          "-DZephyr_DIR=$ws/zephyr/share/zephyr-package/cmake"
          "-DBUILD_VERSION=$(<zephyr/.git/HEAD)"
          "-DZMK_CONFIG=$root/config"
        )
        if [ -e "$root/zephyr/module.yml" ]; then
          flags+=("-DZMK_EXTRA_MODULES=$root")
        else
          flags+=("-DBOARD_ROOT=$root")
        fi

        # Configure from scratch the first time and whenever the flags change;
        # otherwise ninja reruns CMake itself when a conf, keymap or CMake file
        # changes, and recompiles only what that affects.
        dir="build/$part"
        if [ "$(cat "$dir/.flags" 2>/dev/null)" = "''${flags[*]}" ]; then
          # The commit goes into the firmware (EYELASH_FIRMWARE_REV), but only
          # when Kconfig runs. When it has changed since the last build, drop
          # the old .config so that Kconfig works it out again.
          if [ "$(cat "$dir/.rev" 2>/dev/null)" != "$EYELASH_GIT_REV" ]; then
            rm -f "$dir/zephyr/.config"
            west build -d "$dir" --cmake
          else
            west build -d "$dir"
          fi
        else
          west build -p always -d "$dir" "''${flags[@]}"
          printf '%s' "''${flags[*]}" >"$dir/.flags"
        fi
        printf '%s' "$EYELASH_GIT_REV" >"$dir/.rev"
        echo "Built $ws/$dir/zephyr/zmk.uf2"
      done
    '';
  };

  # The same steps as zmk-nix's flash, but with the firmware just built here.
  flash = pkgs.writeShellApplication {
    name = "flash";
    runtimeInputs = [ pkgs.git pkgs.util-linux build ];
    text = ''
      available() {
        lsblk -Sno path,model | grep -F 'nRF UF2' | cut -d' ' -f1
      }

      mounted() {
        findmnt "$device" -no target
      }

      [ $# -gt 0 ] || set -- ${partsText}
      build "$@"
      ws="$(git rev-parse --show-toplevel)/build/west"

      for part in "$@"; do
        echo -n "Double tap reset and plug in the '$part' half via USB"
        while ! device="$(available)"; do
          echo -n .
          sleep 1
        done
        echo
        echo "Found it at $device; waiting for it to be mounted"
        while ! mountpoint="$(mounted)"; do
          udisksctl mount --block-device "$device" >/dev/null 2>&1 && continue || echo -n .
          sleep 1
        done
        cp "$ws/build/$part/zephyr/zmk.uf2" "$mountpoint"
        echo "Copied to $mountpoint"

        sleep 1
        if mounted >/dev/null && available >/dev/null; then
          echo -n "Unmount $device and unplug the '$part' half"
          while mounted >/dev/null && available >/dev/null; do
            echo -n .
            sleep 3
          done
          echo
        fi
      done
    '';
  };
in
pkgs.mkShell {
  inputsFrom = [
    (zmkShell.override {
      gcc-arm-embedded = toolchain;
      # The ZMK Studio protocol generator imports pkg_resources, which the Nix
      # build gets from its Python build tools but zmk-nix's shell lacks.
      extraPythonPackages = ps: [ ps.setuptools ];
    })
  ];
  packages = [ build flash ];

  env = {
    ZEPHYR_TOOLCHAIN_VARIANT = "gnuarmemb";
    GNUARMEMB_TOOLCHAIN_PATH = toolchain;
  };

  shellHook = ''
    ${lib.getExe sync}
  '';
}
