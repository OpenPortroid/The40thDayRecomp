using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace AO40Launcher
{
    // The install screen: the launcher has no game files, the user gives their
    // own copy (disc image or extracted folder) and, optionally, the
    // downloadable content. Files can also be dropped on the window.
    sealed partial class LauncherForm
    {
        // The steps: the folder, the game, title update, DLC, the shortcut; then the install button.
        const int InstRows = 5;
        const float InstX = ColX, InstW = ColW;
        const float InstTop = 52, InstRowH = 72, InstShortH = 48;

        InstallSource srcGame, srcUpdate;
        readonly List<InstallSource> srcDlc = new List<InstallSource>();
        bool gameOk, updateOk, anyInstalled;
        int dlcCount;
        int instSel;
        bool installing;
        bool dragOver; // files are being dragged over the window
        volatile bool cancelInstall;
        string instStep = "";
        double instProgress;
        string instError;

        static readonly Color Good = Color.FromArgb(128, 200, 140);
        static readonly Color Bad = Color.FromArgb(236, 120, 110);

        bool Installed
        {
            get { return gameOk && updateOk; }
        }

        string GameDir
        {
            get { return gameExe == null ? null : Path.GetDirectoryName(gameExe); }
        }

        void InitInstall()
        {
            AllowDrop = true;
            DragEnter += (s, e) =>
            {
                e.Effect = !installing && e.Data.GetDataPresent(DataFormats.FileDrop) ? DragDropEffects.Copy : DragDropEffects.None;
                dragOver = e.Effect == DragDropEffects.Copy;
                Invalidate();
            };
            DragLeave += (s, e) =>
            {
                dragOver = false;
                Invalidate();
            };
            DragDrop += (s, e) =>
            {
                dragOver = false;
                var files = e.Data.GetData(DataFormats.FileDrop) as string[];
                if (files != null && !installing)
                {
                    // Not inside the drag-and-drop call: Explorer waits for it.
                    BeginInvoke(new Action(() =>
                    {
                        if (screen != UiScreen.Install)
                        {
                            SetScreen(UiScreen.Install);
                        }
                        AddSources(files);
                    }));
                }
            };
            RefreshInstalled();
        }

        void RefreshInstalled()
        {
            string dir = GameDir;
            gameOk = dir != null && Installer.GameInstalled(dir);
            updateOk = dir != null && Installer.UpdateInstalled(dir);
            anyInstalled = Installer.AnythingInstalled(dir);
            dlcCount = Installer.InstalledDlcCount();
        }

        bool CanInstall
        {
            get
            {
                return gameExe != null && !installing && (gameOk || srcGame != null) && (updateOk || srcUpdate != null) &&
                       (srcGame != null || srcUpdate != null || srcDlc.Count > 0);
            }
        }

        // Each picked file goes where it belongs, whichever row it was picked from.
        void AddSources(IEnumerable<string> paths)
        {
            if (gameExe == null && !BrowseGame())
            {
                return;
            }
            instError = null;
            var added = new List<string>();
            var found = new List<InstallSource>();
            Cursor = Cursors.WaitCursor;
            try
            {
                foreach (string path in paths)
                {
                    try
                    {
                        found.Add(Installer.Probe(GameDir, path));
                    }
                    catch (InstallException ex)
                    {
                        instError = ex.Message;
                    }
                }
                // The game, then the DLC: it needs the game (chosen now or installed).
                Func<string, int> rank = k => k == "game" ? 0 : k == "tu" ? 1 : 2;
                foreach (InstallSource src in found.OrderBy(f => rank(f.Kind)))
                {
                    switch (src.Kind)
                    {
                        case "game":
                            srcGame = src;
                            added.Add(L.T("game"));
                            break;
                        case "tu":
                            srcUpdate = src;
                            added.Add("Title Update 3");
                            break;
                        default:
                            if (!InstRowEnabled(3))
                            {
                                instError = L.T("Choose the game first, then the DLC");
                                break;
                            }
                            srcDlc.RemoveAll(d => string.Equals(Path.GetFileName(d.Path), Path.GetFileName(src.Path), StringComparison.OrdinalIgnoreCase));
                            srcDlc.Add(src);
                            added.Add("DLC");
                            break;
                    }
                }
            }
            finally
            {
                Cursor = Cursors.Default;
            }
            if (added.Count > 0 && instError == null)
            {
                ShowToast(L.F("Added: {0}", string.Join(", ", added)), false);
            }
            Invalidate();
        }

        void PickSources(int row)
        {
            using (var dlg = new OpenFileDialog())
            {
                dlg.Multiselect = true;
                if (row == 0)
                {
                    dlg.Title = L.T("Army of Two: The 40th Day game image (Xbox 360)");
                    dlg.Filter = L.T("Disc image") + " (*.iso)|*.iso|" + L.T("Extracted game") + " (default.xex)|default.xex|" +
                                 L.T("All files") + "|*.*";
                }
                else if (row == 1)
                {
                    dlg.Title = L.T("Title Update 3 package");
                    dlg.Filter = L.T("All files") + "|*.*";
                }
                else
                {
                    dlg.Title = L.T("DLC packages");
                    dlg.Filter = L.T("All files") + "|*.*";
                }
                if (dlg.ShowDialog(this) == DialogResult.OK)
                {
                    AddSources(dlg.FileNames);
                }
            }
        }

        // The update and the DLC can be chosen once the game is (chosen or installed).
        bool InstRowEnabled(int i)
        {
            return (i != 2 && i != 3) || srcGame != null || gameOk;
        }

        void ActivateInstall(int i)
        {
            if (installing)
            {
                if (i == InstRows)
                {
                    cancelInstall = true;
                }
                return;
            }
            if (!InstRowEnabled(i))
            {
                return;
            }
            if (i == 0)
            {
                PickFolder();
            }
            else if (i < 4)
            {
                PickSources(i - 1);
            }
            else if (i == 4)
            {
                S["desktop_shortcut"] = S.Bool("desktop_shortcut") ? "0" : "1";
                S.Save();
            }
            else if (CanInstall)
            {
                StartInstall();
            }
            Invalidate();
        }

        void StartInstall()
        {
            installing = true;
            cancelInstall = false;
            instError = null;
            instStep = L.T("Preparing");
            instProgress = 0;
            string dir = GameDir;
            InstallSource game = srcGame, update = srcUpdate;
            var dlc = srcDlc.ToList();
            var th = new System.Threading.Thread(() =>
            {
                string error = null;
                bool cancelled = false;
                try
                {
                    Installer.Run(dir, game, update, dlc, (name, p) =>
                    {
                        instStep = name;
                        instProgress = p;
                        try
                        {
                            BeginInvoke(new Action(Invalidate));
                        }
                        catch (InvalidOperationException)
                        {
                        }
                    }, () => cancelInstall);
                }
                catch (OperationCanceledException)
                {
                    cancelled = true;
                }
                catch (InstallException ex)
                {
                    error = ex.Message;
                }
                catch (Exception ex)
                {
                    error = ex.Message;
                }
                try
                {
                    BeginInvoke(new Action(() => FinishInstall(error, cancelled)));
                }
                catch (InvalidOperationException)
                {
                    // The form was closed meanwhile.
                }
            });
            th.IsBackground = true;
            th.Start();
        }

        void FinishInstall(string error, bool cancelled)
        {
            installing = false;
            RefreshInstalled();
            if (cancelled)
            {
                ShowToast(L.T("Installation cancelled"), true);
            }
            else if (error != null)
            {
                instError = error;
            }
            else
            {
                srcGame = null;
                srcUpdate = null;
                srcDlc.Clear();
                bool shortcut = S.Bool("desktop_shortcut") && Installer.CreateDesktopShortcut();
                SetScreen(UiScreen.Main);
                ShowToast(L.T(shortcut ? "Game installed, shortcut created on the desktop" : "Installation complete"), false);
            }
            Invalidate();
        }

        void MoveInstSel(int dir)
        {
            do
            {
                instSel = (instSel + dir + InstRows + 1) % (InstRows + 1);
            } while (!InstRowEnabled(instSel));
            Invalidate();
        }

        bool InstallKey(Keys key)
        {
            switch (key)
            {
                case Keys.Up: MoveInstSel(-1); return true;
                case Keys.Down:
                case Keys.Tab:
                    MoveInstSel(1);
                    return true;
                case Keys.Enter:
                case Keys.Space:
                    ActivateInstall(instSel);
                    return true;
                case Keys.Escape:
                    if (!installing)
                    {
                        SetScreen(UiScreen.Main);
                    }
                    return true;
            }
            return false;
        }

        void InstallPad(int b)
        {
            switch (b)
            {
                case Gamepad.DpadUp: MoveInstSel(-1); break;
                case Gamepad.DpadDown: MoveInstSel(1); break;
                case Gamepad.A: ActivateInstall(instSel); break;
                case Gamepad.B:
                    if (!installing)
                    {
                        SetScreen(UiScreen.Main);
                    }
                    break;
            }
        }

        static readonly string[] InstDesc =
        {
            "Where the game's files go (about 8 GB): by default the assets folder next to the launcher, or any folder on any drive. " +
            "A folder with the game already installed can be chosen too. Once the game is installed there, OPEN shows it.",
            "Your copy of Army of Two: The 40th Day for Xbox 360: a disc image (.iso), a Games on Demand package or " +
            "default.xex in a folder with the extracted game. The files are copied to the game folder; the image is not needed afterwards.",
            "Title Update 3, needed: the port is built from the game patched by it, and the DLC needs it. On the console: " +
            "Content\\0000000000000000\\454108D8\\000B0000, or the system cache file TU_12K226O_0000008000000.00000000000O2. " +
            "default.xexp taken out of it works too.",
            "Optional: downloadable content packages (on the console: Content\\0000000000000000\\454108D8\\00000002). " +
            "Can be added later. In co-op both players need the same content.",
            "Create an \"Army of Two: The 40th Day\" shortcut on the desktop that starts this launcher.",
            "Copy the chosen files. After that the game runs without the image.",
        };

        static readonly string[] InstTitles = { "Game folder", "Game", "Title Update 3", "Downloadable content (DLC)", "Desktop shortcut", "INSTALL" };

        // The folder the game's files go to; null while it is not known (no game program and no folder chosen).
        string InstallDir
        {
            get
            {
                if (S["game_data_root"].Length == 0 && gameExe == null)
                {
                    return null;
                }
                try
                {
                    return Installer.AssetsDir(GameDir);
                }
                catch
                {
                    return null;
                }
            }
        }

        // The folder row: a folder picker; with the game installed there, OPEN shows it in Explorer.
        void PickFolder()
        {
            string dir = InstallDir;
            if (anyInstalled && dir != null)
            {
                Game.OpenFolder(dir);
                return;
            }
            string picked = FolderPicker.Pick(this, L.T("Choose a folder for the game"), dir);
            if (picked == null)
            {
                return;
            }
            string target;
            try
            {
                target = Installer.InstallFolderFor(picked);
            }
            catch (Exception ex)
            {
                instError = ex.Message;
                return;
            }
            // The folder next to the game is the default: kept as "" (it moves with the game).
            string def = null;
            if (gameExe != null)
            {
                Installer.AssetsOverride = "";
                def = Installer.AssetsDir(GameDir);
            }
            bool isDefault = def != null && string.Equals(Path.GetFullPath(def).TrimEnd(Path.DirectorySeparatorChar),
                target.TrimEnd(Path.DirectorySeparatorChar), StringComparison.OrdinalIgnoreCase);
            S["game_data_root"] = isDefault ? "" : target;
            Installer.AssetsOverride = S["game_data_root"];
            S.Save();
            instError = null;
            RefreshInstalled();
            if (gameOk)
            {
                ShowToast(L.T("The game is already installed in this folder"), false);
            }
        }

        // Bytes the chosen files take, and what the drive of the folder has free (-1: unknown).
        long InstNeed()
        {
            return (srcGame != null ? srcGame.Bytes : 0) + (srcUpdate != null ? srcUpdate.Bytes : 0);
        }

        void DrawInstall(Graphics g)
        {
            // Left: the stamp, what this is, the drop zone. Middle: the steps. Right: the current step on a note.
            Font sf = fHead;
            string title = L.T("GAME INSTALLATION");
            if (CapsWidth(g, title, fHead, 1.6f) > SideW + 10)
            {
                sf = CapsWidth(g, title, fHeadMid, 1.4f) > SideW + 10 ? fHeadSmall : fHeadMid;
            }
            SizeF stamp = Stamp(g, title, sf, SideX, 40 + (fHead.Size - sf.Size) * 0.5f, -4f, 14, 7, 1.6f);
            Caps(g, L.T("YOUR OWN COPY OF THE GAME"), fSection, TextDim, new RectangleF(SideX + 2, 40 + stamp.Height + 8, 400, 16), 3f, StringAlignment.Near);
            var intro = new RectangleF(SideX, 132, SideW, 200);
            string introText = L.T("The launcher contains no game files: you need your own copy of Army of Two: The 40th Day for Xbox 360. " +
                                   "Choose the files below or drop them on this window.");
            SizeF its = g.MeasureString(introText, fDesc, (int)intro.Width);
            DrawText(g, introText, fDesc, TextLight, intro, StringFormat.GenericDefault);
            DrawDropZone(g, new RectangleF(SideX, Math.Max(300, intro.Y + its.Height + 24), SideW - 4, 116));

            // The steps, joined by a rail through their numbers: red up to the last one done.
            float y = InstTop;
            var tops = new float[InstRows];
            for (int i = 0; i < InstRows; i++)
            {
                tops[i] = y;
                y += i == 4 ? InstShortH : InstRowH;
            }
            for (int i = 0; i + 1 < 4; i++)
            {
                float x = InstX + 21;
                Line(g, StepDone(i) && StepDone(i + 1) ? Color.FromArgb(200, Blood) : Color.FromArgb(46, 255, 255, 255),
                    x, tops[i] + InstRowH / 2 + 18, x - 4, tops[i + 1] + InstRowH / 2 - 18, 2f);
            }

            string dir = InstallDir;
            long free = dir != null ? Installer.FreeSpace(dir) : -1;
            string drive = dir != null ? Path.GetPathRoot(dir) : "";
            string folderStatus = dir == null ? L.T("next to the game program (not found yet)")
                : free >= 0 ? L.F("{0} · {1} free", dir, Installer.Size(free)) : dir;
            DrawInstRow(g, 0, tops[0], InstRowH, L.T("Game folder"), folderStatus, dir != null ? TextLight : TextDim,
                L.T(anyInstalled ? "OPEN" : "CHANGE"), null);

            string dlcStatus = !InstRowEnabled(3) ? L.T("choose the game first")
                : srcDlc.Count > 0 ? string.Join(", ", srcDlc.Select(d => d.Name.Length > 0 ? d.Name : Path.GetFileName(d.Path)))
                : dlcCount > 0 ? L.F("packages installed: {0}", dlcCount) : L.T("none chosen - can be added later");
            DrawInstRow(g, 1, tops[1], InstRowH, L.T("Game"), srcGame != null ? srcGame.Caption
                    : L.T(gameOk ? "installed" : "not chosen - a disc image (.iso) or the game folder"),
                srcGame != null || gameOk ? Good : Bad, L.T(srcGame != null || gameOk ? "CHANGE" : "CHOOSE"), null);
            DrawInstRow(g, 2, tops[2], InstRowH, L.T("Title Update 3"), !InstRowEnabled(2) ? L.T("choose the game first")
                    : srcUpdate != null ? srcUpdate.Caption : L.T(updateOk ? "installed" : "not chosen - needed"),
                !InstRowEnabled(2) ? TextOff : srcUpdate != null || updateOk ? Good : Bad,
                L.T(srcUpdate != null || updateOk ? "CHANGE" : "CHOOSE"), null);
            DrawInstRow(g, 3, tops[3], InstRowH, L.T("Downloadable content (DLC)"), dlcStatus,
                !InstRowEnabled(3) ? TextOff : srcDlc.Count > 0 || dlcCount > 0 ? Good : TextDim, L.T("ADD"), L.T("OPTIONAL"));
            DrawInstRow(g, 4, tops[4], InstShortH, L.T("Desktop shortcut"), null, TextDim, null, null);

            float by = tops[4] + InstShortH + 22;
            var col = new RectangleF(InstX + 56, by, InstW - 56, 0);
            if (installing)
            {
                string text = string.Format("{0} — {1:0}%", instStep, instProgress * 100);
                Caps(g, L.T("INSTALLING"), fTitle, PaperHi, new RectangleF(col.X, by, col.Width, 22), 2.4f, StringAlignment.Near);
                DrawText(g, text, fDesc, TextLight, new RectangleF(col.X, by + 26, col.Width, 20),
                    new StringFormat { Trimming = StringTrimming.EllipsisCharacter, FormatFlags = StringFormatFlags.NoWrap });
                Progress(g, new RectangleF(col.X, by + 64, col.Width, 6), (float)instProgress);
                var cancel = new RectangleF(col.X, by + 92, 200, 40);
                FlatButton(g, cancel, L.T(cancelInstall ? "CANCELLING…" : "CANCEL"), fBtn, false, Lit(instSel, InstRows) || IsHover("install"), cancelInstall);
                AddHot(cancel, "install", () => ActivateInstall(InstRows), InstRows);
            }
            else
            {
                bool nothing = Installed && srcGame == null && srcUpdate == null && srcDlc.Count == 0;
                var btn = new RectangleF(col.X, by, 320, 56);
                bool lit = CanInstall && (Lit(instSel, InstRows) || IsHover("install"));
                if (CanInstall)
                {
                    // The way on: a long red stroke under the button.
                    FillBrush(g, new RectangleF(btn.X - 10, btn.Y + 4, btn.Width + 150, btn.Height - 8), true, false);
                }
                FlatButton(g, btn, L.T(nothing ? "EVERYTHING IS INSTALLED" : "INSTALL"), nothing ? fBtn : fInstall, true, lit, !CanInstall);
                AddHot(btn, "install", () => ActivateInstall(InstRows), InstRows);
                long need = InstNeed();
                string space = need > 0 && free >= 0 ? L.F("{0} needed · {1} free on {2}", Installer.Size(need), Installer.Size(free), drive.TrimEnd('\\'))
                    : !CanInstall && !nothing ? L.T("Choose the game and Title Update 3 to install") : null;
                if (space != null)
                {
                    bool tight = need > 0 && free >= 0 && free < need + (64L << 20);
                    DrawText(g, space, fSmall, tight ? Bad : TextDim, new RectangleF(btn.X, btn.Bottom + 10, col.Width, 18),
                        new StringFormat { Trimming = StringTrimming.EllipsisCharacter, FormatFlags = StringFormatFlags.NoWrap });
                }
                if (instError != null)
                {
                    DrawText(g, instError, fDesc, Bad, new RectangleF(btn.X, btn.Bottom + 32, col.Width, 40), StringFormat.GenericDefault);
                }
            }

            // Right: what the current step is about.
            int cur = Math.Max(0, Math.Min(InstRows, instSel));
            if (!focusHidden || installing)
            {
                var aside = new RectangleF(AsideX, 92, AsideW, PanelBottom - 92 - 40);
                Note(g, aside, L.T(InstTitles[cur]), L.T(InstDesc[cur]), null, aside.Height);
            }

            if (!installing)
            {
                if (padInput)
                {
                    PadHints(g, W - 40, 626, new[] { new[] { "A" }, new[] { "B" } }, new[] { L.T("Select"), L.T("Back") },
                        new Action[] { () => ActivateInstall(instSel), () => SetScreen(UiScreen.Main) });
                }
                else
                {
                    TextButton(g, L.T("BACK"), W - 40, 626, "back_text", () => SetScreen(UiScreen.Main), "ESC");
                }
            }
        }

        // Whether a step is done: the folder is known, the game and the update are there (chosen or installed), the
        // DLC are optional (done as soon as the game is).
        bool StepDone(int i)
        {
            switch (i)
            {
                case 0: return InstallDir != null;
                case 1: return srcGame != null || gameOk;
                case 2: return srcUpdate != null || updateOk;
                case 3: return srcGame != null || gameOk;
            }
            return false;
        }

        // Where files can be dropped: a dashed slanted frame with an arrow; lit while files are dragged over.
        void DrawDropZone(Graphics g, RectangleF r)
        {
            bool on = dragOver;
            if (on)
            {
                FillBrush(g, r, false, false);
            }
            else
            {
                FillSkew(g, Color.FromArgb(120, 0, 0, 0), r);
            }
            using (GraphicsPath p = SkewPath(RectangleF.Inflate(r, -4, -4)))
            using (var pen = new Pen(on ? Color.White : Color.FromArgb(110, Paper), 1.4f) { DashStyle = DashStyle.Dash })
            {
                g.DrawPath(pen, p);
            }
            // The arrow down into a tray.
            float cx = r.X + r.Width / 2 + 4, ay = r.Y + 22;
            using (var pen = new Pen(on ? Color.White : Paper, 2.4f) { StartCap = LineCap.Square, EndCap = LineCap.Square, LineJoin = LineJoin.Miter })
            {
                g.DrawLine(pen, cx, ay, cx, ay + 22);
                g.DrawLines(pen, new[] { new PointF(cx - 8, ay + 14), new PointF(cx, ay + 22), new PointF(cx + 8, ay + 14) });
                g.DrawLines(pen, new[] { new PointF(cx - 16, ay + 22), new PointF(cx - 16, ay + 30), new PointF(cx + 16, ay + 30), new PointF(cx + 16, ay + 22) });
            }
            Caps(g, L.T("DROP FILES HERE"), fTag, on ? Color.White : PaperHi, new RectangleF(r.X, r.Y + 62, r.Width, 18), 1.6f);
            DrawText(g, L.T(".iso, a game folder, packages"), fSmall, on ? Color.White : TextDim, new RectangleF(r.X, r.Y + 84, r.Width, 18), CenterFmt());
        }

        // A step: its number on a slanted badge (a tick when done), the name and its state, the button at the right.
        // The shortcut's row is short: a switch instead of a button.
        void DrawInstRow(Graphics g, int index, float top, float h, string label, string status, Color statusColor, string button, string tag)
        {
            var rr = new RectangleF(InstX, top, InstW, h);
            bool enabled = InstRowEnabled(index) && !installing;
            bool selected = Lit(instSel, index) && enabled;
            if (selected)
            {
                SelectionBar(g, new RectangleF(rr.X + 44, rr.Y + 6, rr.Width - 44, rr.Height - 12));
            }

            // The badge.
            if (index < 4)
            {
                bool done = StepDone(index);
                var badge = new RectangleF(InstX, top + h / 2 - 18, 44, 36);
                FillSkew(g, Color.FromArgb(150, 0, 0, 0), new RectangleF(badge.X + 2, badge.Y + 3, badge.Width, badge.Height));
                FillSkew(g, !InstRowEnabled(index) ? Color.FromArgb(40, 255, 255, 255) : done ? Blood : selected ? PaperHi : Color.FromArgb(215, InkDeep), badge);
                if (!done || !InstRowEnabled(index))
                {
                    using (GraphicsPath p = SkewPath(badge))
                    using (var pen = new Pen(Color.FromArgb(70, Paper), 1f))
                    {
                        g.DrawPath(pen, p);
                    }
                }
                if (done && InstRowEnabled(index))
                {
                    using (var pen = new Pen(Color.White, 3f) { StartCap = LineCap.Square, EndCap = LineCap.Square, LineJoin = LineJoin.Miter })
                    {
                        float cx = badge.X + badge.Width / 2, cy = badge.Y + badge.Height / 2;
                        g.DrawLines(pen, new[] { new PointF(cx - 8, cy), new PointF(cx - 2, cy + 6), new PointF(cx + 9, cy - 7) });
                    }
                }
                else
                {
                    Caps(g, (index + 1).ToString("00"), fTitle, !InstRowEnabled(index) ? TextOff : selected ? BloodInk : PaperHi, badge, 1f);
                }
            }

            const float btnW = 132;
            float tx = InstX + 62;
            var fmt = new StringFormat { Trimming = StringTrimming.EllipsisPath, FormatFlags = StringFormatFlags.NoWrap };
            Color lc = !InstRowEnabled(index) ? TextOff : selected ? Color.White : installing ? TextDim : TextLight;
            if (index == 4)
            {
                // The shortcut: a plain row with a switch.
                var lfmt = new StringFormat { LineAlignment = StringAlignment.Center, FormatFlags = StringFormatFlags.NoWrap };
                DrawText(g, label, fLabel, lc, new RectangleF(tx, top, InstW - 140, h), lfmt);
                DrawSwitch(g, rr.Right - 18, top + h / 2, S.Bool("desktop_shortcut"), enabled);
            }
            else
            {
                float lw = InstW - btnW - 90;
                Caps(g, label, fNav, lc, new RectangleF(tx, top + 12, lw, 24), 1.2f, StringAlignment.Near);
                if (tag != null)
                {
                    float labW = CapsWidth(g, label, fNav, 1.2f);
                    var tr = new RectangleF(tx + labW + 12, top + 16, CapsWidth(g, tag, fBack, 1.2f) + 16, 17);
                    FillSkew(g, Color.FromArgb(selected ? 120 : 70, 0, 0, 0), tr);
                    Caps(g, tag, fBack, selected ? Color.White : Ember, tr, 1.2f);
                }
                if (status != null)
                {
                    DrawText(g, status, fSmall, selected && statusColor == TextLight ? Color.White : statusColor,
                        new RectangleF(tx, top + 40, lw + 20, 18), fmt);
                }
                if (button != null)
                {
                    var br = new RectangleF(rr.Right - btnW - 14, top + h / 2 - 17, btnW, 34);
                    FlatButton(g, br, button, fBtn, false, selected, !enabled);
                }
            }
            if (enabled)
            {
                AddHot(rr, "inst" + index, () => ActivateInstall(index), index);
            }
        }
    }

    // The folder picker of Explorer (the "Select folder" dialog), the old tree dialog when it is not there.
    static class FolderPicker
    {
        [ComImport, Guid("DC1C5A9C-E88A-4dde-A5A1-60F82A20AEF7")]
        class FileOpenDialogCom
        {
        }

        [ComImport, Guid("42f85136-db7e-439c-85f1-e4075d135fc8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IFileDialog
        {
            [PreserveSig] int Show(IntPtr parent);
            void SetFileTypes(uint count, IntPtr specs);
            void SetFileTypeIndex(uint index);
            void GetFileTypeIndex(out uint index);
            void Advise(IntPtr sink, out uint cookie);
            void Unadvise(uint cookie);
            void SetOptions(uint options);
            void GetOptions(out uint options);
            void SetDefaultFolder(IShellItem item);
            void SetFolder(IShellItem item);
            void GetFolder(out IShellItem item);
            void GetCurrentSelection(out IShellItem item);
            void SetFileName([MarshalAs(UnmanagedType.LPWStr)] string name);
            void GetFileName([MarshalAs(UnmanagedType.LPWStr)] out string name);
            void SetTitle([MarshalAs(UnmanagedType.LPWStr)] string title);
            void SetOkButtonLabel([MarshalAs(UnmanagedType.LPWStr)] string text);
            void SetFileNameLabel([MarshalAs(UnmanagedType.LPWStr)] string label);
            void GetResult(out IShellItem item);
        }

        [ComImport, Guid("43826D1E-E718-42EE-BC55-A1E261C37BFE"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IShellItem
        {
            void BindToHandler(IntPtr pbc, ref Guid bhid, ref Guid riid, out IntPtr ppv);
            void GetParent(out IShellItem parent);
            void GetDisplayName(uint sigdn, out IntPtr name);
            void GetAttributes(uint mask, out uint attrs);
            void Compare(IShellItem other, uint hint, out int order);
        }

        [DllImport("shell32.dll", CharSet = CharSet.Unicode, PreserveSig = false)]
        static extern void SHCreateItemFromParsingName(string path, IntPtr pbc, [MarshalAs(UnmanagedType.LPStruct)] Guid riid,
            out IShellItem item);

        const uint FOS_PICKFOLDERS = 0x20, FOS_FORCEFILESYSTEM = 0x40, FOS_PATHMUSTEXIST = 0x800;
        const uint SIGDN_FILESYSPATH = 0x80058000;

        // The chosen folder, or null. `start`: where it opens (its nearest existing parent).
        public static string Pick(IWin32Window owner, string title, string start)
        {
            string open = start;
            while (!string.IsNullOrEmpty(open) && !Directory.Exists(open))
            {
                open = Path.GetDirectoryName(open);
            }
            try
            {
                var dlg = (IFileDialog)new FileOpenDialogCom();
                try
                {
                    uint opts;
                    dlg.GetOptions(out opts);
                    dlg.SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
                    dlg.SetTitle(title);
                    if (!string.IsNullOrEmpty(open))
                    {
                        try
                        {
                            IShellItem folder;
                            SHCreateItemFromParsingName(open, IntPtr.Zero, typeof(IShellItem).GUID, out folder);
                            dlg.SetFolder(folder);
                        }
                        catch
                        {
                        }
                    }
                    if (dlg.Show(owner.Handle) != 0)
                    {
                        return null; // cancelled
                    }
                    IShellItem result;
                    dlg.GetResult(out result);
                    IntPtr name;
                    result.GetDisplayName(SIGDN_FILESYSPATH, out name);
                    try
                    {
                        return Marshal.PtrToStringUni(name);
                    }
                    finally
                    {
                        Marshal.FreeCoTaskMem(name);
                    }
                }
                finally
                {
                    Marshal.ReleaseComObject(dlg);
                }
            }
            catch (COMException)
            {
            }
            catch (InvalidCastException)
            {
            }
            using (var fb = new FolderBrowserDialog { Description = title, SelectedPath = open ?? "" })
            {
                return fb.ShowDialog(owner) == DialogResult.OK ? fb.SelectedPath : null;
            }
        }
    }
}
