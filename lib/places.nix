{ config, lib }:
let
  inherit (config.home) homeDirectory;
  inherit (config.xdg) userDirs;
  inherit (userDirs) extraConfig;
  recordings = "${userDirs.videos}/Recordings";
  screenshots = "${userDirs.pictures}/Screenshots";
  fileUri = path: "file://${lib.concatMapStringsSep "/" lib.escapeURL (lib.splitString "/" path)}";
  bookmark = path: {
    uri = fileUri path;
    label = baseNameOf path;
  };
  folderIcon = path: name: {
    inherit path;
    icon = "folder-${name}";
  };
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
in
{
  inherit home folders;

  menuPlaces = [
    home
    (bookmark userDirs.download)
    (bookmark userDirs.documents)
    (bookmark "${homeDirectory}/Projects")
    (bookmark screenshots)
    (bookmark recordings)
  ];

  customFolderIcons = [
    (folderIcon extraConfig.AGENTS "ai")
    (folderIcon extraConfig.ARCHIVE "archive")
    (folderIcon extraConfig.CLOUD "cloud")
    (folderIcon "${homeDirectory}/.claude" "claude")
    (folderIcon "${homeDirectory}/.codex" "openai")
    (folderIcon "${homeDirectory}/.config" "config")
    (folderIcon "${homeDirectory}/.local" "local")
    (folderIcon "${homeDirectory}/.ssh" "ssh")
    (folderIcon "${homeDirectory}/Games" "games")
    (folderIcon "${homeDirectory}/Nixos" "nix")
    (folderIcon "${userDirs.documents}/Notes" "notes")
    (folderIcon "${userDirs.documents}/Obsidian" "obsidian")
    (folderIcon extraConfig.PRIVATE "private")
    (folderIcon recordings "screencast")
    (folderIcon extraConfig.SOURCES "repos")
    (folderIcon screenshots "screenshot")
    (folderIcon "${userDirs.pictures}/Wallpapers" "wallpapers")
  ];

  configDirs = map bookmark [
    "${homeDirectory}/.config"
    "${homeDirectory}/.local"
  ];
}
