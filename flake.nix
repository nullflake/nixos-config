{
  inputs = {
    nixpkgs.url = "github:nixos/nixpkgs/nixos-unstable";

    home-manager = {
      url = "github:nix-community/home-manager";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    bitig = {
      url = "github:nullflake/bitig";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    eksen = {
      url = "github:nullflake/eksen";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    imge = {
      url = "github:nullflake/imge";
      flake = false;
    };

    koru = {
      url = "github:nullflake/koru";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    luciole.url = "github:noctalia-dev/luciole/cachix";

    noctalia = {
      url = "github:noctalia-dev/noctalia/cachix";
    };

    noctalia-greeter = {
      url = "github:noctalia-dev/noctalia-greeter";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    soluk = {
      url = "github:nullflake/soluk";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    susku = {
      url = "github:nullflake/susku";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    umbriel = {
      url = "git+https://github.com/noctalia-dev/umbriel";
      inputs.nixpkgs.follows = "nixpkgs";
    };
  };

  outputs =
    inputs:
    let
      inherit (inputs.nixpkgs) lib;

      /*
        Auto-discover hosts by scanning the ./hosts directory.
        Adding a new host only requires creating a new subdirectory —
        no changes to this file are needed.
      */
      hosts = lib.filterAttrs (_: type: type == "directory") (builtins.readDir ./hosts);

      /*
        Build a NixOS system from a host directory.
        Each host exports: { system, username, modules, configuration }.
      */
      mkHost =
        name: _:
        let
          host = import ./hosts/${name};

          /*
            The real on-disk checkout at ~/Nixos. Flake evaluation is
            sandboxed, so ./. would resolve to the read-only store copy
            with no .git. Tools that run git (cfg diff/log/ship) or write
            flake.lock (nixctl update, nh) need this path instead.
          */
          flakeDir = "/home/${host.username}/Nixos";

          moduleArgs = {
            inherit inputs flakeDir;
            inherit (host) username;
          };
        in
        lib.nixosSystem {
          inherit (host) system;

          specialArgs = moduleArgs;

          modules = host.modules ++ [
            {
              /*
                The directory name under ./hosts is the single source of
                truth for the hostname. nh and nixos-rebuild pick the
                configuration by hostname, so it must match the
                nixosConfigurations key.
              */
              networking.hostName = name;
            }

            {
              nixpkgs.overlays = [
                (final: prev: {
                  claude = prev.callPackage ./pkgs/claude { };
                  helium = prev.callPackage ./pkgs/helium { };
                  obsidian = prev.callPackage ./pkgs/obsidian { };
                  proton-pass = prev.callPackage ./pkgs/protonPass { };
                  protonmail-desktop = prev.callPackage ./pkgs/protonMail { };

                  yaruImge = prev.callPackage ./pkgs/yaruImge.nix {
                    imge-src = inputs.imge;
                  };
                })
              ];
            }

            inputs.home-manager.nixosModules.home-manager

            {
              home-manager.useGlobalPkgs = true;
              home-manager.useUserPackages = true;
              home-manager.backupFileExtension = "backup";

              home-manager.extraSpecialArgs = moduleArgs;
            }

            host.configuration
          ];
        };

      # Collect unique systems across all hosts for formatter registration.
      systems = lib.unique (lib.mapAttrsToList (name: _: (import ./hosts/${name}).system) hosts);
    in
    {
      nixosConfigurations = lib.mapAttrs mkHost hosts;

      devShells = lib.genAttrs systems (
        system:
        let
          pkgs = inputs.nixpkgs.legacyPackages.${system};
        in
        {
          contextMenu = pkgs.callPackage ./pkgs/contextMenu/shell.nix { };
        }
      );

      # Run 'nix fmt' to format all Nix files in the repo.
      formatter = lib.genAttrs systems (system: inputs.nixpkgs.legacyPackages.${system}.nixfmt-tree);
    };
}
