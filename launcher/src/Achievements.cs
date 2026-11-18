using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Globalization;
using System.IO;
using System.Linq;

namespace AO40Launcher
{
    // The player's achievements. Their names, descriptions and icons are the game's (its title data and the
    // installed content packages'), not the launcher's: the game writes them, in every language, to
    // Documents\ao40recomp\cache\achievements (catalog.tsv, icons\<image>.png) when it starts
    // (port\src\achievements.cpp). What is unlocked is in achievements\454108D8.toml, [unlocked.<id>] with
    // the time as a FILETIME.
    static class Achievements
    {
        public sealed class Entry
        {
            public int Id, Section, Gamerscore, Image;
            public bool Secret;
            public string Label, Description, Locked; // in the launcher's language
            public DateTime? Unlocked;                // local time; null: locked
            public Bitmap Icon;
        }

        // The catalog's section column: the game's groups (achievements.cpp, kSections), the last one the
        // Chapters of Deceit package's.
        public static readonly string[] Sections =
        {
            "STORY", "COMBAT", "CO-OP", "CHOICES", "COLLECTION", "VERSUS", "CHAPTERS OF DECEIT"
        };

        // The last section: the Chapters of Deceit package's.
        public static string DlcSection
        {
            get { return Sections[Sections.Length - 1]; }
        }

        public static bool IsDlc(Entry e)
        {
            return e.Section == Sections.Length - 1;
        }

        static string Dir
        {
            get { return Path.Combine(UserData.Root, "cache", "achievements"); }
        }

        static string UnlocksPath
        {
            get { return Path.Combine(UserData.Root, "achievements", "454108D8.toml"); }
        }

        static readonly Dictionary<int, Bitmap> icons = new Dictionary<int, Bitmap>();

        static Bitmap IconOf(int image)
        {
            Bitmap b;
            if (icons.TryGetValue(image, out b))
            {
                return b;
            }
            try
            {
                string path = Path.Combine(Dir, "icons", image.ToString(CultureInfo.InvariantCulture) + ".png");
                if (File.Exists(path))
                {
                    using (var ms = new MemoryStream(File.ReadAllBytes(path)))
                    using (Image img = Image.FromStream(ms))
                    {
                        b = new Bitmap(img);
                    }
                }
            }
            catch
            {
                b = null;
            }
            icons[image] = b;
            return b;
        }

        // Locks every achievement again: the unlocks file goes (a copy is kept next to it). False when it
        // could not be moved.
        public static bool Reset()
        {
            try
            {
                string path = UnlocksPath;
                if (File.Exists(path))
                {
                    string backup = path + ".reset_" + DateTime.Now.ToString("yyyyMMdd_HHmmss", CultureInfo.InvariantCulture);
                    File.Move(path, backup);
                }
                return true;
            }
            catch (IOException)
            {
                return false;
            }
            catch (UnauthorizedAccessException)
            {
                return false;
            }
        }

        // The unlocked ids, with when.
        static Dictionary<int, DateTime> Unlocks()
        {
            var map = new Dictionary<int, DateTime>();
            string path = UnlocksPath;
            if (!File.Exists(path))
            {
                return map;
            }
            int id = -1;
            foreach (string raw in File.ReadAllLines(path))
            {
                string line = raw.Trim();
                if (line.StartsWith("[unlocked.") && line.EndsWith("]"))
                {
                    if (!int.TryParse(line.Substring(10, line.Length - 11), NumberStyles.Integer, CultureInfo.InvariantCulture, out id))
                    {
                        id = -1;
                    }
                    else
                    {
                        map[id] = DateTime.MinValue;
                    }
                }
                else if (id >= 0 && line.StartsWith("filetime"))
                {
                    long ft;
                    int eq = line.IndexOf('=');
                    if (eq > 0 && long.TryParse(line.Substring(eq + 1).Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out ft) && ft > 0)
                    {
                        try
                        {
                            map[id] = DateTime.FromFileTimeUtc(ft).ToLocalTime();
                        }
                        catch (ArgumentOutOfRangeException)
                        {
                        }
                    }
                }
            }
            return map;
        }

        // The achievements in the launcher's language with the unlocks, section by section; empty when the
        // game has not written them yet.
        public static List<Entry> Load()
        {
            var list = new List<Entry>();
            string catalog = Path.Combine(Dir, "catalog.tsv");
            if (!File.Exists(catalog))
            {
                return list;
            }
            var byId = new Dictionary<int, Entry>();
            var english = new Dictionary<int, string[]>();
            Dictionary<int, DateTime> unlocks;
            try
            {
                foreach (string line in File.ReadAllLines(catalog))
                {
                    string[] f = line.Split('\t');
                    int id;
                    if (f.Length < 2 || !int.TryParse(f[1], NumberStyles.Integer, CultureInfo.InvariantCulture, out id))
                    {
                        continue;
                    }
                    if (f[0] == "A" && f.Length >= 6)
                    {
                        var e = new Entry { Id = id };
                        int.TryParse(f[2], NumberStyles.Integer, CultureInfo.InvariantCulture, out e.Section);
                        int.TryParse(f[3], NumberStyles.Integer, CultureInfo.InvariantCulture, out e.Gamerscore);
                        int.TryParse(f[4], NumberStyles.Integer, CultureInfo.InvariantCulture, out e.Image);
                        e.Secret = f[5] == "1";
                        byId[id] = e;
                        list.Add(e);
                    }
                    else if (f[0] == "T" && f.Length >= 6)
                    {
                        if (f[2] == "en")
                        {
                            english[id] = f;
                        }
                        Entry e;
                        if (f[2] == L.Code && byId.TryGetValue(id, out e))
                        {
                            e.Label = f[3];
                            e.Description = f[4];
                            e.Locked = f[5];
                        }
                    }
                }
                unlocks = Unlocks();
            }
            catch (IOException)
            {
                return new List<Entry>();
            }
            catch (UnauthorizedAccessException)
            {
                return new List<Entry>();
            }
            foreach (Entry e in list)
            {
                string[] en;
                if (e.Label == null && english.TryGetValue(e.Id, out en))
                {
                    e.Label = en[3];
                    e.Description = en[4];
                    e.Locked = en[5];
                }
                DateTime when;
                if (unlocks.TryGetValue(e.Id, out when))
                {
                    e.Unlocked = when;
                }
                e.Icon = IconOf(e.Image);
            }
            // Section by section (story first, the downloadable content's last); within one, the catalog's order.
            return list.Select((e, i) => new { e, i })
                .OrderBy(x => x.e.Section < 0 ? int.MaxValue - 1 : x.e.Section).ThenBy(x => x.i)
                .Select(x => x.e).ToList();
        }

        // A locked achievement's icon: grey and faded.
        public static readonly ImageAttributes LockedLook = MakeLockedLook();

        static ImageAttributes MakeLockedLook()
        {
            var cm = new ColorMatrix(new[]
            {
                new[] { 0.3f, 0.3f, 0.3f, 0, 0 },
                new[] { 0.59f, 0.59f, 0.59f, 0, 0 },
                new[] { 0.11f, 0.11f, 0.11f, 0, 0 },
                new[] { 0, 0, 0, 0.45f, 0 },
                new[] { 0, 0, 0, 0, 1f },
            });
            var a = new ImageAttributes();
            a.SetColorMatrix(cm);
            return a;
        }
    }

    // The Achievements tab, and the time played and the achievements' progress at the bottom left of the
    // main screen.
    sealed partial class LauncherForm
    {
        readonly List<Row> achievementRows = new List<Row>();
        List<Bitmap> achRecent = new List<Bitmap>(); // the icons of the latest unlocked, newest first
        int achGot, achTotal; // unlocked and all achievements (0 / 0: the list is not there yet)
        long playSeconds;     // the time played (Playtime)

        List<Row> AchievementRows()
        {
            return achievementRows;
        }

        // Read again: the game may have unlocked some or counted time, or the language changed.
        void RefreshStats()
        {
            playSeconds = Playtime.Seconds();
            achievementRows.Clear();
            achGot = achTotal = 0;
            achRecent = new List<Bitmap>();
            achievementRows.Add(new Row
            {
                Kind = RowKind.Info,
                Text = () => L.F("Time played: {0}", Playtime.Format(playSeconds))
            });
            achievementRows.Add(Toggle("Unlock notices", "ach_notices",
                "Show an in-game notice with a sound when an achievement unlocks. When off, achievements still unlock, just silently."));
            List<Achievements.Entry> all = Achievements.Load();
            if (all.Count == 0)
            {
                achievementRows.Add(new Row
                {
                    Kind = RowKind.Info,
                    Text = () => L.T("The achievement list is read from the game's files. Start the game once to see it here.")
                });
                return;
            }
            int got = all.Count(e => e.Unlocked != null);
            achGot = got;
            achTotal = all.Count;
            achRecent = all.Where(e => e.Unlocked != null && e.Icon != null).OrderByDescending(e => e.Unlocked.Value)
                .Take(5).Select(e => e.Icon).ToList();
            int score = all.Where(e => e.Unlocked != null).Sum(e => e.Gamerscore);
            int max = all.Sum(e => e.Gamerscore);
            achievementRows.Add(new Row
            {
                Kind = RowKind.Info,
                Text = () => L.F("{0} of {1} unlocked, {2} of {3} G", got, all.Count, score, max),
                Frac = () => max > 0 ? (float)score / max : 0,
                Count = () => score + " / " + max + " G"
            });
            achievementRows.Add(new Row
            {
                Kind = RowKind.Button, Label = "Reset achievements", ButtonText = () => "RESET",
                Click = ResetAchievements, Enabled = () => got > 0,
                Desc = "Lock every achievement again. Saves and game progress stay as they are; the old list is kept as a copy next to it."
            });
            // One list for the game's own achievements; only the downloadable content's get a heading of their own.
            foreach (var part in all.GroupBy(e => Achievements.IsDlc(e)))
            {
                if (part.Key)
                {
                    int sGot = part.Count(e => e.Unlocked != null);
                    int sCount = part.Count();
                    achievementRows.Add(new Row
                    {
                        Kind = RowKind.Info,
                        Text = () => L.T(Achievements.DlcSection),
                        Frac = () => sCount > 0 ? (float)sGot / sCount : 0,
                        Count = () => sGot + " / " + sCount
                    });
                }
                foreach (Achievements.Entry e in part)
                {
                    // The description is drawn by DrawAchievementDesc (a hidden one opens on a click).
                    achievementRows.Add(new Row { Kind = RowKind.Achievement, Label = e.Label, Ach = e });
                }
            }
        }

        void ResetAchievements()
        {
            if (Game.IsRunning())
            {
                ShowToast(L.T("Close the game first."), true);
                return;
            }
            Ask(new Confirm
            {
                Title = "RESET ACHIEVEMENTS",
                Text = L.T("Every achievement will be locked again. The old list is kept as a copy in Documents\\ao40recomp\\achievements."),
                Ok = "RESET",
                Danger = true,
                OnOk = _ =>
                {
                    if (Game.IsRunning())
                    {
                        ShowToast(L.T("Close the game first."), true);
                        return;
                    }
                    bool ok = Achievements.Reset();
                    RefreshStats();
                    LayoutRows();
                    ShowToast(L.T(ok ? "Achievements reset" : "Could not reset the achievements"), !ok);
                },
            });
        }

        // The locked achievements whose real description the player chose to see (until the launcher closes).
        readonly HashSet<int> revealed = new HashSet<int>();

        // A locked achievement whose description is hidden: the game shows another text until it unlocks
        // (the secret ones: "Continue playing to unlock this secret achievement.").
        static bool HasHiddenDesc(Achievements.Entry e)
        {
            return e.Unlocked == null && !string.IsNullOrEmpty(e.Description) && e.Description != e.Locked;
        }

        void ToggleHiddenDesc(Row r)
        {
            if (r.Ach == null || !HasHiddenDesc(r.Ach))
            {
                return;
            }
            if (!revealed.Remove(r.Ach.Id))
            {
                revealed.Add(r.Ach.Id);
            }
            Invalidate();
        }

        // The right column of an achievement: its description (a hidden one with a line to open it, the
        // whole text clickable) and when it was earned.
        void DrawAchievementDesc(Graphics g, Row r, RectangleF box)
        {
            Achievements.Entry e = r.Ach;
            var fmt = StringFormat.GenericDefault;
            bool hidden = HasHiddenDesc(e);
            bool open = hidden && revealed.Contains(e.Id);
            string text = e.Unlocked != null || open ? e.Description : e.Locked;
            text = text ?? "";
            SizeF ts = g.MeasureString(text, fDesc, (int)box.Width, fmt);
            const string id = "ach_desc";
            bool hv = hidden && IsHover(id);
            DrawText(g, text, fDesc, hv ? PaperHi : Paper, new RectangleF(box.X, box.Y, box.Width, ts.Height + 2), fmt);
            float y = box.Y + ts.Height + 10;
            if (hidden)
            {
                string hint = L.T(open ? "Click to hide the description again." : "Hidden description. Click to show it.");
                SizeF hs = g.MeasureString(hint, fSmall, (int)box.Width, fmt);
                DrawText(g, hint, fSmall, hv ? PaperHi : Accent, new RectangleF(box.X, y, box.Width, hs.Height + 2), fmt);
                // The text and the line under it: one target. Its row is the current one, so moving onto it
                // keeps the achievement selected.
                AddHot(new RectangleF(box.X - 8, box.Y - 6, box.Width + 16, y + hs.Height + 6 - (box.Y - 6)), id, () => ToggleHiddenDesc(r), sel);
                y += hs.Height + 10;
            }
            if (e.Unlocked != null && e.Unlocked.Value != DateTime.MinValue)
            {
                string earned = L.F("Earned {0}", e.Unlocked.Value.ToString("g", CultureInfo.CurrentCulture));
                DrawText(g, earned, fDesc, Paper, new RectangleF(box.X, y + 4, box.Width, box.Bottom - y - 4), fmt);
            }
        }

        void DrawAchievementRow(Graphics g, Row r, RectangleF rr, bool selected, string id, int index)
        {
            Achievements.Entry e = r.Ach;
            bool earned = e.Unlocked != null;
            const float icon = 26;
            var ir = new RectangleF(rr.X + 12, rr.Y + (rr.Height - icon) / 2, icon, icon);
            if (e.Icon != null)
            {
                GraphicsState st = g.Save();
                g.InterpolationMode = InterpolationMode.HighQualityBicubic;
                g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                if (earned)
                {
                    g.DrawImage(e.Icon, ir);
                }
                else
                {
                    g.DrawImage(e.Icon, Rectangle.Round(ir), 0, 0, e.Icon.Width, e.Icon.Height, GraphicsUnit.Pixel, Achievements.LockedLook);
                }
                g.Restore(st);
            }
            else
            {
                OutlineRound(g, Color.FromArgb(50, Paper), ir, 6);
            }
            Color labelColor = selected ? PaperHi : earned ? TextLight : TextDim;
            var lfmt = new StringFormat { LineAlignment = StringAlignment.Center, Trimming = StringTrimming.EllipsisCharacter, FormatFlags = StringFormatFlags.NoWrap };
            DrawText(g, r.Label, fLabel, labelColor, new RectangleF(ir.Right + 12, r.Y, ValueX - ir.Right - 16, r.H), lfmt);

            string value = earned ? "✓  " + e.Gamerscore + " G" : e.Gamerscore + " G";
            Color valColor = selected ? Color.White : earned ? Ember : TextOff;
            var vfmt = new StringFormat { Alignment = StringAlignment.Far, LineAlignment = StringAlignment.Center, FormatFlags = StringFormatFlags.NoWrap };
            DrawText(g, value, fValue, valColor, new RectangleF(ValueX, r.Y, ValueW, r.H), vfmt);
            AddHot(rr, id, null, index);
        }

        // Bottom left, mirroring the Discord / GitHub chips: the time played above, level with Settings / Exit
        // the achievements (the icons of the latest unlocked and the progress). Both open the Achievements tab.
        void DrawStatsChips(Graphics g, float cy)
        {
            const float x = 24;
            PlaytimeChip(g, x, cy - 40);
            AchievementChip(g, x, cy);
        }

        void OpenAchievements()
        {
            SetScreen(UiScreen.Settings);
            SetTab(AchievementsTab);
        }

        void PlaytimeChip(Graphics g, float left, float cy)
        {
            const float icon = 16, h = 32, padX = 12, gap = 8;
            const string id = "stats_time";
            string text = L.F("Time played: {0}", Playtime.Format(playSeconds));
            float tw = g.MeasureString(text, fSmall).Width;
            var r = new RectangleF(left, cy - h / 2, padX + icon + gap + tw + padX, h);
            FillRound(g, IsHover(id) ? Color.FromArgb(230, InkRaise) : Color.FromArgb(178, InkDeep), r, h / 2);
            StatIcon(g, r.X + padX + icon / 2, cy, false, icon / 18f);
            var fmt = new StringFormat { LineAlignment = StringAlignment.Center, FormatFlags = StringFormatFlags.NoWrap };
            DrawText(g, text, fSmall, PaperHi, new RectangleF(r.X + padX + icon + gap, r.Y, tw + 2, h), fmt);
            AddHot(r, id, OpenAchievements);
        }

        void AchievementChip(Graphics g, float left, float cy)
        {
            const float h = 32, padX = 10, icon = 22, gap = 4, barW = 72;
            const string id = "stats_ach";
            string text = achTotal > 0 ? achGot + " / " + achTotal : "—";
            float tw = g.MeasureString(text, fSmall).Width;
            int n = achRecent.Count;
            float iconsW = n > 0 ? n * icon + (n - 1) * gap : 16;
            float barX = left + padX + iconsW + 12;
            var r = new RectangleF(left, cy - h / 2, barX + barW + 8 + tw + padX - left, h);
            FillRound(g, IsHover(id) ? Color.FromArgb(230, InkRaise) : Color.FromArgb(178, InkDeep), r, h / 2);
            if (n == 0)
            {
                StatIcon(g, left + padX + 8, cy, true, 16f / 18f);
            }
            else
            {
                GraphicsState st = g.Save();
                g.SmoothingMode = SmoothingMode.AntiAlias;
                g.InterpolationMode = InterpolationMode.HighQualityBicubic;
                g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                float x = left + padX;
                foreach (Bitmap b in achRecent)
                {
                    var ir = new RectangleF(x, cy - icon / 2, icon, icon);
                    using (GraphicsPath p = RoundPath(ir, 5))
                    {
                        g.SetClip(p, CombineMode.Replace);
                        g.DrawImage(b, ir);
                    }
                    x += icon + gap;
                }
                g.Restore(st);
            }
            Progress(g, new RectangleF(barX, cy - 2, barW, 4), achTotal > 0 ? (float)achGot / achTotal : 0);
            var fmt = new StringFormat { LineAlignment = StringAlignment.Center, FormatFlags = StringFormatFlags.NoWrap };
            DrawText(g, text, fSmall, PaperHi, new RectangleF(barX + barW + 8, r.Y, tw + 2, h), fmt);
            AddHot(r, id, OpenAchievements);
        }

        // The chips' icons, drawn as lines around a centre (18 units across): a cup (achievements) or a clock.
        static void StatIcon(Graphics g, float cx, float cy, bool cup, float k)
        {
            GraphicsState st = g.Save();
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TranslateTransform(cx, cy);
            g.ScaleTransform(k, k);
            using (var pen = new Pen(PaperHi, 1.8f) { StartCap = LineCap.Round, EndCap = LineCap.Round, LineJoin = LineJoin.Round })
            {
                if (cup)
                {
                    // The bowl, the handles, the stem and the base.
                    g.DrawBezier(pen, -6, -8, -6, 2, 6, 2, 6, -8);
                    g.DrawLine(pen, -6, -8, 6, -8);
                    g.DrawArc(pen, -9.5f, -7, 4, 5, 90, 180);
                    g.DrawArc(pen, 5.5f, -7, 4, 5, 270, 180);
                    g.DrawLine(pen, 0, -0.5f, 0, 5);
                    g.DrawLine(pen, -4, 8, 4, 8);
                    g.DrawLine(pen, -2, 5, 2, 5);
                }
                else
                {
                    // A clock: the face and two hands.
                    g.DrawEllipse(pen, -8.5f, -8.5f, 17, 17);
                    g.DrawLine(pen, 0, 0, 0, -5);
                    g.DrawLine(pen, 0, 0, 3.5f, 2.5f);
                }
            }
            g.Restore(st);
        }
    }
}
