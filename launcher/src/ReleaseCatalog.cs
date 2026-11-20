using System;
using System.Collections;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Net;
using System.Text;
using System.Web.Script.Serialization;

namespace AO40Launcher
{
    static class ReleaseCatalog
    {
        const string Api = "https://api.github.com/repos/" + Updates.Repo;
        const string GameArchive = "ArmyOfTwo40thDay-v";
        public const string ManifestUrl = Api + "/contents/versions.json?ref=main";

        static string cliToken;

        static string Token
        {
            get
            {
                string configured = Environment.GetEnvironmentVariable("AO40_GITHUB_TOKEN");
                return string.IsNullOrWhiteSpace(configured) ? cliToken : configured;
            }
        }
        public static bool HasToken { get { return !string.IsNullOrWhiteSpace(Token); } }

        // Only used after GitHub denies an anonymous request. The active CLI login is kept in memory.
        public static bool TryGitHubCli()
        {
            if (!string.IsNullOrWhiteSpace(Environment.GetEnvironmentVariable("AO40_GITHUB_TOKEN"))) return false;
            cliToken = null;
            try
            {
                string program = FindGitHubCli();
                if (program == null) return false;
                var start = new ProcessStartInfo(program, "auth token --hostname github.com")
                {
                    WorkingDirectory = Path.GetDirectoryName(program),
                    UseShellExecute = false,
                    CreateNoWindow = true,
                    RedirectStandardOutput = true,
                    RedirectStandardError = true,
                };
                start.EnvironmentVariables["GH_PROMPT_DISABLED"] = "1";
                using (var process = Process.Start(start))
                {
                    if (process == null) return false;
                    var output = process.StandardOutput.ReadToEndAsync();
                    var errors = process.StandardError.ReadToEndAsync();
                    if (!process.WaitForExit(5000))
                    {
                        process.Kill();
                        return false;
                    }
                    if (process.ExitCode != 0 || !output.Wait(1000) || !errors.Wait(1000)) return false;
                    cliToken = output.Result.Trim();
                    return HasToken;
                }
            }
            catch (Exception)
            {
                return false;
            }
        }

        static string FindGitHubCli()
        {
            string installed = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "GitHub CLI", "gh.exe");
            if (File.Exists(installed)) return installed;
            foreach (string entry in (Environment.GetEnvironmentVariable("PATH") ?? "").Split(Path.PathSeparator))
            {
                string directory = entry.Trim().Trim('"');
                if (directory.Length < 3 || !char.IsLetter(directory[0]) || directory[1] != ':' ||
                    (directory[2] != '\\' && directory[2] != '/')) continue;
                string candidate = Path.Combine(directory, "gh.exe");
                if (File.Exists(candidate)) return candidate;
            }
            return null;
        }

        public static HttpWebRequest CreateRequest(string url, string accept, int timeout)
        {
            ServicePointManager.SecurityProtocol |= (SecurityProtocolType)3072;
            var request = (HttpWebRequest)WebRequest.Create(url);
            request.UserAgent = "ArmyOfTwo40thDayLauncher/" + Updates.Current;
            request.Accept = accept;
            request.Timeout = timeout;
            request.ReadWriteTimeout = timeout;
            string token = Token;
            if (!string.IsNullOrWhiteSpace(token) && (url.StartsWith(Api + "/releases/", StringComparison.Ordinal) ||
                url.StartsWith(Api + "/releases?", StringComparison.Ordinal) || url == ManifestUrl))
            {
                request.Headers[HttpRequestHeader.Authorization] = "Bearer " + token.Trim();
            }
            return request;
        }

        static object Read(string suffix, out bool more)
        {
            var request = CreateRequest(Api + "/releases" + suffix, "application/vnd.github+json", 6000);
            request.AllowAutoRedirect = false;
            using (var response = (HttpWebResponse)request.GetResponse())
            using (var reader = new StreamReader(response.GetResponseStream(), Encoding.UTF8))
            {
                more = (response.Headers["Link"] ?? "").Contains("rel=\"next\"");
                return new JavaScriptSerializer { MaxJsonLength = int.MaxValue }.DeserializeObject(reader.ReadToEnd());
            }
        }

        public static void AddTo(Manifest.Data data)
        {
            var games = new List<Manifest.GameBuild>();
            bool more;
            for (int page = 1; ; page++)
            {
                var releases = Read("?per_page=100&page=" + page, out more) as object[];
                if (releases == null) throw new InvalidDataException("Invalid GitHub release list");
                foreach (object release in releases)
                {
                    var published = release as IDictionary<string, object>;
                    AddGameAssets(games, published);
                    AddLauncherAsset(data, published);
                }
                if (!more) break;
            }
            foreach (var game in games)
            {
                var branch = data.Find(game.Branch);
                if (branch == null)
                {
                    bool main = game.Branch == "main";
                    branch = new Manifest.Branch { Id = game.Branch, Name = main ? "Main" : "AVX1", NeedsAvx2 = main };
                    if (main) data.Branches.Insert(0, branch);
                    else data.Branches.Add(branch);
                }
                var previous = branch.Find(game.Version);
                if (previous != null) branch.Versions.Remove(previous);
                branch.Versions.Add(game);
            }
            foreach (var branch in data.Branches) Manifest.SortNewestFirst(branch.Versions);

        }

        static void AddLauncherAsset(Manifest.Data data, IDictionary<string, object> release)
        {
            if (!Published(release)) return;
            string tag = Manifest.Str(release, "tag_name");
            const string prefix = "launcher-v";
            if (!tag.StartsWith(prefix, StringComparison.Ordinal)) return;
            string version = tag.Substring(prefix.Length);
            if (Updates.Parse(version) == null) return;
            if (data.Launcher != null && Updates.Newer(data.Launcher.Version, version)) return;
            var asset = FindAsset(release, Updates.LauncherExe);
            if (asset != null)
            {
                data.Launcher = new Manifest.LauncherBuild { Version = version, Url = asset.Url, Sha256 = asset.Sha256 };
            }
        }

        static bool Published(IDictionary<string, object> release)
        {
            return release != null && Manifest.Str(release, "draft") == "False" &&
                Manifest.Str(release, "prerelease") == "False";
        }

        static void AddGameAssets(List<Manifest.GameBuild> builds, IDictionary<string, object> release)
        {
            if (!Published(release)) return;
            string tag = Manifest.Str(release, "tag_name");
            if (!tag.StartsWith("v", StringComparison.Ordinal) || Updates.Parse(tag.Substring(1)) == null) return;
            string version = tag.Substring(1);
            string date = Manifest.Str(release, "published_at").Split('T')[0];
            foreach (string branch in new[] { "main", "avx1" })
            {
                string suffix = branch == "avx1" ? "-avx1.zip" : ".zip";
                var asset = FindAsset(release, GameArchive + version + suffix);
                if (asset != null)
                {
                    builds.Add(new Manifest.GameBuild
                    {
                        Branch = branch, Version = version, Date = date, Url = asset.Url, Sha256 = asset.Sha256,
                        Notes = Manifest.Str(release, "body"),
                    });
                }
            }
        }

        sealed class Asset
        {
            public string Url, Sha256;
        }

        static Asset FindAsset(IDictionary<string, object> release, string name)
        {
            foreach (var asset in Manifest.Arr(release, "assets"))
            {
                if (Manifest.Str(asset, "name") != name || Manifest.Str(asset, "state") != "uploaded") continue;
                string digest = Manifest.Str(asset, "digest");
                if (digest.Length != 71 || !digest.StartsWith("sha256:", StringComparison.Ordinal)) continue;
                string hash = digest.Substring(7);
                if (hash.Trim("0123456789abcdefABCDEF".ToCharArray()).Length != 0) continue;
                string url = Manifest.Str(asset, "url");
                if (!IsAssetUrl(url)) continue;
                return new Asset { Url = url, Sha256 = hash.ToLowerInvariant() };
            }
            return null;
        }

        public static bool IsAssetUrl(string url)
        {
            const string prefix = Api + "/releases/assets/";
            long id;
            return url.StartsWith(prefix, StringComparison.Ordinal) &&
                long.TryParse(url.Substring(prefix.Length), System.Globalization.NumberStyles.None,
                    System.Globalization.CultureInfo.InvariantCulture, out id) && id > 0;
        }

        public static WebResponse Download(string url)
        {
            var request = CreateRequest(url, "application/octet-stream", 15000);
            request.AllowAutoRedirect = false;
            var response = (HttpWebResponse)request.GetResponse();
            if (response.StatusCode == HttpStatusCode.OK) return response;
            using (response)
            {
                Uri location;
                if (!Uri.TryCreate(response.Headers["Location"], UriKind.Absolute, out location) ||
                    location.Scheme != Uri.UriSchemeHttps)
                {
                    throw new IOException("GitHub did not provide an HTTPS asset download");
                }
                // GitHub's signed download URL carries its own authorization.
                var download = (HttpWebRequest)WebRequest.Create(location);
                download.Timeout = 15000;
                download.ReadWriteTimeout = 30000;
                return download.GetResponse();
            }
        }
    }
}
