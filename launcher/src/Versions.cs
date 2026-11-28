using System;
using System.Collections.Generic;
using System.Drawing;
using System.Windows.Forms;

namespace AO40Launcher
{
    sealed partial class LauncherForm
    {
        const int VisibleVersionRows = 7;
        const int ExpandedNoteRows = 4;
        const float VersionRowHeight = 44;
        RectangleF versionNotesArea;
        Reveal versionExpansion;
        bool versionsOpen, versionDetails;
        readonly List<ReleaseCatalog.Channel> versionChannels = new List<ReleaseCatalog.Channel>();
        readonly List<ReleaseCatalog.Release> versionChoices = new List<ReleaseCatalog.Release>();
        int channelIndex, versionIndex, versionOffset;
        string versionNotes;

        bool VersionsShown
        {
            get { return versionsOpen && screen == UiScreen.Main && !PromptShown && !installing; }
        }

        ReleaseCatalog.Release SelectedBuild
        {
            get { return versionChoices.Count == 0 ? null : versionChoices[versionIndex]; }
        }

        ReleaseCatalog.Channel SelectedChannel
        {
            get { return versionChannels.Count == 0 ? null : versionChannels[channelIndex]; }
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
            versionExpansion = default(Reveal);
            channelIndex = versionIndex = versionOffset = 0;
            versionChannels.Clear();
            versionChoices.Clear();
            RefreshVersionBrowser();
            if (version != null)
            {
                int index = versionChoices.FindIndex(b => b.Version == version);
                if (index >= 0) OpenVersionDetails(index);
            }
            if (catalog?.Complete != true || DateTime.UtcNow - catalog.CheckedAt >= TimeSpan.FromMinutes(5)) CheckForUpdate();
        }

        void RefreshVersionBrowser()
        {
            string channel = SelectedChannel?.Name ?? GameChannel()?.Name;
            string version = SelectedBuild?.Version;
            versionChannels.Clear();
            if (catalog != null) versionChannels.AddRange(catalog.Channels);
            channelIndex = Math.Max(0, versionChannels.FindIndex(c => c.Name == channel));
            RefreshVersionChoices(version);
            if (versionDetails)
            {
                versionDetails = SelectedBuild != null && SelectedBuild.Version == version;
                if (versionDetails) LoadVersionNotes();
            }
            Invalidate();
        }

        void RefreshVersionChoices(string version)
        {
            versionChoices.Clear();
            if (SelectedChannel != null) versionChoices.AddRange(SelectedChannel.Versions);
            versionIndex = Math.Max(0, versionChoices.FindIndex(release => release.Version == version));
            KeepRowVisible(versionIndex, versionChoices.Count, ref versionOffset,
                VisibleVersionRows - (versionDetails ? ExpandedNoteRows : 0));
        }

        void SelectChannel(int index)
        {
            if (index < 0 || index >= versionChannels.Count || index == channelIndex) return;
            channelIndex = index;
            CollapseVersionDetails();
            versionOffset = 0;
            RefreshVersionChoices(null);
            Invalidate();
        }

        static void KeepRowVisible(int index, int count, ref int offset, int capacity = VisibleVersionRows)
        {
            offset = Math.Max(index - capacity + 1, Math.Min(offset, index));
            offset = Math.Max(0, Math.Min(offset, count - capacity));
        }

        void MoveVersionSelection(int delta)
        {
            MoveBrowserSelection(delta, versionChoices.Count, ref versionIndex, ref versionOffset);
            Invalidate();
        }

        static void MoveBrowserSelection(int delta, int count, ref int index, ref int offset)
        {
            index = Math.Max(0, Math.Min(count - 1, index + delta));
            KeepRowVisible(index, count, ref offset);
        }

        void ScrollVersionBrowser(int lines, PointF pointer)
        {
            if (versionDetails && versionNotesArea.Contains(pointer))
                ScrollNotes(lines);
            else
                ScrollVersionList(lines);
        }

        void ScrollVersionList(int lines)
        {
            int capacity = VisibleVersionRows - (versionDetails ? ExpandedNoteRows : 0);
            if (versionChoices.Count <= capacity) return;
            CollapseVersionDetails();
            versionOffset = Math.Max(0, Math.Min(versionChoices.Count - VisibleVersionRows, versionOffset + lines));
            versionIndex = Math.Max(versionOffset, Math.Min(versionIndex, versionOffset + VisibleVersionRows - 1));
            Invalidate();
        }

        void OpenVersionDetails(int index)
        {
            if (index < 0 || index >= versionChoices.Count) return;
            if (versionDetails && versionIndex == index)
            {
                CollapseVersionDetails();
            }
            else
            {
                versionIndex = index;
                versionDetails = true;
                KeepRowVisible(index, versionChoices.Count, ref versionOffset, VisibleVersionRows - ExpandedNoteRows);
                LoadVersionNotes();
            }
            Invalidate();
        }

        void CollapseVersionDetails()
        {
            if (!versionDetails) return;
            versionDetails = false;
            versionExpansion = default(Reveal);
            KeepRowVisible(versionIndex, versionChoices.Count, ref versionOffset);
        }

        bool IsInstalledVersion(ReleaseCatalog.Release release)
        {
            return Updates.IsInstalled(release, ManagedInstall());
        }

        bool IsDowngrade(ReleaseCatalog.Release release)
        {
            return ReleaseCatalog.Compare(release.Version, ManagedInstall()?.Version ?? Updates.Current) < 0 ||
                ReleaseCatalog.Compare(release.Version, Updates.Current) < 0;
        }

        bool CanInstallVersion
        {
            get { return catalog?.Complete == true && SelectedBuild != null && Updates.ManagesGame(gameExe) &&
                !IsInstalledVersion(SelectedBuild); }
        }

        void LoadVersionNotes()
        {
            notesScroll = notesLines = 0;
            versionNotes = SelectedBuild.Notes;
        }

        void BackFromVersions()
        {
            if (versionDetails)
            {
                CollapseVersionDetails();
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
            Invalidate();
        }

        void InstallSelectedVersion()
        {
            if (!CanInstallVersion) return;
            OpenGamePrompt(SelectedBuild, true);
        }

        void ActivateVersionSelection()
        {
            if (versionDetails && CanInstallVersion) InstallSelectedVersion();
            else OpenVersionDetails(versionIndex);
        }

        bool VersionsKey(Keys key)
        {
            switch (key)
            {
                case Keys.Escape: BackFromVersions(); break;
                case Keys.Enter: ActivateVersionSelection(); break;
                case Keys.Space: OpenVersionDetails(versionIndex); break;
                case Keys.Left: SelectChannel(channelIndex - 1); break;
                case Keys.Right: SelectChannel(channelIndex + 1); break;
                case Keys.Up: if (versionDetails) ScrollNotes(-2); else MoveVersionSelection(-1); break;
                case Keys.Down: if (versionDetails) ScrollNotes(2); else MoveVersionSelection(1); break;
                case Keys.PageUp: if (versionDetails) ScrollNotes(-notesFit + 1); else MoveVersionSelection(-VisibleVersionRows); break;
                case Keys.PageDown: if (versionDetails) ScrollNotes(notesFit - 1); else MoveVersionSelection(VisibleVersionRows); break;
                case Keys.Home: if (versionDetails) ScrollNotes(-notesLines); else MoveVersionSelection(-versionChoices.Count); break;
                case Keys.End: if (versionDetails) ScrollNotes(notesLines); else MoveVersionSelection(versionChoices.Count); break;
                case Keys.F5: CheckForUpdate(); break;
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
            }
        }

        void VersionButton(Graphics g, RectangleF rect, string id, string text, Action action, bool enabled, bool primary = false)
        {
            FlatButton(g, rect, id, text, fBtn, primary, IsHover(id), !enabled);
            if (enabled) AddHot(rect, id, action);
        }

        void DrawVersions(Graphics g)
        {
            float reveal = RevealProgress(ref versionsMotion, "versions");
            DrawMotionShade(g, new RectangleF(0, 0, W, H), 170, 0.45f + 0.55f * reveal);
            const float width = 680, height = 532;
            var box = new RectangleF((W - width) / 2, (H - height) / 2 + 11 * (1 - reveal), width, height);
            Panel(g, box, true);
            using (var center = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center })
            {
                Caps(g, L.T("GAME VERSIONS"), fTitle, PaperHi, new RectangleF(box.X, box.Y + 18, box.Width, 26), 2.4f);
                DrawVersionTabs(g, box);
                DrawVersionList(g, box, center);
                float revealContent = RevealProgress(ref releaseMotion, (object)SelectedChannel ?? "empty", 160);
                DrawMotionShade(g, new RectangleF(box.X + 36, box.Y + 91, box.Width - 72, box.Height - 169), 95, 1 - revealContent);
            }
        }

        void DrawVersionTabs(Graphics g, RectangleF box)
        {
            if (versionChannels.Count == 0) return;
            const float gap = 6, height = 34;
            float left = box.X + 36, width = box.Width - 72;
            float top = box.Y + 54;
            int count = Math.Min(4, versionChannels.Count);
            int first = Math.Min(Math.Max(0, channelIndex - count / 2), versionChannels.Count - count);
            if (count < versionChannels.Count)
            {
                VersionButton(g, new RectangleF(left, top, 30, height), "channel_previous", "‹",
                    () => SelectChannel(channelIndex - 1), channelIndex > 0);
                VersionButton(g, new RectangleF(left + width - 30, top, 30, height), "channel_next", "›",
                    () => SelectChannel(channelIndex + 1), channelIndex + 1 < versionChannels.Count);
                left += 36;
                width -= 72;
            }
            float tabWidth = Math.Min(196, (width + gap) / count - gap);
            Line(g, Hairline, left, top + height, left + width, top + height);

            using (var label = new StringFormat
            {
                Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center,
                FormatFlags = StringFormatFlags.NoWrap, Trimming = StringTrimming.EllipsisCharacter,
            })
            {
                for (int i = first; i < first + count; i++)
                {
                    int index = i;
                    string id = "branch_" + i;
                    var channel = versionChannels[i];
                    var tab = new RectangleF(left + (i - first) * (tabWidth + gap), top, tabWidth, height);
                    bool active = i == channelIndex;
                    bool hover = IsHover(id);
                    float selected = MotionValue(id + ":selected", active ? 1 : 0);
                    float focus = MotionValue(id + ":focus", hover ? 1 : 0);
                    if (selected < 1)
                        FillSkew(g, Blend(Color.FromArgb(57, 41, 36), Color.FromArgb(91, 55, 47), focus), tab);
                    FillBrush(g, tab, false, true, selected);
                    DrawText(g, channel.Name == ReleaseCatalog.Stable ? L.T("Stable") : channel.Name, fReading,
                        active || hover ? Color.White : TextLight,
                        new RectangleF(tab.X + 10, tab.Y, tab.Width - 20, tab.Height), label);
                    AddHot(tab, id, () => SelectChannel(index));
                }
            }
        }

        void DrawVersionList(Graphics g, RectangleF box, StringFormat center)
        {
            versionNotesArea = RectangleF.Empty;
            var list = new RectangleF(box.X + 36, box.Y + 120, box.Width - 72, VisibleVersionRows * VersionRowHeight);
            int capacity = VisibleVersionRows - (versionDetails ? ExpandedNoteRows : 0);
            if (catalog?.Complete != true || offer.ChooseChannel)
            {
                string status = catalog?.Complete == true ? L.T("Choose a release channel.") :
                    !checkingUpdates && catalog != null ? L.T("Could not check for updates.") : "";
                DrawText(g, status, fSmall, Ember, new RectangleF(list.X, box.Y + 92, list.Width, 24), center);
            }
            int count = versionChoices.Count;
            int offset = versionOffset;
            if (count == 0)
            {
                string message = checkingUpdates ? L.T("Checking releases…")
                    : catalog?.Complete != true ? L.T("Could not check for updates.")
                    : L.T("No versions available");
                DrawText(g, message, fReading, TextDim, list, center);
            }

            using (var near = new StringFormat { LineAlignment = StringAlignment.Center, Trimming = StringTrimming.EllipsisCharacter })
            using (var far = new StringFormat { Alignment = StringAlignment.Far, LineAlignment = StringAlignment.Center })
            {
                float y = list.Y;
                int end = Math.Min(count, offset + capacity);
                for (int i = offset; i < end; i++)
                {
                    int index = i;
                    var row = new RectangleF(list.X, y, list.Width - 10, VersionRowHeight - 3);
                    y += VersionRowHeight;
                    string id = "release_" + i;
                    bool focused = IsHover(id) || i == versionIndex;
                    float focus = MotionValue("release:slot:" + (i - offset), focused ? 1 : 0);
                    Fill(g, Blend(Color.FromArgb(40, 29, 26), Color.FromArgb(75, 42, 35), focus), row);
                    if (focus > 0) Fill(g, Color.FromArgb((int)(255 * focus), Blood), new RectangleF(row.X, row.Y, 3, row.Height));

                    var build = versionChoices[i];
                    string meta = IsInstalledVersion(build) ? L.T("installed") : build.Date;
                    DrawText(g, build.Version, fLabel, PaperHi, new RectangleF(row.X + 16, row.Y, 195, row.Height), near);
                    DrawText(g, meta, fSmall, TextLight, new RectangleF(row.X + 210, row.Y, row.Width - 256, row.Height), far);
                    bool expanded = versionDetails && i == versionIndex;
                    float cx = row.Right - 24, cy = row.Y + row.Height / 2;
                    float tip = expanded ? cy - 2 : cy + 2;
                    float ends = expanded ? cy + 2 : cy - 2;
                    Line(g, PaperHi, cx - 4, ends, cx, tip, 1.5f);
                    Line(g, PaperHi, cx, tip, cx + 4, ends, 1.5f);
                    AddHot(row, id, () => OpenVersionDetails(index));
                    if (expanded)
                    {
                        float reveal = RevealProgress(ref versionExpansion, build, 190);
                        float height = ExpandedNoteRows * VersionRowHeight;
                        var details = new RectangleF(row.X, row.Bottom, row.Width, height);
                        DrawVersionDetails(g, details, center, build, reveal);
                        y += height * reveal;
                    }
                }
            }
            if (count > capacity)
            {
                float thumb = list.Height * capacity / count;
                float y = (list.Height - thumb) * offset / (count - capacity);
                Fill(g, Hairline, new RectangleF(list.Right - 4, list.Y, 3, list.Height));
                Fill(g, TextDim, new RectangleF(list.Right - 4, list.Y + y, 3, thumb));
                AddHot(new RectangleF(list.Right - 10, list.Y, 10, list.Height / 2), "versions_page_up", () => ScrollVersionList(-VisibleVersionRows));
                AddHot(new RectangleF(list.Right - 10, list.Y + list.Height / 2, 10, list.Height / 2), "versions_page_down", () => ScrollVersionList(VisibleVersionRows));
            }

            float footer = box.Bottom - 66;
            Line(g, Hairline, list.X, footer - 15, list.Right, footer - 15);
            VersionButton(g, new RectangleF(list.X, footer, 213, 40), "ver_refresh", L.T("CHECK UPDATES"), CheckForUpdate, !checkingUpdates);
            DrawText(g, L.F("Launcher {0}", Updates.Current), fLabel, TextDim,
                new RectangleF(box.X + 260, footer, 242, 40), center);
            VersionButton(g, new RectangleF(box.Right - 166, footer, 130, 40), "ver_close", L.T("CLOSE"), CloseVersions, true);
        }

        void DrawVersionDetails(Graphics g, RectangleF panel, StringFormat center, ReleaseCatalog.Release build, float reveal)
        {
            if (reveal <= 0) return;
            var visible = new RectangleF(panel.X, panel.Y, panel.Width, panel.Height * reveal);
            var state = g.Save();
            g.SetClip(visible);
            Fill(g, Color.FromArgb(34, 25, 22), panel);
            Line(g, Hairline, panel.X, panel.Y, panel.Right, panel.Y);

            bool canInstall = CanInstallVersion;
            float actionHeight = canInstall ? 43 : 0;
            var body = new RectangleF(panel.X + 16, panel.Y + 9, panel.Width - 42, panel.Height - 18 - actionHeight);
            string notes = versionNotes == null ? L.T("Loading release notes…") : string.IsNullOrWhiteSpace(versionNotes)
                ? L.T("This release has no notes") : versionNotes;
            DrawNotes(g, notes, body);
            versionNotesArea = RectangleF.Intersect(visible, RectangleF.FromLTRB(panel.X, body.Y, panel.Right, body.Bottom));

            if (canInstall)
            {
                var button = new RectangleF(panel.Right - 190, panel.Bottom - 41, 174, 33);
                FlatButton(g, button, "ver_install", L.T(IsDowngrade(build) ? "DOWNGRADE" : "INSTALL"),
                    fBtn, true, IsHover("ver_install"), false);
                var hit = RectangleF.Intersect(button, visible);
                if (hit.Height > 0) AddHot(hit, "ver_install", InstallSelectedVersion);
            }
            g.Restore(state);
        }
    }
}
