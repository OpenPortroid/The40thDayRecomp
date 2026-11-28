using System;
using System.Collections.Generic;
using System.IO;
using System.Net;
using System.Text;
using System.Text.RegularExpressions;
using System.Web.Script.Serialization;

namespace AO40Launcher
{
    static class ReleaseCatalog
    {
        public const string Stable = "stable";
        const string ArchivePrefix = "ArmyOfTwo40thDay-v";
        const string Checksums = "SHA256SUMS.txt";
        static readonly Regex Tag = new Regex(@"\A(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(?:-([a-z0-9][a-z0-9.-]*))?\z");
        static readonly Regex Digest = new Regex(@"\Asha256:([0-9a-fA-F]{64})\z");
        static readonly Regex Link = new Regex(@"\A\s*<([^<>]+)>\s*;\s*rel=""([a-z]+)""\s*\z");
        static readonly Dictionary<string, Page> pages = new Dictionary<string, Page>(StringComparer.Ordinal);
        static string repo = "OpenPortroid/The40thDayRecomp";
        static readonly string token = Environment.GetEnvironmentVariable("AO40_GITHUB_TOKEN");
        static ListingResult lastComplete;
        static DateTime lastCompleteAt, retryAt;

        public static string ProjectPage { get { return "https://github.com/" + repo; } }
        static string Api { get { return "https://api.github.com/repos/" + repo + "/releases"; } }

        public static void Configure(string repository)
        {
            if (string.IsNullOrEmpty(repository)) return;
            if (!Regex.IsMatch(repository, @"\A[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+\z"))
                throw new ArgumentException("The GitHub repository must be owner/repo.");
            repo = repository;
        }

        public static string ChannelOf(string version)
        {
            Match match = Tag.Match(version ?? "");
            if (!match.Success || match.Groups[4].Value == Stable) return null;
            return match.Groups[4].Success ? match.Groups[4].Value : Stable;
        }

        public static int Compare(string a, string b)
        {
            Match left = Tag.Match(a ?? ""), right = Tag.Match(b ?? "");
            if (!left.Success || !right.Success) return 0;
            for (int i = 1; i <= 3; ++i)
            {
                string x = left.Groups[i].Value, y = right.Groups[i].Value;
                int order = x.Length.CompareTo(y.Length);
                if (order == 0) order = string.CompareOrdinal(x, y);
                if (order != 0) return order;
            }
            return 0;
        }

        public sealed class Asset
        {
            public string Url, Sha256, ApiUrl;
        }

        public sealed class Release
        {
            public string Version, Channel, Isa, Date, Notes;
            public Asset Launcher, Game;
        }

        public sealed class Channel
        {
            public string Name;
            public readonly List<Release> Versions = new List<Release>();
            public Release Latest { get { return Versions[0]; } }
            public Release Find(string version) { return Versions.Find(release => release.Version == version); }
        }

        public sealed class ListingResult
        {
            public bool Complete, RateLimited;
            public DateTime? ResetAt;
            public DateTime CheckedAt;
            public string Error, MissingTag;
            public readonly List<Release> Releases = new List<Release>();
            public readonly List<Channel> Channels = new List<Channel>();
            internal readonly HashSet<string> PublishedTags = new HashSet<string>(StringComparer.Ordinal);

            public Channel Find(string channel) { return Channels.Find(item => item.Name == channel); }
        }

        sealed class Page
        {
            public object[] Items;
            public string ETag, Next;
            public DateTime ReadAt;
        }

        public static ListingResult Read(string installedTag = null)
        {
            if (retryAt > DateTime.UtcNow) return Failed("GitHub API rate limit", retryAt);
            try
            {
                var result = new ListingResult();
                var visited = new HashSet<string>(StringComparer.Ordinal);
                string url = Api + "?per_page=100";
                while (url != null)
                {
                    if (!visited.Add(url)) throw new InvalidDataException("Repeated release page");
                    Page page = ReadPage(url);
                    AddReleases(result, page.Items);
                    url = page.Next;
                }
                MakeChannels(result);
                if (ChannelOf(installedTag) != null && !result.PublishedTags.Contains(installedTag) &&
                    ConfirmMissing(installedTag)) result.MissingTag = installedTag;
                result.Complete = true;
                result.CheckedAt = DateTime.UtcNow;
                lastComplete = result;
                lastCompleteAt = result.CheckedAt;
                return result;
            }
            catch (WebException ex)
            {
                using (var response = ex.Response as HttpWebResponse)
                {
                    DateTime? reset = RateLimit(response);
                    if (reset.HasValue) retryAt = reset.Value;
                    return Failed(ex.Message, reset);
                }
            }
            catch (Exception ex) { return Failed(ex.Message, null); }
        }

        internal static ListingResult ReadFixture(string path)
        {
            var result = new ListingResult { Complete = true, CheckedAt = DateTime.UtcNow };
            AddReleases(result, ParsePage(File.ReadAllText(path)));
            MakeChannels(result);
            return result;
        }

        static object[] ParsePage(string body)
        {
            var items = new JavaScriptSerializer { MaxJsonLength = int.MaxValue }.DeserializeObject(body) as object[];
            if (items == null) throw new InvalidDataException("Invalid release list JSON");
            return items;
        }

        static ListingResult Failed(string error, DateTime? reset)
        {
            var result = new ListingResult { Error = error, RateLimited = reset.HasValue, ResetAt = reset };
            if (lastComplete != null && DateTime.UtcNow - lastCompleteAt <= TimeSpan.FromMinutes(10))
            {
                result.Releases.AddRange(lastComplete.Releases);
                result.Channels.AddRange(lastComplete.Channels);
            }
            return result;
        }

        static DateTime? RateLimit(HttpWebResponse response)
        {
            if (response == null || (response.StatusCode != HttpStatusCode.Forbidden && (int)response.StatusCode != 429)) return null;
            int delay;
            if (int.TryParse(response.Headers["Retry-After"], out delay) && delay >= 0) return DateTime.UtcNow.AddSeconds(delay);
            if (response.Headers["X-RateLimit-Remaining"] == "0")
            {
                long epoch;
                if (long.TryParse(response.Headers["X-RateLimit-Reset"], out epoch) && epoch > 0 && epoch < 253402300799L)
                    return new DateTime(1970, 1, 1, 0, 0, 0, DateTimeKind.Utc).AddSeconds(epoch);
            }
            if ((int)response.StatusCode == 429)
                return DateTime.UtcNow.AddMinutes(1);
            try
            {
                using (var stream = response.GetResponseStream())
                {
                    if (stream == null) return null;
                    using (var reader = new StreamReader(stream))
                        if (reader.ReadToEnd().IndexOf("rate limit", StringComparison.OrdinalIgnoreCase) >= 0)
                            return DateTime.UtcNow.AddMinutes(1);
                }
            }
            catch (IOException) { }
            return null;
        }

        static HttpWebRequest Request(string url, string accept, bool githubApi)
        {
            ServicePointManager.SecurityProtocol |= (SecurityProtocolType)3072;
            var request = (HttpWebRequest)WebRequest.Create(url);
            request.UserAgent = "ArmyOfTwo40thDayLauncher/" + Updates.Current;
            request.Accept = accept;
            request.Timeout = 10000;
            request.ReadWriteTimeout = 30000;
            request.AllowAutoRedirect = false;
            if (githubApi)
            {
                request.Headers["X-GitHub-Api-Version"] = "2022-11-28";
                if (!string.IsNullOrWhiteSpace(token)) request.Headers[HttpRequestHeader.Authorization] = "Bearer " + token.Trim();
            }
            return request;
        }

        static Page ReadPage(string url)
        {
            Page cached;
            pages.TryGetValue(url, out cached);
            var request = Request(url, "application/vnd.github+json", true);
            if (cached != null && DateTime.UtcNow - cached.ReadAt <= TimeSpan.FromMinutes(10) && !string.IsNullOrEmpty(cached.ETag))
                request.Headers[HttpRequestHeader.IfNoneMatch] = cached.ETag;
            try
            {
                using (var response = (HttpWebResponse)request.GetResponse())
                {
                    if (response.StatusCode == HttpStatusCode.NotModified && cached != null) return Revalidate(cached, response);
                    if (response.StatusCode != HttpStatusCode.OK) throw new InvalidDataException("Unexpected release list response");
                    using (var reader = new StreamReader(response.GetResponseStream(), Encoding.UTF8))
                    {
                        var page = new Page
                        {
                            ETag = response.Headers["ETag"], Next = ReadNext(response.Headers["Link"]), ReadAt = DateTime.UtcNow,
                            Items = ParsePage(reader.ReadToEnd()),
                        };
                        pages[url] = page;
                        return page;
                    }
                }
            }
            catch (WebException ex)
            {
                var response = ex.Response as HttpWebResponse;
                if (response == null || response.StatusCode != HttpStatusCode.NotModified || cached == null) throw;
                using (response) return Revalidate(cached, response);
            }
        }

        static Page Revalidate(Page page, HttpWebResponse response)
        {
            string link = response.Headers["Link"];
            if (link != null) page.Next = ReadNext(link);
            page.ReadAt = DateTime.UtcNow;
            return page;
        }

        internal static string ReadNext(string header)
        {
            string next = null;
            if (string.IsNullOrEmpty(header)) return null;
            foreach (string part in header.Split(','))
            {
                Match match = Link.Match(part);
                Uri uri;
                if (!match.Success || !Uri.TryCreate(match.Groups[1].Value, UriKind.Absolute, out uri) ||
                    uri.Scheme != Uri.UriSchemeHttps || uri.Host != "api.github.com" || !uri.IsDefaultPort ||
                    uri.UserInfo.Length != 0 || uri.Fragment.Length != 0 ||
                    !(uri.AbsolutePath.Equals(new Uri(Api).AbsolutePath, StringComparison.OrdinalIgnoreCase) ||
                      Regex.IsMatch(uri.AbsolutePath, @"\A/repositories/[0-9]+/releases\z")))
                    throw new InvalidDataException("Invalid GitHub pagination link");
                if (match.Groups[2].Value != "next") continue;
                if (next != null) throw new InvalidDataException("Ambiguous GitHub pagination link");
                next = uri.AbsoluteUri;
            }
            return next;
        }

        static bool ConfirmMissing(string tag)
        {
            try
            {
                using (Request(Api + "/tags/" + Uri.EscapeDataString(tag), "application/vnd.github+json", true).GetResponse())
                    return false;
            }
            catch (WebException ex)
            {
                var response = ex.Response as HttpWebResponse;
                if (response == null || response.StatusCode != HttpStatusCode.NotFound) throw;
                response.Dispose();
                return true;
            }
        }

        static object Field(IDictionary<string, object> item, string key)
        {
            object value;
            return item != null && item.TryGetValue(key, out value) ? value : null;
        }

        static string Str(IDictionary<string, object> item, string key) { return Field(item, key) as string ?? ""; }

        internal static void AddReleases(ListingResult result, object[] items)
        {
            foreach (object item in items)
            {
                var data = item as IDictionary<string, object>;
                string tag = Field(data, "tag_name") as string;
                var draft = Field(data, "draft") as bool?;
                if (tag == null || !draft.HasValue) throw new InvalidDataException("Missing GitHub release fields");
                if (draft.Value) continue;
                if (!result.PublishedTags.Add(tag)) throw new InvalidDataException("Release list changed during pagination");
                string channel = ChannelOf(tag);
                var assets = Field(data, "assets") as object[];
                if (channel == null || assets == null) continue;
                string avx2 = ArchivePrefix + tag + ".zip", avx1 = ArchivePrefix + tag + "-avx1.zip";
                var found = new Dictionary<string, Asset>(StringComparer.Ordinal);
                bool valid = true;
                foreach (object entry in assets)
                {
                    var asset = entry as IDictionary<string, object>;
                    string name = Str(asset, "name"), url = Str(asset, "browser_download_url");
                    string expected = ProjectPage + "/releases/download/" + tag + "/" + name;
                    Match digest = Digest.Match(Str(asset, "digest"));
                    if ((name != avx2 && name != avx1 && name != Updates.LauncherExe && name != Checksums) ||
                        found.ContainsKey(name) || Str(asset, "state") != "uploaded" || !digest.Success ||
                        !string.Equals(Uri.UnescapeDataString(url), expected, StringComparison.OrdinalIgnoreCase))
                    {
                        valid = false;
                        break;
                    }
                    found.Add(name, new Asset { Url = url, Sha256 = digest.Groups[1].Value.ToLowerInvariant(), ApiUrl = Str(asset, "url") });
                }
                Asset launcher, game;
                if (!valid || !found.TryGetValue(Updates.LauncherExe, out launcher) || !found.ContainsKey(Checksums)) continue;
                string isa = "avx2";
                if (!Cpu.HasAvx2() || !found.TryGetValue(avx2, out game))
                {
                    isa = "avx1";
                    if (!Cpu.HasAvx() || !found.TryGetValue(avx1, out game)) continue;
                }
                result.Releases.Add(new Release { Version = tag, Channel = channel, Isa = isa, Launcher = launcher, Game = game,
                    Date = Str(data, "published_at").Split('T')[0], Notes = Str(data, "body").Replace("\r", "") });
            }
        }

        internal static void MakeChannels(ListingResult result)
        {
            foreach (Release release in result.Releases)
            {
                var channel = result.Find(release.Channel);
                if (channel == null)
                {
                    channel = new Channel { Name = release.Channel };
                    result.Channels.Add(channel);
                }
                channel.Versions.Add(release);
            }
            result.Channels.Sort((a, b) => a.Name == Stable ? (b.Name == Stable ? 0 : -1) : b.Name == Stable ? 1 : string.CompareOrdinal(a.Name, b.Name));
            foreach (Channel channel in result.Channels) channel.Versions.Sort((a, b) => Compare(b.Version, a.Version));
        }

        public static WebResponse Download(Asset asset)
        {
            try { return FollowDownload(Request(asset.Url, "application/octet-stream", false)); }
            catch (WebException ex)
            {
                var response = ex.Response as HttpWebResponse;
                if (response == null || response.StatusCode != HttpStatusCode.NotFound || string.IsNullOrWhiteSpace(token) ||
                    !Regex.IsMatch(asset.ApiUrl, @"\A" + Regex.Escape(Api) + @"/assets/[0-9]+\z", RegexOptions.IgnoreCase)) throw;
                response.Dispose();
                return FollowDownload(Request(asset.ApiUrl, "application/octet-stream", true));
            }
        }

        static WebResponse FollowDownload(HttpWebRequest request)
        {
            var response = (HttpWebResponse)request.GetResponse();
            if (response.StatusCode == HttpStatusCode.OK) return response;
            using (response)
            {
                Uri location;
                if (!Uri.TryCreate(response.Headers["Location"], UriKind.Absolute, out location) || location.Scheme != Uri.UriSchemeHttps)
                    throw new IOException("GitHub did not provide an HTTPS asset download");
                var download = Request(location.AbsoluteUri, "application/octet-stream", false);
                download.AllowAutoRedirect = true;
                return download.GetResponse();
            }
        }
    }
}
