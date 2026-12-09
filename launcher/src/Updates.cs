using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using System.Windows.Forms;

namespace AO40Launcher
{
    static class Updates
    {
        public const string LauncherExe = "ArmyOfTwo40thDayLauncher.exe";
        public const string ResumeGameArgument = "--resume-game-update=";
        const string VersionFileName = "ao40recomp.version";
        const string ShaderCompiler = "ao40_d3dcompiler_47.dll";
        public static readonly string Current = ((AssemblyInformationalVersionAttribute)Attribute.GetCustomAttribute(
            typeof(Updates).Assembly, typeof(AssemblyInformationalVersionAttribute))).InformationalVersion;
        public static string Dir { get { return Path.GetDirectoryName(Application.ExecutablePath); } }
        static string Stage { get { return Path.Combine(Dir, "update.tmp"); } }
        static string installedPath;
        static Installed cachedInstall;

        public sealed class Installed
        {
            public string Version, Channel, Isa, Origin;
            public bool Released { get { return Origin == "release"; } }
        }

        public sealed class Offer
        {
            public ReleaseCatalog.Release Target;
            public bool Removed, ChooseChannel, OtherChannel, Unavailable;
        }

        public static string InitialChannel { get { return ReleaseCatalog.ChannelOf(Current) ?? ReleaseCatalog.Stable; } }

        public static Offer Decide(ReleaseCatalog.ListingResult listing, Installed installed, bool hasGame)
        {
            var offer = new Offer();
            if (listing == null || !listing.Complete) return offer;
            string name = hasGame ? installed?.Channel : InitialChannel;
            var channel = listing.Find(name);
            offer.OtherChannel = listing.Channels.Exists(other => other.Name != name &&
                ReleaseCatalog.Compare(other.Latest.Version, installed?.Version ?? Current) >= 0);
            if (!hasGame || installed?.Released == true)
            {
                offer.Removed = hasGame && listing.MissingTag == installed.Version;
                if (channel == null)
                {
                    offer.ChooseChannel = listing.Channels.Count != 0;
                    offer.Unavailable = hasGame && !offer.Removed;
                }
                else if (!hasGame || offer.Removed || ReleaseCatalog.Compare(channel.Latest.Version, installed.Version) > 0 ||
                    (channel.Latest.Version == installed.Version &&
                        (!IsInstalled(channel.Latest, installed) || NeedsBundledLauncher(channel.Latest))))
                    offer.Target = channel.Latest;
                else
                    offer.Unavailable = channel.Find(installed.Version) == null;
            }
            return offer;
        }

        public static Installed InstalledGame(string gameExe = null)
        {
            gameExe = gameExe ?? Path.Combine(Dir, Game.ExeName);
            if (!string.Equals(installedPath, gameExe, StringComparison.OrdinalIgnoreCase))
            {
                cachedInstall = ReadInstallation(gameExe);
                installedPath = gameExe;
            }
            return cachedInstall;
        }

        public static void RefreshInstallation()
        {
            installedPath = null;
        }

        static Installed ReadInstallation(string gameExe)
        {
            if (!File.Exists(gameExe)) return null;
            try
            {
                string version = FileVersionInfo.GetVersionInfo(gameExe).ProductVersion;
                bool local = version != null && version.StartsWith("local-", StringComparison.Ordinal);
                var data = new Dictionary<string, string>(StringComparer.Ordinal);
                string marker = Path.Combine(Path.GetDirectoryName(gameExe), VersionFileName);
                if (!File.Exists(marker)) return local ? new Installed { Version = version, Origin = "local" } : null;
                foreach (string line in File.ReadAllLines(marker))
                {
                    int split = line.IndexOf('=');
                    if (split >= 0) data[line.Substring(0, split).Trim()] = line.Substring(split + 1).Trim();
                }
                string channel, recordedTag, isa, origin;
                if (local)
                {
                    data.TryGetValue("isa", out isa);
                    return new Installed { Version = version, Origin = "local", Isa = isa };
                }
                if (data.TryGetValue("release_version", out recordedTag) && recordedTag == version &&
                    data.TryGetValue("channel", out channel) && ReleaseCatalog.ChannelOf(version) == channel &&
                    data.TryGetValue("isa", out isa) && (isa == "avx1" || isa == "avx2") &&
                    data.TryGetValue("origin", out origin) && origin == "release")
                    return new Installed { Version = version, Channel = channel, Isa = isa, Origin = origin };
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
            return null;
        }

        public static bool ManagesGame(string gameExe)
        {
            return gameExe == null || string.Equals(Path.GetFullPath(Path.GetDirectoryName(gameExe)),
                Dir, StringComparison.OrdinalIgnoreCase);
        }

        public static bool IsInstalled(ReleaseCatalog.Release release, Installed installed)
        {
            return installed != null && installed.Released && installed.Version == release.Version &&
                installed.Isa == release.Isa;
        }

        public static bool NeedsBundledLauncher(ReleaseCatalog.Release release)
        {
            return release.Channel != ReleaseCatalog.ChannelOf(Current) ||
                ReleaseCatalog.Compare(release.Version, Current) > 0;
        }

        public static bool UpdateLauncherFirst(ReleaseCatalog.Release release)
        {
            return ReleaseCatalog.Compare(release.Version, Current) > 0;
        }

        public static Mutex PackageMutex(string exe)
        {
            using (var sha = SHA256.Create())
                return new Mutex(false, "Local\\AO40Launcher-" + Convert.ToBase64String(
                    sha.ComputeHash(Encoding.UTF8.GetBytes(exe.ToUpperInvariant()))).Replace('/', '_'));
        }

        public static bool Acquire(Mutex mutex, int timeout)
        {
            try { return mutex.WaitOne(timeout); }
            catch (AbandonedMutexException) { return true; }
        }

        public static void Prepare(ReleaseCatalog.Release release, Action<long, long> progress, Func<bool> cancel,
            bool launcherOnly = false)
        {
            Recover(Dir);
            Directory.CreateDirectory(Stage);
            string zip = Path.Combine(Stage, "game.zip");
            string files = Path.Combine(Stage, "new");
            string launcher = Path.GetFileName(Application.ExecutablePath);
            if (GamePath(launcher)) throw new IOException("Please use the original launcher filename.");
            Directory.CreateDirectory(files);
            if (launcherOnly || NeedsBundledLauncher(release))
            {
                string path = SafePath(files, launcher);
                DownloadChecked(release.Launcher, path, progress, cancel);
                if (FileVersionInfo.GetVersionInfo(path).ProductVersion != release.Version)
                    throw new InvalidDataException("The launcher version does not match the release");
            }
            if (launcherOnly) return;
            DownloadChecked(release.Game, zip, progress, cancel);
            using (var archive = ZipFile.OpenRead(zip))
            {
                var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                foreach (var entry in archive.Entries)
                {
                    string name = entry.FullName;
                    if (!GamePath(name) || !seen.Add(name))
                        throw new InvalidDataException("Unexpected entry in game archive: " + name);
                    string path = SafePath(files, name);
                    Directory.CreateDirectory(Path.GetDirectoryName(path));
                    using (var source = entry.Open())
                    using (var output = new FileStream(path, FileMode.CreateNew)) source.CopyTo(output);
                    if (cancel()) throw new OperationCanceledException();
                }
                if (!seen.Contains(Game.ExeName) || !seen.Contains(VersionFileName) ||
                    !seen.Contains("rexruntime.dll") || !seen.Contains("rexgpu-xenos.dll"))
                    throw new InvalidDataException("The game archive is incomplete");
            }
            string expected = "release_version = " + release.Version + "\nchannel = " + release.Channel +
                "\nisa = " + release.Isa + "\norigin = release\n";
            if (File.ReadAllText(Path.Combine(files, VersionFileName)).Replace("\r\n", "\n") != expected ||
                FileVersionInfo.GetVersionInfo(Path.Combine(files, Game.ExeName)).ProductVersion != release.Version)
                throw new InvalidDataException("The package version does not match the release");
        }

        static bool GamePath(string name)
        {
            switch (name)
            {
                case Game.ExeName: case VersionFileName:
                case "rexruntime.dll": case "rexgpu-xenos.dll": case "gamecontrollerdb.txt":
                case ShaderCompiler:
                case "steam_api64.dll": case "ao2_install.exe": case "ao40mp.exe":
                case "settings/audio.toml": case "settings/graphics.toml": case "settings/hardware.toml":
                case "settings/mapping.toml": case "settings/online.toml":
                case "subtitles/en.tsv": case "subtitles/ru.tsv":
                    return true;
            }
            return System.Text.RegularExpressions.Regex.IsMatch(name, @"\Alocalization/rus/(?:dlc/)?[a-zA-Z0-9_]+\.int\z");
        }

        static string SafePath(string root, string name)
        {
            string path = root;
            foreach (string segment in name.Replace('\\', '/').Split('/'))
            {
                if (segment.Length == 0 || segment == "." || segment == ".." ||
                    segment.EndsWith(".") || segment.EndsWith(" ") || segment.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0)
                    throw new InvalidDataException("Invalid package path: " + name);
                path = Path.Combine(path, segment);
                if ((File.Exists(path) || Directory.Exists(path)) &&
                    (File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0)
                    throw new IOException("The update path is a link: " + path);
            }
            return path;
        }

        public static void InstallBundledCompiler()
        {
            if (!File.Exists(Path.Combine(Dir, Game.ExeName))) return;
            using (var resource = typeof(Updates).Assembly.GetManifestResourceStream("AO40Launcher." + ShaderCompiler))
            {
                if (resource == null) return;
                string destination = Path.Combine(Dir, ShaderCompiler);
                if (File.Exists(destination)) return;
                string temporary = Path.Combine(Dir, Guid.NewGuid().ToString("N") + ".tmp");
                try
                {
                    try
                    {
                        using (var output = new FileStream(temporary, FileMode.CreateNew))
                            resource.CopyTo(output);
                        File.Move(temporary, destination);
                    }
                    finally { File.Delete(temporary); }
                }
                catch (IOException ex) { Trace.TraceWarning(ex.Message); }
                catch (UnauthorizedAccessException ex) { Trace.TraceWarning(ex.Message); }
            }
        }

        static void DownloadChecked(ReleaseCatalog.Asset asset, string path, Action<long, long> progress, Func<bool> cancel)
        {
            if (cancel()) throw new OperationCanceledException();
            using (var response = ReleaseCatalog.Download(asset))
            using (var input = response.GetResponseStream())
            using (var output = new FileStream(path, FileMode.CreateNew))
            using (var sha = SHA256.Create())
            {
                long total = response.ContentLength, done = 0;
                var buffer = new byte[1 << 16];
                progress(done, total);
                int count;
                while ((count = input.Read(buffer, 0, buffer.Length)) > 0)
                {
                    if (cancel()) throw new OperationCanceledException();
                    output.Write(buffer, 0, count);
                    sha.TransformBlock(buffer, 0, count, null, 0);
                    done += count;
                    progress(done, total);
                }
                sha.TransformFinalBlock(buffer, 0, 0);
                string hash = BitConverter.ToString(sha.Hash).Replace("-", "").ToLowerInvariant();
                if (hash != asset.Sha256 || (total >= 0 && done != total))
                    throw new InvalidDataException("The download does not match the release SHA-256");
            }
        }

        public static bool HasPendingUpdate(string dir)
        {
            string stage = SafePath(dir, "update.tmp");
            return File.Exists(SafePath(stage, "journal")) && !File.Exists(SafePath(stage, "committed"));
        }

        public static void StartApply(bool backup, bool recovery = false, string resumeGame = null, bool manualGame = false)
        {
            string helper = Path.Combine(Stage, "apply.exe");
            if (!recovery || !File.Exists(helper)) File.Copy(Application.ExecutablePath, helper);
            var argv = new List<string>
            {
                "--apply-release=" + Process.GetCurrentProcess().Id,
                "--target-exe=" + Application.ExecutablePath,
            };
            if (backup) argv.Add("--backup-user-data");
            if (recovery) argv.Add("--recover-release");
            if (resumeGame != null) argv.Add("--launcher-only");
            argv.Add("--");
            string[] original = Environment.GetCommandLineArgs();
            for (int i = 1; i < original.Length; ++i)
                if (recovery || !original[i].StartsWith(ResumeGameArgument, StringComparison.Ordinal))
                    argv.Add(original[i]);
            if (resumeGame != null) argv.Add(ResumeGameArgument + (manualGame ? "manual:" : "") + resumeGame);
            Start(helper, argv);
        }

        public static void ApplyAfterExit(int parent, string exe, bool backup, bool recovery, bool launcherOnly,
            IEnumerable<string> original)
        {
            try
            {
                using (var process = Process.GetProcessById(parent))
                    if (!process.WaitForExit(30000)) throw new IOException("Close the launcher before installing the update.");
            }
            catch (ArgumentException) { }
            string dir = Path.GetDirectoryName(exe);
            using (var mutex = PackageMutex(exe))
            {
                if (!Acquire(mutex, 15000)) throw new IOException("Another launcher is using the installation.");
                try
                {
                    if (recovery) Recover(dir);
                    else
                    {
                        if (!launcherOnly && Game.IsRunning()) throw new IOException("Close the game before installing the update.");
                        if (backup) UserData.Backup();
                        try
                        {
                            Apply(dir, Path.GetFileName(exe), launcherOnly);
                            try { Start(exe, original); }
                            catch
                            {
                                File.Delete(Path.Combine(dir, "update.tmp", "committed"));
                                throw;
                            }
                        }
                        catch
                        {
                            Recover(dir);
                            throw;
                        }
                    }
                    if (recovery) Start(exe, original);
                }
                finally { mutex.ReleaseMutex(); }
            }
        }

        static void Start(string exe, IEnumerable<string> args)
        {
            var quoted = new List<string>();
            foreach (string arg in args) quoted.Add(Game.Quote(arg));
            using (var process = Process.Start(new ProcessStartInfo(exe, string.Join(" ", quoted))
            {
                WorkingDirectory = Path.GetDirectoryName(exe), UseShellExecute = false,
            }))
                if (process == null) throw new IOException("Could not start " + exe);
        }

        internal static void Apply(string dir, string exe, bool launcherOnly = false)
        {
            string stage = SafePath(dir, "update.tmp"), files = SafePath(stage, "new"), before = SafePath(stage, "before");
            string journal = SafePath(stage, "journal");
            var entries = new List<string>();
            foreach (string source in Directory.GetFiles(files, "*", SearchOption.AllDirectories))
            {
                string name = source.Substring(files.Length + 1).Replace('\\', '/');
                if (name != exe && (launcherOnly || !GamePath(name)))
                    throw new InvalidDataException("Invalid staged file: " + name);
                entries.Add(name);
            }
            if (launcherOnly ? !entries.Contains(exe) : !entries.Contains(Game.ExeName) || !entries.Remove(VersionFileName))
                throw new InvalidDataException("Incomplete staged update");
            if (!launcherOnly) entries.Add(VersionFileName);
            var changes = new List<string>();
            const string versus = "ao40mp.exe";
            string installedVersus = SafePath(dir, versus);
            if (!launcherOnly && !entries.Contains(versus) && File.Exists(installedVersus))
            {
                var installed = ReadInstallation(Path.Combine(dir, Game.ExeName));
                if (installed?.Released == true && FileVersionInfo.GetVersionInfo(installedVersus).ProductVersion == installed.Version)
                    changes.Add("-" + versus);
            }
            foreach (string name in entries)
            {
                bool exists = File.Exists(SafePath(dir, name));
                if (exists && name.StartsWith("settings/", StringComparison.Ordinal)) continue;
                changes.Add((exists ? "=" : "+") + name);
            }
            File.WriteAllLines(journal + ".new", changes);
            File.Move(journal + ".new", journal);
            foreach (string change in changes)
            {
                string name = change.Substring(1);
                string path = SafePath(dir, name), source = SafePath(files, name);
                Directory.CreateDirectory(Path.GetDirectoryName(path));
                if (change[0] != '+')
                {
                    string saved = SafePath(before, name);
                    Directory.CreateDirectory(Path.GetDirectoryName(saved));
                    if (change[0] == '-') File.Move(path, saved);
                    else File.Replace(source, path, saved);
                }
                else File.Move(source, path);
            }
            using (File.Create(SafePath(stage, "committed"))) { }
        }

        public static void Recover(string dir)
        {
            string stage = SafePath(dir, "update.tmp");
            if (!Directory.Exists(stage)) return;
            string journal = SafePath(stage, "journal");
            if (File.Exists(journal) && !File.Exists(SafePath(stage, "committed")))
            {
                string before = SafePath(stage, "before");
                string files = SafePath(stage, "new");
                string[] changes = File.ReadAllLines(journal);
                for (int i = changes.Length - 1; i >= 0; --i)
                {
                    string change = changes[i];
                    if (change.Length < 2 || (change[0] != '=' && change[0] != '+' && change[0] != '-'))
                        throw new InvalidDataException("Invalid update journal");
                    string name = change.Substring(1);
                    string target = SafePath(dir, name), saved = SafePath(before, name);
                    if (change[0] != '+' && File.Exists(saved))
                    {
                        if (File.Exists(target)) File.Replace(saved, target, null);
                        else File.Move(saved, target);
                    }
                    else if (change[0] == '+' && !File.Exists(SafePath(files, name))) File.Delete(target);
                }
                File.Delete(journal);
            }
            foreach (string folder in Directory.GetDirectories(stage)) Directory.Delete(folder, true);
            foreach (string file in Directory.GetFiles(stage))
            {
                try { File.Delete(file); }
                catch (IOException) when (Path.GetFileName(file) == "apply.exe") { }
                catch (UnauthorizedAccessException) when (Path.GetFileName(file) == "apply.exe") { }
            }
            if (Directory.GetFileSystemEntries(stage).Length == 0) Directory.Delete(stage);
        }
    }
}
