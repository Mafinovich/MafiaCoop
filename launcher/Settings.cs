using System;
using System.Collections.Generic;
using System.IO;

namespace MafiaCoop.Launcher
{
    /// <summary>What the launcher remembers: %APPDATA%\MafiaCoop\launcher.ini, a key=value a line.</summary>
    class Settings
    {
        static readonly string FilePath = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "MafiaCoop", "launcher.ini");

        readonly Dictionary<string, string> values = new Dictionary<string, string>();

        public Settings()
        {
            try
            {
                foreach (var line in File.ReadAllLines(FilePath))
                {
                    var split = line.IndexOf('=');
                    if (split > 0)
                        values[line.Substring(0, split)] = line.Substring(split + 1);
                }
            }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException)
            {
                // The first start
            }
        }

        public string this[string key]
        {
            get => values.TryGetValue(key, out var value) ? value : "";
            set => values[key] = value ?? "";
        }

        public void Save()
        {
            try
            {
                Directory.CreateDirectory(Path.GetDirectoryName(FilePath));
                var lines = new List<string>();
                foreach (var pair in values)
                    lines.Add(pair.Key + "=" + pair.Value);
                File.WriteAllLines(FilePath, lines);
            }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException)
            {
                // Then it asks again next time
            }
        }
    }
}
