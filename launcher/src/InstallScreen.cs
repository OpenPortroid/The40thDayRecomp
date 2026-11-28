using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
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
        const int InstallProgressIntervalMs = 100;
        const float InstX = ColX, InstW = ColW;
        const float InstTop = 106, InstRowH = 70, InstShortH = 48;

        InstallSource srcGame, srcUpdate;
        readonly List<InstallSource> srcDlc = new List<InstallSource>();
        bool gameOk, updateOk, anyInstalled;
        int dlcCount;
        int instSel;
        bool installing, probingSources;
        bool dragOver; // files are being dragged over the window
        volatile bool cancelInstall;
        string installDir;
        long installFree = -1;
        string instStep = "";
        double instProgress;
        string instError;

        static readonly Color Good = Color.FromArgb(128, 200, 140);
        static readonly Color Bad = Color.FromArgb(236, 120, 110);

        bool InstallBusy { get { return installing || probingSources; } }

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
                e.Effect = !InstallBusy && e.Data.GetDataPresent(DataFormats.FileDrop) ? DragDropEffects.Copy : DragDropEffects.None;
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
                if (files != null && !InstallBusy)
                {
                    // Not inside the drag-and-drop call: Explorer waits for it.
                    BeginInvoke(new Action(() =>
                    {
                        if (InstallBusy) return;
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
            try
            {
                installDir = dir != null || !string.IsNullOrEmpty(Installer.AssetsOverride) ? Installer.AssetsDir(dir) : null;
            }
            catch (ArgumentException)
            {
                installDir = null;
            }
            installFree = installDir == null ? -1 : Installer.FreeSpace(installDir);
        }

        bool CanInstall
        {
            get
            {
                return gameExe != null && !InstallBusy && (gameOk || srcGame != null) && (updateOk || srcUpdate != null) &&
                       (srcGame != null || srcUpdate != null || srcDlc.Count > 0);
            }
        }

        // Each picked file goes where it belongs, whichever row it was picked from.
        async void AddSources(string[] paths)
        {
            if (InstallBusy || (gameExe == null && !BrowseGame()))
            {
                return;
            }
            instError = null;
            probingSources = true;
            Invalidate();
            string dir = GameDir;
            string probeError = null;
            var added = new List<string>();
            var found = new List<InstallSource>();
            try
            {
                await Task.Run(() =>
                {
                    foreach (string path in paths)
                    {
                        try
                        {
                            found.Add(Installer.Probe(dir, path));
                        }
                        catch (InstallException ex)
                        {
                            probeError = ex.Message;
                        }
                    }
                });
                if (IsDisposed || Disposing) return;
                instError = probeError;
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
                if (added.Count > 0 && instError == null)
                {
                    ShowToast(L.F("Added: {0}", string.Join(", ", added)), false);
                }
            }
            catch (Exception ex)
            {
                instError = ex.Message;
            }
            finally
            {
                probingSources = false;
                if (!IsDisposed && !Disposing) Invalidate();
            }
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
            if (probingSources || !InstRowEnabled(i))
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
                    var reportClock = Stopwatch.StartNew();
                    string lastStep = null;
                    Installer.Run(dir, game, update, dlc, (name, p) =>
                    {
                        if (name == lastStep && reportClock.ElapsedMilliseconds < InstallProgressIntervalMs) return;
                        lastStep = name;
                        reportClock.Restart();
                        try
                        {
                            BeginInvoke(new Action(() =>
                            {
                                instStep = name;
                                instProgress = p;
                                if (Visible && WindowState != FormWindowState.Minimized) Invalidate();
                            }));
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
                    if (!InstallBusy)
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
                    if (!InstallBusy)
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

        // The folder row: a folder picker; with the game installed there, OPEN shows it in Explorer.
        void PickFolder()
        {
            string dir = installDir;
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
            Font sf = fHead;
            string title = L.T("GAME INSTALLATION");
            if (CapsWidth(g, title, fHead, 1.6f) > SideW + 10)
            {
                sf = CapsWidth(g, title, fHeadMid, 1.4f) > SideW + 10 ? fHeadSmall : fHeadMid;
            }
            Stamp(g, title, sf, SideX, 56 + (fHead.Size - sf.Size) * 0.5f, -4f, 12, 7, 1.4f);
            string introText = L.T("Use your own Xbox 360 copy of Army of Two: The 40th Day and Title Update 3.")
                .Replace("Title Update 3", "Title\u00a0Update\u00a03");
            var intro = new RectangleF(SideX + 2, 128, SideW - 4, 140);
            float introH = g.MeasureString(introText, fDesc, (int)intro.Width).Height;
            DrawText(g, introText, fDesc, TextLight, intro, StringFormat.GenericDefault);
            if (!InstallBusy)
            {
                DrawDropZone(g, new RectangleF(SideX, Math.Max(248, intro.Y + introH + 28), SideW, 146));
            }

            var files = new RectangleF(InstX, 48, InstW, InstTop + 4 * InstRowH + InstShortH - 48);
            InstallPanel(g, files);
            Caps(g, L.T("INSTALLATION FILES"), fTitle, PaperHi,
                new RectangleF(files.X + 22, files.Y + 12, files.Width - 180, 29), 1.2f, StringAlignment.Near);
            int ready = 0;
            for (int i = 0; i < 3; i++)
            {
                bool done = StepDone(i);
                if (done)
                {
                    ready++;
                }
                FillSkew(g, done ? Good : Color.FromArgb(64, Paper),
                    new RectangleF(files.Right - 141 + i * 17, files.Y + 22, 13, 8));
            }
            Caps(g, ready + " / 3", fBtn, Paper, new RectangleF(files.Right - 77, files.Y + 12, 55, 29), 0.9f, StringAlignment.Far);
            Line(g, Hairline, files.X + 20, InstTop - 4, files.Right - 20, InstTop - 4);

            string dir = installDir;
            string drive = dir != null ? Path.GetPathRoot(dir) : "";
            string folderStatus = dir ?? L.T("next to the game program (not found yet)");
            DrawInstRow(g, 0, InstTop, InstRowH, L.T("Game folder"), folderStatus, dir != null ? TextLight : TextDim,
                L.T(anyInstalled ? "OPEN" : "CHANGE"), null);

            string dlcStatus = !InstRowEnabled(3) ? L.T("choose the game first")
                : srcDlc.Count > 0 ? string.Join(", ", srcDlc.Select(d => d.Name.Length > 0 ? d.Name : Path.GetFileName(d.Path)))
                : dlcCount > 0 ? L.F("packages installed: {0}", dlcCount) : L.T("none chosen - can be added later");
            DrawInstRow(g, 1, InstTop + InstRowH, InstRowH, L.T("Game"), srcGame != null ? srcGame.Caption
                    : L.T(gameOk ? "installed" : "not chosen - a disc image (.iso) or the game folder"),
                srcGame != null || gameOk ? Good : Bad, L.T(srcGame != null || gameOk ? "CHANGE" : "CHOOSE"), null);
            DrawInstRow(g, 2, InstTop + 2 * InstRowH, InstRowH, L.T("Title Update 3"), !InstRowEnabled(2) ? L.T("choose the game first")
                    : srcUpdate != null ? srcUpdate.Caption : L.T(updateOk ? "installed" : "not chosen - needed"),
                !InstRowEnabled(2) ? TextOff : srcUpdate != null || updateOk ? Good : Bad,
                L.T(srcUpdate != null || updateOk ? "CHANGE" : "CHOOSE"), null);
            DrawInstRow(g, 3, InstTop + 3 * InstRowH, InstRowH, L.T("Downloadable content (DLC)"), dlcStatus,
                !InstRowEnabled(3) ? TextOff : srcDlc.Count > 0 || dlcCount > 0 ? Good : TextDim, L.T("ADD"), L.T("OPTIONAL"));
            DrawInstRow(g, 4, InstTop + 4 * InstRowH, InstShortH, L.T("Desktop shortcut"), null, TextDim, null, null);

            float footerH = installing ? 110 : instError != null ? 132 : 76;
            DrawInstallFooter(g, new RectangleF(InstX, files.Bottom + 14, InstW, footerH), installFree, drive);

            int cur = Math.Max(0, Math.Min(InstRows, installing ? InstRows : instSel));
            if (!focusHidden || installing)
            {
                var aside = new RectangleF(AsideX, 87, AsideW, PanelBottom - 105);
                Note(g, aside, L.T(InstTitles[cur]), L.T(InstDesc[cur]), null, aside.Height);
            }

            if (!InstallBusy)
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

        static void InstallPanel(Graphics g, RectangleF r)
        {
            Fill(g, Color.FromArgb(88, Color.Black), new RectangleF(r.X + 4, r.Y + 5, r.Width, r.Height));
            using (var fill = new LinearGradientBrush(r, Color.FromArgb(244, InkPanel), Color.FromArgb(224, InkDeep), 90f))
            {
                g.FillRectangle(fill, r);
            }
            Outline(g, Hairline, r);
            Fill(g, Blood, new RectangleF(r.X, r.Y, 47, 2));
        }

        void DrawInstallFooter(Graphics g, RectangleF r, long free, string drive)
        {
            InstallPanel(g, r);
            var action = new RectangleF(r.Right - 199, r.Y + 16, 176, 39);
            var label = new RectangleF(r.X + 22, r.Y + 12, r.Width - 235, 24);
            using (var oneLine = new StringFormat { Trimming = StringTrimming.EllipsisCharacter, FormatFlags = StringFormatFlags.NoWrap })
            {
                if (installing)
                {
                    Caps(g, L.T("INSTALLING"), fTitle, PaperHi, label, 1.2f, StringAlignment.Near);
                    DrawText(g, instStep, fSmall, TextLight, new RectangleF(label.X, r.Y + 39, label.Width, 20), oneLine);
                    FlatButton(g, action, "install", L.T(cancelInstall ? "CANCELLING…" : "CANCEL"), fBtn, false,
                        Lit(instSel, InstRows) || IsHover("install"), cancelInstall);
                    AddHot(action, "install", () => ActivateInstall(InstRows), InstRows);
                    var progress = new RectangleF(label.X, r.Y + 78, r.Width - 102, 10);
                    Progress(g, progress, (float)instProgress);
                    Caps(g, Math.Round(instProgress * 100) + "%", fTitle, PaperHi,
                        new RectangleF(progress.Right + 10, progress.Y - 8, 46, 25), 0.6f, StringAlignment.Far);
                    return;
                }

                if (probingSources)
                {
                    DrawText(g, L.T("Checking selected files"), fSmall, TextLight, label, oneLine);
                    return;
                }

                bool complete = Installed && srcGame == null && srcUpdate == null && srcDlc.Count == 0;
                long need = InstNeed();
                bool tight = need > 0 && free >= 0 && free < need + (64L << 20);
                if (complete)
                {
                    DrawInstallCheck(g, label.X + 9, label.Y + 12, Good);
                    label.X += 28;
                    label.Width = r.Width - 65;
                    Caps(g, L.T("EVERYTHING IS INSTALLED"), fTitle, Good, label, 1.1f, StringAlignment.Near);
                }
                else
                {
                    FlatButton(g, action, "install", L.T("INSTALL"), fInstall, true,
                        Lit(instSel, InstRows) || IsHover("install"), !CanInstall);
                    if (CanInstall)
                    {
                        Caps(g, L.T("READY TO INSTALL"), fTitle, PaperHi, label, 1.1f, StringAlignment.Near);
                        AddHot(action, "install", () => ActivateInstall(InstRows), InstRows);
                    }
                }

                string space = need > 0 && free >= 0 ? L.F("{0} needed · {1} free on {2}", Installer.Size(need), Installer.Size(free), drive.TrimEnd('\\'))
                    : free >= 0 ? L.F("{0} free on {1}", Installer.Size(free), drive.TrimEnd('\\')) : null;
                string help = !CanInstall && !complete ? L.T("Choose the game and Title Update 3 to install") : null;
                if (help != null)
                {
                    DrawText(g, help, fSmall, TextLight, label, StringFormat.GenericDefault);
                }
                if (space != null)
                {
                    DrawText(g, space, fSmall, tight ? Bad : TextDim,
                        new RectangleF(label.X, r.Y + (help != null ? 43 : 39), label.Width, 20), oneLine);
                }
            }
            if (instError != null)
            {
                Line(g, Color.FromArgb(95, Bad), r.X + 22, r.Y + 66, r.Right - 22, r.Y + 66);
                using (var format = new StringFormat { Trimming = StringTrimming.EllipsisCharacter, FormatFlags = StringFormatFlags.LineLimit })
                {
                    DrawText(g, instError, fSmall, Bad, new RectangleF(r.X + 22, r.Y + 73, r.Width - 44, r.Height - 81), format);
                }
            }
        }

        static void DrawInstallCheck(Graphics g, float x, float y, Color color)
        {
            using (var pen = new Pen(color, 2.4f) { StartCap = LineCap.Square, EndCap = LineCap.Square, LineJoin = LineJoin.Miter })
            {
                g.DrawLines(pen, new[] { new PointF(x - 7, y), new PointF(x - 2, y + 5), new PointF(x + 7, y - 6) });
            }
        }

        bool StepDone(int i)
        {
            switch (i)
            {
                case 0: return installDir != null;
                case 1: return srcGame != null || gameOk;
                case 2: return srcUpdate != null || updateOk;
                case 3: return srcDlc.Count > 0 || dlcCount > 0;
            }
            return false;
        }

        void DrawDropZone(Graphics g, RectangleF r)
        {
            bool on = dragOver;
            InstallPanel(g, r);
            var inner = RectangleF.Inflate(r, -7, -7);
            Fill(g, Color.FromArgb(on ? 70 : 14, on ? Blood : Paper), inner);
            using (var pen = new Pen(Color.FromArgb(on ? 225 : 100, on ? Color.White : Paper), 1.1f) { DashStyle = DashStyle.Dash })
            {
                g.DrawRectangle(pen, inner.X, inner.Y, inner.Width, inner.Height);
            }

            float cx = r.X + r.Width / 2, cy = r.Y + 46;
            var tile = new RectangleF(cx - 24, cy - 21, 48, 42);
            FillSkew(g, Color.FromArgb(on ? 220 : 82, Blood), tile);
            using (var pen = new Pen(PaperHi, 2f) { StartCap = LineCap.Square, EndCap = LineCap.Square, LineJoin = LineJoin.Miter })
            {
                g.DrawLine(pen, cx, cy - 10, cx, cy + 3);
                g.DrawLines(pen, new[] { new PointF(cx - 5, cy - 2), new PointF(cx, cy + 3), new PointF(cx + 5, cy - 2) });
                g.DrawLines(pen, new[] { new PointF(cx - 10, cy + 4), new PointF(cx - 10, cy + 10),
                                        new PointF(cx + 10, cy + 10), new PointF(cx + 10, cy + 4) });
            }
            string label = L.T("DROP FILES HERE");
            Font font = CapsWidth(g, label, fTag, 1.1f) <= r.Width - 26 ? fTag : fSection;
            Caps(g, label, font, PaperHi, new RectangleF(r.X + 12, r.Y + 81, r.Width - 24, 20), 1.1f);
            using (var format = CenterFmt())
            {
                DrawText(g, L.T(".iso, a game folder, packages"), fSmall, on ? PaperHi : TextDim,
                    new RectangleF(r.X + 15, r.Y + 105, r.Width - 30, 29), format);
            }
        }

        void DrawInstRow(Graphics g, int index, float top, float h, string label, string status, Color statusColor, string button, string tag)
        {
            var row = new RectangleF(InstX + 10, top, InstW - 20, h);
            bool available = InstRowEnabled(index);
            bool enabled = available && !InstallBusy;
            string id = "inst" + index;
            bool selected = enabled && (Lit(instSel, index) || IsHover(id));
            float focus = MotionValue(id + ":focus", selected ? 1 : 0);
            if (focus > 0)
            {
                var band = RectangleF.Inflate(row, -2, -4);
                Fill(g, Color.FromArgb((int)(186 * focus), InkRaise), band);
                Fill(g, Color.FromArgb((int)(255 * focus), Blood), new RectangleF(band.X, band.Y, 3, band.Height));
            }
            if (index > 0)
            {
                Line(g, Hairline, row.X + 10, row.Y, row.Right - 10, row.Y);
            }

            float cy = top + h * 0.5f;
            float tx = row.X + 56;
            Color text = !available ? TextOff : selected ? PaperHi : TextLight;
            if (index == 4)
            {
                using (var format = new StringFormat { LineAlignment = StringAlignment.Center, FormatFlags = StringFormatFlags.NoWrap })
                {
                    DrawText(g, label, fLabel, text, new RectangleF(tx, row.Y, row.Width - 135, h), format);
                }
                DrawSwitch(g, row.Right - 12, cy, S.Bool("desktop_shortcut"), enabled);
            }
            else
            {
                bool done = StepDone(index);
                bool optional = index == 3;
                Color mark = done ? Good : !available || optional ? TextOff : Ember;
                var badge = new RectangleF(row.X + 12, cy - 13, 32, 26);
                FillSkew(g, Color.FromArgb(done ? 45 : 24, mark), badge);
                using (var path = SkewPath(badge))
                using (var pen = new Pen(Color.FromArgb(145, mark), 1f))
                {
                    g.DrawPath(pen, path);
                }
                if (done)
                {
                    DrawInstallCheck(g, badge.X + badge.Width * 0.5f, cy, mark);
                }
                else
                {
                    float bx = badge.X + badge.Width * 0.5f;
                    Line(g, mark, bx - 4, cy, bx + 4, cy, 1.6f);
                }

                const float btnW = 126;
                var br = new RectangleF(row.Right - btnW - 12, cy - 17, btnW, 34);
                float lw = br.X - tx - 12;
                float tagWidth = tag == null ? 0 : CapsWidth(g, tag, fBack, 0.7f) + 12;
                float labelWidth = lw - (tagWidth > 0 ? tagWidth + 8 : 0);
                Font font = CapsWidth(g, label, fNav, 1f) <= labelWidth ? fNav : fBtn;
                float labelSize = CapsWidth(g, label, font, 1f);
                bool showTag = tag != null && labelSize <= labelWidth;
                var clip = g.Save();
                g.SetClip(new RectangleF(tx, row.Y, lw, h), CombineMode.Intersect);
                Caps(g, label, font, text, new RectangleF(tx, top + 11, lw, 24), 1f, StringAlignment.Near);
                if (showTag)
                {
                    var tr = new RectangleF(tx + labelSize + 8, top + 15, tagWidth, 16);
                    FillSkew(g, Color.FromArgb(38, Ember), tr);
                    Caps(g, tag, fBack, Ember, tr, 0.7f);
                }
                if (status != null)
                {
                    using (var format = new StringFormat { Trimming = index == 0 ? StringTrimming.EllipsisPath : StringTrimming.EllipsisCharacter,
                                                           FormatFlags = StringFormatFlags.NoWrap })
                    {
                        DrawText(g, status, fSmall, statusColor, new RectangleF(tx, top + 39, lw, 19), format);
                    }
                }
                g.Restore(clip);
                FlatButton(g, br, id, button, fBtn, false, false, !enabled);
                if (focus > 0)
                {
                    using (var path = SkewPath(br))
                    using (var pen = new Pen(Color.FromArgb((int)(150 * focus), Paper), 1f))
                    {
                        g.DrawPath(pen, path);
                    }
                }
            }
            if (enabled)
            {
                AddHot(row, id, () => ActivateInstall(index), index);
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
