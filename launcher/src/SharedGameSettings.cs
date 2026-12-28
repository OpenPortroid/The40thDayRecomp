using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;

namespace AO40Launcher
{
    static class SharedGameSettings
    {
        const string WriteMutex = @"Local\AO40GameSettings";
        static readonly Regex Assignment = new Regex(@"^(?<prefix>\s*(?<key>[a-zA-Z0-9_]+)\s*=\s*)(?<value>[^#]*?)(?<suffix>\s*(?:#.*)?)$");
        static readonly (string File, string Key, string Cvar, char Type, bool Legacy)[] Entries =
        {
            ("graphics.toml", "aspect_ratio", "ao2_aspect_ratio", 's', true),
            ("graphics.toml", "render_scale", "ao2_native_gpu_resolution_scale", 'n', true),
            ("graphics.toml", "fps", "ao2_fps_target", 'n', true),
            ("graphics.toml", "fps_unlock", "ao2_fps_unlock", 'b', true),
            ("graphics.toml", "fps_overlay", "ao2_fps_overlay", 'n', true),
            ("graphics.toml", "vsync", "ao2_vsync", 'b', true),
            ("mapping.toml", "mouse_aim", "ao2_mouse_aim", 'b', true),
            ("mapping.toml", "keyboard_prompts", "ao2_keyboard_prompts", 'b', true),
            ("mapping.toml", "mouse_sens", "ao2_mouse_sensitivity", 'n', true),
            ("mapping.toml", "mouse_zoom", "ao2_mouse_zoom_sensitivity", 'n', true),
            ("mapping.toml", "stick_sens", "ao2_mouse_stick_sensitivity", 'n', true),
            ("mapping.toml", "invert_y", "ao2_mouse_invert_y", 'b', true),
            ("graphics.toml", "anisotropy", "ao2_anisotropy", 'n', false),
            ("graphics.toml", "sharpen", "ao2_sharpen", 'n', false),
            ("graphics.toml", "brightness", "ao2_brightness", 'n', false),
            ("graphics.toml", "contrast", "ao2_contrast", 'n', false),
            ("graphics.toml", "saturation", "ao2_saturation", 'n', false),
            ("graphics.toml", "antialiasing", "ao2_antialiasing", 'n', false),
            ("graphics.toml", "ambient_occlusion", "ao2_ambient_occlusion", 'n', false),
            ("graphics.toml", "depth_of_field", "ao2_depth_of_field", 'b', false),
            ("graphics.toml", "motion_blur", "ao2_motion_blur", 'n', false),
            ("graphics.toml", "fov", "ao2_fov", 'n', false),
            ("audio.toml", "volume", "ao2_volume", 'n', false),
            ("audio.toml", "mute", "ao2_audio_mute", 'b', false),
            ("audio.toml", "background_mute", "ao2_audio_background_mute", 'b', false),
            ("audio.toml", "speech", "ao2_volume_speech", 'n', false),
            ("audio.toml", "sound_effects", "ao2_volume_effects", 'n', false),
            ("audio.toml", "music", "ao2_volume_music", 'n', false),
            ("audio.toml", "subtitles", "ao2_subtitles", 'b', false),
            ("audio.toml", "subtitles_language", "ao2_subtitles_language", 's', false),
            ("audio.toml", "subtitles_scale", "ao2_subtitles_scale", 'n', false),
            ("audio.toml", "ach_notices", "ao2_achievement_notices", 'b', true),
            ("audio.toml", "achievement_sound", "ao2_achievement_sound", 'n', false),
            ("mapping.toml", "toggle_aim", "ao2_aim_toggle", 'b', false),
            ("mapping.toml", "dash_smooth", "ao2_mouse_dash_smooth", 'b', false),
            ("mapping.toml", "camera_shake", "ao2_camera_shake", 'n', false),
            ("mapping.toml", "story_dlc", "ao2_story_dlc", 'b', false),
            ("mapping.toml", "auto_skip_cutscenes", "ao2_auto_skip_cutscenes", 'b', false),
        };

        internal static ISet<string> Load(Settings settings, string exe, string editing = null)
        {
            var loaded = new HashSet<string>();
            string dir = Game.GameSettingsDir(exe);
            if (dir == null) return loaded;
            foreach (var file in Entries.GroupBy(e => e.File))
            {
                try
                {
                    string path = Path.Combine(dir, file.Key);
                    if (!File.Exists(path)) continue;
                    foreach (string line in File.ReadLines(path, Encoding.UTF8))
                    {
                        Match assignment = Assignment.Match(line);
                        if (!assignment.Success) continue;
                        var entry = file.FirstOrDefault(e => e.Cvar == assignment.Groups["key"].Value);
                        if (entry.Key == null || entry.Key == editing) continue;
                        string value = Parse(assignment.Groups["value"].Value, entry.Type);
                        if (value == null) continue;
                        settings[entry.Key] = value;
                        loaded.Add(entry.Key);
                    }
                }
                catch (IOException) { }
                catch (UnauthorizedAccessException) { }
            }
            return loaded;
        }

        static string Parse(string value, char type)
        {
            if (type == 'b')
                return value == "true" ? "1" : value == "false" ? "0" : null;
            if (type == 's')
                return value.Length > 2 && value[0] == '"' && value[value.Length - 1] == '"'
                    ? value.Substring(1, value.Length - 2) : null;
            double number;
            return double.TryParse(value, NumberStyles.Float, CultureInfo.InvariantCulture, out number) &&
                !double.IsNaN(number) && !double.IsInfinity(number)
                ? number.ToString("0.######", CultureInfo.InvariantCulture) : null;
        }

        // Startup flags let players configure a build before it has a settings folder.
        internal static IEnumerable<string> ChangedFallbacks(Settings settings, ISet<string> shared)
        {
            foreach (var entry in Entries)
            {
                if (entry.Legacy || (shared != null && shared.Contains(entry.Key))) continue;
                string value = settings[entry.Key];
                if (value == Settings.Defaults[entry.Key]) continue;
                if (entry.Type == 'b')
                    yield return (settings.Bool(entry.Key) ? "--" : "--no-") + entry.Cvar;
                else
                    yield return "--" + entry.Cvar + "=" + value;
            }
        }

        internal static bool Save(Settings settings, string exe, string key)
        {
            var entry = Entries.FirstOrDefault(e => e.Key == key);
            if (entry.Key == null || string.IsNullOrEmpty(exe)) return true;
            string dir = Game.GameSettingsDir(exe);
            if (dir == null) return false;
            string path = Path.Combine(dir, entry.File);
            string pending = path + ".launcher.tmp";
            string value = settings[key];
            if (entry.Type == 'b') value = settings.Bool(key) ? "true" : "false";
            if (entry.Type == 's') value = "\"" + value + "\"";
            try
            {
                using (var mutex = new Mutex(false, WriteMutex))
                {
                    try
                    {
                        if (!mutex.WaitOne(500)) return false;
                    }
                    catch (AbandonedMutexException) { }
                    try
                    {
                        Directory.CreateDirectory(dir);
                        bool exists = File.Exists(path);
                        var lines = (exists ? File.ReadAllLines(path, Encoding.UTF8) : new string[0]).ToList();
                        bool found = false;
                        for (int i = 0; i < lines.Count; i++)
                        {
                            Match assignment = Assignment.Match(lines[i]);
                            if (!assignment.Success || assignment.Groups["key"].Value != entry.Cvar) continue;
                            lines[i] = assignment.Groups["prefix"].Value + value + assignment.Groups["suffix"].Value;
                            found = true;
                        }
                        if (!found) lines.Add(entry.Cvar + " = " + value);
                        File.WriteAllText(pending, string.Join("\n", lines) + "\n", new UTF8Encoding(false));
                        if (exists) File.Replace(pending, path, null);
                        else File.Move(pending, path);
                    }
                    finally
                    {
                        try { File.Delete(pending); }
                        finally { mutex.ReleaseMutex(); }
                    }
                }
                return true;
            }
            catch (IOException) { return false; }
            catch (UnauthorizedAccessException) { return false; }
        }
    }
}
