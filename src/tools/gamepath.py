"""Finds MARVEL vs. CAPCOM Fighting Collection (Steam app 2634890) on any PC, so no script names a fixed folder.

    from gamepath import game_dir, backup_dir
    GAME = game_dir()                 # the game folder
    BAK = backup_dir()                # where scripts put dated backups

Order: the MVC2_GAME environment variable, then every Steam library listed in Steam's libraryfolders.vdf
(Windows: from the registry; Linux / Steam Deck: ~/.steam, ~/.local/share/Steam, Flatpak).
Backups: the MVC2_BACKUP environment variable, else <project>/backups (ignored by git).
"""
import os
import re

APP_ID = "2634890"
_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))


def _steam_dirs():
    dirs = []
    if os.name == "nt":
        try:
            import winreg
            for hive, key in ((winreg.HKEY_CURRENT_USER, r"Software\Valve\Steam"),
                              (winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\WOW6432Node\Valve\Steam"),
                              (winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\Valve\Steam")):
                for name in ("SteamPath", "InstallPath"):
                    try:
                        with winreg.OpenKey(hive, key) as k:
                            dirs.append(winreg.QueryValueEx(k, name)[0])
                    except OSError:
                        pass
        except ImportError:
            pass
        for env in ("ProgramFiles(x86)", "ProgramFiles"):
            if os.environ.get(env):
                dirs.append(os.path.join(os.environ[env], "Steam"))
    else:
        home = os.path.expanduser("~")
        dirs += [os.path.join(home, ".steam", "steam"), os.path.join(home, ".local", "share", "Steam"),
                 os.path.join(home, ".var", "app", "com.valvesoftware.Steam", ".local", "share", "Steam")]
    return [os.path.normpath(d) for d in dirs if d and os.path.isdir(d)]


def game_dir():
    env = os.environ.get("MVC2_GAME")
    if env and os.path.isdir(env):
        return env
    libs = []
    for steam in _steam_dirs():
        libs.append(steam)
        vdf = os.path.join(steam, "steamapps", "libraryfolders.vdf")
        if os.path.isfile(vdf):
            with open(vdf, encoding="utf-8", errors="replace") as f:
                libs += [p.replace("\\\\", "\\") for p in re.findall(r'"path"\s+"([^"]+)"', f.read())]
    seen = set()
    for lib in libs:
        if lib in seen:
            continue
        seen.add(lib)
        acf = os.path.join(lib, "steamapps", "appmanifest_%s.acf" % APP_ID)
        if os.path.isfile(acf):
            with open(acf, encoding="utf-8", errors="replace") as f:
                m = re.search(r'"installdir"\s+"([^"]+)"', f.read())
            if m:
                game = os.path.join(lib, "steamapps", "common", m.group(1))
                if os.path.isdir(game):
                    return game
    raise RuntimeError("MARVEL vs. CAPCOM Fighting Collection not found in any Steam library: "
                       "set the MVC2_GAME environment variable to the game folder")


def backup_dir():
    return os.environ.get("MVC2_BACKUP") or os.path.join(_ROOT, "backups")


if __name__ == "__main__":
    print(game_dir())
