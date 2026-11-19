using System;
using System.Collections.Generic;
using System.IO;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Web.Script.Serialization;

namespace AO40Launcher
{
    // Updates by versions.json (Manifest.cs). The launcher is its own file and is always the version the manifest
    // names: on start it replaces itself with that build, newer or older. The game is a package (.zip of a branch's
    // version) unpacked over the launcher's folder; which one is installed is kept in ao40recomp.version next to it.
    static class Updates
    {
        // This launcher's version: the one versions.json names once it is released.
        public const string Version = "1.0.0";
        // The version compared with versions.json: Version, or --pretend-version=<ver> (debug: test an update).
        public static string Current = Version;
        public const string Repo = "OpenPortroid/The40thDayRecomp";
        public static readonly string ProjectPage = "https://github.com/" + Repo;
        public static readonly string ReleasesPage = "https://github.com/" + Repo + "/releases";

        public const string LauncherExe = "ArmyOfTwo40thDayLauncher.exe";

        // ------------------------------------------------------------------
        // Versions

        // A version as a number ("1.10" > "1.9"), null when it is not one.
        public static System.Version Parse(string v)
        {
            v = (v ?? "").Trim().TrimStart('v', 'V');
            System.Version r;
            return System.Version.TryParse(v.IndexOf('.') < 0 ? v + ".0" : v, out r) ? r : null;
        }

        // Whether version a is newer than b; versions that are not numbers count as newer when they differ.
        public static bool Newer(string a, string b)
        {
            System.Version va = Parse(a), vb = Parse(b);
            if (va != null && vb != null)
            {
                return va > vb;
            }
            return !Same(a, b);
        }

        public static bool Same(string a, string b)
        {
            System.Version va = Parse(a), vb = Parse(b);
            if (va != null && vb != null)
            {
                return va == vb;
            }
            return string.Equals((a ?? "").Trim().TrimStart('v', 'V'), (b ?? "").Trim().TrimStart('v', 'V'), StringComparison.OrdinalIgnoreCase);
        }

        // ------------------------------------------------------------------
        // Release notes: the description of the GitHub release "v<version>".

        // Debug: --notes-file=<file> takes this file as the release notes instead of asking GitHub.
        public static string NotesFile;

        // The notes of the release with this version (markdown), "" when it has none, null when GitHub could not be
        // reached. Blocks: call off the UI thread.
        public static string NotesFor(string version)
        {
            if (NotesFile != null)
            {
                try
                {
                    return File.ReadAllText(NotesFile, Encoding.UTF8);
                }
                catch
                {
                    return null;
                }
            }
            try
            {
                ServicePointManager.SecurityProtocol |= (SecurityProtocolType)3072;
                var req = (HttpWebRequest)WebRequest.Create("https://api.github.com/repos/" + Repo + "/releases/tags/v" + version.TrimStart('v', 'V'));
                req.UserAgent = "ArmyOfTwo40thDayLauncher/" + Current;
                req.Accept = "application/vnd.github+json";
                req.Timeout = 6000;
                req.ReadWriteTimeout = 6000;
                string json;
                using (var resp = (HttpWebResponse)req.GetResponse())
                using (var rd = new StreamReader(resp.GetResponseStream(), Encoding.UTF8))
                {
                    json = rd.ReadToEnd();
                }
                var o = new JavaScriptSerializer().DeserializeObject(json) as IDictionary<string, object>;
                object body;
                return o != null && o.TryGetValue("body", out body) && body is string ? ((string)body).Replace("\r", "") : "";
            }
            catch (WebException ex)
            {
                var resp = ex.Response as HttpWebResponse;
                return resp != null && resp.StatusCode == HttpStatusCode.NotFound ? "" : null; // no such release: no notes
            }
            catch
            {
                return null;
            }
        }

        // ------------------------------------------------------------------
        // Files

        public static string Dir
        {
            get { return Path.GetDirectoryName(System.Windows.Forms.Application.ExecutablePath); }
        }

        static string TempDir
        {
            get { return Path.Combine(Dir, "update.tmp"); }
        }

        static string OldExe
        {
            get { return System.Windows.Forms.Application.ExecutablePath + ".old"; }
        }

        public static bool LeftOver
        {
            get { return File.Exists(OldExe) || Directory.Exists(TempDir); }
        }

        // Leftovers of the previous update: the replaced launcher (removed once it has exited) and update.tmp.
        public static void CleanUp()
        {
            try
            {
                if (File.Exists(OldExe))
                {
                    File.Delete(OldExe);
                }
            }
            catch
            {
            }
            try
            {
                if (Directory.Exists(TempDir))
                {
                    Directory.Delete(TempDir, true);
                }
            }
            catch
            {
            }
        }

        public static bool CanWriteDir()
        {
            try
            {
                string probe = Path.Combine(Dir, ".ao40launcher_probe");
                File.WriteAllText(probe, "");
                File.Delete(probe);
                return true;
            }
            catch
            {
                return false;
            }
        }

        // Downloads url to update.tmp\name and checks its SHA-256 (versions.json must give one); progress(done,
        // total bytes; total -1 when unknown). Returns the file. Blocks.
        static string DownloadChecked(string url, string sha256, string name, Action<long, long> progress, Func<bool> cancel)
        {
            if (string.IsNullOrEmpty(sha256))
            {
                throw new IOException("versions.json gives no sha256 for " + url);
            }
            Directory.CreateDirectory(TempDir);
            string file = Path.Combine(TempDir, name);
            ServicePointManager.SecurityProtocol |= (SecurityProtocolType)3072;
            var req = WebRequest.Create(url);
            var http = req as HttpWebRequest;
            if (http != null)
            {
                http.UserAgent = "ArmyOfTwo40thDayLauncher/" + Current;
                http.ReadWriteTimeout = 30000;
            }
            req.Timeout = 15000;
            using (WebResponse resp = req.GetResponse())
            using (Stream src = resp.GetResponseStream())
            using (var dst = new FileStream(file, FileMode.Create, FileAccess.Write))
            using (var sha = SHA256.Create())
            {
                long total = resp.ContentLength, done = 0;
                var buf = new byte[1 << 16];
                int n;
                progress(0, total);
                while ((n = src.Read(buf, 0, buf.Length)) > 0)
                {
                    if (cancel())
                    {
                        throw new OperationCanceledException();
                    }
                    dst.Write(buf, 0, n);
                    sha.TransformBlock(buf, 0, n, null, 0);
                    done += n;
                    progress(done, total);
                }
                if (total > 0 && done != total)
                {
                    throw new IOException("the download was cut short");
                }
                sha.TransformFinalBlock(buf, 0, 0);
                string got = BitConverter.ToString(sha.Hash).Replace("-", "").ToLowerInvariant();
                if (got != sha256.Trim().ToLowerInvariant())
                {
                    throw new IOException("the downloaded file is damaged (SHA-256 does not match versions.json)");
                }
            }
            return file;
        }

        // ------------------------------------------------------------------
        // The launcher: always the version of versions.json (newer or older than this one).

        // Debug: --after-update=<version>, given to the new launcher by the one it replaced. If it is still not
        // the version versions.json names (the file was changed meanwhile, or the build has the wrong version),
        // it does not replace itself again on this start: no endless loop of restarts.
        public static string AfterUpdate;

        public static bool LauncherMismatch(Manifest.Data m)
        {
            return m != null && m.Launcher != null && m.Launcher.Version.Length > 0 && m.Launcher.Url.Length > 0 &&
                !Same(m.Launcher.Version, Current);
        }

        // Downloads the launcher of versions.json and puts it in place of this one. The running launcher cannot be
        // overwritten but can be renamed: it becomes <exe>.old, removed by the next start.
        public static void UpdateLauncher(Manifest.LauncherBuild b, Action<long, long> progress, Func<bool> cancel)
        {
            string file = DownloadChecked(b.Url, b.Sha256, "launcher.exe", progress, cancel);
            using (var f = File.OpenRead(file))
            {
                if (f.ReadByte() != 'M' || f.ReadByte() != 'Z')
                {
                    throw new IOException("the downloaded launcher is not a program");
                }
            }
            string exe = System.Windows.Forms.Application.ExecutablePath;
            if (File.Exists(OldExe))
            {
                File.Delete(OldExe);
            }
            File.Move(exe, OldExe);
            try
            {
                File.Copy(file, exe, true);
            }
            catch
            {
                // Never leave the folder without its launcher.
                if (File.Exists(exe))
                {
                    File.Delete(exe);
                }
                File.Move(OldExe, exe);
                throw;
            }
        }

        // ------------------------------------------------------------------
        // The game package

        // Which build the game next to the launcher is: "branch = main", "version = 0.2". Written after each
        // installation; release_json.py also puts it into the package (an archive extracted by hand).
        public const string VersionFileName = "ao40recomp.version";

        public sealed class Installed
        {
            public string Branch = "", Version = "";
        }

        static Installed installedCache;
        static bool installedRead;

        // The build of the game next to the launcher, or null when unknown (no file). Read once (it is asked for
        // while drawing); WriteInstalled renews it.
        public static Installed InstalledGame()
        {
            if (!installedRead)
            {
                installedCache = ReadInstalled();
                installedRead = true;
            }
            return installedCache;
        }

        static Installed ReadInstalled()
        {
            try
            {
                string path = Path.Combine(Dir, VersionFileName);
                if (!File.Exists(path))
                {
                    return null;
                }
                var r = new Installed();
                foreach (string raw in File.ReadAllLines(path, Encoding.UTF8))
                {
                    int eq = raw.IndexOf('=');
                    if (eq < 0)
                    {
                        continue;
                    }
                    string k = raw.Substring(0, eq).Trim(), v = raw.Substring(eq + 1).Trim();
                    if (k == "branch") r.Branch = v;
                    else if (k == "version") r.Version = v.TrimStart('v', 'V');
                }
                return r.Version.Length > 0 ? r : null;
            }
            catch
            {
                return null;
            }
        }

        static void WriteInstalled(Manifest.GameBuild b)
        {
            File.WriteAllText(Path.Combine(Dir, VersionFileName), "branch = " + b.Branch + "\r\nversion = " + b.Version + "\r\n",
                new UTF8Encoding(false));
            installedRead = false;
        }

        // The game the launcher found (null: none) is the package next to it, the one these updates manage. A game
        // elsewhere (--game_path, the repository's build) is left alone.
        public static bool ManagesGame(string gameExe)
        {
            if (gameExe == null)
            {
                return true;
            }
            try
            {
                return string.Equals(Path.GetFullPath(Path.GetDirectoryName(gameExe)).TrimEnd('\\'),
                    Path.GetFullPath(Dir).TrimEnd('\\'), StringComparison.OrdinalIgnoreCase);
            }
            catch
            {
                return false;
            }
        }

        // Downloads a build of the game; progress as in DownloadChecked. Returns the archive. Blocks.
        public static string DownloadGame(Manifest.GameBuild b, Action<long, long> progress, Func<bool> cancel)
        {
            return DownloadChecked(b.Url, b.Sha256, "game.zip", progress, cancel);
        }

        // Unpacks the archive and copies it over the folder; progress(0..1). The user's settings\*.toml (key
        // bindings, edited options) are kept, and so is the launcher (versions.json updates it on its own); the rest
        // is replaced. Then the folder's ao40recomp.version names this build.
        public static void InstallGame(Manifest.GameBuild b, string zipFile, Action<double> progress)
        {
            string dir = Dir;
            string stage = Path.Combine(TempDir, "new");
            if (Directory.Exists(stage))
            {
                Directory.Delete(stage, true);
            }
            string stageFull = Path.GetFullPath(stage) + Path.DirectorySeparatorChar;

            var files = new List<string>(); // relative paths
            long total = 0, done = 0;
            using (System.IO.Compression.ZipArchive zip = System.IO.Compression.ZipFile.OpenRead(zipFile))
            {
                // An archive of one folder (ArmyOfTwo40thDay\...): its contents are the package.
                string root = null;
                foreach (var e in zip.Entries)
                {
                    string name = e.FullName.Replace('\\', '/');
                    int slash = name.IndexOf('/');
                    string first = slash < 0 ? "" : name.Substring(0, slash + 1);
                    root = root == null ? first : root == first ? root : "";
                    total += e.Length;
                }
                root = root ?? "";
                total = Math.Max(1, total) * 2; // unpacking, then copying
                foreach (var e in zip.Entries)
                {
                    string rel = e.FullName.Replace('\\', '/').Substring(root.Length);
                    if (rel.Length == 0 || rel.EndsWith("/"))
                    {
                        continue;
                    }
                    string dst = Path.GetFullPath(Path.Combine(stage, rel.Replace('/', Path.DirectorySeparatorChar)));
                    if (!dst.StartsWith(stageFull, StringComparison.OrdinalIgnoreCase))
                    {
                        throw new IOException("bad path in the archive: " + e.FullName);
                    }
                    Directory.CreateDirectory(Path.GetDirectoryName(dst));
                    using (Stream s = e.Open())
                    using (var f = new FileStream(dst, FileMode.Create, FileAccess.Write))
                    {
                        s.CopyTo(f);
                    }
                    files.Add(dst.Substring(stageFull.Length));
                    done += e.Length;
                    progress((double)done / total);
                }
            }
            if (!File.Exists(Path.Combine(stage, Game.ExeName)))
            {
                throw new IOException("the archive is not a build of the game (no " + Game.ExeName + ")");
            }

            string exeName = Path.GetFileName(System.Windows.Forms.Application.ExecutablePath);
            foreach (string rel in files)
            {
                string src = Path.Combine(stage, rel);
                string dst = Path.Combine(dir, rel);
                long len = new FileInfo(src).Length;
                bool userSettings = rel.StartsWith("settings" + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase) &&
                    rel.EndsWith(".toml", StringComparison.OrdinalIgnoreCase);
                bool launcher = string.Equals(rel, LauncherExe, StringComparison.OrdinalIgnoreCase) ||
                    string.Equals(rel, exeName, StringComparison.OrdinalIgnoreCase);
                if (!launcher && !(userSettings && File.Exists(dst)))
                {
                    Directory.CreateDirectory(Path.GetDirectoryName(dst));
                    File.Copy(src, dst, true);
                }
                done += len;
                progress((double)done / total);
            }
            WriteInstalled(b);
            progress(1);
            CleanUp();
        }
    }
}
