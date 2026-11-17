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
