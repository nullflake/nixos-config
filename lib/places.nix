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

  folders = map bookmark [
    userDirs.download
    userDirs.documents
    userDirs.pictures
    userDirs.music
    userDirs.videos
  ];

  customFolderIcons = [
    {
      path = userDirs.extraConfig.AGENTS;
      icon = "folder-ai";
    }
    {
      path = userDirs.extraConfig.ARCHIVE;
      icon = "folder-archive";
    }
    {
      path = userDirs.extraConfig.CLOUD;
      icon = "folder-cloud";
    }
    {
      path = "${homeDirectory}/.claude";
      icon = "folder-claude";
    }
    {
      path = "${homeDirectory}/.codex";
      icon = "folder-openai";
    }
    {
      path = "${homeDirectory}/.config";
      icon = "folder-config";
    }
    {
      path = "${homeDirectory}/.local";
      icon = "folder-local";
    }
    {
      path = "${homeDirectory}/.ssh";
      icon = "folder-ssh";
    }
    {
      path = "${homeDirectory}/Games";
      icon = "folder-games";
    }
    {
      path = "${homeDirectory}/Nixos";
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
