using System;
using System.Collections.Generic;
using System.Drawing;
using System.Linq;
using System.Threading;
using System.Windows.Forms;

namespace AO40Launcher
{
    sealed partial class LauncherForm
    {
        const int VisibleVersionRows = 7;
        bool versionsOpen, versionDetails;
        readonly List<Manifest.Branch> versionBranches = new List<Manifest.Branch>();
        readonly List<Manifest.GameBuild> versionChoices = new List<Manifest.GameBuild>();
        readonly Dictionary<string, string> releaseNotes = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        string versionBranchId;
        int branchIndex, branchOffset, versionIndex, versionOffset;
        int versionNotesRequest;
        string versionNotes;

        bool VersionsShown
        {
            get { return versionsOpen && screen == UiScreen.Main && !PromptShown && !installing; }
        }

        Manifest.GameBuild SelectedBuild
        {
            get { return versionChoices.Count == 0 ? null : versionChoices[versionIndex]; }
        }

        bool ChoosingBranch
        {
            get { return versionBranchId == null; }
        }

        bool BuildRuns(Manifest.GameBuild build)
        {
            return manifest?.Find(build.Branch)?.Runs == true;
        }

        void OpenVersions()
        {
            OpenVersions(null);
        }

        internal void OpenVersions(string version)
        {
            if (NoAutoUpdate) updatePrompt = false;
            versionsOpen = true;
            versionDetails = false;
            versionBranchId = null;
            branchIndex = branchOffset = versionIndex = versionOffset = 0;
            versionBranches.Clear();
            versionChoices.Clear();
            RefreshVersionBrowser();
            if (version != null && versionBranches.Count > 0)
            {
                EnterVersionBranch(branchIndex);
                int index = versionChoices.FindIndex(b => Updates.Same(b.Version, version));
                if (index >= 0) OpenVersionDetails(index);
            }
            if (manifest == null && !NoAutoUpdate) CheckForUpdate();
        }

        void RefreshVersionBrowser()
        {
            string branch = versionBranchId ?? (versionBranches.Count > 0 ? versionBranches[branchIndex].Id : GameBranch()?.Id);
            string version = SelectedBuild?.Version;
            var installed = gameExe != null && Updates.ManagesGame(gameExe) ? Updates.InstalledGame() : null;
            versionBranches.Clear();
            if (manifest != null)
            {
                versionBranches.AddRange(manifest.Branches.Where(b => b.Latest != null));
            }
            if (installed != null && !versionBranches.Exists(b => b.Id == installed.Branch))
            {
                versionBranches.Add(manifest?.Find(installed.Branch) ??
                    new Manifest.Branch { Id = installed.Branch, Name = installed.Branch });
            }
            int previous = versionBranches.FindIndex(b => b.Id == branch);
            branchIndex = Math.Max(0, previous);
            KeepRowVisible(branchIndex, versionBranches.Count, ref branchOffset);
            if (!ChoosingBranch && previous < 0)
            {
                versionBranchId = null;
                versionDetails = false;
            }
            RefreshVersionChoices(version);
            if (versionDetails)
            {
                versionDetails = SelectedBuild != null && Updates.Same(SelectedBuild.Version, version);
                if (versionDetails) LoadVersionNotes();
            }
            Invalidate();
        }

        void RefreshVersionChoices(string version)
        {
            versionChoices.Clear();
            if (ChoosingBranch) return;
            versionChoices.AddRange(versionBranches[branchIndex].Versions);
            var installed = gameExe != null && Updates.ManagesGame(gameExe) ? Updates.InstalledGame() : null;
            if (installed != null && installed.Branch == versionBranchId && !versionChoices.Exists(IsInstalledVersion))
            {
                versionChoices.Add(new Manifest.GameBuild { Branch = installed.Branch, Version = installed.Version });
                Manifest.SortNewestFirst(versionChoices);
            }
            versionIndex = Math.Max(0, versionChoices.FindIndex(b => Updates.Same(b.Version, version)));
            KeepRowVisible(versionIndex, versionChoices.Count, ref versionOffset);
        }

        void EnterVersionBranch(int index)
        {
            if (index < 0 || index >= versionBranches.Count) return;
            branchIndex = index;
            versionBranchId = versionBranches[index].Id;
            versionOffset = 0;
            RefreshVersionChoices(null);
            Invalidate();
        }

        static void KeepRowVisible(int index, int count, ref int offset)
        {
            offset = Math.Max(index - VisibleVersionRows + 1, Math.Min(offset, index));
            offset = Math.Max(0, Math.Min(offset, count - VisibleVersionRows));
        }

        void MoveVersionSelection(int delta)
        {
            if (ChoosingBranch)
                MoveBrowserSelection(delta, versionBranches.Count, ref branchIndex, ref branchOffset);
            else
                MoveBrowserSelection(delta, versionChoices.Count, ref versionIndex, ref versionOffset);
            Invalidate();
        }

        static void MoveBrowserSelection(int delta, int count, ref int index, ref int offset)
        {
            index = Math.Max(0, Math.Min(count - 1, index + delta));
            KeepRowVisible(index, count, ref offset);
        }

        void ScrollVersionBrowser(int lines)
        {
            if (versionDetails) ScrollNotes(lines);
            else if (ChoosingBranch) ScrollBrowserList(lines, versionBranches.Count, ref branchIndex, ref branchOffset);
            else ScrollBrowserList(lines, versionChoices.Count, ref versionIndex, ref versionOffset);
            Invalidate();
        }

        static void ScrollBrowserList(int lines, int count, ref int index, ref int offset)
        {
            offset = Math.Max(0, Math.Min(count - VisibleVersionRows, offset + lines));
            index = Math.Max(offset, Math.Min(index, offset + VisibleVersionRows - 1));
        }

        void OpenVersionDetails(int index)
        {
            if (index < 0 || index >= versionChoices.Count) return;
            versionIndex = index;
            KeepRowVisible(versionIndex, versionChoices.Count, ref versionOffset);
            versionDetails = true;
            LoadVersionNotes();
            Invalidate();
        }

        bool IsInstalledVersion(Manifest.GameBuild build)
        {
            var installed = Updates.InstalledGame();
            return gameExe != null && Updates.ManagesGame(gameExe) && installed != null &&
                string.Equals(installed.Branch, build.Branch, StringComparison.OrdinalIgnoreCase) &&
                Updates.Same(installed.Version, build.Version);
        }

        bool IsDowngrade(Manifest.GameBuild build)
        {
            var installed = Updates.InstalledGame();
            return build != null && gameExe != null && installed != null && Updates.Newer(installed.Version, build.Version);
        }

        bool CanInstallVersion
        {
            get
            {
                var build = SelectedBuild;
                return build != null && BuildRuns(build) && build.Url.Length > 0 &&
                    Updates.ManagesGame(gameExe) && !IsInstalledVersion(build);
            }
        }

        void LoadVersionNotes()
        {
            int request = ++versionNotesRequest;
            notesScroll = notesLines = 0;
            string version = SelectedBuild.Version;
            var available = manifest?.Branches.Select(b => b.Find(version)?.Notes).Where(n => n != null).ToArray();
            versionNotes = available?.FirstOrDefault(n => !string.IsNullOrWhiteSpace(n)) ?? available?.FirstOrDefault();
            if (Updates.NotesFile == null && (versionNotes != null || releaseNotes.TryGetValue(version, out versionNotes))) return;
            if (NoAutoUpdate && Updates.NotesFile != null)
            {
                versionNotes = Updates.NotesFor(version) ?? "";
                return;
            }
            versionNotes = null;
            var worker = new Thread(() =>
            {
                string result = Updates.NotesFor(version);
                UiDo(() =>
                {
                    if (request != versionNotesRequest || !versionsOpen || !versionDetails) return;
                    versionNotes = result ?? L.T("Could not load the release notes");
                    if (result != null) releaseNotes[version] = result;
                    Invalidate();
                });
            });
            worker.IsBackground = true;
            worker.Start();
        }

        void BackFromVersions()
        {
            if (versionDetails)
            {
                versionDetails = false;
                versionNotesRequest++;
            }
            else if (!ChoosingBranch)
            {
                versionBranchId = null;
                versionChoices.Clear();
            }
            else
            {
                CloseVersions();
            }
            Invalidate();
        }

        void CloseVersions()
        {
            versionsOpen = false;
            versionNotesRequest++;
            Invalidate();
        }

        void InstallSelectedVersion()
        {
            if (!CanInstallVersion) return;
            OpenGamePrompt(SelectedBuild, true);
        }

        void UpdateLauncherFromVersions()
        {
            if (!LauncherUpdateAvailable) return;
            OpenLauncherPrompt();
        }

        void ActivateVersionSelection()
        {
            if (versionDetails) InstallSelectedVersion();
            else if (ChoosingBranch) EnterVersionBranch(branchIndex);
            else OpenVersionDetails(versionIndex);
        }

        bool VersionsKey(Keys key)
        {
            switch (key)
            {
                case Keys.Escape: BackFromVersions(); break;
                case Keys.Enter:
                case Keys.Space: ActivateVersionSelection(); break;
                case Keys.Left: if (ChoosingBranch) MoveVersionSelection(-1); break;
                case Keys.Right: if (ChoosingBranch) MoveVersionSelection(1); break;
                case Keys.Up: if (versionDetails) ScrollNotes(-2); else MoveVersionSelection(-1); break;
                case Keys.Down: if (versionDetails) ScrollNotes(2); else MoveVersionSelection(1); break;
                case Keys.PageUp: if (versionDetails) ScrollNotes(-notesFit + 1); else MoveVersionSelection(-VisibleVersionRows); break;
                case Keys.PageDown: if (versionDetails) ScrollNotes(notesFit - 1); else MoveVersionSelection(VisibleVersionRows); break;
                case Keys.Home: if (versionDetails) ScrollNotes(-notesLines); else MoveVersionSelection(-Math.Max(versionChoices.Count, versionBranches.Count)); break;
                case Keys.End: if (versionDetails) ScrollNotes(notesLines); else MoveVersionSelection(Math.Max(versionChoices.Count, versionBranches.Count)); break;
                case Keys.F5: if (!versionDetails) CheckForUpdate(); break;
                case Keys.U: if (!versionDetails) UpdateLauncherFromVersions(); break;
            }
            return true;
        }

        void VersionsPad(int button)
        {
            switch (button)
            {
                case Gamepad.DpadLeft: VersionsKey(Keys.Left); break;
                case Gamepad.DpadRight: VersionsKey(Keys.Right); break;
                case Gamepad.DpadUp: VersionsKey(Keys.Up); break;
                case Gamepad.DpadDown: VersionsKey(Keys.Down); break;
                case Gamepad.A: ActivateVersionSelection(); break;
                case Gamepad.B: BackFromVersions(); break;
                case Gamepad.X: VersionsKey(Keys.F5); break;
                case Gamepad.Y: VersionsKey(Keys.U); break;
            }
        }

        void VersionButton(Graphics g, RectangleF rect, string id, string text, Action action, bool enabled, bool primary = false)
        {
            FlatButton(g, rect, text, fBtn, primary, IsHover(id), !enabled);
            if (enabled) AddHot(rect, id, action);
        }

        void DrawVersions(Graphics g)
        {
            Fill(g, Color.FromArgb(170, InkDeep), new RectangleF(0, 0, W, H));
            const float width = 680, height = 500;
            var box = new RectangleF((W - width) / 2, (H - height) / 2, width, height);
            Panel(g, box, true);
            using (var center = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center })
            {
                if (versionDetails)
                    DrawVersionDetails(g, box, center, SelectedBuild);
                else
                    DrawVersionList(g, box, center);
            }
        }

        void DrawVersionList(Graphics g, RectangleF box, StringFormat center)
        {
            string title = ChoosingBranch ? L.T("CHOOSE A BRANCH") : L.T("GAME VERSIONS") + "  ·  " + VersionBranchName();
            Caps(g, title, fTitle, PaperHi, new RectangleF(box.X, box.Y + 22, box.Width, 24), 2.4f);

            const float rowHeight = 44;
            var list = new RectangleF(box.X + 36, box.Y + 82, box.Width - 72, VisibleVersionRows * rowHeight);
            int count = ChoosingBranch ? versionBranches.Count : versionChoices.Count;
            int offset = ChoosingBranch ? branchOffset : versionOffset;
            int selection = ChoosingBranch ? branchIndex : versionIndex;
            if (count == 0)
            {
                string message = checkingUpdates ? L.T("Checking releases…")
                    : Manifest.AccessDenied ? L.T("Sign in with gh auth login, then retry.")
                    : manifest == null ? L.T("Could not load GitHub releases. Check your connection and repository access.")
                    : L.T("No versions available");
                DrawText(g, message, fReading, TextDim, list, center);
            }

            using (var near = new StringFormat { LineAlignment = StringAlignment.Center, Trimming = StringTrimming.EllipsisCharacter })
            using (var far = new StringFormat { Alignment = StringAlignment.Far, LineAlignment = StringAlignment.Center })
            {
                int end = Math.Min(count, offset + VisibleVersionRows);
                for (int i = offset; i < end; i++)
                {
                    int index = i;
                    var row = new RectangleF(list.X, list.Y + (i - offset) * rowHeight, list.Width - 10, rowHeight - 3);
                    string id = (ChoosingBranch ? "branch_" : "release_") + i;
                    bool focused = IsHover(id) || i == selection;
                    Fill(g, focused ? Color.FromArgb(75, 42, 35) : Color.FromArgb(40, 29, 26), row);
                    if (focused) Fill(g, Blood, new RectangleF(row.X, row.Y, 3, row.Height));

                    string label, meta;
                    Action activate;
                    if (ChoosingBranch)
                    {
                        var branch = versionBranches[i];
                        label = branch.Name.Length > 0 ? L.T(branch.Name) : L.T("Game");
                        meta = branch.Runs ? "" : L.T("Incompatible with this CPU");
                        activate = () => EnterVersionBranch(index);
                    }
                    else
                    {
                        var build = versionChoices[i];
                        label = "v" + build.Version;
                        meta = IsInstalledVersion(build) ? L.T("installed") : build.Date;
                        activate = () => OpenVersionDetails(index);
                    }
                    DrawText(g, label, fLabel, PaperHi, new RectangleF(row.X + 16, row.Y, 195, row.Height), near);
                    DrawText(g, meta, fSmall, TextLight, new RectangleF(row.X + 210, row.Y, row.Width - 256, row.Height), far);
                    DrawText(g, "›", fLabel, PaperHi, new RectangleF(row.Right - 40, row.Y, 32, row.Height), center);
                    AddHot(row, id, activate);
                }
            }
            if (count > VisibleVersionRows)
            {
                float thumb = list.Height * VisibleVersionRows / count;
                float y = (list.Height - thumb) * offset / (count - VisibleVersionRows);
                Fill(g, Hairline, new RectangleF(list.Right - 4, list.Y, 3, list.Height));
                Fill(g, TextDim, new RectangleF(list.Right - 4, list.Y + y, 3, thumb));
                AddHot(new RectangleF(list.Right - 10, list.Y, 10, list.Height / 2), "versions_page_up", () => ScrollVersionBrowser(-VisibleVersionRows));
                AddHot(new RectangleF(list.Right - 10, list.Y + list.Height / 2, 10, list.Height / 2), "versions_page_down", () => ScrollVersionBrowser(VisibleVersionRows));
            }

            float footer = box.Bottom - 66;
            Line(g, Hairline, list.X, footer - 15, list.Right, footer - 15);
            VersionButton(g, new RectangleF(list.X, footer, 213, 40), "ver_refresh", L.T("CHECK UPDATES"), CheckForUpdate, !checkingUpdates);
            if (LauncherUpdateAvailable)
            {
                VersionButton(g, new RectangleF(box.X + 260, footer, 242, 40), "ver_launcher",
                    L.F("UPDATE LAUNCHER TO {0}", "v" + manifest.Launcher.Version), UpdateLauncherFromVersions, true);
            }
            else
            {
                DrawText(g, L.F("Launcher {0}", "v" + Updates.Current), fLabel, TextDim,
                    new RectangleF(box.X + 260, footer, 242, 40), center);
            }
            VersionButton(g, new RectangleF(box.Right - 166, footer, 130, 40), "ver_close", L.T(ChoosingBranch ? "CLOSE" : "BACK"), BackFromVersions, true);
        }

        string VersionBranchName()
        {
            string name = versionBranches[branchIndex].Name;
            return L.T(name.Length > 0 ? name : "Game");
        }

        void DrawVersionDetails(Graphics g, RectangleF box, StringFormat center, Manifest.GameBuild build)
        {
            string title = "v" + build.Version + "  ·  " + VersionBranchName();
            if (IsInstalledVersion(build)) title += "  ·  " + L.T("installed");
            DrawText(g, title, fLabel, PaperHi, new RectangleF(box.X, box.Y + 18, box.Width, 30), center);
            Line(g, Hairline, box.X + 36, box.Y + 60, box.Right - 36, box.Y + 60);
            string notes = versionNotes == null ? L.T("Loading release notes…") : string.IsNullOrWhiteSpace(versionNotes)
                ? L.T("This release has no notes") : versionNotes;
            DrawNotes(g, notes, new RectangleF(box.X + 36, box.Y + 76, box.Width - 72, box.Height - 164));

            float footer = box.Bottom - 66;
            VersionButton(g, new RectangleF(box.X + 36, footer, 140, 40), "ver_back", L.T("BACK"), BackFromVersions, true);
            if (build.Url.Length > 0 && !BuildRuns(build))
            {
                DrawText(g, L.T("Incompatible with this CPU"), fReading, TextDim,
                    new RectangleF(box.Right - 350, footer, 314, 40), center);
            }
            else if (CanInstallVersion)
            {
                VersionButton(g, new RectangleF(box.Right - 260, footer, 224, 40), "ver_install",
                    L.T(IsDowngrade(build) ? "DOWNGRADE" : "INSTALL"), InstallSelectedVersion, true, true);
            }

        }
    }
}
