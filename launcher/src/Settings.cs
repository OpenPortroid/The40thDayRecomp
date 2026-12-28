using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text;

namespace AO40Launcher
{
    // Portable launcher preferences and fallbacks for missing shared game settings.
    sealed class Settings
    {
        public static readonly string[] AspectRatios = { "auto", "16:10", "16:9", "21:9" };
        static readonly string[] RemovedAspectRatios = { "5:4", "4:3", "3:2", "2:1", "32:9" };

        public static readonly Dictionary<string, string> Defaults = new Dictionary<string, string>
        {
            { "fullscreen", "1" },
            { "window_size", "1920x1080" },
            { "monitor", "0" },
            { "aspect_ratio", "auto" },
            { "render_scale", "2" },
            { "fps", "120" },
            { "fps_unlock", "1" },
            { "vsync", "0" },
            { "anisotropy", "0" },
            { "sharpen", "0" },
            { "brightness", "1" },
            { "contrast", "1" },
            { "saturation", "1" },
            { "antialiasing", "1" },
            { "ambient_occlusion", "0" },
            { "depth_of_field", "1" },
            { "motion_blur", "1" },
            { "fov", "70" },
            { "volume", "1" },
            { "mute", "0" },
            { "background_mute", "0" },
            { "speech", "1" },
            { "sound_effects", "1" },
            { "music", "1" },
            { "subtitles", "1" },
            { "subtitles_language", "auto" },
            { "subtitles_scale", "1" },
            { "achievement_sound", "0.4" },
            { "toggle_aim", "0" },
            { "dash_smooth", "1" },
            { "camera_shake", "0.5" },
            { "story_dlc", "0" },
            { "auto_skip_cutscenes", "0" },
            { "fps_overlay", "0" },
            { "language", "auto" },
            // The selected game version (empty for latest) and whether the startup update prompt is muted.
            { "game_pick", "" },
            { "game_update_muted", "" },
            { "mouse_aim", "1" },
            { "keyboard_prompts", "1" },
            { "mouse_sens", "2" },
            { "mouse_zoom", "1" },
            { "invert_y", "0" },
            { "stick_sens", "1" },
            { "god_mode", "0" },
            { "ach_notices", "1" },
            { "net_mode", "openportroid" },
            { "op_key", "" },
            { "host_ip", "" },
            { "gamertag", "" },
            { "gamertag2", "" },
            { "pad_left_stick", "LS" },
            { "pad_right_stick", "RS" },
            { "pad_invert_left_y", "0" },
            { "pad_invert_right_y", "0" },
            { "enable_logging", "0" },
            { "coop_debug", "0" },
            { "extra_args", "" },
            { "close_on_launch", "1" },
            { "desktop_shortcut", "1" },
            { "game_path", "" },
            { "tab", "0" },
            { "launcher_width", "0" },
            { "game_data_root", "" },
            { "binds_version", BindsVersion },
        };

        // The keyboard layout the kb_* defaults are of. A file of an older one gets the new defaults
        // (2: E / Space / Shift split A, Q is Y; 3: 1-3 are the weapons).
        const string BindsVersion = "3";

        // Key and gamepad bindings: kb_<name> / pad_<name> (Bindings.cs).
        static Settings()
        {
            foreach (var b in Bindings.Keyboard)
            {
                Defaults[b.KbKey] = b.Default;
            }
            foreach (var b in Bindings.Pad)
            {
                Defaults[b.PadKey] = b.Default;
            }
        }

        readonly Dictionary<string, string> values = new Dictionary<string, string>(Defaults);
        public string FilePath { get; private set; }

        public Settings()
        {
            string dir = AppDomain.CurrentDomain.BaseDirectory;
            FilePath = Path.Combine(dir, "ArmyOfTwo40thDayLauncher.ini");
            if (!File.Exists(FilePath) && !CanWrite(dir))
            {
                string appdata = Path.Combine(
                    Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "ArmyOfTwo40thDayLauncher");
                FilePath = Path.Combine(appdata, "ArmyOfTwo40thDayLauncher.ini");
            }
            Load();
        }

        static bool CanWrite(string dir)
        {
            try
            {
                string probe = Path.Combine(dir, ".ao40launcher_probe");
                File.WriteAllText(probe, "");
                File.Delete(probe);
                return true;
            }
            catch
            {
                return false;
            }
        }

        void Load()
        {
            try
            {
                if (!File.Exists(FilePath))
                {
                    return;
                }
                string version = "";
                foreach (string raw in File.ReadAllLines(FilePath, Encoding.UTF8))
                {
                    string line = raw.Trim();
                    if (line.Length == 0 || line[0] == '#' || line[0] == ';')
                    {
                        continue;
                    }
                    int eq = line.IndexOf('=');
                    if (eq <= 0)
                    {
                        continue;
                    }
                    string key = line.Substring(0, eq).Trim();
                    if (Defaults.ContainsKey(key))
                    {
                        this[key] = line.Substring(eq + 1).Trim();
                    }
                    if (key == "net_mode" && (values[key] == "lan" || (values[key] == "steam" && !Game.SteamAvailable)))
                    {
                        // LAN is no longer offered: the default instead (Steam also finds a host on the local network).
                        values[key] = "openportroid";
                    }
                    if (key == "binds_version")
                    {
                        version = values[key];
                    }
                }
                if (version != BindsVersion)
                {
                    foreach (var b in Bindings.Keyboard)
                    {
                        values[b.KbKey] = b.Default;
                    }
                    values["binds_version"] = BindsVersion;
                }
            }
            catch
            {
                // A broken file just means defaults.
            }
        }

        public void Save()
        {
            try
            {
                Directory.CreateDirectory(Path.GetDirectoryName(FilePath));
                var sb = new StringBuilder();
                sb.AppendLine("# Army of Two: The 40th Day launcher settings (the launcher rewrites this file)");
                foreach (var kv in values)
                {
                    sb.Append(kv.Key).Append(" = ").AppendLine(kv.Value);
                }
                File.WriteAllText(FilePath, sb.ToString(), new UTF8Encoding(false));
            }
            catch
            {
                // Read-only media etc.: settings just aren't remembered.
            }
        }

        public string this[string key]
        {
            get
            {
                string v;
                return values.TryGetValue(key, out v) ? v : "";
            }
            set
            {
                values[key] = key == "aspect_ratio" && Array.IndexOf(RemovedAspectRatios, value) >= 0
                    ? Defaults[key] : value ?? "";
            }
        }

        public bool Bool(string key)
        {
            return this[key] == "1";
        }

        public int Int(string key)
        {
            int v;
            if (int.TryParse(this[key], NumberStyles.Integer, CultureInfo.InvariantCulture, out v))
            {
                return v;
            }
            int.TryParse(Defaults[key], NumberStyles.Integer, CultureInfo.InvariantCulture, out v);
            return v;
        }

        public double Double(string key)
        {
            double v;
            if (double.TryParse(this[key], NumberStyles.Float, CultureInfo.InvariantCulture, out v))
            {
                return v;
            }
            double.TryParse(Defaults[key], NumberStyles.Float, CultureInfo.InvariantCulture, out v);
            return v;
        }

        // Everything but the game's path and the OpenPortroid key (the player's name).
        public void Reset()
        {
            string game = this["game_path"], seen = this["seen_version"], key = this["op_key"], data = this["game_data_root"];
            values.Clear();
            foreach (var kv in Defaults)
            {
                values[kv.Key] = kv.Value;
            }
            values["game_path"] = game;
            values["seen_version"] = seen;
            values["op_key"] = key;
            values["game_data_root"] = data; // where the game is installed, not a preference
        }
    }
}
