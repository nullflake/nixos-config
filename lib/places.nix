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
    {
      path = userDirs.extraConfig.AGENTS;
      icon = "folder-ai";
    }
    {
      path = "${homeDirectory}/Games";
      icon = "folder-games";
    }
    {
      path = "${homeDirectory}/nixos";
      icon = "folder-nix";
    }
    {
      path = "${userDirs.documents}/Notes";
      icon = "folder-notes";
    }
    {
      path = "${userDirs.documents}/Obsidian";
      icon = "folder-obsidian";
    }
    privateFolder
    {
      path = "${userDirs.videos}/Recordings";
      icon = "folder-screencast";
    }
    {
      path = userDirs.extraConfig.SOURCES;
      icon = "folder-repos";
    }
    {
      path = "${userDirs.pictures}/Screenshots";
      icon = "folder-screenshot";
    }
    {
      path = "${userDirs.pictures}/Wallpapers";
      icon = "folder-wallpapers";
    }
  ];

  configDirs = map bookmark [
    "${homeDirectory}/.config"
    "${homeDirectory}/.local"
  ];
}
