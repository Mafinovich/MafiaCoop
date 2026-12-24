using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Net.Http;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using System.Threading.Tasks;

namespace MafiaCoop.Launcher
{
    /// <summary>A newer launcher, which carries a newer mod: one file to update, and the two never disagree.
    /// The source is a web address or a folder with two files, made by tools/release.ps1: update.txt says the version, size
    /// and SHA-256 and is signed; MafiaCoop.exe is the launcher. Nothing without our signature is ever started.</summary>
    class Updater
    {
        public const string ReplaceArgument = "-replace";

        const string Manifest = "update.txt", Launcher = "MafiaCoop.exe", SignatureLine = "signature=";
        const int MaxManifest = 16 * 1024;
        const long MaxLauncher = 200L << 20;

        static readonly string Folder = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "MafiaCoop", "update");
        static string Own => Assembly.GetExecutingAssembly().Location;

        readonly string source, key;

        /// <param name="chosen">launcher.ini, updates=: another source, for tests; "off": none.</param>
        public Updater(string chosen)
        {
            source = chosen != "" ? chosen : Assembly.GetExecutingAssembly()
                .GetCustomAttributes<AssemblyMetadataAttribute>().First(a => a.Key == "UpdateSource").Value;
            using (var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream("update_key.xml"))
                key = stream == null ? null : new StreamReader(stream).ReadToEnd();
        }

        public bool Enabled => key != null && !string.IsNullOrEmpty(source) && source != "off";

        public class Update
        {
            public Version Version;
            public long Size;
            public string Sha256;
        }

        /// <summary>Null: nothing newer, no answer, or an answer that is not ours.</summary>
        public async Task<Update> Check()
        {
            if (!Enabled)
                return null;
            try
            {
                using (var memory = new MemoryStream())
                {
                    using (var from = await Open(Manifest))
                        await Copy(from, memory, MaxManifest, null);
                    var update = Read(memory.ToArray(), key);
                    return update != null && update.Version > ModFiles.Version ? update : null;
                }
            }
            catch (Exception e) when (IsExpected(e))
            {
                return null;
            }
        }

        /// <summary>The path of the checked file; null: it did not come, or came wrong.</summary>
        public async Task<string> Download(Update update, Action<int> percent)
        {
            var path = Path.Combine(Folder, $"MafiaCoop-{update.Version}.exe");
            try
            {
                Directory.CreateDirectory(Folder);
                using (var from = await Open(Launcher))
                using (var to = new FileStream(path, FileMode.Create, FileAccess.Write, FileShare.None))
                    await Copy(from, to, update.Size, done => percent((int)(done * 100 / update.Size)));
                // The version inside too: a wrong number in the manifest would make the launcher update itself for ever
                if (await Task.Run(() => new FileInfo(path).Length == update.Size && HashOf(path) == update.Sha256)
                    && ModFiles.VersionOf(path) == update.Version)
                    return path;
                File.Delete(path);
            }
            catch (Exception e) when (IsExpected(e))
            {
                // The next start tries again
            }
            return null;
        }

        /// <summary>Puts the checked file in our place and starts it; the caller closes. False: we stay.</summary>
        public static async Task<bool> Apply(string path)
        {
            try
            {
                try
                {
                    Replace(path, Own);
                }
                catch (UnauthorizedAccessException)
                {
                    if (await ModFiles.RunAsAdministrator(path, $"{ReplaceArgument} \"{Own}\"") != 0)
                        return false;
                }
                Process.Start(new ProcessStartInfo(Own) { UseShellExecute = true, WorkingDirectory = Path.GetDirectoryName(Own) });
                return true;
            }
            catch (Exception e) when (IsExpected(e) || e is System.ComponentModel.Win32Exception)
            {
                return false;
            }
        }

        /// <summary>A running program cannot be written over, but it can be renamed.</summary>
        public static void Replace(string with, string target)
        {
            if (ModFiles.VersionOf(target) >= ModFiles.VersionOf(with))
                return;  // another launcher of the same file was faster
            var fresh = target + ".new";
            var old = $"{target}.{Guid.NewGuid():N}.old";
            try
            {
                File.Copy(with, fresh, true);
                File.Move(target, old);
                try
                {
                    File.Move(fresh, target);
                }
                catch
                {
                    File.Move(old, target);
                    throw;
                }
            }
            finally
            {
                File.Delete(fresh);
            }
        }

        /// <summary>What the last update left: its predecessor may still be closing.</summary>
        public static async void CleanUp()
        {
            for (var attempt = 0; attempt < 5; ++attempt)
            {
                await Task.Delay(2000);
                try
                {
                    foreach (var old in Directory.GetFiles(Path.GetDirectoryName(Own), Path.GetFileName(Own) + ".*.old"))
                        File.Delete(old);
                    if (Directory.Exists(Folder))
                        foreach (var file in Directory.GetFiles(Folder, "MafiaCoop-*.exe").Where(f => ModFiles.VersionOf(f) <= ModFiles.Version))
                            File.Delete(file);
                    return;
                }
                catch (Exception e) when (IsExpected(e))
                {
                    // Again in a moment
                }
            }
        }

        /// <summary>Null: not signed by us, or nonsense.</summary>
        public static Update Read(byte[] manifest, string key)
        {
            var text = Encoding.UTF8.GetString(manifest);
            var end = text.LastIndexOf(SignatureLine, StringComparison.Ordinal);
            if (end <= 0 || text[end - 1] != '\n')
                return null;
            var signed = Encoding.UTF8.GetBytes(text.Substring(0, end));
            using (var rsa = new RSACng())
            {
                rsa.FromXmlString(key);
                if (!rsa.VerifyData(signed, Convert.FromBase64String(text.Substring(end + SignatureLine.Length).Trim()),
                    HashAlgorithmName.SHA256, RSASignaturePadding.Pkcs1))
                    return null;
            }

            var values = new Dictionary<string, string>();
            foreach (var line in text.Substring(0, end).Split('\n'))
            {
                var split = line.IndexOf('=');
                if (split > 0)
                    values[line.Substring(0, split)] = line.Substring(split + 1).Trim();
            }
            if (!values.TryGetValue("version", out var version) || !Version.TryParse(version, out var parsed)
                || !values.TryGetValue("size", out var size) || !long.TryParse(size, out var bytes) || bytes <= 0 || bytes > MaxLauncher
                || !values.TryGetValue("sha256", out var sha256))
                return null;
            // Four numbers, as a file has them: 0.9.1 is less than 0.9.1.0
            return new Update
            {
                Version = new Version(parsed.Major, parsed.Minor, Math.Max(0, parsed.Build), Math.Max(0, parsed.Revision)),
                Size = bytes, Sha256 = sha256.ToLowerInvariant()
            };
        }

        static string HashOf(string path)
        {
            using (var sha = SHA256.Create())
            using (var file = File.OpenRead(path))
                return BitConverter.ToString(sha.ComputeHash(file)).Replace("-", "").ToLowerInvariant();
        }

        static readonly HttpClient Http = new HttpClient { Timeout = TimeSpan.FromSeconds(15) };  // to the first bytes only

        async Task<Stream> Open(string name)
        {
            if (!Uri.TryCreate(source.TrimEnd('/') + "/" + name, UriKind.Absolute, out var address) || address.IsFile)
                return File.OpenRead(Path.Combine(source, name));
            var response = await Http.GetAsync(address, HttpCompletionOption.ResponseHeadersRead);
            response.EnsureSuccessStatusCode();
            return await response.Content.ReadAsStreamAsync();
        }

        // No more than promised, and not for ever: a dead connection says nothing by itself
        static async Task Copy(Stream from, Stream to, long most, Action<long> progress)
        {
            var buffer = new byte[1 << 16];
            long done = 0;
            while (true)
            {
                var read = from.ReadAsync(buffer, 0, buffer.Length);
                if (await Task.WhenAny(read, Task.Delay(30000)) != read)
                {
                    from.Dispose();
                    _ = read.ContinueWith(t => t.Exception, TaskContinuationOptions.OnlyOnFaulted);
                    throw new IOException("no data for 30 s");
                }
                var count = await read;
                if (count == 0)
                    return;
                done += count;
                if (done > most)
                    throw new IOException("more data than promised");
                to.Write(buffer, 0, count);
                progress?.Invoke(done);
            }
        }

        static bool IsExpected(Exception e)
        {
            return e is IOException || e is UnauthorizedAccessException || e is HttpRequestException || e is TaskCanceledException
                || e is CryptographicException || e is FormatException || e is ArgumentException || e is NotSupportedException
                || e is ObjectDisposedException;
        }
    }
}
