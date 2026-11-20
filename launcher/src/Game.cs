using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace AO40Launcher
{
    // Everything about the game itself: where it is, the command line built
    // from the launcher settings, starting it.
    static class Game
    {
        public const string ExeName = "ao40recomp.exe";
        // Steam play is not ready yet: the network picker shows it locked and a saved "steam" means OpenPortroid.
        public static readonly bool SteamAvailable = false;
        public const string LobbyServerName = "ao2_lobby_server.exe";
        const string FirewallRule = "Army of Two The 40th Day (recomp)";

        // The launcher's own folder first (the usual place: next to the game),
        // then the remembered path, then a few folders around the launcher.
        public static string Find(Settings s)
        {
            var candidates = new List<string>();
            string own = AppDomain.CurrentDomain.BaseDirectory;
            candidates.Add(Path.Combine(own, ExeName));
            if (s["game_path"].Length > 0)
            {
                candidates.Add(s["game_path"]);
            }
            try
            {
                var dir = new DirectoryInfo(own);
                for (int i = 0; i < 3 && dir != null; i++, dir = dir.Parent)
                {
                    candidates.Add(Path.Combine(dir.FullName, ExeName));
                    candidates.Add(Path.Combine(dir.FullName, "ArmyOfTwo40thDay", ExeName));
                    candidates.Add(Path.Combine(dir.FullName, "Army of Two The 40th Day", ExeName));
                    // The repository's build, for the launcher in launcherin.
                    candidates.Add(Path.Combine(dir.FullName, "port", "out", "build", "win-amd64-release", ExeName));
                }
            }
            catch
            {
            }
            foreach (string c in candidates)
            {
                try
                {
                    if (File.Exists(c))
                    {
                        return Path.GetFullPath(c);
                    }
                }
                catch
                {
                }
            }
            return null;
        }

        public static bool IsRunning()
        {
            try
            {
                return Process.GetProcessesByName(Path.GetFileNameWithoutExtension(ExeName)).Length > 0;
            }
            catch
            {
                return false;
            }
        }

        // The game's settings folder: as the game finds it (utils.h RepoRoot),
        // the first folder up from the exe with the manifest or the assets.
        static string GameSettingsDir(string exe)
        {
            try
            {
                var dir = new DirectoryInfo(Path.GetDirectoryName(exe));
                for (int i = 0; i < 6 && dir != null && dir.Parent != null; i++, dir = dir.Parent)
                {
                    if (File.Exists(Path.Combine(dir.FullName, "ao40recomp_manifest.toml")) ||
                        Directory.Exists(Path.Combine(dir.FullName, "assets")))
                    {
                        break;
                    }
                }
                return dir == null ? null : Path.Combine(dir.FullName, "settings");
            }
            catch
            {
                return null;
            }
        }

        // The settings the launcher passes as flags (which win over the game's
        // files) can also be changed in the game: its options menu writes the
        // mouse's to settings\mapping.toml, the display's (aspect ratio, render
        // scale, frame rate limit and counter) to settings\graphics.toml. When
        // such a file is newer than the launcher's settings, its values are
        // taken, so the next start keeps them.
        public static void ImportGameSettings(Settings s, string exe)
        {
            if (string.IsNullOrEmpty(exe))
            {
                return;
            }
            try
            {
                string dir = GameSettingsDir(exe);
                if (dir == null)
                {
                    return;
                }
                DateTime own = File.Exists(s.FilePath) ? File.GetLastWriteTimeUtc(s.FilePath) : DateTime.MinValue;
                bool changed = ImportFile(s, Path.Combine(dir, "mapping.toml"), own, new Dictionary<string, string>
                {
                    { "ao2_mouse_sensitivity", "mouse_sens" },
                    { "ao2_mouse_zoom_sensitivity", "mouse_zoom" },
                    { "ao2_mouse_invert_y", "invert_y" },
                    { "ao2_mouse_stick_sensitivity", "stick_sens" },
                });
                changed |= ImportFile(s, Path.Combine(dir, "graphics.toml"), own, new Dictionary<string, string>
                {
                    { "ao2_aspect_ratio", "aspect_ratio" },
                    { "ao2_native_gpu_resolution_scale", "render_scale" },
                    { "ao2_fps_target", "fps" },
                    { "ao2_fps_overlay", "fps_overlay" },
                });
                if (changed)
                {
                    s.Save();
                }
            }
            catch
            {
                // Unreadable: the launcher's own values stay.
            }
        }

        // The `keys` (game key -> launcher key) of a game settings file newer than `than`.
        static bool ImportFile(Settings s, string path, DateTime than, Dictionary<string, string> keys)
        {
            if (!File.Exists(path) || File.GetLastWriteTimeUtc(path) <= than)
            {
                return false;
            }
            bool changed = false;
            foreach (string raw in File.ReadAllLines(path, Encoding.UTF8))
            {
                string line = raw.Trim();
                int hash = line.IndexOf('#');
                if (hash >= 0)
                {
                    line = line.Substring(0, hash).Trim();
                }
                int eq = line.IndexOf('=');
                string own;
                if (eq <= 0 || !keys.TryGetValue(line.Substring(0, eq).Trim(), out own))
                {
                    continue;
                }
                string value = line.Substring(eq + 1).Trim();
                string mine;
                double v;
                if (value.Length >= 2 && value[0] == '"' && value[value.Length - 1] == '"')
                {
                    mine = value.Substring(1, value.Length - 2);
                }
                else if (value == "true" || value == "false")
                {
                    mine = value == "true" ? "1" : "0";
                }
                else if (double.TryParse(value, NumberStyles.Float, CultureInfo.InvariantCulture, out v))
                {
                    mine = Num(v);
                }
                else
                {
                    continue;
                }
                if (mine.Length > 0 && s[own] != mine)
                {
                    string previous = s[own];
                    s[own] = mine;
                    changed |= s[own] != previous;
                }
            }
            return changed;
        }

        static string Flag(string name, bool on)
        {
            return on ? "--" + name : "--no-" + name;
        }

        static string Num(double v)
        {
            return v.ToString("0.###", CultureInfo.InvariantCulture);
        }

        public static string Quote(string arg)
        {
            if (arg.Length > 0 && arg.IndexOfAny(new[] { ' ', '\t', '"' }) < 0)
            {
                return arg;
            }
            // CommandLineToArgvW rules: backslashes are literal unless they
            // precede a quote.
            var sb = new StringBuilder("\"");
            int slashes = 0;
            foreach (char c in arg)
            {
                if (c == '\\')
                {
                    slashes++;
                    continue;
                }
                if (c == '"')
                {
                    sb.Append('\\', slashes * 2 + 1);
                }
                else
                {
                    sb.Append('\\', slashes);
                }
                slashes = 0;
                sb.Append(c);
            }
            sb.Append('\\', slashes * 2);
            sb.Append('"');
            return sb.ToString();
        }

        public static List<string> BuildArgs(Settings s, string hostIp)
        {
            var a = new List<string>();

            bool fullscreen = s.Bool("fullscreen");
            a.Add(Flag("fullscreen", fullscreen));
            int monitor = s.Int("monitor");
            a.Add("--monitor=" + monitor);
            if (!fullscreen)
            {
                int w, h;
                if (ParseSize(s["window_size"], out w, out h))
                {
                    // The game sizes its window in logical pixels (scaled by the
                    // monitor's DPI), the launcher offers physical pixels.
                    double dpi = Display.MonitorScale(monitor);
                    a.Add("--window_width=" + (int)Math.Round(w / dpi));
                    a.Add("--window_height=" + (int)Math.Round(h / dpi));
                }
            }
            // The game's language is the launcher's ("auto": Windows' language).
            if (s["game_data_root"].Length > 0)
            {
                // The game's files where the player installed them (not assets\ next to the game).
                a.Add("--game_data_root=" + s["game_data_root"]);
            }
            a.Add("--ao2_game_language=" + (string.IsNullOrEmpty(s["language"]) ? "auto" : s["language"]));
            a.Add("--ao2_aspect_ratio=" + s["aspect_ratio"]);
            a.Add("--ao2_native_gpu_resolution_scale=" + Num(Math.Max(1.0, Math.Min(4.0, s.Double("render_scale")))));
            a.Add("--ao2_fps_unlock");
            a.Add("--ao2_fps_target=" + s.Int("fps"));
            a.Add("--ao2_fps_overlay=" + Math.Max(0, Math.Min(2, s.Int("fps_overlay"))));

            a.Add(Flag("ao2_mouse_aim", s.Bool("mouse_aim")));
            a.Add(Flag("ao2_keyboard_prompts", s.Bool("keyboard_prompts")));
            a.Add("--ao2_mouse_sensitivity=" + Num(s.Double("mouse_sens")));
            a.Add("--ao2_mouse_zoom_sensitivity=" + Num(s.Double("mouse_zoom")));
            a.Add(Flag("ao2_mouse_invert_y", s.Bool("invert_y")));
            a.Add("--ao2_mouse_stick_sensitivity=" + Num(s.Double("stick_sens")));

            a.Add(Flag("ao2_god_mode", s.Bool("god_mode")));
            a.Add(Flag("ao2_achievement_notices", s.Bool("ach_notices")));

            string mode = s["net_mode"];
            a.Add("--ao2_net_mode=" + (mode == "lan" ? "lan" : mode == "steam" ? "steam" : "openportroid"));
            bool openportroid = mode != "lan" && mode != "steam";
            if (openportroid)
            {
                // The OpenPortroid server: no roles, the host is chosen in the game. The key is this player's
                // account there (the name claimed with it).
                if (openportroid)
                {
                    a.Add("--ao2_openportroid_key=" + Nicks.Key(s));
                }
            }
            else if (!string.IsNullOrEmpty(hostIp))
            {
                a.Add("--no-ao2_coop_server");
                a.Add("--ao2_coop_host=" + hostIp);
            }
            else
            {
                a.Add("--ao2_coop_server");
            }
            if (s.Bool("coop_debug"))
            {
                a.Add("--ao2_coop_debug");
            }
            // On the OpenPortroid server always a valid name (the one claimed on Play).
            string tag = openportroid ? Nicks.Name(s) : s["gamertag"].Trim();
            if (tag.Length > 0)
            {
                a.Add("--net_gamertag=" + tag);
            }

            // Campaign assigns the devices when both players join in the game.
            a.Add("--input_player1=keyboard,pads");
            a.Add("--input_player2=none");
            string tag2 = s["gamertag2"].Trim();
            if (tag2.Length > 0)
                a.Add("--user_gamertag_2=" + tag2);
            if (s.Bool("enable_logging"))
                a.Add("--log_to_files=true");

            // Bindings: all of them, so the launcher's page is what the game uses. A flag needs a value:
            // "none" binds nothing.
            Func<string, string> bind = v => v.Trim().Length > 0 ? v.Trim() : "none";
            foreach (var b in Bindings.Keyboard)
            {
                a.Add("--" + b.Flag + "=" + bind(s[b.KbKey]));
            }
            foreach (var b in Bindings.Pad)
            {
                a.Add("--padbind_" + b.Name + "=" + bind(s[b.PadKey]));
            }
            a.Add("--padbind_left_stick=" + s["pad_left_stick"]);
            a.Add("--padbind_right_stick=" + s["pad_right_stick"]);
            a.Add(Flag("pad_invert_left_y", s.Bool("pad_invert_left_y")));
            a.Add(Flag("pad_invert_right_y", s.Bool("pad_invert_right_y")));
            return a;
        }

        public static string CommandLine(Settings s, string hostIp)
        {
            string line = string.Join(" ", BuildArgs(s, hostIp).Select(Quote));
            string extra = s["extra_args"].Trim();
            if (extra.Length > 0)
            {
                line += " " + extra;
            }
            return line;
        }

        public static bool ParseSize(string text, out int w, out int h)
        {
            w = h = 0;
            string[] p = (text ?? "").ToLowerInvariant().Split('x');
            return p.Length == 2 && int.TryParse(p[0], out w) && int.TryParse(p[1], out h) && w > 0 && h > 0;
        }

        [DllImport("user32.dll")]
        static extern bool AllowSetForegroundWindow(int processId);

        [DllImport("user32.dll")]
        static extern IntPtr GetForegroundWindow();

        [DllImport("user32.dll")]
        static extern bool SetForegroundWindow(IntPtr window);

        // Starts the game, counts its time played and hands off the foreground window.
        public static async Task Start(string exe, Settings s, string hostIp, IntPtr launcherWindow)
        {
            var psi = new ProcessStartInfo(exe, CommandLine(s, hostIp))
            {
                WorkingDirectory = Path.GetDirectoryName(exe),
                UseShellExecute = false,
            };
            using (Process p = Process.Start(psi))
            {
                if (p != null)
                {
                    AllowSetForegroundWindow(p.Id);
                    Playtime.Track(p.Id);
                    var wait = Stopwatch.StartNew();
                    while (wait.ElapsedMilliseconds < 15000)
                    {
                        p.Refresh();
                        IntPtr foreground = GetForegroundWindow();
                        // Windows may briefly report no foreground window during activation.
                        if (p.HasExited || (foreground != IntPtr.Zero && foreground != launcherWindow))
                        {
                            break;
                        }

                        IntPtr gameWindow = p.MainWindowHandle;
                        if (gameWindow != IntPtr.Zero)
                        {
                            SetForegroundWindow(gameWindow);
                        }
                        await Task.Delay(50);
                    }
                }
            }
        }

        // IPv4 addresses of this PC the partner could reach (LAN, Radmin VPN...).
        public static List<KeyValuePair<string, string>> LocalAddresses()
        {
            var list = new List<KeyValuePair<string, string>>();
            try
            {
                foreach (var ni in NetworkInterface.GetAllNetworkInterfaces())
                {
                    if (ni.OperationalStatus != OperationalStatus.Up ||
                        ni.NetworkInterfaceType == NetworkInterfaceType.Loopback)
                    {
                        continue;
                    }
                    foreach (var ua in ni.GetIPProperties().UnicastAddresses)
                    {
                        if (ua.Address.AddressFamily != AddressFamily.InterNetwork)
                        {
                            continue;
                        }
                        string ip = ua.Address.ToString();
                        if (ip.StartsWith("127.") || ip.StartsWith("169.254."))
                        {
                            continue;
                        }
                        list.Add(new KeyValuePair<string, string>(ip, ni.Name));
                    }
                }
            }
            catch
            {
            }
            // VPN (Radmin 26.x) first: that's the one to give out over the internet.
            return list.OrderBy(kv => kv.Key.StartsWith("26.") ? 0 : 1).ToList();
        }

        // Local IPv4 unicast addresses (with masks) of Up, non-loopback adapters.
        public static List<KeyValuePair<IPAddress, IPAddress>> LocalSubnets()
        {
            var list = new List<KeyValuePair<IPAddress, IPAddress>>();
            try
            {
                foreach (var ni in NetworkInterface.GetAllNetworkInterfaces())
                {
                    if (ni.OperationalStatus != OperationalStatus.Up ||
                        ni.NetworkInterfaceType == NetworkInterfaceType.Loopback)
                    {
                        continue;
                    }
                    foreach (var ua in ni.GetIPProperties().UnicastAddresses)
                    {
                        if (ua.Address.AddressFamily != AddressFamily.InterNetwork)
                        {
                            continue;
                        }
                        string ip = ua.Address.ToString();
                        if (ip.StartsWith("127.") || ip.StartsWith("169.254."))
                        {
                            continue;
                        }
                        list.Add(new KeyValuePair<IPAddress, IPAddress>(ua.Address, ua.IPv4Mask));
                    }
                }
            }
            catch
            {
            }
            return list;
        }

        // Same rules as the dist's "Allow through firewall" batch file, one UAC prompt.
        public static bool AllowThroughFirewall(string exe)
        {
            string dir = Path.GetDirectoryName(exe);
            string lobby = Path.Combine(dir, LobbyServerName);
            var cmd = new StringBuilder();
            cmd.AppendFormat("netsh advfirewall firewall delete rule name=\"{0}\" >nul 2>&1", FirewallRule);
            cmd.AppendFormat(" & netsh advfirewall firewall add rule name=\"{0}\" dir=in action=allow program=\"{1}\" enable=yes profile=any",
                FirewallRule, exe);
            if (File.Exists(lobby))
            {
                cmd.AppendFormat(" & netsh advfirewall firewall add rule name=\"{0}\" dir=in action=allow program=\"{1}\" enable=yes profile=any",
                    FirewallRule, lobby);
            }
            var psi = new ProcessStartInfo("cmd.exe", "/s /c \"" + cmd + "\"")
            {
                Verb = "runas",
                UseShellExecute = true,
                WindowStyle = ProcessWindowStyle.Hidden,
            };
            try
            {
                using (var p = Process.Start(psi))
                {
                    p.WaitForExit(15000);
                    return p.HasExited && p.ExitCode == 0;
                }
            }
            catch
            {
                // UAC declined.
                return false;
            }
        }

        public static void OpenFolder(string path)
        {
            try
            {
                Process.Start(new ProcessStartInfo("explorer.exe", Quote(path)) { UseShellExecute = true });
            }
            catch
            {
            }
        }
    }

    static class Display
    {
        [DllImport("user32.dll")]
        static extern IntPtr MonitorFromPoint(POINT pt, uint flags);

        [DllImport("shcore.dll")]
        static extern int GetDpiForMonitor(IntPtr monitor, int type, out uint dpiX, out uint dpiY);

        [StructLayout(LayoutKind.Sequential)]
        struct POINT
        {
            public int X, Y;
        }

        // The game's "monitor" setting: 0 = default (primary), N = N-th display.
        public static Screen ScreenFor(int monitor)
        {
            Screen[] all = Screen.AllScreens;
            if (monitor >= 1 && monitor <= all.Length)
            {
                return all[monitor - 1];
            }
            return Screen.PrimaryScreen;
        }

        public static double MonitorScale(int monitor)
        {
            try
            {
                Screen sc = ScreenFor(monitor);
                var pt = new POINT { X = sc.Bounds.Left + sc.Bounds.Width / 2, Y = sc.Bounds.Top + sc.Bounds.Height / 2 };
                IntPtr mon = MonitorFromPoint(pt, 2);
                uint dx, dy;
                if (GetDpiForMonitor(mon, 0, out dx, out dy) == 0 && dx > 0)
                {
                    return dx / 96.0;
                }
            }
            catch
            {
            }
            return 1.0;
        }
    }
}
