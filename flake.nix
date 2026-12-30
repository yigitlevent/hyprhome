{
    description = "A zoomable canvas for every monitor, and your windows back after login";

    inputs = {
        nixpkgs.url = "github:nixos/nixpkgs?ref=nixos-unstable";
        flake-parts = {
            url = "github:hercules-ci/flake-parts";
            inputs.nixpkgs-lib.follows = "nixpkgs";
        };
    };

    outputs = inputs @ {
        self,
        nixpkgs,
        flake-parts,
        ...
    }:
        flake-parts.lib.mkFlake {inherit inputs;} {
            systems = ["x86_64-linux"];

            perSystem = {
                config,
                pkgs,
                ...
            }: {
                packages.hyprhome = pkgs.hyprlandPlugins.mkHyprlandPlugin {
                    hyprland = pkgs.hyprland;
                    pluginName = "hyprhome";
                    version = self.shortRev or self.dirtyShortRev or "unknown";
                    src = ./.;

                    buildInputs = with pkgs; [
                        lua5_4
                        pango
                        wayland
                        wayland-protocols
                        wayland-scanner
                    ];

                    enableParallelBuilding = true;

                    buildPhase = ''
                        runHook preBuild
                        export HYPRHOME_BUILD_VERSION="${self.shortRev or self.dirtyShortRev or "unknown"}"
                        make -j"$NIX_BUILD_CORES" all restore
                        runHook postBuild
                    '';

                    installPhase = ''
                        runHook preInstall
                        mkdir -p "$out/lib" "$out/share/hyprhome"
                        install -m 0755 hyprhome.so "$out/lib/libhyprhome.so"
                        install -m 0755 .build/hyprhome-restore "$out/lib/hyprhome-restore"
                        install -m 0644 examples/hyprhome.lua "$out/share/hyprhome/hyprhome.lua"
                        runHook postInstall
                    '';

                    meta = {
                        description = "A zoomable canvas for every monitor, and your windows back after login";
                        homepage = "https://github.com/yigitlevent/hyprhome";
                        license = pkgs.lib.licenses.bsd3;
                        platforms = pkgs.lib.platforms.linux;
                    };
                };

                packages.default = config.packages.hyprhome;

                devShells.default = pkgs.mkShell {
                    name = "hyprhome-dev";

                    inputsFrom = [config.packages.hyprhome];

                    nativeBuildInputs = with pkgs; [
                        clang-tools
                        pkg-config
                    ];
                };
            };
        };
}
