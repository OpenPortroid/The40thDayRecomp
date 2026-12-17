using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;

namespace AO40Launcher
{
    sealed class InstallException : Exception
    {
        public InstallException(string message) : base(message)
        {
        }
    }

    // Something the user picked: a disc image, a content package or a folder
    // with the extracted game.
    sealed class InstallSource
    {
        public string Path;
        public string Kind;      // game, tu, dlc
        public bool Folder;
        public bool Iso;         // a disc image, read by the launcher itself (Xdvdfs)
        public bool BuiltInTitleUpdate;
        public uint Title;
        public string Name = "";
        public long Bytes;

        public string Caption
        {
            get
            {
                string n = Name.Length > 0 ? Name : System.IO.Path.GetFileName(Path.TrimEnd('\\', '/'));
                return n + " · " + Installer.Size(Bytes);
            }
        }
    }

    // Puts the user's own copy of the game where the game looks for it:
    // <game folder>\assets (the disc's files and the .xexp files of Title Update 3) and
    // Documents\ao40recomp\0000000000000000\454108D8\00000002\<package>
    // (downloadable content: the runtime lists folders there, it does not
    // mount packages). Disc images (.iso) and extracted folders are read by the
    // launcher; Games on Demand and DLC packages (STFS) by ao2_install.exe next
    // to the game or the launcher.
    // The build is recompiled from the disc's default.xex patched by Title Update 3
    // (default.xexp, applied by the runtime as it loads the executable): the game
    // does not start without it, and the DLC needs it.
    static class Installer
    {
        public const string ToolName = "ao2_install.exe";
        public const uint TitleId = 0x454108D8;
        // The executable this build was recompiled from (media 44388CF4, version 0.0.0.2)
        // and its patch from Title Update 3 (version 0.0.3.2).
        const string XexSha1 = "ae7fe0464836c0c5b4bf75fc3e82bbf12d86af1f";
        const string XexpSha1 = "4de5c80bdfe2b546d7005e1ae206858268c9045b";
        const string XexpName = "default.xexp";
        const string SkipDir = "$SystemUpdate";
        const int Tu3PackageSize = 3985408;
        const string Tu3PackageSha256 = "f8dd588f120c27c524d961cb9a93ce18dc923b04da88c91ffe254aefc68bdfc0";

        const int ThreadModeBackgroundBegin = 0x00010000;
        const int ThreadModeBackgroundEnd = 0x00020000;

        [DllImport("kernel32.dll")]
        static extern IntPtr GetCurrentThread();

        [DllImport("kernel32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        static extern bool SetThreadPriority(IntPtr thread, int priority);

        public static string Size(long bytes)
        {
            return bytes >= 1L << 30 ? (bytes / (double)(1L << 30)).ToString("0.0", CultureInfo.InvariantCulture) + L.T(" GB")
                : (bytes / (double)(1L << 20)).ToString("0", CultureInfo.InvariantCulture) + L.T(" MB");
        }

        // Where the game keeps settings\ and assets\, as the game itself finds it
        // (utils::RepoRoot): the folder of the executable in a release, port\ for
        // a build in port\out\build\<preset>.
        public static string DataRoot(string gameDir, bool forSettings = false)
        {
            try
            {
                var dir = new DirectoryInfo(gameDir);
                for (int i = 0; i < 6 && dir != null; i++, dir = dir.Parent)
                {
                    if (File.Exists(Path.Combine(dir.FullName, "ao40recomp_manifest.toml")) ||
                        Directory.Exists(Path.Combine(dir.FullName, "settings")) ||
                        // An assets-only ancestor is a legacy lookup hint for
                        // reading settings, never a new installation target.
                        (forSettings && Directory.Exists(Path.Combine(dir.FullName, "assets"))))
                    {
                        return dir.FullName;
                    }
                }
            }
            catch
            {
            }
            return gameDir;
        }

        // The folder the player chose for the game's files (the launcher's game_data_root; the game gets it as
        // --game_data_root); empty: assets\ next to the game.
        public static string AssetsOverride = "";

        public static string AssetsDir(string gameDir)
        {
            if (!string.IsNullOrEmpty(AssetsOverride))
            {
                try
                {
                    return Path.GetFullPath(AssetsOverride).TrimEnd(Path.DirectorySeparatorChar, '/');
                }
                catch
                {
                }
            }
            return Path.Combine(DataRoot(gameDir), "assets");
        }

        // The game's own folder name, made inside a folder the player picks (unless it is already the game's).
        public const string FolderName = "Army of Two The 40th Day";

        public static string InstallFolderFor(string picked)
        {
            string full = Path.GetFullPath(picked);
            if (full.Length > Path.GetPathRoot(full).Length)
            {
                full = full.TrimEnd(Path.DirectorySeparatorChar, '/'); // not "D:\" itself
            }
            string name = Path.GetFileName(full);
            if (string.Equals(name, FolderName, StringComparison.OrdinalIgnoreCase) ||
                string.Equals(name, "assets", StringComparison.OrdinalIgnoreCase) ||
                File.Exists(Path.Combine(full, "default.xex")) || Directory.Exists(Path.Combine(full, "AO3Game")))
            {
                return full;
            }
            return Path.Combine(full, FolderName);
        }

        // Free space on the drive of a folder (that may not exist yet); -1 when unknown.
        public static long FreeSpace(string dir)
        {
            try
            {
                return new DriveInfo(Path.GetPathRoot(Path.GetFullPath(dir))).AvailableFreeSpace;
            }
            catch
            {
                return -1;
            }
        }

        static string Sha1(string file)
        {
            using (var sha = SHA1.Create())
            using (var st = File.OpenRead(file))
            {
                return string.Concat(sha.ComputeHash(st).Select(b => b.ToString("x2")));
            }
        }

        static bool HashIs(string file, string sha1)
        {
            try
            {
                return File.Exists(file) && Sha1(file) == sha1;
            }
            catch
            {
                return false;
            }
        }

        // This exact retail TU3 is a read-only STFS package with two contiguous patch files.
        // Verify the entire package before relying on its layout. Other containers use the external reader.
        static byte[] ReadTu3Package(string path)
        {
            try
            {
                using (var stream = File.OpenRead(path))
                {
                    if (stream.Length != Tu3PackageSize) return null;
                    using (var reader = new BinaryReader(stream))
                    using (var sha = SHA256.Create())
                    {
                        byte[] package = reader.ReadBytes(Tu3PackageSize);
                        string digest = string.Concat(sha.ComputeHash(package).Select(b => b.ToString("x2")));
                        return digest == Tu3PackageSha256 ? package : null;
                    }
                }
            }
            catch (IOException ex)
            {
                throw new InstallException(ex.Message);
            }
            catch (UnauthorizedAccessException ex)
            {
                throw new InstallException(ex.Message);
            }
        }

        static void WriteTu3Patch(byte[] package, string path, int block, int length, Func<bool> cancelled)
        {
            const int blockSize = 0x1000;
            const int headerSize = 0xB000;
            const int blocksPerHashTable = 170;
            using (var output = File.Create(path))
            {
                while (length > 0)
                {
                    if (cancelled != null && cancelled()) throw new OperationCanceledException();
                    // One level-0 hash block per group and one level-1 block once the first group is passed.
                    int hashBlocks = block / blocksPerHashTable + 1 + (block >= blocksPerHashTable ? 1 : 0);
                    int count = Math.Min(length, blockSize);
                    output.Write(package, headerSize + (block + hashBlocks) * blockSize, count);
                    length -= count;
                    block++;
                }
            }
        }

        static uint BE32(byte[] b, int off)
        {
            return ((uint)b[off] << 24) | ((uint)b[off + 1] << 16) | ((uint)b[off + 2] << 8) | b[off + 3];
        }

        // The title id from a XEX2 header (execution info, optional header 0x40006), or 0.
        static uint XexTitle(string file)
        {
            try
            {
                using (var f = File.OpenRead(file))
                {
                    var head = new byte[(int)Math.Min(0x10000, f.Length)];
                    f.Read(head, 0, head.Length);
                    if (head.Length < 24 || Encoding.ASCII.GetString(head, 0, 4) != "XEX2")
                    {
                        return 0;
                    }
                    uint count = BE32(head, 0x14);
                    for (int i = 0; i < count && 0x18 + i * 8 + 8 <= head.Length; i++)
                    {
                        uint id = BE32(head, 0x18 + i * 8);
                        uint value = BE32(head, 0x18 + i * 8 + 4);
                        if (id == 0x00040006 && value + 16 <= head.Length)
                        {
                            return BE32(head, (int)value + 12);
                        }
                    }
                }
            }
            catch
            {
            }
            return 0;
        }

        public static bool GameInstalled(string gameDir)
        {
            string a = AssetsDir(gameDir);
            return Directory.Exists(Path.Combine(a, "AO3Game", "CookedXenon")) && HashIs(Path.Combine(a, "default.xex"), XexSha1);
        }

        public static bool UpdateInstalled(string gameDir)
        {
            return HashIs(Path.Combine(AssetsDir(gameDir), XexpName), XexpSha1);
        }

        // Where the game enumerates downloadable content: the SDK's user data
        // folder (Documents\ao40recomp), content of every player, marketplace content.
        public static string DlcRoot()
        {
            return Path.Combine(UserData.Root, "0000000000000000", TitleId.ToString("X8"), "00000002");
        }

        public static int InstalledDlcCount()
        {
            try
            {
                string root = DlcRoot();
                return Directory.Exists(root)
                    ? Directory.GetDirectories(root).Count(d => !d.EndsWith(".tmp") && Directory.EnumerateFileSystemEntries(d).Any())
                    : 0;
            }
            catch
            {
                return 0;
            }
        }

        static string Tool(string gameDir)
        {
            foreach (string dir in new[] { gameDir, AppDomain.CurrentDomain.BaseDirectory })
            {
                string tool = Path.Combine(dir, ToolName);
                if (File.Exists(tool))
                {
                    return tool;
                }
            }
            throw new InstallException(L.F("{0} is missing from the game folder: it reads Games on Demand and DLC packages " +
                "(a disc image or an extracted folder does not need it)", ToolName));
        }

        // Runs the tool; every output line goes to onLine. Returns the error text or null.
        static string RunTool(string gameDir, string args, Action<string> onLine, Func<bool> cancelled)
        {
            var psi = new ProcessStartInfo(Tool(gameDir), args)
            {
                WorkingDirectory = gameDir,
                UseShellExecute = false,
                CreateNoWindow = true,
                RedirectStandardOutput = true,
                StandardOutputEncoding = Encoding.UTF8,
            };
            // rexruntime.dll comes from the game's folder.
            psi.EnvironmentVariables["PATH"] = gameDir + ";" + (Environment.GetEnvironmentVariable("PATH") ?? "");
            string error = null;
            using (Process p = Process.Start(psi))
            {
                string line;
                while ((line = p.StandardOutput.ReadLine()) != null)
                {
                    if (cancelled != null && cancelled())
                    {
                        try
                        {
                            p.Kill();
                        }
                        catch
                        {
                        }
                        throw new OperationCanceledException();
                    }
                    if (line.StartsWith("ERROR "))
                    {
                        error = line.Substring(6);
                    }
                    else if (onLine != null)
                    {
                        onLine(line);
                    }
                }
                p.WaitForExit();
                if (p.ExitCode != 0 && error == null)
                {
                    error = "ao2_install: exit code " + p.ExitCode;
                }
            }
            return error;
        }

        static string ErrorText(string toolError)
        {
            switch (toolError)
            {
                case "not a disc image or a content package": return L.T("not an Xbox 360 disc image or a DLC package");
                case "damaged disc image": return L.T("the disc image is damaged");
                case "damaged content package": return L.T("the package is damaged");
                case "not a file": return L.T("file not found");
            }
            return toolError;
        }

        static string WrongUpdate(string name)
        {
            return name + ": " + L.T("another title update: the port needs Title Update 3 (TU_12K226O_0000008000000.00000000000O2)");
        }

        // What is this file or folder? Throws InstallException with a text for the user.
        public static InstallSource Probe(string gameDir, string path)
        {
            string name = Path.GetFileName(path.TrimEnd('\\', '/'));
            if (Directory.Exists(path) || string.Equals(name, "default.xex", StringComparison.OrdinalIgnoreCase))
            {
                string dir = Directory.Exists(path) ? path : Path.GetDirectoryName(path);
                if (!File.Exists(Path.Combine(dir, "default.xex")) || !Directory.Exists(Path.Combine(dir, "AO3Game")))
                {
                    throw new InstallException(L.T("This folder has no extracted game (default.xex and AO3Game)"));
                }
                long bytes = 0;
                foreach (string f in GameFiles(dir))
                {
                    bytes += new FileInfo(f).Length;
                }
                return new InstallSource { Path = dir, Kind = "game", Folder = true, Bytes = bytes };
            }
            if (name.EndsWith(".xexp", StringComparison.OrdinalIgnoreCase))
            {
                if (!HashIs(path, XexpSha1))
                {
                    throw new InstallException(WrongUpdate(name));
                }
                return new InstallSource { Path = path, Kind = "tu", Name = "Title Update 3", Bytes = new FileInfo(path).Length };
            }
            if (File.Exists(path) && ReadTu3Package(path) != null)
            {
                return new InstallSource
                {
                    Path = path, Kind = "tu", Name = "Title Update 3", Title = TitleId,
                    Bytes = Tu3PackageSize, BuiltInTitleUpdate = true,
                };
            }

            using (Xdvdfs iso = Xdvdfs.TryOpen(path))
            {
                if (iso != null)
                {
                    List<Xdvdfs.Entry> files = iso.Files();
                    if (!files.Any(f => string.Equals(f.Path, "default.xex", StringComparison.OrdinalIgnoreCase)))
                    {
                        throw new InstallException(L.F("{0}: no game on this disc (default.xex)", name));
                    }
                    return new InstallSource
                    {
                        Path = path, Kind = "game", Iso = true,
                        Bytes = files.Where(f => !Skipped(f.Path)).Sum(f => f.Length),
                    };
                }
            }

            var info = new Dictionary<string, string>();
            string error = RunTool(gameDir, "probe " + Game.Quote(path), line =>
            {
                int eq = line.IndexOf('=');
                if (eq > 0)
                {
                    info[line.Substring(0, eq)] = line.Substring(eq + 1);
                }
            }, null);
            if (error != null)
            {
                throw new InstallException(name + ": " + ErrorText(error));
            }
            var src = new InstallSource { Path = path };
            string v;
            src.Kind = info.TryGetValue("KIND", out v) ? v : "unknown";
            src.Name = info.TryGetValue("NAME", out v) ? v.Trim() : "";
            if (info.TryGetValue("TITLE", out v))
            {
                uint.TryParse(v, NumberStyles.HexNumber, CultureInfo.InvariantCulture, out src.Title);
            }
            if (info.TryGetValue("BYTES", out v))
            {
                long.TryParse(v, out src.Bytes);
            }
            if (src.Kind == "unknown")
            {
                throw new InstallException(L.F("{0}: no game on this disc (default.xex)", name));
            }
            if (src.Title != 0 && src.Title != TitleId)
            {
                throw new InstallException(L.F("{0}: this package belongs to another game ({1})", name, src.Title.ToString("X8")));
            }
            return src;
        }

        static bool Skipped(string rel)
        {
            int slash = rel.IndexOfAny(new[] { '/', '\\' });
            return slash >= 0 && string.Equals(rel.Substring(0, slash), SkipDir, StringComparison.OrdinalIgnoreCase);
        }

        static IEnumerable<string> GameFiles(string dir)
        {
            foreach (string f in Directory.GetFiles(dir))
            {
                yield return f;
            }
            foreach (string d in Directory.GetDirectories(dir))
            {
                if (string.Equals(Path.GetFileName(d), SkipDir, StringComparison.OrdinalIgnoreCase))
                {
                    continue;
                }
                foreach (string f in Directory.EnumerateFiles(d, "*", SearchOption.AllDirectories))
                {
                    yield return f;
                }
            }
        }

        static void CheckSpace(string dir, long need)
        {
            try
            {
                var drive = new DriveInfo(Path.GetPathRoot(Path.GetFullPath(dir)));
                if (drive.AvailableFreeSpace < need + (64L << 20))
                {
                    throw new InstallException(L.F("Not enough space on {0}: {1} needed, {2} free",
                        drive.Name, Size(need), Size(drive.AvailableFreeSpace)));
                }
            }
            catch (InstallException)
            {
                throw;
            }
            catch
            {
                // Network path etc.: the copy itself will tell.
            }
        }

        static void DeleteDir(string dir)
        {
            try
            {
                if (Directory.Exists(dir))
                {
                    foreach (string f in Directory.EnumerateFiles(dir, "*", SearchOption.AllDirectories))
                    {
                        File.SetAttributes(f, FileAttributes.Normal); // files from a disc can be read-only
                    }
                    Directory.Delete(dir, true);
                }
            }
            catch
            {
            }
        }

        // Moves everything under `from` into `to`, replacing files that are there.
        static void MoveInto(string from, string to)
        {
            if (!Directory.Exists(to))
            {
                Directory.Move(from, to);
                return;
            }
            foreach (string f in Directory.GetFiles(from))
            {
                string dest = Path.Combine(to, Path.GetFileName(f));
                if (File.Exists(dest))
                {
                    File.SetAttributes(dest, FileAttributes.Normal);
                    File.Delete(dest);
                }
                File.Move(f, dest);
            }
            foreach (string d in Directory.GetDirectories(from))
            {
                MoveInto(d, Path.Combine(to, Path.GetFileName(d)));
            }
            DeleteDir(from);
        }

        static void ExtractPackage(string gameDir, string source, string dest, string options, Action<long> progress, Func<bool> cancelled)
        {
            string error = RunTool(gameDir, "extract " + Game.Quote(source) + " " + Game.Quote(dest) + options, line =>
            {
                if (line.StartsWith("PROGRESS "))
                {
                    string[] p = line.Split(' ');
                    long done;
                    if (p.Length >= 2 && long.TryParse(p[1], out done))
                    {
                        progress(done);
                    }
                }
            }, cancelled);
            if (error != null)
            {
                throw new InstallException(ErrorText(error));
            }
        }

        static void CopyStream(Stream src, Stream dst, long length, byte[] buffer, ref long done, Action<long> progress, Func<bool> cancelled)
        {
            long left = length;
            while (left > 0)
            {
                if (cancelled())
                {
                    throw new OperationCanceledException();
                }
                int n = src.Read(buffer, 0, (int)Math.Min(buffer.Length, left));
                if (n <= 0)
                {
                    throw new InstallException(L.T("the disc image is damaged"));
                }
                dst.Write(buffer, 0, n);
                left -= n;
                done += n;
                progress(done);
            }
        }

        // The game's files (or only default.xex) from a folder, a disc image or a package into dest.
        static void ExtractGame(string gameDir, InstallSource game, string dest, bool xexOnly, Action<long> progress, Func<bool> cancelled)
        {
            long done = 0;
            var buffer = new byte[4 << 20];
            if (game.Folder)
            {
                foreach (string f in GameFiles(game.Path))
                {
                    string rel = f.Substring(game.Path.TrimEnd('\\', '/').Length + 1);
                    if (xexOnly && !string.Equals(rel, "default.xex", StringComparison.OrdinalIgnoreCase))
                    {
                        continue;
                    }
                    string to = Path.Combine(dest, rel);
                    Directory.CreateDirectory(Path.GetDirectoryName(to));
                    using (var src = File.OpenRead(f))
                    using (var dst = File.Create(to))
                    {
                        CopyStream(src, dst, src.Length, buffer, ref done, progress, cancelled);
                    }
                }
            }
            else if (game.Iso)
            {
                using (Xdvdfs iso = Xdvdfs.TryOpen(game.Path))
                {
                    if (iso == null)
                    {
                        throw new InstallException(L.T("the disc image is damaged"));
                    }
                    foreach (Xdvdfs.Entry e in iso.Files())
                    {
                        if (xexOnly ? !string.Equals(e.Path, "default.xex", StringComparison.OrdinalIgnoreCase) : Skipped(e.Path))
                        {
                            continue;
                        }
                        string to = Path.Combine(dest, e.Path.Replace('/', Path.DirectorySeparatorChar));
                        Directory.CreateDirectory(Path.GetDirectoryName(to));
                        using (var dst = File.Create(to))
                        {
                            CopyStream(iso.Open(e), dst, e.Length, buffer, ref done, progress, cancelled);
                        }
                    }
                }
            }
            else
            {
                ExtractPackage(gameDir, game.Path, dest, xexOnly ? " --only=default.xex" : " " + Game.Quote("--skip=" + SkipDir),
                    progress, cancelled);
            }
        }

        // The whole installation; `report` gets the step's name and the overall progress 0..1.
        // Throws InstallException (text for the user) or OperationCanceledException.
        public static void Run(string gameDir, InstallSource game, InstallSource update, IList<InstallSource> dlc,
            Action<string, double> report, Func<bool> cancelled)
        {
            string assets = AssetsDir(gameDir);
            if (game != null && game.Folder &&
                string.Equals(Path.GetFullPath(game.Path).TrimEnd('\\', '/'), Path.GetFullPath(assets).TrimEnd('\\', '/'),
                    StringComparison.OrdinalIgnoreCase) && GameInstalled(gameDir))
            {
                game = null;
            }
            string temp = assets + ".tmp";
            long total = (game != null ? game.Bytes : 0) + (update != null ? update.Bytes : 0) + dlc.Sum(d => d.Bytes);
            long before = 0;
            Func<string, Action<long>> step = name => done => report(name, total > 0 ? Math.Min(1.0, (before + done) / (double)total) : 0);
            // Background mode lowers disk I/O priority as well as CPU priority.
            IntPtr thread = GetCurrentThread();
            bool backgroundMode = SetThreadPriority(thread, ThreadModeBackgroundBegin);
            try
            {
                if (game != null)
                {
                    CheckSpace(assets, game.Bytes);
                    DeleteDir(temp);
                    Directory.CreateDirectory(temp);
                    report(L.T("Checking the game version"), 0);
                    string xex = Path.Combine(game.Folder ? game.Path : temp, "default.xex");
                    if (!game.Folder)
                    {
                        ExtractGame(gameDir, game, temp, true, d => { }, cancelled);
                    }
                    if (!HashIs(xex, XexSha1))
                    {
                        uint title = XexTitle(xex);
                        throw new InstallException(title != 0 && title != TitleId
                            ? L.F("This is another game ({0}): Army of Two: The 40th Day for Xbox 360 is needed (454108D8)", title.ToString("X8"))
                            : L.T("This version of the game is not supported: the port is built from the Xbox 360 disc of Army of Two: The 40th Day (media 44388CF4)"));
                    }
                    DeleteDir(temp);
                    Directory.CreateDirectory(temp);
                    ExtractGame(gameDir, game, temp, false,
                        step(L.T(game.Folder ? "Copying the game files" : "Extracting the game")), cancelled);
                    MoveInto(temp, assets);
                    before += game.Bytes;
                }

                if (update != null)
                {
                    // The package holds default.xexp and AO3MPGame-XeReleaseLTCG.xexp (the multiplayer
                    // executable's patch, kept next to it); a lone default.xexp is copied.
                    string utemp = assets + ".tu.tmp";
                    DeleteDir(utemp);
                    Directory.CreateDirectory(utemp);
                    try
                    {
                        if (update.Path.EndsWith(".xexp", StringComparison.OrdinalIgnoreCase))
                        {
                            File.Copy(update.Path, Path.Combine(utemp, XexpName));
                        }
                        else if (update.BuiltInTitleUpdate)
                        {
                            byte[] package = ReadTu3Package(update.Path);
                            if (package == null) throw new InstallException(WrongUpdate(Path.GetFileName(update.Path)));
                            report("Title Update 3", total > 0 ? before / (double)total : 0);
                            WriteTu3Patch(package, Path.Combine(utemp, XexpName), 371, 2392064, cancelled);
                            WriteTu3Patch(package, Path.Combine(utemp, "AO3MPGame-XeReleaseLTCG.xexp"), 1, 1513472, cancelled);
                        }
                        else
                        {
                            ExtractPackage(gameDir, update.Path, utemp, "", step("Title Update 3"), cancelled);
                        }
                        if (!HashIs(Path.Combine(utemp, XexpName), XexpSha1))
                        {
                            throw new InstallException(WrongUpdate(Path.GetFileName(update.Path)));
                        }
                        Directory.CreateDirectory(assets);
                        foreach (string f in Directory.GetFiles(utemp, "*.xexp"))
                        {
                            string dest = Path.Combine(assets, Path.GetFileName(f));
                            if (File.Exists(dest))
                            {
                                File.SetAttributes(dest, FileAttributes.Normal);
                                File.Delete(dest);
                            }
                            File.Move(f, dest);
                        }
                    }
                    finally
                    {
                        DeleteDir(utemp);
                    }
                    before += update.Bytes;
                }

                foreach (InstallSource d in dlc)
                {
                    string dest = Path.Combine(DlcRoot(), Path.GetFileName(d.Path));
                    string part = dest + ".tmp";
                    CheckSpace(DlcRoot(), d.Bytes);
                    DeleteDir(part);
                    try
                    {
                        ExtractPackage(gameDir, d.Path, part, "", step("DLC: " + (d.Name.Length > 0 ? d.Name : Path.GetFileName(d.Path))), cancelled);
                        DeleteDir(dest);
                        Directory.Move(part, dest);
                    }
                    finally
                    {
                        DeleteDir(part);
                    }
                    before += d.Bytes;
                }

                if (!GameInstalled(gameDir))
                {
                    throw new InstallException(L.T("The game files are not installed: choose a game image"));
                }
                if (!UpdateInstalled(gameDir))
                {
                    throw new InstallException(L.T("Title Update 3 is not installed: choose its package"));
                }
            }
            catch (IOException ex)
            {
                throw new InstallException(ex.Message);
            }
            catch (UnauthorizedAccessException ex)
            {
                throw new InstallException(ex.Message);
            }
            finally
            {
                DeleteDir(temp);
                if (backgroundMode)
                {
                    SetThreadPriority(thread, ThreadModeBackgroundEnd);
                }
            }
        }

        // What the release itself puts in assets\ (not the user's game files).
        static readonly string[] ShippedAssets = { "README.md", "icon.png" };

        static IEnumerable<string> InstalledEntries(string gameDir)
        {
            string assets = AssetsDir(gameDir);
            if (!Directory.Exists(assets))
            {
                return new string[0];
            }
            return Directory.GetFileSystemEntries(assets)
                .Where(e => !ShippedAssets.Contains(Path.GetFileName(e), StringComparer.OrdinalIgnoreCase));
        }

        // Whether assets\ has anything installed (the game or a broken installation).
        public static bool AnythingInstalled(string gameDir)
        {
            try
            {
                return gameDir != null && InstalledEntries(gameDir).Any();
            }
            catch
            {
                return false;
            }
        }

        public static long InstalledBytes(string gameDir)
        {
            long bytes = 0;
            try
            {
                foreach (string e in InstalledEntries(gameDir))
                {
                    if (File.Exists(e))
                    {
                        bytes += new FileInfo(e).Length;
                    }
                    else if ((File.GetAttributes(e) & FileAttributes.ReparsePoint) == 0)
                    {
                        bytes += new DirectoryInfo(e).EnumerateFiles("*", SearchOption.AllDirectories).Sum(f => f.Length);
                    }
                }
            }
            catch
            {
            }
            return bytes;
        }

        // Deletes the installed game: everything in assets\ but the release's own files. A linked folder
        // (a junction to the files elsewhere) is unlinked, not emptied.
        public static void Uninstall(string gameDir)
        {
            foreach (string e in InstalledEntries(gameDir).ToList())
            {
                DeleteEntry(e);
            }
            DeleteDir(AssetsDir(gameDir) + ".tmp");
        }

        static void DeleteEntry(string path)
        {
            FileAttributes a = File.GetAttributes(path);
            if ((a & FileAttributes.Directory) == 0)
            {
                File.SetAttributes(path, FileAttributes.Normal); // files from a disc can be read-only
                File.Delete(path);
                return;
            }
            if ((a & FileAttributes.ReparsePoint) == 0)
            {
                foreach (string e in Directory.GetFileSystemEntries(path))
                {
                    DeleteEntry(e);
                }
            }
            Directory.Delete(path, false);
        }

        // "Army of Two - The 40th Day.lnk" on the desktop, pointing at the launcher.
        public static bool CreateDesktopShortcut()
        {
            try
            {
                string exe = Assembly.GetExecutingAssembly().Location;
                string lnk = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory), "Army of Two - The 40th Day.lnk");
                Type t = Type.GetTypeFromProgID("WScript.Shell");
                object shell = Activator.CreateInstance(t);
                object sc = t.InvokeMember("CreateShortcut", BindingFlags.InvokeMethod, null, shell, new object[] { lnk });
                Type st = sc.GetType();
                st.InvokeMember("TargetPath", BindingFlags.SetProperty, null, sc, new object[] { exe });
                st.InvokeMember("WorkingDirectory", BindingFlags.SetProperty, null, sc, new object[] { Path.GetDirectoryName(exe) });
                st.InvokeMember("IconLocation", BindingFlags.SetProperty, null, sc, new object[] { exe + ",0" });
                st.InvokeMember("Description", BindingFlags.SetProperty, null, sc, new object[] { "Army of Two: The 40th Day" });
                st.InvokeMember("Save", BindingFlags.InvokeMethod, null, sc, null);
                return File.Exists(lnk);
            }
            catch
            {
                return false;
            }
        }
    }

    // Reader of Xbox 360 disc images (XDVDFS), as tools\xiso.py.
    sealed class Xdvdfs : IDisposable
    {
        public sealed class Entry
        {
            public string Path;
            public uint Sector;
            public long Length;
        }

        const int Sector = 2048;
        // Where the game partition starts in the image formats in use (XGD1-3, redump, extracted).
        static readonly long[] Offsets = { 0x00000000, 0x0000FB20, 0x00020600, 0x02080000, 0x0FD90000 };

        readonly FileStream file;
        readonly long baseOffset;

        Xdvdfs(FileStream file, long baseOffset)
        {
            this.file = file;
            this.baseOffset = baseOffset;
        }

        // null when the file is not a disc image.
        public static Xdvdfs TryOpen(string path)
        {
            FileStream f = null;
            try
            {
                if (!File.Exists(path))
                {
                    return null;
                }
                f = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 16);
                var magic = new byte[20];
                foreach (long off in Offsets)
                {
                    long at = off + 32 * Sector;
                    if (at + 28 > f.Length)
                    {
                        continue;
                    }
                    f.Position = at;
                    if (f.Read(magic, 0, 20) == 20 && Encoding.ASCII.GetString(magic) == "MICROSOFT*XBOX*MEDIA")
                    {
                        var r = new Xdvdfs(f, off);
                        f = null;
                        return r;
                    }
                }
                return null;
            }
            catch
            {
                return null;
            }
            finally
            {
                if (f != null)
                {
                    f.Dispose();
                }
            }
        }

        public void Dispose()
        {
            file.Dispose();
        }

        byte[] Read(long at, int length)
        {
            var b = new byte[length];
            file.Position = at;
            int got = 0;
            while (got < length)
            {
                int n = file.Read(b, got, length - got);
                if (n <= 0)
                {
                    throw new InstallException(L.T("the disc image is damaged"));
                }
                got += n;
            }
            return b;
        }

        public List<Entry> Files()
        {
            byte[] root = Read(baseOffset + 32 * Sector + 20, 8);
            var list = new List<Entry>();
            Walk(BitConverter.ToUInt32(root, 0), BitConverter.ToUInt32(root, 4), "", list, 0);
            return list;
        }

        // A directory is a binary tree of entries: left, right (in 4-byte units), sector, size,
        // attributes, name length, name.
        void Walk(uint sector, uint size, string prefix, List<Entry> list, int depth)
        {
            if (size == 0 || size > (64 << 20) || depth > 32)
            {
                return;
            }
            byte[] table = Read(baseOffset + (long)sector * Sector, (int)size);
            var stack = new Stack<int>();
            var seen = new HashSet<int>();
            stack.Push(0);
            while (stack.Count > 0)
            {
                int pos = stack.Pop();
                if (pos + 14 > table.Length || !seen.Add(pos))
                {
                    continue;
                }
                ushort left = BitConverter.ToUInt16(table, pos);
                ushort right = BitConverter.ToUInt16(table, pos + 2);
                if (left == 0xFFFF)
                {
                    continue;
                }
                uint sec = BitConverter.ToUInt32(table, pos + 4);
                uint length = BitConverter.ToUInt32(table, pos + 8);
                byte attr = table[pos + 12];
                int nlen = table[pos + 13];
                if (pos + 14 + nlen > table.Length)
                {
                    continue;
                }
                string name = Encoding.GetEncoding(28591).GetString(table, pos + 14, nlen);
                if (left != 0)
                {
                    stack.Push(left * 4);
                }
                if (right != 0)
                {
                    stack.Push(right * 4);
                }
                if ((attr & 0x10) != 0)
                {
                    Walk(sec, length, prefix + name + "/", list, depth + 1);
                }
                else
                {
                    list.Add(new Entry { Path = prefix + name, Sector = sec, Length = length });
                }
            }
        }

        // The image positioned at the entry's data: read exactly entry.Length bytes from it.
        public Stream Open(Entry e)
        {
            file.Position = baseOffset + (long)e.Sector * Sector;
            return file;
        }
    }
}
