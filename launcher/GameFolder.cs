using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.RegularExpressions;
using Microsoft.Win32;

namespace MafiaCoop.Launcher
{
    enum GameState { Ready, NotFound, OtherVersion }

    /// <summary>Where the game is: chosen before, next to the launcher, or in Steam.</summary>
    static class GameFolder
    {
        const string SteamApp = "40990";

        // The only build the mod knows (src/client/game_version.cpp)
        const uint TimeDateStamp = 0x72454562, SizeOfImage = 0x002DAD76;

        public static string Exe(string folder) => Path.Combine(folder, "Game.exe");

        public static string Find(string chosen)
        {
            var places = Places(chosen).Where(p => !string.IsNullOrEmpty(p)).Where(HasGame).ToList();
            return places.FirstOrDefault(p => Check(p) == GameState.Ready) ?? places.FirstOrDefault();
        }

        public static GameState Check(string folder)
        {
            if (folder == null || !HasGame(folder))
                return GameState.NotFound;
            return IsKnownBuild(Exe(folder)) ? GameState.Ready : GameState.OtherVersion;
        }

        static bool HasGame(string folder)
        {
            try { return File.Exists(Exe(folder)); }
            catch (ArgumentException) { return false; }
        }

        static IEnumerable<string> Places(string chosen)
        {
            yield return chosen;
            var own = AppDomain.CurrentDomain.BaseDirectory.TrimEnd('\\');
            yield return own;
            yield return Path.GetDirectoryName(own);
            yield return Registry.GetValue(@"HKEY_LOCAL_MACHINE\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App " + SteamApp,
                "InstallLocation", null) as string;
            foreach (var library in SteamLibraries())
                yield return Path.Combine(library, "steamapps", "common", "Mafia");
        }

        static IEnumerable<string> SteamLibraries()
        {
            if (!(Registry.GetValue(@"HKEY_CURRENT_USER\Software\Valve\Steam", "SteamPath", null) is string steam))
                return Enumerable.Empty<string>();
            steam = steam.Replace('/', '\\');
            var list = Path.Combine(steam, "steamapps", "libraryfolders.vdf");
            try
            {
                return new[] { steam }.Concat(Regex.Matches(File.ReadAllText(list), "\"path\"\\s+\"([^\"]+)\"").Cast<Match>()
                    .Select(m => m.Groups[1].Value.Replace(@"\\", @"\")));
            }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException)
            {
                return new[] { steam };
            }
        }

        static bool IsKnownBuild(string exe)
        {
            try
            {
                using (var reader = new BinaryReader(File.Open(exe, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete)))
                {
                    reader.BaseStream.Position = 0x3C;
                    var pe = reader.ReadInt32();
                    reader.BaseStream.Position = pe + 8;
                    var stamp = reader.ReadUInt32();
                    reader.BaseStream.Position = pe + 24 + 56;
                    return stamp == TimeDateStamp && reader.ReadUInt32() == SizeOfImage;
                }
            }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException)
            {
                return false;
            }
        }
    }
}
