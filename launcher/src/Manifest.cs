using System;
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Net;
using System.Runtime.InteropServices;
using System.Text;
using System.Web.Script.Serialization;

namespace AO40Launcher
{
    // versions.json supplies a fallback launcher release and game builds grouped by branch.
    // A release is published as usual and then added to the file (launcher\tools\release_json.py):
    //
    // {
    //   "launcher": { "version": "0.2", "url": "https://.../ArmyOfTwo40thDayLauncher.exe", "sha256": "..." },
    //   "branches": [
    //     { "id": "main", "name": "Main", "requires": "avx2", "description": "...",
    //       "versions": [ { "version": "0.2", "date": "2026-11-20", "url": "https://.../ArmyOfTwo40thDay-v0.2.zip", "sha256": "..." } ] },
    //     { "id": "avx1", "name": "AVX1", "versions": [ ... ] }
    //   ]
    // }
    //
    // Versions of a branch are compared as numbers (1.10 > 1.9) and listed newest first whatever their order in
    // the file. The first branch this CPU can run (requires) that has a version is the one a first start picks.
    static class Manifest
    {
        public static readonly string DefaultUrl = "https://raw.githubusercontent.com/" + Updates.Repo + "/main/versions.json";

        // Debug: --manifest=<file or url> instead of the repository's file.
        public static string Source;

        public sealed class LauncherBuild
        {
            public string Version = "", Url = "", Sha256 = "";
        }

        public sealed class GameBuild
        {
            public string Branch = "", Version = "", Url = "", Sha256 = "", Date = "";
            public string Notes;
        }

        public sealed class Branch
        {
            public string Id = "", Name = "", Desc = "";
            public bool NeedsAvx2;
            public readonly List<GameBuild> Versions = new List<GameBuild>(); // newest first

            public GameBuild Latest
            {
                get { return Versions.Count > 0 ? Versions[0] : null; }
            }

            // This CPU runs the branch's builds.
            public bool Runs
            {
                get { return NeedsAvx2 ? Cpu.HasAvx2() : !string.Equals(Id, "avx1", StringComparison.OrdinalIgnoreCase) || Cpu.HasAvx(); }
            }

            public GameBuild Find(string version)
            {
                return Versions.Find(v => Updates.Same(v.Version, version));
            }
        }

        public sealed class Data
        {
            public LauncherBuild Launcher;
            public readonly List<Branch> Branches = new List<Branch>();

            public Branch Find(string id)
            {
                return Branches.Find(b => string.Equals(b.Id, id, StringComparison.OrdinalIgnoreCase));
            }

            // Keep an installed build's branch when it still has compatible releases.
            public Branch BranchFor(string installedBranch)
            {
                Branch installed = Find(installedBranch);
                return installed != null && installed.Runs && installed.Latest != null ? installed : DefaultBranch();
            }

            // What a first start picks: the first branch this CPU runs that has a version (main on a CPU with
            // AVX2, avx1 without), else the first that runs at all.
            public Branch DefaultBranch()
            {
                Branch main = Find("main"), avx1 = Find("avx1");
                if (main != null && main.Runs && main.Latest != null) return main;
                if (avx1 != null && avx1.Runs && avx1.Latest != null) return avx1;
                return Branches.Find(b => b.Runs && b.Latest != null) ?? Branches.Find(b => b.Runs);
            }
        }

        // The file, or null when it could not be fetched or read. Blocks: call off the UI thread.
        public static Data Fetch()
        {
            Error = null;
            AccessDenied = false;
            return Fetch(true);
        }

        static Data Fetch(bool tryGitHubCli)
        {
            var manifest = FetchManifest();
            if (Source != null)
            {
                return manifest;
            }
            var data = manifest ?? new Data();
            try
            {
                ReleaseCatalog.AddTo(data);
                Error = null;
                AccessDenied = false;
                return data;
            }
            catch (WebException ex)
            {
                using (var response = ex.Response as HttpWebResponse)
                {
                    AccessDenied = response != null && (response.StatusCode == HttpStatusCode.Unauthorized ||
                        response.StatusCode == HttpStatusCode.Forbidden || response.StatusCode == HttpStatusCode.NotFound);
                }
                if (AccessDenied && tryGitHubCli && ReleaseCatalog.TryGitHubCli())
                {
                    return Fetch(false);
                }
                Error = ex.Message;
                return manifest;
            }
            catch (Exception ex)
            {
                Error = ex.Message;
                return manifest;
            }
        }

        static Data FetchManifest()
        {
            try
            {
                string src = Source ?? DefaultUrl;
                string json;
                if (Source == null && ReleaseCatalog.HasToken)
                {
                    var request = ReleaseCatalog.CreateRequest(ReleaseCatalog.ManifestUrl, "application/vnd.github.raw+json", 6000);
                    request.AllowAutoRedirect = false;
                    using (var response = request.GetResponse())
                    using (var reader = new StreamReader(response.GetResponseStream(), Encoding.UTF8))
                    {
                        json = reader.ReadToEnd();
                    }
                }
                else if (src.IndexOf("://", StringComparison.Ordinal) < 0)
                {
                    json = File.ReadAllText(src, Encoding.UTF8);
                }
                else
                {
                    ServicePointManager.SecurityProtocol |= (SecurityProtocolType)3072; // TLS 1.2
                    // The query only keeps a CDN from answering with a copy a few minutes old.
                    string url = src.StartsWith("http", StringComparison.OrdinalIgnoreCase)
                        ? src + (src.IndexOf('?') < 0 ? "?" : "&") + "t=" + DateTime.UtcNow.Ticks : src;
                    var req = WebRequest.Create(url);
                    var http = req as HttpWebRequest;
                    if (http != null)
                    {
                        http.UserAgent = "ArmyOfTwo40thDayLauncher/" + Updates.Current;
                        http.Headers[HttpRequestHeader.CacheControl] = "no-cache";
                        http.ReadWriteTimeout = 6000;
                    }
                    req.Timeout = 6000;
                    using (WebResponse resp = req.GetResponse())
                    using (var rd = new StreamReader(resp.GetResponseStream(), Encoding.UTF8))
                    {
                        json = rd.ReadToEnd();
                    }
                }
                return Parse(json);
            }
            catch (Exception ex)
            {
                Error = ex.Message;
                return null;
            }
        }

        // Why the last Fetch returned null.
        public static string Error;
        public static bool AccessDenied;

        public static Data Parse(string json)
        {
            var root = new JavaScriptSerializer().DeserializeObject(json) as IDictionary<string, object>;
            if (root == null)
            {
                throw new InvalidDataException("versions.json is not an object");
            }
            var d = new Data();
            var l = Obj(root, "launcher");
            if (l != null)
            {
                d.Launcher = new LauncherBuild { Version = Str(l, "version"), Url = Str(l, "url"), Sha256 = Str(l, "sha256") };
            }
            foreach (var b in Arr(root, "branches"))
            {
                var br = new Branch
                {
                    Id = Str(b, "id"),
                    Name = Str(b, "name"),
                    Desc = Str(b, "description"),
                    NeedsAvx2 = string.Equals(Str(b, "requires"), "avx2", StringComparison.OrdinalIgnoreCase),
                };
                if (br.Id.Length == 0)
                {
                    continue;
                }
                if (br.Name.Length == 0)
                {
                    br.Name = br.Id;
                }
                foreach (var v in Arr(b, "versions"))
                {
                    var gb = new GameBuild
                    {
                        Branch = br.Id,
                        Version = Str(v, "version").TrimStart('v', 'V'),
                        Url = Str(v, "url"),
                        Sha256 = Str(v, "sha256").ToLowerInvariant(),
                        Date = Str(v, "date"),
                        Notes = v.ContainsKey("notes") ? Str(v, "notes") : null,
                    };
                    if (gb.Version.Length > 0 && gb.Url.Length > 0)
                    {
                        br.Versions.Add(gb);
                    }
                }
                SortNewestFirst(br.Versions);
                d.Branches.Add(br);
            }
            return d;
        }

        // Newest first by number; a list with a version that is not a number keeps the file's order (newest first).
        internal static void SortNewestFirst(List<GameBuild> list)
        {
            bool numeric = list.TrueForAll(v => Updates.Parse(v.Version) != null);
            if (numeric)
            {
                var keyed = new List<KeyValuePair<int, GameBuild>>();
                for (int i = 0; i < list.Count; i++)
                {
                    keyed.Add(new KeyValuePair<int, GameBuild>(i, list[i]));
                }
                keyed.Sort((a, b) =>
                {
                    int c = Updates.Parse(b.Value.Version).CompareTo(Updates.Parse(a.Value.Version));
                    return c != 0 ? c : a.Key.CompareTo(b.Key); // stable
                });
                list.Clear();
                list.AddRange(keyed.ConvertAll(k => k.Value));
            }
        }

        static IDictionary<string, object> Obj(IDictionary<string, object> o, string key)
        {
            object v;
            return o.TryGetValue(key, out v) ? v as IDictionary<string, object> : null;
        }

        internal static IEnumerable<IDictionary<string, object>> Arr(IDictionary<string, object> o, string key)
        {
            object v;
            var list = o.TryGetValue(key, out v) ? v as IEnumerable : null;
            if (list == null || list is string)
            {
                yield break;
            }
            foreach (object e in list)
            {
                var d = e as IDictionary<string, object>;
                if (d != null)
                {
                    yield return d;
                }
            }
        }

        internal static string Str(IDictionary<string, object> o, string key)
        {
            object v;
            return o.TryGetValue(key, out v) && v != null ? Convert.ToString(v, System.Globalization.CultureInfo.InvariantCulture).Trim() : "";
        }
    }

    // What the CPU can run: the main build is compiled for x86-64-v3 (AVX2, port\CMakeLists.txt AO2_CPU_ARCH).
    static class Cpu
    {
        [DllImport("kernel32.dll")]
        static extern bool IsProcessorFeaturePresent(int feature);

        const int PF_SSE4_2_INSTRUCTIONS_AVAILABLE = 38;
        const int PF_AVX_INSTRUCTIONS_AVAILABLE = 39;
        const int PF_AVX2_INSTRUCTIONS_AVAILABLE = 40;

        // Debug: --pretend-no-avx2.
        public static bool PretendNoAvx2;
        static bool? avx2;
        static bool? avx;

        public static bool HasAvx()
        {
            if (avx == null) avx = IsProcessorFeaturePresent(PF_AVX_INSTRUCTIONS_AVAILABLE);
            return avx.Value;
        }

        // AVX2 usable (CPU and OS). Every such CPU also has the rest of x86-64-v3 (BMI2, MOVBE, FMA...).
        public static bool HasAvx2()
        {
            if (PretendNoAvx2)
            {
                return false;
            }
            if (avx2 == null)
            {
                avx2 = Detect();
            }
            return avx2.Value;
        }

        static bool Detect()
        {
            try
            {
                if (IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE))
                {
                    return true;
                }
                // PF_SSSE3..PF_AVX512F came with Windows 10 2004: an older Windows answers no to all of them. SSE4.2
                // is on every CPU the game runs on, so a yes to it means the AVX2 answer is real.
                if (IsProcessorFeaturePresent(PF_SSE4_2_INSTRUCTIONS_AVAILABLE))
                {
                    return false;
                }
            }
            catch
            {
            }
            // Windows could not confirm usable AVX2.
            return false;
        }
    }
}
