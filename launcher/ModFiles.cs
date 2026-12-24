using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading.Tasks;

namespace MafiaCoop.Launcher
{
    /// <summary>Also the exit code of a launcher started to install with an administrator's rights.</summary>
    enum InstallResult { Done, InUse, Denied, Vanished, Failed }

    /// <summary>The mod, which the launcher carries inside: what is missing or older in the game's folder is put there.
    /// The player's settings, other mods and their loader stay as they are.</summary>
    static class ModFiles
    {
        public const string InstallArgument = "-install";

        const string Mod = @"scripts\MafiaCoop.asi", Ini = "MafiaCoop.ini", Licenses = @"scripts\MafiaCoop-licenses.txt", Fonts = @"scripts\MafiaCoop",
            Widescreen = @"scripts\Mafia.WidescreenFix";

        // What the game loads by itself and Ultimate ASI Loader can stand in for. The first one is what the mod is tested
        // with and the only one that brings Direct3D 9; the others are for a folder where it is another mod's.
        static readonly string[] LoaderNames = { "d3d8.dll", "dinput8.dll", "dsound.dll", "winmm.dll" };
        static readonly string[] OtherLoaderNames = { "dinput.dll", "vorbisfile.dll", "binkw32.dll" };

        public static readonly Version Version = Assembly.GetExecutingAssembly().GetName().Version;

        /// <summary>Null: the mod is not there.</summary>
        public static Version Installed(string folder)
        {
            var path = Path.Combine(folder, Mod);
            return File.Exists(path) ? VersionOf(path) : null;
        }

        public static Version VersionOf(string path)
        {
            var info = FileVersionInfo.GetVersionInfo(path);
            return new Version(info.FileMajorPart, info.FileMinorPart, info.FileBuildPart, info.FilePrivatePart);
        }

        /// <summary>A newer mod than ours stays: another launcher brought it.</summary>
        public static bool IsNeeded(string folder)
        {
            var installed = Installed(folder);
            return installed == null || installed < Version || !HasLoader(folder);
        }

        /// <summary>Installs, asking Windows for an administrator's rights if the folder needs them.</summary>
        public static async Task<InstallResult> Install(string folder)
        {
            var result = await Task.Run(() => InstallHere(folder));
            if (result != InstallResult.Denied)
                return result;
            var quoted = folder.EndsWith("\\") ? folder + "." : folder;  // \" would not end the argument
            var code = await RunAsAdministrator(Assembly.GetExecutingAssembly().Location, $"{InstallArgument} \"{quoted}\"");
            return code is int known && Enum.IsDefined(typeof(InstallResult), known) ? (InstallResult)known : InstallResult.Denied;
        }

        public static InstallResult InstallHere(string folder)
        {
            try
            {
                Directory.CreateDirectory(Path.Combine(folder, "scripts"));
                if (!HasLoader(folder))
                    PutLoader(folder);
                if (!HasWidescreenFix(folder))
                {
                    var ini = Path.Combine(folder, Widescreen + ".ini");
                    if (!File.Exists(ini))
                        Put(ini, Carried("Mafia.WidescreenFix.ini"));
                    Put(Path.Combine(folder, Widescreen + ".asi"), Carried("Mafia.WidescreenFix.asi"));
                }
                PutFonts(Path.Combine(folder, Fonts));
                PutIni(Path.Combine(folder, Ini));
                Put(Path.Combine(folder, Licenses), Carried("licenses.txt"));
                // The last one: its version says that everything is there
                var installed = Installed(folder);
                if (installed == null || installed < Version)
                    Put(Path.Combine(folder, Mod), Carried("MafiaCoop.asi"));
                return InstallResult.Done;
            }
            catch (UnauthorizedAccessException)
            {
                return InstallResult.Denied;
            }
            catch (FileNotFoundException)
            {
                return InstallResult.Vanished;
            }
            catch (IOException e)
            {
                const int SharingViolation = 32, LockViolation = 33, VirusInfected = 225, UserMappedFile = 1224;
                var code = e.HResult & 0xFFFF;
                if (code == VirusInfected)
                    return InstallResult.Vanished;
                return code == SharingViolation || code == LockViolation || code == UserMappedFile ? InstallResult.InUse : InstallResult.Failed;
            }
        }

        /// <summary>Its exit code; null: the player said no.</summary>
        public static async Task<int?> RunAsAdministrator(string exe, string arguments)
        {
            try
            {
                using (var process = Process.Start(new ProcessStartInfo(exe, arguments) { UseShellExecute = true, Verb = "runas" }))
                {
                    await Task.Run(() => process.WaitForExit());
                    return process.ExitCode;
                }
            }
            catch (Win32Exception)
            {
                return null;
            }
        }

        /// <summary>Whole or not at all: a file cut short by a power failure or a full disk never takes the place of a good one.</summary>
        public static void Put(string path, byte[] data)
        {
            if (File.Exists(path))
            {
                if (File.ReadAllBytes(path).SequenceEqual(data))
                    return;
                File.SetAttributes(path, FileAttributes.Normal);
            }
            var fresh = path + ".new";
            try
            {
                using (var file = new FileStream(fresh, FileMode.Create, FileAccess.Write, FileShare.None, 1 << 16, FileOptions.WriteThrough))
                    file.Write(data, 0, data.Length);
                if (File.Exists(path))
                    File.Replace(fresh, path, null);
                else
                    File.Move(fresh, path);
            }
            finally
            {
                File.Delete(fresh);
            }
            // An antivirus takes a file it does not like away at once
            if (!File.ReadAllBytes(path).SequenceEqual(data))
                throw new FileNotFoundException("not what was written", path);
        }

        static byte[] Carried(string name)
        {
            using (var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream(name))
            using (var memory = new MemoryStream())
            {
                stream.CopyTo(memory);
                return memory.ToArray();
            }
        }

        // ---- the loader

        static bool HasLoader(string folder)
        {
            return LoaderNames.Concat(OtherLoaderNames).Any(name => IsLoader(Path.Combine(folder, name)));
        }

        static bool IsLoader(string path)
        {
            if (!File.Exists(path))
                return false;
            // "ASI Loader" or "ASI-Loader", in one byte a letter or two: older builds have no version to read
            var text = Encoding.GetEncoding(28591).GetString(File.ReadAllBytes(path));
            return Regex.IsMatch(text, "A\0?S\0?I\0?[ -]\0?L\0?o\0?a\0?d\0?e\0?r");
        }

        static void PutLoader(string folder)
        {
            var name = LoaderNames.FirstOrDefault(n => !File.Exists(Path.Combine(folder, n)));
            if (name == null)
                throw new IOException("no name left for the loader");
            Put(Path.Combine(folder, name), Carried("d3d8.dll"));
            var ini = Path.Combine(folder, "d3d8.ini");
            if (name == "d3d8.dll" && !File.Exists(ini))
                Put(ini, Carried("d3d8.ini"));
        }

        // ---- the picture

        // Two of them would fix the same thing twice. Mafia.FusionFix is the later name of the same mod
        static bool HasWidescreenFix(string folder)
        {
            return new[] { "", "scripts", "plugins", "update" }.Select(name => Path.Combine(folder, name)).Where(Directory.Exists)
                .SelectMany(place => Directory.EnumerateFiles(place, "*.asi"))
                .Any(path => Regex.IsMatch(Path.GetFileName(path), "widescreen|fusionfix", RegexOptions.IgnoreCase));
        }

        // In a folder of the mod's own: the game's fonts stay as they are, the mod gives it these (fonts.cpp).
        // They are not in the public sources: a launcher built from those carries none, and the game keeps its own
        static void PutFonts(string folder)
        {
            if (Assembly.GetExecutingAssembly().GetManifestResourceInfo("fonts.zip") == null)
                return;
            Directory.CreateDirectory(folder);
            using (var zip = new ZipArchive(new MemoryStream(Carried("fonts.zip"))))
                foreach (var entry in zip.Entries)
                    using (var stream = entry.Open())
                    using (var memory = new MemoryStream())
                    {
                        stream.CopyTo(memory);
                        Put(Path.Combine(folder, entry.Name), memory.ToArray());
                    }
        }

        // ---- the settings

        static void PutIni(string path)
        {
            var ours = Carried(Ini);
            if (!File.Exists(path))
            {
                Put(path, ours);
                return;
            }
            var theirs = File.ReadAllBytes(path);
            var merged = MergeIni(theirs, ours);
            if (merged != null)
                Put(path, merged);
        }

        // A byte is a letter here: whatever code page the player's file is in, it comes out as it went in
        static readonly Encoding Bytes = Encoding.GetEncoding(28591);

        /// <summary>The player's file, byte for byte, and after it the sections it does not have yet. Null: it has them all.</summary>
        public static byte[] MergeIni(byte[] theirs, byte[] ours)
        {
            var wide = theirs.Length >= 2 && theirs[0] == 0xFF && theirs[1] == 0xFE;
            var encoding = wide ? Encoding.Unicode : Bytes;
            var text = encoding.GetString(theirs);
            var known = new HashSet<string>(Sections(text).Select(s => s.Key), StringComparer.OrdinalIgnoreCase);
            var added = Sections(Bytes.GetString(ours)).Where(s => !known.Contains(s.Key)).ToList();
            if (added.Count == 0)
                return null;

            var result = new StringBuilder(text);
            if (text.Length > 0 && !text.EndsWith("\n"))
                result.Append("\r\n");
            foreach (var section in added)
                result.Append("\r\n").Append(Regex.Replace(section.Value.Trim(), "\r?\n", "\r\n")).Append("\r\n");
            return encoding.GetBytes(result.ToString());
        }

        static IEnumerable<KeyValuePair<string, string>> Sections(string text)
        {
            var heads = Regex.Matches(text, "^(?:\u00EF\u00BB\u00BF|\uFEFF)?[ \t]*\\[([^\\]\r\n]+)\\]", RegexOptions.Multiline).Cast<Match>().ToList();
            for (var i = 0; i < heads.Count; ++i)
            {
                var end = i + 1 < heads.Count ? heads[i + 1].Index : text.Length;
                yield return new KeyValuePair<string, string>(heads[i].Groups[1].Value.Trim(), text.Substring(heads[i].Index, end - heads[i].Index));
            }
        }
    }
}
