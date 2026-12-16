using System;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Text;
using System.Threading;
using System.Windows.Forms;

namespace AO40Launcher
{
    // The time played. The game does not count it: when the launcher starts the game it also starts a
    // tracker, a copy of this exe in %TEMP% (so an update can still replace the launcher itself), that waits
    // for the game's exit and adds the time to <launcher ini>.playtime once a minute. It runs whether the
    // launcher window stays open or not. The file holds the seconds played.
    static class Playtime
    {
        const string MutexName = "Local\\AO40LauncherPlaytime";
        static string storePath;

        // Next to the launcher's ini. The tracker runs from %TEMP%, where Settings would look next to the copy:
        // it gets the launcher's path as --track-store.
        static string StorePath
        {
            get
            {
                if (storePath == null)
                {
                    storePath = Path.ChangeExtension(new Settings().FilePath, ".playtime");
                }
                return storePath;
            }
        }

        // Seconds played.
        public static long Seconds()
        {
            try
            {
                long secs;
                if (File.Exists(StorePath) &&
                    long.TryParse(File.ReadAllText(StorePath, Encoding.UTF8).Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out secs))
                {
                    return Math.Max(0, secs);
                }
            }
            catch (IOException)
            {
            }
            catch (UnauthorizedAccessException)
            {
            }
            return 0;
        }

        static bool Add(long secs)
        {
            if (secs <= 0)
            {
                return true;
            }
            bool owned = false;
            using (var mutex = new Mutex(false, MutexName))
            {
                try
                {
                    try
                    {
                        owned = mutex.WaitOne(5000);
                    }
                    catch (AbandonedMutexException)
                    {
                        owned = true;
                    }
                    if (!owned)
                    {
                        return false;
                    }
                    // A failed read must never reset a previously saved total.
                    long total = 0;
                    bool exists = File.Exists(StorePath);
                    if (exists && (!long.TryParse(File.ReadAllText(StorePath, Encoding.UTF8).Trim(),
                        NumberStyles.Integer, CultureInfo.InvariantCulture, out total) || total < 0))
                    {
                        return false;
                    }
                    if (total > long.MaxValue - secs) return false;
                    total += secs;
                    string tmp = StorePath + ".tmp";
                    File.WriteAllText(tmp, total.ToString(CultureInfo.InvariantCulture), new UTF8Encoding(false));
                    if (exists)
                    {
                        File.Replace(tmp, StorePath, null);
                    }
                    else
                    {
                        File.Move(tmp, StorePath);
                    }
                    return true;
                }
                catch (IOException)
                {
                }
                catch (UnauthorizedAccessException)
                {
                }
                finally
                {
                    if (owned)
                    {
                        mutex.ReleaseMutex();
                    }
                }
                return false;
            }
        }

        // "42 min", "12.5 h".
        public static string Format(long secs)
        {
            if (secs < 3600)
            {
                return L.F("{0} min", (secs / 60).ToString(CultureInfo.InvariantCulture));
            }
            return L.F("{0} h", (secs / 3600.0).ToString("0.0", CultureInfo.InvariantCulture));
        }

        static string TrackerDir
        {
            get { return Path.Combine(Path.GetTempPath(), "AO40LauncherTracker"); }
        }

        // The game with this process id has just started: counts its time.
        public static void Track(int pid)
        {
            try
            {
                string dir = TrackerDir;
                Directory.CreateDirectory(dir);
                foreach (string old in Directory.GetFiles(dir, "tracker_*.exe"))
                {
                    try
                    {
                        File.Delete(old); // a running tracker's copy refuses
                    }
                    catch
                    {
                    }
                }
                string copy = Path.Combine(dir, "tracker_" + pid.ToString(CultureInfo.InvariantCulture) + ".exe");
                File.Copy(Application.ExecutablePath, copy, true);
                Process.Start(new ProcessStartInfo(copy,
                    "--track=" + pid.ToString(CultureInfo.InvariantCulture) + " \"--track-store=" + StorePath + "\"")
                {
                    UseShellExecute = false,
                    CreateNoWindow = true,
                });
            }
            catch
            {
                // No tracker: this session is not counted.
            }
        }

        // --track=<pid> [--track-store=<file>]: no window; waits for the game and adds its time.
        public static void RunTracker(int pid, string store)
        {
            if (!string.IsNullOrEmpty(store))
            {
                storePath = store;
            }
            Process p;
            try
            {
                p = Process.GetProcessById(pid);
            }
            catch (ArgumentException)
            {
                return;
            }
            var sw = Stopwatch.StartNew();
            long credited = 0;
            while (!p.WaitForExit(60000))
            {
                long now = (long)sw.Elapsed.TotalSeconds;
                if (Add(now - credited)) credited = now;
            }
            Add((long)sw.Elapsed.TotalSeconds - credited);
        }
    }
}
