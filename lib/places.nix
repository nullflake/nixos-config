{ config, lib }:
let
  inherit (config.home) homeDirectory;
  inherit (config.xdg) userDirs;
  fileUri = path: "file://${lib.concatMapStringsSep "/" lib.escapeURL (lib.splitString "/" path)}";
  bookmark = path: {
    uri = fileUri path;
    label = baseNameOf path;
  };
  privateFolder = {
    path = userDirs.extraConfig.PRIVATE;
    icon = "folder-private";
  };
in
{
  home = {
    uri = fileUri homeDirectory;
    label = "Home";
  };

  folders =
    map bookmark [
      userDirs.download
      userDirs.documents
      userDirs.pictures
      userDirs.music
      userDirs.videos
      userDirs.projects
    ]
    # Luciole's sidebar uses Tabler glyph names for bookmarks.
    ++ [ ((bookmark privateFolder.path) // { icon = "lock"; }) ];

  customFolderIcons = [
    privateFolder
    {
      path = userDirs.extraConfig.SOURCES;
      icon = "folder-git";
    }
    {
      path = "${homeDirectory}/nixos";
      icon = "folder-nix";
    }
    {
      path = "${userDirs.documents}/obsidian";
      icon = "folder-obsidian";
    }
  ];

  configDirs = map bookmark [
    "${homeDirectory}/.config"
    "${homeDirectory}/.local"
  ];
}
