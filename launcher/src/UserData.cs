using System;
using System.IO;

namespace AO40Launcher
{
    // The game's user data folder: Documents\ao40recomp (saves, the game profile, achievements, downloadable
    // content in 0000000000000000, the cache).
    static class UserData
    {
        const string DlcDir = "0000000000000000";

        public static string Root
        {
            get { return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), "ao40recomp"); }
        }

        // Deletes the saves, the game profile and the achievements (not the downloadable content, not the cache).
        public static void DeleteSaves()
        {
            string root = Root;
            if (!Directory.Exists(root))
            {
                return;
            }
            RemoveLinks(root);
            foreach (string d in Directory.GetDirectories(root))
            {
                string n = Path.GetFileName(d);
                if (n == DlcDir || string.Equals(n, "cache", StringComparison.OrdinalIgnoreCase))
                {
                    continue;
                }
                Directory.Delete(d, true);
            }
        }

        // Junctions anywhere under dir: deleted as links first, so nothing deletes through them.
        static void RemoveLinks(string dir)
        {
            foreach (string d in Directory.GetDirectories(dir))
            {
                if ((File.GetAttributes(d) & FileAttributes.ReparsePoint) != 0)
                {
                    Directory.Delete(d, false);
                }
                else
                {
                    RemoveLinks(d);
                }
            }
        }
    }
}
